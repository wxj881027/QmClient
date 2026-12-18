#include "image.h"
#include "image_decode_job.h"
#include "legacy_sound_source.h"
#include "load_envelopes.h"
#include "load_info.h"
#include "load_resources.h"
#include "save_submission.h"
#include "sound.h"

#include <base/log.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/filecollection.h>
#include <engine/shared/map.h>
#include <engine/sound.h>
#include <engine/storage.h>

#include <game/editor/editor.h>
#include <game/editor/editor_actions.h>
#include <game/gamecore.h>
#include <game/mapitems_ex.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

static constexpr int EDITOR_DEFERRED_IMAGE_MAX_DIMENSION = 4096;
static constexpr size_t EDITOR_DEFERRED_IMAGE_MAX_BYTES = 1920ULL * 1024 * 1024;

static bool CheckedDatafileSize(size_t DataSize)
{
	return DataSize <= (size_t)std::numeric_limits<int>::max();
}

static bool CheckedDatafileArraySize(size_t Count, size_t ItemSize, size_t &DataSize)
{
	if(ItemSize != 0 && Count > std::numeric_limits<size_t>::max() / ItemSize)
	{
		DataSize = 0;
		return false;
	}
	DataSize = Count * ItemSize;
	return CheckedDatafileSize(DataSize);
}

static bool CheckedTileLayerCount(int Width, int Height, size_t &TileCount)
{
	if(Width <= 0 || Height <= 0 || (size_t)Width > std::numeric_limits<size_t>::max() / (size_t)Height)
	{
		TileCount = 0;
		return false;
	}
	TileCount = (size_t)Width * (size_t)Height;
	return true;
}

bool CEditorMap::Save(const char *pFilename, const FErrorHandler &ErrorHandler)
{
	if(HasPendingImageDecode())
	{
		ErrorHandler(Localize("Please wait for the map images to finish loading before saving.", "Editor"));
		return false;
	}

	const auto Outcome = EditorMapSave::Submit(m_pEditor->m_WriterFinishJobs, [&] { return PrepareSave(pFilename, ErrorHandler); }, [&](const std::shared_ptr<CDataFileWriterFinishJob> &pJob) { return m_pEditor->Engine()->TryAddJob(pJob); }, [&](EditorMapSave::EOutcome) {
			const char *pError = Localize("Saving failed: Could not prepare or queue the map.", "Editor");
			log_error("editor/save", "%s", pError);
			ErrorHandler(pError); });
	return Outcome == EditorMapSave::EOutcome::SUBMITTED;
}

