/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "mapimages.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/perf_timer.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/components/assets_resource_registry.h>
#include <game/client/components/qmclient/map_image_decode_job.h>
#include <game/client/components/qmclient/map_image_stream.h>
#include <game/client/components/qmclient/map_preview_tiles.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <vector>

static bool ImageDataSizeValid(const CImageInfo &Image, size_t &DataSize)
{
	return Image.DataSize(DataSize) && DataSize != 0;
}

static bool ResolveEntitiesImagePath(IStorage *pStorage, const char *pEntitiesPath, int ModType, char *pOut, size_t OutSize)
{
	if(pStorage == nullptr || pEntitiesPath == nullptr || ModType < 0 || ModType >= MAP_IMAGE_MOD_TYPE_COUNT)
		return false;
	const char *pModName = gs_apModEntitiesNames[ModType];
	str_format(pOut, OutSize, "%s/%s.png", pEntitiesPath, pModName);
	if(pStorage->FileExists(pOut, IStorage::TYPE_ALL))
		return true;
	if(ModType == MAP_IMAGE_MOD_TYPE_DDNET)
	{
		str_format(pOut, OutSize, "%s.png", pEntitiesPath);
		if(pStorage->FileExists(pOut, IStorage::TYPE_ALL))
			return true;
	}
	str_format(pOut, OutSize, "editor/entities_clear/%s.png", pModName);
	return pStorage->FileExists(pOut, IStorage::TYPE_ALL);
}

class CMapImages::CHookPreviewDecodeJob final : public IJob
{
	IStorage *m_pStorage;
	char m_aEntitiesPath[IO_MAX_PATH_LENGTH];
	int m_ModType;

	void Run() override
	{
		if(State() == STATE_ABORTED || !ResolveEntitiesImagePath(m_pStorage, m_aEntitiesPath, m_ModType, m_aSourcePath, sizeof(m_aSourcePath)))
			return;
		void *pFileData = nullptr;
		unsigned FileSize = 0;
		if(State() == STATE_ABORTED || !m_pStorage->ReadFile(m_aSourcePath, IStorage::TYPE_ALL, &pFileData, &FileSize))
			return;
		std::unique_ptr<void, decltype(&free)> pFile(pFileData, free);
		COwnedImage Source;
		if(State() == STATE_ABORTED || !CImageLoader::LoadPng(pFileData, FileSize, m_aSourcePath, Source.Image()))
			return;
		pFile.reset();
		m_Success = m_Tiles.Extract(Source.Image(), *this);
	}

public:
	CHookPreviewDecodeJob(IStorage *pStorage, const char *pEntitiesPath, int ModType, bool Interactive) :
		IJob(Interactive ? EPriority::INTERACTIVE : EPriority::BACKGROUND),
		m_pStorage(pStorage),
		m_ModType(ModType),
		m_Interactive(Interactive)
	{
		str_copy(m_aEntitiesPath, pEntitiesPath);
		Abortable(true);
	}

	CQmHookPreviewTiles m_Tiles;
	char m_aSourcePath[IO_MAX_PATH_LENGTH] = "";
	bool m_Success = false;
	bool m_Interactive; // 仅主线程在真正请求预览时更新优先级。
	uint64_t m_LastUploadFrame = 0;
};

static void LogEntityTexturePrewarm(
	const IClient *pClient,
	const char *pState,
	int Slot,
	int ModType,
	bool Masked,
	bool Blank,
	int Layer,
	int Step,
	int TotalSteps,
	const CImageInfo *pImage,
	double DecodeMs,
	double StepMs,
	double TotalMs,
	const char *pPath,
	const char *pDetail = nullptr)
{
	if(!QmPerfEnabled())
		return;

	const char *pModName = ModType >= 0 && ModType < MAP_IMAGE_MOD_TYPE_COUNT ? gs_apModEntitiesNames[ModType] : "unknown";
	size_t ImageWidth = 0;
	size_t ImageHeight = 0;
	size_t TextureBytes = 0;
	if(pImage != nullptr)
	{
		ImageWidth = pImage->m_Width;
		ImageHeight = pImage->m_Height;
		(void)pImage->DataSize(TextureBytes);
	}
	char aDetail[128] = "";
	if(pDetail != nullptr && pDetail[0] != '\0')
		str_format(aDetail, sizeof(aDetail), " detail=%s", pDetail);

	char aPayload[1024];
	str_format(aPayload, sizeof(aPayload),
		"event=entity_texture_prewarm state=%s slot=%d mod=%s masked=%d blank=%d layer=%d step=%d steps=%d image_w=%zu image_h=%zu texture_bytes=%zu decode_ms=%.2f step_ms=%.3f total_ms=%.2f path=\"%s\"%s",
		pState, Slot, pModName, Masked ? 1 : 0, Blank ? 1 : 0, Layer, Step, TotalSteps,
		ImageWidth, ImageHeight, TextureBytes, DecodeMs, StepMs, TotalMs, pPath != nullptr ? pPath : "", aDetail);
	QmPerfLogPayload("perf/connect", aPayload, pClient, "assets");
}

CMapImages::CMapImages()
{
	m_Count = 0;
	std::fill(std::begin(m_aEntitiesIsLoaded), std::end(m_aEntitiesIsLoaded), false);
	m_SpeedupArrowIsLoaded = false;
	m_TuneColorsIsLoaded = false;

	str_copy(m_aEntitiesPath, "editor/entities_clear");

	static_assert(std::size(gs_apModEntitiesNames) == MAP_IMAGE_MOD_TYPE_COUNT, "Mod name string count is not equal to mod type count");
}

CMapImages::~CMapImages()
{
	CancelImageLoad();
	if(m_pHookPreviewJob)
		m_pHookPreviewJob->Abort();
	CancelEntitiesPrewarm(false);
}

void CMapImages::OnInit()
{
	m_TextureScale = g_Config.m_ClTextEntitiesSize;
	InitOverlayTextures();

	const auto Selection = ResolveEntitiesAssetSelection(g_Config.m_ClAssetsEntities, g_Config.m_QmBlankAssetFallback != 0);
	str_copy(m_aEntitiesPath, Selection.m_Path.c_str());
	m_EntitiesIsBlank = Selection.m_IsBlank;
	m_QmEntityOverlayFreezeColor = g_Config.m_QmEntityOverlayFreezeColor;
	m_QmEntityOverlayPendingFreezeColor = m_QmEntityOverlayFreezeColor;
	m_QmEntityOverlayFreezeColorChangedAt = 0;

	Console()->Chain("cl_text_entities_size", ConchainClTextEntitiesSize, this);

	// 空闲预热：后台解码设置页预览所需的实体 tile，
	// 把 PNG 解码成本挪离设置页首次点击，菜单会话不再加载完整 entities。
	RequestHookPreviewTileTextures();
}

void CMapImages::CancelImageLoad()
{
	// 销毁协程帧时一并撤销所有尚未提交的解码槽。
	m_ImageLoad = {};
}

void CMapImages::AdvanceImageLoad(CMapLoadTask::TClock::time_point Deadline)
{
	if(!Graphics()->IsIdle())
		return;
	if(Deadline == CMapLoadTask::TClock::time_point::max())
		Deadline = CMapLoadTask::TClock::now() + QmLoadingFrameBudget(Graphics()->ScreenRefreshRate()).m_Resources;
	// 地图图片在等待解码时先安排小图集的后台构建。此处不提交实体纹理，仍由原预算控制上传。
	if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING && FinishEntitiesPrewarmDecode() && m_EntityAtlasQueue.CanOverlap())
		(void)m_EntityAtlasQueue.Prefetch(*Engine(), NeedTuneAtlas());
	if(m_ImageLoad.Resume(Deadline))
		m_ImageLoad = {};
}

void CMapImages::OnStateChange(int NewState, int OldState)
{
	// 完成连接后不再持有准备任务。离线仍要回收上一张地图的纹理，实体图集继续跨图保留。
	if(NewState < IClient::STATE_ONLINE)
		Unload();
}

void CMapImages::OnShutdown()
{
	HookPreviewInvalidate();
	CancelEntitiesPrewarm();
	ClearEntityTiles(true);
	Unload();
}

