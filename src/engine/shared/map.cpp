/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "map.h"

#include "linereader.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/str.h>

#include <engine/storage.h>

#include <game/gamecore.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <memory>

namespace
{
	// 图片主题可能内嵌 4K/8K 甚至更大的背景图，单块上限不再按瓦片层收紧；
	// 瓦片层仍受 MAX_MAP_TILE_BYTES 保护，避免压缩瓦片流展开成超大内存。
	// 单块上限保持在 int 可表示范围内，datafile 的块长度字段是 int。
	constexpr int MAX_MAP_BLOCK_BYTES = 1920 * 1024 * 1024;
	constexpr int MAX_MAP_TILE_BYTES = 256 * 1024 * 1024;
	constexpr int64_t MAX_MAP_DATA_BYTES = 3LL * 1024 * 1024 * 1024;

	bool DataBlockFitsBudget(const CDataFileReader &DataFile, int Index)
	{
		if(!DataFile.IsOpen() || Index < 0 || Index >= DataFile.NumData())
			return false;
		return DataFile.GetDataSize(Index) <= MAX_MAP_BLOCK_BYTES &&
		       DataFile.GetStoredDataSize(Index) <= MAX_MAP_BLOCK_BYTES;
	}

	bool DataBlockFitsTileBudget(const CDataFileReader &DataFile, int Index)
	{
		if(!DataFile.IsOpen() || Index < 0 || Index >= DataFile.NumData())
			return false;
		return DataFile.GetDataSize(Index) <= MAX_MAP_TILE_BYTES &&
		       DataFile.GetStoredDataSize(Index) <= MAX_MAP_TILE_BYTES;
	}
}

CMap::CMap(IStorage *pStorage) :
	m_pStorage(pStorage)
{
}

int CMap::GetDataSize(int Index) const
{
	return m_DataFile.GetDataSize(Index);
}

void *CMap::GetData(int Index)
{
	if(!DataBlockFitsBudget(m_DataFile, Index))
		return nullptr;
	return m_DataFile.GetData(Index);
}

void *CMap::PrepareData(int Index, const std::function<bool()> &Cancelled)
{
	if(!DataBlockFitsBudget(m_DataFile, Index))
		return nullptr;
	return m_DataFile.PrepareData(Index, Cancelled);
}

void *CMap::GetDataSwapped(int Index)
{
	if(!DataBlockFitsBudget(m_DataFile, Index))
		return nullptr;
	return m_DataFile.GetDataSwapped(Index);
}

const char *CMap::GetDataString(int Index)
{
	if(Index == -1)
		return "";
	if(!DataBlockFitsBudget(m_DataFile, Index))
		return nullptr;
	return m_DataFile.GetDataString(Index);
}

bool CMap::IsDataFailed(int Index) const
{
	return m_DataFile.IsDataFailed(Index);
}

CMap::ESettingsImport CMap::PrepareSettingsImport(CLineReader &LineReader, CDataFileWriter &Writer)
{
	std::vector<char> vSettings;
	while(const char *pLine = LineReader.Get())
		vSettings.insert(vSettings.end(), pLine, pLine + str_length(pLine) + 1);
	// 空配置仍保留数据索引，避免移动其他地图数据。
	if(vSettings.empty())
		vSettings.push_back('\0');

	const int InfoIndex = FindItemIndex(MAPITEMTYPE_INFO, 0);
	CMapItemInfoSettings Info{};
	Info.m_Version = 1;
	Info.m_Author = -1;
	Info.m_MapVersion = -1;
	Info.m_Credits = -1;
	Info.m_License = -1;
	Info.m_Settings = NumData();
	if(InfoIndex >= 0)
	{
		const void *pItem = GetItem(InfoIndex);
		const auto *pInfo = static_cast<const CMapItemInfo *>(pItem);
		const int InfoSize = GetItemSize(InfoIndex);
		if(InfoSize < (int)sizeof(CMapItemInfo) || pInfo->m_Version != 1)
			return ESettingsImport::FAILED;
		static_cast<CMapItemInfo &>(Info) = *pInfo;
		const int SettingsIndex = InfoSize >= (int)sizeof(CMapItemInfoSettings) ? static_cast<const CMapItemInfoSettings *>(pItem)->m_Settings : -1;
		if(SettingsIndex >= 0 && SettingsIndex < NumData())
		{
			Info.m_Settings = SettingsIndex;
			const void *pSettings = GetData(Info.m_Settings);
			const bool Matches = pSettings && static_cast<size_t>(GetDataSize(Info.m_Settings)) == vSettings.size() &&
					     mem_comp(pSettings, vSettings.data(), vSettings.size()) == 0;
			UnloadData(Info.m_Settings);
			if(Matches)
				return ESettingsImport::UNCHANGED;
		}
	}

	for(int Index = 0; Index < NumItems(); ++Index)
	{
		if(Index == InfoIndex)
			continue;
		int Type, Id;
		CUuid Uuid;
		const void *pItem = m_DataFile.GetItem(Index, &Type, &Id, &Uuid);
		// 写入器根据 UUID 重建扩展类型条目。
		if(Type != ITEMTYPE_EX && Writer.AddItem(Type, Id, GetItemSize(Index), pItem, &Uuid) < 0)
			return ESettingsImport::FAILED;
	}
	if(Writer.AddItem(MAPITEMTYPE_INFO, 0, sizeof(Info), &Info) < 0)
		return ESettingsImport::FAILED;

	for(int Index = 0; Index < NumData() || Index == Info.m_Settings; ++Index)
	{
		if(Index == Info.m_Settings)
		{
			if(Writer.AddData(vSettings.size(), vSettings.data()) != Index)
				return ESettingsImport::FAILED;
			continue;
		}
		const void *pData = GetData(Index);
		const int Size = GetDataSize(Index);
		// 先取处理后的长度，移出缓存会将长度重置为文件声明值。固定图层仍由地图持有。
		CDataFileWriter::CBuffer pOwned(TakeData(Index));
		// 预算检查可能拒绝已缓存的块，不能仅凭 TakeData 返回了指针就写入。
		const int WrittenIndex = pData && pOwned ?
			Writer.AddOwnedData(Size, std::move(pOwned), CDataFileWriter::COMPRESSION_DEFAULT) :
			Writer.AddData(Size, pData);
		if(WrittenIndex != Index)
			return ESettingsImport::FAILED;
	}
	return ESettingsImport::PREPARED;
}