std::shared_ptr<CDataFileWriterFinishJob> CEditorMap::PrepareSave(const char *pFilename, const FErrorHandler &ErrorHandler)
{
	char aFilenameTmp[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aFilenameTmp, sizeof(aFilenameTmp), pFilename);

	char aBuf[IO_MAX_PATH_LENGTH + 64];
	str_format(aBuf, sizeof(aBuf), Localize("saving to '%s'...", "Editor"), aFilenameTmp);
	log_info("editor/save", "%s", aBuf);

	if(!PerformPreSaveSanityChecks(ErrorHandler))
	{
		return nullptr;
	}

	CDataFileWriter Writer;
	if(!Writer.Open(m_pEditor->Storage(), aFilenameTmp))
	{
		str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to open file '%s' for writing.", "Editor"), aFilenameTmp);
		ErrorHandler(aBuf);
		return nullptr;
	}

	// save version
	{
		CMapItemVersion Item;
		Item.m_Version = 1;
		Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Item), &Item);
	}

	// save map info
	{
		CMapItemInfoSettings Item;
		Item.m_Version = 1;
		Item.m_Author = Writer.AddDataString(m_MapInfo.m_aAuthor);
		Item.m_MapVersion = Writer.AddDataString(m_MapInfo.m_aVersion);
		Item.m_Credits = Writer.AddDataString(m_MapInfo.m_aCredits);
		Item.m_License = Writer.AddDataString(m_MapInfo.m_aLicense);

		Item.m_Settings = -1;
		if(!m_vSettings.empty())
		{
			size_t Size = 0;
			for(const auto &Setting : m_vSettings)
			{
				const size_t Length = str_length(Setting.m_aCommand) + 1;
				if(Size > std::numeric_limits<size_t>::max() - Length)
				{
					ErrorHandler(Localize("Error: could not save because the map settings data is too large.", "Editor"));
					return nullptr;
				}
				Size += Length;
			}
			if(Size == 0 || !CheckedDatafileSize(Size))
			{
				ErrorHandler(Localize("Error: could not save because the map settings data is too large.", "Editor"));
				return nullptr;
			}

			char *pSettings = (char *)malloc(Size);
			if(pSettings == nullptr)
			{
				ErrorHandler(Localize("Error: could not allocate memory for map settings.", "Editor"));
				return nullptr;
			}
			char *pNext = pSettings;
			for(const auto &Setting : m_vSettings)
			{
				const size_t Length = str_length(Setting.m_aCommand) + 1;
				mem_copy(pNext, Setting.m_aCommand, Length);
				pNext += Length;
			}
			Item.m_Settings = Writer.AddData(Size, pSettings);
			free(pSettings);
		}

		Writer.AddItem(MAPITEMTYPE_INFO, 0, sizeof(Item), &Item);
	}

	// save images
	for(size_t i = 0; i < m_vpImages.size(); i++)
	{
		std::shared_ptr<CEditorImage> pImg = m_vpImages[i];

		// analyse the image for when saving (should be done when we load the image)
		// TODO!
		pImg->AnalyseTileFlags();

		CMapItemImage Item;
		Item.m_Version = 1;

		Item.m_Width = pImg->m_Width;
		Item.m_Height = pImg->m_Height;
		Item.m_External = pImg->m_External;
		Item.m_ImageName = Writer.AddDataString(pImg->m_aName);
		if(pImg->m_External)
		{
			Item.m_ImageData = -1;
		}
		else
		{
			dbg_assert(pImg->m_Format == CImageInfo::FORMAT_RGBA, "Embedded images must be in RGBA format");
			size_t ImageDataSize = 0;
			if(pImg->m_pData == nullptr || !pImg->DataSize(ImageDataSize) || ImageDataSize == 0 || !CheckedDatafileSize(ImageDataSize))
			{
				char aError[IO_MAX_PATH_LENGTH + 128];
				str_format(aError, sizeof(aError), Localize("Error: could not save because the data for image \"%s\" is invalid or too large.", "Editor"), pImg->m_aName);
				ErrorHandler(aError);
				return nullptr;
			}
			Item.m_ImageData = Writer.AddData(ImageDataSize, pImg->m_pData);
		}
		Writer.AddItem(MAPITEMTYPE_IMAGE, i, sizeof(Item), &Item);
	}

	// save sounds
	for(size_t i = 0; i < m_vpSounds.size(); i++)
	{
		std::shared_ptr<CEditorSound> pSound = m_vpSounds[i];

		CMapItemSound Item;
		Item.m_Version = 1;

		Item.m_External = 0;
		Item.m_SoundName = Writer.AddDataString(pSound->m_aName);
		if(pSound->m_pData == nullptr || pSound->m_DataSize == 0 || !CheckedDatafileSize(pSound->m_DataSize))
		{
			char aError[IO_MAX_PATH_LENGTH + 128];
			str_format(aError, sizeof(aError), Localize("Error: could not save because the data for sound \"%s\" is invalid or too large.", "Editor"), pSound->m_aName);
			ErrorHandler(aError);
			return nullptr;
		}
		Item.m_SoundData = Writer.AddData(pSound->m_DataSize, pSound->m_pData);
		// Value is not read in new versions, but we still need to write it for compatibility with old versions.
		Item.m_SoundDataSize = pSound->m_DataSize;

		Writer.AddItem(MAPITEMTYPE_SOUND, i, sizeof(Item), &Item);
	}

	// save layers
	int LayerCount = 0, GroupCount = 0;
	int AutomapperCount = 0;
	for(const auto &pGroup : m_vpGroups)
	{
		log_trace("editor/save", "Saving group");

		CMapItemGroup GItem;
		GItem.m_Version = 3;

		GItem.m_ParallaxX = pGroup->m_ParallaxX;
		GItem.m_ParallaxY = pGroup->m_ParallaxY;
		GItem.m_OffsetX = pGroup->m_OffsetX;
		GItem.m_OffsetY = pGroup->m_OffsetY;
		GItem.m_UseClipping = pGroup->m_UseClipping;
		GItem.m_ClipX = pGroup->m_ClipX;
		GItem.m_ClipY = pGroup->m_ClipY;
		GItem.m_ClipW = pGroup->m_ClipW;
		GItem.m_ClipH = pGroup->m_ClipH;
		GItem.m_StartLayer = LayerCount;
		GItem.m_NumLayers = 0;

		// save group name
		StrToInts(GItem.m_aName, std::size(GItem.m_aName), pGroup->m_aName);

		for(const std::shared_ptr<CLayer> &pLayer : pGroup->m_vpLayers)
		{
			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				log_trace("editor/save", "Saving tiles layer");
				std::shared_ptr<CLayerTiles> pLayerTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
				pLayerTiles->PrepareForSave();

				CMapItemLayerTilemap Item;
				Item.m_Version = 3;

				Item.m_Layer.m_Version = 0; // was previously uninitialized, do not rely on it being 0
				Item.m_Layer.m_Flags = pLayerTiles->m_Flags;
				Item.m_Layer.m_Type = pLayerTiles->m_Type;

				Item.m_Color = pLayerTiles->m_Color;
				Item.m_ColorEnv = pLayerTiles->m_ColorEnv;
				Item.m_ColorEnvOffset = pLayerTiles->m_ColorEnvOffset;

				Item.m_Width = pLayerTiles->m_Width;
				Item.m_Height = pLayerTiles->m_Height;
				// Item.m_Flags = pLayerTiles->m_Game ? TILESLAYERFLAG_GAME : 0;

				if(pLayerTiles->m_HasTele)
					Item.m_Flags = TILESLAYERFLAG_TELE;
				else if(pLayerTiles->m_HasSpeedup)
					Item.m_Flags = TILESLAYERFLAG_SPEEDUP;
				else if(pLayerTiles->m_HasFront)
					Item.m_Flags = TILESLAYERFLAG_FRONT;
				else if(pLayerTiles->m_HasSwitch)
					Item.m_Flags = TILESLAYERFLAG_SWITCH;
				else if(pLayerTiles->m_HasTune)
					Item.m_Flags = TILESLAYERFLAG_TUNE;
				else
					Item.m_Flags = pLayerTiles->m_HasGame ? TILESLAYERFLAG_GAME : 0;

				Item.m_Image = pLayerTiles->m_Image;

				// the following values were previously uninitialized, do not rely on them being -1 when unused
				Item.m_Tele = -1;
				Item.m_Speedup = -1;
				Item.m_Front = -1;
				Item.m_Switch = -1;
				Item.m_Tune = -1;

				size_t TileCount = 0;
				size_t TileDataSize = 0;
				if(!CheckedTileLayerCount(pLayerTiles->m_Width, pLayerTiles->m_Height, TileCount) || !CheckedDatafileArraySize(TileCount, sizeof(CTile), TileDataSize))
				{
					ErrorHandler(Localize("Error: could not save because the tile layer dimensions are invalid or too large.", "Editor"));
					return nullptr;
				}
				if(Item.m_Flags && !(pLayerTiles->m_HasGame))
				{
					CTile *pEmptyTiles = (CTile *)calloc(TileCount, sizeof(CTile));
					if(pEmptyTiles == nullptr)
					{
						ErrorHandler(Localize("Error: could not allocate temporary memory for the tile layer.", "Editor"));
						return nullptr;
					}
					Item.m_Data = Writer.AddData(TileDataSize, pEmptyTiles);
					free(pEmptyTiles);

					if(pLayerTiles->m_HasTele)
					{
						size_t DataSize = 0;
						if(!CheckedDatafileArraySize(TileCount, sizeof(CTeleTile), DataSize))
						{
							ErrorHandler(Localize("Error: could not save because the tele layer data is too large.", "Editor"));
							return nullptr;
						}
						Item.m_Tele = Writer.AddData(DataSize, std::static_pointer_cast<CLayerTele>(pLayerTiles)->m_pTeleTile);
					}
					else if(pLayerTiles->m_HasSpeedup)
					{
						size_t DataSize = 0;
						if(!CheckedDatafileArraySize(TileCount, sizeof(CSpeedupTile), DataSize))
						{
							ErrorHandler(Localize("Error: could not save because the speedup layer data is too large.", "Editor"));
							return nullptr;
						}
						Item.m_Speedup = Writer.AddData(DataSize, std::static_pointer_cast<CLayerSpeedup>(pLayerTiles)->m_pSpeedupTile);
					}
					else if(pLayerTiles->m_HasFront)
						Item.m_Front = Writer.AddData(TileDataSize, pLayerTiles->m_pTiles);
					else if(pLayerTiles->m_HasSwitch)
					{
						size_t DataSize = 0;
						if(!CheckedDatafileArraySize(TileCount, sizeof(CSwitchTile), DataSize))
						{
							ErrorHandler(Localize("Error: could not save because the switch layer data is too large.", "Editor"));
							return nullptr;
						}
						Item.m_Switch = Writer.AddData(DataSize, std::static_pointer_cast<CLayerSwitch>(pLayerTiles)->m_pSwitchTile);
					}
					else if(pLayerTiles->m_HasTune)
					{
						size_t DataSize = 0;
						if(!CheckedDatafileArraySize(TileCount, sizeof(CTuneTile), DataSize))
						{
							ErrorHandler(Localize("Error: could not save because the tune layer data is too large.", "Editor"));
							return nullptr;
						}
						Item.m_Tune = Writer.AddData(DataSize, std::static_pointer_cast<CLayerTune>(pLayerTiles)->m_pTuneTile);
					}
				}
				else
				{
					Item.m_Data = Writer.AddData(TileDataSize, pLayerTiles->m_pTiles);
				}

				// save layer name
				StrToInts(Item.m_aName, std::size(Item.m_aName), pLayerTiles->m_aName);

				// save item
				Writer.AddItem(MAPITEMTYPE_LAYER, LayerCount, sizeof(Item), &Item);

				// save auto mapper of each tile layer (not physics layer)
				if(!Item.m_Flags)
				{
					CMapItemAutomapperConfig ItemAutomapper;
					ItemAutomapper.m_Version = 1;
					ItemAutomapper.m_GroupId = GroupCount;
					ItemAutomapper.m_LayerId = GItem.m_NumLayers;
					ItemAutomapper.m_AutomapperConfig = pLayerTiles->m_AutomapperConfig;
					ItemAutomapper.m_AutomapperSeed = pLayerTiles->m_Seed;
					ItemAutomapper.m_Flags = 0;
					if(pLayerTiles->m_AutoAutomapper)
						ItemAutomapper.m_Flags |= CMapItemAutomapperConfig::FLAG_AUTOMATIC;

					Writer.AddItem(MAPITEMTYPE_AUTOMAPPER_CONFIG, AutomapperCount, sizeof(ItemAutomapper), &ItemAutomapper);
					AutomapperCount++;
				}
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				log_trace("editor/save", "Saving quads layer");
				std::shared_ptr<CLayerQuads> pLayerQuads = std::static_pointer_cast<CLayerQuads>(pLayer);
				CMapItemLayerQuads Item;
				Item.m_Version = 2;
				Item.m_Layer.m_Version = 0; // was previously uninitialized, do not rely on it being 0
				Item.m_Layer.m_Flags = pLayerQuads->m_Flags;
				Item.m_Layer.m_Type = pLayerQuads->m_Type;
				Item.m_Image = pLayerQuads->m_Image;

				Item.m_NumQuads = 0;
				Item.m_Data = -1;
				if(!pLayerQuads->m_vQuads.empty())
				{
					// add the data
					size_t DataSize = 0;
					if(!CheckedDatafileArraySize(pLayerQuads->m_vQuads.size(), sizeof(CQuad), DataSize) || pLayerQuads->m_vQuads.size() > (size_t)std::numeric_limits<int>::max())
					{
						ErrorHandler(Localize("Error: could not save because the quad layer data is too large.", "Editor"));
						return nullptr;
					}
					Item.m_NumQuads = pLayerQuads->m_vQuads.size();
					Item.m_Data = Writer.AddDataSwapped(DataSize, pLayerQuads->m_vQuads.data());
				}
				else
				{
					// add dummy data for backwards compatibility
					// this allows the layer to be loaded with an empty array since m_NumQuads is 0 while saving
					CQuad Dummy{};
					Item.m_Data = Writer.AddDataSwapped(sizeof(CQuad), &Dummy);
				}

				// save layer name
				StrToInts(Item.m_aName, std::size(Item.m_aName), pLayerQuads->m_aName);

				// save item
				Writer.AddItem(MAPITEMTYPE_LAYER, LayerCount, sizeof(Item), &Item);
			}
			else if(pLayer->m_Type == LAYERTYPE_SOUNDS)
			{
				log_trace("editor/save", "Saving sounds layer");
				std::shared_ptr<CLayerSounds> pLayerSounds = std::static_pointer_cast<CLayerSounds>(pLayer);
				CMapItemLayerSounds Item;
				Item.m_Version = 2;
				Item.m_Layer.m_Version = 0; // was previously uninitialized, do not rely on it being 0
				Item.m_Layer.m_Flags = pLayerSounds->m_Flags;
				Item.m_Layer.m_Type = pLayerSounds->m_Type;
				Item.m_Sound = pLayerSounds->m_Sound;

				Item.m_NumSources = 0;
				if(!pLayerSounds->m_vSources.empty())
				{
					// add the data
					size_t DataSize = 0;
					if(!CheckedDatafileArraySize(pLayerSounds->m_vSources.size(), sizeof(CSoundSource), DataSize) || pLayerSounds->m_vSources.size() > (size_t)std::numeric_limits<int>::max())
					{
						ErrorHandler(Localize("Error: could not save because the sound layer data is too large.", "Editor"));
						return nullptr;
					}
					Item.m_NumSources = pLayerSounds->m_vSources.size();
					Item.m_Data = Writer.AddDataSwapped(DataSize, pLayerSounds->m_vSources.data());
				}
				else
				{
					// add dummy data for backwards compatibility
					// this allows the layer to be loaded with an empty array since m_NumSources is 0 while saving
					CSoundSource Dummy{};
					Item.m_Data = Writer.AddDataSwapped(sizeof(CSoundSource), &Dummy);
				}

				// save layer name
				StrToInts(Item.m_aName, std::size(Item.m_aName), pLayerSounds->m_aName);

				// save item
				Writer.AddItem(MAPITEMTYPE_LAYER, LayerCount, sizeof(Item), &Item);
			}

			GItem.m_NumLayers++;
			LayerCount++;
		}

		Writer.AddItem(MAPITEMTYPE_GROUP, GroupCount, sizeof(GItem), &GItem);
		GroupCount++;
	}

	// save envelopes
	log_trace("editor/save", "Saving envelopes");
	std::vector<std::vector<CEnvPoint_runtime>> vvRuntimePoints;
	vvRuntimePoints.reserve(m_vpEnvelopes.size());
	for(const auto &pEnvelope : m_vpEnvelopes)
		vvRuntimePoints.push_back(pEnvelope->ExportPoints());
	int PointCount = 0;
	for(size_t e = 0; e < m_vpEnvelopes.size(); e++)
	{
		if(vvRuntimePoints[e].size() > (size_t)std::numeric_limits<int>::max() ||
			PointCount > std::numeric_limits<int>::max() - (int)vvRuntimePoints[e].size())
		{
			ErrorHandler(Localize("Error: Saving is not possible because there are too many envelope points.", "Editor"));
			return nullptr;
		}
		CMapItemEnvelope Item;
		Item.m_Version = 2;
		Item.m_Channels = m_vpEnvelopes[e]->GetChannels();
		Item.m_StartPoint = PointCount;
		Item.m_NumPoints = vvRuntimePoints[e].size();
		Item.m_Synchronized = m_vpEnvelopes[e]->m_Synchronized;
		StrToInts(Item.m_aName, std::size(Item.m_aName), m_vpEnvelopes[e]->m_aName);

		Writer.AddItem(MAPITEMTYPE_ENVELOPE, e, sizeof(Item), &Item);
		PointCount += Item.m_NumPoints;
		const auto ChannelData = m_vpEnvelopes[e]->SerializeChannels(vvRuntimePoints[e]);
		if(!CheckedDatafileSize(ChannelData.size() * sizeof(int)))
		{
			ErrorHandler(Localize("Error: Saving is not possible because there are too many envelope points.", "Editor"));
			return nullptr;
		}
		Writer.AddItem(MAPITEMTYPE_QM_ENVELOPE_CHANNELS, e, ChannelData.size() * sizeof(int), ChannelData.data());
	}

	// save points
	log_trace("editor/save", "Saving envelope points");
	bool BezierUsed = false;
	for(const auto &vPoints : vvRuntimePoints)
	{
		for(const auto &Point : vPoints)
		{
			if(Point.m_Curvetype == CURVETYPE_BEZIER)
			{
				BezierUsed = true;
				break;
			}
		}
		if(BezierUsed)
			break;
	}

	size_t EnvPointDataSize = 0;
	if(!CheckedDatafileArraySize((size_t)PointCount, sizeof(CEnvPoint), EnvPointDataSize))
	{
		ErrorHandler(Localize("Error: Saving is not possible because the envelope point data is too large.", "Editor"));
		return nullptr;
	}
	CEnvPoint *pPoints = (CEnvPoint *)calloc(std::max(PointCount, 1), sizeof(CEnvPoint));
	if(pPoints == nullptr)
	{
		ErrorHandler(Localize("Error: Failed to allocate memory for envelope points.", "Editor"));
		return nullptr;
	}
	CEnvPointBezier *pPointsBezier = nullptr;
	if(BezierUsed)
	{
		size_t EnvPointBezierDataSize = 0;
		if(!CheckedDatafileArraySize((size_t)PointCount, sizeof(CEnvPointBezier), EnvPointBezierDataSize))
		{
			free(pPoints);
			ErrorHandler(Localize("Error: Saving is not possible because the bezier envelope point data is too large.", "Editor"));
			return nullptr;
		}
		pPointsBezier = (CEnvPointBezier *)calloc(std::max(PointCount, 1), sizeof(CEnvPointBezier));
		if(pPointsBezier == nullptr)
		{
			free(pPoints);
			ErrorHandler(Localize("Error: Failed to allocate memory for bezier envelope points.", "Editor"));
			return nullptr;
		}
	}
	PointCount = 0;

	for(const auto &vPoints : vvRuntimePoints)
	{
		const CEnvPoint_runtime *pPrevPoint = nullptr;
		for(const auto &Point : vPoints)
		{
			mem_copy(&pPoints[PointCount], &Point, sizeof(CEnvPoint));
			if(pPointsBezier != nullptr)
			{
				if(Point.m_Curvetype == CURVETYPE_BEZIER)
				{
					mem_copy(&pPointsBezier[PointCount].m_aOutTangentDeltaX, &Point.m_Bezier.m_aOutTangentDeltaX, sizeof(Point.m_Bezier.m_aOutTangentDeltaX));
					mem_copy(&pPointsBezier[PointCount].m_aOutTangentDeltaY, &Point.m_Bezier.m_aOutTangentDeltaY, sizeof(Point.m_Bezier.m_aOutTangentDeltaY));
				}
				if(pPrevPoint != nullptr && pPrevPoint->m_Curvetype == CURVETYPE_BEZIER)
				{
					mem_copy(&pPointsBezier[PointCount].m_aInTangentDeltaX, &Point.m_Bezier.m_aInTangentDeltaX, sizeof(Point.m_Bezier.m_aInTangentDeltaX));
					mem_copy(&pPointsBezier[PointCount].m_aInTangentDeltaY, &Point.m_Bezier.m_aInTangentDeltaY, sizeof(Point.m_Bezier.m_aInTangentDeltaY));
				}
			}
			PointCount++;
			pPrevPoint = &Point;
		}
	}

	Writer.AddItem(MAPITEMTYPE_ENVPOINTS, 0, EnvPointDataSize, pPoints);
	free(pPoints);

	if(pPointsBezier != nullptr)
	{
		size_t EnvPointBezierDataSize = 0;
		if(!CheckedDatafileArraySize((size_t)PointCount, sizeof(CEnvPointBezier), EnvPointBezierDataSize))
		{
			free(pPointsBezier);
			ErrorHandler(Localize("Error: Saving is not possible because the bezier envelope point data is too large.", "Editor"));
			return nullptr;
		}
		Writer.AddItem(MAPITEMTYPE_ENVPOINTS_BEZIER, 0, EnvPointBezierDataSize, pPointsBezier);
		free(pPointsBezier);
	}

	// 候选准备完成后才交给统一的登记和投递入口。
	return std::make_shared<CDataFileWriterFinishJob>(m_pEditor->Storage(), this, pFilename, aFilenameTmp, std::move(Writer));
}

