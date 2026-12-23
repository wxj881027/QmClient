#include "menu_background.h"

#include "qmclient/browser_map_preview_loader.h"
#include "qmclient/entity_bg_map_preview.h"
#include "qmclient/menu_background_prepare.h"
#include "qmclient/theme_icon_load_job.h"
#include "qmclient/theme_map_preview.h"
#include "theme_scan.h"

#include <base/log.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/components/camera.h>
#include <game/client/components/mapimages.h>
#include <game/client/components/maplayers.h>
#include <game/client/gameclient.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;

// 菜单背景只需要覆盖窗口，超大嵌入图在 worker 内先降到该上限再上传，
// 避免后端把 24000x16000 缩到 12000x8000 后仍以数百 MB 纹理参与每帧采样。
constexpr int MENU_BACKGROUND_MAX_TEXTURE_DIMENSION = 4096;

namespace
{
	// 地图主题预览与菜单加载同一套时段选择：有通用文件用通用文件，否则按当前本地时间取白天/夜晚。
	std::string ResolveThemeMapPreviewSourcePath(const CTheme &Theme)
	{
		const int HourOfTheDay = time_houroftheday();
		const bool IsDaytime = HourOfTheDay >= 6 && HourOfTheDay < 18;
		std::string File = ResolveThemeEntryFile(Theme.m_AnyFile, Theme.m_DayFile, Theme.m_NightFile, IsDaytime);
		if(File.empty())
			return {};
		if(str_startswith(File.c_str(), "themes/") || str_startswith(File.c_str(), "themes\\"))
			return File;
		return std::string("themes/") + File;
	}
}

std::array<vec2, CMenuBackground::NUM_POS> GenerateMenuBackgroundPositions()
{
	std::array<vec2, CMenuBackground::NUM_POS> Positions;

	Positions[CMenuBackground::POS_START] = vec2(500.0f, 500.0f);
	Positions[CMenuBackground::POS_BROWSER_INTERNET] = vec2(1000.0f, 1000.0f);
	Positions[CMenuBackground::POS_BROWSER_LAN] = vec2(1100.0f, 1000.0f);
	Positions[CMenuBackground::POS_DEMOS] = vec2(900.0f, 100.0f);
	Positions[CMenuBackground::POS_NEWS] = vec2(500.0f, 750.0f);
	Positions[CMenuBackground::POS_BROWSER_FAVORITES] = vec2(1250.0f, 500.0f);
	Positions[CMenuBackground::POS_SETTINGS_LANGUAGE] = vec2(500.0f, 1200.0f);
	Positions[CMenuBackground::POS_SETTINGS_GENERAL] = vec2(500.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_PLAYER] = vec2(600.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_TEE] = vec2(700.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_APPEARANCE] = vec2(200.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_CONTROLS] = vec2(800.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_GRAPHICS] = vec2(900.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_SOUND] = vec2(1000.0f, 1000.0f);
	Positions[CMenuBackground::POS_SETTINGS_DDNET] = vec2(1200.0f, 200.0f);
	Positions[CMenuBackground::POS_SETTINGS_ASSETS] = vec2(500.0f, 500.0f);
	for(int i = 0; i < CMenuBackground::POS_BROWSER_CUSTOM_NUM; ++i)
		Positions[CMenuBackground::POS_BROWSER_CUSTOM0 + i] = vec2(500.0f + (75.0f * (float)i), 650.0f - (75.0f * (float)i));
	for(int i = 0; i < CMenuBackground::POS_SETTINGS_RESERVED_NUM; ++i)
		Positions[CMenuBackground::POS_SETTINGS_RESERVED0 + i] = vec2(0, 0);
	Positions[CMenuBackground::POS_RESERVED0] = vec2(1500.0f, 1300.0f);
	Positions[CMenuBackground::POS_RESERVED1] = vec2(1100.0f, 1000.0f);
	Positions[CMenuBackground::POS_RESERVED2] = vec2(0, 0);

	return Positions;
}

CMenuBackground::CMenuBackground() :
	CBackground(ERenderType::RENDERTYPE_FULL_DESIGN, false)
{
	m_RotationCenter = vec2(0.0f, 0.0f);
	m_AnimationStartPos = vec2(0.0f, 0.0f);
	m_Camera.m_Center = vec2(0.0f, 0.0f);
	m_Camera.m_PrevCenter = vec2(0.0f, 0.0f); // unused in this class
	m_ChangedPosition = false;

	ResetPositions();

	m_CurrentPosition = -1;
	m_MoveTime = 0.0f;

	m_IsInit = false;
	m_Loading = false;
}

CMenuBackground::~CMenuBackground()
{
	m_pThemeMapPreviewJob.reset();
}

void CMenuBackground::InitializeLoadedMap()
{
	m_pLayers->Init(m_pMap, true);
	m_pImages->SetMaxTextureDimension(MENU_BACKGROUND_MAX_TEXTURE_DIMENSION);
	m_pImages->LoadBackground(m_pLayers, m_pMap);
	CMapLayers::OnMapLoad();
	ParseLoadedMapPositions();
}

void CMenuBackground::ParseLoadedMapPositions()
{
	CMapItemLayerTilemap *pTLayer = m_pLayers->GameLayer();
	if(!pTLayer)
		return;

	const int DataIndex = pTLayer->m_Data;
	const unsigned int Size = m_pLayers->Map()->GetDataSize(DataIndex);
	void *pTiles = m_pLayers->Map()->GetData(DataIndex);
	const unsigned int TileSize = sizeof(CTile);
	if(Size < pTLayer->m_Width * pTLayer->m_Height * TileSize)
		return;

	for(int y = 0; y < pTLayer->m_Height; ++y)
	{
		for(int x = 0; x < pTLayer->m_Width; ++x)
		{
			const unsigned char Index = ((CTile *)pTiles)[y * pTLayer->m_Width + x].m_Index;
			if(Index >= TILE_TIME_CHECKPOINT_FIRST && Index <= TILE_TIME_CHECKPOINT_LAST)
			{
				const int ArrayIndex = std::clamp<int>((Index - TILE_TIME_CHECKPOINT_FIRST), 0, NUM_POS);
				m_aPositions[ArrayIndex] = vec2(x * 32.0f + 16.0f, y * 32.0f + 16.0f);
			}
			x += ((CTile *)pTiles)[y * pTLayer->m_Width + x].m_Skip;
		}
	}
}