void CMapImages::Unload()
{
	CancelImageLoad();
	if(m_Count > 0)
		m_Textures.Unload(*Graphics(), m_Count);
	m_Count = 0;
}

static IGraphics::CTextureHandle UploadEmbeddedMapImage(IGraphics &Graphics, IMap &Map, int DataIndex, CImageInfo &Image,
	int MaxDimension, int Flags, const char *pPath)
{
	const auto Unload = [DataIndex](IMap *pSource) { pSource->UnloadData(DataIndex); };
	const std::unique_ptr<IMap, decltype(Unload)> Guard(&Map, Unload);
	Image.m_pData = static_cast<uint8_t *>(Map.GetData(DataIndex));
	const int LoadedSize = Map.GetDataSize(DataIndex);
	size_t Bytes = 0;
	if(!Image.m_pData || LoadedSize <= 0 || !Image.DataSize(Bytes) || static_cast<size_t>(LoadedSize) < Bytes)
	{
		log_error("mapimages", "Failed to load embedded map texture '%s'.", pPath);
		return {};
	}
	COwnedImage Owned;
	auto &Upload = Owned.Image();
	int Width = 0;
	int Height = 0;
	if(MapImageStream::ResizeDimensions(Image, MaxDimension, Width, Height))
	{
		Upload.m_Width = Width;
		Upload.m_Height = Height;
		Upload.m_Format = Image.m_Format;
		Upload.m_pData = ResizeImage(Image.m_pData, static_cast<int>(Image.m_Width), static_cast<int>(Image.m_Height), Width, Height, 4);
	}
	else if(static_cast<size_t>(LoadedSize) == Bytes)
	{
		// 仅转移没有尾部填充、未被其他图层固定的块。借用方和缩放失败仍可从原像素上传。
		if(auto *pPixels = static_cast<uint8_t *>(Map.TakeData(DataIndex)))
		{
			Upload = std::move(Image);
			Upload.m_pData = pPixels;
			return Graphics.LoadTextureRawMove(Upload, Flags, pPath);
		}
	}
	return Upload.m_pData ? Graphics.LoadTextureRawMove(Upload, Flags, pPath) : Graphics.LoadTextureRaw(Image, Flags, pPath);
}

CMapLoadTask CMapImages::LoadMapImages(CLayers *pLayers, IMap *pMap, EImageLoadMode Mode, std::string MapPath, SMapImageUsage Usage)
{
	const bool Live = Mode == EImageLoadMode::ASYNC;
	const bool Demo = Mode == EImageLoadMode::DEMO;
	// 连接和回放要等待实际地图。独立的背景加载不能挤占同一优先级队列。
	const auto Priority = (Demo || this == &GameClient()->m_MapImages) ? IJob::EPriority::INTERACTIVE : IJob::EPriority::NORMAL;
	if(Usage.m_Count < 0 && !Usage.Collect(*pLayers))
		co_return;
	m_Count = Usage.m_Count;
	bool ShowWarning = Usage.m_ShowWarning;
	if(!m_Count && !ShowWarning)
		co_return;
	const int TextureLoadFlag = Graphics()->TextureLoadFlags();
	const int TileOnlyFlag = Graphics()->HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0;
	const auto SubmitDecode = [this](const std::shared_ptr<CMapImageDecodeJob> &pJob) {
		return Engine()->TryAddJob(pJob);
	};

	CMapImageRequests Requests;
	CMapImagePrefetch Prefetch;
	const auto UploadNext = [&] {
		if(Demo)
			Prefetch.WaitForDemoSlice(CMapLoadTask::SliceDeadline());
		const auto Slot = Prefetch.PopReady(CMapLoadTask::SliceExpired() || (Live && !Graphics()->IsIdle()));
		if(!Slot.m_pJob)
			return false;
		auto &Job = *Slot.m_pJob;
		const bool External = !Job.m_pEmbeddedMap;
		auto &Texture = m_Textures[Slot.m_Index];
		double SubmitMs = 0.0;
		if(Job.CanPublish())
		{
			CPerfTimer Timer(Slot.m_Trace);
			if(External)
				Texture = Graphics()->FinishExternalTexture(Job.m_Image, Slot.m_LoadFlags, Job.m_Path.c_str(), Job.m_PngliteIncompatible);
			else if(Job.m_Image.m_pData)
				Texture = Graphics()->LoadTextureRawMove(Job.m_Image, Slot.m_LoadFlags, Job.m_Path.c_str());
			else if(Demo && !Job.m_pEmbeddedMap->IsOpen())
			{
				// 回放地图可能只有当前已打开的句柄可读。借用的像素不能留在作业所有的 Image 中。
				CImageInfo Info = std::move(Job.m_Image);
				Texture = UploadEmbeddedMapImage(*Graphics(), *pMap, Job.m_MapDataIndex, Info, Job.m_MaxDimension, Slot.m_LoadFlags, Job.m_Path.c_str());
			}
			else
				log_error("mapimages", "Failed to decompress embedded map image %d.", Slot.m_Index);
			SubmitMs = Timer.ElapsedMs();
		}
		ShowWarning |= !Texture.IsValid() || Texture.IsNullTexture();
		if(Slot.m_Trace)
		{
			char aExtra[224];
			str_format(aExtra, sizeof(aExtra), "image=%d external=%d read_ms=%.3f decode_ms=%.3f submit_ms=%.3f read_includes_decode=%d",
				Slot.m_Index, External ? 1 : 0, Job.m_ReadMs, Job.m_DecodeMs, SubmitMs, External ? 0 : 1);
			QmPerfLogStage("perf/connect", "map_image_prepare", Job.m_ReadMs + Job.m_DecodeMs + SubmitMs, true, Client(), nullptr, nullptr, aExtra);
		}
		return true;
	};

	// load new textures
	for(int i = 0; i < m_Count; i++)
	{
		if(Usage.m_aFlags[i] == 0)
		{
			// skip loading unused images
			continue;
		}

		const bool UsedByTiles = (Usage.m_aFlags[i] & SMapImageUsage::TILE) != 0;
		const bool UsedByQuads = (Usage.m_aFlags[i] & SMapImageUsage::QUAD) != 0;
		const int LoadFlag = (UsedByTiles ? TextureLoadFlag : 0) | (UsedByQuads ? 0 : TileOnlyFlag);
		// 只有 quad 背景可以做等比缩放；tile 图集的 UV 依赖原始像素尺寸。
		// quad-only 图无调用方配置时也有 4096 上限，避免巨型背景图全尺寸加载。
		const int QuadLimit = UsedByTiles ? 0 : MapImageQuadMaxDimension(m_MaxTextureDimension);
		const auto ImageItem = MapRenderItems::ReadImage(*pMap, Usage.m_Start + i);
		if(!ImageItem)
		{
			log_error("mapimages", "Failed to load truncated map image %d.", i);
			ShowWarning = true;
			continue;
		}

		// 等待前一张纹理时协程可能被取消，不能在挂起期间持有地图借出的名字。
		char aName[IO_MAX_PATH_LENGTH];
		const char *pMapName = pMap->GetDataString(ImageItem->m_ImageName);
		str_copy(aName, pMapName ? pMapName : "");
		pMap->UnloadData(ImageItem->m_ImageName);
		if(aName[0] == '\0' && ImageItem->m_External)
		{
			log_error("mapimages", "Failed to load map image %d: failed to load name.", i);
			ShowWarning = true;
			continue;
		}
		const char *pName = aName[0] ? aName : "(error)";
		if(ImageItem->m_Version > 1 && ImageItem->m_MustBe1 != 1)
		{
			log_error("mapimages", "Failed to load map image %d '%s': invalid map image type.", i, pName);
			ShowWarning = true;
			continue;
		}

		if(!ImageItem->m_External && (ImageItem->m_Width <= 0 || ImageItem->m_Height <= 0))
		{
			log_error("mapimages", "Failed to load map image %d '%s': invalid image dimensions.", i, pName);
			ShowWarning = true;
			continue;
		}

		char aPath[IO_MAX_PATH_LENGTH];
		if(ImageItem->m_External)
			MapImageStream::ExternalPath(aPath, sizeof(aPath), pName, Client()->IsSixup());
		else
			str_format(aPath, sizeof(aPath), "embedded: %s", pName);
		// 同步入口原本直接 LoadTexture，回放搬到后台后也不缩小这类外部图片。
		const int MaxTextureDimension = !Live && ImageItem->m_External ? 0 : QuadLimit;
		const int Previous = Requests.Previous(i, *ImageItem, aPath, LoadFlag, MaxTextureDimension);
		while(Previous >= 0 && Prefetch.Pending(Previous))
		{
			if(!UploadNext())
			{
				Prefetch.BeginSlice();
				co_await std::suspend_always{};
			}
		}
		if(m_Textures.Reuse(i, Previous))
			continue;

		const int FileDataSize = ImageItem->m_External ? 0 : pMap->GetDataSize(ImageItem->m_ImageData);
		CImageInfo ImageInfo;
		ImageInfo.m_Width = ImageItem->m_Width;
		ImageInfo.m_Height = ImageItem->m_Height;
		ImageInfo.m_Format = CImageInfo::FORMAT_RGBA;
		size_t ImageDataSize = 0;
		const bool DemoWorker = Demo && (ImageItem->m_External || (!MapPath.empty() && pMap->CanReadCompressedData(ImageItem->m_ImageData)));
		if(Live || DemoWorker)
		{
			if(!ImageItem->m_External && (FileDataSize <= 0 || !ImageInfo.DataSize(ImageDataSize) || static_cast<size_t>(FileDataSize) < ImageDataSize))
			{
				log_error("mapimages", "Failed to load embedded map image %d: invalid pixel data size.", i);
				ShowWarning = true;
				continue;
			}
			while(!Prefetch.Prepare(FileDataSize))
			{
				if(!UploadNext())
				{
					Prefetch.BeginSlice();
					co_await std::suspend_always{};
				}
			}
			const bool Trace = QmPerfEnabled();
			const auto Prepare = [&] {
				auto pJob = std::make_shared<CMapImageDecodeJob>(Storage(), aPath, Trace, Priority, Demo);
				pJob->m_MaxDimension = MaxTextureDimension;
				if(!ImageItem->m_External)
				{
					pJob->m_pEmbeddedMap = Prefetch.NextReader();
					pJob->m_MapPath = MapPath;
					pJob->m_MapDataIndex = ImageItem->m_ImageData;
					pJob->m_Image.m_Width = ImageInfo.m_Width;
					pJob->m_Image.m_Height = ImageInfo.m_Height;
					pJob->m_Image.m_Format = ImageInfo.m_Format;
				}
				return pJob;
			};
			auto Decode = StartMapImageDecodeOrInline(Prepare, SubmitDecode);
			if(Decode.m_pJob)
			{
				Prefetch.Push({std::move(Decode.m_pJob), i, LoadFlag, FileDataSize, Trace});
				while(Prefetch.Full() && !UploadNext())
				{
					Prefetch.BeginSlice();
					co_await std::suspend_always{};
				}
				continue;
			}
			if(!Demo)
			{
				log_error("mapimages", "Failed to prepare map image %d '%s': insufficient resources to start decoding.", i, pName);
				ShowWarning = true;
				continue;
			}
		}

		// 回放的旧版、已修改或带处理器的图片仍从当前地图读取，不可用另一个文件读取器替代。
		while(!Prefetch.Empty())
		{
			if(!UploadNext())
			{
				Prefetch.BeginSlice();
				co_await std::suspend_always{};
			}
		}
		if(ImageItem->m_External)
			m_Textures[i] = Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL, LoadFlag);
		else
			m_Textures[i] = UploadEmbeddedMapImage(*Graphics(), *pMap, ImageItem->m_ImageData, ImageInfo, MaxTextureDimension, LoadFlag, aPath);
		ShowWarning |= !m_Textures[i].IsValid() || m_Textures[i].IsNullTexture();
		if(CMapLoadTask::SliceExpired())
			co_await std::suspend_always{};
	}
	while(!Prefetch.Empty())
	{
		if(!UploadNext())
		{
			Prefetch.BeginSlice();
			co_await std::suspend_always{};
		}
	}
	if(ShowWarning)
	{
		// 警告队列分配失败时，保留已经完成的纹理。
		try
		{
			Client()->AddWarning(SWarning(Localize("Some map images could not be loaded. Check the local console for details.")));
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
	}
}