bool CEditorMap::PerformPreSaveSanityChecks(const FErrorHandler &ErrorHandler)
{
	bool Success = true;
	char aErrorMessage[256];

	for(const std::shared_ptr<CEditorImage> &pImage : m_vpImages)
	{
		if(!pImage->m_External && pImage->m_pData == nullptr)
		{
			str_format(aErrorMessage, sizeof(aErrorMessage), Localize("Error: Saving is not possible because the image '%s' could not be loaded. Remove or replace this image.", "Editor"), pImage->m_aName);
			ErrorHandler(aErrorMessage);
			Success = false;
		}
	}

	for(const std::shared_ptr<CEditorSound> &pSound : m_vpSounds)
	{
		if(pSound->m_pData == nullptr)
		{
			str_format(aErrorMessage, sizeof(aErrorMessage), Localize("Error: Saving is not possible because the sound '%s' could not be loaded. Remove or replace this sound.", "Editor"), pSound->m_aName);
			ErrorHandler(aErrorMessage);
			Success = false;
		}
	}

	return Success;
}

bool CEditorMap::Load(const char *pFilename, int StorageType, const FErrorHandler &ErrorHandler, bool DeferLargeImages)
{
	std::unique_ptr<IEngineMap> pMap(CreateEngineMap(Editor()->Storage()));
	if(!pMap->Load(pFilename, StorageType))
	{
		ErrorHandler(Localize("Error: Failed to open map file. See local console for details.", "Editor"));
		return false;
	}

	auto InfoItems = EditorMapLoad::ReadInfoItems(*pMap);
	if(!InfoItems)
	{
		ErrorHandler(Localize("Error: Failed to open map file. See local console for details.", "Editor"));
		return false;
	}
	const auto Resources = EditorMapLoad::ReadResourceItems(*pMap);
	if(!Resources)
	{
		ErrorHandler(Localize("Error: Failed to open map file. See local console for details.", "Editor"));
		return false;
	}
	if(!EditorMapLoad::ValidateEnvelopeItems(*pMap))
	{
		ErrorHandler(Localize("Error: Failed to open map file. See local console for details.", "Editor"));
		return false;
	}

	Clean();

	// load map info
	if(InfoItems->m_Info)
	{
		const CMapItemInfo *pItem = &*InfoItems->m_Info;
		const auto &&ReadStringInfo = [&](int Index, char *pBuffer, size_t BufferSize, const char *pErrorContext) {
			const char *pStr = pMap->GetDataString(Index);
			if(pStr == nullptr)
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to read %s from map info.", "Editor"), pErrorContext);
				ErrorHandler(aBuf);
				pBuffer[0] = '\0';
			}
			else
			{
				str_copy(pBuffer, pStr, BufferSize);
			}
		};

		ReadStringInfo(pItem->m_Author, m_MapInfo.m_aAuthor, sizeof(m_MapInfo.m_aAuthor), Localize("author", "Editor"));
		ReadStringInfo(pItem->m_MapVersion, m_MapInfo.m_aVersion, sizeof(m_MapInfo.m_aVersion), Localize("version", "Editor"));
		ReadStringInfo(pItem->m_Credits, m_MapInfo.m_aCredits, sizeof(m_MapInfo.m_aCredits), Localize("credits", "Editor"));
		ReadStringInfo(pItem->m_License, m_MapInfo.m_aLicense, sizeof(m_MapInfo.m_aLicense), Localize("license", "Editor"));
	}
	m_vSettings = std::move(InfoItems->m_vSettings);

	// load images
	{
		for(int i = 0; i < static_cast<int>(Resources->m_vImages.size()); i++)
		{
			const CMapItemImage_v2 *pItem = &Resources->m_vImages[i];

			// copy base info
			std::shared_ptr<CEditorImage> pImg = std::make_shared<CEditorImage>(this);
			pImg->m_External = pItem->m_External;

			const char *pName = pMap->GetDataString(pItem->m_ImageName);
			if(pName == nullptr || pName[0] == '\0')
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to read name of image %d.", "Editor"), i);
				ErrorHandler(aBuf);
			}
			else
				str_copy(pImg->m_aName, pName);

			if(pItem->m_Version > 1 && pItem->m_MustBe1 != 1)
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Error: Unsupported image type of image %d '%s'.", "Editor"), i, pImg->m_aName);
				ErrorHandler(aBuf);
			}

			if(pImg->m_External || (pItem->m_Version > 1 && pItem->m_MustBe1 != 1))
			{
				char aBuf[IO_MAX_PATH_LENGTH];
				str_format(aBuf, sizeof(aBuf), "mapres/%s.png", pImg->m_aName);

				// load external
				CImageInfo ImgInfo;
				if(m_pEditor->Graphics()->LoadPng(ImgInfo, aBuf, IStorage::TYPE_ALL))
				{
					pImg->m_Width = ImgInfo.m_Width;
					pImg->m_Height = ImgInfo.m_Height;
					pImg->m_Format = ImgInfo.m_Format;
					pImg->m_pData = ImgInfo.m_pData;
					if(!ConvertToRgba(*pImg) && (pImg->m_pData == nullptr || pImg->m_Format != CImageInfo::FORMAT_RGBA))
					{
						str_format(aBuf, sizeof(aBuf), Localize("Error: could not convert external image \"%s\".", "Editor"), pImg->m_aName);
						ErrorHandler(aBuf);
						continue;
					}

					int TextureLoadFlag = m_pEditor->Graphics()->TextureLoadFlags();
					if(pImg->m_Width % 16 != 0 || pImg->m_Height % 16 != 0)
						TextureLoadFlag = 0;
					pImg->m_External = 1;
					pImg->m_Texture = m_pEditor->Graphics()->LoadTextureRaw(*pImg, TextureLoadFlag, aBuf);
				}
				else
				{
					str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to load external image '%s'.", "Editor"), pImg->m_aName);
					ErrorHandler(aBuf);
				}
			}
			else
			{
				pImg->m_Width = pItem->m_Width;
				pImg->m_Height = pItem->m_Height;
				pImg->m_Format = CImageInfo::FORMAT_RGBA;

				// 普通图同步复制；超大内嵌图只登记 worker 任务，主线程继续加载图层。
				size_t DataSize = 0;
				const int FileDataSize = pMap->GetDataSize(pItem->m_ImageData);
				if(FileDataSize <= 0 || !pImg->DataSize(DataSize) || (size_t)FileDataSize < DataSize)
				{
					char aBuf[IO_MAX_PATH_LENGTH];
					str_format(aBuf, sizeof(aBuf), Localize("Error: could not read embedded image \"%s\".", "Editor"), pImg->m_aName);
					ErrorHandler(aBuf);
					pImg->m_External = 1;
					pImg->m_Width = 0;
					pImg->m_Height = 0;
					pImg->m_Format = CImageInfo::FORMAT_UNDEFINED;
				}
				else
				{
					bool Deferred = false;
					if(DeferLargeImages && DataSize <= EDITOR_DEFERRED_IMAGE_MAX_BYTES &&
						(pImg->m_Width > EDITOR_DEFERRED_IMAGE_MAX_DIMENSION || pImg->m_Height > EDITOR_DEFERRED_IMAGE_MAX_DIMENSION))
					{
						try
						{
							auto pJob = std::make_shared<CEditorImageDecodeJob>(m_pEditor->Storage(), pFilename, StorageType, pItem->m_ImageData, pImg->m_Width, pImg->m_Height, EDITOR_DEFERRED_IMAGE_MAX_DIMENSION);
							if(m_pEditor->Engine() != nullptr && m_pEditor->Engine()->TryAddJob(pJob))
							{
								pImg->m_pDecodeJob = std::move(pJob);
								Deferred = true;
								log_info("editor/load", "deferred image '%s' (%zux%zu) to worker", pImg->m_aName, pImg->m_Width, pImg->m_Height);
							}
						}
						catch(const std::bad_alloc &)
						{
						}
						catch(const std::length_error &)
						{
						}
					}
					if(!Deferred)
					{
						void *pData = pMap->GetData(pItem->m_ImageData);
						if(pData == nullptr)
						{
							char aBuf[IO_MAX_PATH_LENGTH];
							str_format(aBuf, sizeof(aBuf), Localize("Error: could not read embedded image \"%s\".", "Editor"), pImg->m_aName);
							ErrorHandler(aBuf);
							pImg->m_External = 1;
							pImg->m_Width = 0;
							pImg->m_Height = 0;
							pImg->m_Format = CImageInfo::FORMAT_UNDEFINED;
						}
						else
						{
							pImg->m_pData = static_cast<uint8_t *>(malloc(DataSize));
							if(pImg->m_pData == nullptr)
							{
								char aBuf[IO_MAX_PATH_LENGTH];
								str_format(aBuf, sizeof(aBuf), Localize("Error: could not allocate memory for embedded image \"%s\".", "Editor"), pImg->m_aName);
								ErrorHandler(aBuf);
								pImg->m_External = 1;
								pImg->m_Width = 0;
								pImg->m_Height = 0;
								pImg->m_Format = CImageInfo::FORMAT_UNDEFINED;
							}
							else
							{
								mem_copy(pImg->m_pData, pData, DataSize);
								int TextureLoadFlag = m_pEditor->Graphics()->TextureLoadFlags();
								if(pImg->m_Width % 16 != 0 || pImg->m_Height % 16 != 0)
									TextureLoadFlag = 0;
								pImg->m_Texture = m_pEditor->Graphics()->LoadTextureRaw(*pImg, TextureLoadFlag, pImg->m_aName);
							}
						}
					}
				}
			}

			// load auto mapper file
			pImg->m_Automapper.Load(pImg->m_aName);

			m_vpImages.push_back(pImg);

			// unload image
			pMap->UnloadData(pItem->m_ImageData);
			pMap->UnloadData(pItem->m_ImageName);
		}
	}

	// load sounds
	{
		for(size_t i = 0; i < Resources->m_vSounds.size(); i++)
		{
			const CMapItemSound *pItem = &Resources->m_vSounds[i];

			// copy base info
			std::shared_ptr<CEditorSound> pSound = std::make_shared<CEditorSound>(this);

			const char *pName = pMap->GetDataString(pItem->m_SoundName);
			if(pName == nullptr || pName[0] == '\0')
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to read name of sound %d.", "Editor"), static_cast<int>(i));
				ErrorHandler(aBuf);
			}
			else
				str_copy(pSound->m_aName, pName);

			if(pItem->m_External)
			{
				char aBuf[IO_MAX_PATH_LENGTH];
				str_format(aBuf, sizeof(aBuf), "mapres/%s.opus", pSound->m_aName);

				// load external
				if(m_pEditor->Storage()->ReadFile(aBuf, IStorage::TYPE_ALL, &pSound->m_pData, &pSound->m_DataSize))
				{
					pSound->m_SoundId = m_pEditor->Sound()->LoadOpusFromMem(pSound->m_pData, pSound->m_DataSize, true, pSound->m_aName);
				}
				else
				{
					str_format(aBuf, sizeof(aBuf), Localize("Error: Failed to load external sound '%s'.", "Editor"), pSound->m_aName);
					ErrorHandler(aBuf);
				}
			}
			else
			{
				void *pData = pMap->GetData(pItem->m_SoundData);
				const int SoundDataSize = pMap->GetDataSize(pItem->m_SoundData);
				if(pData == nullptr || SoundDataSize <= 0)
				{
					char aBuf[IO_MAX_PATH_LENGTH];
					str_format(aBuf, sizeof(aBuf), Localize("Error: could not read embedded sound \"%s\".", "Editor"), pSound->m_aName);
					ErrorHandler(aBuf);
				}
				else
				{
					pSound->m_DataSize = SoundDataSize;
					pSound->m_pData = malloc(pSound->m_DataSize);
					if(pSound->m_pData == nullptr)
					{
						char aBuf[IO_MAX_PATH_LENGTH];
						str_format(aBuf, sizeof(aBuf), Localize("Error: could not allocate memory for embedded sound \"%s\".", "Editor"), pSound->m_aName);
						ErrorHandler(aBuf);
						pSound->m_DataSize = 0;
					}
					else
					{
						mem_copy(pSound->m_pData, pData, pSound->m_DataSize);
						pSound->m_SoundId = m_pEditor->Sound()->LoadOpusFromMem(pSound->m_pData, pSound->m_DataSize, true, pSound->m_aName);
					}
				}
			}

			m_vpSounds.push_back(pSound);

			// unload sound
			pMap->UnloadData(pItem->m_SoundData);
			pMap->UnloadData(pItem->m_SoundName);
		}
	}

	// load groups
	{
		int LayersStart, LayersNum;
		pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersNum);

		int Start, Num;
		pMap->GetType(MAPITEMTYPE_GROUP, &Start, &Num);

		for(int g = 0; g < Num; g++)
		{
			CMapItemGroup *pGItem = (CMapItemGroup *)pMap->GetItem(Start + g);

			if(pGItem->m_Version < 1 || pGItem->m_Version > 3)
				continue;

			std::shared_ptr<CLayerGroup> pGroup = NewGroup();
			pGroup->m_ParallaxX = pGItem->m_ParallaxX;
			pGroup->m_ParallaxY = pGItem->m_ParallaxY;
			pGroup->m_OffsetX = pGItem->m_OffsetX;
			pGroup->m_OffsetY = pGItem->m_OffsetY;

			if(pGItem->m_Version >= 2)
			{
				pGroup->m_UseClipping = pGItem->m_UseClipping;
				pGroup->m_ClipX = pGItem->m_ClipX;
				pGroup->m_ClipY = pGItem->m_ClipY;
				pGroup->m_ClipW = pGItem->m_ClipW;
				pGroup->m_ClipH = pGItem->m_ClipH;
			}

			// load group name
			if(pGItem->m_Version >= 3)
				IntsToStr(pGItem->m_aName, std::size(pGItem->m_aName), pGroup->m_aName, std::size(pGroup->m_aName));

			for(int l = 0; l < pGItem->m_NumLayers; l++)
			{
				CMapItemLayer *pLayerItem = (CMapItemLayer *)pMap->GetItem(LayersStart + pGItem->m_StartLayer + l);
				if(!pLayerItem || !EditorMapLoad::ImportsLayer(*pMap, LayersStart + pGItem->m_StartLayer + l))
					continue;

				if(pLayerItem->m_Type == LAYERTYPE_TILES)
				{
					CMapItemLayerTilemap *pTilemapItem = (CMapItemLayerTilemap *)pLayerItem;

					std::shared_ptr<CLayerTiles> pTiles;
					if(pTilemapItem->m_Flags & TILESLAYERFLAG_GAME)
					{
						pTiles = std::make_shared<CLayerGame>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeGameLayer(pTiles);
						MakeGameGroup(pGroup);
					}
					else if(pTilemapItem->m_Flags & TILESLAYERFLAG_TELE)
					{
						pTiles = std::make_shared<CLayerTele>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeTeleLayer(pTiles);
					}
					else if(pTilemapItem->m_Flags & TILESLAYERFLAG_SPEEDUP)
					{
						pTiles = std::make_shared<CLayerSpeedup>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeSpeedupLayer(pTiles);
					}
					else if(pTilemapItem->m_Flags & TILESLAYERFLAG_FRONT)
					{
						pTiles = std::make_shared<CLayerFront>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeFrontLayer(pTiles);
					}
					else if(pTilemapItem->m_Flags & TILESLAYERFLAG_SWITCH)
					{
						pTiles = std::make_shared<CLayerSwitch>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeSwitchLayer(pTiles);
					}
					else if(pTilemapItem->m_Flags & TILESLAYERFLAG_TUNE)
					{
						pTiles = std::make_shared<CLayerTune>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						MakeTuneLayer(pTiles);
					}
					else
					{
						pTiles = std::make_shared<CLayerTiles>(this, pTilemapItem->m_Width, pTilemapItem->m_Height);
						pTiles->m_Color = pTilemapItem->m_Color;
						pTiles->m_ColorEnv = pTilemapItem->m_ColorEnv;
						pTiles->m_ColorEnvOffset = pTilemapItem->m_ColorEnvOffset;
					}

					pTiles->m_Flags = pLayerItem->m_Flags;

					pGroup->AddLayer(pTiles);
					pTiles->m_Image = pTilemapItem->m_Image;

					// validate image index
					if(pTiles->m_Image < -1 || pTiles->m_Image >= (int)m_vpImages.size())
					{
						pTiles->m_Image = -1;
					}

					// load layer name
					if(pTilemapItem->m_Version >= 3)
						IntsToStr(pTilemapItem->m_aName, std::size(pTilemapItem->m_aName), pTiles->m_aName, std::size(pTiles->m_aName));

					if(pTiles->m_HasTele)
					{
						CTeleTile *pLayerTeleTiles = std::static_pointer_cast<CLayerTele>(pTiles)->m_pTeleTile;
						if(MapRenderItems::CopyTileData<CTeleTile>(*pMap, pTilemapItem->m_Tele,
							   {pLayerTeleTiles, static_cast<size_t>(pTiles->m_Width) * pTiles->m_Height}))
						{
							for(int i = 0; i < pTiles->m_Width * pTiles->m_Height; i++)
							{
								if(IsValidTeleTile(pLayerTeleTiles[i].m_Type))
									pTiles->m_pTiles[i].m_Index = pLayerTeleTiles[i].m_Type;
								else
									pTiles->m_pTiles[i].m_Index = 0;
							}
						}
						pMap->UnloadData(pTilemapItem->m_Tele);
					}
					else if(pTiles->m_HasSpeedup)
					{
						CSpeedupTile *pLayerSpeedupTiles = std::static_pointer_cast<CLayerSpeedup>(pTiles)->m_pSpeedupTile;
						if(MapRenderItems::CopyTileData<CSpeedupTile>(*pMap, pTilemapItem->m_Speedup,
							   {pLayerSpeedupTiles, static_cast<size_t>(pTiles->m_Width) * pTiles->m_Height}))
						{
							for(int i = 0; i < pTiles->m_Width * pTiles->m_Height; i++)
							{
								if(IsValidSpeedupTile(pLayerSpeedupTiles[i].m_Type) && pLayerSpeedupTiles[i].m_Force > 0)
									pTiles->m_pTiles[i].m_Index = pLayerSpeedupTiles[i].m_Type;
								else
									pTiles->m_pTiles[i].m_Index = 0;
							}
						}

						pMap->UnloadData(pTilemapItem->m_Speedup);
					}
					else if(pTiles->m_HasFront)
					{
						const void *pData = pMap->GetData(pTilemapItem->m_Front);
						if(pData != nullptr)
						{
							mem_copy(pTiles->m_pTiles, pData, (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CTile));
						}
						pMap->UnloadData(pTilemapItem->m_Front);
					}
					else if(pTiles->m_HasSwitch)
					{
						void *pSwitchData = pMap->GetData(pTilemapItem->m_Switch);
						unsigned int Size = pMap->GetDataSize(pTilemapItem->m_Switch);
						if(pSwitchData != nullptr && Size >= (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CSwitchTile))
						{
							CSwitchTile *pLayerSwitchTiles = std::static_pointer_cast<CLayerSwitch>(pTiles)->m_pSwitchTile;
							mem_copy(pLayerSwitchTiles, pSwitchData, (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CSwitchTile));

							for(int i = 0; i < pTiles->m_Width * pTiles->m_Height; i++)
							{
								if(((pLayerSwitchTiles[i].m_Type > (ENTITY_CRAZY_SHOTGUN + ENTITY_OFFSET) && pLayerSwitchTiles[i].m_Type < (ENTITY_DRAGGER_WEAK + ENTITY_OFFSET)) || pLayerSwitchTiles[i].m_Type == (ENTITY_LASER_O_FAST + 1 + ENTITY_OFFSET)))
									continue;
								else if(pLayerSwitchTiles[i].m_Type >= (ENTITY_ARMOR_1 + ENTITY_OFFSET) && pLayerSwitchTiles[i].m_Type <= (ENTITY_DOOR + ENTITY_OFFSET))
								{
									pTiles->m_pTiles[i].m_Index = pLayerSwitchTiles[i].m_Type;
									pTiles->m_pTiles[i].m_Flags = pLayerSwitchTiles[i].m_Flags;
									continue;
								}

								if(IsValidSwitchTile(pLayerSwitchTiles[i].m_Type))
								{
									pTiles->m_pTiles[i].m_Index = pLayerSwitchTiles[i].m_Type;
									pTiles->m_pTiles[i].m_Flags = pLayerSwitchTiles[i].m_Flags;
								}
							}
						}
						pMap->UnloadData(pTilemapItem->m_Switch);
					}
					else if(pTiles->m_HasTune)
					{
						void *pTuneData = pMap->GetData(pTilemapItem->m_Tune);
						unsigned int Size = pMap->GetDataSize(pTilemapItem->m_Tune);
						if(pTuneData != nullptr && Size >= (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CTuneTile))
						{
							CTuneTile *pLayerTuneTiles = std::static_pointer_cast<CLayerTune>(pTiles)->m_pTuneTile;
							mem_copy(pLayerTuneTiles, pTuneData, (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CTuneTile));

							for(int i = 0; i < pTiles->m_Width * pTiles->m_Height; i++)
							{
								if(IsValidTuneTile(pLayerTuneTiles[i].m_Type))
									pTiles->m_pTiles[i].m_Index = pLayerTuneTiles[i].m_Type;
								else
									pTiles->m_pTiles[i].m_Index = 0;
							}
						}
						pMap->UnloadData(pTilemapItem->m_Tune);
					}
					else // regular tile layer or game layer
					{
						const void *pData = pMap->GetData(pTilemapItem->m_Data);
						if(pData != nullptr)
						{
							mem_copy(pTiles->m_pTiles, pData, (size_t)pTiles->m_Width * pTiles->m_Height * sizeof(CTile));
						}
						pMap->UnloadData(pTilemapItem->m_Data);
					}
				}
				else if(pLayerItem->m_Type == LAYERTYPE_QUADS)
				{
					const CMapItemLayerQuads *pQuadsItem = (CMapItemLayerQuads *)pLayerItem;

					std::shared_ptr<CLayerQuads> pQuads = std::make_shared<CLayerQuads>(this);
					pQuads->m_Flags = pLayerItem->m_Flags;
					pQuads->m_Image = pQuadsItem->m_Image;

					// validate image index
					if(pQuads->m_Image < -1 || pQuads->m_Image >= (int)m_vpImages.size())
					{
						pQuads->m_Image = -1;
					}

					// load layer name
					if(pQuadsItem->m_Version >= 2)
						IntsToStr(pQuadsItem->m_aName, std::size(pQuadsItem->m_aName), pQuads->m_aName, std::size(pQuads->m_aName));

					if(pQuadsItem->m_NumQuads > 0)
					{
						const auto Quads = MapRenderItems::QuadData(*pMap, *pQuadsItem);
						if(!Quads.empty())
						{
							pQuads->m_vQuads.assign(Quads.begin(), Quads.end());
						}
						else
						{
							char aBuf[128];
							str_format(aBuf, sizeof(aBuf), "Error: Failed to read quads of layer %d.", l);
							ErrorHandler(aBuf);
						}
						pMap->UnloadData(pQuadsItem->m_Data);
					}

					pGroup->AddLayer(pQuads);
				}
				else if(pLayerItem->m_Type == LAYERTYPE_SOUNDS)
				{
					const auto SoundsItem = MapRenderItems::ReadSoundLayer(*pMap, LayersStart + pGItem->m_StartLayer + l);
					if(!SoundsItem || SoundsItem->m_Version < 1 || SoundsItem->m_Version > 2)
						continue;

					std::shared_ptr<CLayerSounds> pSounds = std::make_shared<CLayerSounds>(this);
					pSounds->m_Flags = pLayerItem->m_Flags;
					pSounds->m_Sound = SoundsItem->m_Sound;

					// validate sound index
					if(pSounds->m_Sound < -1 || pSounds->m_Sound >= (int)m_vpSounds.size())
					{
						pSounds->m_Sound = -1;
					}

					// load layer name
					IntsToStr(SoundsItem->m_aName, std::size(SoundsItem->m_aName), pSounds->m_aName, std::size(pSounds->m_aName));

					// load data
					if(SoundsItem->m_NumSources > 0)
					{
						const auto Sources = MapRenderItems::ReadDataItems<CSoundSource>(*pMap, SoundsItem->m_Data, SoundsItem->m_NumSources);
						if(!Sources.empty())
						{
							pSounds->m_vSources.assign(Sources.begin(), Sources.end());
						}
						else
						{
							char aBuf[128];
							str_format(aBuf, sizeof(aBuf), "Error: Failed to read sound sources of layer %d.", l);
							ErrorHandler(aBuf);
						}
						pMap->UnloadData(SoundsItem->m_Data);
					}

					pGroup->AddLayer(pSounds);
				}
				else if(pLayerItem->m_Type == LAYERTYPE_SOUNDS_DEPRECATED)
				{
					// compatibility with old sound layers
					const auto SoundsItem = MapRenderItems::ReadSoundLayer(*pMap, LayersStart + pGItem->m_StartLayer + l);
					if(!SoundsItem || SoundsItem->m_Version < 1 || SoundsItem->m_Version > 2)
						continue;

					std::shared_ptr<CLayerSounds> pSounds = std::make_shared<CLayerSounds>(this);
					pSounds->m_Flags = pLayerItem->m_Flags;
					pSounds->m_Sound = SoundsItem->m_Sound;

					// validate sound index
					if(pSounds->m_Sound < -1 || pSounds->m_Sound >= (int)m_vpSounds.size())
					{
						pSounds->m_Sound = -1;
					}

					// load layer name
					IntsToStr(SoundsItem->m_aName, std::size(SoundsItem->m_aName), pSounds->m_aName, std::size(pSounds->m_aName));

					pGroup->AddLayer(pSounds);

					// load data
					if(SoundsItem->m_NumSources > 0)
					{
						const auto Sources = MapRenderItems::ReadDataItems<CSoundSourceDeprecated>(*pMap, SoundsItem->m_Data, SoundsItem->m_NumSources);
						if(Sources.empty())
						{
							char aBuf[128];
							str_format(aBuf, sizeof(aBuf), "Error: Failed to read sound sources of layer %d.", l);
							ErrorHandler(aBuf);
						}
						else
						{
							pSounds->m_vSources.reserve(Sources.size());
							for(const auto &Source : Sources)
								pSounds->m_vSources.push_back(EditorMapLoad::ConvertLegacySoundSource(Source));
						}

						pMap->UnloadData(SoundsItem->m_Data);
					}
				}
			}
		}
	}

	// load envelopes
	{
		const CMapBasedEnvelopePointAccess EnvelopePoints(pMap.get());

		int EnvelopeStart, EnvelopeNum;
		pMap->GetType(MAPITEMTYPE_ENVELOPE, &EnvelopeStart, &EnvelopeNum);
		for(int EnvelopeIndex = 0; EnvelopeIndex < EnvelopeNum; EnvelopeIndex++)
		{
			const auto Item = MapRenderItems::ReadEnvelope(*pMap, EnvelopeStart + EnvelopeIndex);
			if(!Item)
				continue;
			const CMapItemEnvelope *pItem = &*Item;
			int Channels = pItem->m_Channels;
			if(Channels <= 0 || Channels == 2 || Channels > CEnvPoint::MAX_CHANNELS)
			{
				// Fall back to showing all channels if the number of channels is unsupported
				Channels = CEnvPoint::MAX_CHANNELS;
			}
			if(Channels != pItem->m_Channels)
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Error: Envelope %d had an invalid number of channels, %d, which was changed to %d.", "Editor"), EnvelopeIndex, pItem->m_Channels, Channels);
				ErrorHandler(aBuf);
			}

			std::shared_ptr<CEnvelope> pEnvelope = std::make_shared<CEnvelope>(Channels);
			std::vector<CEnvPoint_runtime> vRuntimePoints(pItem->m_NumPoints);
			for(int PointIndex = 0; PointIndex < pItem->m_NumPoints; PointIndex++)
			{
				const CEnvPoint *pPoint = EnvelopePoints.GetPoint(pItem->m_StartPoint + PointIndex);
				if(pPoint != nullptr)
					mem_copy(&vRuntimePoints[PointIndex], pPoint, sizeof(CEnvPoint));
				const CEnvPointBezier *pPointBezier = EnvelopePoints.GetBezier(pItem->m_StartPoint + PointIndex);
				if(pPointBezier != nullptr)
					mem_copy(&vRuntimePoints[PointIndex].m_Bezier, pPointBezier, sizeof(CEnvPointBezier));
			}
			pEnvelope->ImportPoints(vRuntimePoints);
			const int ChannelsItem = pMap->FindItemIndex(MAPITEMTYPE_QM_ENVELOPE_CHANNELS, EnvelopeIndex);
			if(ChannelsItem >= 0)
			{
				const int DataSize = pMap->GetItemSize(ChannelsItem);
				const auto *pData = static_cast<const int *>(pMap->GetItem(ChannelsItem));
				if(DataSize >= 0 && DataSize % sizeof(int) == 0)
					pEnvelope->DeserializeChannels(pData, DataSize / sizeof(int), vRuntimePoints);
			}

			if(pItem->m_aName[0] != -1) // compatibility with old maps
				IntsToStr(pItem->m_aName, std::size(pItem->m_aName), pEnvelope->m_aName, std::size(pEnvelope->m_aName));
			m_vpEnvelopes.push_back(pEnvelope);
			if(pItem->m_Version >= 2)
				pEnvelope->m_Synchronized = pItem->m_Synchronized;
		}
	}

	// load automapper configurations
	{
		for(const auto &Item : Resources->m_vAutoMapperConfigs)
		{
			const CMapItemAutomapperConfig *pItem = &Item;
			if(pItem->m_Version == 1)
			{
				if(pItem->m_GroupId >= 0 && (size_t)pItem->m_GroupId < m_vpGroups.size() &&
					pItem->m_LayerId >= 0 && (size_t)pItem->m_LayerId < m_vpGroups[pItem->m_GroupId]->m_vpLayers.size())
				{
					std::shared_ptr<CLayer> pLayer = m_vpGroups[pItem->m_GroupId]->m_vpLayers[pItem->m_LayerId];
					if(pLayer->m_Type == LAYERTYPE_TILES)
					{
						std::shared_ptr<CLayerTiles> pTiles = std::static_pointer_cast<CLayerTiles>(m_vpGroups[pItem->m_GroupId]->m_vpLayers[pItem->m_LayerId]);
						// only load auto mappers for tile layers (not physics layers)
						if(!(pTiles->m_HasGame || pTiles->m_HasTele || pTiles->m_HasSpeedup ||
							   pTiles->m_HasFront || pTiles->m_HasSwitch || pTiles->m_HasTune))
						{
							pTiles->m_AutomapperConfig = pItem->m_AutomapperConfig;
							pTiles->m_Seed = pItem->m_AutomapperSeed;
							pTiles->m_AutoAutomapper = !!(pItem->m_Flags & CMapItemAutomapperConfig::FLAG_AUTOMATIC);
						}
					}
				}
			}
		}
	}

	str_copy(m_aFilename, pFilename);

	CheckIntegrity();
	PerformSanityChecks(ErrorHandler);

	SortImages();
	SelectGameLayer();

	ResetModifiedState();
	return true;
}