void CMenuBackground::BeginLoadedMapAsync(const std::string &MapPath)
{
	m_pLayers->Init(m_pMap, true, false);
	ParseLoadedMapPositions();
	m_pImages->Unload();
	m_pImages->SetMaxTextureDimension(MENU_BACKGROUND_MAX_TEXTURE_DIMENSION);
	m_pImages->m_ImageLoad = m_pImages->LoadMapImages(m_pLayers, m_pMap, true, MapPath);
	m_MapImagesLoading = true;
}

void CMenuBackground::CancelMapLoad()
{
	CancelImageBackgroundLoad();
	m_ImageLoadPending = false;
	if(m_pMapLoadJob)
	{
		m_pMapLoadJob->Abort();
		m_pMapLoadJob.reset();
	}
	m_MapLoadPending = false;
	m_MapImagesLoading = false;
	if(m_pImages != nullptr)
		m_pImages->CancelImageLoad();
}

bool CMenuBackground::TryLoadMenuMap(const char *pPath)
{
	if(pPath == nullptr || pPath[0] == '\0')
		return false;

	int64_t Size = 0;
	if(IOHANDLE File = Storage()->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL))
	{
		Size = io_length(File);
		io_close(File);
	}

	// 普通主题继续同步载入，保持启动首帧就有背景；
	// 巨型地图改走 worker + 分帧图片解码，避免主线程整文件哈希和一次性解压。
	constexpr int64_t SYNC_MAP_LIMIT = 64LL * 1024 * 1024;
	if(Size <= SYNC_MAP_LIMIT)
	{
		if(!m_pMap->Load(pPath, IStorage::TYPE_ALL))
			return false;
		m_Loaded = true;
		return true;
	}

	CancelMapLoad();
	try
	{
		auto pJob = std::make_shared<CBackgroundMapLoadJob>(Storage(), pPath);
		if(!Engine()->TryAddJob(pJob))
			return false;
		m_pMapLoadJob = std::move(pJob);
		m_MapLoadPending = true;
		m_Loading = true;
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
}

void CMenuBackground::OnInterfacesInit(CGameClient *pClient)
{
	CComponentInterfaces::OnInterfacesInit(pClient);
	m_pImages->OnInterfacesInit(pClient);
	m_Camera.OnInterfacesInit(pClient);
}

void CMenuBackground::OnInit()
{
	if(m_IsInit)
		return;

	// 菜单地图由组件独占，切换时随背景状态转移，不交给 Kernel 重复管理。
	m_pOwnedBackgroundMap = std::make_unique<CMenuMap>(Storage());
	m_pBackgroundMap = m_pOwnedBackgroundMap.get();
	m_pMap = m_pBackgroundMap;

	m_IsInit = true;

	if(EnsureThemeEntries())
		EnsureThemeListJob();
	if(g_Config.m_ClMenuMap[0] != '\0')
		LoadMenuBackground();

	// 启动路径：首个加载帧呈现之前必须完成菜单背景的图层初始化。
	// 菜单背景图层是分帧初始化的（CMapRenderer::LoadStep），若拖到加载循环里逐帧推进，
	// 前几帧 Render() 只能返回 false，调用方就会回退到程序化背景（(none) 棋盘格），
	// 即启动时看到的灰屏 / None 背景。这里一次性走完，让首个加载帧就有主题背景；
	// 运行时切换主题仍走分帧（那时有 m_pPreviousBackground 顶着）。
	if(m_Loading)
	{
		// 同步载入的小主题在同一帧完成；巨型地图的 worker 与图片解码
		// 交给主循环继续推进，启动阶段不空转等待。
		for(int Guard = 0; m_Loading && !m_MapLoadPending && !m_MapImagesLoading && Guard < 4096; Guard++)
			AdvanceLoading();
	}

	m_Camera.m_ZoomSet = false;
	m_Camera.m_ZoomSmoothingTarget = 0;
}

void CMenuBackground::OnShutdown()
{
	CancelMapLoad();
	RefreshThemes();
	ReleasePreviousBackground();
	CBackground::OnShutdown();
}

void CMenuBackground::AdvanceLoading()
{
	if(m_ImageLoadPending)
	{
		if(!AdvanceImageBackgroundLoad())
			return;
		m_ImageLoadPending = false;
		if(!m_Loaded)
		{
			m_Loading = false;
			return;
		}
		m_Loading = false;
		CMapLayers::OnMapLoad();
		return;
	}
	if(!m_Loading)
		return;
	if(m_MapLoadPending)
	{
		if(!m_pMapLoadJob)
		{
			m_MapLoadPending = false;
			m_Loading = false;
			return;
		}
		const IJob::EJobState State = m_pMapLoadJob->State();
		if(State == IJob::STATE_QUEUED || State == IJob::STATE_RUNNING)
			return;

		auto pJob = std::move(m_pMapLoadJob);
		m_MapLoadPending = false;
		if(State != IJob::STATE_DONE || !pJob->Succeeded())
		{
			log_error("menuthemes", "failed to load menu theme '%s'", m_aMapName);
			m_Loading = false;
			return;
		}
		try
		{
			m_pOwnedBackgroundMap->Adopt(std::move(*pJob->Map()));
			m_pMap = m_pBackgroundMap;
			BeginLoadedMapAsync(pJob->Path());
		}
		catch(const std::bad_alloc &)
		{
			m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			m_Loading = false;
			return;
		}
		catch(const std::length_error &)
		{
			m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			m_Loading = false;
			return;
		}
	}
	if(m_MapImagesLoading)
	{
		try
		{
			if(!m_pImages->ImagesReady())
				m_pImages->AdvanceImageLoad();
			if(!m_pImages->ImagesReady())
				return;
			m_MapImagesLoading = false;
			m_Loaded = true;
			CMapLayers::OnMapLoad();
		}
		catch(const std::bad_alloc &)
		{
			m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			m_Loading = false;
			return;
		}
		catch(const std::length_error &)
		{
			m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			m_Loading = false;
			return;
		}
	}
	// 非地图背景（图片/视频/加载失败）没有分帧工作，直接结束等待。
	if(!m_Loaded || m_ImageBackground || m_VideoBackground || m_MapPreparation.Advance(static_cast<CMapLayers &>(*this)) || m_MapPreparation.HasFailed())
		m_Loading = false;
}

