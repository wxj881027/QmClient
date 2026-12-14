#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ENTITY_BG_MAP_PREVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ENTITY_BG_MAP_PREVIEW_H

#include "browser_map_preview_loader.h"

#include <base/color.h>
#include <base/fs.h>
#include <base/hash.h>
#include <base/io.h>
#include <base/log.h>
#include <base/math.h>
#include <base/str.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/components/mapimages.h>
#include <game/client/components/maplayers.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/layers.h>
#include <game/map/map_load_task.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// 实体背景地图（.map）缩略图：只在首次需要时渲染一次，输出 WebP/PNG
// 到 qmclient/cache/maps/previews/entity_bg，后续直接走图片预览缓存。
// 渲染管线与游戏内实体背景一致，使用 BACKGROUND_FORCE，只包含游戏层之前的
// 背景设计层，不画墙体、前景和实体层。
// 预览取景优先选择背景主贴图层：按该层包围盒和所在视差组反算相机中心，
// 并用覆盖缩放保证缩略图铺满。找不到可用背景贴图时，才回退到出生点/
// 原点与游戏内 Zoom=1 取景。
inline constexpr int QM_ENTITY_BG_PREVIEW_WIDTH = 480;
inline constexpr int QM_ENTITY_BG_PREVIEW_HEIGHT = 270;
inline constexpr int QM_ENTITY_BG_PREVIEW_CACHE_VERSION = 6;
// 预览只需背景层，不应为一张巨型地图读取/哈希整个文件。
// 与地图上传上限保持一致，超过这个体积的 .map 直接视为不可预览。
inline constexpr int64_t QM_ENTITY_BG_PREVIEW_MAX_MAP_BYTES = 64LL * 1024 * 1024;

inline const char *QmEntityBgPreviewCacheExtension()
{
#if defined(CONF_WEBP)
	return ".webp";
#else
	return ".png";
#endif
}

// 路径与修改时间共同构成缓存身份；地图被覆盖后自动换新文件。
inline bool QmBuildEntityBgPreviewCachePath(IStorage *pStorage, const char *pMapPath, char *pOut, size_t OutSize)
{
	if(pStorage == nullptr || pMapPath == nullptr || pMapPath[0] == '\0' || pOut == nullptr || OutSize == 0)
		return false;
	time_t Created = 0;
	time_t Modified = 0;
	// 个别只读后端不提供时间戳；此时退化为路径身份，仍可复用缓存。
	// TYPE_ALL 不是合法的单路径类型，RetrieveTimes 会断言；相对路径按存储顺序探测。
	if(fs_is_relative_path(pMapPath))
	{
		for(int Type = IStorage::TYPE_SAVE; Type < pStorage->NumPaths(); ++Type)
		{
			if(pStorage->RetrieveTimes(pMapPath, Type, &Created, &Modified))
				break;
		}
	}
	else
	{
		pStorage->RetrieveTimes(pMapPath, IStorage::TYPE_ABSOLUTE, &Created, &Modified);
	}

	char aIdentity[IO_MAX_PATH_LENGTH + 64];
	str_format(aIdentity, sizeof(aIdentity), "%s|%lld|%d|%u", pMapPath, (long long)Modified,
		QM_ENTITY_BG_PREVIEW_CACHE_VERSION, g_Config.m_ClBackgroundEntitiesColor);
	const SHA256_DIGEST Digest = sha256(aIdentity, str_length(aIdentity));
	char aHash[SHA256_MAXSTRSIZE];
	sha256_str(Digest, aHash, sizeof(aHash));
	str_format(pOut, OutSize, "%s/entity_bg/%s%s", qm_storage::CACHE_MAP_PREVIEWS_DIR, aHash, QmEntityBgPreviewCacheExtension());
	return true;
}