void CEditorMap::UpdateDeferredImages()
{
	for(const auto &pImg : m_vpImages)
	{
		if(!pImg->m_pDecodeJob)
			continue;

		const auto pJob = pImg->m_pDecodeJob;
		const IJob::EJobState State = pJob->State();
		if(State == IJob::STATE_QUEUED || State == IJob::STATE_RUNNING)
			continue;

		if(State == IJob::STATE_DONE && !pJob->m_Failed && pJob->m_FullImage.m_pData != nullptr)
		{
			pImg->m_pData = pJob->m_FullImage.m_pData;
			pJob->m_FullImage.m_pData = nullptr;
			pImg->m_Width = pJob->m_FullImage.m_Width;
			pImg->m_Height = pJob->m_FullImage.m_Height;
			pImg->m_Format = pJob->m_FullImage.m_Format;
			log_info("editor/load", "deferred image '%s' ready", pImg->m_aName);

			if(pJob->m_TextureImage.m_pData != nullptr)
			{
				try
				{
					int TextureLoadFlag = m_pEditor->Graphics()->TextureLoadFlags();
					if(pJob->m_TextureImage.m_Width % 16 != 0 || pJob->m_TextureImage.m_Height % 16 != 0)
						TextureLoadFlag = 0;
					pImg->m_Texture = m_pEditor->Graphics()->LoadTextureRaw(pJob->m_TextureImage, TextureLoadFlag, pImg->m_aName);
				}
				catch(const std::bad_alloc &)
				{
					log_error("editor/load", "Not enough memory to upload deferred image '%s'.", pImg->m_aName);
				}
				catch(const std::length_error &)
				{
					log_error("editor/load", "Deferred image '%s' texture upload was rejected.", pImg->m_aName);
				}
			}
			else
			{
				log_error("editor/load", "Deferred image '%s' decoded, but its render texture could not be scaled.", pImg->m_aName);
			}
		}
		else
		{
			log_error("editor/load", "Failed to decode deferred image '%s'.", pImg->m_aName);
		}
		pImg->m_pDecodeJob.reset();
	}
}