void CMapImages::OnMapLoad()
{
	IMap *pMap = Kernel()->RequestInterface<IMap>();
	CLayers *pLayers = GameClient()->Layers();
	Unload();
	// 实体纹理跨地图保留。OnMapLoad 只卸载地图图片，不能顺带取消启动阶段
	// 已经开始的实体纹理预热；若此前被配置切换取消，这里按当前游戏信息重新启动。
	PrewarmEntities();
	const bool Demo = GameClient()->IsPreparingDemoMap();
	const bool Live = Client()->State() == IClient::STATE_LOADING;
	const auto Mode = Demo ? EImageLoadMode::DEMO : Live ? EImageLoadMode::ASYNC :
							       EImageLoadMode::IMMEDIATE;
	m_ImageLoad = LoadMapImages(pLayers, pMap, Mode, Client()->GetCurrentMapPath());
	if(Demo)
		GameClient()->PrepareDemoMapResources([this](auto Deadline) { return m_ImageLoad.Resume(Deadline); });
	else if(!Live)
		m_ImageLoad.Finish();
	if(m_ImageLoad.Done())
		m_ImageLoad = {};
}

void CMapImages::LoadBackground(class CLayers *pLayers, class IMap *pMap)
{
	Unload();
	LoadMapImages(pLayers, pMap, EImageLoadMode::IMMEDIATE).Finish();
}

static EMapImageModType GetEntitiesModType(const CGameInfo &GameInfo)
{
	if(GameInfo.m_EntitiesFDDrace)
		return MAP_IMAGE_MOD_TYPE_FDDRACE;
	else if(GameInfo.m_EntitiesDDNet)
		return MAP_IMAGE_MOD_TYPE_DDNET;
	else if(GameInfo.m_EntitiesDDRace)
		return MAP_IMAGE_MOD_TYPE_DDRACE;
	else if(GameInfo.m_EntitiesRace)
		return MAP_IMAGE_MOD_TYPE_RACE;
	else if(GameInfo.m_EntitiesBW)
		return MAP_IMAGE_MOD_TYPE_BLOCKWORLDS;
	else if(GameInfo.m_EntitiesFNG)
		return MAP_IMAGE_MOD_TYPE_FNG;
	else if(GameInfo.m_EntitiesVanilla)
		return MAP_IMAGE_MOD_TYPE_VANILLA;
	else
		return MAP_IMAGE_MOD_TYPE_DDNET;
}