bool CMenuBackground::PreserveCurrentBackground()
{
	if(!m_Loaded || m_ImageBackground || m_VideoBackground || !IsMapLoaded() || m_MapPreparation.HasFailed() || m_pBackgroundMap == nullptr || m_pBackgroundLayers == nullptr || m_pBackgroundImages == nullptr)
		return true;

	using SPrepared = SMenuBackgroundPrepared<CMenuMap, CLayers, CMapImages, CMapLayers>;
	SPrepared Prepared;
	std::unique_ptr<SPreviousBackground> pPrevious;
	try
	{
		pPrevious = std::make_unique<SPreviousBackground>();
		Prepared = PrepareMenuBackgroundResources(
			[this] { return std::make_unique<CMenuMap>(Storage()); },
			[] { return std::make_unique<CLayers>(); },
			[] { return std::make_unique<CMapImages>(); },
			[] { return std::make_unique<CMapLayers>(ERenderType::RENDERTYPE_FULL_DESIGN, false); },
			[this](auto &Candidate) {
				Candidate.m_pRenderer->OnInterfacesInit(GameClient());
				Candidate.m_pImages->OnInterfacesInit(GameClient());
				Candidate.m_pImages->SetMaxTextureDimension(MENU_BACKGROUND_MAX_TEXTURE_DIMENSION);
			});
	}
	catch(const std::bad_alloc &)
	{
		// 尚未交接当前资源；保持当前地图及借用指针，沿既有切换入口重试。
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	// 后续只移动所有者、交换已初始化的状态及重绑指针，不再构造或分配资源。
	pPrevious->m_pRenderer = std::move(Prepared.m_pRenderer);
	pPrevious->m_pMap = std::move(m_pOwnedBackgroundMap);
	pPrevious->m_pLayers.reset(m_pBackgroundLayers);
	pPrevious->m_pImages.reset(m_pBackgroundImages);
	SwapState(*pPrevious->m_pRenderer);
	m_pOwnedBackgroundMap = std::move(Prepared.m_pMap);
	m_pBackgroundMap = m_pOwnedBackgroundMap.get();
	m_pBackgroundLayers = Prepared.m_pLayers.release();
	m_pBackgroundImages = Prepared.m_pImages.release();
	m_pMap = m_pBackgroundMap;
	m_pLayers = m_pBackgroundLayers;
	m_pImages = m_pBackgroundImages;
	m_pPreviousBackground = std::move(pPrevious);
	return true;
}

bool CMenuBackground::ReleasePreviousBackground()
{
	return ReleaseMenuBackgroundResources(m_pPreviousBackground, m_PreviousRetiring);
}

bool CMenuBackground::ReleaseCurrentMapResources()
{
	CancelMapLoad();
	m_Loading = false;
	if(!m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this)))
		return false;
	try
	{
		m_pBackgroundImages->Unload();
		if(m_pMap != nullptr && m_pMap == m_pBackgroundMap)
			m_pMap->Unload();
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
	return true;
}

void CMenuBackground::ResetPositions()
{
	m_aPositions = GenerateMenuBackgroundPositions();
}

bool CMenuBackground::EnsureThemeEntries()
{
	return EnsureDefaultThemeEntries(m_vThemes);
}

void CMenuBackground::EnsureThemeListJob()
{
	m_ThemeListRequest.TryStart(*Storage(), *Engine(), time_get_nanoseconds());
}

void CMenuBackground::ProcessThemeListJob()
{
	const auto Now = time_get_nanoseconds();
	const bool Published = m_ThemeRescanActive ?
				       m_ThemeListRequest.PollRefresh(m_vThemes, PREDEFINED_THEMES_COUNT, Now, InterfacesInitialized() ? Graphics() : nullptr) :
				       m_ThemeListRequest.Poll(m_vThemes, PREDEFINED_THEMES_COUNT, Now);
	if(!Published)
		return;
	m_ThemeListLoaded = true;
	m_ThemeRescanActive = false;
	if(m_pThemeMapPreviewJob)
	{
		const auto It = std::find_if(m_vThemes.begin(), m_vThemes.end(), [&](const CTheme &Theme) {
			return Theme.m_SelectionName == m_ThemeMapPreviewName;
		});
		if(It == m_vThemes.end())
		{
			m_pThemeMapPreviewJob.reset();
			m_ThemeMapPreviewName.clear();
			m_ThemeMapPreviewCachePath.clear();
		}
	}
}

void CMenuBackground::QueueNextThemeIconLoad()
{
	for(auto &Theme : m_vThemes)
	{
		if(Theme.m_IconTexture.IsValid() || Theme.m_IconLoadRequested || Theme.m_IconLoadFailed || Theme.m_MapPreviewRequested || Theme.m_MapPreviewFailed)
			continue;

		if(!Theme.m_IconPath.empty() && Storage()->FileExists(Theme.m_IconPath.c_str(), IStorage::TYPE_ALL))
		{
			QueueThemeIconLoad(Theme);
			return;
		}

		// 没有随包封面 png 的地图主题改为离屏渲染缓存预览，避免列表里只剩一个空白图标位。
		if(Theme.m_FileType == EThemeFileType::MAP)
		{
			if(TryQueueThemeMapPreview(Theme))
				return;
			continue;
		}

		if(!Theme.m_IconPath.empty())
		{
			QueueThemeIconLoad(Theme);
			return;
		}
	}
}