bool CEditorMap::HasPendingImageDecode() const
{
	return std::any_of(m_vpImages.begin(), m_vpImages.end(), [](const std::shared_ptr<CEditorImage> &pImg) {
		return pImg->m_pDecodeJob != nullptr;
	});
}

bool CEditorMap::Append(const char *pFilename, int StorageType, bool IgnoreHistory, const FErrorHandler &ErrorHandler)
{
	CEditorMap NewMap(Editor());
	if(!NewMap.Load(pFilename, StorageType, ErrorHandler, false))
		return false;

	CEditorActionAppendMap::SPrevInfo Info{
		(int)m_vpGroups.size(),
		(int)m_vpImages.size(),
		(int)m_vpSounds.size(),
		(int)m_vpEnvelopes.size()};

	// Keep a map to check if specific indices have already been replaced to prevent
	// replacing those indices again when transferring images
	std::map<int *, bool> ReplacedIndicesMap;
	const auto &&ReplaceIndex = [&ReplacedIndicesMap](int ToReplace, int ReplaceWith) {
		return [&ReplacedIndicesMap, ToReplace, ReplaceWith](int *pIndex) {
			if(*pIndex == ToReplace && !ReplacedIndicesMap[pIndex])
			{
				*pIndex = ReplaceWith;
				ReplacedIndicesMap[pIndex] = true;
			}
		};
	};

	const auto &&Rename = [&](const std::shared_ptr<CEditorImage> &pImage) {
		char aRenamed[IO_MAX_PATH_LENGTH];
		size_t DuplicateCount = 1;
		do
		{
			FormatAppendedImageName(aRenamed, pImage->m_aName, DuplicateCount++);
		} while(std::any_of(m_vpImages.begin(), m_vpImages.end(), [&aRenamed](const auto &pOtherImage) { return str_comp(pOtherImage->m_aName, aRenamed) == 0; }));
		str_copy(pImage->m_aName, aRenamed);
	};

	// Transfer non-duplicate images
	for(auto NewMapIt = NewMap.m_vpImages.begin(); NewMapIt != NewMap.m_vpImages.end(); ++NewMapIt)
	{
		const auto &pNewImage = *NewMapIt;
		auto NameIsTaken = [pNewImage](const std::shared_ptr<CEditorImage> &OtherImage) { return str_comp(pNewImage->m_aName, OtherImage->m_aName) == 0; };
		auto MatchInCurrentMap = std::find_if(m_vpImages.begin(), m_vpImages.end(), NameIsTaken);

		const bool IsDuplicate = MatchInCurrentMap != m_vpImages.end();
		const int IndexToReplace = NewMapIt - NewMap.m_vpImages.begin();

		if(IsDuplicate)
		{
			// Check for image data
			const bool ImageDataEquals = (*MatchInCurrentMap)->DataEquals(*pNewImage);

			if(ImageDataEquals)
			{
				const int IndexToReplaceWith = MatchInCurrentMap - m_vpImages.begin();

				dbg_msg("editor", Localize("map already contains image %s with the same data, removing duplicate", "Editor"), pNewImage->m_aName);

				// In the new map, replace the index of the duplicate image to the index of the same in the current map.
				NewMap.ModifyImageIndex(ReplaceIndex(IndexToReplace, IndexToReplaceWith));
			}
			else
			{
				// Rename image and add it
				Rename(pNewImage);

				dbg_msg("editor", Localize("map already contains image %s but contents of appended image is different. Renaming to %s", "Editor"), (*MatchInCurrentMap)->m_aName, pNewImage->m_aName);

				NewMap.ModifyImageIndex(ReplaceIndex(IndexToReplace, m_vpImages.size()));
				pNewImage->OnAttach(this);
				m_vpImages.push_back(pNewImage);
			}
		}
		else
		{
			NewMap.ModifyImageIndex(ReplaceIndex(IndexToReplace, m_vpImages.size()));
			pNewImage->OnAttach(this);
			m_vpImages.push_back(pNewImage);
		}
	}
	NewMap.m_vpImages.clear();

	// modify indices
	const auto &&ModifyAddIndex = [](int AddAmount) {
		return [AddAmount](int *pIndex) {
			if(*pIndex >= 0)
				*pIndex += AddAmount;
		};
	};
	NewMap.ModifySoundIndex(ModifyAddIndex(m_vpSounds.size()));
	NewMap.ModifyEnvelopeIndex(ModifyAddIndex(m_vpEnvelopes.size()));

	// transfer sounds
	for(const auto &pSound : NewMap.m_vpSounds)
	{
		pSound->OnAttach(this);
		m_vpSounds.push_back(pSound);
	}
	NewMap.m_vpSounds.clear();

	// transfer envelopes
	for(const auto &pEnvelope : NewMap.m_vpEnvelopes)
		m_vpEnvelopes.push_back(pEnvelope);
	NewMap.m_vpEnvelopes.clear();

	// transfer groups
	for(const auto &pGroup : NewMap.m_vpGroups)
	{
		if(pGroup != NewMap.m_pGameGroup)
		{
			pGroup->OnAttach(this);
			m_vpGroups.push_back(pGroup);
		}
	}
	NewMap.m_vpGroups.clear();

	// transfer server settings
	for(const auto &pSetting : NewMap.m_vSettings)
	{
		// Check if setting already exists
		bool AlreadyExists = false;
		for(const auto &pExistingSetting : m_vSettings)
		{
			if(!str_comp(pExistingSetting.m_aCommand, pSetting.m_aCommand))
				AlreadyExists = true;
		}
		if(!AlreadyExists)
			m_vSettings.push_back(pSetting);
	}
	NewMap.m_vSettings.clear();

	auto IndexMap = SortImages();

	if(!IgnoreHistory)
		m_EditorHistory.RecordAction(std::make_shared<CEditorActionAppendMap>(this, pFilename, Info, IndexMap));

	CheckIntegrity();
	OnModify();

	// all done \o/
	return true;
}