IGraphics::CTextureHandle CMapImages::GetEntities(EMapImageEntityLayerType EntityLayerType)
{
	const bool EntitiesAreMasked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const EMapImageModType EntitiesModType = GetEntitiesModType(GameClient()->m_GameInfo);
	const int EntityTextureSlot = (EntitiesModType * 2) + (int)EntitiesAreMasked;

	// 首次绘制只补齐缺少的图层，不等待后台任务。源格式或配置已变化时走完整的同步加载。
	if(!m_aEntitiesIsLoaded[EntityTextureSlot] &&
		m_QmEntityPrewarmState != EQmEntityPrewarmState::NONE &&
		m_QmEntityPrewarmState != EQmEntityPrewarmState::FAILED &&
		m_QmEntityPrewarmModType == EntitiesModType && m_QmEntityPrewarmMasked == EntitiesAreMasked)
	{
		if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING)
			(void)FinishEntitiesPrewarmDecode();
		while(m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING &&
			m_QmEntityPrewarmFreezeColor == g_Config.m_QmEntityOverlayFreezeColor && AdvanceEntitiesPrewarmStep(true))
		{
		}
		if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING ||
			m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING)
			CancelEntitiesPrewarm();
	}

	if(!m_aEntitiesIsLoaded[EntityTextureSlot])
	{
		const bool Trace = QmPerfEnabled() && Client()->State() == IClient::STATE_LOADING;
		CPerfTimer Timer(Trace);
		m_aEntitiesIsLoaded[EntityTextureSlot] = true;

		int TextureLoadFlag = 0;
		if(Graphics()->HasTextureArraysSupport())
			TextureLoadFlag = (Graphics()->TextureLoadFlags()) | IGraphics::TEXLOAD_NO_2D_TEXTURE;

		CImageInfo ImgInfo;
		char aPath[IO_MAX_PATH_LENGTH] = "";
		// 先探测存在性再解码：缺失路径不进 LoadPng，避免每次会话刷无害报错。
		if(ResolveEntitiesImagePath(Storage(), m_aEntitiesPath, EntitiesModType, aPath, sizeof(aPath)))
			Graphics()->LoadPng(ImgInfo, aPath, IStorage::TYPE_ALL);

		// 内置 blank 在关闭回退时按默认实体图尺寸造透明层；开启时保留默认图。
		if(m_EntitiesIsBlank && ImgInfo.m_pData != nullptr)
			ClearImageToTransparent(ImgInfo);

		if(ImgInfo.m_pData != nullptr)
		{
			const CEntityAtlasQueue::SStyle Style{EntitiesModType, EntitiesAreMasked, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityOverlayFreezeColor))};
			CEntityAtlasQueue::SMovingTiles Moving(Style);
			Moving.Prepare(ImgInfo);
			PublishMovingTiles(EntityTextureSlot, Moving, aPath);
			CEntityAtlasQueue::PrepareSource(ImgInfo);

			for(int LayerType = 0; LayerType < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT; ++LayerType)
			{
				auto &Texture = m_aaEntitiesTextures[EntityTextureSlot][LayerType];
				dbg_assert(!Texture.IsValid(), "entities texture already loaded when it should not be");
				CImageInfo Layer;
				if(CEntityAtlasQueue::Build(ImgInfo, Layer, LayerType, Style))
					Texture = Graphics()->LoadTextureRawMove(Layer, TextureLoadFlag, aPath);
				else
					log_error("mapimages", "Failed to allocate entity layer %d.", LayerType);
			}

			if(Graphics()->HasTextureArraysSupport() && !m_TuneColorsIsLoaded)
			{
				CImageInfo TuneMap;
				if(CEntityAtlasQueue::Build(ImgInfo, TuneMap, CEntityAtlasQueue::TUNE_COLORS, Style))
				{
					m_TuneColorMapTexture = Graphics()->LoadTextureRawMove(TuneMap, TextureLoadFlag);
					m_TuneColorsIsLoaded = true;
				}
				else
					log_error("mapimages", "Failed to allocate tune color texture.");
			}
			ImgInfo.Free();
		}
		if(Trace)
			QmPerfLogStage("perf/connect", "entity_texture_prepare", Timer.ElapsedMs(), true, Client());
	}

	return m_aaEntitiesTextures[EntityTextureSlot][EntityLayerType];
}

void CMapImages::ClearEntityTiles(bool Unload)
{
	for(auto &aaSlots : m_aaEntities2DTextures)
		for(auto &aLayer : aaSlots)
			for(auto &Texture : aLayer)
			{
				if(Unload && Graphics()->IsTextureHandleAllocated(Texture))
					Graphics()->UnloadTexture(&Texture);
				Texture.Invalidate();
			}
	for(auto &aaSlots : m_aaEntities2DTileInfo)
		for(auto &aLayer : aaSlots)
			for(auto &Info : aLayer)
				Info = {};
}

void CMapImages::UploadEntityTile(int Slot, int Layer, int Tile, CImageInfo &Image, const char *pPath)
{
	const float UVInset = 0.5f / static_cast<float>(Image.m_Width);
	auto Texture = Graphics()->LoadTextureRawMove(Image, 0, pPath);
	if(!Texture.IsValid() || Texture.IsNullTexture())
		return;
	auto &Current = m_aaEntities2DTextures[Slot][Layer][Tile];
	if(Graphics()->IsTextureHandleAllocated(Current))
		Graphics()->UnloadTexture(&Current);
	Current = Texture;
	m_aaEntities2DTileInfo[Slot][Layer][Tile].m_UVInset = UVInset;
}

void CMapImages::PublishMovingTiles(int Slot, CEntityAtlasQueue::SMovingTiles &Tiles, const char *pPath)
{
	for(int Tile = 0; Tile < 256; ++Tile)
	{
		auto &Image = Tiles.m_aTiles[Tile].Image();
		if(Image.m_pData)
			UploadEntityTile(Slot, MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, Tile, Image, pPath);
	}
}

IGraphics::CTextureHandle CMapImages::GetEntities2DTile(EMapImageEntityLayerType EntityLayerType, int TileIndex)
{
	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const auto Mod = GetEntitiesModType(GameClient()->m_GameInfo);
	if(!CEntityAtlasQueue::ValidTile(EntityLayerType, Masked, Mod, TileIndex))
		return {};
	const int Slot = Mod * 2 + static_cast<int>(Masked);
	auto &Texture = m_aaEntities2DTextures[Slot][EntityLayerType][TileIndex];
	if(Graphics()->IsTextureHandleAllocated(Texture))
		return Texture;
	Texture.Invalidate();
	// 正在解码同一份源图时不在绘制线程重复读取整张 PNG。
	if((m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING || m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING) &&
		m_QmEntityPrewarmModType == Mod && m_QmEntityPrewarmMasked == Masked)
		return {};

	COwnedImage Source, Tile;
	char aPath[IO_MAX_PATH_LENGTH];
	if(!ResolveEntitiesImagePath(Storage(), m_aEntitiesPath, Mod, aPath, sizeof(aPath)) ||
		!Graphics()->LoadPng(Source.Image(), aPath, IStorage::TYPE_ALL))
		return {};
	if(m_EntitiesIsBlank)
		ClearImageToTransparent(Source.Image());
	const CEntityAtlasQueue::SStyle Style{Mod, Masked, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityOverlayFreezeColor))};
	if(CEntityAtlasQueue::BuildTile(Source.Image(), Tile, EntityLayerType, TileIndex, Style))
		UploadEntityTile(Slot, EntityLayerType, TileIndex, Tile.Image(), aPath);
	return Texture;
}

CMapImages::SQmEntityTile2DInfo CMapImages::GetEntities2DTileInfo(EMapImageEntityLayerType EntityLayerType, int TileIndex)
{
	if(EntityLayerType < 0 || EntityLayerType >= MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT || TileIndex < 0 || TileIndex >= 256)
		return {};
	const bool EntitiesAreMasked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const EMapImageModType EntitiesModType = GetEntitiesModType(GameClient()->m_GameInfo);
	const int Slot = (EntitiesModType * 2) + (int)EntitiesAreMasked;
	return m_aaEntities2DTileInfo[Slot][EntityLayerType][TileIndex];
}

void CMapImages::OnEntityGraphicsReset()
{
	// 旧设备的纹理槽可能已复用，直接作废，不能向新设备提交旧句柄的卸载。
	const bool Rebuild = !EntitiesPrewarmFinished() || std::any_of(std::begin(m_aEntitiesIsLoaded), std::end(m_aEntitiesIsLoaded), [](bool Loaded) { return Loaded; });
	CancelEntitiesPrewarm(false);
	ClearEntityTiles(false);
	for(auto &Texture : m_aEntitiesPrewarmTextures)
		Texture.Invalidate();
	m_EntitiesPrewarmTuneTexture.Invalidate();
	for(auto &aSet : m_aaEntitiesTextures)
		for(auto &Texture : aSet)
			Texture.Invalidate();
	std::fill(std::begin(m_aEntitiesIsLoaded), std::end(m_aEntitiesIsLoaded), false);
	m_StaleEntitySlot = -1;
	m_TuneColorMapTexture.Invalidate();
	m_TuneColorsIsLoaded = false;
	m_SpeedupArrowTexture.Invalidate();
	m_SpeedupArrowIsLoaded = false;
	for(auto &Texture : m_aHookPreviewTileTextures)
		Texture.Invalidate();
	HookPreviewInvalidate();
	if(m_OverlayBottomTexture.IsValid() || m_OverlayTopTexture.IsValid() || m_OverlayCenterTexture.IsValid())
	{
		m_OverlayBottomTexture.Invalidate();
		m_OverlayTopTexture.Invalidate();
		m_OverlayCenterTexture.Invalidate();
		InitOverlayTextures();
	}
	if(Rebuild)
		PrewarmEntities();
}