void *CMap::TakeData(int Index)
{
	if(IsLayerDataPinned(Index))
		return nullptr;
	return m_DataFile.TakeData(Index);
}

void CMap::UnloadData(int Index)
{
	free(TakeData(Index));
}

int CMap::NumData() const
{
	return m_DataFile.NumData();
}

int CMap::GetItemSize(int Index)
{
	return m_DataFile.GetItemSize(Index);
}

void *CMap::GetItem(int Index, int *pType, int *pId)
{
	return m_DataFile.GetItem(Index, pType, pId);
}

void CMap::GetType(int Type, int *pStart, int *pNum)
{
	m_DataFile.GetType(Type, pStart, pNum);
}

int CMap::FindItemIndex(int Type, int Id)
{
	return m_DataFile.FindItemIndex(Type, Id);
}

void *CMap::FindItem(int Type, int Id)
{
	return m_DataFile.FindItem(Type, Id);
}

int CMap::NumItems() const
{
	return m_DataFile.NumItems();
}

bool CMap::Load(const char *pMapName, int StorageType)
{
	return Load(pMapName, StorageType, {});
}

bool CMap::Load(const char *pMapName, int StorageType, const SLoadOptions &Options)
try
{
	const auto Cancelled = [&] { return Options.m_Cancelled && Options.m_Cancelled(); };
	if(Cancelled())
		return false;
	IStorage *pStorage = m_pStorage;
	if(pStorage == nullptr && Kernel() != nullptr)
		pStorage = Kernel()->RequestInterface<IStorage>();
	if(!pStorage)
		return false;

	// 避免加载失败时留下不一致的 datafile，先单独加载新 datafile
	CDataFileReader NewDataFile;
	if(!NewDataFile.Open(pStorage, pMapName, StorageType, nullptr, Options.m_pOperations, Options.m_Cancelled))
		return false;

	int64_t MapDataBytes = 0;

	if(!ValidateMapVersion(NewDataFile))
	{
		NewDataFile.Close();
		return false;
	}

	if(Options.m_AcceptIdentity &&
		(!NewDataFile.PrepareIdentity(Options.m_Cancelled) ||
			!Options.m_AcceptIdentity(NewDataFile.Sha256(), NewDataFile.Crc())))
		return false;
	if(Cancelled())
		return false;

	int GroupsStart, GroupsNum, LayersStart, LayersNum;
	NewDataFile.GetType(MAPITEMTYPE_GROUP, &GroupsStart, &GroupsNum);
	NewDataFile.GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersNum);

	// 将旧版本的地图条目替换为与最新版本兼容的条目，避免使用地图条目时做版本检查。
	// 确保存在 game 层与 game group。
	const CMapItemLayerTilemap *pGameLayer = nullptr;
	// 图层编号已受类型范围约束，按编号去重，无需逐层分配树节点。
	std::vector<bool, CBorrowedAllocator<bool>> vUsedLayers(LayersNum, false, CBorrowedAllocator<bool>{Options.m_pPreparationMemory});
	for(int GroupIndex = 0; GroupIndex < GroupsNum; GroupIndex++)
	{
		const size_t GroupItemSize = NewDataFile.GetItemSize(GroupsStart + GroupIndex);
		if(GroupItemSize < sizeof(CMapItemGroup_v1))
		{
			log_error("map/load", "Group %d is truncated (size %" PRIzu ").", GroupIndex, GroupItemSize);
			return false;
		}
		const CMapItemGroup *pGroup = static_cast<CMapItemGroup *>(NewDataFile.GetItem(GroupsStart + GroupIndex));
		// 声明了新版字段就必须包含完整尾部，不能让图层初始化越过条目写入裁剪字段。
		size_t RequiredGroupSize = sizeof(CMapItemGroup_v1);
		if(pGroup->m_Version >= 3)
			RequiredGroupSize = sizeof(CMapItemGroup);
		else if(pGroup->m_Version >= 2)
			RequiredGroupSize = sizeof(CMapItemGroup) - sizeof(pGroup->m_aName);
		if(GroupItemSize < RequiredGroupSize)
		{
			log_error("map/load", "Group %d is truncated (version %d, size %" PRIzu ", expected at least %" PRIzu ").",
				GroupIndex, pGroup->m_Version, GroupItemSize, RequiredGroupSize);
			return false;
		}
		if(pGroup->m_StartLayer < 0 || pGroup->m_NumLayers < 0 ||
			(int64_t)pGroup->m_StartLayer + pGroup->m_NumLayers > LayersNum)
		{
			log_error("map/load", "Group %d uses an invalid layer range (start %d, count %d, map contains %d layers).",
				GroupIndex, pGroup->m_StartLayer, pGroup->m_NumLayers, LayersNum);
			return false;
		}
		for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; LayerIndex++)
		{
			if((LayerIndex & 255) == 0 && Cancelled())
				return false;
			const int RelativeIndex = pGroup->m_StartLayer + LayerIndex;
			if(vUsedLayers[RelativeIndex])
			{
				log_error("map/load", "Layer %d in group %d is also being used by another group.", LayerIndex, GroupIndex);
				return false;
			}
			vUsedLayers[RelativeIndex] = true;
			const int LayerItemIndex = LayersStart + RelativeIndex;
			CMapItemLayer *pLayer = static_cast<CMapItemLayer *>(NewDataFile.GetItem(LayerItemIndex));
			const size_t LayerItemSize = NewDataFile.GetItemSize(LayerItemIndex);
			if(LayerItemSize < sizeof(CMapItemLayer))
			{
				log_error("map/load", "Layer %d in group %d is truncated (size %" PRIzu ").", LayerIndex, GroupIndex, LayerItemSize);
				return false;
			}

			if(pLayer->m_Version != 0)
			{
				log_debug("map/load", "Layer %d in group %d has unused version set to %d. Resetting to 0.", LayerIndex, GroupIndex, pLayer->m_Version);
				pLayer->m_Version = 0;
			}

			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				if(!UpgradeAndValidateTilesLayerItem(NewDataFile, GroupIndex, LayerIndex, reinterpret_cast<CMapItemLayerTilemap_v2 *>(pLayer), LayerItemIndex, LayerItemSize))
				{
					return false;
				}
				// 条目可能已被替换，因此必须重新获取指针。
				const CMapItemLayerTilemap *pLayerTilemap = static_cast<CMapItemLayerTilemap *>(NewDataFile.GetItem(LayerItemIndex));
				if(pLayerTilemap->m_Flags & TILESLAYERFLAG_GAME)
				{
					pGameLayer = pLayerTilemap;
				}
			}
		}
	}
	if(pGameLayer == nullptr)
	{
		log_error("map/load", "Game layer is missing.");
		return false;
	}

	// 惰性校验数据并把压缩的 tile 层替换为未压缩版本。
	constexpr int QUAD_LAYER_DATA_END = offsetof(CMapItemLayerQuads, m_Data) + sizeof(CMapItemLayerQuads::m_Data);
	constexpr int SOUND_LAYER_DATA_END = offsetof(CMapItemLayerSounds, m_Data) + sizeof(CMapItemLayerSounds::m_Data);
	// 先只标记瓦片块，完成去重与预算检查后再并入四边形、声音图层。
	// 最终位图使用独立存储，移动给新地图时不会借用准备阶段的内存域。
	std::vector<bool> vLayerData(NewDataFile.NumData(), false);
	std::vector<int, CBorrowedAllocator<int>> vOtherLayerData{CBorrowedAllocator<int>{Options.m_pPreparationMemory}};
	for(int GroupIndex = 0; GroupIndex < GroupsNum; GroupIndex++)
	{
		const CMapItemGroup *pGroup = static_cast<CMapItemGroup *>(NewDataFile.GetItem(GroupsStart + GroupIndex));
		for(int LayerIndex = 0; LayerIndex < pGroup->m_NumLayers; LayerIndex++)
		{
			if((LayerIndex & 255) == 0 && Cancelled())
				return false;
			const int LayerItemIndex = LayersStart + pGroup->m_StartLayer + LayerIndex;
			CMapItemLayer *pLayer = static_cast<CMapItemLayer *>(NewDataFile.GetItem(LayerItemIndex));
			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				if(!ValidateAndUnpackTilesLayerData(NewDataFile, GroupIndex, LayerIndex, reinterpret_cast<const CMapItemLayerTilemap *>(pLayer), *pGameLayer, vLayerData, MapDataBytes))
				{
					return false;
				}
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS && NewDataFile.GetItemSize(LayerItemIndex) >= QUAD_LAYER_DATA_END)
				vOtherLayerData.push_back(reinterpret_cast<const CMapItemLayerQuads *>(pLayer)->m_Data);
			else if(pLayer->m_Type == LAYERTYPE_SOUNDS && NewDataFile.GetItemSize(LayerItemIndex) >= SOUND_LAYER_DATA_END)
				vOtherLayerData.push_back(reinterpret_cast<const CMapItemLayerSounds *>(pLayer)->m_Data);
		}
	}

	// tile 数据已按惰性失败语义校验；其余原始数据仍在载入时满足单块与总量预算。
	for(int Index = 0; Index < NewDataFile.NumData(); ++Index)
	{
		if((Index & 1023) == 0 && Cancelled())
			return false;
		if(vLayerData[Index])
			continue;
		const int Size = NewDataFile.GetDataSize(Index);
		if(Size > MAX_MAP_BLOCK_BYTES || NewDataFile.GetStoredDataSize(Index) > MAX_MAP_BLOCK_BYTES || MapDataBytes + Size > MAX_MAP_DATA_BYTES)
		{
			log_error("map/load", "Map exceeds raw data budget (block %d, size %d).", Index, Size);
			return false;
		}
		MapDataBytes += Size;
	}

	// 立即加载并隐式校验 game 层 tile 数据，因为后续必然用到。
	// 不预加载其他数据以避免过多内存占用。
	if(!DataBlockFitsTileBudget(NewDataFile, pGameLayer->m_Data))
	{
		log_error("map/load", "Game layer data exceeds the raw data budget.");
		return false;
	}
	if(!NewDataFile.PrepareData(pGameLayer->m_Data, Options.m_Cancelled))
	{
		if(!Cancelled())
			log_error("map/load", "Game layer data is invalid.");
		return false;
	}

	for(int Index : vOtherLayerData)
	{
		if(Index >= 0 && Index < NewDataFile.NumData())
			vLayerData[Index] = true;
	}
	if(Cancelled())
		return false;
	// 所有可能失败的准备工作均已结束，移动赋值会关闭旧文件。
	m_DataFile = std::move(NewDataFile);
	m_vLayerData = std::move(vLayerData);
	m_LayerDataPinned = false;
	return true;
}
catch(...)
{
	log_error("map/load", "Could not prepare map '%s'.", pMapName);
	return false;
}