void CMenuBackground::QueueThemeIconLoad(CTheme &Theme)
{
	TryQueueThemeIcon(Theme, m_vThemeIconLoadJobs, *Storage(), *Engine(), LoadBackgroundImageData);
}

bool CMenuBackground::TryQueueThemeMapPreview(CTheme &Theme)
{
	const std::string Source = ResolveThemeMapPreviewSourcePath(Theme);
	if(Source.empty() || !QmPreviewMapFileHasDataHeader(Storage(), Source.c_str()))
	{
		Theme.m_MapPreviewFailed = true;
		if(!Source.empty())
			log_info("menuthemes", "skip map preview for '%s': unavailable or invalid datafile", Source.c_str());
		return false;
	}
	char aCachePath[IO_MAX_PATH_LENGTH];
	if(!QmBuildThemeMapPreviewCachePath(Storage(), Source.c_str(), aCachePath, sizeof(aCachePath)))
	{
		Theme.m_MapPreviewFailed = true;
		return false;
	}
	if(Storage()->FileExists(aCachePath, IStorage::TYPE_SAVE))
		return TryQueueThemeIcon(Theme, m_vThemeIconLoadJobs, *Storage(), *Engine(), LoadBackgroundImageData, aCachePath);

	if(m_pThemeMapPreviewJob || Graphics() == nullptr || GameClient() == nullptr)
		return false;
	try
	{
		// 与菜单主题同样的 FULL_DESIGN 渲染与相机取景；尺寸匹配列表 2:1 图标槽位。
		auto pJob = std::make_unique<CQmEntityBgMapRenderJob>(
			Source, Theme.m_SelectionName, Storage(), Engine(), Graphics(), GameClient(), GameClient()->Ui(),
			QM_THEME_MAP_PREVIEW_WIDTH, QM_THEME_MAP_PREVIEW_HEIGHT, ERenderType::RENDERTYPE_FULL_DESIGN);
		m_ThemeMapPreviewName = Theme.m_SelectionName;
		m_ThemeMapPreviewCachePath = aCachePath;
		m_pThemeMapPreviewJob = std::move(pJob);
		Theme.m_MapPreviewRequested = true;
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
}

void CMenuBackground::ProcessThemeMapPreviewJob()
{
	if(!m_pThemeMapPreviewJob)
		return;
	if(!m_pThemeMapPreviewJob->Finished() && !m_pThemeMapPreviewJob->Advance())
		return;

	auto ThemeIt = std::find_if(m_vThemes.begin(), m_vThemes.end(), [&](const CTheme &Theme) {
		return Theme.m_SelectionName == m_ThemeMapPreviewName;
	});
	if(ThemeIt != m_vThemes.end())
		ThemeIt->m_MapPreviewRequested = false;
	const bool Succeeded = !m_pThemeMapPreviewJob->RenderFailed() && m_pThemeMapPreviewJob->Image().m_pData != nullptr;
	if(ThemeIt != m_vThemes.end())
	{
		if(Succeeded)
		{
			// 缓存写入失败不影响本次预览，下次刷新会重新渲染。
			QmSaveThemeMapPreviewImage(Storage(), m_ThemeMapPreviewCachePath.c_str(), m_pThemeMapPreviewJob->Image());
			CImageInfo Image = std::move(m_pThemeMapPreviewJob->Image());
			ThemeIt->m_IconTexture = Graphics()->LoadTextureRawMove(Image, 0, ThemeIt->m_SelectionName.c_str());
			ThemeIt->m_IconAnimStart = 0;
			ThemeIt->m_IconLastRenderTimestamp = 0;
			if(!ThemeIt->m_IconTexture.IsValid())
				ThemeIt->m_MapPreviewFailed = true;
		}
		else
		{
			ThemeIt->m_MapPreviewFailed = true;
			ThemeIt->m_IconLoadFailed = true;
		}
	}
	m_pThemeMapPreviewJob.reset();
	m_ThemeMapPreviewName.clear();
	m_ThemeMapPreviewCachePath.clear();
}

void CMenuBackground::InvalidateThemeMapPreviewCache(const CTheme &Theme)
{
	const std::string Source = ResolveThemeMapPreviewSourcePath(Theme);
	if(Source.empty())
		return;
	char aCachePath[IO_MAX_PATH_LENGTH];
	if(QmBuildThemeMapPreviewCachePath(Storage(), Source.c_str(), aCachePath, sizeof(aCachePath)))
		Storage()->RemoveFile(aCachePath, IStorage::TYPE_SAVE);
}

void CMenuBackground::ProcessThemeIconJobs()
{
	auto It = m_vThemeIconLoadJobs.begin();
	while(It != m_vThemeIconLoadJobs.end())
	{
		auto &pJob = *It;
		if(!pJob->IsCompleted())
		{
			++It;
			continue;
		}

		CQmThemeIconLoadJob::SResult Result = pJob->TakeResult();
		auto ThemeIt = std::find_if(m_vThemes.begin(), m_vThemes.end(), [&](const CTheme &Theme) {
			return Theme.m_SelectionName == Result.m_ThemeName;
		});
		if(ThemeIt != m_vThemes.end())
		{
			ThemeIt->m_IconLoadRequested = false;
			ThemeIt->m_IconLoadFailed = !Result.m_Success;
			if(Result.m_Success)
			{
				ThemeIt->m_IconTexture = Graphics()->LoadTextureRawMove(Result.m_Image, 0, Result.m_ThemeName.c_str());
				ThemeIt->m_IconAnimStart = 0;
				ThemeIt->m_IconLastRenderTimestamp = 0;
			}
			else if(ThemeIt->m_FileType == EThemeFileType::MAP && !Storage()->FileExists(ThemeIt->m_IconPath.c_str(), IStorage::TYPE_ALL))
			{
				// 生成的缓存图损坏或解码失败：删除坏缓存，下一帧回退到重新渲染。
				InvalidateThemeMapPreviewCache(*ThemeIt);
				ThemeIt->m_IconLoadFailed = false;
			}
		}

		It = m_vThemeIconLoadJobs.erase(It);
		break;
	}
}

static const char *SeasonThemeName(ETimeSeason Season)
{
	switch(Season)
	{
	case ETimeSeason::SPRING:
	case ETimeSeason::EASTER:
		return "heavens";
	case ETimeSeason::SUMMER:
		return "jungle";
	case ETimeSeason::AUTUMN:
	case ETimeSeason::HALLOWEEN:
		return "autumn";
	case ETimeSeason::WINTER:
	case ETimeSeason::XMAS:
		return "winter";
	case ETimeSeason::NEWYEAR:
		return "newyear";
	default:
		dbg_assert_failed("Invalid season: %d", (int)Season);
		return "heavens";
	}
}

void CMenuBackground::LoadMenuBackground(bool HasDayHint, bool HasNightHint)
{
	if(!m_IsInit)
		return;

	const bool CurrentReady = m_Loaded && !m_ImageBackground && !m_VideoBackground && IsMapLoaded() && !m_MapPreparation.HasFailed();
	if(!PrepareMenuBackgroundChange(CurrentReady, m_PreviousRetiring, [this] { return ReleasePreviousBackground(); }, [this] { return PreserveCurrentBackground(); }, [this] { return ReleaseCurrentMapResources(); }))
		return;

	m_Loaded = false;
	ClearImageBackground();
	ClearVideoBackground();
	m_pMap = m_pBackgroundMap;
	m_pLayers = m_pBackgroundLayers;
	m_pImages = m_pBackgroundImages;
	m_MapPreparation.Reset();

	ResetPositions();
	InvalidateCurrentPosition();

	char aMenuMapClean[IO_MAX_PATH_LENGTH];
	str_copy(aMenuMapClean, g_Config.m_ClMenuMap, sizeof(aMenuMapClean));
	str_utf8_trim_right(aMenuMapClean);
	const char *pMenuMap = str_utf8_skip_whitespaces(aMenuMapClean);
	if(pMenuMap != aMenuMapClean)
		str_copy(aMenuMapClean, pMenuMap, sizeof(aMenuMapClean));
	pMenuMap = aMenuMapClean;
	str_copy(m_aMapName, pMenuMap, sizeof(m_aMapName));

	if(pMenuMap[0] != '\0')
	{
		m_Loading = true;

		const int HourOfTheDay = time_houroftheday();
		const bool IsDaytime = ThemeUsesDaytimeFile(pMenuMap, HourOfTheDay);
		// Seasons 使用季节主题的白天版本；Seasons Day 按本地时间在白天/夜晚版本间切换。
		const bool SeasonsFixedDay = str_comp(pMenuMap, "auto") == 0;
		const bool SeasonsTimeOfDay = str_comp(pMenuMap, "auto_day") == 0;
		if(SeasonsFixedDay || SeasonsTimeOfDay)
		{
			pMenuMap = SeasonThemeName(time_season());
		}
		else if(str_comp(pMenuMap, "rand") == 0)
		{
			// 随机只从真实主题文件里抽取；随包 png 是 .map 的封面，不能作为背景。
			// 首个异步目录扫描尚未发布时同步扫描一次，避免退回 rand.png。
			const std::vector<CTheme> &vThemesRef = GetThemes();
			bool Resolved = false;
			const size_t RandomIndex = SelectRandomThemeIndex(vThemesRef.size(), PREDEFINED_THEMES_COUNT, (unsigned int)rand());
			if(RandomIndex != SIZE_MAX)
			{
				const CTheme &Theme = vThemesRef[RandomIndex];
				const std::string &File = ResolveThemeEntryFile(Theme.m_AnyFile, Theme.m_DayFile, Theme.m_NightFile, IsDaytime);
				if(!File.empty())
				{
					str_copy(aMenuMapClean, File.c_str(), sizeof(aMenuMapClean));
					pMenuMap = aMenuMapClean;
					Resolved = true;
				}
			}
			if(!Resolved)
			{
				try
				{
					const std::vector<SThemeFileEntry> vEntries = ScanThemeEntries(*Storage());
					const size_t EntryIndex = SelectRandomThemeIndex(vEntries.size(), 0, (unsigned int)rand());
					if(EntryIndex != SIZE_MAX)
					{
						const std::string &File = ResolveThemeEntryFile(vEntries[EntryIndex], IsDaytime);
						if(!File.empty())
						{
							str_copy(aMenuMapClean, File.c_str(), sizeof(aMenuMapClean));
							pMenuMap = aMenuMapClean;
							Resolved = true;
						}
					}
				}
				catch(const std::bad_alloc &)
				{
				}
				catch(const std::length_error &)
				{
				}
			}
			if(!Resolved)
			{
				// 目录不可读或没有可选主题时回到当前季节的正式地图主题。
				pMenuMap = SeasonThemeName(time_season());
			}
		}

		char aBuf[IO_MAX_PATH_LENGTH];

		// 列表条目按基名保存，选中后解析到具体文件；旧配置里的完整文件名继续兼容。
		for(const auto &Theme : m_vThemes)
		{
			if(!ThemeEntryMatchesSelection(Theme.m_Name.c_str(), Theme.m_AnyFile.c_str(), Theme.m_DayFile.c_str(), Theme.m_NightFile.c_str(), pMenuMap, Theme.m_SelectionName.c_str()))
				continue;
			const std::string &File = ResolveThemeEntryFile(Theme.m_AnyFile, Theme.m_DayFile, Theme.m_NightFile, IsDaytime);
			if(!File.empty())
			{
				// File 在离开循环时析构，后面的文件检测和播放仍需使用完整路径。
				str_copy(aMenuMapClean, File.c_str(), sizeof(aMenuMapClean));
				pMenuMap = aMenuMapClean;
			}
			break;
		}
		const bool HasImageExtension = IsBackgroundImageExtension(pMenuMap);
		const bool HasVideoExtension = IsBackgroundVideoExtension(pMenuMap);
		const bool HasMapExtension = str_endswith_nocase(pMenuMap, ".map") != nullptr;
		const bool HasExplicitExtension = HasImageExtension || HasVideoExtension || HasMapExtension;
		char aMenuMapBase[IO_MAX_PATH_LENGTH];
		str_copy(aMenuMapBase, pMenuMap, sizeof(aMenuMapBase));
		while(true)
		{
			const char *pExtension = FindBackgroundFileExtension(aMenuMapBase);
			if(pExtension == nullptr)
				break;
			char aMenuMapTmp[IO_MAX_PATH_LENGTH];
			str_truncate(aMenuMapTmp, sizeof(aMenuMapTmp), aMenuMapBase, str_length(aMenuMapBase) - str_length(pExtension));
			str_copy(aMenuMapBase, aMenuMapTmp, sizeof(aMenuMapBase));
		}
		const char *pMenuMapBase = aMenuMapBase;

		auto FormatThemePath = [&](char *pOut, int OutSize, const char *pName) {
			if(str_startswith(pName, "themes/") || str_startswith(pName, "themes\\"))
				str_copy(pOut, pName, OutSize);
			else
				str_format(pOut, OutSize, "themes/%s", pName);
		};

		auto FindThemeFile = [&](const char *pBasePath, const char *pSuffix, char *pOut, int OutSize, int StorageType) -> bool {
			const char *pThemesPrefix = str_startswith(pBasePath, "themes/");
			if(!pThemesPrefix)
				pThemesPrefix = str_startswith(pBasePath, "themes\\");
			const char *pThemeName = pThemesPrefix ? pThemesPrefix : pBasePath;
			char aFilename[IO_MAX_PATH_LENGTH];
			str_format(aFilename, sizeof(aFilename), "%s%s", pThemeName, pSuffix);
			return Storage()->FindFile(aFilename, "themes", StorageType, pOut, OutSize);
		};

		auto TryLoadTheme = [&](const char *pBasePath) -> bool {
			std::string CandidatePath = BuildThemeCandidatePath(pBasePath, ".map");
			if(Storage()->FileExists(CandidatePath.c_str(), IStorage::TYPE_ALL) && TryLoadMenuMap(CandidatePath.c_str()))
				return true;
			char aFound[IO_MAX_PATH_LENGTH];
			if(FindThemeFile(pBasePath, ".map", aFound, sizeof(aFound), IStorage::TYPE_ALL) && TryLoadMenuMap(aFound))
				return true;
			// 随包 png 只是地图主题的封面；图片背景只从玩家目录读取。
			for(const char *pExtension : BACKGROUND_IMAGE_EXTENSIONS)
			{
				CandidatePath = BuildThemeCandidatePath(pBasePath, pExtension);
				if(Storage()->FileExists(CandidatePath.c_str(), IStorage::TYPE_SAVE) && LoadImageBackground(CandidatePath.c_str()))
				{
					m_ImageLoadPending = HasPendingImageBackgroundLoad();
					m_Loading = m_ImageLoadPending;
					return true;
				}
				if(FindThemeFile(pBasePath, pExtension, aFound, sizeof(aFound), IStorage::TYPE_SAVE) && LoadImageBackground(aFound))
				{
					m_ImageLoadPending = HasPendingImageBackgroundLoad();
					m_Loading = m_ImageLoadPending;
					return true;
				}
			}
			for(const char *pExtension : BACKGROUND_VIDEO_EXTENSIONS)
			{
				CandidatePath = BuildThemeCandidatePath(pBasePath, pExtension);
				if(Storage()->FileExists(CandidatePath.c_str(), IStorage::TYPE_ALL) && LoadVideoBackground(CandidatePath.c_str()))
				{
					return true;
				}
				if(FindThemeFile(pBasePath, pExtension, aFound, sizeof(aFound), IStorage::TYPE_ALL) && LoadVideoBackground(aFound))
				{
					return true;
				}
			}
			return false;
		};

		if(HasExplicitExtension)
		{
			FormatThemePath(aBuf, sizeof(aBuf), pMenuMap);
			if(HasMapExtension)
			{
				if(!(Storage()->FileExists(aBuf, IStorage::TYPE_ALL) && TryLoadMenuMap(aBuf)))
				{
					char aFound[IO_MAX_PATH_LENGTH];
					if(FindThemeFile(aBuf, "", aFound, sizeof(aFound), IStorage::TYPE_ALL))
						TryLoadMenuMap(aFound);
				}
			}
			else if(HasImageExtension)
			{
				bool ImageLoaded = false;
				bool UserImageFound = Storage()->FileExists(aBuf, IStorage::TYPE_SAVE);
				if(UserImageFound && LoadImageBackground(aBuf))
				{
					// LoadImageBackground updates m_Loaded/m_ImageBackground（大图异步时先等待完成）。
					ImageLoaded = true;
					m_ImageLoadPending = HasPendingImageBackgroundLoad();
					m_Loading = m_ImageLoadPending;
				}
				else if(!UserImageFound)
				{
					char aFound[IO_MAX_PATH_LENGTH];
					if(FindThemeFile(aBuf, "", aFound, sizeof(aFound), IStorage::TYPE_SAVE) && LoadImageBackground(aFound))
					{
						// LoadImageBackground updates m_Loaded/m_ImageBackground（大图异步时先等待完成）。
						ImageLoaded = true;
						UserImageFound = true;
						m_ImageLoadPending = HasPendingImageBackgroundLoad();
						m_Loading = m_ImageLoadPending;
					}
				}
				if(!ImageLoaded && !UserImageFound)
				{
					// 旧配置可能保存了随包 png 封面名；封面现在只对应同名 .map。
					const std::string BaseName = ThemeBaseName(pMenuMap);
					if(!BaseName.empty())
					{
						FormatThemePath(aBuf, sizeof(aBuf), BaseName.c_str());
						TryLoadTheme(aBuf);
					}
				}
			}
			else if(HasVideoExtension)
			{
				if(Storage()->FileExists(aBuf, IStorage::TYPE_ALL) && LoadVideoBackground(aBuf))
				{
					// LoadVideoBackground updates m_Loaded/m_VideoBackground.
				}
				else
				{
					char aFound[IO_MAX_PATH_LENGTH];
					if(FindThemeFile(aBuf, "", aFound, sizeof(aFound), IStorage::TYPE_ALL) && LoadVideoBackground(aFound))
					{
						// LoadVideoBackground updates m_Loaded/m_VideoBackground.
					}
				}
			}
			if(!m_Loaded && !m_MapLoadPending)
			{
				str_format(aBuf, sizeof(aBuf), "failed to load menu theme '%s'", pMenuMap);
				Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "menuthemes", aBuf);
				m_Loading = false;
				return;
			}
		}
		else
		{
			pMenuMap = pMenuMapBase;

			if(!m_Loaded && !m_MapLoadPending && ((HasDayHint && IsDaytime) || (HasNightHint && !IsDaytime)))
			{
				FormatThemePath(aBuf, sizeof(aBuf), pMenuMap);
				str_append(aBuf, IsDaytime ? "_day" : "_night", sizeof(aBuf));
				TryLoadTheme(aBuf);
			}

			if(!m_Loaded && !m_MapLoadPending)
			{
				FormatThemePath(aBuf, sizeof(aBuf), pMenuMap);
				TryLoadTheme(aBuf);
			}

			if(!m_Loaded && !m_MapLoadPending && ((HasDayHint && !IsDaytime) || (HasNightHint && IsDaytime)))
			{
				FormatThemePath(aBuf, sizeof(aBuf), pMenuMap);
				str_append(aBuf, IsDaytime ? "_night" : "_day", sizeof(aBuf));
				TryLoadTheme(aBuf);
			}
		}

		if(m_Loaded && !m_ImageBackground && !m_VideoBackground)
		{
			try
			{
				InitializeLoadedMap();
			}
			catch(const std::bad_alloc &)
			{
				m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			}
			catch(const std::length_error &)
			{
				m_MapPreparation.Cancel(static_cast<CMapLayers &>(*this));
			}
		}
		if(!m_Loaded && !m_MapLoadPending)
		{
			str_format(aBuf, sizeof(aBuf), "failed to load menu theme '%s'", pMenuMap);
			Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "menuthemes", aBuf);
		}
		else if(pMenuMap[0] == '\0')
		{
			ReleasePreviousBackground();
		}
		m_Loading = m_MapLoadPending ||
			    (m_Loaded && !m_ImageBackground && !m_VideoBackground && !IsMapLoaded() && !m_MapPreparation.HasFailed());
	}
	else
	{
		ReleasePreviousBackground();
		m_Loading = false;
	}
}