inline bool QmWriteEntityBgPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image, bool PreferWebP)
{
	if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0' || Image.m_pData == nullptr)
		return false;

	CByteBufferWriter Writer;
#if defined(CONF_WEBP)
	const bool Encoded = PreferWebP ? CImageLoader::SaveWebP(Writer, Image) : CImageLoader::SavePng(Writer, Image);
#else
	(void)PreferWebP;
	const bool Encoded = CImageLoader::SavePng(Writer, Image);
#endif
	if(!Encoded || Writer.Size() == 0)
		return false;

	char aTemp[IO_MAX_PATH_LENGTH];
	str_format(aTemp, sizeof(aTemp), "%s.%d.%lld.tmp", pPath, pid(), (long long)time_get_nanoseconds().count());
	IOHANDLE File = pStorage->OpenFile(aTemp, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
	if(File == nullptr)
		return false;
	const bool Written = io_write(File, Writer.Data(), Writer.Size()) == (int)Writer.Size();
	const bool Closed = io_close(File) == 0;
	if(!Written || !Closed)
	{
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
		return false;
	}

	char aBackup[IO_MAX_PATH_LENGTH];
	const bool Replaced = IStorage::ReplaceFileSafely(pStorage, aTemp, pPath, aBackup, sizeof(aBackup));
	if(!Replaced)
		pStorage->RemoveFile(aTemp, IStorage::TYPE_SAVE);
	return Replaced;
}

inline bool QmSaveEntityBgPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image)
{
	if(pPath == nullptr || pPath[0] == '\0')
		return false;
	if(!qm_storage::EnsureFolder(pStorage, "qmclient/cache/maps/previews/entity_bg"))
		return false;
	return QmWriteEntityBgPreviewImage(pStorage, pPath, Image, str_comp(QmEntityBgPreviewCacheExtension(), ".webp") == 0);
}

// 编辑器导出：输出路径由文件浏览器给出（固定 TYPE_SAVE），按扩展名选择编码。
inline bool QmExportEntityBgPreviewImage(IStorage *pStorage, const char *pPath, const CImageInfo &Image)
{
	return QmWriteEntityBgPreviewImage(pStorage, pPath, Image, str_endswith_nocase(pPath, ".webp"));
}

namespace EntityBgPreview
{
	class CPreviewImages final : public CMapImages
	{
		IGraphics *m_pGraphics = nullptr;
		std::vector<IGraphics::CTextureHandle> m_vTextures;

	public:
		explicit CPreviewImages(IGraphics *pGraphics) :
			m_pGraphics(pGraphics) {}

		IGraphics::CTextureHandle Get(int Index) const override
		{
			if(Index < 0 || Index >= (int)m_vTextures.size())
				return {};
			return m_vTextures[Index];
		}
		int Num() const override { return (int)m_vTextures.size(); }
		IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType) override { return {}; }
		IGraphics::CTextureHandle GetSpeedupArrow() override { return {}; }
		IGraphics::CTextureHandle GetTuneColors() override { return {}; }
		IGraphics::CTextureHandle GetOverlayBottom() override { return {}; }
		IGraphics::CTextureHandle GetOverlayTop() override { return {}; }
		IGraphics::CTextureHandle GetOverlayCenter() override { return {}; }