void CMapImages::PrewarmEntities()
{
	if(Engine() == nullptr || Storage() == nullptr)
		return;
	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameClient()->m_GameInfo);
	if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING ||
		m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING ||
		m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE)
	{
		if(m_QmEntityPrewarmModType == ModType && m_QmEntityPrewarmMasked == Masked)
			return;
	}
	// 启动阶段可能先按默认 GameInfo 预热；后续拿到真实服务器信息时必须允许
	// 切换目标，不能因为“已有预热”把新的 entities 槽位挡掉。
	PrewarmEntitiesForGameInfo(GameClient()->m_GameInfo);
}

void CMapImages::PrewarmEntitiesForGameInfo(const CGameInfo &GameInfo, bool ReplaceLoaded)
{
	if(Engine() == nullptr || Storage() == nullptr)
		return;

	const bool Masked = !GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameInfo);
	const int Slot = (ModType * 2) + (int)Masked;
	const int TotalSteps = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + (Graphics()->HasTextureArraysSupport() ? 1 : 0);
	const bool SameTarget = m_QmEntityPrewarmModType == ModType && m_QmEntityPrewarmMasked == Masked;
	if(SameTarget && (m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING || m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING))
		return;
	if(SameTarget && m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE)
		return;

	// 连接信息确认后目标 mod 可能变化。已完成的其他槽位纹理保持跨地图可用，
	// 但未完成的半成品必须卸载，避免切换目标后留下无主纹理。
	if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING || m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING)
		CancelEntitiesPrewarm(true);
	else if(m_QmEntityPrewarmState != EQmEntityPrewarmState::NONE)
		CancelEntitiesPrewarm(false);

	ReplaceLoaded = ReplaceLoaded || Slot == m_StaleEntitySlot;
	if(m_aEntitiesIsLoaded[Slot] && !ReplaceLoaded)
	{
		m_QmEntityPrewarmModType = ModType;
		m_QmEntityPrewarmMasked = Masked;
		m_QmEntityPrewarmState = EQmEntityPrewarmState::COMPLETE;
		LogEntityTexturePrewarm(Client(), "reuse", Slot, ModType, Masked, m_EntitiesIsBlank,
			0, 0, TotalSteps, nullptr, 0.0, 0.0, 0.0, m_aEntitiesPath);
		return;
	}

	char aPath[IO_MAX_PATH_LENGTH];
	if(!ResolveEntitiesImagePath(Storage(), m_aEntitiesPath, ModType, aPath, sizeof(aPath)))
	{
		m_QmEntityPrewarmState = EQmEntityPrewarmState::FAILED;
		LogEntityTexturePrewarm(Client(), "missing", Slot, ModType, Masked, m_EntitiesIsBlank,
			0, 0, TotalSteps, nullptr, 0.0, 0.0, 0.0, m_aEntitiesPath, "no_image");
		return;
	}

	try
	{
		const int64_t StartNs = time_get_nanoseconds().count();
		const auto FreezeColor = g_Config.m_QmEntityOverlayFreezeColor;
		const CEntityAtlasQueue::SStyle Style{static_cast<EMapImageModType>(ModType), Masked, color_cast<ColorRGBA>(ColorHSLA(FreezeColor))};
		auto pMoving = std::make_shared<CEntityAtlasQueue::SMovingTiles>(Style);
		auto pJob = CEntityAtlasQueue::CreateDecodeJob(Storage(), aPath, m_EntitiesIsBlank, pMoving);
		if(!Engine()->TryAddJob(pJob))
		{
			m_QmEntityPrewarmState = EQmEntityPrewarmState::FAILED;
			LogEntityTexturePrewarm(Client(), "queue_failed", Slot, ModType, Masked, m_EntitiesIsBlank,
				0, 0, TotalSteps, nullptr, 0.0, 0.0, 0.0, aPath, "job_rejected");
			return;
		}
		m_pQmEntityPrewarmDecode = std::move(pJob);
		m_pMovingTiles = std::move(pMoving);
		m_EntityAtlasQueue.Reset();
		m_QmEntityPrewarmReusable = false;
		str_copy(m_aQmEntityPrewarmPath, aPath, sizeof(m_aQmEntityPrewarmPath));
		m_QmEntityPrewarmModType = ModType;
		m_QmEntityPrewarmMasked = Masked;
		m_QmEntityPrewarmFreezeColor = FreezeColor;
		m_EntitiesPrewarmReplaceLoaded = ReplaceLoaded;
		m_QmEntityPrewarmStartNs = StartNs;
		m_QmEntityPrewarmDecodeDoneNs = 0;
		m_QmEntityPrewarmNextStepNs = 0;
		m_QmEntityPrewarmState = EQmEntityPrewarmState::DECODING;
		LogEntityTexturePrewarm(Client(), "start", Slot, ModType, Masked, m_EntitiesIsBlank,
			0, 0, TotalSteps, nullptr, 0.0, 0.0, 0.0, aPath);
	}
	catch(const std::exception &Error)
	{
		log_error("mapimages", "Failed to start entity texture prewarm: %s", Error.what());
		m_QmEntityPrewarmState = EQmEntityPrewarmState::FAILED;
		LogEntityTexturePrewarm(Client(), "start_failed", Slot, ModType, Masked, m_EntitiesIsBlank,
			0, 0, TotalSteps, nullptr, 0.0, 0.0, 0.0, aPath, "exception");
	}
}

void CMapImages::CancelEntitiesPrewarm(bool UnloadPartialTextures)
{
	if(m_pQmEntityPrewarmDecode != nullptr)
	{
		m_pQmEntityPrewarmDecode->Abort();
		m_pQmEntityPrewarmDecode.reset();
	}
	m_EntityAtlasQueue.Reset();
	m_pMovingTiles.reset();
	m_QmEntityPrewarmReusable = false;
	if(UnloadPartialTextures)
	{
		for(auto &Texture : m_aEntitiesPrewarmTextures)
		{
			if(Texture.IsValid())
				Graphics()->UnloadTexture(&Texture);
			Texture.Invalidate();
		}
		if(m_EntitiesPrewarmTuneTexture.IsValid())
			Graphics()->UnloadTexture(&m_EntitiesPrewarmTuneTexture);
		m_EntitiesPrewarmTuneTexture.Invalidate();
	}
	m_aQmEntityPrewarmPath[0] = '\0';
	m_QmEntityPrewarmModType = -1;
	m_QmEntityPrewarmMasked = false;
	m_QmEntityPrewarmTextureLoadFlag = 0;
	m_QmEntityPrewarmStartNs = 0;
	m_QmEntityPrewarmDecodeDoneNs = 0;
	m_QmEntityPrewarmNextStepNs = 0;
	m_QmEntityPrewarmState = EQmEntityPrewarmState::NONE;
}