void CMap::Adopt(CMap &&Other)
{
	if(this == &Other)
		return;
	m_DataFile = std::move(Other.m_DataFile);
	m_vLayerData = std::move(Other.m_vLayerData);
	m_LayerDataPinned = Other.m_LayerDataPinned;
	Other.m_LayerDataPinned = false;
}

void CMap::Adopt(CMap &&Other, CLayers &PreparedLayers)
{
	dbg_assert(PreparedLayers.Map() == &Other, "Prepared layers must belong to the incoming map");
	Adopt(std::move(Other));
	PreparedLayers.m_pMap = this;
}

void CMap::Unload()
{
	std::vector<bool>().swap(m_vLayerData);
	m_LayerDataPinned = false;
	m_DataFile.Close();
}

bool CMap::IsLoaded() const
{
	return m_DataFile.IsOpen();
}

IOHANDLE CMap::File() const
{
	if(!IsLoaded())
		return nullptr;
	return m_DataFile.File();
}

SHA256_DIGEST CMap::Sha256() const
{
	if(!IsLoaded())
		return SHA256_DIGEST{};
	return m_DataFile.Sha256();
}

unsigned CMap::Crc() const
{
	if(!IsLoaded())
		return 0;
	return m_DataFile.Crc();
}

int CMap::Size() const
{
	if(!IsLoaded())
		return 0;
	return m_DataFile.Size();
}