		void Resize(int Count) { m_vTextures.resize(Count); }
		bool Upload(int Index, const CImageInfo &Image, int Usage)
		{
			if(m_pGraphics == nullptr || Index < 0 || Index >= (int)m_vTextures.size())
				return false;
			if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0)
				return true;
			const int ArrayFlag = m_pGraphics->TextureLoadFlags();
			const int Flags = ((Usage & 1) ? ArrayFlag : 0) |
					  ((Usage & 2) ? 0 : (m_pGraphics->HasTextureArraysSupport() ? IGraphics::TEXLOAD_NO_2D_TEXTURE : 0));
			const auto Texture = m_pGraphics->LoadTextureRaw(Image, Flags, "entity-bg-preview");
			if(!Texture.IsValid())
				return false;
			m_vTextures[Index] = Texture;
			return true;
		}
		void Unload()
		{
			if(m_pGraphics != nullptr)
				for(auto &Texture : m_vTextures)
					m_pGraphics->UnloadTexture(&Texture);
			m_vTextures.clear();
		}
	};

	class CPreviewLayers final : public CMapLayers
	{
	public:
		CPreviewLayers() :
			CMapLayers(ERenderType::RENDERTYPE_BACKGROUND_FORCE, false) {}
		void SetSources(CLayers *pLayers, CMapImages *pImages)
		{
			m_pLayers = pLayers;
			m_pImages = pImages;
		}
	};

	// 渲染期间临时覆盖画布比例与 UI 裁剪；结束帧恢复原值。
	class CScopedAspect
	{
		IGraphics &m_Graphics;
		float m_PreviousAspect = 1.0f;
		bool m_RestoreOverride = false;

	public:
		CScopedAspect(IGraphics &Graphics, float Aspect) :
			m_Graphics(Graphics)
		{
			m_PreviousAspect = Graphics.GameScreenAspect();
			m_RestoreOverride = std::abs(m_PreviousAspect - Graphics.ScreenAspect()) > 1e-4f;
			Graphics.SetGameScreenAspectOverride(Aspect);
		}
		~CScopedAspect()
		{
			m_Graphics.SetGameScreenAspectOverride(m_RestoreOverride ? m_PreviousAspect : 0.0f);
		}
		CScopedAspect(const CScopedAspect &) = delete;
		CScopedAspect &operator=(const CScopedAspect &) = delete;
	};

	class CScopedDraw
	{
		IGraphics &m_Graphics;
		std::array<float, 4> m_aScreen;
		std::optional<CUiScopedClipSuspend> m_Clips;
		bool m_RenderTargetActive = false;

	public:
		CScopedDraw(IGraphics &Graphics, CUi *pUi) :
			m_Graphics(Graphics)
		{
			if(pUi)
				m_Clips.emplace(pUi);
			m_Graphics.GetScreen(&m_aScreen[0], &m_aScreen[1], &m_aScreen[2], &m_aScreen[3]);
		}
		~CScopedDraw()
		{
			EndRenderTarget();
			m_Graphics.MapScreen(m_aScreen[0], m_aScreen[1], m_aScreen[2], m_aScreen[3]);
		}
		CScopedDraw(const CScopedDraw &) = delete;
		CScopedDraw &operator=(const CScopedDraw &) = delete;

		bool BeginRenderTarget(IGraphics::CRenderTargetHandle Target, ColorRGBA ClearColor)
		{
			m_RenderTargetActive = m_Graphics.BeginRenderTarget(Target, ClearColor);
			return m_RenderTargetActive;
		}
		void EndRenderTarget()
		{
			if(m_RenderTargetActive)
			{
				m_Graphics.EndRenderTarget();
				m_RenderTargetActive = false;
			}
		}
	};

	inline bool GameLayerHasTiles(IMap *pMap, const CLayers &Layers)
	{
		if(pMap == nullptr)
			return false;
		const auto *pGame = Layers.GameLayer();
		if(pGame == nullptr || pGame->m_Width <= 0 || pGame->m_Height <= 0 || pGame->m_Data < 0)
			return false;
		const auto *pTiles = static_cast<const CTile *>(pMap->GetData(pGame->m_Data));
		const int Size = pMap->GetDataSize(pGame->m_Data);
		if(pTiles == nullptr || Size <= 0)
			return false;
		const int64_t Count = (int64_t)pGame->m_Width * pGame->m_Height;
		if(Count <= 0 || Count > Size / (int)sizeof(CTile))
			return false;
		for(int64_t Index = 0; Index < Count; ++Index)
			if(pTiles[Index].m_Index != 0)
				return true;
		return false;
	}

	// 背景场景图（assets/entity_bg/*.map）只放一个空游戏层作边界标记，内容
	// 以原点为中心编排；普通可玩地图则取游戏层中心，避免把场景整体推离画面。
	// 有出生点的地图由加载任务提供 Start，优先使用 Start。
	inline vec2 ResolveCameraCenter(IMap *pMap, const CLayers &Layers)
	{
		if(!GameLayerHasTiles(pMap, Layers))
			return vec2(0.0f, 0.0f);
		const auto *pGame = Layers.GameLayer();
		return vec2(pGame->m_Width * 16.0f, pGame->m_Height * 16.0f);
	}

	struct SCoverCamera
	{
		vec2 m_Center;
		float m_Zoom;
	};

	// 上游 map_render.cpp 的取景范围是游戏层包围盒。这里优先用游戏层之前的
	// 设计组裁剪框：它既是地图作者实际设计的背景范围，也保证镜头落在裁剪框
	// 内部，不会因为实体背景组的裁剪把画面切掉一截。没有裁剪框时退回游戏层。
	inline bool ResolveDesignBounds(const CLayers &Layers, vec2 &Min, vec2 &Max)
	{
		vec2 ClipMin(1.0e30f, 1.0e30f);
		vec2 ClipMax(-1.0e30f, -1.0e30f);
		bool HaveClip = false;
		bool PassedGameLayer = false;
		for(int GroupId = 0; GroupId < Layers.NumGroups() && !PassedGameLayer; ++GroupId)
		{
			const CMapItemGroup *pGroup = Layers.GetGroup(GroupId);
			if(pGroup == nullptr)
				continue;
			for(int LayerId = 0; LayerId < pGroup->m_NumLayers; ++LayerId)
			{
				const CMapItemLayer *pLayer = Layers.GetLayer(pGroup->m_StartLayer + LayerId);
				if(pLayer == nullptr || pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				const auto *pTileLayer = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
				if(pTileLayer->m_Flags & TILESLAYERFLAG_GAME)
				{
					PassedGameLayer = true;
					break;
				}
			}
			if(PassedGameLayer)
				break;
			if(pGroup->m_Version >= 2 && pGroup->m_UseClipping && pGroup->m_ClipW > 0 && pGroup->m_ClipH > 0)
			{
				ClipMin.x = std::min(ClipMin.x, (float)pGroup->m_ClipX);
				ClipMin.y = std::min(ClipMin.y, (float)pGroup->m_ClipY);
				ClipMax.x = std::max(ClipMax.x, (float)pGroup->m_ClipX + (float)pGroup->m_ClipW);
				ClipMax.y = std::max(ClipMax.y, (float)pGroup->m_ClipY + (float)pGroup->m_ClipH);
				HaveClip = true;
			}
		}
		if(HaveClip)
		{
			Min = ClipMin;
			Max = ClipMax;
			return Max.x > Min.x && Max.y > Min.y;
		}

		const auto *pGame = Layers.GameLayer();
		if(pGame != nullptr && pGame->m_Width > 0 && pGame->m_Height > 0)
		{
			Min = vec2(0.0f, 0.0f);
			Max = vec2(pGame->m_Width * 32.0f, pGame->m_Height * 32.0f);
			return true;
		}
		return false;
	}

	// 背景预览不是整图缩略图：用 cover 取景铺满卡片，裁掉比例不一致的一边，
	// 而不是像上游工具那样 contain 留白。镜头中心取设计范围中心，缩放仍按
	// MapScreenToWorld 的视差语义参与后续渲染，背景会随镜头正常跟随。
	inline std::optional<SCoverCamera> ResolveCoverCamera(IMap *pMap, const CLayers &Layers, IGraphics *pGraphics, float Aspect)
	{
		(void)pMap;
		if(pGraphics == nullptr)
			return std::nullopt;

		vec2 Min, Max;
		if(!ResolveDesignBounds(Layers, Min, Max))
			return std::nullopt;

		float BaseWidth, BaseHeight;
		pGraphics->CalcScreenParams(Aspect, 1.0f, &BaseWidth, &BaseHeight);
		if(BaseWidth <= 0.0f || BaseHeight <= 0.0f)
			return std::nullopt;

		const vec2 BoundsSize = Max - Min;
		// 取较小比例是 cover：视口至少覆盖设计框的一边，另一边按比例裁切。
		const float Zoom = std::clamp(std::min(BoundsSize.x / BaseWidth, BoundsSize.y / BaseHeight) * 0.999f, 0.05f, 32.0f);
		return SCoverCamera{(Min + Max) * 0.5f, Zoom};
	}
}