bool CMapImages::FinishEntitiesPrewarmDecode()
{
	if(m_QmEntityPrewarmState != EQmEntityPrewarmState::DECODING)
		return m_QmEntityPrewarmState == EQmEntityPrewarmState::BUILDING || m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE;
	if(m_pQmEntityPrewarmDecode == nullptr || !m_pQmEntityPrewarmDecode->Done())
		return false;
	if(m_pQmEntityPrewarmDecode->State() == IJob::STATE_DONE && m_pQmEntityPrewarmDecode->m_Image.m_pData != nullptr)
	{
		// 与解码任务共用所有权，最后一个图层退出后才释放像素。
		auto pSource = std::shared_ptr<const CImageInfo>(m_pQmEntityPrewarmDecode, &m_pQmEntityPrewarmDecode->m_Image);
		const CEntityAtlasQueue::SStyle Style{static_cast<EMapImageModType>(m_QmEntityPrewarmModType), m_QmEntityPrewarmMasked,
			color_cast<ColorRGBA>(ColorHSLA(m_QmEntityPrewarmFreezeColor))};
		if(m_EntityAtlasQueue.Begin(std::move(pSource), Style))
		{
			m_QmEntityPrewarmReusable = m_pQmEntityPrewarmDecode->m_NativeRgbaPng && !m_pQmEntityPrewarmDecode->m_PngliteIncompatible;
			m_pQmEntityPrewarmDecode.reset();
			m_QmEntityPrewarmDecodeDoneNs = time_get_nanoseconds().count();
			m_QmEntityPrewarmTextureLoadFlag = Graphics()->HasTextureArraysSupport() ?
								   (Graphics()->TextureLoadFlags() | IGraphics::TEXLOAD_NO_2D_TEXTURE) :
								   0;
			m_QmEntityPrewarmState = EQmEntityPrewarmState::BUILDING;
			const int Slot = (m_QmEntityPrewarmModType * 2) + (int)m_QmEntityPrewarmMasked;
			const int TotalSteps = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + (Graphics()->HasTextureArraysSupport() ? 1 : 0);
			const double DecodeMs = m_QmEntityPrewarmStartNs > 0 ? (double)(m_QmEntityPrewarmDecodeDoneNs - m_QmEntityPrewarmStartNs) / 1000000.0 : 0.0;
			LogEntityTexturePrewarm(Client(), "decoded", Slot, m_QmEntityPrewarmModType, m_QmEntityPrewarmMasked, m_EntitiesIsBlank,
				-1, 0, TotalSteps, m_EntityAtlasQueue.Source(), DecodeMs, 0.0, DecodeMs, m_aQmEntityPrewarmPath);
			return true;
		}
	}
	m_pQmEntityPrewarmDecode.reset();
	const int Slot = (m_QmEntityPrewarmModType * 2) + (int)m_QmEntityPrewarmMasked;
	const int TotalSteps = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + (Graphics()->HasTextureArraysSupport() ? 1 : 0);
	const int64_t NowNs = time_get_nanoseconds().count();
	const double TotalMs = m_QmEntityPrewarmStartNs > 0 ? (double)(NowNs - m_QmEntityPrewarmStartNs) / 1000000.0 : 0.0;
	LogEntityTexturePrewarm(Client(), "decode_failed", Slot, m_QmEntityPrewarmModType, m_QmEntityPrewarmMasked, m_EntitiesIsBlank,
		-1, 0, TotalSteps, nullptr, TotalMs, 0.0, TotalMs, m_aQmEntityPrewarmPath);
	CancelEntitiesPrewarm(true);
	m_QmEntityPrewarmState = EQmEntityPrewarmState::FAILED;
	return false;
}

bool CMapImages::NeedTuneAtlas() const
{
	return Graphics()->HasTextureArraysSupport() && (!m_TuneColorsIsLoaded || m_EntitiesPrewarmReplaceLoaded);
}

bool CMapImages::AdvanceEntitiesPrewarmStep(bool Required)
{
	if(m_QmEntityPrewarmState != EQmEntityPrewarmState::BUILDING)
		return m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE;

	const int64_t StepStartNs = time_get_nanoseconds().count();
	try
	{
		const int Slot = (m_QmEntityPrewarmModType * 2) + (int)m_QmEntityPrewarmMasked;
		const int TotalSteps = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + (Graphics()->HasTextureArraysSupport() ? 1 : 0);
		const double DecodeMs = m_QmEntityPrewarmStartNs > 0 && m_QmEntityPrewarmDecodeDoneNs > 0 ?
						(double)(m_QmEntityPrewarmDecodeDoneNs - m_QmEntityPrewarmStartNs) / 1000000.0 :
						0.0;
		const int Step = m_EntityAtlasQueue.Next();
		const bool NeedTune = NeedTuneAtlas();
		const int End = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + static_cast<int>(NeedTune);
		if(Step < End)
		{
			if(!Required && !m_EntityAtlasQueue.Prefetch(*Engine(), NeedTune))
				throw std::runtime_error("entity texture build queue unavailable");
			CImageInfo BuildImage;
			// RGB、WebP 回退或 PNG 兼容性警告需要原同步入口；预热已全部就绪时仍可直接发布。
			const auto Result = m_EntityAtlasQueue.Take(BuildImage, Required && m_QmEntityPrewarmReusable);
			if(Result == CEntityAtlasQueue::EResult::PENDING || (Result == CEntityAtlasQueue::EResult::FAILED && Required && !m_QmEntityPrewarmReusable))
				return false;
			if(Result != CEntityAtlasQueue::EResult::READY)
				throw std::runtime_error("entity texture build job failed");

			if(Step < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT)
			{
				m_aEntitiesPrewarmTextures[Step] = Graphics()->LoadTextureRawMove(
					BuildImage, m_QmEntityPrewarmTextureLoadFlag, m_aQmEntityPrewarmPath);
				if(!m_aEntitiesPrewarmTextures[Step].IsValid())
					throw std::runtime_error("entity texture upload could not be queued");
				const int64_t NowNs = time_get_nanoseconds().count();
				LogEntityTexturePrewarm(Client(), "layer", Slot, m_QmEntityPrewarmModType, m_QmEntityPrewarmMasked, m_EntitiesIsBlank,
					Step, m_EntityAtlasQueue.Next(), TotalSteps, m_EntityAtlasQueue.Source(), DecodeMs,
					(double)(NowNs - StepStartNs) / 1000000.0,
					m_QmEntityPrewarmStartNs > 0 ? (double)(NowNs - m_QmEntityPrewarmStartNs) / 1000000.0 : 0.0,
					m_aQmEntityPrewarmPath);
			}
			else
			{
				m_EntitiesPrewarmTuneTexture = Graphics()->LoadTextureRawMove(BuildImage, m_QmEntityPrewarmTextureLoadFlag);
				if(!m_EntitiesPrewarmTuneTexture.IsValid())
					throw std::runtime_error("tune texture upload could not be queued");
			}
			// 主线程仍按原预算上传，后台无需等下一个显示周期才开始准备后续图层。
			if(!Required && !m_EntityAtlasQueue.Prefetch(*Engine(), NeedTune))
				throw std::runtime_error("entity texture build queue unavailable");
			return true;
		}

		for(int LayerType = 0; LayerType < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT; ++LayerType)
		{
			Graphics()->UnloadTexture(&m_aaEntitiesTextures[Slot][LayerType]);
			m_aaEntitiesTextures[Slot][LayerType] = m_aEntitiesPrewarmTextures[LayerType];
			m_aEntitiesPrewarmTextures[LayerType].Invalidate();
		}
		if(m_EntitiesPrewarmTuneTexture.IsValid())
		{
			Graphics()->UnloadTexture(&m_TuneColorMapTexture);
			m_TuneColorMapTexture = m_EntitiesPrewarmTuneTexture;
			m_EntitiesPrewarmTuneTexture.Invalidate();
			m_TuneColorsIsLoaded = true;
		}
		else if(!Graphics()->HasTextureArraysSupport())
		{
			m_TuneColorMapTexture = m_aaEntitiesTextures[Slot][MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH];
			m_TuneColorsIsLoaded = true;
		}

		// 所有后台任务成功后一起发布，取消或换皮肤不会留下旧式样的移动砖。
		if(m_pMovingTiles)
		{
			PublishMovingTiles(Slot, *m_pMovingTiles, m_aQmEntityPrewarmPath);
			m_pMovingTiles.reset();
		}
		m_aEntitiesIsLoaded[Slot] = true;
		if(m_StaleEntitySlot == Slot)
			m_StaleEntitySlot = -1;
		m_QmEntityPrewarmState = EQmEntityPrewarmState::COMPLETE;
		const int64_t NowNs = time_get_nanoseconds().count();
		LogEntityTexturePrewarm(Client(), "complete", Slot, m_QmEntityPrewarmModType, m_QmEntityPrewarmMasked, m_EntitiesIsBlank,
			-1, TotalSteps, TotalSteps, m_EntityAtlasQueue.Source(), DecodeMs,
			(double)(NowNs - StepStartNs) / 1000000.0,
			m_QmEntityPrewarmStartNs > 0 ? (double)(NowNs - m_QmEntityPrewarmStartNs) / 1000000.0 : 0.0,
			m_aQmEntityPrewarmPath);
		m_EntityAtlasQueue.Reset();
		return true;
	}
	catch(const std::exception &Error)
	{
		log_error("mapimages", "Failed to prewarm entity textures: %s", Error.what());
		const int Slot = (m_QmEntityPrewarmModType * 2) + (int)m_QmEntityPrewarmMasked;
		const int TotalSteps = MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT + (Graphics()->HasTextureArraysSupport() ? 1 : 0);
		const int64_t NowNs = time_get_nanoseconds().count();
		LogEntityTexturePrewarm(Client(), "failed", Slot, m_QmEntityPrewarmModType, m_QmEntityPrewarmMasked, m_EntitiesIsBlank,
			-1, m_EntityAtlasQueue.Next(), TotalSteps, m_EntityAtlasQueue.Source(), 0.0,
			(double)(NowNs - StepStartNs) / 1000000.0,
			m_QmEntityPrewarmStartNs > 0 ? (double)(NowNs - m_QmEntityPrewarmStartNs) / 1000000.0 : 0.0,
			m_aQmEntityPrewarmPath, "exception");
		CancelEntitiesPrewarm(true);
		m_QmEntityPrewarmState = EQmEntityPrewarmState::FAILED;
		return false;
	}
}