void CMenuBackground::OnStateChange(int NewState, int OldState)
{
	CMapLayers::OnStateChange(NewState, OldState);
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
	// 在线时菜单沿用游戏画面，不消费主题视频。保留纹理和读取位置供返回菜单时续播。
	m_MfVideoPlayback.SetPaused(NewState == IClient::STATE_ONLINE);
#endif
}

void CMenuBackground::OnMapLoad()
{
}

void CMenuBackground::OnRender()
{
	UpdateThemeLoading();
}

bool CMenuBackground::Render()
{
	if(!InterfacesInitialized())
		return false;

	AdvanceLoading();
	m_MapPreparation.RetryCleanup(static_cast<CMapLayers &>(*this));
	if(m_PreviousRetiring)
		ReleasePreviousBackground();
	if(!m_Loaded && !CanRenderMenuBackgroundPrevious(m_pPreviousBackground, m_PreviousRetiring))
		return false;

	if(m_Loaded && !m_Loading && RenderBackgroundTexture())
	{
		if(!m_PreviousRetiring)
			ReleasePreviousBackground();
		return true;
	}

	const bool MapReady = m_Loaded && !m_Loading && !m_MapPreparation.HasFailed();

	// 位置未选定且相机处于退化态时，下面的位置插值会变成不动点：
	// 启动首帧 m_RotationCenter 与 m_Camera.m_Center 都是构造函数里的 (0,0)，
	// 而 LoadMenuBackground() 又通过 InvalidateCurrentPosition() 把 m_CurrentPosition 设回 -1。
	// 于是 DistToCenter = 0（≠ cl_rotation_radius）走插值分支，DirToCenter 与 Distance 都是零向量，
	// 且 m_CurrentPosition < 0 会每帧把 m_MoveTime 清零 → 相机永久停在 (0,0)。
	// 唯一出口本来是菜单页渲染里的 ChangePosition()，而启动加载界面（声音/菜单图片加载）
	// 期间没有任何菜单页渲染，所以加载界面背后的主题背景完全静止。
	// 这里把相机种子到起始位置的轨道半径上，交给上面的旋转分支（cl_rotation_speed 默认 40 秒一圈）。
	// 额外的距离判断保证只在退化态生效：切换主题时相机已在轨道上，不会被拽回 POS_START。
	//
	// 同时把 m_CurrentPosition 记为 POS_START：相机确实已经停在起始位置的轨道上。
	// 否则等菜单页真正渲染时 RenderStartMenuImpl() 里的 ChangePosition(POS_START) 会通过
	// NewPosition != m_CurrentPosition 的检查，置 m_ChangedPosition=true 走插值分支；
	// 而那时 m_AnimationStartPos 与 TargetPos 重合（Distance==0），插值分支会把
	// m_CurrentDirection 重置成 (1,0)，让已经转了一会儿的背景在一帧内跳回起始角度。
	// 记为 POS_START 后 ChangePosition() 直接早退，旋转无跳变地继续。
	if(m_CurrentPosition < 0 && distance(m_Camera.m_Center, m_RotationCenter) <= 0.5f)
	{
		m_RotationCenter = m_aPositions[POS_START];
		m_CurrentDirection = vec2(1.0f, 0.0f);
		m_Camera.m_Center = m_RotationCenter + m_CurrentDirection * (float)g_Config.m_ClRotationRadius;
		m_AnimationStartPos = m_Camera.m_Center;
		m_CurrentPosition = POS_START;
		m_ChangedPosition = false;
		m_MoveTime = 0.0f;
	}

	m_Camera.m_Zoom = 0.7f;

	// 相机动画的时间步长在这里自己取墙钟差值，不用 Client()->RenderFrameTime()。
	// 原因：启动阶段的加载界面（GameClient()->OnInit() 加载声音/菜单图片时，由 CSounds
	// 与菜单图片回调调用的 RenderLoading）整个跑在 CClient::Run() 主循环之前，而
	// m_RenderFrameTime 只在主循环的 render 分支里被赋值，在那之前恒为 client.h 的初值
	// 0.0001f。用它算旋转量只有 360/40*0.0001 ≈ 0.0009°/帧，加载界面背后的主题背景
	// 看上去仍然是静止的。主循环里两者本就相等（m_RenderFrameTime 就是两次 render 的
	// 墙钟差），所以换成墙钟差不会改变正常菜单阶段的观感。
	const std::chrono::nanoseconds CameraNow = time_get_nanoseconds();
	const float CameraFrameTime = std::clamp(
		(CameraNow - m_LastCameraFrameTime).count() / 1000000000.0f, 0.0f, 0.1f);
	m_LastCameraFrameTime = CameraNow;

	float DistToCenter = distance(m_Camera.m_Center, m_RotationCenter);
	if(!m_ChangedPosition && absolute(DistToCenter - (float)g_Config.m_ClRotationRadius) <= 0.5f)
	{
		// do little rotation
		float RotPerTick = 360.0f / (float)g_Config.m_ClRotationSpeed * CameraFrameTime;
		m_CurrentDirection = rotate(m_CurrentDirection, RotPerTick);
		m_Camera.m_Center = m_RotationCenter + m_CurrentDirection * (float)g_Config.m_ClRotationRadius;
	}
	else
	{
		// positions for the animation
		vec2 DirToCenter;
		if(DistToCenter > 0.5f)
			DirToCenter = normalize(m_AnimationStartPos - m_RotationCenter);
		else
			DirToCenter = vec2(1, 0);
		vec2 TargetPos = m_RotationCenter + DirToCenter * (float)g_Config.m_ClRotationRadius;
		float Distance = distance(m_AnimationStartPos, TargetPos);
		if(Distance > 0.001f)
			m_CurrentDirection = normalize(m_AnimationStartPos - TargetPos);
		else
			m_CurrentDirection = vec2(1.0f, 0.0f);

		// move time
		m_MoveTime += CameraFrameTime * g_Config.m_ClCameraSpeed / 10.0f;
		float XVal = 1 - m_MoveTime;
		XVal = std::pow(XVal, 7.0f);

		m_Camera.m_Center = TargetPos + m_CurrentDirection * (XVal * Distance);
		if(m_CurrentPosition < 0)
		{
			m_AnimationStartPos = m_Camera.m_Center;
			m_MoveTime = 0.0f;
		}

		m_ChangedPosition = false;
	}

	if(!MapReady)
	{
		if(CanRenderMenuBackgroundPrevious(m_pPreviousBackground, m_PreviousRetiring))
		{
			m_pPreviousBackground->m_pRenderer->RenderCustomWithCamera(m_Camera.m_Center, m_Camera.m_Zoom);
			return true;
		}
		return false;
	}

	m_Loading = false;
	if(!m_PreviousRetiring)
		ReleasePreviousBackground();
	CMapLayers::OnRender();

	return true;
}