// 与设置页缓存解耦的渲染核心：后台加载地图，主线程分帧上传、离屏渲染、
// 读回图像。设置页预览和编辑器导出都复用它。
class CQmEntityBgMapRenderJob
{
public:
	CQmEntityBgMapRenderJob(std::string SourcePath, std::string MapName,
		IStorage *pStorage, IEngine *pEngine, IGraphics *pGraphics, CGameClient *pGameClient, CUi *pUi,
		int TargetWidth = QM_ENTITY_BG_PREVIEW_WIDTH, int TargetHeight = QM_ENTITY_BG_PREVIEW_HEIGHT) :
		m_SourcePath(std::move(SourcePath)),
		m_MapName(std::move(MapName)),
		m_pStorage(pStorage),
		m_pEngine(pEngine),
		m_pGraphics(pGraphics),
		m_pGameClient(pGameClient),
		m_pUi(pUi),
		m_TargetWidth(std::max(1, TargetWidth)),
		m_TargetHeight(std::max(1, TargetHeight)),
		m_GraphicsResetVersion(pGraphics != nullptr ? pGraphics->GraphicsResourcesResetVersion() : 0)
	{
	}

	virtual ~CQmEntityBgMapRenderJob()
	{
		try
		{
			ReleaseGraphics();
		}
		catch(...)
		{
		}
	}