void CEditorMap::PerformSanityChecks(const FErrorHandler &ErrorHandler)
{
	// Check if there are any images with a width or height that is not divisible by 16 which are
	// used in tile layers. Reset the image for these layers, to prevent crashes with some drivers.
	size_t ImageIndex = 0;
	for(const std::shared_ptr<CEditorImage> &pImage : m_vpImages)
	{
		if(pImage->m_Width % 16 != 0 || pImage->m_Height % 16 != 0)
		{
			size_t GroupIndex = 0;
			for(const std::shared_ptr<CLayerGroup> &pGroup : m_vpGroups)
			{
				size_t LayerIndex = 0;
				for(const std::shared_ptr<CLayer> &pLayer : pGroup->m_vpLayers)
				{
					if(pLayer->m_Type == LAYERTYPE_TILES)
					{
						std::shared_ptr<CLayerTiles> pLayerTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
						if(pLayerTiles->m_Image >= 0 && (size_t)pLayerTiles->m_Image == ImageIndex)
						{
							pLayerTiles->m_Image = -1;
							char aBuf[IO_MAX_PATH_LENGTH + 128];
							str_format(aBuf, sizeof(aBuf), Localize("Error: The image '%s' (size %zu x%zu) has a width or height that is not divisible by 16 and therefore cannot be used for tile layers. The image of group #%zu '%s', layer #%zu '%s', has been unset.", "Editor"), pImage->m_aName, pImage->m_Width, pImage->m_Height, GroupIndex, pGroup->m_aName, LayerIndex, pLayer->m_aName);
							ErrorHandler(aBuf);
						}
					}
					++LayerIndex;
				}
				++GroupIndex;
			}
		}
		++ImageIndex;
	}
}