bool CMap::ValidateTileskip(size_t DestSize, const CTile *pSrc, size_t SrcSize, const std::function<bool()> &Cancelled)
{
	size_t DestIndex = 0;
	for(size_t SrcIndex = 0; SrcIndex < SrcSize; ++SrcIndex)
	{
		if((SrcIndex & 4095) == 0 && Cancelled && Cancelled())
			return false;
		if(DestIndex == DestSize)
		{
			log_error("map/load", "Too much tile layer data (read %" PRIzu ", total %" PRIzu ").", SrcIndex, SrcSize);
			return false;
		}
		if(pSrc[SrcIndex].m_MustBe0 != 0)
		{
			log_error("map/load", "Tile layer data contains non-zero padding value %d at index %" PRIzu ".",
				pSrc[SrcIndex].m_MustBe0, SrcIndex);
			return false;
		}
		// 保留旧解码器对最后一段的截断行为，计数不会超过目标范围。
		DestIndex += std::min(static_cast<size_t>(pSrc[SrcIndex].m_Skip) + 1, DestSize - DestIndex);
	}
	if(DestIndex != DestSize)
	{
		log_error("map/load", "Tile layer data is truncated (got %" PRIzu ", wanted %" PRIzu ").", DestIndex, DestSize);
		return false;
	}
	return true;
}

bool CMap::ExtractValidatedTiles(CTile *pDest, size_t DestSize, const CTile *pSrc, size_t SrcSize, const std::function<bool()> &Cancelled)
{
	size_t DestIndex = 0;
	for(size_t SrcIndex = 0; SrcIndex < SrcSize; ++SrcIndex)
	{
		if((SrcIndex & 1023) == 0 && Cancelled && Cancelled())
			return false;
		const CTile &Source = pSrc[SrcIndex];
		const size_t Run = std::min(static_cast<size_t>(Source.m_Skip) + 1, DestSize - DestIndex);
		std::fill_n(pDest + DestIndex, Run, CTile{Source.m_Index, Source.m_Flags, 0, 0});
		DestIndex += Run;
	}
	return true;
}

bool CMap::ExtractTiles(CTile *pDest, size_t DestSize, const CTile *pSrc, size_t SrcSize)
{
	if(!ValidateTileskip(DestSize, pSrc, SrcSize))
		return false;
	return ExtractValidatedTiles(pDest, DestSize, pSrc, SrcSize);
}

CTile *CMap::DecodeTileskip(size_t DestSize, const CTile *pSrc, size_t SrcSize, const std::function<void *(size_t)> &Allocate)
{
	return DecodeTileskip(DestSize, pSrc, SrcSize, Allocate, std::numeric_limits<size_t>::max());
}

CTile *CMap::DecodeTileskip(size_t DestSize, const CTile *pSrc, size_t SrcSize, const std::function<void *(size_t)> &Allocate, size_t MaxBytes, const std::function<bool()> &Cancelled)
{
	if(DestSize == 0 || DestSize > MaxBytes / sizeof(CTile) || !ValidateTileskip(DestSize, pSrc, SrcSize, Cancelled))
		return nullptr;
	std::unique_ptr<CTile, decltype(&free)> pTiles(static_cast<CTile *>(Allocate ? Allocate(DestSize * sizeof(CTile)) : malloc(DestSize * sizeof(CTile))), free);
	if(pTiles == nullptr)
	{
		log_error("map/load", "Failed to allocate memory for tile layer data (tiles %" PRIzu ").", DestSize);
		return nullptr;
	}
	return ExtractValidatedTiles(pTiles.get(), DestSize, pSrc, SrcSize, Cancelled) ? pTiles.release() : nullptr;
}