	CQmEntityBgMapRenderJob(const CQmEntityBgMapRenderJob &) = delete;
	CQmEntityBgMapRenderJob &operator=(const CQmEntityBgMapRenderJob &) = delete;

	void Cancel() { m_Cancelled = true; }
	bool Finished() const { return m_State == EState::DONE || m_State == EState::FAILED; }
	bool Failed() const { return m_State == EState::FAILED; }
	CImageInfo &Image() { return m_Image; }

	// 返回 true 表示终态（成功或失败）；false 表示下一帧继续。
	bool Advance()
	{
		if(m_Cancelled)
			return Fail("cancelled");
		if(m_pGraphics == nullptr || m_GraphicsResetVersion != m_pGraphics->GraphicsResourcesResetVersion())
			return Fail("graphics_reset");

		try
		{
			switch(m_State)
			{
			case EState::LOAD_MAP:
				return AdvanceLoadMap();
			case EState::UPLOAD_IMAGES:
				return AdvanceUploadImages();
			case EState::PREPARE_LAYERS:
				return AdvancePrepareLayers();
			case EState::RENDER:
				return AdvanceRender();
			case EState::READBACK:
				return AdvanceReadback();
			case EState::DONE:
			case EState::FAILED:
				return true;
			}
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		return Fail("unexpected_exception");
	}

protected:
	// 派生类在终态回调里保存或发布结果；基类不依赖设置页缓存。
	virtual void OnRenderSucceeded() {}
	virtual void OnRenderFailed() {}

private:
	enum class EState
	{
		LOAD_MAP,
		UPLOAD_IMAGES,
		PREPARE_LAYERS,
		RENDER,
		READBACK,
		DONE,
		FAILED,
	};

	bool Fail(const char *pReason)
	{
		if(g_Config.m_QmGraphicsTrace >= 1)
			log_info("qm/entity-bg-preview", "failed: reason=%s state=%d map='%s'", pReason != nullptr ? pReason : "unknown", (int)m_State, m_SourcePath.c_str());
		try
		{
			ReleaseGraphics();
		}
		catch(...)
		{
		}
		m_State = EState::FAILED;
		try
		{
			OnRenderFailed();
		}
		catch(...)
		{
		}
		return true;
	}

	bool AdvanceLoadMap()
	{
		if(m_pLoadJob == nullptr)
		{
			try
			{
				m_pLoadJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage, m_MapName.c_str(), m_SourcePath.c_str(), false, true);
			}
			catch(const std::bad_alloc &)
			{
				return Fail("load_job_alloc");
			}
			catch(const std::length_error &)
			{
				return Fail("load_job_alloc");
			}
			if(m_pEngine == nullptr || !m_pEngine->TryAddJob(m_pLoadJob))
			{
				m_pLoadJob.reset();
				return Fail("load_job_queue");
			}
		}
		if(!m_pLoadJob->Finished())
			return false;
		if(m_pLoadJob->State() != IJob::STATE_DONE || !m_pLoadJob->m_Success || m_pLoadJob->m_pMap == nullptr || m_pLoadJob->m_pLayers == nullptr)
		{
			if(g_Config.m_QmGraphicsTrace >= 1)
				log_info("qm/entity-bg-preview", "load_job state=%d success=%d map=%d layers=%d source='%s'", (int)m_pLoadJob->State(), m_pLoadJob->m_Success ? 1 : 0, m_pLoadJob->m_pMap != nullptr ? 1 : 0, m_pLoadJob->m_pLayers != nullptr ? 1 : 0, m_SourcePath.c_str());
			return Fail("load_failed");
		}

		// 地图对象由 CLayers 借用；只能整体搬走，不能复制。
		m_pMap = std::move(m_pLoadJob->m_pMap);
		m_pLayers = std::move(m_pLoadJob->m_pLayers);
		m_vImages = std::move(m_pLoadJob->m_vImages);
		m_vUsage = std::move(m_pLoadJob->m_vUsage);
		const std::optional<vec2> Start = m_pLoadJob->m_Start;
		m_pLoadJob.reset();
		const std::optional<EntityBgPreview::SCoverCamera> CoverCamera = EntityBgPreview::ResolveCoverCamera(
			m_pMap.get(), *m_pLayers, m_pGraphics, (float)m_TargetWidth / (float)m_TargetHeight);
		if(CoverCamera)
		{
			m_CameraCenter = CoverCamera->m_Center;
			m_CameraZoom = CoverCamera->m_Zoom;
		}
		else
		{
			m_CameraCenter = Start ? *Start : EntityBgPreview::ResolveCameraCenter(m_pMap.get(), *m_pLayers);
		}
		if(g_Config.m_QmGraphicsTrace >= 1)
			log_info("qm/entity-bg-preview", "camera=(%.0f,%.0f) zoom=%.3f cover=%d start=%d target=%dx%d map='%s'", m_CameraCenter.x, m_CameraCenter.y,
				m_CameraZoom, CoverCamera ? 1 : 0, Start ? 1 : 0, m_TargetWidth, m_TargetHeight, m_SourcePath.c_str());
		m_State = EState::UPLOAD_IMAGES;
		return false;
	}