bool CEditorMap::PerformAutosave(const std::function<void(const char *pErrorMessage)> &ErrorHandler)
{
	if(HasPendingImageDecode())
		return true;

	char aDate[20];
	char aAutosavePath[IO_MAX_PATH_LENGTH];
	str_timestamp(aDate, sizeof(aDate));
	char aFilenameNoExt[IO_MAX_PATH_LENGTH];
	if(m_aFilename[0] == '\0')
	{
		str_copy(aFilenameNoExt, "unnamed");
	}
	else
	{
		const char *pFilename = fs_filename(m_aFilename);
		str_truncate(aFilenameNoExt, sizeof(aFilenameNoExt), pFilename, str_length(pFilename) - str_length(".map"));
	}
	str_format(aAutosavePath, sizeof(aAutosavePath), "maps/auto/%s_%s.map", aFilenameNoExt, aDate);

	m_LastSaveTime = Editor()->Client()->GlobalTime();
	if(Save(aAutosavePath, ErrorHandler))
	{
		m_ModifiedAuto = false;
		// Clean up autosaves
		if(g_Config.m_EdAutosaveMax)
		{
			CFileCollection AutosavedMaps;
			AutosavedMaps.Init(Editor()->Storage(), "maps/auto", aFilenameNoExt, ".map", g_Config.m_EdAutosaveMax);
		}
		return true;
	}
	else
	{
		char aErrorMessage[IO_MAX_PATH_LENGTH + 128];
		str_format(aErrorMessage, sizeof(aErrorMessage), "Failed to automatically save map to file '%s'.", aAutosavePath);
		ErrorHandler(aErrorMessage);
		return false;
	}
}