bool CMap::ValidateMapVersion(CDataFileReader &NewDataFile)
{
	int VersionItemIndex, VersionItemNum;
	NewDataFile.GetType(MAPITEMTYPE_VERSION, &VersionItemIndex, &VersionItemNum);
	if(VersionItemNum == 0)
	{
		log_error("map/load", "Map version item is missing.");
		return false;
	}
	if(VersionItemNum > 1)
	{
		log_error("map/load", "Map has multiple map version items (%d).", VersionItemNum);
		return false;
	}
	const size_t VersionItemSize = NewDataFile.GetItemSize(VersionItemIndex);
	if(VersionItemSize < sizeof(CMapItemVersion))
	{
		log_error("map/load", "Map version item is truncated (size %" PRIzu ").", VersionItemSize);
		return false;
	}
	const CMapItemVersion *pVersionItem = static_cast<CMapItemVersion *>(NewDataFile.GetItem(VersionItemIndex));
	if(pVersionItem->m_Version != 1)
	{
		log_error("map/load", "Map version %d is not supported.", pVersionItem->m_Version);
		return false;
	}
	return true;
}

static bool AtMostOneBitSet(int Flags)
{
	// https://graphics.stanford.edu/~seander/bithacks.html#DetermineIfPowerOf2
	return (Flags & (Flags - 1)) == 0;
}