	bool AdvanceUploadImages()
	{
		if(m_pImages == nullptr)
		{
			m_pImages = std::make_unique<EntityBgPreview::CPreviewImages>(m_pGraphics);
			m_pImages->OnInterfacesInit(m_pGameClient);
			m_pImages->Resize((int)m_vImages.size());
		}

		while(m_UploadIndex < m_vImages.size())
		{
			const size_t Index = m_UploadIndex++;
			if(m_vUsage[Index] == 0)
				continue;
			if(!m_pImages->Upload((int)Index, m_vImages[Index], m_vUsage[Index]))
				return Fail("upload_failed");
			m_vImages[Index].Free();
			// 与地图预览面板一致：一帧只上传一张贴图，避免集中挤满命令缓冲。
			return false;
		}
		m_vImages.clear();
		m_vUsage.clear();
		m_State = EState::PREPARE_LAYERS;
		return false;
	}

	bool AdvancePrepareLayers()
	{
		if(m_pRenderer == nullptr)
		{
			try
			{
				m_pRenderer = std::make_unique<EntityBgPreview::CPreviewLayers>();
			}
			catch(const std::bad_alloc &)
			{
				return Fail("renderer_alloc");
			}
			catch(const std::length_error &)
			{
				return Fail("renderer_alloc");
			}
			m_pRenderer->OnInterfacesInit(m_pGameClient);
			m_pRenderer->SetSources(m_pLayers.get(), m_pImages.get());
			m_pRenderer->SetPreviewOnly(true);
			m_pRenderer->OnMapLoad();
		}

		try
		{
			// 每帧最多准备一个图层，避免打开资源页时卡帧。
			if(!m_pRenderer->AdvanceMapLoad(1, CMapLoadTask::TClock::now() + std::chrono::milliseconds(2)))
				return false;
		}
		catch(const std::bad_alloc &)
		{
			return Fail("layer_prepare");
		}
		catch(const std::length_error &)
		{
			return Fail("layer_prepare");
		}
		m_State = EState::RENDER;
		return false;
	}