void CMapImages::AdvanceEntitiesPrewarm()
{
	if(!Graphics()->IsIdle())
		return;
	if(m_QmEntityPrewarmState == EQmEntityPrewarmState::NONE ||
		m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE ||
		m_QmEntityPrewarmState == EQmEntityPrewarmState::FAILED)
		return;
	// 解码完成前只轮询，不占用上传预算；构建阶段按显示器刷新周期推进，
	// 避免进服后的正常帧一帧连做多层纹理上传。
	if(m_QmEntityPrewarmState == EQmEntityPrewarmState::DECODING)
	{
		if(!FinishEntitiesPrewarmDecode())
			return;
	}
	const int64_t NowNs = time_get_nanoseconds().count();
	if(NowNs < m_QmEntityPrewarmNextStepNs)
		return;
	const int RefreshRate = std::max(60, Graphics()->ScreenRefreshRate());
	(void)AdvanceEntitiesPrewarmStep(false);
	m_QmEntityPrewarmNextStepNs = NowNs + 1000000000LL / RefreshRate;
}

bool CMapImages::EntitiesPrewarmFinished() const
{
	return m_QmEntityPrewarmState == EQmEntityPrewarmState::NONE ||
	       m_QmEntityPrewarmState == EQmEntityPrewarmState::COMPLETE ||
	       m_QmEntityPrewarmState == EQmEntityPrewarmState::FAILED;
}

IGraphics::CTextureHandle CMapImages::GetSpeedupArrow()
{
	if(!m_SpeedupArrowIsLoaded)
	{
		int TextureLoadFlag = (Graphics()->TextureLoadFlags()) | IGraphics::TEXLOAD_NO_2D_TEXTURE;
		m_SpeedupArrowTexture = Graphics()->LoadTexture("editor/speed_arrow_array.png", IStorage::TYPE_ALL, TextureLoadFlag);
		m_SpeedupArrowIsLoaded = true;
	}
	return m_SpeedupArrowTexture;
}

IGraphics::CTextureHandle CMapImages::GetTuneColors()
{
	if(Graphics()->HasTextureArraysSupport())
	{
		if(!m_TuneColorsIsLoaded)
		{
			// Loading entities also creates the tune color map.
			GetEntities(EMapImageEntityLayerType::MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
			dbg_assert(m_TuneColorsIsLoaded, "Entities did not load the tune color map");
		}
		return m_TuneColorMapTexture;
	}
	return GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
}

IGraphics::CTextureHandle CMapImages::GetOverlayBottom()
{
	return m_OverlayBottomTexture;
}

IGraphics::CTextureHandle CMapImages::GetOverlayTop()
{
	return m_OverlayTopTexture;
}

IGraphics::CTextureHandle CMapImages::GetOverlayCenter()
{
	return m_OverlayCenterTexture;
}

void CMapImages::ChangeEntitiesPath(const char *pPath)
{
	const auto Selection = ResolveEntitiesAssetSelection(pPath, g_Config.m_QmBlankAssetFallback != 0);
	str_copy(m_aEntitiesPath, Selection.m_Path.c_str());
	m_EntitiesIsBlank = Selection.m_IsBlank;

	ReloadEntitiesTextures();
	// 空白开关变化也会改变预览可见性；清除失败状态和旧纹理后按新选择预热。
	HookPreviewInvalidate();
	RequestHookPreviewTileTextures();
}

void CMapImages::ConchainClTextEntitiesSize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		CMapImages *pThis = static_cast<CMapImages *>(pUserData);
		pThis->SetTextureScale(g_Config.m_ClTextEntitiesSize);
	}
}

void CMapImages::ReloadEntitiesTextures()
{
	CancelEntitiesPrewarm();
	ClearEntityTiles(true);
	const CGameInfo &GameInfo = GameClient()->m_GameInfo;
	const int ActiveSlot = GetEntitiesModType(GameInfo) * 2 + (int)!GameInfo.m_DontMaskEntities;
	m_StaleEntitySlot = m_aEntitiesIsLoaded[ActiveSlot] ? ActiveSlot : -1;
	for(int ModType = 0; ModType < MAP_IMAGE_MOD_TYPE_COUNT * 2; ++ModType)
	{
		if(ModType != ActiveSlot && m_aEntitiesIsLoaded[ModType])
		{
			for(int LayerType = 0; LayerType < MAP_IMAGE_ENTITY_LAYER_TYPE_COUNT; ++LayerType)
			{
				Graphics()->UnloadTexture(&m_aaEntitiesTextures[ModType][LayerType]);
			}
			m_aEntitiesIsLoaded[ModType] = false;
		}
	}
	PrewarmEntitiesForGameInfo(GameInfo, true);
}

void CMapImages::OnRender()
{
	HookPreviewPollJob();

	const unsigned FreezeColor = g_Config.m_QmEntityOverlayFreezeColor;
	if(FreezeColor != m_QmEntityOverlayFreezeColor)
	{
		if(FreezeColor != m_QmEntityOverlayPendingFreezeColor)
		{
			m_QmEntityOverlayPendingFreezeColor = FreezeColor;
			m_QmEntityOverlayFreezeColorChangedAt = time_get();
		}
		// 取色器拖动时每帧都会写配置；等鼠标松开再重建一次图集。
		const bool TimedOut = m_QmEntityOverlayFreezeColorChangedAt > 0 && time_get() - m_QmEntityOverlayFreezeColorChangedAt > time_freq();
		if((Input() == nullptr || !Input()->KeyIsPressed(KEY_MOUSE_1)) || TimedOut)
		{
			m_QmEntityOverlayFreezeColor = FreezeColor;
			m_QmEntityOverlayPendingFreezeColor = FreezeColor;
			m_QmEntityOverlayFreezeColorChangedAt = 0;
			ReloadEntitiesTextures();
		}
	}
}

bool CMapImages::HookPreviewKeyMatches(int ModType, bool Masked) const
{
	return m_HookPreviewModType == ModType && m_HookPreviewMasked == Masked &&
	       str_comp(m_aHookPreviewEntitiesPath, m_aEntitiesPath) == 0;
}

void CMapImages::HookPreviewInvalidate()
{
	// 同路径重新加载也可能已替换素材。先断开老任务，避免回到相同路径时误收旧像素。
	if(m_pHookPreviewJob)
	{
		m_pHookPreviewJob->Abort();
		m_pHookPreviewJob.reset();
	}
	for(auto &Texture : m_aHookPreviewTileTextures)
	{
		if(Texture.IsValid() && !Texture.IsNullTexture())
			Graphics()->UnloadTexture(&Texture);
		Texture.Invalidate();
	}
	m_aHookPreviewEntitiesPath[0] = '\0';
	m_HookPreviewModType = -1;
	m_HookPreviewMasked = false;
	m_HookPreviewFailed = false;
}

void CMapImages::HookPreviewKickJob(bool Interactive)
{
	dbg_assert(!m_pHookPreviewJob, "hook preview decode job already pending");
	HookPreviewInvalidate();

	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameClient()->m_GameInfo);
	m_HookPreviewModType = ModType;
	m_HookPreviewMasked = Masked;
	str_copy(m_aHookPreviewEntitiesPath, m_aEntitiesPath, sizeof(m_aHookPreviewEntitiesPath));
	try
	{
		auto pJob = std::make_shared<CHookPreviewDecodeJob>(Storage(), m_aEntitiesPath, ModType, Interactive);
		if(Engine()->TryAddJob(pJob))
			m_pHookPreviewJob = std::move(pJob);
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
}