CCamera *CMenuBackground::GetCurCamera()
{
	return &m_Camera;
}

void CMenuBackground::ChangePosition(int PositionNumber)
{
	const int NewPosition = PositionNumber >= POS_START && PositionNumber < NUM_POS ? PositionNumber : POS_START;
	if(NewPosition == m_CurrentPosition)
		return;

	m_CurrentPosition = NewPosition;
	m_ChangedPosition = true;
	m_AnimationStartPos = m_Camera.m_Center;
	m_RotationCenter = m_aPositions[m_CurrentPosition];
	m_MoveTime = 0.0f;
}

void CMenuBackground::InvalidateCurrentPosition()
{
	m_CurrentPosition = -1;
	m_ChangedPosition = false;
	m_MoveTime = 0.0f;
}

void CMenuBackground::RefreshThemes()
{
	m_ThemeRefreshPending = true;
	m_ThemeListRequest.Reset();
	m_vThemeIconLoadJobs.clear();
	m_pThemeMapPreviewJob.reset();
	m_ThemeMapPreviewName.clear();
	m_ThemeMapPreviewCachePath.clear();
	m_ThemeListLoaded = false;
	m_ThemeRescanActive = false;
	m_ThemeRefreshPending = !ClearThemeCatalog(m_vThemes, InterfacesInitialized() ? Graphics() : nullptr);
}

void CMenuBackground::RescanThemes()
{
	m_ThemeListRequest.Reset();
	m_ThemeListLoaded = false;
	m_ThemeRescanActive = true;
}

const std::vector<CTheme> &CMenuBackground::GetThemes()
{
	if(m_ThemeRefreshPending)
	{
		static const std::vector<CTheme> s_vEmptyThemes;
		return s_vEmptyThemes;
	}
	EnsureThemeEntries();
	return m_vThemes;
}

void CMenuBackground::UpdateThemeLoading()
{
	if(m_ThemeRefreshPending)
	{
		if(!ClearThemeCatalog(m_vThemes, Graphics()))
			return;
		m_ThemeRefreshPending = false;
	}
	if(!EnsureThemeEntries())
		return;
	ProcessThemeListJob();
	ProcessThemeMapPreviewJob();
	ProcessThemeIconJobs();
	if(!m_ThemeListLoaded)
		EnsureThemeListJob();
	QueueNextThemeIconLoad();
}