	bool AdvanceRender()
	{
		if(!m_RenderTarget.IsValid())
		{
			try
			{
				m_RenderTarget = m_pGraphics->CreateRenderTarget(m_TargetWidth, m_TargetHeight);
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
			if(!m_RenderTarget.IsValid())
				return ++m_RenderAttempts < 60 ? false : Fail("render_target");
		}
		if(m_pRenderer == nullptr)
			return Fail("render_missing_context");

		try
		{
			const float Aspect = (float)m_TargetWidth / (float)m_TargetHeight;
			EntityBgPreview::CScopedAspect AspectScope(*m_pGraphics, Aspect);
			// 与服务器列表地图预览一致：离屏期间禁用共享玻璃模糊，
			// 避免预览内部触发的 UI 模糊读到错误的后台缓冲。
			CUiScopedGaussianBlurSuppression BlurSuppression(m_pUi);
			EntityBgPreview::CScopedDraw DrawScope(*m_pGraphics, m_pUi);
			// 与游戏内 CBackground::RenderBackgroundColor 一致：背景地图没有覆盖到的
			// 区域不是透明黑，而是实体层背景纯色。否则缩略图会露出卡片底色，看起来
			// 像背景图没有铺满。
			const ColorRGBA BackgroundColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClBackgroundEntitiesColor));
			if(!DrawScope.BeginRenderTarget(m_RenderTarget, BackgroundColor))
				return ++m_RenderAttempts < 60 ? false : Fail("begin_target");

			m_pRenderer->RenderCustomWithCamera(m_CameraCenter, m_CameraZoom, ERenderType::RENDERTYPE_BACKGROUND_FORCE);
			DrawScope.EndRenderTarget();
		}
		catch(const std::bad_alloc &)
		{
			return Fail("render_alloc");
		}
		catch(const std::length_error &)
		{
			return Fail("render_alloc");
		}

		// 让离屏命令至少跨过一个帧边界，读回时 GPU 通常已经跑完，
		// 不再在同一帧里 WaitForIdle 硬等。
		m_State = EState::READBACK;
		return false;
	}

	bool AdvanceReadback()
	{
		try
		{
			if(!m_pGraphics->ReadRenderTarget(m_RenderTarget, m_Image))
				return ++m_RenderAttempts < 60 ? false : Fail("readback_failed");
		}
		catch(const std::bad_alloc &)
		{
			return Fail("readback_alloc");
		}
		catch(const std::length_error &)
		{
			return Fail("readback_alloc");
		}
		if(m_Image.m_pData == nullptr)
			return Fail("image_empty");

		ReleaseMapGraphics();
		m_State = EState::DONE;
		try
		{
			OnRenderSucceeded();
		}
		catch(...)
		{
		}
		return true;
	}

	void ReleaseMapGraphics()
	{
		if(m_pRenderer != nullptr)
		{
			m_pRenderer->UnloadMap();
			m_pRenderer.reset();
		}
		if(m_pImages != nullptr)
		{
			m_pImages->Unload();
			m_pImages.reset();
		}
		if(m_RenderTarget.IsValid() && m_pGraphics != nullptr && m_GraphicsResetVersion == m_pGraphics->GraphicsResourcesResetVersion())
			m_pGraphics->DestroyRenderTarget(&m_RenderTarget);
		else
			m_RenderTarget.Invalidate();
	}

	void ReleaseGraphics()
	{
		if(m_pLoadJob != nullptr)
		{
			m_pLoadJob->m_Cancelled.store(true);
			m_pLoadJob.reset();
		}
		for(auto &Image : m_vImages)
			Image.Free();
		m_vImages.clear();
		m_vUsage.clear();

		if(m_pGraphics != nullptr && m_GraphicsResetVersion == m_pGraphics->GraphicsResourcesResetVersion())
			ReleaseMapGraphics();
		else
		{
			m_pRenderer.reset();
			m_pImages.reset();
			m_RenderTarget.Invalidate();
		}
		if(m_pMap != nullptr)
			m_pMap->Unload();
		m_pMap.reset();
		m_pLayers.reset();
		m_Image.Free();
	}

	std::string m_SourcePath;
	std::string m_MapName;
	IStorage *m_pStorage = nullptr;
	IEngine *m_pEngine = nullptr;
	IGraphics *m_pGraphics = nullptr;
	CGameClient *m_pGameClient = nullptr;
	CUi *m_pUi = nullptr;
	int m_TargetWidth = QM_ENTITY_BG_PREVIEW_WIDTH;
	int m_TargetHeight = QM_ENTITY_BG_PREVIEW_HEIGHT;
	uint32_t m_GraphicsResetVersion = 0;

	EState m_State = EState::LOAD_MAP;
	std::shared_ptr<CQmBrowserMapPreviewLoadJob> m_pLoadJob;
	std::unique_ptr<CMap> m_pMap;
	std::unique_ptr<CLayers> m_pLayers;
	std::vector<CImageInfo> m_vImages;
	std::vector<int> m_vUsage;
	std::unique_ptr<EntityBgPreview::CPreviewImages> m_pImages;
	std::unique_ptr<EntityBgPreview::CPreviewLayers> m_pRenderer;
	IGraphics::CRenderTargetHandle m_RenderTarget;
	CImageInfo m_Image;
	vec2 m_CameraCenter{};
	float m_CameraZoom = 1.0f;
	size_t m_UploadIndex = 0;
	int m_RenderAttempts = 0;
	bool m_Cancelled = false;
};