void CMapImages::HookPreviewPollJob()
{
	if(!m_pHookPreviewJob && !m_HookPreviewFailed)
		return;

	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameClient()->m_GameInfo);
	if(!m_pHookPreviewJob)
	{
		m_HookPreviewFailed = HookPreviewKeyMatches(ModType, Masked);
		return;
	}
	if(m_EntitiesIsBlank || !HookPreviewKeyMatches(ModType, Masked))
	{
		HookPreviewInvalidate();
		return;
	}
	if(!m_pHookPreviewJob->Finished())
		return;
	auto *pDecode = m_pHookPreviewJob.get();
	if(pDecode->State() != IJob::STATE_DONE || !pDecode->m_Success)
	{
		// 只有完整执行的解码失败才记为素材失败，撤队后可重新请求。
		m_HookPreviewFailed = pDecode->State() == IJob::STATE_DONE;
		m_pHookPreviewJob.reset();
		return;
	}
	const uint64_t Frame = Client()->PerfFrame();
	if(Frame != 0 && pDecode->m_LastUploadFrame == Frame)
		return;
	pDecode->m_LastUploadFrame = Frame;
	try
	{
		const auto Result = pDecode->m_Tiles.Upload(*Graphics(), pDecode->m_aSourcePath, m_aHookPreviewTileTextures);
		if(Result == EQmMapPreviewUpload::DISCARDED)
			HookPreviewInvalidate();
		else if(Result == EQmMapPreviewUpload::COMPLETE)
			m_pHookPreviewJob.reset();
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
}

void CMapImages::RequestHookPreviewTileTextures()
{
	HookPreviewPollJob();
	if(m_EntitiesIsBlank || m_pHookPreviewJob || m_HookPreviewFailed)
		return;

	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameClient()->m_GameInfo);
	if(HookPreviewKeyMatches(ModType, Masked) &&
		std::all_of(std::begin(m_aHookPreviewTileTextures), std::end(m_aHookPreviewTileTextures), [](const IGraphics::CTextureHandle &Texture) { return Texture.IsValid(); }))
		return;

	HookPreviewKickJob();
}

CMapImages::EHookPreviewTileSource CMapImages::GetHookPreviewTileSource(int TileIndex, IGraphics::CTextureHandle &Texture)
{
	Texture = IGraphics::CTextureHandle();
	const bool Masked = !GameClient()->m_GameInfo.m_DontMaskEntities;
	const int ModType = GetEntitiesModType(GameClient()->m_GameInfo);

	if(m_EntitiesIsBlank)
		return EHookPreviewTileSource::UNAVAILABLE;

	const int AtlasSlot = ModType * 2 + (int)Masked;
	if(m_aEntitiesIsLoaded[AtlasSlot] && m_StaleEntitySlot != AtlasSlot)
		return EHookPreviewTileSource::FULL_ENTITIES_LOADED;

	const int Slot = CQmHookPreviewTiles::Slot(TileIndex);
	if(Slot < 0)
		return EHookPreviewTileSource::UNAVAILABLE;
	HookPreviewPollJob();
	if(m_pHookPreviewJob)
	{
		auto &Job = *m_pHookPreviewJob;
		if(!Job.m_Interactive && Job.State() == IJob::STATE_QUEUED)
			Job.m_Interactive = Engine()->PromoteJob(Job, IJob::EPriority::INTERACTIVE);
		return EHookPreviewTileSource::UNAVAILABLE;
	}

	if(HookPreviewKeyMatches(ModType, Masked) && m_aHookPreviewTileTextures[Slot].IsValid())
	{
		Texture = m_aHookPreviewTileTextures[Slot];
		return EHookPreviewTileSource::SMALL_TEXTURE;
	}

	// 兜底：预热未覆盖（如启动后实体包/游戏信息变化）时补一次后台解码
	if(!m_HookPreviewFailed)
		HookPreviewKickJob(true);
	return EHookPreviewTileSource::UNAVAILABLE;
}

void CMapImages::SetTextureScale(int Scale)
{
	if(m_TextureScale == Scale)
		return;

	m_TextureScale = Scale;

	if(Graphics() && m_OverlayCenterTexture.IsValid()) // check if component was initialized
	{
		// reinitialize component
		Graphics()->UnloadTexture(&m_OverlayBottomTexture);
		Graphics()->UnloadTexture(&m_OverlayTopTexture);
		Graphics()->UnloadTexture(&m_OverlayCenterTexture);

		InitOverlayTextures();
	}
}

int CMapImages::GetTextureScale() const
{
	return m_TextureScale;
}

IGraphics::CTextureHandle CMapImages::UploadEntityLayerText(int TextureSize, int MaxWidth, int YOffset)
{
	CImageInfo TextImage;
	TextImage.m_Width = 1024;
	TextImage.m_Height = 1024;
	TextImage.m_Format = CImageInfo::FORMAT_RGBA;
	size_t TextImageDataSize = 0;
	if(!ImageDataSizeValid(TextImage, TextImageDataSize))
		return IGraphics::CTextureHandle();
	TextImage.m_pData = static_cast<uint8_t *>(calloc(TextImageDataSize, sizeof(uint8_t)));
	if(TextImage.m_pData == nullptr)
		return IGraphics::CTextureHandle();

	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 0);
	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 1);
	UpdateEntityLayerText(TextImage, TextureSize, MaxWidth, YOffset, 2, 255);

	const int TextureLoadFlag = (Graphics()->TextureLoadFlags()) | IGraphics::TEXLOAD_NO_2D_TEXTURE;
	return Graphics()->LoadTextureRawMove(TextImage, TextureLoadFlag);
}

void CMapImages::UpdateEntityLayerText(CImageInfo &TextImage, int TextureSize, int MaxWidth, int YOffset, int NumbersPower, int MaxNumber)
{
	char aBuf[4];
	int DigitsCount = NumbersPower + 1;

	int CurrentNumber = std::pow(10, NumbersPower);

	if(MaxNumber == -1)
		MaxNumber = CurrentNumber * 10 - 1;

	str_format(aBuf, sizeof(aBuf), "%d", CurrentNumber);

	int CurrentNumberSuitableFontSize = TextRender()->AdjustFontSize(aBuf, DigitsCount, TextureSize, MaxWidth);
	int UniversalSuitableFontSize = CurrentNumberSuitableFontSize * 0.92f; // should be smoothed enough to fit any digits combination

	YOffset += ((TextureSize - UniversalSuitableFontSize) / 2);

	for(; CurrentNumber <= MaxNumber; ++CurrentNumber)
	{
		str_format(aBuf, sizeof(aBuf), "%d", CurrentNumber);

		float x = (CurrentNumber % 16) * 64;
		float y = (CurrentNumber / 16) * 64;

		int ApproximateTextWidth = TextRender()->CalculateTextWidth(aBuf, DigitsCount, 0, UniversalSuitableFontSize);
		int XOffSet = (MaxWidth - std::clamp(ApproximateTextWidth, 0, MaxWidth)) / 2;

		TextRender()->UploadEntityLayerText(TextImage, (TextImage.m_Width / 16) - XOffSet, (TextImage.m_Height / 16) - YOffset, aBuf, DigitsCount, x + XOffSet, y + YOffset, UniversalSuitableFontSize);
	}
}

void CMapImages::InitOverlayTextures()
{
	int TextureSize = 64 * m_TextureScale / 100;
	TextureSize = std::clamp(TextureSize, 2, 64);
	int TextureToVerticalCenterOffset = (64 - TextureSize) / 2 + TextureSize * 0.1f; // should be used to move texture to the center of 64 pixels area

	if(!m_OverlayBottomTexture.IsValid())
	{
		m_OverlayBottomTexture = UploadEntityLayerText(TextureSize / 2, 64, 32 + TextureToVerticalCenterOffset / 2);
	}

	if(!m_OverlayTopTexture.IsValid())
	{
		m_OverlayTopTexture = UploadEntityLayerText(TextureSize / 2, 64, TextureToVerticalCenterOffset / 2);
	}

	if(!m_OverlayCenterTexture.IsValid())
	{
		m_OverlayCenterTexture = UploadEntityLayerText(TextureSize, 64, TextureToVerticalCenterOffset);
	}
}