static bool EnsureTileLayerProperties(int GroupIndex, int LayerIndex, CMapItemLayerTilemap &LayerTilemap)
{
	if(LayerTilemap.m_Width < 2)
	{
		log_error("map/load", "Tile layer %d in group %d has invalid width %d.",
			LayerIndex, GroupIndex, LayerTilemap.m_Width);
		return false;
	}

	if(LayerTilemap.m_Height < 2)
	{
		log_error("map/load", "Tile layer %d in group %d has invalid height %d.",
			LayerIndex, GroupIndex, LayerTilemap.m_Height);
		return false;
	}

	const auto &&EnsureValidName = [&](const char *pExpectedName) {
		char aCurrentName[sizeof(LayerTilemap.m_aName)];
		if(!IntsToStr(LayerTilemap.m_aName, std::size(LayerTilemap.m_aName), aCurrentName, std::size(aCurrentName)))
		{
			log_error("map/load", "Tile layer %d in group %d has invalid name.",
				LayerIndex, GroupIndex);
			return false;
		}
		else if(pExpectedName != nullptr && str_comp(aCurrentName, pExpectedName) != 0)
		{
			log_debug("map/load", "Physics tile layer %d in group %d has unexpected name '%s'. Resetting to '%s'.",
				LayerIndex, GroupIndex, aCurrentName, pExpectedName);
			StrToInts(LayerTilemap.m_aName, std::size(LayerTilemap.m_aName), pExpectedName);
		}
		return true;
	};

	const auto &&EnsureDefaultColor = [&]() {
		const CColor DefaultColor = CColor{255, 255, 255, 255};
		if(LayerTilemap.m_Color != DefaultColor)
		{
			log_debug("map/load", "Physics tile layer %d in group %d has unexpected color (%d, %d, %d, %d). Resetting to default.",
				LayerIndex, GroupIndex, LayerTilemap.m_Color.r, LayerTilemap.m_Color.g, LayerTilemap.m_Color.b, LayerTilemap.m_Color.a);
			LayerTilemap.m_Color = DefaultColor;
		}
	};

	const auto &&EnsureNoDetailFlag = [&]() {
		if(LayerTilemap.m_Layer.m_Flags & LAYERFLAG_DETAIL)
		{
			log_debug("map/load", "Physics tile layer %d in group %d has detail flag set. Resetting to non-detail.",
				LayerIndex, GroupIndex);
			LayerTilemap.m_Layer.m_Flags &= ~LAYERFLAG_DETAIL;
		}
	};

	if(LayerTilemap.m_Flags & TILESLAYERFLAG_GAME)
	{
		if(!EnsureValidName("Game"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else if(LayerTilemap.m_Flags & TILESLAYERFLAG_TELE)
	{
		if(!EnsureValidName("Tele"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else if(LayerTilemap.m_Flags & TILESLAYERFLAG_SPEEDUP)
	{
		if(!EnsureValidName("Speedup"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else if(LayerTilemap.m_Flags & TILESLAYERFLAG_FRONT)
	{
		if(!EnsureValidName("Front"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else if(LayerTilemap.m_Flags & TILESLAYERFLAG_SWITCH)
	{
		if(!EnsureValidName("Switch"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else if(LayerTilemap.m_Flags & TILESLAYERFLAG_TUNE)
	{
		if(!EnsureValidName("Tune"))
		{
			return false;
		}
		EnsureDefaultColor();
		EnsureNoDetailFlag();
	}
	else
	{
		if(!EnsureValidName(nullptr))
		{
			return false;
		}

		if(!in_range(LayerTilemap.m_Color.r, 0, 255) ||
			!in_range(LayerTilemap.m_Color.g, 0, 255) ||
			!in_range(LayerTilemap.m_Color.b, 0, 255) ||
			!in_range(LayerTilemap.m_Color.a, 0, 255))
		{
			log_error("map/load", "Tile layer %d in group %d has invalid color (%d, %d, %d, %d).",
				LayerIndex, GroupIndex, LayerTilemap.m_Color.r, LayerTilemap.m_Color.g, LayerTilemap.m_Color.b, LayerTilemap.m_Color.a);
			return false;
		}
	}

	const auto &&EnsureUnsetPhysicsData = [&](int TilesLayerFlag, int *pDataIndex, const char *pName) {
		if((LayerTilemap.m_Flags & TilesLayerFlag) == 0 && *pDataIndex != -1)
		{
			log_debug("map/load", "Tile layer %d in group %d has unused %s data index %d. Resetting to -1.",
				LayerIndex, GroupIndex, pName, *pDataIndex);
			*pDataIndex = -1;
		}
	};
	EnsureUnsetPhysicsData(TILESLAYERFLAG_TELE, &LayerTilemap.m_Tele, "tele");
	EnsureUnsetPhysicsData(TILESLAYERFLAG_SPEEDUP, &LayerTilemap.m_Speedup, "speedup");
	EnsureUnsetPhysicsData(TILESLAYERFLAG_FRONT, &LayerTilemap.m_Front, "front");
	EnsureUnsetPhysicsData(TILESLAYERFLAG_SWITCH, &LayerTilemap.m_Switch, "switch");
	EnsureUnsetPhysicsData(TILESLAYERFLAG_TUNE, &LayerTilemap.m_Tune, "tune");

	return true;
}

bool CMap::UpgradeAndValidateTilesLayerItem(
	CDataFileReader &NewDataFile, int GroupIndex, int LayerIndex,
	CMapItemLayerTilemap_v2 *pLayerTilemapBase, int LayerItemIndex, size_t LayerItemSize)
{
	if(LayerItemSize < sizeof(CMapItemLayerTilemap_v2))
	{
		log_error("map/load", "Tile layer %d in group %d is truncated (size %" PRIzu ").",
			LayerIndex, GroupIndex, LayerItemSize);
		return false;
	}

	if(!in_range(pLayerTilemapBase->m_Version, 2, 4))
	{
		log_error("map/load", "Tile layer %d in group %d has unsupported version %d.",
			LayerIndex, GroupIndex, pLayerTilemapBase->m_Version);
		return false;
	}

	if(!AtMostOneBitSet(pLayerTilemapBase->m_Flags & (TILESLAYERFLAG_GAME | TILESLAYERFLAG_TELE | TILESLAYERFLAG_SPEEDUP | TILESLAYERFLAG_FRONT | TILESLAYERFLAG_SWITCH | TILESLAYERFLAG_TUNE)))
	{
		log_error("map/load", "Tile layer %d in group %d has invalid combination of flags %d. At most one physics tile layer flag can be set.",
			LayerIndex, GroupIndex, pLayerTilemapBase->m_Flags);
		return false;
	}

	const bool LegacyVersion = pLayerTilemapBase->m_Version == 2;
	if(!LegacyVersion && LayerItemSize >= sizeof(CMapItemLayerTilemap))
		return EnsureTileLayerProperties(GroupIndex, LayerIndex, *static_cast<CMapItemLayerTilemap *>(pLayerTilemapBase));

	const size_t PrefixSize = LegacyVersion ? sizeof(CMapItemLayerTilemap_v2) : sizeof(CMapItemLayerTilemap_v3Teeworlds);
	if(LayerItemSize < PrefixSize)
	{
		// 版本 3 和 4 的图层名必须完整，只有 DDRace 物理索引可以只存前缀。
		log_error("map/load", "Tile layer %d in group %d is truncated (version %d, size %" PRIzu ").",
			LayerIndex, GroupIndex, pLayerTilemapBase->m_Version, LayerItemSize);
		return false;
	}

	CMapItemLayerTilemap OverriddenLayerTilemap;
	mem_copy(&OverriddenLayerTilemap, pLayerTilemapBase, PrefixSize);
	if(LegacyVersion)
	{
		// 写回地图时，新增的图层名必须带版本 3 标记，否则旧格式会把名称读作物理索引。
		OverriddenLayerTilemap.m_Version = 3;
		StrToInts(OverriddenLayerTilemap.m_aName, std::size(OverriddenLayerTilemap.m_aName), "");
	}

	// 扩展字段按相同顺序存储，确认当前字段完整后再从条目读取。
	const auto *pItemBytes = reinterpret_cast<const unsigned char *>(pLayerTilemapBase);
	size_t Offset = PrefixSize;
	const auto UnpackPhysicsLayerDataIndex = [&](int TilesLayerFlag, int &DataIndex, const char *pName) {
		const size_t IndexOffset = Offset;
		Offset += sizeof(DataIndex);
		if(Offset <= LayerItemSize)
		{
			mem_copy(&DataIndex, pItemBytes + IndexOffset, sizeof(DataIndex));
			return true;
		}
		if(OverriddenLayerTilemap.m_Flags & TilesLayerFlag)
		{
			log_error("map/load", "%s layer %d in group %d is truncated (version %d, size %" PRIzu ").",
				pName, LayerIndex, GroupIndex, OverriddenLayerTilemap.m_Version, LayerItemSize);
			return false;
		}
		DataIndex = -1;
		return true;
	};

	if(!UnpackPhysicsLayerDataIndex(TILESLAYERFLAG_TELE, OverriddenLayerTilemap.m_Tele, "Tele") ||
		!UnpackPhysicsLayerDataIndex(TILESLAYERFLAG_SPEEDUP, OverriddenLayerTilemap.m_Speedup, "Speedup") ||
		!UnpackPhysicsLayerDataIndex(TILESLAYERFLAG_FRONT, OverriddenLayerTilemap.m_Front, "Front") ||
		!UnpackPhysicsLayerDataIndex(TILESLAYERFLAG_SWITCH, OverriddenLayerTilemap.m_Switch, "Switch") ||
		!UnpackPhysicsLayerDataIndex(TILESLAYERFLAG_TUNE, OverriddenLayerTilemap.m_Tune, "Tune") ||
		!EnsureTileLayerProperties(GroupIndex, LayerIndex, OverriddenLayerTilemap))
	{
		return false;
	}
	return NewDataFile.OverrideItemData(LayerItemIndex, &OverriddenLayerTilemap, sizeof(OverriddenLayerTilemap));
}

bool CMap::ValidateAndUnpackTilesLayerData(CDataFileReader &NewDataFile, int GroupIndex, int LayerIndex, const CMapItemLayerTilemap *pLayerTilemap, const CMapItemLayerTilemap &GameLayer, std::vector<bool> &vTileData, int64_t &MapDataBytes)
{
	size_t TileSize;
	int DataIndex;
	int LayerType;
	if(pLayerTilemap->m_Flags & TILESLAYERFLAG_GAME)
	{
		TileSize = sizeof(CTile);
		DataIndex = pLayerTilemap->m_Data;
		LayerType = LAYERTYPE_GAME;
	}
	else if(pLayerTilemap->m_Flags & TILESLAYERFLAG_TELE)
	{
		TileSize = sizeof(CTeleTile);
		DataIndex = pLayerTilemap->m_Tele;
		LayerType = LAYERTYPE_TELE;
	}
	else if(pLayerTilemap->m_Flags & TILESLAYERFLAG_SPEEDUP)
	{
		TileSize = sizeof(CSpeedupTile);
		DataIndex = pLayerTilemap->m_Speedup;
		LayerType = LAYERTYPE_SPEEDUP;
	}
	else if(pLayerTilemap->m_Flags & TILESLAYERFLAG_FRONT)
	{
		TileSize = sizeof(CTile);
		DataIndex = pLayerTilemap->m_Front;
		LayerType = LAYERTYPE_FRONT;
	}
	else if(pLayerTilemap->m_Flags & TILESLAYERFLAG_SWITCH)
	{
		TileSize = sizeof(CSwitchTile);
		DataIndex = pLayerTilemap->m_Switch;
		LayerType = LAYERTYPE_SWITCH;
	}
	else if(pLayerTilemap->m_Flags & TILESLAYERFLAG_TUNE)
	{
		TileSize = sizeof(CTuneTile);
		DataIndex = pLayerTilemap->m_Tune;
		LayerType = LAYERTYPE_TUNE;
	}
	else
	{
		TileSize = sizeof(CTile);
		DataIndex = pLayerTilemap->m_Data;
		LayerType = LAYERTYPE_TILES;
	}

	if(DataIndex < 0 || DataIndex >= NewDataFile.NumData())
	{
		log_error("map/load", "Tile data index %d of layer %d in group %d is invalid.", DataIndex, LayerIndex, GroupIndex);
		return false;
	}

	if(vTileData[DataIndex])
	{
		log_error("map/load", "Tile data index %d of layer %d in group %d is not unique.", DataIndex, LayerIndex, GroupIndex);
		return false;
	}

	vTileData[DataIndex] = true;

	const bool RequiredData = LayerType == LAYERTYPE_GAME;
	const int DataSize = NewDataFile.GetDataSize(DataIndex);
	const int StoredDataSize = NewDataFile.GetStoredDataSize(DataIndex);
	bool DataOversized = DataSize < 0 || StoredDataSize < 0 || DataSize > MAX_MAP_TILE_BYTES || StoredDataSize > MAX_MAP_TILE_BYTES;
	if(!DataOversized && DataSize > MAX_MAP_DATA_BYTES - MapDataBytes)
		DataOversized = true;
	if(DataOversized && RequiredData)
	{
		log_error("map/load", "Tile data %d of layer %d in group %d exceeds the raw data budget.", DataIndex, LayerIndex, GroupIndex);
		return false;
	}
	if(!DataOversized)
		MapDataBytes += DataSize;

	// datafile 用 int 存储数据块长度，先检查字节数再计算瓦片数量和大小。
	constexpr size_t MAX_DATA_SIZE = MAX_MAP_TILE_BYTES;
	const size_t Width = pLayerTilemap->m_Width;
	const size_t Height = pLayerTilemap->m_Height;
	if(Width > MAX_DATA_SIZE / TileSize / Height)
	{
		log_error("map/load", "Tile layer %d in group %d is too big (%d * %d * %" PRIzu " exceeds the supported data size).",
			LayerIndex, GroupIndex, pLayerTilemap->m_Width, pLayerTilemap->m_Height, TileSize);
		return false;
	}
	const size_t TilemapCount = Width * Height;
	const size_t TilemapSize = TilemapCount * TileSize;

	// 碰撞检测使用 game 层的大小来访问所有物理层数据，
	// 因此物理层必须包含至少与 game 层一样多的 tile。
	if(LayerType != LAYERTYPE_TILES && LayerType != LAYERTYPE_GAME &&
		TilemapCount < static_cast<uint64_t>(GameLayer.m_Width) * GameLayer.m_Height)
	{
		log_error("map/load", "Physics layer %d in group %d is smaller than the game layer (%d * %d < %d * %d).",
			LayerIndex, GroupIndex, pLayerTilemap->m_Width, pLayerTilemap->m_Height, GameLayer.m_Width, GameLayer.m_Height);
		return false;
	}

	const int LayerVersion = pLayerTilemap->m_Version;
	size_t MinInputSize = TilemapSize;
	size_t MaxInputSize = std::numeric_limits<size_t>::max();
	if(!DataOversized && LayerVersion >= 4)
	{
		if(LayerType == LAYERTYPE_TILES || LayerType == LAYERTYPE_GAME)
		{
			const int64_t AdditionalBytes = std::max<int64_t>(0, static_cast<int64_t>(TilemapSize) - NewDataFile.GetDataSize(DataIndex));
			if(AdditionalBytes > MAX_MAP_DATA_BYTES - MapDataBytes)
			{
				log_error("map/load", "Expanded tile layer %d in group %d exceeds the map data budget.", LayerIndex, GroupIndex);
				return false;
			}
			MapDataBytes += AdditionalBytes;
		}
		constexpr size_t MAX_TILES_PER_RECORD = static_cast<size_t>(std::numeric_limits<decltype(CTile::m_Skip)>::max()) + 1;
		MinInputSize = ((TilemapCount + MAX_TILES_PER_RECORD - 1) / MAX_TILES_PER_RECORD) * sizeof(CTile);
		// 每条记录至少展开一个 tile，读取时仍可忽略不足一个 tile 的尾字节。
		MaxInputSize = LayerType == LAYERTYPE_TILES || LayerType == LAYERTYPE_GAME ? TilemapSize + sizeof(CTile) - 1 : 0;
	}

	// 保留可选层的惰性失败，声明长度不足或超预算的块无需分配或解压。
	if(DataOversized || static_cast<size_t>(NewDataFile.GetDataSize(DataIndex)) < MinInputSize)
		MaxInputSize = 0;
	NewDataFile.AddDataProcessor(DataIndex, MaxInputSize, [LayerVersion, TileSize, LayerType, GroupIndex, LayerIndex, TilemapCount, TilemapSize](void *pData, size_t Size, const std::function<bool()> &Cancelled) -> std::pair<void *, size_t> {
		std::unique_ptr<void, decltype(&free)> pRaw(pData, free);
		const size_t SavedTilesSize = Size / TileSize;
		if(LayerVersion >= 4)
		{
			// 该版本的 CMapItemLayerTilemap 只会被上游 Teeworlds 写入地图。
			// 此版本 tile 层的数据必须按 CTile::m_Skip 值重复 tile 来解包。
			if(LayerType != LAYERTYPE_TILES && LayerType != LAYERTYPE_GAME)
			{
				log_error("map/load", "Layer %d in group %d uses tileskip but this is only supported for tiles and game layers.",
					LayerIndex, GroupIndex);
				return std::make_pair(nullptr, 0);
			}
			auto *pSource = static_cast<CTile *>(pData);
			// 记录数等于目标数时，合法流中只有最后一条可能因截断而带有 skip。
			// 校验全部记录后复用原块，逻辑长度不包含旧格式允许的不足一条的尾字节。
			if(SavedTilesSize == TilemapCount)
			{
				if(!ValidateTileskip(TilemapCount, pSource, SavedTilesSize, Cancelled))
					return std::make_pair(nullptr, 0);
				pSource[TilemapCount - 1].m_Skip = 0;
				return std::make_pair(pRaw.release(), TilemapSize);
			}
			CTile *pTiles = DecodeTileskip(TilemapCount, pSource, SavedTilesSize, {}, MAX_DATA_SIZE, Cancelled);
			if(!pTiles)
			{
				if(!Cancelled || !Cancelled())
					log_error("map/load", "Failed to extract tiles of layer %d in group %d.", LayerIndex, GroupIndex);
				return std::make_pair(nullptr, 0);
			}
			return std::make_pair(pTiles, TilemapSize);
		}
		else if(SavedTilesSize < TilemapCount)
		{
			log_error("map/load", "Tile data of layer %d in group %d is truncated (got %" PRIzu ", wanted %" PRIzu ").",
				LayerIndex, GroupIndex, SavedTilesSize, TilemapCount);
			return std::make_pair(nullptr, 0);
		}
		else if(LayerType == LAYERTYPE_TILES || LayerType == LAYERTYPE_GAME || LayerType == LAYERTYPE_FRONT)
		{
			const CTile *pTileData = static_cast<const CTile *>(pData);
			for(size_t TileIndex = 0; TileIndex < TilemapCount; ++TileIndex)
			{
				if((TileIndex & 4095) == 0 && Cancelled && Cancelled())
					return std::make_pair(nullptr, 0);
				if(pTileData[TileIndex].m_Skip != 0)
				{
					log_error("map/load", "Tile data of layer %d in group %d contains non-zero skip value %d at index %" PRIzu " but version %d does not use tileskip.",
						LayerIndex, GroupIndex, pTileData[TileIndex].m_Skip, TileIndex, LayerVersion);
					return std::make_pair(nullptr, 0);
				}
				if(pTileData[TileIndex].m_MustBe0 != 0)
				{
					log_error("map/load", "Tile data of layer %d in group %d contains non-zero padding value %d at index %" PRIzu ".",
						LayerIndex, GroupIndex, pTileData[TileIndex].m_MustBe0, TileIndex);
					return std::make_pair(nullptr, 0);
				}
			}
		}
		else if(LayerType == LAYERTYPE_SPEEDUP)
		{
			const CSpeedupTile *pSpeedupData = static_cast<const CSpeedupTile *>(pData);
			for(size_t TileIndex = 0; TileIndex < TilemapCount; ++TileIndex)
			{
				if((TileIndex & 4095) == 0 && Cancelled && Cancelled())
					return std::make_pair(nullptr, 0);
				if(pSpeedupData[TileIndex].m_MustBe0 != 0)
				{
					log_error("map/load", "Speedup tile data of layer %d in group %d contains non-zero padding value %d at index %" PRIzu ".",
						LayerIndex, GroupIndex, pSpeedupData[TileIndex].m_MustBe0, TileIndex);
					return std::make_pair(nullptr, 0);
				}
			}
		}
		return std::make_pair(pRaw.release(), Size);
	});

	return true;
}

extern IEngineMap *CreateEngineMap(IStorage *pStorage) { return new CMap(pStorage); }