// 设置页预览：把渲染结果写入实体背景缓存，再交给通用资源预览上传管线。
class CQmEntityBgMapPreviewJob final : public CQmEntityBgMapRenderJob
{
public:
	CQmEntityBgMapPreviewJob(const SResourcePreviewKey &Key, std::string SourcePath, std::string CachePath,
		IStorage *pStorage, IEngine *pEngine, IGraphics *pGraphics, CGameClient *pGameClient, CUi *pUi) :
		CQmEntityBgMapRenderJob(std::move(SourcePath), Key.m_Id, pStorage, pEngine, pGraphics, pGameClient, pUi),
		m_Key(Key),
		m_CachePath(std::move(CachePath)),
		m_pCacheStorage(pStorage)
	{
		if(g_Config.m_QmGraphicsTrace >= 1)
			log_info("qm/entity-bg-preview", "start map='%s' cache='%s'", m_Key.m_Id.c_str(), m_CachePath.c_str());
	}

	const SResourcePreviewKey &Key() const { return m_Key; }
	void CancelPublication() { Cancel(); }
	bool Failed() const { return CQmEntityBgMapRenderJob::Failed() || m_PublishFailed; }

	bool Advance(CSettingsResourcePreviewCache &Cache, CSettingsResourcePreviewUploadScheduler &Uploads, SResourcePreviewTelemetry &Telemetry)
	{
		m_pCache = &Cache;
		m_pUploads = &Uploads;
		m_pTelemetry = &Telemetry;
		return CQmEntityBgMapRenderJob::Advance();
	}

protected:
	void OnRenderSucceeded() override
	{
		if(m_ImagePublished || m_pCache == nullptr || m_pUploads == nullptr || m_pTelemetry == nullptr)
			return;
		// 缓存写入失败不阻塞本次预览：图像仍在内存里，可以直接发布。
		QmSaveEntityBgPreviewImage(m_pCacheStorage, m_CachePath.c_str(), Image());

		SResourcePreviewState &State = m_pCache->GetOrCreate(m_Key);
		if(!m_pUploads->EnqueueUpload(m_Key, std::move(Image()), m_Key.m_Id.c_str()))
		{
			if(g_Config.m_QmGraphicsTrace >= 1)
				log_info("qm/entity-bg-preview", "failed: reason=publish_enqueue map='%s'", m_Key.m_Id.c_str());
			m_PublishFailed = true;
			State.m_PreviewJobPending = false;
			State.m_Failed = true;
			return;
		}
		State.m_PreviewJobPending = false;
		State.m_ArtifactReady = true;
		State.m_UploadPending = true;
		State.m_Failed = false;
		State.m_AppearStart = 0;
		State.m_EntityBgMapPreview = true;
		++m_pTelemetry->m_PreviewJobsDone;
		m_ImagePublished = true;
	}

	void OnRenderFailed() override
	{
		if(m_pCache == nullptr)
			return;
		SResourcePreviewState &State = m_pCache->GetOrCreate(m_Key);
		State.m_PreviewJobPending = false;
		State.m_Failed = true;
	}

private:
	SResourcePreviewKey m_Key;
	std::string m_CachePath;
	IStorage *m_pCacheStorage = nullptr;
	CSettingsResourcePreviewCache *m_pCache = nullptr;
	CSettingsResourcePreviewUploadScheduler *m_pUploads = nullptr;
	SResourcePreviewTelemetry *m_pTelemetry = nullptr;
	bool m_PublishFailed = false;
	bool m_ImagePublished = false;
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_ENTITY_BG_MAP_PREVIEW_H
