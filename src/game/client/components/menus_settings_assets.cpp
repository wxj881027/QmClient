#include "assets_author_persistence.h"
#include "assets_preview_scale.h"
#include "assets_resource_registry.h"
#include "background.h"
#include "menus.h"
#include "qmclient/assets_footer_layout.h"
#include "qmclient/assets_library_sort.h"
#include "qmclient/assets_preview_layout.h"
#include "qmclient/bounded_file_reader.h"
#include "qmclient/entity_bg_map_preview.h"
#include "qmclient/perf_logging.h"
#include "qmclient/settings_asset_hierarchy.h"
#include "qmclient/settings_asset_image_job.h"
#include "qmclient/settings_asset_list_job.h"
#include "qmclient/settings_asset_list_merge.h"
#include "qmclient/settings_asset_queue.h"
#include "qmclient/settings_asset_search_view.h"
#include "qmclient/workshop_texture_catalog.h"
#include "settings_resource_jobs.h"

#include <base/lock.h>
#include <base/perf_timer.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/http.h>
#include <engine/http_response_validation.h>
#include <engine/shared/config.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmListCard.h>
#include <game/client/QmUi/QmLocalizedLabels.h>
#include <game/client/QmUi/QmPopconfirm.h>
#include <game/client/QmUi/QmSlotReflow.h>
#include <game/client/QmUi/QmTextSwap.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiIconActionStrip.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiProgressRing.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTag.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
// Windows 的同名宏会覆盖游戏光标的图片编号，导致热切换重载到错误的图片槽。
#undef IMAGE_CURSOR
#else
#include <sys/stat.h>
#endif

using namespace FontIcons;
using namespace std::chrono_literals;

static void CollectEntityBgPreviewPaths(IStorage *pStorage, const char *pAssetName, std::vector<std::string> &vOutPaths);
static void ResolveEntityBgLocalMapPath(IStorage *pStorage, const char *pAssetName, int StorageType, char *pOut, int OutSize);

namespace
{
	const char *AssetsSettingsTabName(int Tab)
	{
		switch(Tab)
		{
		case ASSETS_TAB_ENTITIES: return "entities";
		case ASSETS_TAB_GAME: return "game";
		case ASSETS_TAB_EMOTICONS: return "emoticons";
		case ASSETS_TAB_PARTICLES: return "particles";
		case ASSETS_TAB_HUD: return "hud";
		case ASSETS_TAB_GUI_CURSOR: return "gui_cursor";
		case ASSETS_TAB_ARROW: return "arrow";
		case ASSETS_TAB_STRONG_WEAK: return "strong_weak";
		case ASSETS_TAB_ENTITY_BG: return "entity_bg";
		case ASSETS_TAB_EXTRAS: return "extras";
		default: return "unknown";
		}
	}

	bool AssetsPerfDebugEnabled()
	{
		return g_Config.m_QmPerfEnabled;
	}

	void LogAssetsPerfStage(const IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		if(!AssetsPerfDebugEnabled())
			return;
		QmPerfLogStage("perf/assets", pStage, DurationMs, Force, pClient, "assets", nullptr, pExtra);
	}

	void LogAssetsPerfStageForClient(const IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		if(!AssetsPerfDebugEnabled())
			return;
		QmPerfLogStage("perf/assets", pStage, DurationMs, Force, pClient, "assets", nullptr, pExtra);
	}

	const char *AssetsResourcePriorityName(ESettingsResourcePriority Priority)
	{
		switch(Priority)
		{
		case ESettingsResourcePriority::BACKGROUND: return "background";
		case ESettingsResourcePriority::PREFETCH: return "prefetch";
		case ESettingsResourcePriority::VISIBLE: return "visible";
		}
		return "background";
	}

	const char *AssetsResourceFrameContextName(const SSettingsResourceFrameContext &Context)
	{
		if(Context.m_ScrollActive)
			return "scroll";
		if(Context.m_PostScrollRecoveryFrames > 0)
			return "recovery";
		return "idle";
	}

	struct SSettingsAssetsVisibleAdmission
	{
		int m_FirstCombined = -1;
		int m_EndCombined = -1;
		int m_LocalCount = 0;
		int m_VisibleStarts = 0;
		int m_PrefetchStarts = 0;
		int m_BackgroundStarts = 0;

		bool IsCombinedVisible(int CombinedIndex) const
		{
			return m_FirstCombined >= 0 && CombinedIndex >= m_FirstCombined && CombinedIndex < m_EndCombined;
		}

		void Record(bool Visible, bool Prefetch)
		{
			if(Visible)
				++m_VisibleStarts;
			else if(Prefetch)
				++m_PrefetchStarts;
			else
				++m_BackgroundStarts;
		}
	};

	enum class EAssetsVisiblePreflightState
	{
		IDLE,
		PLANNING,
		WARMING_VISIBLE,
		READY_TO_SHOW,
		VISIBLE,
	};

	struct SSettingsAssetsVisiblePreflight
	{
		EAssetsVisiblePreflightState m_State = EAssetsVisiblePreflightState::IDLE;
		int m_VisibleCount = 0;
		int m_HalfVisibleCount = 0;
		int m_ReadyCount = 0;
		int m_NotReadyCount = 0;
		int m_ThumbStartsBeforeVisible = 0;
		int m_ThumbStartsDuringDraw = 0;
		bool m_VisibleReady = false;
		bool m_GeometryStable = false;
	};

	enum class ESettingsAssetsCardHydrationLayer
	{
		SHELL,
		METADATA,
		PREVIEW,
	};

	struct SSettingsAssetsCardShell
	{
		CUIRect m_CardRect;
		CUIRect m_TextureRect;
		CUIRect m_TitleRect;
		CUIRect m_AuthorRect;
		CUIRect m_StatusTagRect;
		CUIRect m_LocalOnlyBadgeRect;
		bool m_HasStatusTag = false;
		bool m_HasAuthorRow = false;
		bool m_HasLocalOnlyBadge = false;
	};

	struct SAssetsCardActionLayout
	{
		CUIRect m_PreviewRect;
		CUIRect m_PrimaryRect;
		CUIRect m_PreviewAnchorRect;
		CUIRect m_PrimaryAnchorRect;
		float m_PreviewPresence = 0.0f;
		float m_PrimaryPresence = 0.0f;
	};

	// 卡片元数据只按稳定身份缓存：不带卡片宽度、状态词、已安装/失败标记。
	// 滚动条让位改变列宽、下载/删除改变状态词时命中同一份文字元素，避免
	// 换 key 后先退到 fallback 再重新水合造成文字闪烁。动态字段在命中时原地更新。
	struct SSettingsAssetsCardCacheKey
	{
		std::string m_AssetId;
		int m_Tab = -1;
		uint64_t m_LocaleHash = 0;
		int m_UiScale = 0;

		bool operator==(const SSettingsAssetsCardCacheKey &Other) const
		{
			return m_Tab == Other.m_Tab &&
			       m_LocaleHash == Other.m_LocaleHash &&
			       m_UiScale == Other.m_UiScale &&
			       m_AssetId == Other.m_AssetId;
		}
	};

	struct SSettingsAssetsCardCacheKeyHash
	{
		size_t operator()(const SSettingsAssetsCardCacheKey &Key) const
		{
			size_t Hash = std::hash<std::string>{}(Key.m_AssetId);
			Hash ^= std::hash<int>{}(Key.m_Tab) + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= std::hash<uint64_t>{}(Key.m_LocaleHash) + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			Hash ^= std::hash<int>{}(Key.m_UiScale) + 0x9e3779b9 + (Hash << 6) + (Hash >> 2);
			return Hash;
		}
	};

	struct SSettingsAssetsCardMetadataCacheEntry
	{
		std::string m_Title;
		std::string m_Author;
		std::string m_StatusLabel;
		std::unique_ptr<CUIElement> m_pTitleElement;
		std::unique_ptr<CUIElement> m_pAuthorElement;
		std::unique_ptr<CUIElement> m_pErrorElement;
		bool m_Installed = false;
		bool m_DownloadFailed = false;
		bool m_LocalOnly = false;
		bool m_Ready = false;
	};

	// 卡片视觉状态按页签与稳定卡片身份归属（工坊资源跨「网络卡片 → 本地卡片」
	// 转换时共用同一身份）：不含卡片宽度、UI 缩放、预览缓存世代或本地/商店分区。
	// 拖宽窗口、滚动条让位、下载完成或删除回迁时，图文不会从 0 重播淡入。
	struct SAssetsCardVisualState
	{
		// 卡片文字首次真正绘制的时刻（time_get() 刻度，0=尚未绘制过）。
		int64_t m_TextAppearStart = 0;
		// 预览贴图首次可绘制时刻（time_get() 刻度，0=尚未出场）。
		int64_t m_PreviewAppearStart = 0;
		// 状态标签（网络 / 已下载 / 本地）切换轨道：旧词上滚、新词下进。
		qm_text_swap::SState m_TagSwap;
		bool m_TagPositive = false;
		bool m_TagPositiveInitialized = false;
		// 下载完成到本地重扫落地之间，商店卡片先留在原槽位，避免整卡消失一帧；
		// 本地扫描合并出条目后释放，再由同身份卡片滑到本地位置。
		bool m_PendingLocalPromotion = false;
		// 删除本地条目后立即隐藏旧本地卡片，商店卡片以同身份接替回迁动画；
		// 直到重扫真正从本地列表摘掉该条目才释放。
		bool m_PendingLocalRemoval = false;
		std::string m_PendingLocalName;
		// 卡片右上角悬浮动作（预览 / 删除或下载）：出现与退场共用同一条
		// 宽度 + 透明度缓动，非悬浮态不占位、不接收点击。
		ui_widget::CIconActionStrip<2> m_HoverActions;
	};

	struct SSettingsAssetsCardMetadataRequest
	{
		SSettingsAssetsCardCacheKey m_Key;
		std::string m_Title;
		std::string m_Author;
		std::string m_StatusLabel;
		bool m_Installed = false;
		bool m_DownloadFailed = false;
		bool m_LocalOnly = false;
	};

	struct SSettingsAssetsCardPreviewState
	{
		IGraphics::CTextureHandle m_Texture;
		bool m_DrawEntityTileArtifact = false;
		bool m_DrawFolderIcon = false;
		bool m_FolderIsParent = false;
		bool m_FolderIsWorkshopRoot = false;
		bool m_EntityBgHeavyPreviewDeferred = false;
		bool m_EntityBgMapPreview = false;
		bool m_Loading = false;
	};

	struct SSettingsAssetsCardHydrationScheduler
	{
		int m_MetadataBudget = 0;
		int m_PreviewBudget = 0;
		bool m_TabSwitchShellOnlyFrame = false;

		bool CanHydrateMetadata(bool Visible)
		{
			if(m_TabSwitchShellOnlyFrame && !Visible)
				return false;
			if(m_MetadataBudget <= 0)
				return false;
			--m_MetadataBudget;
			return true;
		}

		bool CanRenderMetadata(bool Visible, bool Cached)
		{
			if(m_TabSwitchShellOnlyFrame)
				return CanHydrateMetadata(Visible);
			if(Cached)
				return true;
			return CanHydrateMetadata(Visible);
		}

		bool CanHydratePreview(bool Visible, bool Ready, bool HeavyPreviewDeferred = false)
		{
			if(!Ready)
				return false;
			if(HeavyPreviewDeferred)
				return false;
			if(m_TabSwitchShellOnlyFrame)
				return false;
			if(m_PreviewBudget <= 0)
				return false;
			--m_PreviewBudget;
			return true;
		}

		bool CanRenderPreview(bool Visible, bool HasPreviewContent, bool HeavyPreviewDeferred = false)
		{
			if(HeavyPreviewDeferred)
				return false;
			if(!HasPreviewContent)
				return true;
			if(!m_TabSwitchShellOnlyFrame)
				return true;
			return CanHydratePreview(Visible, true, HeavyPreviewDeferred);
		}
	};

	static std::unordered_map<SSettingsAssetsCardCacheKey, SSettingsAssetsCardMetadataCacheEntry, SSettingsAssetsCardCacheKeyHash> gs_SettingsAssetsCardMetadataCache;
	static std::unordered_map<std::string, SAssetsCardVisualState> gs_aSettingsAssetsCardVisualStates[NUMBER_OF_ASSETS_TABS];
	static int gs_SettingsAssetsCardMetadataCacheHits = 0;
	static int gs_SettingsAssetsCardMetadataCacheMisses = 0;
	static int gs_SettingsAssetsCardMetadataCacheEvictions = 0;
	static std::deque<SSettingsAssetsCardMetadataRequest> gs_SettingsAssetsCardMetadataRequests;
	static std::unordered_set<SSettingsAssetsCardCacheKey, SSettingsAssetsCardCacheKeyHash> gs_SettingsAssetsCardMetadataRequestKeys;
	static CSettingsResourcePreviewCache gs_SettingsAssetsResourcePreviewCache;
	static CSettingsResourcePreviewUploadScheduler gs_SettingsAssetsResourcePreviewUploadScheduler;
	static std::unordered_map<SResourcePreviewKey, std::shared_ptr<CSettingsResourcePreviewJob>, SResourcePreviewKeyHash> m_vEntityBgPreviewJobs;
	static std::unordered_map<SResourcePreviewKey, std::shared_ptr<CQmEntityBgMapPreviewJob>, SResourcePreviewKeyHash> gs_vEntityBgMapPreviewJobs;
	static std::unordered_map<SResourcePreviewKey, std::string, SResourcePreviewKeyHash> gs_vEntityBgCachedPreviewPaths;
	static std::unordered_map<SResourcePreviewKey, double, SResourcePreviewKeyHash> gs_vEntityBgMapPreviewRetryAt;
	// 内容硬失效独立于层级/筛选的本地 epoch；每个类别分别跟踪本地和商店。
	static uint64_t gs_aAssetsPreviewGenerations[NUMBER_OF_ASSETS_TABS * 2] = {};

	static void InvalidateEntityBgMapPreviewJobs(const SResourcePreviewInvalidationScope &Scope, IGraphics *pGraphics)
	{
		(void)pGraphics;
		for(auto It = gs_vEntityBgMapPreviewJobs.begin(); It != gs_vEntityBgMapPreviewJobs.end();)
		{
			if(!Scope.Matches(It->first))
			{
				++It;
				continue;
			}
			if(It->second)
				It->second->CancelPublication();
			// 任务可能尚未推进到 Fail()，这里必须自己回收 pending，否则卡片
			// 会永久停在加载态，后续预取也会被挡住。
			if(SResourcePreviewState *pState = gs_SettingsAssetsResourcePreviewCache.Find(It->first))
				pState->m_PreviewJobPending = false;
			It = gs_vEntityBgMapPreviewJobs.erase(It);
		}
		for(auto It = gs_vEntityBgCachedPreviewPaths.begin(); It != gs_vEntityBgCachedPreviewPaths.end();)
			It = Scope.Matches(It->first) ? gs_vEntityBgCachedPreviewPaths.erase(It) : std::next(It);
		for(auto It = gs_vEntityBgMapPreviewRetryAt.begin(); It != gs_vEntityBgMapPreviewRetryAt.end();)
			It = Scope.Matches(It->first) ? gs_vEntityBgMapPreviewRetryAt.erase(It) : std::next(It);
	}

	static uint64_t AssetsCardLocaleHash()
	{
		// The cache is intentionally local to Assets cards. Use the localized stable labels
		// that affect card metadata width without tying dynamic names into settings text pool.
		uint64_t Hash = 1469598103934665603ull;
		for(const char *pText : {Localize("Downloaded"), Localize("Not downloaded"), Localize("Local-only"), Localize("Download failed")})
		{
			for(const char *p = pText; *p != '\0'; ++p)
			{
				Hash ^= (unsigned char)*p;
				Hash *= 1099511628211ull;
			}
		}
		return Hash;
	}

	static int AssetsUiScaleBucket(float UiScale)
	{
		return round_to_int((std::isfinite(UiScale) && UiScale > 0.0f ? UiScale : 1.0f) * 1000.0f);
	}

	static int AssetsCardWidthBucket(float CardWidth)
	{
		return round_to_int(std::isfinite(CardWidth) && CardWidth > 0.0f ? CardWidth : 1.0f);
	}

	static SSettingsAssetsCardCacheKey BuildAssetsCardCacheKey(const char *pAssetId, int Tab, float UiScale)
	{
		SSettingsAssetsCardCacheKey Key;
		Key.m_AssetId = pAssetId != nullptr ? pAssetId : "";
		Key.m_Tab = Tab;
		Key.m_LocaleHash = AssetsCardLocaleHash();
		Key.m_UiScale = AssetsUiScaleBucket(UiScale);
		return Key;
	}

	static SAssetsCardVisualState &GetAssetsCardVisualState(int Tab, const char *pCardKey)
	{
		const int SafeTab = std::clamp(Tab, static_cast<int>(ASSETS_TAB_ENTITIES), static_cast<int>(NUMBER_OF_ASSETS_TABS) - 1);
		return gs_aSettingsAssetsCardVisualStates[SafeTab][pCardKey != nullptr ? pCardKey : ""];
	}

	static void ResetAssetsCardPreviewReveals(int Tab, std::optional<bool> Workshop, const char *pAssetId)
	{
		if(Tab < ASSETS_TAB_ENTITIES || Tab >= NUMBER_OF_ASSETS_TABS)
			return;
		const std::string AssetId = pAssetId != nullptr ? pAssetId : "";
		auto &States = gs_aSettingsAssetsCardVisualStates[Tab];
		for(auto &Entry : States)
		{
			if(Workshop.has_value())
			{
				const bool IsWorkshopKey = Entry.first.rfind("w:", 0) == 0;
				if(IsWorkshopKey != *Workshop)
					continue;
			}
			if(pAssetId != nullptr)
			{
				const size_t Separator = Entry.first.find(':');
				if(Separator == std::string::npos || Entry.first.compare(Separator + 1, std::string::npos, AssetId) != 0)
					continue;
			}
			Entry.second.m_PreviewAppearStart = 0;
		}
	}

	static SSettingsAssetsCardMetadataCacheEntry *FindAssetsCardMetadata(const SSettingsAssetsCardCacheKey &Key)
	{
		const auto It = gs_SettingsAssetsCardMetadataCache.find(Key);
		if(It == gs_SettingsAssetsCardMetadataCache.end() || !It->second.m_Ready)
		{
			++gs_SettingsAssetsCardMetadataCacheMisses;
			return nullptr;
		}
		++gs_SettingsAssetsCardMetadataCacheHits;
		return &It->second;
	}

	// 命中稳定身份后原地刷新动态字段：状态词/已安装标记不要触发换 key，
	// 文字元素与容器原样保留，标签切换只走绘制过渡。
	static SSettingsAssetsCardMetadataCacheEntry *SyncAssetsCardMetadata(const SSettingsAssetsCardCacheKey &Key, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool Installed, bool DownloadFailed, bool LocalOnly)
	{
		SSettingsAssetsCardMetadataCacheEntry *pEntry = FindAssetsCardMetadata(Key);
		if(pEntry == nullptr)
			return nullptr;
		const char *pSafeTitle = pTitle != nullptr ? pTitle : "";
		const char *pSafeAuthor = pAuthor != nullptr && pAuthor[0] != '\0' ? pAuthor : "--";
		const char *pSafeStatus = pStatusLabel != nullptr ? pStatusLabel : "";
		if(pEntry->m_Title != pSafeTitle)
			pEntry->m_Title = pSafeTitle;
		if(pEntry->m_Author != pSafeAuthor)
			pEntry->m_Author = pSafeAuthor;
		if(pEntry->m_StatusLabel != pSafeStatus)
			pEntry->m_StatusLabel = pSafeStatus;
		pEntry->m_Installed = Installed;
		pEntry->m_DownloadFailed = DownloadFailed;
		pEntry->m_LocalOnly = LocalOnly;
		return pEntry;
	}

	static void TrimAssetsCardMetadataCacheForInsert(const SSettingsAssetsCardCacheKey &Key)
	{
		if(gs_SettingsAssetsCardMetadataCache.size() < QM_ASSET_METADATA_CACHE_CAPACITY)
			return;
		if(gs_SettingsAssetsCardMetadataCache.contains(Key))
			return;
		gs_SettingsAssetsCardMetadataCache.erase(gs_SettingsAssetsCardMetadataCache.begin());
		++gs_SettingsAssetsCardMetadataCacheEvictions;
	}

	static SSettingsAssetsCardMetadataCacheEntry *HydrateAssetsCardMetadata(const SSettingsAssetsCardCacheKey &Key, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool Installed, bool DownloadFailed, bool LocalOnly)
	{
		TrimAssetsCardMetadataCacheForInsert(Key);
		SSettingsAssetsCardMetadataCacheEntry &Entry = gs_SettingsAssetsCardMetadataCache[Key];
		Entry.m_Title = pTitle != nullptr ? pTitle : "";
		Entry.m_Author = pAuthor != nullptr && pAuthor[0] != '\0' ? pAuthor : "--";
		Entry.m_StatusLabel = pStatusLabel != nullptr ? pStatusLabel : "";
		Entry.m_Installed = Installed;
		Entry.m_DownloadFailed = DownloadFailed;
		Entry.m_LocalOnly = LocalOnly;
		Entry.m_Ready = true;
		return &Entry;
	}

	static SSettingsAssetsCardMetadataCacheEntry *HydrateAssetsCardMetadataTimed(const SSettingsAssetsCardCacheKey &Key, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool Installed, bool DownloadFailed, bool LocalOnly, SResourcePreviewTelemetry &ResourcePreviewTelemetry)
	{
		CPerfTimer HydrateTimer;
		SSettingsAssetsCardMetadataCacheEntry *pEntry = HydrateAssetsCardMetadata(Key, pTitle, pAuthor, pStatusLabel, Installed, DownloadFailed, LocalOnly);
		ResourcePreviewTelemetry.m_MetadataHydrateMs += HydrateTimer.ElapsedMs();
		return pEntry;
	}

	static void QueueAssetsCardMetadataHydration(const SSettingsAssetsCardCacheKey &Key, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool Installed, bool DownloadFailed, bool LocalOnly)
	{
		if(FindAssetsCardMetadata(Key) != nullptr)
			return;
		if(gs_SettingsAssetsCardMetadataRequestKeys.contains(Key))
			return;
		SSettingsAssetsCardMetadataRequest Request;
		Request.m_Key = Key;
		Request.m_Title = pTitle != nullptr ? pTitle : "";
		Request.m_Author = pAuthor != nullptr && pAuthor[0] != '\0' ? pAuthor : "--";
		Request.m_StatusLabel = pStatusLabel != nullptr ? pStatusLabel : "";
		Request.m_Installed = Installed;
		Request.m_DownloadFailed = DownloadFailed;
		Request.m_LocalOnly = LocalOnly;
		gs_SettingsAssetsCardMetadataRequestKeys.insert(Request.m_Key);
		gs_SettingsAssetsCardMetadataRequests.push_back(std::move(Request));
	}

	static void RequestAssetsCardMetadataHydration(const SSettingsAssetsCardCacheKey &Key, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool Installed, bool DownloadFailed, bool LocalOnly, SSettingsAssetsCardHydrationScheduler &CardHydrationScheduler, CSettingsResourcePreviewScheduler &PreviewPipelineScheduler, SResourcePreviewTelemetry &ResourcePreviewTelemetry, bool CombinedVisible)
	{
		(void)CardHydrationScheduler;
		(void)PreviewPipelineScheduler;
		(void)ResourcePreviewTelemetry;
		(void)CombinedVisible;
		if(FindAssetsCardMetadata(Key) != nullptr)
			return;
		QueueAssetsCardMetadataHydration(Key, pTitle, pAuthor, pStatusLabel, Installed, DownloadFailed, LocalOnly);
	}

	static int DrainAssetsCardMetadataHydrationRequests(int MetadataLayoutTokens, SResourcePreviewTelemetry &ResourcePreviewTelemetry)
	{
		int Hydrated = 0;
		while(MetadataLayoutTokens > 0 && !gs_SettingsAssetsCardMetadataRequests.empty())
		{
			SSettingsAssetsCardMetadataRequest Request = std::move(gs_SettingsAssetsCardMetadataRequests.front());
			gs_SettingsAssetsCardMetadataRequests.pop_front();
			gs_SettingsAssetsCardMetadataRequestKeys.erase(Request.m_Key);
			if(FindAssetsCardMetadata(Request.m_Key) != nullptr)
				continue;
			HydrateAssetsCardMetadataTimed(Request.m_Key, Request.m_Title.c_str(), Request.m_Author.c_str(), Request.m_StatusLabel.c_str(), Request.m_Installed, Request.m_DownloadFailed, Request.m_LocalOnly, ResourcePreviewTelemetry);
			--MetadataLayoutTokens;
			++Hydrated;
		}
		return Hydrated;
	}

	// Render=false 为预热通道：只创建元素并排队异步文本容器构建，不绘制任何
	// 内容。滚动/壳帧期主绘制走 Fallback 直绘，预热让切换回 streamed 渲染时
	// 容器已就绪，消除"加载完成/滚动结束瞬间文本区域空帧闪烁"。
	static void RenderAssetsCardMetadataCached(const SSettingsAssetsCardShell &Shell, SSettingsAssetsCardMetadataCacheEntry *pMetadata, SAssetsCardVisualState &CardState, const char *pCardKey, const std::function<void(const SSettingsAssetsCardShell &, SSettingsAssetsCardMetadataCacheEntry &, SAssetsCardVisualState &, const char *, bool)> &RenderMetadata, bool Render)
	{
		if(pMetadata != nullptr)
			RenderMetadata(Shell, *pMetadata, CardState, pCardKey, Render);
	}

	// 卡片元数据字号不再写死：标题取页面大标题档（比正文大一档）、副标题（作者）
	// 与状态标签取页面小字，由 RenderSettingsCustom 里算好的 ContentMetrics 传进来
	// （6/7px 低于小字下限，窄视口还会更小）。标题与副标题的字号差是这张卡的
	// 唯一层级手段，两档必须来自 ui_token::font，不要在这里写放大系数。
	constexpr float AssetsCardStatusTagMinWidth = 24.0f;
	// 状态徽章已统一走 ui_tag（固定内边距 6、固定高 16），这两个常量只当宽度下限用。
	constexpr ColorRGBA AssetsCardStatusReadyColor = ColorRGBA(0.18f, 0.62f, 0.32f, 0.88f);
	constexpr ColorRGBA AssetsCardStatusNetworkColor = ColorRGBA(0.35f, 0.45f, 0.56f, 0.86f);
	constexpr ColorRGBA AssetsPreviewBackdropColor = ui_token::assets_card::PREVIEW_BACKDROP;

	// 资源贴图大图预览：整屏透明弹层只负责阻断底层输入/滚动与绘制，
	// 图像与遮罩、底部信息条全部在此回调内按同一进度自绘。
	struct SAssetsPreviewOverlayState
	{
		bool m_Open = false;
		bool m_Closing = false;
		bool m_PopupSubmitted = false;
		uint64_t m_OpenedFrame = 0;
		CUIRect m_OriginRect{};
		IGraphics::CTextureHandle m_Texture;
		float m_ContentWidth = 1.0f;
		float m_ContentHeight = 1.0f;
		bool m_DrawEntityTileArtifact = false;
		std::string m_Title;
		std::string m_Author;
		std::string m_Status;
		CButtonContainer m_CloseButton;
		CUi *m_pUi = nullptr;

		void Reset()
		{
			m_Open = false;
			m_Closing = false;
			m_PopupSubmitted = false;
			m_OpenedFrame = 0;
			m_OriginRect = CUIRect{};
			m_Texture.Invalidate();
			m_ContentWidth = 1.0f;
			m_ContentHeight = 1.0f;
			m_DrawEntityTileArtifact = false;
			m_Title.clear();
			m_Author.clear();
			m_Status.clear();
			m_pUi = nullptr;
		}
	};

	// 实体层卡片的程序化瓦片场景：卡片与全屏预览共用同一份 7×7 布局，
	// 按目标矩形等比居中绘制，不再把瓦片图集当整张贴图拉伸。
	static void DrawAssetsEntityTileArtifactQuads(IGraphics *pGraphics, const CUIRect &ArtifactRect, const IGraphics::CTextureHandle &Texture, float Alpha)
	{
		static constexpr int COLS = 7;
		static constexpr int ROWS = 7;
		static constexpr unsigned char aTilePreviewLayout[ROWS][COLS] = {
			{TILE_SOLID, TILE_SOLID, TILE_SOLID, TILE_SOLID, TILE_SOLID, TILE_SOLID, TILE_SOLID},
			{TILE_SOLID, 0, 0, 0, 0, 0, TILE_NOHOOK},
			{TILE_SOLID, TILE_FREEZE, 0, 0, 0, 0, TILE_NOHOOK},
			{TILE_SOLID, 0, TILE_DEATH, 0, TILE_UNFREEZE, 0, TILE_NOHOOK},
			{TILE_SOLID, 0, 0, 0, 0, TILE_DFREEZE, TILE_NOHOOK},
			{TILE_SOLID, 0, 0, 0, 0, 0, TILE_NOHOOK},
			{TILE_NOHOOK, TILE_NOHOOK, TILE_NOHOOK, TILE_NOHOOK, TILE_NOHOOK, TILE_NOHOOK, TILE_NOHOOK},
		};
		if(pGraphics == nullptr || !Texture.IsValid() || ArtifactRect.w <= 0.0f || ArtifactRect.h <= 0.0f || Alpha <= 0.0f)
			return;

		const float TileSize = ComputeEntityPreviewTileSize(ArtifactRect.w, ArtifactRect.h, COLS, ROWS);
		const float OffX = ArtifactRect.x + (ArtifactRect.w - COLS * TileSize) * 0.5f;
		const float OffY = ArtifactRect.y + (ArtifactRect.h - ROWS * TileSize) * 0.5f;
		constexpr float TileInset = 1.5f / 1024.0f;
		constexpr float TileScale = 1.0f / 16.0f;

		pGraphics->WrapClamp();
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, std::clamp(Alpha, 0.0f, 1.0f));
		for(int Row = 0; Row < ROWS; Row++)
		{
			for(int Column = 0; Column < COLS; Column++)
			{
				const unsigned char Tile = aTilePreviewLayout[Row][Column];
				if(Tile == 0)
					continue;
				const int Tx = Tile % 16;
				const int Ty = Tile / 16;
				const float U0 = Tx * TileScale + TileInset;
				const float V0 = Ty * TileScale + TileInset;
				const float U1 = U0 + TileScale - TileInset * 2;
				const float V1 = V0 + TileScale - TileInset * 2;
				pGraphics->QuadsSetSubset(U0, V0, U1, V1);
				IGraphics::CQuadItem QuadItem(OffX + Column * TileSize, OffY + Row * TileSize, TileSize, TileSize);
				pGraphics->QuadsDrawTL(&QuadItem, 1);
			}
		}
		pGraphics->QuadsEnd();
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
		pGraphics->TextureClear();
		pGraphics->WrapNormal();
	}

	static SAssetsPreviewOverlayState s_AssetsPreviewOverlay;
	static SPopupMenuId s_AssetsPreviewOverlayPopupId;

	static uint64_t AssetsPreviewOverlayAnimKey()
	{
		static const uint64_t Key = BuildUiAnimNodeKey(0x4153534554505256ULL, 1);
		return Key;
	}

	static CUi::EPopupMenuFunctionResult RenderAssetsPreviewOverlayPopup(void *pContext, CUIRect View, bool Active)
	{
		(void)View;
		SAssetsPreviewOverlayState *pState = static_cast<SAssetsPreviewOverlayState *>(pContext);
		if(pState == nullptr || !pState->m_Open || pState->m_pUi == nullptr)
			return CUi::POPUP_CLOSE_CURRENT;
		CUi *pUi = pState->m_pUi;
		if(!pState->m_Texture.IsValid())
		{
			pState->Reset();
			return CUi::POPUP_CLOSE_CURRENT;
		}

		float Progress = pState->m_Closing ? 0.0f : 1.0f;
		bool AnimationSettled = true;
		if(CUiV2AnimationRuntime *pAnim = pUi->QmAnimationRuntime())
		{
			Progress = ResolveUiAnimValue(*pAnim, AssetsPreviewOverlayAnimKey(), EUiAnimProperty::ALPHA, pState->m_Closing ? 0.0f : 1.0f,
				ui_token::motion::MODAL_IN.m_DurationSec, ui_token::motion::MODAL_IN.m_Easing);
			AnimationSettled = !pAnim->HasActiveAnimation(AssetsPreviewOverlayAnimKey(), EUiAnimProperty::ALPHA);
		}
		Progress = std::clamp(Progress, 0.0f, 1.0f);
		if(pState->m_Closing && (Progress <= 0.002f || (AnimationSettled && Progress <= 0.02f)))
		{
			pState->Reset();
			return CUi::POPUP_CLOSE_CURRENT;
		}

		const bool Interactive = Active && !pUi->RenderOnly();
		const CUIRect ScreenRect = *pUi->Screen();
		const CUIRect TargetRect = AssetsPreviewTargetImageRect(ScreenRect, pState->m_ContentWidth, pState->m_ContentHeight);
		const CUIRect CurrentRect = AssetsPreviewInterpolateRect(pState->m_OriginRect, TargetRect, Progress);
		const float CurrentRadius = AssetsPreviewInterpolateRadius(pState->m_OriginRect, TargetRect, Progress, ui_token::radius::CARD);

		// 外部遮罩：只压暗，不改变底层布局；底层命中与滚动由透明弹层阻断。
		ScreenRect.Draw(AssetsPreviewBackdropColor.WithAlpha(AssetsPreviewBackdropColor.a * Progress), IGraphics::CORNER_NONE, 0.0f);

		if(CurrentRect.w > 0.5f && CurrentRect.h > 0.5f)
		{
			const float ImageAlpha = std::clamp(Progress * 3.0f, 0.0f, 1.0f);
			const ColorRGBA Border = ui_token::assets_card::PREVIEW_BORDER.WithAlpha(ui_token::assets_card::PREVIEW_BORDER_ALPHA * Progress);
			if(pState->m_DrawEntityTileArtifact)
			{
				// 实体层材质预览的是瓦片拼出的游戏场景，不是原始图集：
				// 铺深色圆角底板，再在内缩区域按 7×7 居中画场景，四角不露方边。
				DrawRoundedSurface(pUi, CurrentRect, ui_token::color::SURFACE_ELEVATED.WithMultipliedAlpha(Progress), Border, CurrentRadius, 1.0f);
				CUIRect ArtifactRect = CurrentRect;
				const float CornerGuard = std::min(CurrentRadius * 0.35f, std::min(CurrentRect.w, CurrentRect.h) * 0.18f);
				ArtifactRect.x += CornerGuard;
				ArtifactRect.y += CornerGuard;
				ArtifactRect.w = std::max(0.0f, ArtifactRect.w - 2.0f * CornerGuard);
				ArtifactRect.h = std::max(0.0f, ArtifactRect.h - 2.0f * CornerGuard);
				DrawAssetsEntityTileArtifactQuads(pUi->Graphics(), ArtifactRect, pState->m_Texture, ImageAlpha);
			}
			else
			{
				SRoundedImageParams Image;
				Image.m_Texture = pState->m_Texture;
				// SDF 圆角图片的 UV = 卡片局部像素 × Scale + Offset；整图铺满必须按当前矩形反算。
				Image.m_UVScale = AssetsPreviewImageUVScale(CurrentRect);
				Image.m_Alpha = ImageAlpha;
				pUi->Graphics()->WrapClamp();
				const bool RoundedImage = DrawRoundedImage(pUi, CurrentRect, Image, Border, CurrentRadius, 1.0f);
				pUi->Graphics()->WrapNormal();
				if(!RoundedImage)
				{
					// 旧后端能力回退：方角图片 + 单独描边。
					pUi->Graphics()->BlendNormal();
					pUi->Graphics()->TextureSet(pState->m_Texture);
					pUi->Graphics()->QuadsBegin();
					pUi->Graphics()->SetColor(1.0f, 1.0f, 1.0f, Image.m_Alpha);
					pUi->Graphics()->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
					IGraphics::CQuadItem Quad(CurrentRect.x, CurrentRect.y, CurrentRect.w, CurrentRect.h);
					pUi->Graphics()->QuadsDrawTL(&Quad, 1);
					pUi->Graphics()->QuadsEnd();
					pUi->Graphics()->TextureClear();
					if(Border.a > 0.0f)
						DrawRoundedSurface(pUi, CurrentRect, ColorRGBA(), Border, CurrentRadius, 1.0f);
				}
			}
		}

		const float Reveal = AssetsPreviewInfoReveal(Progress);
		if(Reveal > 0.001f)
		{
			CUiScopedControlAlphaScale ContentAlpha(pUi, Reveal);
			const float CloseSize = ui_token::assets_card::PREVIEW_CLOSE_SIZE;
			const CUIRect CloseRect{ScreenRect.x + ScreenRect.w - ui_token::spacing::LG - CloseSize, ScreenRect.y + ui_token::spacing::LG, CloseSize, CloseSize};
			const int CloseClicked = pUi->DoButton_QmIcon(&pState->m_CloseButton, EQmIcon::CLOSE, FONT_ICON_XMARK, 0, &CloseRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, true);
			if(Interactive && CloseClicked && !pState->m_Closing)
				pState->m_Closing = true;

			const char *pTitle = pState->m_Title.empty() ? "--" : pState->m_Title.c_str();
			char aSubtitle[512];
			const char *pAuthor = pState->m_Author.empty() ? "--" : pState->m_Author.c_str();
			if(!pState->m_Status.empty())
				str_format(aSubtitle, sizeof(aSubtitle), "%s · %s", pAuthor, pState->m_Status.c_str());
			else
				str_copy(aSubtitle, pAuthor, sizeof(aSubtitle));
			const char *pHint = Localize("Click outside or press Esc to close");
			ITextRender *pTextRender = pUi->TextRender();
			const float TitleWidth = pTextRender->TextWidth(ui_token::font::HEADLINE, pTitle);
			const float SubtitleWidth = pTextRender->TextWidth(ui_token::font::SMALL, aSubtitle);
			const float HintWidth = pTextRender->TextWidth(ui_token::font::TIP, pHint);
			const float MaxInfoWidth = std::max(260.0f, ScreenRect.w - 2.0f * ui_token::spacing::LG);
			const float LeftWidth = std::max(TitleWidth, SubtitleWidth);
			const float DesiredWidth = LeftWidth + HintWidth + ui_token::spacing::LG * 2.0f + ui_token::spacing::MD + ui_token::spacing::MD * 2.0f;
			const float InfoWidth = std::min(MaxInfoWidth, std::max(ui_token::assets_card::PREVIEW_INFO_MIN_WIDTH, DesiredWidth));
			const float InfoHeight = ui_token::assets_card::PREVIEW_INFO_HEIGHT;
			const float BottomMargin = std::max(ui_token::spacing::MD, ScreenRect.h * 0.035f);
			CUIRect InfoRect{
				ScreenRect.x + (ScreenRect.w - InfoWidth) * 0.5f,
				ScreenRect.y + ScreenRect.h - BottomMargin - InfoHeight + (1.0f - Reveal) * ui_token::assets_card::PREVIEW_INFO_RISE,
				InfoWidth,
				InfoHeight};
			const ColorRGBA InfoFill = pUi->ScaleControlAlpha(ui_token::color::SURFACE_ELEVATED);
			const ColorRGBA InfoBorder = pUi->ScaleControlAlpha(ui_token::color::BORDER_SUBTLE);
			DrawRoundedSurface(pUi, InfoRect, InfoFill, InfoBorder, ui_token::radius::CARD);
			CUIRect Content = InfoRect;
			Content.x += ui_token::spacing::MD;
			Content.y += ui_token::spacing::SM;
			Content.w = std::max(0.0f, Content.w - 2.0f * ui_token::spacing::MD);
			Content.h = std::max(0.0f, Content.h - 2.0f * ui_token::spacing::SM);
			CUIRect HintRect = Content;
			const float ReservedHint = std::min(HintWidth, std::max(0.0f, Content.w * 0.48f));
			HintRect.x += HintRect.w - ReservedHint;
			HintRect.w = ReservedHint;
			CUIRect LeftRect = Content;
			LeftRect.w = std::max(0.0f, Content.w - ReservedHint - ui_token::spacing::MD);
			CUIRect TitleRect = LeftRect;
			TitleRect.HSplitTop(std::min(LeftRect.h, 20.0f), &TitleRect, &LeftRect);
			const ColorRGBA PreviousTextColor = pTextRender->GetTextColor();
			SLabelProperties TitleProps;
			TitleProps.m_MaxWidth = static_cast<int>(TitleRect.w);
			TitleProps.m_DisallowNewline = true;
			TitleProps.m_EllipsisAtEnd = true;
			pTextRender->TextColor(ui_token::color::TEXT_PRIMARY);
			pUi->DoLabel(&TitleRect, pTitle, ui_token::font::HEADLINE, TEXTALIGN_ML, TitleProps);
			SLabelProperties SubtitleProps;
			SubtitleProps.m_MaxWidth = static_cast<int>(LeftRect.w);
			SubtitleProps.m_DisallowNewline = true;
			SubtitleProps.m_EllipsisAtEnd = true;
			pTextRender->TextColor(ui_token::color::TEXT_SUBTITLE);
			pUi->DoLabel(&LeftRect, aSubtitle, ui_token::font::SMALL, TEXTALIGN_ML, SubtitleProps);
			SLabelProperties HintProps;
			HintProps.m_MaxWidth = static_cast<int>(HintRect.w);
			HintProps.m_DisallowNewline = true;
			HintProps.m_EllipsisAtEnd = true;
			pTextRender->TextColor(ui_token::color::TEXT_TIP);
			pUi->DoLabel(&HintRect, pHint, ui_token::font::TIP, TEXTALIGN_MR, HintProps);
			pTextRender->TextColor(PreviousTextColor);
		}

		if(Interactive)
		{
			if(pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE) && !pState->m_Closing)
				pState->m_Closing = true;
			// 点外部遮罩关闭；打开当帧忽略同一次鼠标按下的残留事件。
			const bool OpeningFrame = pUi->PopupSourceFrame() == pState->m_OpenedFrame;
			if(!OpeningFrame && !pState->m_Closing && pUi->MouseButtonClicked(0))
			{
				const vec2 Mouse = pUi->MousePos();
				if(!CurrentRect.Inside(Mouse))
					pState->m_Closing = true;
			}
		}

		return CUi::POPUP_KEEP_OPEN;
	}

	static void RenderAssetsCardMetadataFallback(CUi *pUi, const SSettingsAssetsCardShell &Shell, const char *pTitle, const char *pAuthor, const char *pStatusLabel, bool StatusReady, bool ShowAuthorRow, float TitleFontSize, float AuthorFontSize, float StatusTagFontSize)
	{
		(void)StatusTagFontSize; // 标签字号由 ui_tag 固定，调用点不再传档位。
		if(pUi == nullptr)
			return;
		const char *pSafeTitle = pTitle != nullptr && pTitle[0] != '\0' ? pTitle : "--";
		SLabelProperties TitleProps;
		TitleProps.m_MaxWidth = static_cast<int>(Shell.m_TitleRect.w);
		TitleProps.m_StopAtEnd = true;
		TitleProps.m_EllipsisAtEnd = true;
		pUi->DoLabel(&Shell.m_TitleRect, pSafeTitle, TitleFontSize, TEXTALIGN_ML, TitleProps);
		if(ShowAuthorRow)
		{
			SLabelProperties AuthorProps;
			AuthorProps.m_MaxWidth = static_cast<int>(Shell.m_AuthorRect.w);
			// 作者行是元数据小字：不按可用宽度缩字号（状态标签宽窄变化会让同一行
			// 字号逐卡不同、切换时忽大忽小），放不下就省略号截断。
			AuthorProps.m_MinimumFontSize = AuthorFontSize;
			AuthorProps.m_StopAtEnd = true;
			AuthorProps.m_EllipsisAtEnd = true;
			// 副标题比标题暗一档：标题是资源名（这张卡的主信息），作者只是来源说明。
			const ColorRGBA PrimaryColor = pUi->TextRender()->GetTextColor();
			pUi->TextRender()->TextColor(pUi->ScaleControlAlpha(ui_token::color::TEXT_SUBTITLE));
			pUi->DoLabel(&Shell.m_AuthorRect, pAuthor != nullptr && pAuthor[0] != '\0' ? pAuthor : "--", AuthorFontSize, TEXTALIGN_ML, AuthorProps);
			pUi->TextRender()->TextColor(PrimaryColor);
		}
		if(Shell.m_HasStatusTag && pStatusLabel != nullptr && pStatusLabel[0] != '\0')
		{
			// 状态词统一走标签组件：胶囊高度/内边距/字号全局一致，颜色只取语义色。
			ui_tag::DrawInRect(pUi, Shell.m_StatusTagRect, pStatusLabel, ui_tag::EColorMode::FIXED,
				StatusReady ? AssetsCardStatusReadyColor : AssetsCardStatusNetworkColor);
		}
	}

	constexpr int AssetsTabSwitchCooldownFrames = 8;

	static SSettingsAssetsCardHydrationScheduler BeginAssetsCardHydrationFrame(bool AssetsTabSwitchFirstFrame, bool AssetsTabSwitchCooldownActive, int VisibleCardCount, int MetadataLayoutTokens, int PreviewArtifactTokens)
	{
		SSettingsAssetsCardHydrationScheduler Scheduler;
		Scheduler.m_TabSwitchShellOnlyFrame = AssetsTabSwitchFirstFrame;
		if(AssetsTabSwitchFirstFrame)
		{
			Scheduler.m_MetadataBudget = std::max(1, std::min(VisibleCardCount, MetadataLayoutTokens));
			Scheduler.m_PreviewBudget = 0;
			return Scheduler;
		}
		Scheduler.m_MetadataBudget = std::max(0, std::min(VisibleCardCount, MetadataLayoutTokens));
		Scheduler.m_PreviewBudget = AssetsTabSwitchCooldownActive ? 0 : std::max(0, std::min(VisibleCardCount, PreviewArtifactTokens));
		return Scheduler;
	}

	static bool AssetsCardShellShowsAuthorRow(int Tab, bool WorkshopCard, bool IsDirectory)
	{
		(void)WorkshopCard;
		if(IsDirectory)
			return false;
		return Tab != ASSETS_TAB_ENTITY_BG;
	}

	static CUIRect AssetsCardListAreaWithStableScrollbar(CUIRect ListArea, float ReserveWidth)
	{
		if(ListArea.w > ReserveWidth)
			ListArea.w -= ReserveWidth;
		return ListArea;
	}

	static void InvalidateAssetsResourcePreviewScope(int Tab, IGraphics *pGraphics, std::optional<bool> Workshop = std::nullopt, const char *pId = nullptr, bool ResetReveal = true)
	{
		if(Tab < ASSETS_TAB_ENTITIES || Tab >= NUMBER_OF_ASSETS_TABS)
			return;
		// 下载/删除引起的本地失效不重置共享图文的出场时间戳：卡片要连续
		// 从商店/本地身份接续，不能重播一次淡入。
		if(ResetReveal)
			ResetAssetsCardPreviewReveals(Tab, Workshop, pId);
		char aType[64];
		str_format(aType, sizeof(aType), "assets:%s", AssetsSettingsTabName(Tab));
		uint64_t *pGenerations = &gs_aAssetsPreviewGenerations[Tab * 2 + (Workshop.value_or(false) ? 1 : 0)];
		const size_t GenerationCount = pId != nullptr ? 0 : Workshop.has_value() ? 1 :
											   2;
		InvalidateSettingsResourcePreviews(gs_SettingsAssetsResourcePreviewCache, gs_SettingsAssetsResourcePreviewUploadScheduler,
			m_vEntityBgPreviewJobs, pGraphics, {aType, pId, Workshop}, pGenerations, GenerationCount);
		if(Tab == ASSETS_TAB_ENTITY_BG)
			InvalidateEntityBgMapPreviewJobs({aType, pId, Workshop}, pGraphics);
	}

	static SResourcePreviewKey BuildAssetsResourcePreviewKey(const char *pAssetId, int Tab, bool Workshop, float UiScale, float CardWidth)
	{
		SResourcePreviewKey Key;
		Key.m_Type = "assets";
		Key.m_Id = pAssetId != nullptr ? pAssetId : "";
		Key.m_Workshop = Workshop;
		Key.m_LocaleHash = AssetsCardLocaleHash();
		Key.m_UiScale = AssetsUiScaleBucket(UiScale);
		Key.m_CardWidth = AssetsCardWidthBucket(CardWidth);
		if(Tab >= ASSETS_TAB_ENTITIES && Tab < NUMBER_OF_ASSETS_TABS)
			Key.m_ResourceGeneration = gs_aAssetsPreviewGenerations[Tab * 2 + (Workshop ? 1 : 0)];
		Key.m_Type += ":";
		Key.m_Type += AssetsSettingsTabName(Tab);
		return Key;
	}

	static bool EntityBgPreviewStartBlocked(const SResourcePreviewKey &Key, CGameClient *pGameClient, const SResourcePreviewState *pState)
	{
		const auto RetryIt = gs_vEntityBgMapPreviewRetryAt.find(Key);
		const bool HasRetry = RetryIt != gs_vEntityBgMapPreviewRetryAt.end();
		if(HasRetry && pGameClient != nullptr && pGameClient->Client() != nullptr &&
			pGameClient->Client()->GlobalTime() < RetryIt->second)
			return true;
		// 没有重试时间的失败是源文件缺失/损坏的终态，等列表刷新重新代际；
		// 有重试时间的渲染失败在冷却结束后继续尝试。
		return pState != nullptr && pState->m_Failed && !HasRetry;
	}

	static bool ResolveEntityBgPreviewArtifactSource(IStorage *pStorage, const char *pAssetName, std::string &Path)
	{
		Path.clear();
		if(pStorage == nullptr || pAssetName == nullptr || pAssetName[0] == '\0')
			return false;

		// 无扩展名与显式 .map 的实体背景按游戏内规则优先解析地图文件；
		// 只有不存在地图时才回退到同名图片。
		const char *pExtension = FindBackgroundFileExtension(pAssetName);
		if(pExtension == nullptr || str_comp_nocase(pExtension, ".map") == 0)
		{
			char aMapPath[IO_MAX_PATH_LENGTH];
			ResolveEntityBgLocalMapPath(pStorage, pAssetName, IStorage::TYPE_ALL, aMapPath, sizeof(aMapPath));
			if(aMapPath[0] != '\0')
			{
				if(QmPreviewMapFileHasDataHeader(pStorage, aMapPath, QM_ENTITY_BG_PREVIEW_MAX_MAP_BYTES))
				{
					Path = aMapPath;
					return true;
				}
				// maps/<名>.map 可能是下载失败留下的 404 页面；按客户端加载
				// 顺序继续找 maps 子目录和 downloadedmaps 里的有效哈希地图。
				char aResolved[IO_MAX_PATH_LENGTH];
				if(ResolveLocalPreviewMapPath(pStorage, aMapPath, pAssetName, aResolved, sizeof(aResolved), QM_ENTITY_BG_PREVIEW_MAX_MAP_BYTES))
				{
					Path = aResolved;
					return true;
				}
			}
		}

		std::vector<std::string> vPossiblePaths;
		CollectEntityBgPreviewPaths(pStorage, pAssetName, vPossiblePaths);
		for(const std::string &Candidate : vPossiblePaths)
		{
			if(!pStorage->FileExists(Candidate.c_str(), IStorage::TYPE_ALL))
				continue;
			if(str_endswith_nocase(Candidate.c_str(), ".map") && !QmPreviewMapFileHasDataHeader(pStorage, Candidate.c_str(), QM_ENTITY_BG_PREVIEW_MAX_MAP_BYTES))
				continue;
			Path = Candidate;
			return true;
		}
		return false;
	}

	static bool StartAssetsEntityBgPreviewArtifactJob(const SResourcePreviewKey &PreviewKey, const CMenus::SCustomEntityBg &Item,
		IStorage *pStorage, int TargetTextureSize, IEngine *pEngine, CGameClient *pGameClient, CUi *pUi,
		SResourcePreviewTelemetry &ResourcePreviewTelemetry)
	{
		if(Item.m_IsDirectory || pEngine == nullptr || pGameClient == nullptr)
			return false;

		std::string SourcePath;
		if(!ResolveEntityBgPreviewArtifactSource(pStorage, Item.m_aName, SourcePath))
		{
			// 条目可能来自已删除/移走的文件；明确发布失败态，卡片显示
			// “预览不可用”而不是永远停在加载中。列表刷新会重新代际失效。
			try
			{
				SResourcePreviewState &State = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
				State.m_PreviewJobPending = false;
				State.m_Failed = true;
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
			return false;
		}

		const bool IsMapFile = str_endswith_nocase(SourcePath.c_str(), ".map");
		// 图片预览的旧状态仍作为“别再重试坏图”的保护；地图条目则交给
		// 专用渲染任务，不能让传统解码留下的 FAILED 永久挡住 .map。
		if(!IsMapFile && Item.m_PreviewState == CMenus::SCustomItem::PREVIEW_STATE_FAILED)
			return false;
		if(!IsMapFile)
		{
			try
			{
				SResourcePreviewState &ImagePreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
				ImagePreviewState.m_EntityBgMapPreview = false;
				// 绘制侧借用商店缩略图时也会把 m_TextureReady 置真，但管线纹理并不存在；
				// 不清掉这个伪就绪，TryStartSettingsResourcePreviewJob 会永远拒绝启动解码。
				if(ImagePreviewState.m_TextureReady && !ImagePreviewState.m_Texture.IsValid())
					ImagePreviewState.m_TextureReady = false;
			}
			catch(const std::bad_alloc &)
			{
				return false;
			}
			catch(const std::length_error &)
			{
				return false;
			}
			const bool Started = TryStartSettingsResourcePreviewJob(gs_SettingsAssetsResourcePreviewCache, m_vEntityBgPreviewJobs, PreviewKey, *pEngine,
				[&]() -> std::shared_ptr<CSettingsResourcePreviewJob> {
					return CSettingsResourcePreviewJob::FromPath(PreviewKey.m_Id, std::move(SourcePath), pStorage, IStorage::TYPE_ALL, TargetTextureSize);
				});
			if(Started)
				++ResourcePreviewTelemetry.m_PreviewJobsStarted;
			return Started;
		}

		try
		{
			SResourcePreviewState &MapPreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
			MapPreviewState.m_EntityBgMapPreview = true;
			// 卡片绘制的商店缩略图借用不写入管线纹理；清掉这种伪就绪，
			// 让缓存图片解码和地图渲染都能继续推进。
			if(MapPreviewState.m_TextureReady && !MapPreviewState.m_Texture.IsValid())
				MapPreviewState.m_TextureReady = false;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}

		// 上次地图渲染失败后的冷却期内不再做时间戳/哈希探测；缓存图片
		// 也会在冷却结束后优先走解码路径。
		const double Now = pGameClient->Client()->GlobalTime();
		const auto RetryIt = gs_vEntityBgMapPreviewRetryAt.find(PreviewKey);
		if(RetryIt != gs_vEntityBgMapPreviewRetryAt.end() && Now < RetryIt->second)
			return false;

		// 任务在途或已经出图时不再探测时间戳/缓存文件；这两项都是每帧可见卡片
		// 都会命中的热路径。
		if(gs_vEntityBgMapPreviewJobs.contains(PreviewKey))
			return false;
		if(const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey))
		{
			if((pPipelineState->m_TextureReady && pPipelineState->m_Texture.IsValid()) ||
				pPipelineState->m_PreviewJobPending || pPipelineState->m_UploadPending)
				return false;
		}

		char aCachePath[IO_MAX_PATH_LENGTH];
		std::string CachePath;
		if(QmBuildEntityBgPreviewCachePath(pStorage, SourcePath.c_str(), aCachePath, sizeof(aCachePath)))
			CachePath = aCachePath;

		// 已经生成过：走普通图片解码，后续完全不再加载/渲染地图。
		const auto CachedPath = gs_vEntityBgCachedPreviewPaths.find(PreviewKey);
		const bool RejectedCacheFile = CachedPath != gs_vEntityBgCachedPreviewPaths.end() && CachedPath->second == CachePath;
		if(!CachePath.empty() && !RejectedCacheFile && pStorage->FileExists(CachePath.c_str(), IStorage::TYPE_SAVE))
		{
			try
			{
				const auto PathIt = gs_vEntityBgCachedPreviewPaths.insert_or_assign(PreviewKey, CachePath).first;
				const bool Started = TryStartSettingsResourcePreviewJob(gs_SettingsAssetsResourcePreviewCache, m_vEntityBgPreviewJobs, PreviewKey, *pEngine,
					[&]() -> std::shared_ptr<CSettingsResourcePreviewJob> {
						return CSettingsResourcePreviewJob::FromPath(PreviewKey.m_Id, CachePath, pStorage, IStorage::TYPE_SAVE, TargetTextureSize);
					});
				if(Started)
					++ResourcePreviewTelemetry.m_PreviewJobsStarted;
				else
					gs_vEntityBgCachedPreviewPaths.erase(PathIt);
				return Started;
			}
			catch(const std::bad_alloc &)
			{
			}
			catch(const std::length_error &)
			{
			}
		}

		// 地图渲染持有地图、图层 GPU 缓冲和离屏目标；只允许少量并发，
		// 其余可见卡片等前一批完成后再进入。
		if(gs_vEntityBgMapPreviewJobs.size() >= 4)
			return false;

		SResourcePreviewState &PreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
		if((PreviewState.m_TextureReady && PreviewState.m_Texture.IsValid()) || PreviewState.m_PreviewJobPending || PreviewState.m_UploadPending)
			return false;

		try
		{
			auto pJob = std::make_shared<CQmEntityBgMapPreviewJob>(PreviewKey, SourcePath, std::move(CachePath), pStorage, pEngine, pGameClient->Graphics(), pGameClient, pUi);
			gs_vEntityBgMapPreviewJobs.emplace(PreviewKey, std::move(pJob));
			PreviewState.m_PreviewJobPending = true;
			PreviewState.m_Failed = false;
			++ResourcePreviewTelemetry.m_PreviewJobsStarted;
			return true;
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}
		return false;
	}

	static void ProcessAssetsResourcePreviewJobs(CGameClient *pGameClient, CUi *pUi, IStorage *pStorage, IGraphics *pGraphics,
		SResourcePreviewTelemetry &ResourcePreviewTelemetry, SResourcePreviewUploadBudget &UploadBudget)
	{
		static uint64_t s_Settings = QmEntityBgPreviewSettings();
		if(s_Settings != QmEntityBgPreviewSettings())
		{
			s_Settings = QmEntityBgPreviewSettings();
			InvalidateAssetsResourcePreviewScope(ASSETS_TAB_ENTITY_BG, pGraphics);
		}
		for(auto It = m_vEntityBgPreviewJobs.begin(); It != m_vEntityBgPreviewJobs.end();)
		{
			const std::shared_ptr<CSettingsResourcePreviewJob> &pJob = It->second;
			const uint64_t CurrentGeneration = gs_aAssetsPreviewGenerations[ASSETS_TAB_ENTITY_BG * 2 + (It->first.m_Workshop ? 1 : 0)];
			if(It->first.m_ResourceGeneration != CurrentGeneration)
			{
				if(pJob)
					pJob->CancelPublication();
				gs_vEntityBgCachedPreviewPaths.erase(It->first);
				It = m_vEntityBgPreviewJobs.erase(It);
				continue;
			}
			if(!pJob || !pJob->Completed())
			{
				++It;
				continue;
			}
			if(!TryPublishSettingsResourcePreviewJob(*pJob, It->first, gs_SettingsAssetsResourcePreviewCache, gs_SettingsAssetsResourcePreviewUploadScheduler, ResourcePreviewTelemetry, CurrentGeneration))
			{
				++It;
				continue;
			}

			const auto CachePathIt = gs_vEntityBgCachedPreviewPaths.find(It->first);
			if(CachePathIt != gs_vEntityBgCachedPreviewPaths.end())
			{
				SResourcePreviewState *pState = gs_SettingsAssetsResourcePreviewCache.Find(It->first);
				if(pState != nullptr && pState->m_Failed)
				{
					// 删除失败时保留路径，当前预览仍直接回落到地图渲染。
					if(pStorage != nullptr && pStorage->RemoveFile(CachePathIt->second.c_str(), IStorage::TYPE_SAVE))
						gs_vEntityBgCachedPreviewPaths.erase(CachePathIt);
					pState->m_Failed = false;
					gs_vEntityBgMapPreviewRetryAt.erase(It->first);
				}
				else
					gs_vEntityBgCachedPreviewPaths.erase(CachePathIt);
			}
			It = m_vEntityBgPreviewJobs.erase(It);
		}

		const double Now = pGameClient != nullptr && pGameClient->Client() != nullptr ? pGameClient->Client()->GlobalTime() : 0.0;
		for(auto It = gs_vEntityBgMapPreviewJobs.begin(); It != gs_vEntityBgMapPreviewJobs.end();)
		{
			const std::shared_ptr<CQmEntityBgMapPreviewJob> &pJob = It->second;
			const uint64_t CurrentGeneration = gs_aAssetsPreviewGenerations[ASSETS_TAB_ENTITY_BG * 2 + (It->first.m_Workshop ? 1 : 0)];
			if(It->first.m_ResourceGeneration != CurrentGeneration)
			{
				if(pJob)
					pJob->CancelPublication();
				if(SResourcePreviewState *pState = gs_SettingsAssetsResourcePreviewCache.Find(It->first))
					pState->m_PreviewJobPending = false;
				gs_vEntityBgCachedPreviewPaths.erase(It->first);
				gs_vEntityBgMapPreviewRetryAt.erase(It->first);
				It = gs_vEntityBgMapPreviewJobs.erase(It);
				continue;
			}
			if(!pJob)
			{
				if(SResourcePreviewState *pState = gs_SettingsAssetsResourcePreviewCache.Find(It->first))
					pState->m_PreviewJobPending = false;
				It = gs_vEntityBgMapPreviewJobs.erase(It);
				continue;
			}
			if(!pJob->Advance(gs_SettingsAssetsResourcePreviewCache, gs_SettingsAssetsResourcePreviewUploadScheduler, ResourcePreviewTelemetry))
			{
				++It;
				continue;
			}
			if(pJob->Failed())
			{
				try
				{
					gs_vEntityBgMapPreviewRetryAt[It->first] = Now + 2.0;
				}
				catch(const std::bad_alloc &)
				{
				}
				catch(const std::length_error &)
				{
				}
			}
			It = gs_vEntityBgMapPreviewJobs.erase(It);
		}

		gs_SettingsAssetsResourcePreviewUploadScheduler.Drain(UploadBudget, ResourcePreviewTelemetry, gs_SettingsAssetsResourcePreviewCache, pGraphics);
	}

}

void CMenus::ClearSettingsAssetsCardMetadataCache()
{
	gs_SettingsAssetsCardMetadataCache.clear();
	for(auto &States : gs_aSettingsAssetsCardVisualStates)
		States.clear();
	gs_SettingsAssetsCardMetadataRequests.clear();
	gs_SettingsAssetsCardMetadataRequestKeys.clear();
	gs_SettingsAssetsCardMetadataCacheHits = 0;
	gs_SettingsAssetsCardMetadataCacheMisses = 0;
	gs_SettingsAssetsCardMetadataCacheEvictions = 0;
}

typedef std::function<void()> TMenuAssetScanLoadedFunc;

static std::string JsonEscape(const std::string &Str)
{
	std::string Result;
	Result.reserve(Str.size());
	for(char c : Str)
	{
		switch(c)
		{
		case '"': Result += "\\\""; break;
		case '\\': Result += "\\\\"; break;
		case '\n': Result += "\\n"; break;
		case '\r': Result += "\\r"; break;
		case '\t': Result += "\\t"; break;
		default: Result += c; break;
		}
	}
	return Result;
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
struct SMenuAssetScanUser
{
	void *m_pUser;
	TMenuAssetScanLoadedFunc m_LoadedFunc;
};

void CMenus::LoadEntities(SCustomEntities *pEntitiesItem, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;

	char aPath[IO_MAX_PATH_LENGTH];
	if(str_comp(pEntitiesItem->m_aName, "default") == 0)
	{
		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			str_format(aPath, sizeof(aPath), "editor/entities_clear/%s.png", gs_apModEntitiesNames[i]);
			pEntitiesItem->m_aImages[i].m_Texture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			if(!pEntitiesItem->m_RenderTexture.IsValid() || pEntitiesItem->m_RenderTexture.IsNullTexture())
				pEntitiesItem->m_RenderTexture = pEntitiesItem->m_aImages[i].m_Texture;
		}
	}
	else
	{
		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			str_format(aPath, sizeof(aPath), "assets/entities/%s/%s.png", pEntitiesItem->m_aName, gs_apModEntitiesNames[i]);
			pEntitiesItem->m_aImages[i].m_Texture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			if(pEntitiesItem->m_aImages[i].m_Texture.IsNullTexture())
			{
				str_format(aPath, sizeof(aPath), "assets/entities/%s.png", pEntitiesItem->m_aName);
				pEntitiesItem->m_aImages[i].m_Texture = pThis->Graphics()->LoadTexture(aPath, IStorage::TYPE_ALL);
			}
			if(!pEntitiesItem->m_RenderTexture.IsValid() || pEntitiesItem->m_RenderTexture.IsNullTexture())
				pEntitiesItem->m_RenderTexture = pEntitiesItem->m_aImages[i].m_Texture;
		}
	}
}

static std::shared_ptr<IJob> StartEntitiesDecode(CMenus::SCustomEntities *pEntitiesItem, IStorage *pStorage, IEngine *pEngine, int MaxTextureSize, ESettingsAssetImageAdmission *pAdmission = nullptr)
try
{
	if(pAdmission)
		*pAdmission = ESettingsAssetImageAdmission::DEFERRED;
	// 构建可能的文件路径列表（按优先级排序）
	std::vector<std::string> vPossiblePaths;
	char aPath[IO_MAX_PATH_LENGTH];

	if(str_comp(pEntitiesItem->m_aName, "default") == 0 || IsBlankAssetName(pEntitiesItem->m_aName))
	{
		// blank 也按内置实体图解码：只为拿到尺寸与格式，收尾上传前会把像素清空成空白缩略图。
		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			str_format(aPath, sizeof(aPath), "editor/entities_clear/%s.png", gs_apModEntitiesNames[i]);
			vPossiblePaths.emplace_back(aPath);
		}
	}
	else
	{
		for(int i = 0; i < MAP_IMAGE_MOD_TYPE_COUNT; ++i)
		{
			str_format(aPath, sizeof(aPath), "assets/entities/%s/%s.png", pEntitiesItem->m_aName, gs_apModEntitiesNames[i]);
			vPossiblePaths.emplace_back(aPath);
		}
		str_format(aPath, sizeof(aPath), "assets/entities/%s.png", pEntitiesItem->m_aName);
		vPossiblePaths.emplace_back(aPath);
	}

	// 创建全异步 Job，在后台线程完成文件读取和解码
	return QmTryQueueSettingsAssetImage(std::move(vPossiblePaths), pStorage, *pEngine, pEntitiesItem->m_aName, IStorage::TYPE_ALL, MaxTextureSize, ASSET_PREVIEW_MAX_DECODED_BYTES, nullptr, pAdmission);
}
catch(const std::bad_alloc &)
{
	// 路径候选准备失败时保留原有预览状态。
	return nullptr;
}
catch(const std::length_error &)
{
	return nullptr;
}

int CMenus::EntitiesScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;

		// default is reserved
		if(str_comp(pName, "default") == 0)
			return 0;

		SCustomEntities EntitiesItem;
		str_copy(EntitiesItem.m_aName, pName);
		pThis->m_vEntitiesList.push_back(EntitiesItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			// default is reserved
			if(str_comp(aName, "default") == 0)
				return 0;

			SCustomEntities EntitiesItem;
			str_copy(EntitiesItem.m_aName, aName);
			pThis->m_vEntitiesList.push_back(EntitiesItem);
		}
	}

	pRealUser->m_LoadedFunc();

	return 0;
}

template<typename TName>
static std::shared_ptr<IJob> StartAssetDecode(TName *pAssetItem, const char *pAssetName, IStorage *pStorage, IEngine *pEngine, int MaxTextureSize, ESettingsAssetImageAdmission *pAdmission = nullptr)
try
{
	if(pAdmission)
		*pAdmission = ESettingsAssetImageAdmission::DEFERRED;
	// 构建可能的文件路径列表（按优先级排序）
	std::vector<std::string> vPossiblePaths;
	char aPath[IO_MAX_PATH_LENGTH];

	// 空白材质没有对应文件，预览按内置默认图解码（与 LoadAsset 一致）。
	if(IsProtectedAssetName(pAssetItem->m_aName))
	{
		if(str_comp(pAssetName, "gui_cursor") == 0 || str_comp(pAssetName, "arrow") == 0 || str_comp(pAssetName, "strong_weak") == 0)
		{
			const auto aCandidates = BuildNamedSingleFileAssetCandidates(pAssetName, pAssetItem->m_aName);
			for(const std::string &Candidate : aCandidates)
			{
				if(!Candidate.empty())
					vPossiblePaths.emplace_back(Candidate);
			}
		}
		else
		{
			str_format(aPath, sizeof(aPath), "%s.png", pAssetName);
			vPossiblePaths.emplace_back(aPath);
		}
	}
	else
	{
		str_format(aPath, sizeof(aPath), "assets/%s/%s.png", pAssetName, pAssetItem->m_aName);
		vPossiblePaths.emplace_back(aPath);
		str_format(aPath, sizeof(aPath), "assets/%s/%s/%s.png", pAssetName, pAssetItem->m_aName, pAssetName);
		vPossiblePaths.emplace_back(aPath);
	}

	// 创建全异步 Job，在后台线程完成文件读取和解码
	return QmTryQueueSettingsAssetImage(std::move(vPossiblePaths), pStorage, *pEngine, pAssetItem->m_aName, IStorage::TYPE_ALL, MaxTextureSize, ASSET_PREVIEW_MAX_DECODED_BYTES, nullptr, pAdmission);
}
catch(const std::bad_alloc &)
{
	// 路径候选准备失败时保留原有预览状态。
	return nullptr;
}
catch(const std::length_error &)
{
	return nullptr;
}

static bool IsEntityBgSelectionMatched(const char *pItemName)
{
	if(str_comp(pItemName, "default") == 0)
		return IsDefaultBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities);

	char aSelectedAsset[IO_MAX_PATH_LENGTH];
	if(!TryGetBackgroundEntitiesAssetName(g_Config.m_ClBackgroundEntities, aSelectedAsset, sizeof(aSelectedAsset)))
		return false;
	return str_comp(aSelectedAsset, pItemName) == 0;
}

static void ApplyEntityBgSelection(CGameClient *pGameClient, const char *pItemName)
{
	BuildBackgroundEntitiesValueFromAsset(pItemName, g_Config.m_ClBackgroundEntities, sizeof(g_Config.m_ClBackgroundEntities));
	pGameClient->m_Background.LoadBackground();
}

static bool IsEntityBgManagedAssetName(const char *pAssetName)
{
	return pAssetName != nullptr && str_startswith(pAssetName, "entity_bg/");
}

static void CollectEntityBgPreviewPaths(IStorage *pStorage, const char *pAssetName, std::vector<std::string> &vOutPaths)
{
	vOutPaths.clear();
	if(pAssetName == nullptr || pAssetName[0] == '\0')
		return;

	auto AddCandidate = [&vOutPaths](const char *pPath) {
		if(pPath == nullptr || pPath[0] == '\0')
			return;
		if(std::none_of(vOutPaths.begin(), vOutPaths.end(), [pPath](const std::string &Path) { return Path == pPath; }))
			vOutPaths.emplace_back(pPath);
	};

	char aManagedPath[IO_MAX_PATH_LENGTH];
	char aMapPath[IO_MAX_PATH_LENGTH];

	const char *pExplicitExtension = IsBackgroundImageExtension(pAssetName) ? FindBackgroundFileExtension(pAssetName) : nullptr;
	if(IsEntityBgManagedAssetName(pAssetName))
	{
		for(const char *pExtension : BACKGROUND_IMAGE_EXTENSIONS)
		{
			if(pExplicitExtension != nullptr && str_comp_nocase(pExplicitExtension, pExtension) != 0)
				continue;
			str_format(aManagedPath, sizeof(aManagedPath), "assets/%s%s", pAssetName, pExplicitExtension != nullptr ? "" : pExtension);
			str_format(aMapPath, sizeof(aMapPath), "maps/%s%s", pAssetName, pExplicitExtension != nullptr ? "" : pExtension);
			const bool ManagedExists = pStorage != nullptr && pStorage->FileExists(aManagedPath, IStorage::TYPE_ALL);
			const bool MapExists = pStorage != nullptr && pStorage->FileExists(aMapPath, IStorage::TYPE_ALL);
			if(ManagedExists || !MapExists)
				AddCandidate(aManagedPath);
			if(MapExists || !ManagedExists)
				AddCandidate(aMapPath);
			if(pExplicitExtension != nullptr)
				break;
		}
	}
	else
	{
		for(const char *pExtension : BACKGROUND_IMAGE_EXTENSIONS)
		{
			if(pExplicitExtension != nullptr && str_comp_nocase(pExplicitExtension, pExtension) != 0)
				continue;
			str_format(aMapPath, sizeof(aMapPath), "maps/%s%s", pAssetName, pExplicitExtension != nullptr ? "" : pExtension);
			AddCandidate(aMapPath);
			if(pExplicitExtension != nullptr)
				break;
		}
	}
}

static bool IsSafeEntityBgLocalAssetName(const char *pAssetName)
{
	if(pAssetName == nullptr || pAssetName[0] == '\0' || pAssetName[0] == '/' || pAssetName[0] == '\\')
		return false;
	if(str_find(pAssetName, "\\") != nullptr)
		return false;
#if defined(CONF_FAMILY_WINDOWS)
	if(str_find(pAssetName, ":") != nullptr)
		return false;
#endif
	for(const char *p = pAssetName; *p != '\0';)
	{
		const char *pSlash = str_find(p, "/");
		const size_t Len = pSlash != nullptr ? static_cast<size_t>(pSlash - p) : str_length(p);
		if(Len == 0 || (Len == 1 && p[0] == '.') || (Len == 2 && p[0] == '.' && p[1] == '.'))
			return false;
		if(pSlash == nullptr)
			break;
		p = pSlash + 1;
	}
	return true;
}

// 删除与删除按钮只认用户存档根；安装目录中的内建地图/资源不能被删除。
static bool FindEntityBgLocalAssetFile(IStorage *pStorage, const char *pAssetName, char *pOutPath, int OutSize)
{
	if(pStorage == nullptr || pOutPath == nullptr || OutSize <= 0 || !IsSafeEntityBgLocalAssetName(pAssetName))
		return false;
	pOutPath[0] = '\0';
	ResolveEntityBgLocalMapPath(pStorage, pAssetName, IStorage::TYPE_SAVE, pOutPath, OutSize);
	return pOutPath[0] != '\0' && pStorage->FileExists(pOutPath, IStorage::TYPE_SAVE);
}

static void ResolveEntityBgLocalMapPath(IStorage *pStorage, const char *pAssetName, int StorageType, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;
	pOut[0] = '\0';
	if(pAssetName == nullptr || pAssetName[0] == '\0')
		return;

	const char *pExplicitExtension = FindBackgroundFileExtension(pAssetName);
	if(pExplicitExtension != nullptr && str_comp_nocase(pExplicitExtension, ".map") != 0)
	{
		if(IsEntityBgManagedAssetName(pAssetName))
		{
			char aManagedPath[IO_MAX_PATH_LENGTH];
			char aMapPath[IO_MAX_PATH_LENGTH];
			str_format(aManagedPath, sizeof(aManagedPath), "assets/%s", pAssetName);
			str_format(aMapPath, sizeof(aMapPath), "maps/%s", pAssetName);
			const bool ManagedExists = pStorage != nullptr && pStorage->FileExists(aManagedPath, StorageType);
			const bool MapExists = pStorage != nullptr && pStorage->FileExists(aMapPath, StorageType);
			if(ManagedExists || !MapExists)
				str_copy(pOut, aManagedPath, OutSize);
			else
				str_copy(pOut, aMapPath, OutSize);
		}
		else
		{
			str_format(pOut, OutSize, "maps/%s", pAssetName);
		}
		return;
	}

	char aManagedPath[IO_MAX_PATH_LENGTH];
	char aMapPath[IO_MAX_PATH_LENGTH];
	str_format(aManagedPath, sizeof(aManagedPath), "assets/%s.map", pAssetName);
	str_format(aMapPath, sizeof(aMapPath), "maps/%s.map", pAssetName);

	if(IsEntityBgManagedAssetName(pAssetName))
	{
		const bool ManagedExists = pStorage != nullptr && pStorage->FileExists(aManagedPath, StorageType);
		const bool MapExists = pStorage != nullptr && pStorage->FileExists(aMapPath, StorageType);
		if(ManagedExists || !MapExists)
			str_copy(pOut, aManagedPath, OutSize);
		else
			str_copy(pOut, aMapPath, OutSize);
	}
	else
	{
		str_copy(pOut, aMapPath, OutSize);
	}
}

static std::shared_ptr<IJob> StartEntityBgDecode(CMenus::SCustomEntityBg *pAssetItem, IStorage *pStorage, IEngine *pEngine, int MaxTextureSize, ESettingsAssetImageAdmission *pAdmission = nullptr)
try
{
	if(pAdmission)
		*pAdmission = ESettingsAssetImageAdmission::FAILED;
	if(IsBackgroundVideoExtension(pAssetItem->m_aName))
		return nullptr;

	// 实体背景 .map 由专用渲染管线处理；传统图片解码只会把条目标成失败，
	// 反而挡住后续地图渲染。这里先按游戏内优先级确认来源，命中地图就不再排队。
	const char *pExtension = FindBackgroundFileExtension(pAssetItem->m_aName);
	if(pExtension == nullptr || str_comp_nocase(pExtension, ".map") == 0)
	{
		char aMapPath[IO_MAX_PATH_LENGTH];
		ResolveEntityBgLocalMapPath(pStorage, pAssetItem->m_aName, IStorage::TYPE_ALL, aMapPath, sizeof(aMapPath));
		if(aMapPath[0] != '\0' && pStorage != nullptr && pStorage->FileExists(aMapPath, IStorage::TYPE_ALL))
		{
			// 阻止传统解码每帧重复探测；地图渲染任务会忽略这个失败状态。
			pAssetItem->m_PreviewState = CMenus::SCustomItem::PREVIEW_STATE_FAILED;
			return nullptr;
		}
	}

	if(pAdmission)
		*pAdmission = ESettingsAssetImageAdmission::DEFERRED;
	std::vector<std::string> vPossiblePaths;
	CollectEntityBgPreviewPaths(pStorage, pAssetItem->m_aName, vPossiblePaths);
	if(vPossiblePaths.empty())
	{
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::FAILED;
		return nullptr;
	}

	return QmTryQueueSettingsAssetImage(std::move(vPossiblePaths), pStorage, *pEngine, pAssetItem->m_aName, IStorage::TYPE_ALL, MaxTextureSize, ASSET_PREVIEW_MAX_DECODED_BYTES, nullptr, pAdmission);
}
catch(const std::bad_alloc &)
{
	// 路径候选准备失败时保留原有预览状态。
	return nullptr;
}
catch(const std::length_error &)
{
	return nullptr;
}

static bool IsEntityBgConfigSelected(const char *pAssetName)
{
	if(pAssetName == nullptr || pAssetName[0] == '\0')
		return false;
	return IsEntityBgSelectionMatched(pAssetName);
}

static bool IsEntityBgVideoAsset(const char *pAssetName)
{
	return IsBackgroundVideoExtension(pAssetName);
}

template<typename TName>
static void LoadAsset(TName *pAssetItem, const char *pAssetName, IGraphics *pGraphics)
{
	char aPath[IO_MAX_PATH_LENGTH];
	// 空白材质没有对应文件，预览沿用内置默认图；卡片名称本身就说明这是空白材质。
	if(IsProtectedAssetName(pAssetItem->m_aName))
	{
		str_format(aPath, sizeof(aPath), "%s.png", pAssetName);
		pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
	}
	else
	{
		str_format(aPath, sizeof(aPath), "assets/%s/%s.png", pAssetName, pAssetItem->m_aName);
		pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		if(pAssetItem->m_RenderTexture.IsNullTexture())
		{
			str_format(aPath, sizeof(aPath), "assets/%s/%s/%s.png", pAssetName, pAssetItem->m_aName, pAssetName);
			pAssetItem->m_RenderTexture = pGraphics->LoadTexture(aPath, IStorage::TYPE_ALL);
		}
	}
}

template<typename TName>
static int AssetScan(const char *pName, int IsDir, int DirType, std::vector<TName> &vAssetList, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	if(IsDir)
	{
		if(pName[0] == '.')
			return 0;

		// default is reserved
		if(str_comp(pName, "default") == 0)
			return 0;

		TName AssetItem;
		str_copy(AssetItem.m_aName, pName);
		vAssetList.push_back(AssetItem);
	}
	else
	{
		if(str_endswith(pName, ".png"))
		{
			char aName[IO_MAX_PATH_LENGTH];
			str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
			// default is reserved
			if(str_comp(aName, "default") == 0)
				return 0;

			TName AssetItem;
			str_copy(AssetItem.m_aName, aName);
			vAssetList.push_back(AssetItem);
		}
	}

	pRealUser->m_LoadedFunc();

	return 0;
}

int CMenus::GameScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	return AssetScan(pName, IsDir, DirType, pThis->m_vGameList, pUser);
}

int CMenus::EmoticonsScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	return AssetScan(pName, IsDir, DirType, pThis->m_vEmoticonList, pUser);
}

int CMenus::ParticlesScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	return AssetScan(pName, IsDir, DirType, pThis->m_vParticlesList, pUser);
}

int CMenus::HudScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	return AssetScan(pName, IsDir, DirType, pThis->m_vHudList, pUser);
}

int CMenus::ExtrasScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	auto *pRealUser = (SMenuAssetScanUser *)pUser;
	auto *pThis = (CMenus *)pRealUser->m_pUser;
	return AssetScan(pName, IsDir, DirType, pThis->m_vExtrasList, pUser);
}

static std::vector<CMenus::SCustomEntities *> gs_vpSearchEntitiesList;
static std::vector<CMenus::SCustomGame *> gs_vpSearchGamesList;
static std::vector<CMenus::SCustomEmoticon *> gs_vpSearchEmoticonsList;
static std::vector<CMenus::SCustomParticle *> gs_vpSearchParticlesList;
static std::vector<CMenus::SCustomHud *> gs_vpSearchHudList;
static std::vector<CMenus::SCustomGuiCursor *> gs_vpSearchGuiCursorList;
static std::vector<CMenus::SCustomArrow *> gs_vpSearchArrowList;
static std::vector<CMenus::SCustomStrongWeak *> gs_vpSearchStrongWeakList;
static std::vector<CMenus::SCustomEntityBg *> gs_vpSearchEntityBgList;
bool gs_SettingsAssetsEntityGamePreview = true;
static std::vector<CMenus::SCustomExtras *> gs_vpSearchExtrasList;

static bool gs_aInitCustomList[NUMBER_OF_ASSETS_TABS] = {
	true, // ASSETS_TAB_ENTITIES
	true, // ASSETS_TAB_GAME
	true, // ASSETS_TAB_EMOTICONS
	true, // ASSETS_TAB_PARTICLES
	true, // ASSETS_TAB_HUD
	true, // ASSETS_TAB_GUI_CURSOR
	true, // ASSETS_TAB_ARROW
	true, // ASSETS_TAB_STRONG_WEAK
	true, // ASSETS_TAB_ENTITY_BG
	true, // ASSETS_TAB_EXTRAS
};

static void InvalidateSettingsAssetSearchView(int Tab) noexcept
{
	if(Tab < ASSETS_TAB_ENTITIES || Tab >= NUMBER_OF_ASSETS_TABS)
		return;
	switch(Tab)
	{
	case ASSETS_TAB_ENTITIES: gs_vpSearchEntitiesList.clear(); break;
	case ASSETS_TAB_GAME: gs_vpSearchGamesList.clear(); break;
	case ASSETS_TAB_EMOTICONS: gs_vpSearchEmoticonsList.clear(); break;
	case ASSETS_TAB_PARTICLES: gs_vpSearchParticlesList.clear(); break;
	case ASSETS_TAB_HUD: gs_vpSearchHudList.clear(); break;
	case ASSETS_TAB_GUI_CURSOR: gs_vpSearchGuiCursorList.clear(); break;
	case ASSETS_TAB_ARROW: gs_vpSearchArrowList.clear(); break;
	case ASSETS_TAB_STRONG_WEAK: gs_vpSearchStrongWeakList.clear(); break;
	case ASSETS_TAB_ENTITY_BG: gs_vpSearchEntityBgList.clear(); break;
	case ASSETS_TAB_EXTRAS: gs_vpSearchExtrasList.clear(); break;
	default: break;
	}
	gs_aInitCustomList[Tab] = true;
}

static size_t gs_aCustomListSize[NUMBER_OF_ASSETS_TABS] = {
	0,
};
static int gs_NextAssetWarmupTab = ASSETS_TAB_ENTITIES;
static bool gs_aAssetWarmupReady[NUMBER_OF_ASSETS_TABS] = {};

// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
static CLineInputBuffered<64> s_aFilterInputs[NUMBER_OF_ASSETS_TABS];

static int s_CurCustomTab = ASSETS_TAB_ENTITIES;

namespace
{
	constexpr const char *WORKSHOP_STATIC_CATALOG_URL = "https://www.ddrace.cn/data/assets-all.json";
	// 紧凑目录同时提供贴图和实体背景的预览与下载信息。
	constexpr const char *WORKSHOP_TEXTURES_URL = "https://www.ddrace.cn/api/community/v1/textures";
	const char *AssetResourceCategoryIdByTab(int Tab)
	{
		if(Tab == ASSETS_TAB_ENTITIES)
			return "entities";
		if(Tab == ASSETS_TAB_GAME)
			return "game";
		if(Tab == ASSETS_TAB_EMOTICONS)
			return "emoticons";
		if(Tab == ASSETS_TAB_PARTICLES)
			return "particles";
		if(Tab == ASSETS_TAB_HUD)
			return "hud";
		if(Tab == ASSETS_TAB_GUI_CURSOR)
			return "gui_cursor";
		if(Tab == ASSETS_TAB_ARROW)
			return "arrow";
		if(Tab == ASSETS_TAB_STRONG_WEAK)
			return "strong_weak";
		if(Tab == ASSETS_TAB_ENTITY_BG)
			return "entity_bg";
		if(Tab == ASSETS_TAB_EXTRAS)
			return "extras";
		return nullptr;
	}

	const SAssetResourceCategory *AssetResourceCategoryByTab(int Tab)
	{
		const char *pCategoryId = AssetResourceCategoryIdByTab(Tab);
		if(pCategoryId == nullptr)
			return nullptr;

		const SAssetResourceCategory *pCategory = FindAssetResourceCategory(pCategoryId);
		dbg_assert(pCategory != nullptr, "asset category must exist");
		return pCategory;
	}

	struct SWorkshopHudAsset : SWorkshopTexture
	{
		std::string m_LocalName;
		std::string m_ThumbCachePath;
		std::string m_InstallPath;
		IGraphics::CTextureHandle m_ThumbTexture;
		std::shared_ptr<IHttpRequest> m_pThumbTask;
		std::shared_ptr<IHttpRequest> m_pDownloadTask;
		bool m_DownloadFailed = false;
		bool m_Installed = false;
		CImageInfo m_ThumbImage;
		CSettingsAssetMemoryLease m_MemoryLease;
		size_t m_ThumbBytes = 0;
		bool m_ThumbResized = false;
		bool m_ThumbHighPriority = false;
		bool m_ThumbCacheFailed = false;
		bool m_ThumbRemoteFailed = false;
		bool m_ThumbDecodeFromRemote = false;
		std::shared_ptr<CFullAsyncImageLoadJob> m_pDecodeJob;
		int m_ThumbRequestedTextureSize = 0;
		size_t m_ThumbResidentBytes = 0;
		int m_ThumbQueuedTier = 0;
		unsigned m_ThumbQueuedEpoch = 0;
		int m_ThumbQueuedTab = -1;

		explicit SWorkshopHudAsset(SWorkshopTexture &&Texture) :
			SWorkshopTexture(std::move(Texture)) {}

		SWorkshopHudAsset(const SWorkshopHudAsset &Other) :
			SWorkshopTexture(Other),
			m_LocalName(Other.m_LocalName),
			m_ThumbCachePath(Other.m_ThumbCachePath),
			m_InstallPath(Other.m_InstallPath),
			m_ThumbTexture(Other.m_ThumbTexture),
			m_pThumbTask(Other.m_pThumbTask),
			m_pDownloadTask(Other.m_pDownloadTask),
			m_DownloadFailed(Other.m_DownloadFailed),
			m_Installed(Other.m_Installed),
			m_ThumbBytes(Other.m_ThumbBytes),
			m_ThumbResized(Other.m_ThumbResized),
			m_ThumbHighPriority(Other.m_ThumbHighPriority),
			m_ThumbCacheFailed(Other.m_ThumbCacheFailed),
			m_ThumbRemoteFailed(Other.m_ThumbRemoteFailed),
			m_ThumbDecodeFromRemote(Other.m_ThumbDecodeFromRemote),
			m_pDecodeJob(Other.m_pDecodeJob),
			m_ThumbRequestedTextureSize(Other.m_ThumbRequestedTextureSize),
			m_ThumbResidentBytes(Other.m_ThumbResidentBytes),
			m_ThumbQueuedTier(Other.m_ThumbQueuedTier),
			m_ThumbQueuedEpoch(Other.m_ThumbQueuedEpoch),
			m_ThumbQueuedTab(Other.m_ThumbQueuedTab)
		{
			if(Other.m_ThumbImage.m_pData != nullptr)
			{
				if(!(Other.m_MemoryLease.HasReservation() ? Other.m_MemoryLease.TryClone(m_MemoryLease) :
									    SettingsAssetMemoryTryAcquireImage(Other.m_ThumbImage, m_MemoryLease)))
					throw std::bad_alloc();
				m_ThumbImage = Other.m_ThumbImage.DeepCopy();
				if(m_ThumbImage.m_pData == nullptr)
					throw std::bad_alloc();
			}
		}

		SWorkshopHudAsset &operator=(const SWorkshopHudAsset &Other)
		{
			if(this == &Other)
				return *this;

			SWorkshopHudAsset Candidate(Other);
			*this = std::move(Candidate);
			return *this;
		}

		SWorkshopHudAsset(SWorkshopHudAsset &&Other) = default;
		SWorkshopHudAsset &operator=(SWorkshopHudAsset &&Other) = default;

		~SWorkshopHudAsset()
		{
			m_ThumbImage.Free();
			m_MemoryLease.Reset();
		}
	};

	// 扩容必须移动预览 owner，避免复制已经就绪的像素。
	static_assert(std::is_nothrow_move_constructible_v<SWorkshopHudAsset>);
	static_assert(std::is_nothrow_move_assignable_v<SWorkshopHudAsset>);

	struct SWorkshopHudState
	{
		std::vector<SWorkshopHudAsset> m_vAssets;
		std::deque<std::string> m_vDecodeThumbQueue;
		std::unordered_set<std::string> m_vDecodeThumbQueued;
		std::deque<std::string> m_vReadyThumbQueue;
		std::unordered_set<std::string> m_vReadyThumbQueued;
		std::shared_ptr<IHttpRequest> m_pListTask;
		bool m_UsingStaticCatalog = false;
		bool m_Requested = false;
		bool m_RefreshRequested = false;
		bool m_LoadFailed = false;
		char m_aError[128] = "";
		double m_CacheTime = 0.0;
		double m_LastRefreshTime = 0.0;
	};

	struct SDeleteDirectoryEntry
	{
		char m_aName[IO_MAX_PATH_LENGTH];
		bool m_IsDir = false;
	};

	struct SDeleteDirectoryScanUser
	{
		std::vector<SDeleteDirectoryEntry> *m_pEntries;
	};

	// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
	static SWorkshopHudState gs_aWorkshopStates[NUMBER_OF_ASSETS_TABS];
	struct SPersistedLocalAssetAuthor
	{
		int m_Tab = -1;
		std::string m_LocalName;
		std::string m_Author;
		std::string m_ContentHash;
	};

	struct SPersistedLocalAssetAuthorCache
	{
		std::unordered_map<std::string, SPersistedLocalAssetAuthor> m_vAuthorsByKey;
		std::unordered_map<std::string, std::string> m_vContentHashByKey;
		bool m_Loaded = false;
		bool m_Dirty = false;
		std::chrono::nanoseconds m_LoadRetryAt{};
	};

	static SPersistedLocalAssetAuthorCache gs_PersistedLocalAssetAuthors;

	static SWorkshopHudState *WorkshopStateByTab(int Tab)
	{
		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(Tab);
		if(pCategory == nullptr || !pCategory->m_WorkshopEnabled)
			return nullptr;
		return &gs_aWorkshopStates[Tab];
	}

} // namespace

namespace
{

	static bool SearchFilterMatches(const char *pFilter, const char *pName, const char *pAuthor = nullptr)
	{
		return SettingsAssetSearchFilterMatches(pFilter, pName, pAuthor);
	}

	static const char *NormalizeWorkshopAuthorName(const char *pAuthor)
	{
		if(pAuthor == nullptr || pAuthor[0] == '\0')
			return "";
		if(str_comp(pAuthor, "资源来源于网络") == 0)
			return Localize("Internet (From online source)");
		return pAuthor;
	}

	static void NormalizeNamedSingleFileWorkshopAsset(SWorkshopHudAsset &Asset, IStorage *pStorage, const SAssetResourceCategory &Category);

	static bool WorkshopAssetMatchesLocalName(const SWorkshopHudAsset &Asset, const char *pLocalName)
	{
		if(pLocalName == nullptr || pLocalName[0] == '\0')
			return false;
		if(str_comp(Asset.m_LocalName.c_str(), pLocalName) == 0)
			return true;
		if(Asset.m_InstallPath.empty())
			return false;
		return WorkshopLocalNameFromInstallPath(std::string_view(Asset.m_InstallPath)) == std::string_view(pLocalName);
	}

	static const SWorkshopHudAsset *FindWorkshopAssetByLocalName(const SWorkshopHudState *pState, const char *pLocalName)
	{
		if(pState == nullptr || pLocalName == nullptr || pLocalName[0] == '\0')
			return nullptr;

		for(const SWorkshopHudAsset &Asset : pState->m_vAssets)
		{
			if(WorkshopAssetMatchesLocalName(Asset, pLocalName))
				return &Asset;
		}
		return nullptr;
	}

	static SWorkshopHudAsset *FindWorkshopAssetByLocalName(SWorkshopHudState *pState, const char *pLocalName)
	{
		if(pState == nullptr || pLocalName == nullptr || pLocalName[0] == '\0')
			return nullptr;

		for(SWorkshopHudAsset &Asset : pState->m_vAssets)
		{
			if(WorkshopAssetMatchesLocalName(Asset, pLocalName))
				return &Asset;
		}
		return nullptr;
	}

	// 稳定卡片身份：同一工坊资产在「网络卡片」与安装后的「本地卡片」阶段共用
	// 同一个 key，换位动画、图文出场时间戳和标签切换都沿这条身份接续；
	// 非工坊本地资源单独用 l: 前缀，不与工坊 id 冲突。
	static std::string BuildWorkshopAssetCardKey(const char *pId, const char *pName)
	{
		return std::string("w:") + (pId != nullptr && pId[0] != '\0' ? pId : (pName != nullptr ? pName : ""));
	}

	static std::string BuildWorkshopAssetCardKey(const SWorkshopHudAsset &Asset)
	{
		return BuildWorkshopAssetCardKey(Asset.m_Id.c_str(), Asset.m_Name.c_str());
	}

	static std::string BuildLocalAssetCardKey(int Tab, const char *pLocalName)
	{
		if(pLocalName == nullptr || pLocalName[0] == '\0')
			return std::string("l:");
		const int SafeTab = std::clamp(Tab, static_cast<int>(ASSETS_TAB_ENTITIES), static_cast<int>(NUMBER_OF_ASSETS_TABS) - 1);
		if(const SWorkshopHudState *pWorkshopState = WorkshopStateByTab(SafeTab))
		{
			if(const SWorkshopHudAsset *pAsset = FindWorkshopAssetByLocalName(pWorkshopState, pLocalName))
			{
				// 已安装条目与正在删除/回迁的条目归属工坊身份；未安装的同名商店条目
				// 仍是独立的网络资源卡，不与用户手放的本地文件抢同一 key。
				if(pAsset->m_Installed)
					return BuildWorkshopAssetCardKey(*pAsset);
				const std::string WorkshopKey = BuildWorkshopAssetCardKey(*pAsset);
				const auto StateIt = gs_aSettingsAssetsCardVisualStates[SafeTab].find(WorkshopKey);
				if(StateIt != gs_aSettingsAssetsCardVisualStates[SafeTab].end() &&
					(StateIt->second.m_PendingLocalRemoval || StateIt->second.m_PendingLocalPromotion))
					return WorkshopKey;
			}
		}
		return std::string("l:") + pLocalName;
	}

	static int PersistedLocalAssetAuthorTabByCategoryId(const char *pCategoryId)
	{
		for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
		{
			const char *pTabCategoryId = AssetResourceCategoryIdByTab(Tab);
			if(pTabCategoryId != nullptr && str_comp(pTabCategoryId, pCategoryId) == 0)
				return Tab;
		}
		return -1;
	}

	static bool SupportsPersistedLocalAssetAuthor(int Tab)
	{
		const char *pCategoryId = AssetResourceCategoryIdByTab(Tab);
		return pCategoryId != nullptr && SupportsPersistedLocalAssetAuthorCategory(pCategoryId);
	}

	static std::string BuildPersistedLocalAssetAuthorKeyByTab(int Tab, const char *pLocalName)
	{
		const char *pCategoryId = AssetResourceCategoryIdByTab(Tab);
		if(pCategoryId == nullptr)
			return {};
		return BuildPersistedLocalAssetAuthorKey(pCategoryId, pLocalName);
	}

	static bool TryGetLocalAssetSourcePath(IStorage *pStorage, int Tab, const char *pLocalName, char *pPath, int PathSize)
	{
		if(pStorage == nullptr || pPath == nullptr || PathSize <= 0 || pLocalName == nullptr || pLocalName[0] == '\0')
			return false;
		pPath[0] = '\0';

		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(Tab);
		if(pCategory == nullptr)
			return false;
		const SLocalAssetPrimarySourcePath Paths = LocalAssetPrimarySourcePaths(*pCategory, pLocalName);
		if(Paths.m_PrimaryPath.empty())
			return false;
		const bool PrimaryExists = pStorage->FileExists(Paths.m_PrimaryPath.c_str(), IStorage::TYPE_SAVE);
		const bool FallbackExists = !Paths.m_FallbackPath.empty() && pStorage->FileExists(Paths.m_FallbackPath.c_str(), IStorage::TYPE_SAVE);
		const std::string ResolvedPath = ResolveLocalAssetPrimarySourcePath(*pCategory, pLocalName, PrimaryExists, FallbackExists);
		if(ResolvedPath.empty())
			return false;
		str_copy(pPath, ResolvedPath.c_str(), PathSize);
		return pStorage->FileExists(pPath, IStorage::TYPE_SAVE);
	}

	static bool TryGetLocalAssetContentHash(IStorage *pStorage, int Tab, const char *pLocalName, std::string &ContentHash)
	{
		if(!SupportsPersistedLocalAssetAuthor(Tab))
			return false;

		char aPath[IO_MAX_PATH_LENGTH];
		if(!TryGetLocalAssetSourcePath(pStorage, Tab, pLocalName, aPath, sizeof(aPath)))
			return false;

		SHA256_DIGEST Sha256 = {};
		if(!pStorage->CalculateHashes(aPath, IStorage::TYPE_SAVE, &Sha256))
			return false;

		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(Sha256, aSha256, sizeof(aSha256));
		ContentHash = aSha256;
		return true;
	}

	constexpr int64_t MAX_LOCAL_ASSET_AUTHOR_CACHE_BYTES = 512 * 1024 - 1;

	static bool ResolveSettingsAssetSavePath(IStorage *pStorage, const char *pRelativePath, char (&aPath)[2 * IO_MAX_PATH_LENGTH]);

	static bool ReadPersistedLocalAssetAuthors(IStorage *pStorage, decltype(SPersistedLocalAssetAuthorCache::m_vAuthorsByKey) &vAuthors)
	{
		char aPath[2 * IO_MAX_PATH_LENGTH];
		if(!ResolveSettingsAssetSavePath(pStorage, LOCAL_ASSET_AUTHOR_CACHE_FILENAME, aPath))
			return false;

		bool NotFound = false;
		std::unique_ptr<void, decltype(&io_close)> pFile(io_open_read_regular_checked(aPath, &NotFound), io_close);
		if(!pFile)
			return NotFound;

		const int64_t FileSize = io_length(pFile.get());
		if(FileSize < 0)
			return false;
		if(FileSize == 0 || FileSize > MAX_LOCAL_ASSET_AUTHOR_CACHE_BYTES)
			return io_close(pFile.release()) == 0;

		std::string Json;
		if(!QmReadFileBounded(pFile.release(), MAX_LOCAL_ASSET_AUTHOR_CACHE_BYTES, Json))
			return false;

		bool AllocationFailed = false;
		json_settings JsonSettings = {};
		JsonSettings.user_data = &AllocationFailed;
		JsonSettings.mem_alloc = [](size_t Size, int Zero, void *pUser) noexcept {
			void *pMemory = Zero ? std::calloc(1, Size) : std::malloc(Size);
			if(!pMemory)
				*static_cast<bool *>(pUser) = true;
			return pMemory;
		};
		const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(JsonParseEx(&JsonSettings, Json.data(), Json.size(), nullptr), json_value_free);
		if(AllocationFailed)
			return false;
		if(!pJson || pJson->type != json_array)
			return true;

		for(unsigned i = 0; i < pJson->u.array.length; ++i)
		{
			json_value *pItem = pJson->u.array.values[i];
			if(pItem == nullptr || pItem->type != json_object)
				continue;

			const json_value *pName = json_object_get(pItem, "name");
			const json_value *pTab = json_object_get(pItem, "tab");
			const json_value *pAuthor = json_object_get(pItem, "author");
			const json_value *pContentHash = json_object_get(pItem, "content_hash");
			if(pName == &json_value_none || pName->type != json_string ||
				pTab == &json_value_none || pTab->type != json_string ||
				pAuthor == &json_value_none || pAuthor->type != json_string ||
				pContentHash == &json_value_none || pContentHash->type != json_string)
				continue;

			const char *pLocalName = json_string_get(pName);
			const char *pTabName = json_string_get(pTab);
			const char *pAuthorValue = NormalizeWorkshopAuthorName(json_string_get(pAuthor));
			const char *pContentHashValue = json_string_get(pContentHash);
			const char *pCategoryId = pTabName != nullptr ? pTabName : "";
			const int Tab = PersistedLocalAssetAuthorTabByCategoryId(pCategoryId);
			if(pLocalName[0] == '\0' || pAuthorValue[0] == '\0' || pContentHashValue[0] == '\0' || Tab < 0)
				continue;

			SPersistedLocalAssetAuthor Entry;
			Entry.m_Tab = Tab;
			Entry.m_LocalName = pLocalName;
			Entry.m_Author = pAuthorValue;
			Entry.m_ContentHash = pContentHashValue;
			vAuthors.insert_or_assign(BuildPersistedLocalAssetAuthorKeyByTab(Entry.m_Tab, pLocalName), std::move(Entry));
		}

		return true;
	}

	static SPersistedLocalAssetAuthorCache *PersistedLocalAssetAuthorCache(IStorage *pStorage)
	{
		if(pStorage == nullptr)
			return nullptr;
		SPersistedLocalAssetAuthorCache &Cache = gs_PersistedLocalAssetAuthors;
		if(Cache.m_Loaded)
			return &Cache;
		if(time_get_nanoseconds() < Cache.m_LoadRetryAt)
			return nullptr;

		try
		{
			decltype(Cache.m_vAuthorsByKey) vCandidate;
			if(ReadPersistedLocalAssetAuthors(pStorage, vCandidate))
			{
				Cache.m_vAuthorsByKey.swap(vCandidate);
				Cache.m_Loaded = true;
				return &Cache;
			}
		}
		catch(const std::bad_alloc &)
		{
		}
		catch(const std::length_error &)
		{
		}

		// 一次列表刷新可能连续查询多条作者记录，读失败时稍后重试。
		Cache.m_LoadRetryAt = time_get_nanoseconds() + std::chrono::seconds(1);
		return nullptr;
	}

	static bool WriteLocalAssetAuthorCache(IStorage &Storage, std::string_view Json)
	try
	{
		if(Json.empty() || Json.size() > static_cast<size_t>(MAX_LOCAL_ASSET_AUTHOR_CACHE_BYTES))
			return false;

		Storage.CreateFolder("qmclient", IStorage::TYPE_SAVE);
		Storage.CreateFolder("qmclient/workshop", IStorage::TYPE_SAVE);
		demo_output::CTransaction Output;
		if(!Output.Prepare(Storage, LOCAL_ASSET_AUTHOR_CACHE_FILENAME))
			return false;

		const IOHANDLE File = io_open(Output.Filename(), IOFLAG_WRITE);
		if(!File)
			return false;
		const unsigned Length = static_cast<unsigned>(Json.size());
		const bool Written = io_write(File, Json.data(), Length) == Length && io_flush(File) == 0 && io_error(File) == 0;
		const bool Closed = io_close(File) == 0;
		return Written && Closed && Output.Publish();
	}
	catch(...)
	{
		return false;
	}

	static bool FlushPersistedLocalAssetAuthors(IStorage *pStorage)
	try
	{
		SPersistedLocalAssetAuthorCache *pCache = PersistedLocalAssetAuthorCache(pStorage);
		if(!pCache)
			return false;
		SPersistedLocalAssetAuthorCache &Cache = *pCache;
		if(!Cache.m_Dirty)
			return true;

		if(pStorage == nullptr)
			return false;
		if(!qm_storage::EnsureFolder(pStorage, qm_storage::STATE_WORKSHOP_DIR))
			return false;
		std::vector<std::pair<std::string, SPersistedLocalAssetAuthor>> vSortedAuthors(Cache.m_vAuthorsByKey.begin(), Cache.m_vAuthorsByKey.end());
		std::sort(vSortedAuthors.begin(), vSortedAuthors.end(), [](const auto &Left, const auto &Right) {
			return Left.first < Right.first;
		});

		std::string JsonStr = "[";
		bool FirstEntry = true;
		for(size_t i = 0; i < vSortedAuthors.size(); ++i)
		{
			const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(vSortedAuthors[i].second.m_Tab);
			if(pCategory == nullptr)
				continue;
			if(!FirstEntry)
				JsonStr += ",";
			FirstEntry = false;
			JsonStr += "{";
			JsonStr += "\"tab\":\"" + JsonEscape(pCategory->m_pId) + "\",";
			JsonStr += "\"name\":\"" + JsonEscape(vSortedAuthors[i].second.m_LocalName) + "\",";
			JsonStr += "\"author\":\"" + JsonEscape(vSortedAuthors[i].second.m_Author) + "\"";
			JsonStr += ",\"content_hash\":\"" + JsonEscape(vSortedAuthors[i].second.m_ContentHash) + "\"";
			JsonStr += "}";
		}
		JsonStr += "]";
		const bool Saved = WriteLocalAssetAuthorCache(*pStorage, JsonStr);
		if(Saved)
			Cache.m_Dirty = false;
		return Saved;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	static const char *FindPersistedLocalAssetAuthor(IStorage *pStorage, int Tab, const char *pLocalName)
	try
	{
		if(pStorage == nullptr || pLocalName == nullptr || pLocalName[0] == '\0')
			return nullptr;
		if(!SupportsPersistedLocalAssetAuthor(Tab))
			return nullptr;

		SPersistedLocalAssetAuthorCache *pCache = PersistedLocalAssetAuthorCache(pStorage);
		if(!pCache)
			return nullptr;
		SPersistedLocalAssetAuthorCache &Cache = *pCache;
		const std::string Key = BuildPersistedLocalAssetAuthorKeyByTab(Tab, pLocalName);
		auto AuthorIt = Cache.m_vAuthorsByKey.find(Key);
		if(AuthorIt == Cache.m_vAuthorsByKey.end())
			return nullptr;

		if(auto HashIt = Cache.m_vContentHashByKey.find(Key);
			HashIt != Cache.m_vContentHashByKey.end() &&
			AuthorIt->second.m_ContentHash != HashIt->second)
		{
			Cache.m_vContentHashByKey.erase(Key);
			Cache.m_vAuthorsByKey.erase(AuthorIt);
			Cache.m_Dirty = true;
			return nullptr;
		}

		return AuthorIt->second.m_Author.c_str();
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
	catch(const std::length_error &)
	{
		return nullptr;
	}

	static bool PersistLocalAssetAuthor(int Tab, const char *pLocalName, const char *pAuthor, IStorage *pStorage, bool FlushImmediately = false)
	try
	{
		if(pStorage == nullptr || pLocalName == nullptr || pLocalName[0] == '\0' || pAuthor == nullptr || pAuthor[0] == '\0')
			return false;
		if(!SupportsPersistedLocalAssetAuthor(Tab))
			return false;

		std::string ContentHash;
		SPersistedLocalAssetAuthorCache *pCache = PersistedLocalAssetAuthorCache(pStorage);
		if(!pCache)
			return false;
		SPersistedLocalAssetAuthorCache &Cache = *pCache;
		const std::string Key = BuildPersistedLocalAssetAuthorKeyByTab(Tab, pLocalName);
		if(auto HashIt = Cache.m_vContentHashByKey.find(Key); HashIt != Cache.m_vContentHashByKey.end())
			ContentHash = HashIt->second;
		else if(TryGetLocalAssetContentHash(pStorage, Tab, pLocalName, ContentHash))
			Cache.m_vContentHashByKey.emplace(Key, ContentHash);
		if(ContentHash.empty())
			return false;

		std::string NormalizedAuthor = NormalizeWorkshopAuthorName(pAuthor);
		if(const auto It = Cache.m_vAuthorsByKey.find(Key); It != Cache.m_vAuthorsByKey.end())
		{
			const SPersistedLocalAssetAuthor &Entry = It->second;
			if(Entry.m_Tab == Tab && Entry.m_LocalName == pLocalName && Entry.m_Author == NormalizedAuthor && Entry.m_ContentHash == ContentHash)
				return true;
		}

		SPersistedLocalAssetAuthor Entry{Tab, pLocalName, std::move(NormalizedAuthor), std::move(ContentHash)};
		Cache.m_vAuthorsByKey.insert_or_assign(Key, std::move(Entry));
		Cache.m_Dirty = true;
		return !FlushImmediately || FlushPersistedLocalAssetAuthors(pStorage);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	static bool RemovePersistedLocalAssetAuthor(int Tab, const char *pLocalName, IStorage *pStorage)
	try
	{
		if(pStorage == nullptr || pLocalName == nullptr || pLocalName[0] == '\0')
			return false;

		SPersistedLocalAssetAuthorCache *pCache = PersistedLocalAssetAuthorCache(pStorage);
		if(!pCache)
			return false;
		SPersistedLocalAssetAuthorCache &Cache = *pCache;
		const std::string Key = BuildPersistedLocalAssetAuthorKeyByTab(Tab, pLocalName);
		Cache.m_vContentHashByKey.erase(Key);
		const size_t Erased = Cache.m_vAuthorsByKey.erase(Key);
		if(Erased == 0)
			return false;
		Cache.m_Dirty = true;
		return FlushPersistedLocalAssetAuthors(pStorage);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	static bool PersistLocalAssetAuthorForWorkshopAsset(int Tab, const SWorkshopHudAsset &Asset, IStorage *pStorage)
	{
		if(!Asset.m_Installed || Asset.m_LocalName.empty() || Asset.m_Author.empty())
			return false;
		return PersistLocalAssetAuthor(Tab, Asset.m_LocalName.c_str(), Asset.m_Author.c_str(), pStorage);
	}

	static void FlushPersistedLocalAssetAuthorsIfDirty(IStorage *pStorage, int Tab)
	{
		(void)Tab;
		(void)FlushPersistedLocalAssetAuthors(pStorage);
	}

	static void NormalizeEntityBgWorkshopAsset(SWorkshopHudAsset &Asset, IStorage *pStorage)
	try
	{
		if(Asset.m_InstallPath.empty())
			return;

		auto Prepared = PrepareEntityBgWorkshopInstallPath(pStorage, Asset.m_InstallPath, IStorage::TYPE_SAVE);
		if(Prepared.m_RenameFailed)
		{
			log_warn("assets", "Could not rename workshop asset '%s'; keeping previous install path", Asset.m_InstallPath.c_str());
			return;
		}
		Asset.m_InstallPath = std::move(Prepared.m_Path);
		if(!Prepared.m_LocalName.empty())
			Asset.m_LocalName = std::move(Prepared.m_LocalName);
	}
	catch(const std::bad_alloc &)
	{
		// 改名前的准备失败保留原文件与元数据，不从页面入口抛出。
	}
	catch(const std::length_error &)
	{
	}

	static bool ResolveSettingsAssetSavePath(IStorage *pStorage, const char *pRelativePath, char (&aPath)[2 * IO_MAX_PATH_LENGTH])
	{
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, pRelativePath, aPath, sizeof(aPath));
		// GetCompletePath 会截断。先用较大的缓冲解析，再核对常规存储操作的路径上限。
		return aPath[0] != '\0' && str_length(aPath) < IO_MAX_PATH_LENGTH && str_utf8_check(aPath);
	}

	static bool EntityBgWorkshopInstallLooksCorrupt(IStorage *pStorage, const SWorkshopHudAsset &Asset)
	{
		const char *pPath = Asset.m_InstallPath.c_str();
		if(pStorage == nullptr || !str_endswith_nocase(pPath, ".map") || !str_utf8_check(pPath) ||
			pPath[0] == '/' || pPath[0] == '\\' || str_find(pPath, "../") || str_find(pPath, "..\\"))
			return false;
#if defined(CONF_FAMILY_WINDOWS)
		if(pPath[1] == ':')
			return false;
#endif

		char aPath[2 * IO_MAX_PATH_LENGTH];
		if(!ResolveSettingsAssetSavePath(pStorage, pPath, aPath))
			return false;
		IOHANDLE File = io_open_read_regular_checked(aPath, nullptr);
		if(!File)
			return false;

		unsigned char aHeader[16] = {};
		const unsigned BytesRead = io_read(File, aHeader, sizeof(aHeader));
		const bool Read = io_error(File) == 0;
		const bool Closed = io_close(File) == 0;
		return Read && Closed && DetectCorruptEntityBgInstallHeader(aHeader, BytesRead);
	}

	static bool WorkshopAssetCanDecodePreviewFromInstall(const SWorkshopHudAsset &Asset, int Tab)
	{
		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(Tab);
		return WorkshopAssetCanDecodeInstalledPreview(
			pCategory != nullptr ? pCategory->m_pId : nullptr,
			Asset.m_Installed,
			Asset.m_ThumbCacheFailed);
	}

	static bool StartWorkshopRemoteThumbRequest(SWorkshopHudAsset &Asset, int Tab, int PreviewEpoch, int TargetTextureSize, int &ThumbStartsThisFrame, IStorage *pStorage, IHttp *pHttp)
	{
		if(Asset.m_PreviewUrl.empty() || Asset.m_ThumbRemoteFailed || pHttp == nullptr || pStorage == nullptr)
			return false;

		qm_storage::EnsureFolder(pStorage, qm_storage::CACHE_WORKSHOP_THUMBS_DIR);
		auto pThumbTask = HttpGetFile(Asset.m_PreviewUrl.c_str(), pStorage, Asset.m_ThumbCachePath.c_str(), IStorage::TYPE_SAVE);
		pThumbTask->Timeout(CTimeout{8000, 20000, 100, 10});
		pThumbTask->LogProgress(HTTPLOG::FAILURE);
		pThumbTask->FailOnErrorStatus(false);
		pThumbTask->SkipByFileTime(false);
		pThumbTask->MaxResponseSize(LOCAL_ASSET_PREVIEW_MAX_FILE_SIZE);
		pThumbTask->ValidateBeforeOverwrite(true);
		Asset.m_ThumbQueuedTier = TargetTextureSize;
		Asset.m_ThumbQueuedEpoch = PreviewEpoch;
		Asset.m_ThumbQueuedTab = Tab;
		Asset.m_ThumbRequestedTextureSize = TargetTextureSize;
		Asset.m_pThumbTask = std::move(pThumbTask);
		pHttp->Run(Asset.m_pThumbTask);
		++ThumbStartsThisFrame;
		return true;
	}

	static void RepairWorkshopAssetInstallState(const SAssetResourceCategory &Category, SWorkshopHudAsset &Asset, IStorage *pStorage)
	{
		if(str_comp(Category.m_pId, "entity_bg") == 0)
		{
			NormalizeEntityBgWorkshopAsset(Asset, pStorage);
			if(EntityBgWorkshopInstallLooksCorrupt(pStorage, Asset))
				pStorage->RemoveFile(Asset.m_InstallPath.c_str(), IStorage::TYPE_SAVE);
		}
		else if(Category.m_Kind == EAssetResourceKind::NAMED_SINGLE_FILE)
		{
			NormalizeNamedSingleFileWorkshopAsset(Asset, pStorage, Category);
		}

		Asset.m_Installed = pStorage != nullptr && pStorage->FileExists(Asset.m_InstallPath.c_str(), IStorage::TYPE_SAVE);
	}

	static bool IsEntityBgWorkshopFolderOrChild(const char *pPath)
	{
		return IsEntityBgWorkshopFolderOrChildPath(pPath);
	}

	static bool UsesCombinedAssetList(const SAssetResourceCategory *pCategory)
	{
		return pCategory != nullptr && pCategory->m_WorkshopEnabled;
	}

	static std::shared_ptr<CFullAsyncImageLoadJob> MakeBackgroundDecode(SWorkshopHudAsset &Asset, IStorage *pStorage, IEngine *pEngine, int MaxTextureSize, ESettingsAssetImageAdmission *pAdmission)
	try
	{
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::FAILED;
		if(!SettingsAssetPreviewDecodeStartNeeded(
			   Asset.m_pDecodeJob != nullptr,
			   Asset.m_ThumbTexture.IsValid(),
			   Asset.m_ThumbResidentBytes,
			   MaxTextureSize,
			   Asset.m_ThumbImage.m_pData != nullptr))
			return nullptr;

		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::DEFERRED;
		// 构建可能的文件路径列表（按优先级排序）
		std::vector<std::string> vPossiblePaths;

		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(s_CurCustomTab);
		const char *pCategoryId = pCategory != nullptr ? pCategory->m_pId : nullptr;
		const SWorkshopPreviewDecodeSourcePlan SourcePlan = BuildWorkshopPreviewDecodeSourcePlan(pCategoryId, Asset.m_Installed, !Asset.m_ThumbCachePath.empty());
		if(SourcePlan.m_UseInstallSource && !Asset.m_InstallPath.empty())
		{
			vPossiblePaths.emplace_back(Asset.m_InstallPath);
		}
		if(SourcePlan.m_UseThumbCache)
		{
			vPossiblePaths.emplace_back(Asset.m_ThumbCachePath);
		}

		if(!vPossiblePaths.empty())
		{
			// 创建全异步 Job，在后台线程完成文件读取和解码
			return QmTryQueueSettingsAssetImage(std::move(vPossiblePaths), pStorage, *pEngine, Asset.m_Name.c_str(), IStorage::TYPE_SAVE, MaxTextureSize, ASSET_PREVIEW_MAX_DECODED_BYTES, nullptr, pAdmission);
		}
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::FAILED;
		return nullptr;
	}
	catch(const std::bad_alloc &)
	{
		// 路径候选准备失败时保留原有预览状态。
		return nullptr;
	}
	catch(const std::length_error &)
	{
		return nullptr;
	}

	static void ClearWorkshopThumbRequestMarker(SWorkshopHudAsset &Asset) noexcept
	{
		Asset.m_ThumbQueuedTier = 0;
		Asset.m_ThumbQueuedEpoch = 0;
		Asset.m_ThumbQueuedTab = -1;
	}

	static void ResetWorkshopThumbReadyState(SWorkshopHudAsset &Asset, bool PreserveQueuedRequest = false)
	{
		Asset.m_ThumbImage.Free();
		Asset.m_MemoryLease.Reset();
		Asset.m_ThumbBytes = 0;
		Asset.m_ThumbResized = false;
		Asset.m_ThumbHighPriority = false;
		Asset.m_ThumbCacheFailed = false;
		Asset.m_ThumbRemoteFailed = false;
		Asset.m_ThumbDecodeFromRemote = false;
		if(!PreserveQueuedRequest)
			ClearWorkshopThumbRequestMarker(Asset);
	}

	static void DiscardWorkshopThumbCpuInput(SWorkshopHudAsset &Asset) noexcept
	{
		Asset.m_ThumbImage.Free();
		Asset.m_MemoryLease.Reset();
		// 已接收任务的输入额度仍由原生池持有，不能随页面撤回提前归还。
		Asset.m_pDecodeJob.reset();
		Asset.m_ThumbBytes = 0;
		Asset.m_ThumbResized = false;
		Asset.m_ThumbDecodeFromRemote = false;
		if(!Asset.m_pThumbTask)
		{
			ClearWorkshopThumbRequestMarker(Asset);
			Asset.m_ThumbHighPriority = false;
		}
	}

	static SWorkshopHudAsset *FindWorkshopAssetById(SWorkshopHudState &State, const std::string &Id)
	{
		for(auto &Asset : State.m_vAssets)
		{
			if(Asset.m_Id == Id)
				return &Asset;
		}
		return nullptr;
	}

	static void ClearWorkshopDecodeThumbQueue(SWorkshopHudState &State)
	{
		State.m_vDecodeThumbQueue.clear();
		State.m_vDecodeThumbQueued.clear();
	}

	static bool QueueWorkshopDecodeThumb(SWorkshopHudState &State, SWorkshopHudAsset &Asset, int CurTab, const IClient *pClient)
	{
		const size_t Before = State.m_vDecodeThumbQueue.size();
		const bool Tracked = SettingsAssetQueueTryStartKeyed(
			State.m_vDecodeThumbQueue, State.m_vDecodeThumbQueued, Asset.m_ThumbHighPriority,
			[&] { return Asset.m_Id; }, [](const auto &Id) { return Id; },
			[](const auto &Left, const auto &Right) { return Left == Right; }, [] { return true; });
		if(Tracked && State.m_vDecodeThumbQueue.size() > Before)
		{
			char aExtra[160];
			str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s queue_size=%d",
				CurTab, Asset.m_Name.c_str(), (int)State.m_vDecodeThumbQueue.size());
			LogAssetsPerfStage(pClient, "assets_workshop_thumb_decode_queue_push", 0.0, true, aExtra);
		}
		return Tracked;
	}

	static bool StartBackgroundDecode(SWorkshopHudState &State, SWorkshopHudAsset &Asset, IStorage *pStorage, IEngine *pEngine, int MaxTextureSize, int CurTab, const IClient *pClient, ESettingsAssetImageAdmission *pAdmission = nullptr)
	{
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::DEFERRED;
		const size_t Before = State.m_vDecodeThumbQueue.size();
		auto pJob = SettingsAssetQueueTryStartKeyed(
			State.m_vDecodeThumbQueue, State.m_vDecodeThumbQueued, Asset.m_ThumbHighPriority,
			[&] { return Asset.m_Id; }, [](const auto &Id) { return Id; },
			[](const auto &Left, const auto &Right) { return Left == Right; },
			[&] { return Asset.m_pDecodeJob ? Asset.m_pDecodeJob : MakeBackgroundDecode(Asset, pStorage, pEngine, MaxTextureSize, pAdmission); });
		if(!pJob)
			return false;
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::ACCEPTED;
		if(!Asset.m_pDecodeJob)
			Asset.m_ThumbRequestedTextureSize = MaxTextureSize;
		Asset.m_pDecodeJob = std::move(pJob);
		if(State.m_vDecodeThumbQueue.size() > Before)
		{
			char aExtra[160];
			str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s queue_size=%d", CurTab, Asset.m_Name.c_str(), (int)State.m_vDecodeThumbQueue.size());
			try
			{
				LogAssetsPerfStage(pClient, "assets_workshop_thumb_decode_queue_push", 0.0, true, aExtra);
			}
			catch(const std::bad_alloc &)
			{
				// 任务已接收；诊断失败不能中断请求元数据的后续提交。
			}
			catch(const std::length_error &)
			{
			}
		}
		return true;
	}

	static void PruneWorkshopDecodeThumbQueue(SWorkshopHudState &State)
	{
		std::deque<std::string> vQueue;
		std::unordered_set<std::string> vQueued;
		for(const std::string &Id : State.m_vDecodeThumbQueue)
		{
			SWorkshopHudAsset *pAsset = FindWorkshopAssetById(State, Id);
			if(pAsset == nullptr || !pAsset->m_pDecodeJob)
				continue;
			if(vQueued.insert(Id).second)
				vQueue.push_back(Id);
		}
		State.m_vDecodeThumbQueue = std::move(vQueue);
		State.m_vDecodeThumbQueued = std::move(vQueued);
	}

	static void ClearWorkshopReadyThumbQueue(SWorkshopHudState &State)
	{
		State.m_vReadyThumbQueue.clear();
		State.m_vReadyThumbQueued.clear();
	}

	static void PruneWorkshopReadyThumbQueue(SWorkshopHudState &State)
	{
		std::deque<std::string> vQueue;
		std::unordered_set<std::string> vQueued;
		for(const std::string &Id : State.m_vReadyThumbQueue)
		{
			SWorkshopHudAsset *pAsset = FindWorkshopAssetById(State, Id);
			if(pAsset == nullptr || pAsset->m_ThumbTexture.IsValid() || pAsset->m_ThumbImage.m_pData == nullptr)
				continue;
			if(vQueued.insert(Id).second)
				vQueue.push_back(Id);
		}
		State.m_vReadyThumbQueue = std::move(vQueue);
		State.m_vReadyThumbQueued = std::move(vQueued);
	}

	static void ResetWorkshopAssetRuntimeState(SWorkshopHudAsset &Asset, IGraphics *pGraphics, bool AbortTasks)
	{
		if(AbortTasks && Asset.m_pThumbTask)
			Asset.m_pThumbTask->Abort();
		if(AbortTasks && Asset.m_pDownloadTask)
			Asset.m_pDownloadTask->Abort();
		Asset.m_pThumbTask.reset();
		Asset.m_pDownloadTask.reset();
		Asset.m_pDecodeJob.reset();
		ResetWorkshopThumbReadyState(Asset);
		Asset.m_ThumbRequestedTextureSize = 0;
		Asset.m_ThumbResidentBytes = 0;
		pGraphics->UnloadTexture(&Asset.m_ThumbTexture);
	}

	static void InvalidateWorkshopPreviewInputs(SWorkshopHudState &State, IGraphics *pGraphics)
	{
		ClearWorkshopDecodeThumbQueue(State);
		ClearWorkshopReadyThumbQueue(State);
		for(SWorkshopHudAsset &Asset : State.m_vAssets)
		{
			if(Asset.m_pThumbTask)
				Asset.m_pThumbTask->Abort();
			Asset.m_pThumbTask.reset();
			Asset.m_pDecodeJob.reset();
			ResetWorkshopThumbReadyState(Asset);
			Asset.m_ThumbRequestedTextureSize = 0;
			Asset.m_ThumbResidentBytes = 0;
			pGraphics->UnloadTexture(&Asset.m_ThumbTexture);
		}
	}

	static bool QueueWorkshopReadyThumb(SWorkshopHudState &State, SWorkshopHudAsset &Asset, int CurTab, const IClient *pClient)
	{
		const size_t Before = State.m_vReadyThumbQueue.size();
		const bool Tracked = SettingsAssetQueueTryStartKeyed(
			State.m_vReadyThumbQueue, State.m_vReadyThumbQueued, Asset.m_ThumbHighPriority,
			[&] { return Asset.m_Id; }, [](const auto &Id) { return Id; },
			[](const auto &Left, const auto &Right) { return Left == Right; }, [] { return true; });
		if(Tracked && State.m_vReadyThumbQueue.size() > Before)
		{
			char aExtra[160];
			str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s queue_size=%d bytes=%u",
				CurTab, Asset.m_Name.c_str(), (int)State.m_vReadyThumbQueue.size(), (unsigned)Asset.m_ThumbBytes);
			LogAssetsPerfStage(pClient, "assets_workshop_thumb_upload_queue_push", 0.0, true, aExtra);
		}
		return Tracked;
	}

	static bool EnsureInstalledWorkshopEntityBgThumbReady(SWorkshopHudState &State, const char *pLocalName, bool WindowActive, bool HighPriority, int CurTab, int PreviewEpoch, uint64_t PreviewBudgetBytes, uint64_t TextureMemoryUsageBytes, int &ThumbStartsThisFrame, int MaxThumbStartsPerFrame, int MaxHighPriorityThumbStartsPerFrame, int &VisibleStartsThisFrame, int MaxVisibleStartsPerFrame, IStorage *pStorage, IEngine *pEngine, IHttp *pHttp, const IClient *pClient, ESettingsAssetImageAdmission *pAdmission = nullptr)
	{
		if(pAdmission)
			*pAdmission = ESettingsAssetImageAdmission::FAILED;
		SWorkshopHudAsset *pAsset = FindWorkshopAssetByLocalName(&State, pLocalName);
		if(pAsset == nullptr || !pAsset->m_Installed)
			return false;

		const int TargetTextureSize = SettingsAssetPreviewBudgetedTextureSize(
			WORKSHOP_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
			ASSET_PREVIEW_MIN_TEXTURE_SIZE,
			PreviewBudgetBytes,
			TextureMemoryUsageBytes,
			pAsset->m_ThumbResidentBytes);
		if(SettingsAssetPreviewResidentTextureSatisfiesRequest(
			   pAsset->m_ThumbTexture.IsValid(),
			   pAsset->m_ThumbResidentBytes,
			   TargetTextureSize))
			return true;

		if(HighPriority)
			pAsset->m_ThumbHighPriority = true;
		if(pAsset->m_ThumbImage.m_pData != nullptr)
		{
			pAsset->m_ThumbQueuedTier = TargetTextureSize;
			pAsset->m_ThumbQueuedEpoch = PreviewEpoch;
			pAsset->m_ThumbQueuedTab = CurTab;
			/*
			QueueWorkshopReadyThumb(State, *pAsset, CurTab);
			return true;
			*/
			QueueWorkshopReadyThumb(State, *pAsset, CurTab, pClient);
			return true;
		}
		if(pAsset->m_pDecodeJob)
		{
			pAsset->m_ThumbQueuedTier = TargetTextureSize;
			pAsset->m_ThumbQueuedEpoch = PreviewEpoch;
			pAsset->m_ThumbQueuedTab = CurTab;
			/*
			QueueWorkshopDecodeThumb(State, *pAsset, CurTab);
			return true;
			*/
			QueueWorkshopDecodeThumb(State, *pAsset, CurTab, pClient);
			return true;
		}
		if(pAsset->m_pThumbTask)
			return true;
		if(HighPriority && VisibleStartsThisFrame >= MaxVisibleStartsPerFrame)
			return false;
		if(!SettingsResourceCanUseHighPriorityBudget(ThumbStartsThisFrame, MaxThumbStartsPerFrame, MaxHighPriorityThumbStartsPerFrame, HighPriority))
			return false;
		if(!SettingsAssetWorkAllowedWhileWindowInactive(WindowActive, HighPriority))
			return false;

		const bool HasUsableInstalledThumb = WorkshopAssetCanDecodePreviewFromInstall(*pAsset, CurTab);
		const bool HasUsableThumbCache = !pAsset->m_ThumbCacheFailed && !pAsset->m_ThumbCachePath.empty() && pStorage->FileExists(pAsset->m_ThumbCachePath.c_str(), IStorage::TYPE_SAVE);
		if(!HasUsableInstalledThumb && !HasUsableThumbCache)
			return StartWorkshopRemoteThumbRequest(*pAsset, CurTab, PreviewEpoch, TargetTextureSize, ThumbStartsThisFrame, pStorage, pHttp);

		if(!StartBackgroundDecode(State, *pAsset, pStorage, pEngine, TargetTextureSize, CurTab, pClient, pAdmission))
			return false;
		pAsset->m_ThumbDecodeFromRemote = false;
		pAsset->m_ThumbQueuedTier = TargetTextureSize;
		pAsset->m_ThumbQueuedEpoch = PreviewEpoch;
		pAsset->m_ThumbQueuedTab = CurTab;
		/*
		++ThumbStartsThisFrame;
		QueueWorkshopDecodeThumb(State, *pAsset, CurTab);
		return true;
		*/
		++ThumbStartsThisFrame;
		if(HighPriority)
			++VisibleStartsThisFrame;
		return true;
	}

	int CollectDeleteDirectoryEntries(const char *pName, int IsDir, int DirType, void *pUser)
	{
		(void)DirType;
		if(str_comp(pName, ".") == 0 || str_comp(pName, "..") == 0)
			return 0;
		if(pName[0] == '.')
			return 1;

		auto *pScanUser = static_cast<SDeleteDirectoryScanUser *>(pUser);
		SDeleteDirectoryEntry Entry;
		str_copy(Entry.m_aName, pName);
		Entry.m_IsDir = IsDir != 0;
		pScanUser->m_pEntries->push_back(Entry);
		return 0;
	}

	bool IsPlainSettingsAssetDirectory(IStorage *pStorage, const char *pFolderPath)
	{
		char aPath[2 * IO_MAX_PATH_LENGTH];
		if(!ResolveSettingsAssetSavePath(pStorage, pFolderPath, aPath))
			return false;
#if defined(CONF_FAMILY_WINDOWS)
		const std::wstring WidePath = windows_utf8_to_wide(aPath);
		const DWORD Attributes = GetFileAttributesW(WidePath.c_str());
		return Attributes != INVALID_FILE_ATTRIBUTES &&
		       (Attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
#else
		struct stat Info;
		return lstat(aPath, &Info) == 0 && S_ISDIR(Info.st_mode);
#endif
	}

	bool RemoveFolderTree(IStorage *pStorage, const char *pFolderPath)
	{
		if(!IsPlainSettingsAssetDirectory(pStorage, pFolderPath))
			return false;

		std::vector<SDeleteDirectoryEntry> vEntries;
		SDeleteDirectoryScanUser User{&vEntries};
		if(pStorage->ListDirectoryChecked(IStorage::TYPE_SAVE, pFolderPath, CollectDeleteDirectoryEntries, &User) != EFsListDirectoryResult::SUCCESS)
			return false;

		for(const SDeleteDirectoryEntry &Entry : vEntries)
		{
			char aChildPath[IO_MAX_PATH_LENGTH];
			if(str_length(pFolderPath) + 1 + str_length(Entry.m_aName) >= IO_MAX_PATH_LENGTH)
				return false;
			str_format(aChildPath, sizeof(aChildPath), "%s/%s", pFolderPath, Entry.m_aName);
			const bool Removed = Entry.m_IsDir ? RemoveFolderTree(pStorage, aChildPath) : pStorage->RemoveFile(aChildPath, IStorage::TYPE_SAVE);
			if(!Removed)
				return false;
		}

		return pStorage->RemoveFolder(pFolderPath, IStorage::TYPE_SAVE);
	}

	void GuessUrlExtension(const char *pUrl, char *pOutExt, int OutExtSize)
	{
		str_copy(pOutExt, "png", OutExtSize);
		if(!pUrl || pUrl[0] == '\0')
			return;

		char aUrl[IO_MAX_PATH_LENGTH];
		str_copy(aUrl, pUrl, sizeof(aUrl));
		if(const char *pQuery = str_find(aUrl, "?"))
			aUrl[pQuery - aUrl] = '\0';

		const char *pSlash = str_rchr(aUrl, '/');
		const char *pDot = str_rchr(aUrl, '.');
		if(!pDot || (pSlash && pDot < pSlash))
			return;

		char aExt[16];
		str_copy(aExt, pDot + 1, sizeof(aExt));
		if(aExt[0] == '\0' || str_length(aExt) > 8)
			return;

		for(char &c : aExt)
		{
			if(c >= 'A' && c <= 'Z')
				c = c - 'A' + 'a';
			if(!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
				return;
		}
		str_copy(pOutExt, aExt, OutExtSize);
	}

	void SanitizeFilenameInPlace(char *pFilename)
	{
		str_sanitize_filename(pFilename);
		for(char *pChar = pFilename; *pChar != '\0'; ++pChar)
		{
			if(*pChar == ' ')
				*pChar = '_';
		}
	}

	std::string BuildSafeFilename(const char *pName, const char *pFallbackName, const char *pExt)
	{
		char aName[128];
		if(pName && pName[0] != '\0')
			str_copy(aName, pName, sizeof(aName));
		else
			str_copy(aName, pFallbackName, sizeof(aName));
		SanitizeFilenameInPlace(aName);
		if(aName[0] == '\0')
			str_copy(aName, pFallbackName, sizeof(aName));

		char aDotExt[20];
		str_format(aDotExt, sizeof(aDotExt), ".%s", pExt);

		char aFilename[160];
		if(str_endswith_nocase(aName, aDotExt))
			str_copy(aFilename, aName, sizeof(aFilename));
		else
			str_format(aFilename, sizeof(aFilename), "%s%s", aName, aDotExt);
		return aFilename;
	}

	std::string UniqueWorkshopAssetBaseName(const SAssetResourceCategory &Category, std::string_view PreferredBaseName, const char *pAssetId, const std::unordered_set<std::string> &vUsedLocalNames)
	{
		std::string BaseName(PreferredBaseName);
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
			return BaseName;

		const bool ReservedName = IsReservedNamedSingleFileAssetName(Category, BaseName);
		const bool DuplicateName = vUsedLocalNames.contains(BaseName);
		if(!ReservedName && !DuplicateName)
			return BaseName;

		char aSafeId[80];
		str_copy(aSafeId, pAssetId != nullptr && pAssetId[0] != '\0' ? pAssetId : "workshop", sizeof(aSafeId));
		SanitizeFilenameInPlace(aSafeId);
		if(aSafeId[0] == '\0')
			str_copy(aSafeId, "workshop", sizeof(aSafeId));

		std::string Candidate = BaseName + "_" + aSafeId;
		int Suffix = 2;
		while(IsReservedNamedSingleFileAssetName(Category, Candidate) || vUsedLocalNames.contains(Candidate))
		{
			Candidate = BaseName + "_" + aSafeId + "_" + std::to_string(Suffix);
			++Suffix;
		}

		return Candidate;
	}

	template<typename TName>
	bool EnsureDefaultAssetVisible(const SAssetResourceCategory &Category, std::vector<TName> &vAssetList, int Tab)
	{
		const bool HasDefault = std::any_of(vAssetList.begin(), vAssetList.end(), [](const TName &Item) { return IsProtectedDefaultAsset(Item.m_aName); });
		const bool NeedsBlank = AssetResourceSupportsBlank(Category) && std::none_of(vAssetList.begin(), vAssetList.end(), [](const TName &Item) { return IsBlankAssetName(Item.m_aName); });
		if(HasDefault && !NeedsBlank)
			return true;
		try
		{
			std::vector<CMenus::SSettingsAssetMergeEntry> vEntries;
			vEntries.reserve(2);
			if(!HasDefault)
			{
				CMenus::SSettingsAssetMergeEntry Entry;
				str_copy(Entry.m_aName, "default");
				vEntries.push_back(Entry);
			}
			if(NeedsBlank)
			{
				CMenus::SSettingsAssetMergeEntry Entry;
				str_copy(Entry.m_aName, QM_BLANK_ASSET_NAME);
				vEntries.push_back(Entry);
			}
			return TryMergeSettingsAssetEntries(vAssetList, vEntries, [](auto &, const auto &) {}, [Tab]() noexcept { InvalidateSettingsAssetSearchView(Tab); });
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

	static const char *AssetCardDisplayName(const CMenus::SCustomItem *pItem)
	{
		if(pItem == nullptr)
			return "";
		const char *pDisplayName = pItem->m_aDisplayName[0] != '\0' ? pItem->m_aDisplayName : pItem->m_aName;
		if(str_comp(pDisplayName, "entity_bg (Workshop)") == 0)
			return Localize("entity_bg (Workshop)");
		// 客户端自带的空白材质用本地化名称显示，不把内部名 "blank" 直接摆给用户。
		if(IsBlankAssetName(pDisplayName))
			return Localize("Blank material");
		return pDisplayName;
	}

	static bool IsCustomAssetSelectedByTab(int Tab, const char *pName)
	{
		if(pName == nullptr || pName[0] == '\0')
			return false;
		if(Tab == ASSETS_TAB_ENTITIES)
			return str_comp(pName, g_Config.m_ClAssetsEntities) == 0;
		if(Tab == ASSETS_TAB_GAME)
			return str_comp(pName, g_Config.m_ClAssetGame) == 0;
		if(Tab == ASSETS_TAB_EMOTICONS)
			return str_comp(pName, g_Config.m_ClAssetEmoticons) == 0;
		if(Tab == ASSETS_TAB_PARTICLES)
			return str_comp(pName, g_Config.m_ClAssetParticles) == 0;
		if(Tab == ASSETS_TAB_HUD)
			return str_comp(pName, g_Config.m_ClAssetHud) == 0;
		if(Tab == ASSETS_TAB_GUI_CURSOR)
			return str_comp(pName, g_Config.m_ClAssetGuiCursor) == 0;
		if(Tab == ASSETS_TAB_ARROW)
			return str_comp(pName, g_Config.m_ClAssetArrow) == 0;
		if(Tab == ASSETS_TAB_STRONG_WEAK)
			return str_comp(pName, g_Config.m_ClAssetStrongWeak) == 0;
		if(Tab == ASSETS_TAB_ENTITY_BG)
			return IsEntityBgConfigSelected(pName);
		if(Tab == ASSETS_TAB_EXTRAS)
			return str_comp(pName, g_Config.m_ClAssetExtras) == 0;
		return false;
	}

	struct SNamedSingleFileNameScanUser
	{
		std::vector<std::string> *m_pNames;
	};

	int CollectNamedSingleFileAssetNamesCallback(const char *pName, int IsDir, int DirType, void *pUser)
	{
		(void)DirType;
		if(IsDir || pName[0] == '.')
			return 0;
		if(!str_endswith(pName, ".png"))
			return 0;

		auto *pScanUser = static_cast<SNamedSingleFileNameScanUser *>(pUser);
		char aName[IO_MAX_PATH_LENGTH];
		str_truncate(aName, sizeof(aName), pName, str_length(pName) - 4);
		pScanUser->m_pNames->emplace_back(aName);
		return 0;
	}

	bool WriteLegacyAssetImportFile(IStorage *pStorage, const char *pPath, const void *pData, unsigned Size)
	{
		char aTempPath[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), pPath);
		IOHANDLE File = pStorage->OpenFile(aTempPath, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE);
		if(!File)
			return false;

		const bool Written = io_write(File, pData, Size) == Size && io_error(File) == 0;
		const bool Closed = io_close(File) == 0;
		if(Written && Closed && !pStorage->FileExists(pPath, IStorage::TYPE_SAVE) &&
			pStorage->RenameFile(aTempPath, pPath, IStorage::TYPE_SAVE, false))
			return true;

		pStorage->RemoveFile(aTempPath, IStorage::TYPE_SAVE);
		return false;
	}

	void CollectNamedSingleFileAssetNames(IStorage *pStorage, const SAssetResourceCategory &Category, std::vector<std::string> &vAssetNames)
	{
		vAssetNames.clear();
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
			return;

		SNamedSingleFileNameScanUser ScanUser{&vAssetNames};
		pStorage->ListDirectory(IStorage::TYPE_ALL, Category.m_pInstallFolder, CollectNamedSingleFileAssetNamesCallback, &ScanUser);
		::EnsureDefaultAssetVisible(vAssetNames);
		::EnsureBlankAssetVisible(vAssetNames);
	}

	std::string LocalNameFromNamedSingleFileInstallPath(const SAssetResourceCategory &Category, std::string_view InstallPath)
	{
		if(InstallPath.empty())
			return {};

		const std::string Prefix = std::string(Category.m_pInstallFolder) + "/";
		if(InstallPath.size() >= Prefix.size() && InstallPath.substr(0, Prefix.size()) == Prefix)
			InstallPath.remove_prefix(Prefix.size());
		if(const size_t SlashPos = InstallPath.find_last_of('/'); SlashPos != std::string_view::npos)
			InstallPath = InstallPath.substr(SlashPos + 1);
		if(const size_t DotPos = InstallPath.find_last_of('.'); DotPos != std::string_view::npos)
			InstallPath = InstallPath.substr(0, DotPos);
		return std::string(InstallPath);
	}

	void BuildNamedSingleFileWorkshopInstallInfo(const SAssetResourceCategory &Category, const SWorkshopHudAsset &Asset, std::string &OutLocalName, std::string &OutInstallPath)
	{
		OutLocalName.clear();
		OutInstallPath.clear();
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE || Asset.m_DownloadUrl.empty())
			return;

		std::unordered_set<std::string> vUsedLocalNames;
		char aExt[16];
		GuessUrlExtension(Asset.m_DownloadUrl.c_str(), aExt, sizeof(aExt));
		std::string SafeInstallName = BuildSafeFilename(Asset.m_Name.c_str(), Asset.m_Id.c_str(), aExt);
		const size_t DotPos = SafeInstallName.find_last_of('.');
		const std::string PreferredLocalBaseName = DotPos == std::string::npos ? SafeInstallName : SafeInstallName.substr(0, DotPos);
		const std::string LocalBaseName = UniqueWorkshopAssetBaseName(Category, PreferredLocalBaseName, Asset.m_Id.c_str(), vUsedLocalNames);
		if(LocalBaseName != PreferredLocalBaseName)
			SafeInstallName = LocalBaseName + "." + aExt;

		OutLocalName = LocalBaseName;
		OutInstallPath = std::string(Category.m_pInstallFolder) + "/" + SafeInstallName;
	}

	std::string FindLegacyMigratedNamedSingleFileInstallPath(IStorage *pStorage, const SAssetResourceCategory &Category, std::string_view LegacyBaseName)
	{
		if(pStorage == nullptr || LegacyBaseName.empty())
			return {};

		std::vector<std::string> vSaveNames;
		SNamedSingleFileNameScanUser ScanUser{&vSaveNames};
		pStorage->ListDirectory(IStorage::TYPE_SAVE, Category.m_pInstallFolder, CollectNamedSingleFileAssetNamesCallback, &ScanUser);

		const std::string Prefix = std::string(LegacyBaseName) + "_local";
		std::string BestName;
		int BestPriority = 0x7fffffff;
		for(const std::string &Name : vSaveNames)
		{
			if(Name == Prefix)
			{
				BestName = Name;
				break;
			}

			if(Name.size() <= Prefix.size() + 1 || Name.compare(0, Prefix.size() + 1, Prefix + "_") != 0)
				continue;

			const char *pSuffix = Name.c_str() + Prefix.size() + 1;
			int SuffixValue = 0;
			if(!str_toint(pSuffix, &SuffixValue) || SuffixValue < 2)
				continue;
			if(SuffixValue < BestPriority)
			{
				BestPriority = SuffixValue;
				BestName = Name;
			}
		}

		if(BestName.empty())
			return {};
		return std::string(Category.m_pInstallFolder) + "/" + BestName + ".png";
	}

	void NormalizeNamedSingleFileWorkshopAsset(SWorkshopHudAsset &Asset, IStorage *pStorage, const SAssetResourceCategory &Category)
	{
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
			return;

		const std::string CachedInstallPath = Asset.m_InstallPath;
		const std::string CachedLocalName = !Asset.m_LocalName.empty() ? Asset.m_LocalName : LocalNameFromNamedSingleFileInstallPath(Category, CachedInstallPath);

		std::string CanonicalLocalName;
		std::string CanonicalInstallPath;
		BuildNamedSingleFileWorkshopInstallInfo(Category, Asset, CanonicalLocalName, CanonicalInstallPath);
		if(CanonicalInstallPath.empty())
			return;

		if(pStorage != nullptr && pStorage->FileExists(CanonicalInstallPath.c_str(), IStorage::TYPE_SAVE))
		{
			Asset.m_LocalName = CanonicalLocalName;
			Asset.m_InstallPath = CanonicalInstallPath;
			return;
		}

		if(!CachedInstallPath.empty() && pStorage != nullptr && pStorage->FileExists(CachedInstallPath.c_str(), IStorage::TYPE_SAVE))
		{
			Asset.m_LocalName = !CachedLocalName.empty() ? CachedLocalName : CanonicalLocalName;
			Asset.m_InstallPath = CachedInstallPath;
			return;
		}

		if(IsReservedNamedSingleFileAssetName(Category, CachedLocalName))
		{
			const std::string MigratedInstallPath = FindLegacyMigratedNamedSingleFileInstallPath(pStorage, Category, CachedLocalName);
			if(!MigratedInstallPath.empty())
			{
				Asset.m_LocalName = LocalNameFromNamedSingleFileInstallPath(Category, MigratedInstallPath);
				Asset.m_InstallPath = MigratedInstallPath;
				return;
			}
		}

		Asset.m_LocalName = CanonicalLocalName;
		Asset.m_InstallPath = CanonicalInstallPath;
	}

	void UpdateNamedSingleFileConfigSelectionAfterMigration(const SAssetResourceCategory &Category, const char *pOldName, const char *pNewName)
	{
		if(str_comp(Category.m_pId, "gui_cursor") == 0)
		{
			if(str_comp(g_Config.m_ClAssetGuiCursor, pOldName) == 0)
				str_copy(g_Config.m_ClAssetGuiCursor, pNewName, sizeof(g_Config.m_ClAssetGuiCursor));
		}
		else if(str_comp(Category.m_pId, "arrow") == 0)
		{
			if(str_comp(g_Config.m_ClAssetArrow, pOldName) == 0)
				str_copy(g_Config.m_ClAssetArrow, pNewName, sizeof(g_Config.m_ClAssetArrow));
		}
		else if(str_comp(Category.m_pId, "strong_weak") == 0)
		{
			if(str_comp(g_Config.m_ClAssetStrongWeak, pOldName) == 0)
				str_copy(g_Config.m_ClAssetStrongWeak, pNewName, sizeof(g_Config.m_ClAssetStrongWeak));
		}
	}

	bool MigrateReservedNamedSingleFileAssets(IStorage *pStorage, const SAssetResourceCategory &Category)
	{
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
			return true;

		std::vector<std::string> vExistingNames;
		std::vector<std::string> vSaveNames;
		try
		{
			CollectNamedSingleFileAssetNames(pStorage, Category, vExistingNames);
			SNamedSingleFileNameScanUser ScanUser{&vSaveNames};
			pStorage->ListDirectory(IStorage::TYPE_SAVE, Category.m_pInstallFolder, CollectNamedSingleFileAssetNamesCallback, &ScanUser);
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}

		for(const std::string &Name : vSaveNames)
		{
			if(IsProtectedDefaultAsset(Name) || !IsReservedNamedSingleFileAssetName(Category, Name))
				continue;

			const auto Migration = TryMigrateReservedNamedSingleFileAsset(pStorage, Category, Name.c_str(), vExistingNames, IStorage::TYPE_SAVE);
			if(Migration.m_PreparationFailed)
				return false;
			if(Migration.m_Renamed)
				UpdateNamedSingleFileConfigSelectionAfterMigration(Category, Name.c_str(), Migration.m_Name.c_str());
		}
		return true;
	}

	void TryImportLegacySingleFileAsset(IStorage *pStorage, const SAssetResourceCategory &Category)
	{
		if(Category.m_Kind != EAssetResourceKind::NAMED_SINGLE_FILE)
			return;

		char aMarkerPath[IO_MAX_PATH_LENGTH];
		str_format(aMarkerPath, sizeof(aMarkerPath), "%s/.legacy_imported", Category.m_pInstallFolder);
		if(pStorage->FileExists(aMarkerPath, IStorage::TYPE_SAVE))
			return;

		const char *pLegacySourcePath = LegacySingleFileAssetSourcePath(Category);
		if(pLegacySourcePath == nullptr || !pStorage->FileExists(pLegacySourcePath, IStorage::TYPE_SAVE))
			return;

		std::vector<std::string> vExistingNames;
		CollectNamedSingleFileAssetNames(pStorage, Category, vExistingNames);
		const std::string ImportedAssetName = NextLegacyAssetName(vExistingNames);

		pStorage->CreateFolder("assets", IStorage::TYPE_SAVE);
		pStorage->CreateFolder(Category.m_pInstallFolder, IStorage::TYPE_SAVE);

		char aTargetPath[IO_MAX_PATH_LENGTH];
		str_format(aTargetPath, sizeof(aTargetPath), "%s/%s.png", Category.m_pInstallFolder, ImportedAssetName.c_str());
		CQmCheckedFileData Data;
		if(!Data.Read(*pStorage, pLegacySourcePath, IStorage::TYPE_SAVE, LOCAL_ASSET_PREVIEW_MAX_FILE_SIZE) ||
			!WriteLegacyAssetImportFile(pStorage, aTargetPath, Data.Data(), Data.Size()))
			return;

		if(!WriteLegacyAssetImportFile(pStorage, aMarkerPath, ImportedAssetName.data(), static_cast<unsigned>(ImportedAssetName.size())))
			pStorage->RemoveFile(aTargetPath, IStorage::TYPE_SAVE);
	}

	// 两种目录格式共用安装路径和缩略图缓存。
	static bool FinalizeWorkshopAsset(SWorkshopHudAsset &Asset, const SAssetResourceCategory &Category,
		std::unordered_set<std::string> &vUsedLocalNames)
	{
		char aExt[16];
		GuessUrlExtension(Asset.m_DownloadUrl.c_str(), aExt, sizeof(aExt));
		if(aExt[0] == '\0')
			str_copy(aExt, "png", sizeof(aExt));

		std::string SafeInstallName = BuildSafeFilename(Asset.m_Name.c_str(), Asset.m_Id.c_str(), aExt);
		const size_t DotPos = SafeInstallName.find_last_of('.');
		const std::string PreferredLocalBaseName = DotPos == std::string::npos ? SafeInstallName : SafeInstallName.substr(0, DotPos);
		const std::string LocalBaseName = UniqueWorkshopAssetBaseName(Category, PreferredLocalBaseName, Asset.m_Id.c_str(), vUsedLocalNames);
		if(LocalBaseName != PreferredLocalBaseName)
			SafeInstallName = LocalBaseName + "." + aExt;
		if(str_comp(Category.m_pId, "entity_bg") == 0)
			Asset.m_LocalName = "entity_bg/" + LocalBaseName;
		else
			Asset.m_LocalName = LocalBaseName;
		vUsedLocalNames.insert(Asset.m_LocalName);
		char aInstallPath[IO_MAX_PATH_LENGTH];
		str_format(aInstallPath, sizeof(aInstallPath), "%s/%s", Category.m_pInstallFolder, SafeInstallName.c_str());
		Asset.m_InstallPath = aInstallPath;
		if(str_comp(Category.m_pId, "entity_bg") == 0)
			NormalizeEntityBgWorkshopAsset(Asset, nullptr);

		char aSafeId[80];
		str_copy(aSafeId, Asset.m_Id.c_str(), sizeof(aSafeId));
		SanitizeFilenameInPlace(aSafeId);
		if(aSafeId[0] == '\0')
			str_copy(aSafeId, "asset", sizeof(aSafeId));
		char aThumbPath[IO_MAX_PATH_LENGTH];
		// Always use webp for thumbnail cache to save space
		str_format(aThumbPath, sizeof(aThumbPath), "%s/%s.webp", qm_storage::CACHE_WORKSHOP_THUMBS_DIR, aSafeId);
		Asset.m_ThumbCachePath = aThumbPath;
		return WorkshopAssetHasRequiredDownloadUrl(Category.m_pId, !Asset.m_DownloadUrl.empty());
	}

	bool ParseWorkshopAssets(const json_value *pRoot, const SAssetResourceCategory &Category, std::vector<SWorkshopHudAsset> &vOut, char *pErr, int ErrSize)
	{
		std::vector<SWorkshopTexture> vTextures;
		if(!ParseWorkshopTextureCatalog(pRoot, Category, vTextures, pErr, ErrSize))
			return false;

		vOut.clear();
		vOut.reserve(vTextures.size());
		std::unordered_set<std::string> vUsedLocalNames;
		for(SWorkshopTexture &Texture : vTextures)
		{
			SWorkshopHudAsset Asset(std::move(Texture));
			Asset.m_Author = NormalizeWorkshopAuthorName(Asset.m_Author.c_str());
			if(FinalizeWorkshopAsset(Asset, Category, vUsedLocalNames))
				vOut.push_back(std::move(Asset));
		}
		std::sort(vOut.begin(), vOut.end(), [](const SWorkshopHudAsset &Left, const SWorkshopHudAsset &Right) { return str_comp(Left.m_Name.c_str(), Right.m_Name.c_str()) < 0; });
		return true;
	}

	void ResetWorkshopState(SWorkshopHudState &WorkshopState, IGraphics *pGraphics, bool AbortTasks)
	{
		if(AbortTasks && WorkshopState.m_pListTask)
		{
			WorkshopState.m_pListTask->Abort();
		}
		WorkshopState.m_pListTask.reset();

		for(SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
		{
			ResetWorkshopAssetRuntimeState(Asset, pGraphics, AbortTasks);
		}

		WorkshopState.m_vAssets.clear();
		ClearWorkshopDecodeThumbQueue(WorkshopState);
		ClearWorkshopReadyThumbQueue(WorkshopState);
		WorkshopState.m_Requested = false;
		WorkshopState.m_RefreshRequested = false;
		WorkshopState.m_LoadFailed = false;
		WorkshopState.m_UsingStaticCatalog = false;
		// Keep m_CacheTime and m_LastRefreshTime for cache reuse
		str_copy(WorkshopState.m_aError, "");
	}

	// Serialize Workshop assets to JSON file for local cache
	static bool SaveWorkshopCache(SWorkshopHudState &WorkshopState, IStorage *pStorage, const char *pCachePath)
	{
		qm_storage::EnsureFolder(pStorage, qm_storage::CACHE_WORKSHOP_CATALOG_DIR);
		char aFullPath[IO_MAX_PATH_LENGTH];
		str_format(aFullPath, sizeof(aFullPath), "%s/%s", qm_storage::CACHE_WORKSHOP_CATALOG_DIR, pCachePath);

		char aTempPath[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), aFullPath);
		IOHANDLE File = pStorage->OpenFile(aTempPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;

		CJsonFileWriter Writer(File);
		Writer.BeginArray();
		for(const SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
			WriteCachedWorkshopTexture(Writer, Asset, Asset.m_InstallPath.c_str());
		Writer.EndArray();
		if(Writer.Finish() && pStorage->RenameFile(aTempPath, aFullPath, IStorage::TYPE_SAVE, false))
			return true;
		pStorage->RemoveFile(aTempPath, IStorage::TYPE_SAVE);
		return false;
	}

	// Load Workshop assets from local cache
	static bool LoadWorkshopCache(SWorkshopHudState &WorkshopState, IStorage *pStorage, const char *pCachePath)
	{
		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(s_CurCustomTab);
		if(pCategory == nullptr)
			return false;
		char aFullPath[IO_MAX_PATH_LENGTH];
		str_format(aFullPath, sizeof(aFullPath), "%s/%s", qm_storage::CACHE_WORKSHOP_CATALOG_DIR, pCachePath);

		IOHANDLE File = pStorage->OpenFile(aFullPath, IOFLAG_READ, IStorage::TYPE_SAVE);
		if(!File)
			return false;

		std::string Buffer;
		if(!QmReadFileBounded(File, 1024 * 1024, Buffer))
			return false;
		const std::unique_ptr<json_value, decltype(&json_value_free)> pJson(JsonParse(Buffer.data(), Buffer.size()), json_value_free);
		if(!pJson || pJson->type != json_array)
			return false;

		std::vector<SWorkshopHudAsset> vLoadedAssets;
		ClearWorkshopDecodeThumbQueue(WorkshopState);
		ClearWorkshopReadyThumbQueue(WorkshopState);
		bool MissingDownloadMetadata = false;
		for(unsigned i = 0; i < pJson->u.array.length; ++i)
		{
			json_value *pItem = pJson->u.array.values[i];
			if(pItem->type != json_object)
				continue;

			SWorkshopHudAsset Asset(ReadCachedWorkshopTexture(*pItem, *pCategory));
			Asset.m_Author = NormalizeWorkshopAuthorName(Asset.m_Author.c_str());
			const json_value *pInstallPath = json_object_get(pItem, "install_path");
			if(pInstallPath->type == json_string)
				Asset.m_InstallPath = json_string_get(pInstallPath);
			// 旧缓存内保存的是迁移前的缩略图路径；身份 id 不变，按当前布局重建。
			if(!Asset.m_Id.empty())
			{
				char aSafeId[80];
				str_copy(aSafeId, Asset.m_Id.c_str(), sizeof(aSafeId));
				SanitizeFilenameInPlace(aSafeId);
				if(aSafeId[0] == '\0')
					str_copy(aSafeId, "asset", sizeof(aSafeId));
				char aThumbPath[IO_MAX_PATH_LENGTH];
				str_format(aThumbPath, sizeof(aThumbPath), "%s/%s.webp", qm_storage::CACHE_WORKSHOP_THUMBS_DIR, aSafeId);
				Asset.m_ThumbCachePath = aThumbPath;
			}
			if(Asset.m_DownloadUrl.empty())
			{
				MissingDownloadMetadata = true;
				continue;
			}
			RepairWorkshopAssetInstallState(*pCategory, Asset, pStorage);
			if(Asset.m_LocalName.empty() && !Asset.m_InstallPath.empty())
				Asset.m_LocalName = WorkshopLocalNameFromInstallPath(Asset.m_InstallPath.c_str());
			vLoadedAssets.push_back(std::move(Asset));
		}

		if(MissingDownloadMetadata)
			return false;
		WorkshopState.m_vAssets = std::move(vLoadedAssets);
		return !WorkshopState.m_vAssets.empty();
	}

	// Get cache filename for a workshop tab
	static const char *GetWorkshopCacheFilename(int Tab)
	{
		switch(Tab)
		{
		case ASSETS_TAB_HUD: return "workshop_hud.json";
		case ASSETS_TAB_ENTITIES: return "workshop_entities.json";
		case ASSETS_TAB_GAME: return "workshop_game.json";
		case ASSETS_TAB_EMOTICONS: return "workshop_emoticons.json";
		case ASSETS_TAB_PARTICLES: return "workshop_particles.json";
		case ASSETS_TAB_GUI_CURSOR: return "workshop_gui_cursor.json";
		case ASSETS_TAB_ARROW: return "workshop_arrow.json";
		case ASSETS_TAB_STRONG_WEAK: return "workshop_strong_weak.json";
		case ASSETS_TAB_ENTITY_BG: return "workshop_entity_bg.json";
		case ASSETS_TAB_EXTRAS: return "workshop_extras.json";
		default: return nullptr;
		}
	}

	bool DeleteLocalAssetByTab(IStorage *pStorage, int CurTab, const char *pAssetName, const char *pInstallPath = nullptr)
	try
	{
		if(IsProtectedAssetName(pAssetName))
			return false;

		const char *pSubFolder = nullptr;
		switch(CurTab)
		{
		case ASSETS_TAB_ENTITIES: pSubFolder = "entities"; break;
		case ASSETS_TAB_GAME: pSubFolder = "game"; break;
		case ASSETS_TAB_EMOTICONS: pSubFolder = "emoticons"; break;
		case ASSETS_TAB_PARTICLES: pSubFolder = "particles"; break;
		case ASSETS_TAB_HUD: pSubFolder = "hud"; break;
		case ASSETS_TAB_GUI_CURSOR: pSubFolder = "gui_cursor"; break;
		case ASSETS_TAB_ARROW: pSubFolder = "arrow"; break;
		case ASSETS_TAB_STRONG_WEAK: pSubFolder = "strong_weak"; break;
		case ASSETS_TAB_ENTITY_BG:
		{
			char aMapPath[IO_MAX_PATH_LENGTH];
			if(!FindEntityBgLocalAssetFile(pStorage, pAssetName, aMapPath, sizeof(aMapPath)))
				return false;
			const bool Removed = pStorage->RemoveFile(aMapPath, IStorage::TYPE_SAVE);
			if(Removed)
				RemovePersistedLocalAssetAuthor(CurTab, pAssetName, pStorage);
			return Removed;
		}
		case ASSETS_TAB_EXTRAS: pSubFolder = "extras"; break;
		default: return false;
		}

		const std::string_view AssetName(pAssetName);
		if(AssetName.empty() || AssetName == "." || AssetName == ".." || AssetName.find('/') != std::string_view::npos)
			return false;
#if defined(CONF_FAMILY_WINDOWS)
		if(AssetName.find_first_of("\\:") != std::string_view::npos || AssetName.back() == '.' || AssetName.back() == ' ')
			return false;
#endif
		const std::string CategoryPath = std::string("assets/") + pSubFolder;
		const std::string Prefix = CategoryPath + "/";
		const std::string FolderPath = Prefix + pAssetName;
		const std::string SingleFilePath = pInstallPath && pInstallPath[0] != '\0' ? pInstallPath : FolderPath + ".png";
		if(!std::string_view(SingleFilePath).starts_with(Prefix))
			return false;
		const std::string_view Filename = std::string_view(SingleFilePath).substr(Prefix.size());
		if(Filename.empty() || Filename == "." || Filename == ".." || Filename.find('/') != std::string_view::npos)
			return false;
#if defined(CONF_FAMILY_WINDOWS)
		if(Filename.find_first_of("\\:") != std::string_view::npos || Filename.back() == '.' || Filename.back() == ' ')
			return false;
#endif

		if(!IsPlainSettingsAssetDirectory(pStorage, "assets") || !IsPlainSettingsAssetDirectory(pStorage, CategoryPath.c_str()))
			return false;
		char aFullPath[2 * IO_MAX_PATH_LENGTH];
		if(!ResolveSettingsAssetSavePath(pStorage, FolderPath.c_str(), aFullPath) ||
			!ResolveSettingsAssetSavePath(pStorage, SingleFilePath.c_str(), aFullPath))
			return false;

		const bool HasFolder = pStorage->FolderExists(FolderPath.c_str(), IStorage::TYPE_SAVE);
		const bool HasFile = pStorage->FileExists(SingleFilePath.c_str(), IStorage::TYPE_SAVE);
		if((!HasFolder && !HasFile) || (HasFolder && !RemoveFolderTree(pStorage, FolderPath.c_str())) ||
			(HasFile && !pStorage->RemoveFile(SingleFilePath.c_str(), IStorage::TYPE_SAVE)))
			return false;
		RemovePersistedLocalAssetAuthor(CurTab, pAssetName, pStorage);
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

	bool CanDeleteLocalAssetByTab(IStorage *pStorage, int CurTab, const char *pAssetName)
	{
		if(IsProtectedAssetName(pAssetName))
			return false;

		switch(CurTab)
		{
		case ASSETS_TAB_ENTITY_BG:
		{
			char aMapPath[IO_MAX_PATH_LENGTH];
			return FindEntityBgLocalAssetFile(pStorage, pAssetName, aMapPath, sizeof(aMapPath));
		}
		case ASSETS_TAB_ENTITIES:
		case ASSETS_TAB_GAME:
		case ASSETS_TAB_EMOTICONS:
		case ASSETS_TAB_PARTICLES:
		case ASSETS_TAB_HUD:
		case ASSETS_TAB_GUI_CURSOR:
		case ASSETS_TAB_ARROW:
		case ASSETS_TAB_STRONG_WEAK:
		case ASSETS_TAB_EXTRAS:
			return true;
		default:
			return false;
		}
	}
} // namespace

template<typename TName>
static const CMenus::SCustomItem *GetCustomItemFromSearchList(const std::vector<TName *> &vpSearchList, size_t Index)
{
	if(Index >= vpSearchList.size())
		return nullptr;
	return vpSearchList[Index];
}

static const CMenus::SCustomItem *GetCustomItem(int CurTab, size_t Index)
{
	if(CurTab == ASSETS_TAB_ENTITIES)
		return GetCustomItemFromSearchList(gs_vpSearchEntitiesList, Index);
	else if(CurTab == ASSETS_TAB_GAME)
		return GetCustomItemFromSearchList(gs_vpSearchGamesList, Index);
	else if(CurTab == ASSETS_TAB_EMOTICONS)
		return GetCustomItemFromSearchList(gs_vpSearchEmoticonsList, Index);
	else if(CurTab == ASSETS_TAB_PARTICLES)
		return GetCustomItemFromSearchList(gs_vpSearchParticlesList, Index);
	else if(CurTab == ASSETS_TAB_HUD)
		return GetCustomItemFromSearchList(gs_vpSearchHudList, Index);
	else if(CurTab == ASSETS_TAB_GUI_CURSOR)
		return GetCustomItemFromSearchList(gs_vpSearchGuiCursorList, Index);
	else if(CurTab == ASSETS_TAB_ARROW)
		return GetCustomItemFromSearchList(gs_vpSearchArrowList, Index);
	else if(CurTab == ASSETS_TAB_STRONG_WEAK)
		return GetCustomItemFromSearchList(gs_vpSearchStrongWeakList, Index);
	else if(CurTab == ASSETS_TAB_ENTITY_BG)
		return GetCustomItemFromSearchList(gs_vpSearchEntityBgList, Index);
	else if(CurTab == ASSETS_TAB_EXTRAS)
		return GetCustomItemFromSearchList(gs_vpSearchExtrasList, Index);
	dbg_assert_failed("Invalid CurTab: %d", CurTab);
}

static CMenus::SCustomItem *GetCustomItemMutable(int CurTab, size_t Index)
{
	return const_cast<CMenus::SCustomItem *>(GetCustomItem(CurTab, Index));
}

static void PopulateLocalAssetAuthor(CMenus::SCustomItem &Item, int Tab, IStorage *pStorage)
{
	Item.m_aAuthor[0] = '\0';
	if(const char *pPersistedAuthor = FindPersistedLocalAssetAuthor(pStorage, Tab, Item.m_aName))
		str_copy(Item.m_aAuthor, pPersistedAuthor, sizeof(Item.m_aAuthor));
}

void CMenus::RefreshPublishedLocalAssetAuthorsForTab(int Tab)
{
	VisitOwnedSettingsAssetList(Tab, [&](auto &Items) {
		for(auto &Item : Items)
			PopulateLocalAssetAuthor(Item, Tab, Storage());
	});
}

static void ResetCustomItemPreviewState(CMenus::SCustomItem &Item)
{
	Item.DiscardPreviewCpuInput();
	Item.m_PreviewState = CMenus::SCustomItem::PREVIEW_STATE_UNLOADED;
	Item.m_PreviewRequestedTextureSize = 0;
	Item.m_PreviewResidentBytes = 0;
	Item.m_PreviewResized = false;
	Item.m_PreviewHighPriority = false;
}

void CMenus::RecoverSettingsAssetCpuPressure(int CurrentTab, bool Deferred)
{
	m_AssetCpuPressurePending = m_AssetCpuPressurePending || Deferred;
	const uint64_t DeferredSequence = SettingsAssetMemoryDefaultBudget().DeferredSequence();
	if(!m_AssetCpuPressurePending && DeferredSequence == m_LastAssetCpuDeferredSequence)
		return;
	if(CurrentTab < ASSETS_TAB_ENTITIES || CurrentTab >= NUMBER_OF_ASSETS_TABS)
		return;
	const uint64_t Frame = Client()->PerfFrame();
	if(m_LastAssetCpuRecoveryFrame == Frame)
		return;
	m_LastAssetCpuRecoveryFrame = Frame;
	m_LastAssetCpuDeferredSequence = DeferredSequence;
	m_AssetCpuPressurePending = false;
	for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
	{
		if(Tab == CurrentTab)
			continue;
		char aType[64];
		str_format(aType, sizeof(aType), "assets:%s", AssetsSettingsTabName(Tab));
		DiscardSettingsResourcePreviewInputs(gs_SettingsAssetsResourcePreviewCache, gs_SettingsAssetsResourcePreviewUploadScheduler,
			m_vEntityBgPreviewJobs, {aType, nullptr, std::nullopt});
		InvalidateEntityBgMapPreviewJobs({aType, nullptr, std::nullopt}, Graphics());
		++m_aCustomPreviewEpoch[Tab];
		m_aaCustomPreviewDecodeQueue[Tab].clear();
		m_aaCustomPreviewReadyQueue[Tab].clear();
		m_aaCustomPreviewReadyQueued[Tab].clear();
		VisitOwnedSettingsAssetList(Tab, [](auto &Items) {
			for(auto &Item : Items)
			{
				if(Item.m_pDecodeJob || Item.m_PreviewImage.m_pData || Item.m_MemoryLease.HasReservation() ||
					Item.m_PreviewState == SCustomItem::PREVIEW_STATE_LOADING || Item.m_PreviewState == SCustomItem::PREVIEW_STATE_READY)
					Item.DiscardPreviewCpuInput();
			}
		});
		if(SWorkshopHudState *pState = WorkshopStateByTab(Tab))
		{
			ClearWorkshopDecodeThumbQueue(*pState);
			ClearWorkshopReadyThumbQueue(*pState);
			for(auto &Asset : pState->m_vAssets)
			{
				if(Asset.m_pDecodeJob || Asset.m_ThumbImage.m_pData || Asset.m_MemoryLease.HasReservation() ||
					(Asset.m_ThumbQueuedTier != 0 && !Asset.m_pThumbTask))
					DiscardWorkshopThumbCpuInput(Asset);
			}
		}
	}
}

static void CancelLocalAssetPreviewInput(CMenus::SCustomItem &Item, IGraphics *pGraphics)
{
	ResetCustomItemPreviewState(Item);
	if(Item.m_RenderTexture.IsValid())
		pGraphics->UnloadTexture(&Item.m_RenderTexture);
	Item.m_RenderTexture.Invalidate();
}

static void CancelLocalAssetPreviewInput(CMenus::SCustomEntities &Item, IGraphics *pGraphics)
{
	ResetCustomItemPreviewState(Item);
	Item.UnloadTextures(pGraphics);
}

// 列表重建/合并会把预览队列整个清空、epoch 前进，正在解码的句柄随之作废。
// 但条目本身还在：它们的 m_PreviewState 停在 LOADING，解码任务却已经没有队列
// 认领，于是再也不会被重新调度——卡片永远停在灰占位上（实测的「贴图缺失」）。
// 这里把没有贴图、还挂着 LOADING 的条目退回 UNLOADED，下一帧按正常流程重来。
void CMenus::RestartOrphanedCustomPreviewDecodes(int Tab)
{
	VisitOwnedSettingsAssetList(Tab, [&](auto &Items) {
		for(auto &Item : Items)
		{
			if(Item.m_PreviewState == SCustomItem::PREVIEW_STATE_LOADING && !Item.m_RenderTexture.IsValid())
				ResetCustomItemPreviewState(Item);
		}
	});
}

template<typename TName>
static void ClearAssetList(std::vector<TName> &vList, IGraphics *pGraphics)
{
	for(TName &Asset : vList)
	{
		pGraphics->UnloadTexture(&Asset.m_RenderTexture);
		ResetCustomItemPreviewState(Asset);
	}
	vList.clear();
}

void CMenus::SyncEntityBgInstalledWorkshopSources(std::vector<std::string> &vNames, std::unordered_map<std::string, EEntityBgHierarchyEntrySource> &Kinds) const
{
	SWorkshopHudState *pWorkshopState = WorkshopStateByTab(ASSETS_TAB_ENTITY_BG);
	if(pWorkshopState == nullptr)
		return;

	for(auto NameIt = vNames.begin(); NameIt != vNames.end();)
	{
		const auto SourceIt = Kinds.find(*NameIt);
		if(SourceIt != Kinds.end() && SourceIt->second == EEntityBgHierarchyEntrySource::WORKSHOP)
		{
			char aMapPath[IO_MAX_PATH_LENGTH];
			ResolveEntityBgLocalMapPath(Storage(), NameIt->c_str(), IStorage::TYPE_SAVE, aMapPath, sizeof(aMapPath));
			if(aMapPath[0] == '\0' || !Storage()->FileExists(aMapPath, IStorage::TYPE_SAVE))
			{
				Kinds.erase(SourceIt);
				NameIt = vNames.erase(NameIt);
				continue;
			}
		}
		++NameIt;
	}

	for(const SWorkshopHudAsset &Asset : pWorkshopState->m_vAssets)
	{
		if(!Asset.m_Installed || Asset.m_LocalName.empty() ||
			!Storage()->FileExists(Asset.m_InstallPath.c_str(), IStorage::TYPE_SAVE))
			continue;

		if(std::none_of(vNames.begin(), vNames.end(), [&Asset](const std::string &Name) { return Name == Asset.m_LocalName; }))
			vNames.push_back(Asset.m_LocalName);
		const auto ExistingIt = Kinds.find(Asset.m_LocalName);
		if(ExistingIt == Kinds.end())
			Kinds.emplace(Asset.m_LocalName, EEntityBgHierarchyEntrySource::WORKSHOP);
		else
			ExistingIt->second = MergeEntityBgHierarchyEntrySource(ExistingIt->second, EEntityBgHierarchyEntrySource::WORKSHOP);
	}
}

bool CMenus::RefreshEntityBgHierarchyView()
{
	auto Defer = [&] {
		m_EntityBgHierarchyRefreshPending = true;
		m_EntityBgHierarchyRefreshRetryAt = time_get_nanoseconds() + std::chrono::seconds(1);
		return false;
	};
	const SWorkshopHudState *pWorkshopState = WorkshopStateByTab(ASSETS_TAB_ENTITY_BG);
	auto Candidate = TryPrepareSettingsAssetHierarchy<SCustomEntityBg>(
		m_vEntityBgSourceNames, m_vEntityBgSourceKinds, m_aEntityBgCurrentFolder, m_ShowWorkshopAssets,
		pWorkshopState != nullptr && !pWorkshopState->m_vAssets.empty(), s_aFilterInputs[ASSETS_TAB_ENTITY_BG].GetString(),
		[this](auto &vNames, auto &Kinds) { SyncEntityBgInstalledWorkshopSources(vNames, Kinds); },
		[this](auto &Item) { PopulateLocalAssetAuthor(Item, ASSETS_TAB_ENTITY_BG, Storage()); });
	if(!Candidate)
		return Defer();

	try
	{
		const unsigned NextEpoch = m_aCustomPreviewEpoch[ASSETS_TAB_ENTITY_BG] + 1;
		std::deque<SSettingsAssetPreviewHandle> Decode;
		std::deque<SSettingsAssetPreviewHandle> Ready;
		std::unordered_set<std::string> ReadyQueued;
		// 句柄和标记也先准备，不能在交换显示后再因分配失败丢掉在途结果。
		for(size_t Index = 0; Index < Candidate->m_vItems.size(); ++Index)
		{
			const auto &Next = Candidate->m_vItems[Index];
			const auto Previous = std::find_if(m_vEntityBgList.begin(), m_vEntityBgList.end(), [&](const auto &Item) { return Item.m_IsDirectory == Next.m_IsDirectory && str_comp(Item.m_aName, Next.m_aName) == 0; });
			if(Previous == m_vEntityBgList.end())
				continue;
			if(Previous->m_pDecodeJob)
				Decode.push_back({ASSETS_TAB_ENTITY_BG, NextEpoch, Index, Next.m_aName});
			else if(Previous->m_PreviewState == SCustomItem::PREVIEW_STATE_READY && Previous->m_PreviewImage.m_pData)
			{
				SSettingsAssetPreviewHandle Handle{ASSETS_TAB_ENTITY_BG, NextEpoch, Index, Next.m_aName};
				ReadyQueued.insert(SettingsAssetPreviewHandleKey(Handle));
				Ready.push_back(std::move(Handle));
			}
		}

		InvalidateSettingsAssetSearchView(ASSETS_TAB_ENTITY_BG);
		CommitSettingsAssetHierarchy(*Candidate, m_vEntityBgSourceNames, m_vEntityBgSourceKinds, m_vEntityBgList);
		str_copy(m_aEntityBgCurrentFolder, Candidate->m_aCurrentFolder);
		m_aCustomPreviewEpoch[ASSETS_TAB_ENTITY_BG] = NextEpoch;
		m_aaCustomPreviewDecodeQueue[ASSETS_TAB_ENTITY_BG].swap(Decode);
		m_aaCustomPreviewReadyQueue[ASSETS_TAB_ENTITY_BG].swap(Ready);
		m_aaCustomPreviewReadyQueued[ASSETS_TAB_ENTITY_BG].swap(ReadyQueued);
		for(size_t Index = 0; Index < m_vEntityBgList.size(); ++Index)
		{
			auto &Item = m_vEntityBgList[Index];
			Item.m_PreviewEpoch = NextEpoch;
			Item.m_PreviewListIndex = Index;
			if(!Item.m_pDecodeJob && !Item.m_PreviewImage.m_pData &&
				(Item.m_PreviewState == SCustomItem::PREVIEW_STATE_LOADING || Item.m_PreviewState == SCustomItem::PREVIEW_STATE_READY))
				Item.m_PreviewState = Item.m_RenderTexture.IsValid() ? SCustomItem::PREVIEW_STATE_LOADED : SCustomItem::PREVIEW_STATE_UNLOADED;
		}
		m_EntityBgHierarchyRefreshPending = false;
		m_EntityBgHierarchyRefreshRetryAt = std::chrono::nanoseconds(0);
		// 同名资源已转移，候选只持有消失条目的旧纹理。
		for(auto &Previous : Candidate->m_vItems)
		{
			if(Previous.m_RenderTexture.IsValid())
				Graphics()->UnloadTexture(&Previous.m_RenderTexture);
		}
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return Defer();
	}
	catch(const std::length_error &)
	{
		return Defer();
	}
}

void CMenus::CancelLocalAssetPreview(int Tab, const char *pName)
{
	if(Tab < ASSETS_TAB_ENTITIES || Tab >= NUMBER_OF_ASSETS_TABS)
		return;
	auto Cancel = [&](auto &Items) {
		for(auto &Item : Items)
		{
			if(str_comp(Item.m_aName, pName) == 0)
				CancelLocalAssetPreviewInput(Item, Graphics());
		}
	};
	switch(Tab)
	{
	case ASSETS_TAB_ENTITIES: Cancel(m_vEntitiesList); break;
	case ASSETS_TAB_GAME: Cancel(m_vGameList); break;
	case ASSETS_TAB_EMOTICONS: Cancel(m_vEmoticonList); break;
	case ASSETS_TAB_PARTICLES: Cancel(m_vParticlesList); break;
	case ASSETS_TAB_HUD: Cancel(m_vHudList); break;
	case ASSETS_TAB_GUI_CURSOR: Cancel(m_vGuiCursorList); break;
	case ASSETS_TAB_ARROW: Cancel(m_vArrowList); break;
	case ASSETS_TAB_STRONG_WEAK: Cancel(m_vStrongWeakList); break;
	case ASSETS_TAB_ENTITY_BG: Cancel(m_vEntityBgList); break;
	case ASSETS_TAB_EXTRAS: Cancel(m_vExtrasList); break;
	default: break;
	}
	SettingsAssetQueueDiscardAsset(m_aaCustomPreviewDecodeQueue[Tab], m_aaCustomPreviewReadyQueue[Tab], m_aaCustomPreviewReadyQueued[Tab], Tab, pName);
}

void CMenus::ClearCustomItems(int CurTab)
{
	InvalidateSettingsAssetSearchView(CurTab);
	// 这里刷新本地条目，商店目录与下载保持；两种内容代际分开。
	InvalidateAssetsResourcePreviewScope(CurTab, Graphics(), false);
	// Reset async loading state first
	m_aAssetLoadStates[CurTab] = ASSET_LOAD_STATE_UNLOADED;
	m_aAssetLoadRetryAt[CurTab] = std::chrono::nanoseconds(0);
	if(CurTab >= ASSETS_TAB_ENTITIES && CurTab < NUMBER_OF_ASSETS_TABS)
	{
		gs_aAssetWarmupReady[CurTab] = false;
		gs_NextAssetWarmupTab = CurTab;
		m_aAssetPendingMerges[CurTab] = {};
		++m_aAssetLoadGenerations[CurTab];
	}
	++m_aCustomPreviewEpoch[CurTab];
	m_aaCustomPreviewDecodeQueue[CurTab].clear();
	m_aaCustomPreviewReadyQueue[CurTab].clear();
	m_aaCustomPreviewReadyQueued[CurTab].clear();
	if(m_apAssetLoadJobs[CurTab])
	{
		// Note: We don't wait for the job to complete here as it could cause a stall.
		// The job will complete in the background and be ignored on next frame.
		m_apAssetLoadJobs[CurTab].reset();
	}

	if(CurTab == ASSETS_TAB_ENTITIES)
	{
		for(auto &Entity : m_vEntitiesList)
		{
			ResetCustomItemPreviewState(Entity);
			Entity.UnloadTextures(Graphics());
		}
		m_vEntitiesList.clear();
		gs_vpSearchEntitiesList.clear();

		// reload current entities
		GameClient()->m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
	}
	else if(CurTab == ASSETS_TAB_GAME)
	{
		ClearAssetList(m_vGameList, Graphics());
		gs_vpSearchGamesList.clear();

		// reload current game skin
		GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
	}
	else if(CurTab == ASSETS_TAB_EMOTICONS)
	{
		ClearAssetList(m_vEmoticonList, Graphics());
		gs_vpSearchEmoticonsList.clear();

		// reload current emoticons skin
		GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
	}
	else if(CurTab == ASSETS_TAB_PARTICLES)
	{
		ClearAssetList(m_vParticlesList, Graphics());
		gs_vpSearchParticlesList.clear();

		// reload current particles skin
		GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
	}
	else if(CurTab == ASSETS_TAB_HUD)
	{
		ClearAssetList(m_vHudList, Graphics());
		gs_vpSearchHudList.clear();

		// reload current hud skin
		GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
	}
	else if(CurTab == ASSETS_TAB_GUI_CURSOR)
	{
		ClearAssetList(m_vGuiCursorList, Graphics());
		gs_vpSearchGuiCursorList.clear();

		GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
	}
	else if(CurTab == ASSETS_TAB_ARROW)
	{
		ClearAssetList(m_vArrowList, Graphics());
		gs_vpSearchArrowList.clear();

		GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
	}
	else if(CurTab == ASSETS_TAB_STRONG_WEAK)
	{
		ClearAssetList(m_vStrongWeakList, Graphics());
		gs_vpSearchStrongWeakList.clear();

		GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);
	}
	else if(CurTab == ASSETS_TAB_ENTITY_BG)
	{
		ClearAssetList(m_vEntityBgList, Graphics());
		m_vEntityBgSourceNames.clear();
		m_vEntityBgSourceKinds.clear();
		m_aEntityBgCurrentFolder[0] = '\0';
		m_EntityBgHierarchyRefreshPending = false;
		m_EntityBgHierarchyRefreshRetryAt = std::chrono::nanoseconds(0);
		gs_vpSearchEntityBgList.clear();

		GameClient()->m_Background.LoadBackground();
	}
	else if(CurTab == ASSETS_TAB_EXTRAS)
	{
		ClearAssetList(m_vExtrasList, Graphics());
		gs_vpSearchExtrasList.clear();

		// reload current DDNet particles skin
		GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
	}
	else
	{
		dbg_assert_failed("Invalid CurTab: %d", CurTab);
	}
	gs_aInitCustomList[CurTab] = true;
}

void CMenus::InvalidateSettingsAssetResourcePlan()
{
	m_EntityBgHierarchyRefreshPending = false;
	m_EntityBgHierarchyRefreshRetryAt = std::chrono::nanoseconds(0);
	InvalidateSettingsResourcePreviews(gs_SettingsAssetsResourcePreviewCache, gs_SettingsAssetsResourcePreviewUploadScheduler,
		m_vEntityBgPreviewJobs, Graphics(), {}, gs_aAssetsPreviewGenerations, NUMBER_OF_ASSETS_TABS * 2);
	InvalidateEntityBgMapPreviewJobs({}, Graphics());
	for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
	{
		InvalidateSettingsAssetSearchView(Tab);
		if(SWorkshopHudState *pWorkshopState = WorkshopStateByTab(Tab))
			InvalidateWorkshopPreviewInputs(*pWorkshopState, Graphics());
		switch(Tab)
		{
		case ASSETS_TAB_ENTITIES:
			for(auto &Entity : m_vEntitiesList)
			{
				ResetCustomItemPreviewState(Entity);
				Entity.UnloadTextures(Graphics());
			}
			m_vEntitiesList.clear();
			gs_vpSearchEntitiesList.clear();
			break;
		case ASSETS_TAB_GAME:
			ClearAssetList(m_vGameList, Graphics());
			gs_vpSearchGamesList.clear();
			break;
		case ASSETS_TAB_EMOTICONS:
			ClearAssetList(m_vEmoticonList, Graphics());
			gs_vpSearchEmoticonsList.clear();
			break;
		case ASSETS_TAB_PARTICLES:
			ClearAssetList(m_vParticlesList, Graphics());
			gs_vpSearchParticlesList.clear();
			break;
		case ASSETS_TAB_HUD:
			ClearAssetList(m_vHudList, Graphics());
			gs_vpSearchHudList.clear();
			break;
		case ASSETS_TAB_GUI_CURSOR:
			ClearAssetList(m_vGuiCursorList, Graphics());
			gs_vpSearchGuiCursorList.clear();
			break;
		case ASSETS_TAB_ARROW:
			ClearAssetList(m_vArrowList, Graphics());
			gs_vpSearchArrowList.clear();
			break;
		case ASSETS_TAB_STRONG_WEAK:
			ClearAssetList(m_vStrongWeakList, Graphics());
			gs_vpSearchStrongWeakList.clear();
			break;
		case ASSETS_TAB_ENTITY_BG:
			ClearAssetList(m_vEntityBgList, Graphics());
			m_vEntityBgSourceNames.clear();
			m_vEntityBgSourceKinds.clear();
			m_aEntityBgCurrentFolder[0] = '\0';
			gs_vpSearchEntityBgList.clear();
			break;
		case ASSETS_TAB_EXTRAS:
			ClearAssetList(m_vExtrasList, Graphics());
			gs_vpSearchExtrasList.clear();
			break;
		default:
			break;
		}
		m_aAssetPendingMerges[Tab] = {};
		++m_aAssetLoadGenerations[Tab];
		++m_aCustomPreviewEpoch[Tab];
		m_aaCustomPreviewDecodeQueue[Tab].clear();
		m_aaCustomPreviewReadyQueue[Tab].clear();
		m_aaCustomPreviewReadyQueued[Tab].clear();
		m_apAssetLoadJobs[Tab].reset();
		gs_aAssetWarmupReady[Tab] = false;
		m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_UNLOADED;
		m_aAssetLoadRetryAt[Tab] = std::chrono::nanoseconds(0);
		gs_aInitCustomList[Tab] = true;
	}
	gs_NextAssetWarmupTab = ASSETS_TAB_ENTITIES;
}

void CMenus::ClearSettingsAssetPreviewResources()
{
	// 复用硬失效释放本地及共享资源；此时图形接口仍存活，不做等待。
	InvalidateSettingsAssetResourcePlan();
	for(auto &States : gs_aSettingsAssetsCardVisualStates)
	{
		for(auto &Entry : States)
			Entry.second.m_PreviewAppearStart = 0;
	}
	for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
	{
		if(SWorkshopHudState *pWorkshopState = WorkshopStateByTab(Tab))
			ResetWorkshopState(*pWorkshopState, Graphics(), true);
	}
}

template<typename TItem>
static bool PublishSettingsAssetMergeEntriesTyped(std::vector<TItem> &vList, int Tab, const std::vector<CMenus::SSettingsAssetMergeEntry> &vEntries, IStorage *pStorage)
{
	return TryMergeSettingsAssetEntries(vList, vEntries, [&](TItem &Item, const auto &) { PopulateLocalAssetAuthor(Item, Tab, pStorage); }, [Tab]() noexcept { InvalidateSettingsAssetSearchView(Tab); });
}

// 软重扫收尾：扫描结果里已经不存在的条目（被删除的）从这里摘掉，
// 顺带卸载它们的贴图。其余条目原样保留。
template<typename TItem>
static void DropMissingLocalAssetEntriesTyped(std::vector<TItem> &vList, int Tab, IGraphics *pGraphics, const std::vector<CMenus::SSettingsAssetMergeEntry> &vEntries)
{
	auto Keep = [&vEntries](const char *pName) {
		for(const CMenus::SSettingsAssetMergeEntry &Entry : vEntries)
		{
			if(str_comp(Entry.m_aName, pName) == 0)
				return true;
		}
		return false;
	};
	bool Invalidated = false;
	for(auto It = vList.begin(); It != vList.end();)
	{
		if(Keep(It->m_aName) || IsProtectedAssetName(It->m_aName))
		{
			// 「default / 空白材质」是合成的内置条目，不在磁盘扫描结果里，
			// 摘掉它们等于把贴图删了再重建——这正是「贴图弄不见」的来源。
			++It;
			continue;
		}
		if(!Invalidated)
		{
			InvalidateSettingsAssetSearchView(Tab);
			Invalidated = true;
		}
		if constexpr(std::is_same_v<TItem, CMenus::SCustomEntities>)
			It->UnloadTextures(pGraphics);
		pGraphics->UnloadTexture(&It->m_RenderTexture);
		It = vList.erase(It);
	}
}

template<typename FRefresh>
static bool FinalizeSettingsEntityBgScan(const std::vector<CMenus::SSettingsAssetMergeEntry> &vEntries,
	std::vector<std::string> &vSourceNames, std::unordered_map<std::string, EEntityBgHierarchyEntrySource> &SourceKinds, FRefresh Refresh)
{
	std::vector<std::string> vNames;
	std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Kinds;
	try
	{
		vNames.reserve(vEntries.size());
		Kinds.reserve(vEntries.size());
		for(const auto &Entry : vEntries)
		{
			vNames.emplace_back(Entry.m_aName);
			Kinds.emplace(vNames.back(), Entry.m_Source);
		}
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	// 成功刷新时层级会接管扫描结果并同步已安装的工坊项，失败时保留上一份来源。
	vSourceNames.swap(vNames);
	SourceKinds.swap(Kinds);
	if(Refresh())
		return true;
	vSourceNames.swap(vNames);
	SourceKinds.swap(Kinds);
	return false;
}

bool CMenus::PublishSettingsAssetMergeEntries(int Tab, const std::vector<SSettingsAssetMergeEntry> &vEntries)
{
	switch(Tab)
	{
	case ASSETS_TAB_ENTITIES:
		return PublishSettingsAssetMergeEntriesTyped<SCustomEntities>(m_vEntitiesList, Tab, vEntries, Storage());
	case ASSETS_TAB_GAME:
		return PublishSettingsAssetMergeEntriesTyped<SCustomGame>(m_vGameList, Tab, vEntries, Storage());
	case ASSETS_TAB_EMOTICONS:
		return PublishSettingsAssetMergeEntriesTyped<SCustomEmoticon>(m_vEmoticonList, Tab, vEntries, Storage());
	case ASSETS_TAB_PARTICLES:
		return PublishSettingsAssetMergeEntriesTyped<SCustomParticle>(m_vParticlesList, Tab, vEntries, Storage());
	case ASSETS_TAB_HUD:
		return PublishSettingsAssetMergeEntriesTyped<SCustomHud>(m_vHudList, Tab, vEntries, Storage());
	case ASSETS_TAB_GUI_CURSOR:
		return PublishSettingsAssetMergeEntriesTyped<SCustomGuiCursor>(m_vGuiCursorList, Tab, vEntries, Storage());
	case ASSETS_TAB_ARROW:
		return PublishSettingsAssetMergeEntriesTyped<SCustomArrow>(m_vArrowList, Tab, vEntries, Storage());
	case ASSETS_TAB_STRONG_WEAK:
		return PublishSettingsAssetMergeEntriesTyped<SCustomStrongWeak>(m_vStrongWeakList, Tab, vEntries, Storage());
	case ASSETS_TAB_ENTITY_BG:
		// 实体层从完整扫描结果一次替换来源，已安装的工坊项由层级同步负责。
		return true;
	case ASSETS_TAB_EXTRAS:
		return PublishSettingsAssetMergeEntriesTyped<SCustomExtras>(m_vExtrasList, Tab, vEntries, Storage());
	default:
		return true;
	}
}

bool CMenus::TryStartSettingsAssetListJob(int Tab)
{
	try
	{
		auto pJob = std::make_shared<CAssetListLoadJob>(static_cast<CAssetListLoadJob::EAssetType>(Tab), Storage());
		pJob->SetGeneration(m_aAssetLoadGenerations[Tab]);
		if(Engine()->TryAddJob(pJob))
		{
			m_apAssetLoadJobs[Tab] = std::move(pJob);
			m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_LOADING;
			return true;
		}
	}
	catch(const std::bad_alloc &)
	{
		// 未接收时不发布等待状态，保留旧列表和当前代际。
	}
	m_aAssetLoadRetryAt[Tab] = time_get_nanoseconds() + std::chrono::seconds(1);
	return false;
}

bool CMenus::RecoverFailedSettingsAssetListJob(int Tab)
{
	auto pJob = std::static_pointer_cast<CAssetListLoadJob>(m_apAssetLoadJobs[Tab]);
	if(!pJob || !pJob->IsCompleted() || pJob->Succeeded())
		return false;
	m_apAssetLoadJobs[Tab].reset();
	m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_UNLOADED;
	m_aAssetLoadRetryAt[Tab] = time_get_nanoseconds() + std::chrono::seconds(1);
	gs_aAssetWarmupReady[Tab] = false;
	gs_NextAssetWarmupTab = Tab;
	return true;
}

bool CMenus::PrewarmSettingsAssetResources()
{
	if(m_EntityBgHierarchyRefreshPending)
	{
		if(time_get_nanoseconds() < m_EntityBgHierarchyRefreshRetryAt || !RefreshEntityBgHierarchyView())
			return false;
	}
	if(SettingsAssetWarmupAllTabsReady(gs_aAssetWarmupReady, NUMBER_OF_ASSETS_TABS))
		return true;

	for(int Attempts = 0; Attempts < NUMBER_OF_ASSETS_TABS; ++Attempts)
	{
		const int Tab = gs_NextAssetWarmupTab;
		gs_NextAssetWarmupTab = SettingsAssetWarmupNextTab(gs_NextAssetWarmupTab, NUMBER_OF_ASSETS_TABS);
		if(Tab < ASSETS_TAB_ENTITIES || Tab >= NUMBER_OF_ASSETS_TABS || gs_aAssetWarmupReady[Tab])
			continue;

		if(m_aAssetLoadStates[Tab] == ASSET_LOAD_STATE_UNLOADED && time_get_nanoseconds() >= m_aAssetLoadRetryAt[Tab])
		{
			bool PreparedList = true;
			const SAssetResourceCategory *pCurrentCategory = AssetResourceCategoryByTab(Tab);
			switch(Tab)
			{
			case ASSETS_TAB_ENTITIES:
				dbg_assert(pCurrentCategory != nullptr, "entities category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEntitiesList, Tab);
				break;
			case ASSETS_TAB_GAME:
				dbg_assert(pCurrentCategory != nullptr, "game category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGameList, Tab);
				break;
			case ASSETS_TAB_EMOTICONS:
				dbg_assert(pCurrentCategory != nullptr, "emoticons category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEmoticonList, Tab);
				break;
			case ASSETS_TAB_PARTICLES:
				dbg_assert(pCurrentCategory != nullptr, "particles category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vParticlesList, Tab);
				break;
			case ASSETS_TAB_HUD:
				dbg_assert(pCurrentCategory != nullptr, "hud category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vHudList, Tab);
				break;
			case ASSETS_TAB_GUI_CURSOR:
				dbg_assert(pCurrentCategory != nullptr, "gui cursor category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGuiCursorList, Tab);
				break;
			case ASSETS_TAB_ARROW:
				dbg_assert(pCurrentCategory != nullptr, "arrow category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vArrowList, Tab);
				break;
			case ASSETS_TAB_STRONG_WEAK:
				dbg_assert(pCurrentCategory != nullptr, "strong weak category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vStrongWeakList, Tab);
				break;
			case ASSETS_TAB_ENTITY_BG:
			{
				const int SavedTab = s_CurCustomTab;
				s_CurCustomTab = Tab;
				PreparedList = RefreshEntityBgHierarchyView();
				s_CurCustomTab = SavedTab;
				break;
			}
			case ASSETS_TAB_EXTRAS:
				dbg_assert(pCurrentCategory != nullptr, "extras category must exist");
				PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vExtrasList, Tab);
				break;
			default:
				break;
			}

			if(!PreparedList)
				return false;
			if(!TryStartSettingsAssetListJob(Tab))
				return false;
		}

		if(m_aAssetLoadStates[Tab] == ASSET_LOAD_STATE_LOADING &&
			m_apAssetLoadJobs[Tab] &&
			std::static_pointer_cast<CAssetListLoadJob>(m_apAssetLoadJobs[Tab])->IsCompleted())
		{
			auto pJob = std::static_pointer_cast<CAssetListLoadJob>(m_apAssetLoadJobs[Tab]);
			if(!SettingsAssetListJobGenerationMatches(pJob->Generation(), m_aAssetLoadGenerations[Tab]))
			{
				m_apAssetLoadJobs[Tab].reset();
				m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_UNLOADED;
				m_aAssetLoadRetryAt[Tab] = std::chrono::nanoseconds(0);
				gs_aAssetWarmupReady[Tab] = false;
				gs_NextAssetWarmupTab = Tab;
				return false;
			}
			if(RecoverFailedSettingsAssetListJob(Tab))
				return false;
			std::vector<CAssetListLoadJob::SAssetEntry> vEntries = pJob->TakeEntries();
			// 直接重置持有条目的列表，非当前页无需借用过期搜索指针。
			RestartOrphanedCustomPreviewDecodes(Tab);
			++m_aCustomPreviewEpoch[Tab];
			m_aaCustomPreviewDecodeQueue[Tab].clear();
			m_aaCustomPreviewReadyQueue[Tab].clear();
			m_aaCustomPreviewReadyQueued[Tab].clear();
			SSettingsAssetPendingMerge &PendingMerge = m_aAssetPendingMerges[Tab];
			PendingMerge = {};
			PendingMerge.m_Tab = Tab;
			PendingMerge.m_Generation = ++m_aAssetLoadGenerations[Tab];
			PendingMerge.m_vEntries = std::move(vEntries);
			m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_MERGING;
			m_apAssetLoadJobs[Tab].reset();
		}

		if(m_aAssetLoadStates[Tab] == ASSET_LOAD_STATE_MERGING)
		{
			SSettingsAssetPendingMerge &PendingMerge = m_aAssetPendingMerges[Tab];
			if(PendingMerge.m_Tab != Tab || PendingMerge.m_Generation != m_aAssetLoadGenerations[Tab])
			{
				PendingMerge = {};
				m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_UNLOADED;
				m_aAssetLoadRetryAt[Tab] = std::chrono::nanoseconds(0);
				gs_aAssetWarmupReady[Tab] = false;
				gs_NextAssetWarmupTab = Tab;
				return false;
			}
			SSettingsResourceMergeBudget MergeBudget;
			MergeBudget.m_MaxListEntries = 64;
			const size_t MergeStartCursor = PendingMerge.m_Cursor;
			if(!TryPublishSettingsAssetMergeBatch(PendingMerge.m_vEntries, PendingMerge.m_Cursor, MergeBudget, SettingsFrameBudget(),
				   [this, Tab](const auto &vBatch) { return PublishSettingsAssetMergeEntries(Tab, vBatch); }))
				return false;
			const int MergedEntries = (int)(PendingMerge.m_Cursor - MergeStartCursor);
			const int RemainingEntries = (int)(PendingMerge.m_vEntries.size() - PendingMerge.m_Cursor);
			const ESettingsWarmupMissReason MergeReason = PendingMerge.m_Cursor < PendingMerge.m_vEntries.size() ? ESettingsWarmupMissReason::JOB_RESULT_PENDING : ESettingsWarmupMissReason::NONE;

			if(PendingMerge.m_Cursor >= PendingMerge.m_vEntries.size())
			{
				if(Tab != ASSETS_TAB_ENTITY_BG)
					VisitOwnedSettingsAssetList(Tab, [&](auto &Items) { DropMissingLocalAssetEntriesTyped(Items, Tab, Graphics(), PendingMerge.m_vEntries); });
				bool FinalizedList = true;
				const SAssetResourceCategory *pCurrentCategory = AssetResourceCategoryByTab(Tab);
				switch(Tab)
				{
				case ASSETS_TAB_ENTITIES:
					dbg_assert(pCurrentCategory != nullptr, "entities category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEntitiesList, Tab);
					break;
				case ASSETS_TAB_GAME:
					dbg_assert(pCurrentCategory != nullptr, "game category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGameList, Tab);
					break;
				case ASSETS_TAB_EMOTICONS:
					dbg_assert(pCurrentCategory != nullptr, "emoticons category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEmoticonList, Tab);
					break;
				case ASSETS_TAB_PARTICLES:
					dbg_assert(pCurrentCategory != nullptr, "particles category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vParticlesList, Tab);
					break;
				case ASSETS_TAB_HUD:
					dbg_assert(pCurrentCategory != nullptr, "hud category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vHudList, Tab);
					break;
				case ASSETS_TAB_GUI_CURSOR:
					dbg_assert(pCurrentCategory != nullptr, "gui cursor category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGuiCursorList, Tab);
					break;
				case ASSETS_TAB_ARROW:
					dbg_assert(pCurrentCategory != nullptr, "arrow category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vArrowList, Tab);
					break;
				case ASSETS_TAB_STRONG_WEAK:
					dbg_assert(pCurrentCategory != nullptr, "strong weak category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vStrongWeakList, Tab);
					break;
				case ASSETS_TAB_ENTITY_BG:
				{
					const int SavedTab = s_CurCustomTab;
					s_CurCustomTab = Tab;
					FinalizedList = FinalizeSettingsEntityBgScan(PendingMerge.m_vEntries, m_vEntityBgSourceNames, m_vEntityBgSourceKinds,
						[this] { return RefreshEntityBgHierarchyView(); });
					s_CurCustomTab = SavedTab;
					break;
				}
				case ASSETS_TAB_EXTRAS:
					dbg_assert(pCurrentCategory != nullptr, "extras category must exist");
					FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vExtrasList, Tab);
					break;
				default:
					break;
				}
				if(!FinalizedList)
					return false;
				PendingMerge = {};
				m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_LOADED;
				gs_aInitCustomList[Tab] = true;
			}
			LogSettingsResourcePerf(SETTINGS_ASSETS, "merge", MergedEntries, 64, RemainingEntries, MergeReason, 0.0);
		}

		gs_aAssetWarmupReady[Tab] = m_aAssetLoadStates[Tab] == ASSET_LOAD_STATE_LOADED;
		return false;
	}

	return SettingsAssetWarmupAllTabsReady(gs_aAssetWarmupReady, NUMBER_OF_ASSETS_TABS);
}

template<typename TName, typename TCaller>
static void InitAssetList(std::vector<TName> &vAssetList, const char *pAssetPath, FS_LISTDIR_CALLBACK pfnCallback, IStorage *pStorage, TCaller Caller)
{
	if(vAssetList.empty())
	{
		TName AssetItem;
		str_copy(AssetItem.m_aName, "default");
		vAssetList.push_back(AssetItem);

		// load assets
		pStorage->ListDirectory(IStorage::TYPE_ALL, pAssetPath, pfnCallback, Caller);
		std::sort(vAssetList.begin(), vAssetList.end());
	}
	if(vAssetList.size() != gs_aCustomListSize[s_CurCustomTab])
		gs_aInitCustomList[s_CurCustomTab] = true;
}

template<typename TName>
static bool InitSearchList(std::vector<TName *> &vpSearchList, std::vector<TName> &vAssetList)
{
	const char *pFilter = s_aFilterInputs[s_CurCustomTab].GetString();
	return TryBuildSettingsAssetSearchView(vpSearchList, vAssetList, [pFilter](const TName &Asset) {
		if constexpr(std::is_same_v<TName, CMenus::SCustomEntityBg>)
		{
			if(Asset.m_IsDirectory)
				return pFilter[0] == '\0' || str_utf8_find_nocase(Asset.m_aDisplayName, pFilter) != nullptr;
		}
		const char *pDisplayName = Asset.m_aDisplayName[0] != '\0' ? Asset.m_aDisplayName : Asset.m_aName;
		return SearchFilterMatches(pFilter, pDisplayName, Asset.m_aAuthor) || SearchFilterMatches(pFilter, Asset.m_aName, Asset.m_aAuthor);
	});
}

void CMenus::RenderSettingsCustom(CUIRect MainView)
{
	const SSettingsContentMetrics ContentMetrics = ResolveSettingsContentMetrics(MainView.w);
	s_CurCustomTab = std::clamp(s_CurCustomTab, (int)ASSETS_TAB_ENTITIES, NUMBER_OF_ASSETS_TABS - 1);
	if(s_AssetsPreviewOverlay.m_Open && s_AssetsPreviewOverlay.m_PopupSubmitted && !Ui()->IsPopupOpen(&s_AssetsPreviewOverlayPopupId))
		s_AssetsPreviewOverlay.Reset();
	static SAssetsLibrarySortState s_AssetsSortState;
	auto SortLocalAssetView = [&](auto &vpList) {
		const auto LocalAssetPinOrder = [](const auto *pItem) -> int {
			if constexpr(std::is_same_v<std::decay_t<decltype(*pItem)>, CMenus::SCustomEntityBg>)
				return EntityBgLocalAssetPinOrder(pItem->m_IsDirectory, pItem->m_aName);
			if(IsBlankAssetName(pItem->m_aName))
				return 1;
			if(IsProtectedDefaultAsset(pItem->m_aName))
				return 0;
			return -1;
		};
		std::stable_sort(vpList.begin(), vpList.end(), [&](const auto *pLeft, const auto *pRight) {
			return AssetsLibrarySortBefore(
				{AssetCardDisplayName(pLeft), pLeft->m_aName, pLeft->m_aAuthor, LocalAssetPinOrder(pLeft)},
				{AssetCardDisplayName(pRight), pRight->m_aName, pRight->m_aAuthor, LocalAssetPinOrder(pRight)},
				s_AssetsSortState);
		});
	};

	// 卡片换位追随：下载完成/删除后整列让位时滑过去，而不是瞬移。
	// 按槽位序号算差值（不是屏幕矩形），切页换列直接对齐。
	static CQmSlotReflow s_LocalCardReflow;
	static double s_LocalReflowLastSec = -1.0;
	// 资源商店页（本地 + 商店合并在同一个列表里）用的是另一套网格，单独一条轨道。
	static CQmSlotReflow s_CombinedCardReflow;
	static double s_CombinedReflowLastSec = -1.0;

	if(m_AssetsEditorState.m_Open)
	{
		RenderAssetsEditorScreen(MainView);
		return;
	}
	CUIRect TabBar, CustomList, ReloadButton, WorkshopHudView;
	const SSettingsSubTabLayoutFrame AssetsSubTabs = ResolveSettingsSubTabLayout(MainView, ContentMetrics.m_UiScale);
	TabBar = AssetsSubTabs.m_TabBarRect;
	MainView = AssetsSubTabs.m_ContentRect;
	const SSettingsPageLayoutFrame Page = SettingsPageLayout(MainView, ContentMetrics.m_UiScale);
	MainView = Page.m_UnreservedScrollViewport;

	const IUiContext AssetsSearchCtx = SettingsUiContext("settings_assets_search", ContentMetrics.m_UiScale);
	const IUiContext AssetsCardCtx = SettingsUiContext("settings_assets_cards", ContentMetrics.m_UiScale);
	static bool s_AssetsTransitionInitialized = false;
	static int s_PrevAssetsTab = ASSETS_TAB_ENTITIES;
	static int s_AssetsTabSwitchFirstFrame = 0;
	static int s_AssetsTabSwitchCooldownFrames = 0;
	static bool s_AssetsResetListScrollOnTabSwitch = false;
	// 子 tab 切换序号：本地/商店两个卡片网格比对重启入场动画。
	// 网格静态存活、帧帧连续渲染，间隙启发永不触发，须显式序号制（同浏览器/设置页列表）。
	static int s_AssetsListEntryRestartSeq = 0;
	const bool MenuUiPerfEnabled = QmPerfEnabled();
	const auto AssetsUiBudgetStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	gs_SettingsAssetsCardMetadataCacheHits = 0;
	gs_SettingsAssetsCardMetadataCacheMisses = 0;
	gs_SettingsAssetsCardMetadataCacheEvictions = 0;
	auto LogAssetsFramePerfStage = [&](const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr) {
		LogAssetsPerfStageForClient(Client(), pStage, DurationMs, Force, pExtra);
	};

	static CButtonContainer s_aPageTabs[NUMBER_OF_ASSETS_TABS] = {};
	static CQmLocalizedLabelCache s_AssetsTabNames;
	s_AssetsTabNames.Refresh(g_Config.m_ClLanguagefile,
		{
			Localizable("Entities"),
			Localizable("Game"),
			Localizable("Emoticons"),
			Localizable("Particles"),
			Localizable("HUD"),
			Localizable("Mouse"),
			Localizable("Direction Keys"),
			Localizable("Strong Weak Hook"),
			Localizable("Entity Background Image"),
			Localizable("Other"),
		});

	// 胶囊 Tabbar 按标签实测宽度分配槽位：等宽分配会让最长标签（如「实体层背景图」）
	// 超出槽位被裁掉半字、滑块也装不下。槽位先算完，再画容器与滑块，最后画页签文字。
	CUIRect aAssetsTabSlots[NUMBER_OF_ASSETS_TABS];
	float aAssetsTabFontSizes[NUMBER_OF_ASSETS_TABS];
	{
		// 标签在固定字号档下只有语言/图集变化才会变宽，缓存实测宽度避免逐帧测量。
		static std::array<std::string, NUMBER_OF_ASSETS_TABS> s_aTabWidthLabels;
		static std::array<float, NUMBER_OF_ASSETS_TABS> s_aTabTextWidths{};
		static float s_TabWidthFontSize = -1.0f;
		static uint64_t s_TabWidthRevision = 0;
		const float TabFontSize = ui_token::settings::TAB_FONT_SIZE;
		const uint64_t Revision = TextRender()->GlyphAtlasRevision();
		if(Revision != s_TabWidthRevision || TabFontSize != s_TabWidthFontSize)
		{
			s_TabWidthRevision = Revision;
			s_TabWidthFontSize = TabFontSize;
			s_aTabWidthLabels.fill(std::string());
		}
		// 槽位容纳：滑块内缩（两侧）+ 标签横边距（两侧 2）+ 呼吸位。
		constexpr float TabSlotPadding = 2.0f * (ui_widget::CAPSULE_TAB_INDICATOR_INSET + 2.0f) + 8.0f;
		float aDesiredWidths[NUMBER_OF_ASSETS_TABS];
		float DesiredTotal = 0.0f;
		for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
		{
			const char *pLabel = s_AssetsTabNames.Get(Tab);
			const std::string Label = pLabel != nullptr ? pLabel : "";
			if(s_aTabWidthLabels[Tab] != Label)
			{
				s_aTabWidthLabels[Tab] = Label;
				s_aTabTextWidths[Tab] = TextRender()->TextWidth(TabFontSize, Label.c_str());
			}
			aDesiredWidths[Tab] = s_aTabTextWidths[Tab] + TabSlotPadding;
			DesiredTotal += aDesiredWidths[Tab];
		}
		const bool Overflow = DesiredTotal > TabBar.w && DesiredTotal > 0.0f;
		const float Scale = Overflow ? TabBar.w / DesiredTotal : 1.0f;
		const float ExtraPerTab = Overflow ? 0.0f : (TabBar.w - DesiredTotal) / (float)NUMBER_OF_ASSETS_TABS;
		float SlotX = TabBar.x;
		for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
		{
			const float SlotWidth = aDesiredWidths[Tab] * Scale + ExtraPerTab;
			aAssetsTabSlots[Tab] = {SlotX, TabBar.y, SlotWidth, TabBar.h};
			SlotX += SlotWidth;
			// 条宽不足时按比例缩字号兜底（只在物理放不下时发生）；正常宽度保持固定档。
			aAssetsTabFontSizes[Tab] = Overflow && s_aTabTextWidths[Tab] > 0.0f ?
							   std::max(5.0f, TabFontSize * std::max(0.0f, SlotWidth - 4.0f) / s_aTabTextWidths[Tab]) :
							   TabFontSize;
		}
	}
	const int ActiveAssetsTab = std::clamp(s_CurCustomTab, (int)ASSETS_TAB_ENTITIES, (int)NUMBER_OF_ASSETS_TABS - 1);
	const IUiContext AssetsTabBarCtx = TabBarUiContext();
	const int SelectedAssetsTab = ui_widget::CapsuleTabBar(AssetsTabBarCtx, MakeUiScopeHash("settings_assets_tabs_capsule"), aAssetsTabSlots, NUMBER_OF_ASSETS_TABS, ActiveAssetsTab, SettingsCapsuleTabBarStyle());
	if(!Ui()->RenderOnly())
		s_CurCustomTab = SelectedAssetsTab;

	for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
	{
		DoButton_MenuTab(&s_aPageTabs[Tab], s_AssetsTabNames.Get(Tab), s_CurCustomTab == Tab, &aAssetsTabSlots[Tab], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, aAssetsTabFontSizes[Tab], true);
	}

	if(!s_AssetsTransitionInitialized)
	{
		s_PrevAssetsTab = s_CurCustomTab;
		s_AssetsTransitionInitialized = true;
	}
	else if(s_CurCustomTab != s_PrevAssetsTab)
	{
		// 设置页内子页签不做整页横滑（与设置分类切换同规约）：切页由卡片网格
		// 整体淡入重放承担，方向感留给胶囊页签滑块。
		s_PrevAssetsTab = s_CurCustomTab;
		s_AssetsTabSwitchFirstFrame = 1;
		s_AssetsTabSwitchCooldownFrames = AssetsTabSwitchCooldownFrames;
		s_AssetsResetListScrollOnTabSwitch = true;
		++s_AssetsListEntryRestartSeq;
		char aAssetsPerfTab[16];
		str_format(aAssetsPerfTab, sizeof(aAssetsPerfTab), "%d", s_CurCustomTab);
		StartSettingsPerfFixedWindow("settings_assets_tab_switch", SettingsPerfContextName(), CurrentQmUiPerfPage(), aAssetsPerfTab, 30);
	}

	RecoverSettingsAssetCpuPressure(s_CurCustomTab);

	// ============================================================================
	// ASYNC ASSET LIST LOADING
	// ============================================================================
	if(m_EntityBgHierarchyRefreshPending && time_get_nanoseconds() >= m_EntityBgHierarchyRefreshRetryAt)
		RefreshEntityBgHierarchyView();
	// Start async loading if list is empty and not already loading
	if(m_aAssetLoadStates[s_CurCustomTab] == ASSET_LOAD_STATE_UNLOADED && time_get_nanoseconds() >= m_aAssetLoadRetryAt[s_CurCustomTab])
	{
		char aGuiCursorBeforeMigration[sizeof(g_Config.m_ClAssetGuiCursor)];
		char aArrowBeforeMigration[sizeof(g_Config.m_ClAssetArrow)];
		char aStrongWeakBeforeMigration[sizeof(g_Config.m_ClAssetStrongWeak)];
		str_copy(aGuiCursorBeforeMigration, g_Config.m_ClAssetGuiCursor);
		str_copy(aArrowBeforeMigration, g_Config.m_ClAssetArrow);
		str_copy(aStrongWeakBeforeMigration, g_Config.m_ClAssetStrongWeak);
		for(const SAssetResourceCategory &Category : GetAssetResourceCategories())
		{
			if(Category.m_Kind == EAssetResourceKind::NAMED_SINGLE_FILE)
			{
				TryImportLegacySingleFileAsset(Storage(), Category);
				if(!MigrateReservedNamedSingleFileAssets(Storage(), Category))
					return;
			}
		}

		// 迁移可能重写配置里的资源名；只有名字变了或纹理缺失时才需要重载。
		// 每次进资源页都无条件解码三张图会把文本计划阶段拖出十几毫秒。
		const auto NamedImageNeedsReload = [](int ImageId, const char *pBefore, const char *pCurrent) {
			return str_comp(pBefore, pCurrent) != 0 || !g_pData->m_aImages[ImageId].m_Id.IsValid();
		};
		if(NamedImageNeedsReload(IMAGE_CURSOR, aGuiCursorBeforeMigration, g_Config.m_ClAssetGuiCursor))
			GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
		if(NamedImageNeedsReload(IMAGE_ARROW, aArrowBeforeMigration, g_Config.m_ClAssetArrow))
			GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
		if(NamedImageNeedsReload(IMAGE_STRONGWEAK, aStrongWeakBeforeMigration, g_Config.m_ClAssetStrongWeak))
			GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);

		bool PreparedList = true;
		const SAssetResourceCategory *pCurrentCategory = AssetResourceCategoryByTab(s_CurCustomTab);
		switch(s_CurCustomTab)
		{
		case ASSETS_TAB_ENTITIES:
			dbg_assert(pCurrentCategory != nullptr, "entities category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEntitiesList, s_CurCustomTab);
			break;
		case ASSETS_TAB_GAME:
			dbg_assert(pCurrentCategory != nullptr, "game category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGameList, s_CurCustomTab);
			break;
		case ASSETS_TAB_EMOTICONS:
			dbg_assert(pCurrentCategory != nullptr, "emoticons category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEmoticonList, s_CurCustomTab);
			break;
		case ASSETS_TAB_PARTICLES:
			dbg_assert(pCurrentCategory != nullptr, "particles category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vParticlesList, s_CurCustomTab);
			break;
		case ASSETS_TAB_HUD:
			dbg_assert(pCurrentCategory != nullptr, "hud category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vHudList, s_CurCustomTab);
			break;
		case ASSETS_TAB_GUI_CURSOR:
			dbg_assert(pCurrentCategory != nullptr, "gui cursor category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGuiCursorList, s_CurCustomTab);
			break;
		case ASSETS_TAB_ARROW:
			dbg_assert(pCurrentCategory != nullptr, "arrow category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vArrowList, s_CurCustomTab);
			break;
		case ASSETS_TAB_STRONG_WEAK:
			dbg_assert(pCurrentCategory != nullptr, "strong weak category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vStrongWeakList, s_CurCustomTab);
			break;
		case ASSETS_TAB_ENTITY_BG:
			dbg_assert(pCurrentCategory != nullptr, "entity bg category must exist");
			PreparedList = RefreshEntityBgHierarchyView();
			break;
		case ASSETS_TAB_EXTRAS:
			dbg_assert(pCurrentCategory != nullptr, "extras category must exist");
			PreparedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vExtrasList, s_CurCustomTab);
			break;
		}

		if(!PreparedList)
		{
			return;
		}
		// Start async loading job
		if(!TryStartSettingsAssetListJob(s_CurCustomTab))
		{
			return;
		}
		LogSettingsResourcePerf(SETTINGS_ASSETS, "queued", 1, 1, 0, ESettingsWarmupMissReason::RESOURCE_PLAN_PENDING, 0.0);
	}

	// Check if async loading completed
	if(m_aAssetLoadStates[s_CurCustomTab] == ASSET_LOAD_STATE_LOADING &&
		m_apAssetLoadJobs[s_CurCustomTab] &&
		std::static_pointer_cast<CAssetListLoadJob>(m_apAssetLoadJobs[s_CurCustomTab])->IsCompleted())
	{
		CPerfTimer CompletedTimer;
		auto pJob = std::static_pointer_cast<CAssetListLoadJob>(m_apAssetLoadJobs[s_CurCustomTab]);
		if(!SettingsAssetListJobGenerationMatches(pJob->Generation(), m_aAssetLoadGenerations[s_CurCustomTab]))
		{
			m_apAssetLoadJobs[s_CurCustomTab].reset();
			m_aAssetLoadStates[s_CurCustomTab] = ASSET_LOAD_STATE_UNLOADED;
			m_aAssetLoadRetryAt[s_CurCustomTab] = std::chrono::nanoseconds(0);
			gs_aAssetWarmupReady[s_CurCustomTab] = false;
			gs_NextAssetWarmupTab = s_CurCustomTab;
			return;
		}
		if(RecoverFailedSettingsAssetListJob(s_CurCustomTab))
			return;
		std::vector<CAssetListLoadJob::SAssetEntry> vEntries = pJob->TakeEntries();
		{
			char aExtra[128];
			str_format(aExtra, sizeof(aExtra), "tab=%d entries=%d", s_CurCustomTab, (int)vEntries.size());
			LogAssetsFramePerfStage("assets_load_job_complete", CompletedTimer.ElapsedMs(), true, aExtra);
			LogSettingsResourcePerf(SETTINGS_ASSETS, "complete", (int)vEntries.size(), (int)vEntries.size(), 0, ESettingsWarmupMissReason::NONE, CompletedTimer.ElapsedMs());
		}

		// The list merge below can reallocate backing storage. Drop queued preview pointers
		// for the current tab before mutating the vectors.
		// 队列清空后，还挂着 LOADING 却没贴图的条目不会再有队列来认领，先把它们
		// 退回 UNLOADED，合并落地后会按新列表重新调度，不会停在灰占位上。
		RestartOrphanedCustomPreviewDecodes(s_CurCustomTab);
		++m_aCustomPreviewEpoch[s_CurCustomTab];
		m_aaCustomPreviewDecodeQueue[s_CurCustomTab].clear();
		m_aaCustomPreviewReadyQueue[s_CurCustomTab].clear();
		m_aaCustomPreviewReadyQueued[s_CurCustomTab].clear();
		SSettingsAssetPendingMerge &PendingMerge = m_aAssetPendingMerges[s_CurCustomTab];
		PendingMerge = {};
		PendingMerge.m_Tab = s_CurCustomTab;
		PendingMerge.m_Generation = ++m_aAssetLoadGenerations[s_CurCustomTab];
		PendingMerge.m_vEntries = std::move(vEntries);
		m_aAssetLoadStates[s_CurCustomTab] = ASSET_LOAD_STATE_MERGING;
		m_apAssetLoadJobs[s_CurCustomTab].reset();
	}

	if(m_aAssetLoadStates[s_CurCustomTab] == ASSET_LOAD_STATE_MERGING)
	{
		SSettingsAssetPendingMerge &PendingMerge = m_aAssetPendingMerges[s_CurCustomTab];
		if(PendingMerge.m_Tab != s_CurCustomTab || PendingMerge.m_Generation != m_aAssetLoadGenerations[s_CurCustomTab])
		{
			PendingMerge = {};
			m_aAssetLoadStates[s_CurCustomTab] = ASSET_LOAD_STATE_UNLOADED;
			m_aAssetLoadRetryAt[s_CurCustomTab] = std::chrono::nanoseconds(0);
			gs_aAssetWarmupReady[s_CurCustomTab] = false;
			gs_NextAssetWarmupTab = s_CurCustomTab;
			return;
		}
		CPerfTimer MergeTimer;
		SSettingsResourceMergeBudget MergeBudget;
		MergeBudget.m_MaxListEntries = 64;
		const size_t MergeStartCursor = PendingMerge.m_Cursor;
		if(!TryPublishSettingsAssetMergeBatch(PendingMerge.m_vEntries, PendingMerge.m_Cursor, MergeBudget, SettingsFrameBudget(),
			   [this](const auto &vBatch) { return PublishSettingsAssetMergeEntries(s_CurCustomTab, vBatch); }))
			return;

		if(PendingMerge.m_Cursor < PendingMerge.m_vEntries.size())
		{
			char aExtra[128];
			str_format(aExtra, sizeof(aExtra), "tab=%d merged=%d remaining=%d reason=%s",
				s_CurCustomTab, (int)(PendingMerge.m_Cursor - MergeStartCursor), (int)(PendingMerge.m_vEntries.size() - PendingMerge.m_Cursor),
				SettingsWarmupMissReasonName(ESettingsWarmupMissReason::JOB_RESULT_PENDING));
			LogAssetsFramePerfStage("assets_merge_budget", MergeTimer.ElapsedMs(), true, aExtra);
			LogSettingsResourcePerf(SETTINGS_ASSETS, "merge", (int)(PendingMerge.m_Cursor - MergeStartCursor), 64, (int)(PendingMerge.m_vEntries.size() - PendingMerge.m_Cursor), ESettingsWarmupMissReason::JOB_RESULT_PENDING, MergeTimer.ElapsedMs());
		}
		else
		{
			if(s_CurCustomTab != ASSETS_TAB_ENTITY_BG)
				VisitOwnedSettingsAssetList(s_CurCustomTab, [&](auto &Items) { DropMissingLocalAssetEntriesTyped(Items, s_CurCustomTab, Graphics(), PendingMerge.m_vEntries); });
			bool FinalizedList = true;
			const SAssetResourceCategory *pCurrentCategory = AssetResourceCategoryByTab(s_CurCustomTab);
			switch(s_CurCustomTab)
			{
			case ASSETS_TAB_ENTITIES:
				dbg_assert(pCurrentCategory != nullptr, "entities category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEntitiesList, s_CurCustomTab);
				break;
			case ASSETS_TAB_GAME:
				dbg_assert(pCurrentCategory != nullptr, "game category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGameList, s_CurCustomTab);
				break;
			case ASSETS_TAB_EMOTICONS:
				dbg_assert(pCurrentCategory != nullptr, "emoticons category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vEmoticonList, s_CurCustomTab);
				break;
			case ASSETS_TAB_PARTICLES:
				dbg_assert(pCurrentCategory != nullptr, "particles category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vParticlesList, s_CurCustomTab);
				break;
			case ASSETS_TAB_HUD:
				dbg_assert(pCurrentCategory != nullptr, "hud category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vHudList, s_CurCustomTab);
				break;
			case ASSETS_TAB_GUI_CURSOR:
				dbg_assert(pCurrentCategory != nullptr, "gui cursor category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vGuiCursorList, s_CurCustomTab);
				break;
			case ASSETS_TAB_ARROW:
				dbg_assert(pCurrentCategory != nullptr, "arrow category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vArrowList, s_CurCustomTab);
				break;
			case ASSETS_TAB_STRONG_WEAK:
				dbg_assert(pCurrentCategory != nullptr, "strong weak category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vStrongWeakList, s_CurCustomTab);
				break;
			case ASSETS_TAB_ENTITY_BG:
				FinalizedList = FinalizeSettingsEntityBgScan(PendingMerge.m_vEntries, m_vEntityBgSourceNames, m_vEntityBgSourceKinds,
					[this] { return RefreshEntityBgHierarchyView(); });
				break;
			case ASSETS_TAB_EXTRAS:
				dbg_assert(pCurrentCategory != nullptr, "extras category must exist");
				FinalizedList = EnsureDefaultAssetVisible(*pCurrentCategory, m_vExtrasList, s_CurCustomTab);
				break;
			default:
				break;
			}

			if(!FinalizedList)
				return;
			char aExtra[128];
			str_format(aExtra, sizeof(aExtra), "tab=%d merged=%d", s_CurCustomTab, (int)(PendingMerge.m_Cursor - MergeStartCursor));
			LogAssetsFramePerfStage("assets_merge_results", MergeTimer.ElapsedMs(), true, aExtra);
			LogSettingsResourcePerf(SETTINGS_ASSETS, "merge", (int)(PendingMerge.m_Cursor - MergeStartCursor), 64, 0, ESettingsWarmupMissReason::NONE, MergeTimer.ElapsedMs());
			PendingMerge = {};
			m_aAssetLoadStates[s_CurCustomTab] = ASSET_LOAD_STATE_LOADED;
			gs_aAssetWarmupReady[s_CurCustomTab] = true;
			gs_aInitCustomList[s_CurCustomTab] = true;
		}
	}

	// Mark for search list rebuild if size changed
	switch(s_CurCustomTab)
	{
	case ASSETS_TAB_ENTITIES:
		if(m_vEntitiesList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_GAME:
		if(m_vGameList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_EMOTICONS:
		if(m_vEmoticonList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_PARTICLES:
		if(m_vParticlesList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_HUD:
		if(m_vHudList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_GUI_CURSOR:
		if(m_vGuiCursorList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_ARROW:
		if(m_vArrowList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_STRONG_WEAK:
		if(m_vStrongWeakList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_ENTITY_BG:
		if(m_vEntityBgList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	case ASSETS_TAB_EXTRAS:
		if(m_vExtrasList.size() != gs_aCustomListSize[s_CurCustomTab])
			gs_aInitCustomList[s_CurCustomTab] = true;
		break;
	default:
		dbg_assert_failed("Invalid s_CurCustomTab: %d", s_CurCustomTab);
		break;
	}

	MainView.HSplitTop(10.0f, nullptr, &MainView);
	const SAssetResourceCategory *pCurrentCategory = AssetResourceCategoryByTab(s_CurCustomTab);
	const bool SupportsWorkshopSync = pCurrentCategory != nullptr && pCurrentCategory->m_WorkshopEnabled;
	const bool SupportsAssetsEditor = s_CurCustomTab == ASSETS_TAB_ENTITIES || s_CurCustomTab == ASSETS_TAB_GAME ||
					  s_CurCustomTab == ASSETS_TAB_EMOTICONS || s_CurCustomTab == ASSETS_TAB_PARTICLES ||
					  s_CurCustomTab == ASSETS_TAB_HUD || s_CurCustomTab == ASSETS_TAB_GUI_CURSOR ||
					  s_CurCustomTab == ASSETS_TAB_ARROW || s_CurCustomTab == ASSETS_TAB_STRONG_WEAK ||
					  s_CurCustomTab == ASSETS_TAB_EXTRAS;
	const bool ShowEntityPreviewToggle = s_CurCustomTab == ASSETS_TAB_ENTITIES;
	auto ComputeToolbarButtonWidth = [&](const char *pLabel) {
		constexpr float MinButtonWidth = 90.0f;
		constexpr float HorizontalPadding = 18.0f;
		// 量宽用与绘制同一个字号（按钮正文），否则长译文会被算窄再截断。
		return std::max(MinButtonWidth, TextRender()->TextWidth(ContentMetrics.m_BodySize, Localize(pLabel), -1, -1.0f) + HorizontalPadding);
	};
	const float AssetsDirButtonWidth = ComputeToolbarButtonWidth("Assets directory");
	const float AssetsEditorButtonWidth = ComputeToolbarButtonWidth("Assets editor");
	const float EntityPreviewButtonWidth = ComputeToolbarButtonWidth("Entity Preview");
	const float ShowWorkshopAssetsButtonWidth = ComputeToolbarButtonWidth("Show Workshop Assets");
	const float WorkshopSyncButtonWidth = ComputeToolbarButtonWidth("Sync Workshop Assets");
	constexpr float ToolbarGap = 10.0f;
	auto ForEachToolbarButtonWidth = [&](auto &&Callback) {
		if(ShowEntityPreviewToggle)
			Callback(EntityPreviewButtonWidth);
		Callback(AssetsDirButtonWidth);
		if(SupportsAssetsEditor)
			Callback(AssetsEditorButtonWidth);
		if(SupportsWorkshopSync)
		{
			Callback(WorkshopSyncButtonWidth);
			Callback(ShowWorkshopAssetsButtonWidth);
		}
		Callback(25.0f);
	};
	std::array<float, 6> aToolbarButtonWidths{};
	int ToolbarButtonCount = 0;
	ForEachToolbarButtonWidth([&](float ButtonWidth) {
		dbg_assert(ToolbarButtonCount < (int)aToolbarButtonWidths.size(), "toolbar button overflow");
		aToolbarButtonWidths[ToolbarButtonCount++] = ButtonWidth;
	});
	constexpr float AssetsSortGap = ui_token::assets_card::FOOTER_CONTROL_GAP;
	constexpr float FooterControlInsetY = ui_token::assets_card::FOOTER_CONTROL_INSET_Y;
	const char *apSortFieldNames[2] = {Localize("Name"), Localize("Author")};
	char aaSortFieldLabels[2][128];
	const char *apSortFieldLabels[2];
	float MaxSortLabelWidth = 0.0f;
	for(int SortIndex = 0; SortIndex < 2; ++SortIndex)
	{
		str_format(aaSortFieldLabels[SortIndex], sizeof(aaSortFieldLabels[SortIndex]), "%s: %s", Localize("Sort"), apSortFieldNames[SortIndex]);
		apSortFieldLabels[SortIndex] = aaSortFieldLabels[SortIndex];
		MaxSortLabelWidth = std::max(MaxSortLabelWidth, TextRender()->TextWidth(ContentMetrics.m_BodySize, apSortFieldLabels[SortIndex]));
	}
	const float AssetsSortFieldWidth = std::clamp(MaxSortLabelWidth + ui_token::assets_card::FOOTER_SORT_FIELD_PADDING,
		ui_token::assets_card::FOOTER_SORT_FIELD_MIN_WIDTH, ui_token::assets_card::FOOTER_SORT_FIELD_MAX_WIDTH);
	const float FooterControlHeight = std::max(0.0f, ms_ButtonHeight - FooterControlInsetY);
	const float AssetsSortDirectionWidth = std::max(ui_token::assets_card::FOOTER_SORT_DIRECTION_WIDTH, FooterControlHeight);
	const float SortControlsWidth = AssetsSortFieldWidth + AssetsSortGap + AssetsSortDirectionWidth;
	// 底部工具栏优先保持单行（搜索框让出宽度）；放不下时搜索/排序独占首行，
	// 工具按钮在下方按面板宽度换行，避免平板与窄窗口里越出内容面板右侧。
	const SAssetsFooterLayout FooterLayout = ResolveAssetsFooterLayout(
		MainView.w, aToolbarButtonWidths.data(), ToolbarButtonCount, ToolbarGap,
		SortControlsWidth, AssetsSortGap, ms_ButtonHeight, ui_token::assets_card::FOOTER_CONTROL_GAP);
	const float ResolvedSearchWidth = FooterLayout.m_SearchWidth;
	const float LeftFooterClusterWidth = FooterLayout.m_LeftClusterWidth;
	const float FooterHeight = FooterLayout.m_FooterHeight;

	// skin selector
	MainView.HSplitTop(MainView.h - 10.0f - FooterHeight, &CustomList, &MainView);
	if(UsesCombinedAssetList(AssetResourceCategoryByTab(s_CurCustomTab)))
	{
		WorkshopHudView = CustomList;
	}

	// Show loading indicator while async loading is in progress
	if(m_aAssetLoadStates[s_CurCustomTab] == ASSET_LOAD_STATE_LOADING && !UsesCombinedAssetList(AssetResourceCategoryByTab(s_CurCustomTab)))
	{
		int VisibleEntries = 0;
		switch(s_CurCustomTab)
		{
		case ASSETS_TAB_ENTITIES: VisibleEntries = (int)m_vEntitiesList.size(); break;
		case ASSETS_TAB_GAME: VisibleEntries = (int)m_vGameList.size(); break;
		case ASSETS_TAB_EMOTICONS: VisibleEntries = (int)m_vEmoticonList.size(); break;
		case ASSETS_TAB_PARTICLES: VisibleEntries = (int)m_vParticlesList.size(); break;
		case ASSETS_TAB_HUD: VisibleEntries = (int)m_vHudList.size(); break;
		case ASSETS_TAB_GUI_CURSOR: VisibleEntries = (int)m_vGuiCursorList.size(); break;
		case ASSETS_TAB_ARROW: VisibleEntries = (int)m_vArrowList.size(); break;
		case ASSETS_TAB_STRONG_WEAK: VisibleEntries = (int)m_vStrongWeakList.size(); break;
		case ASSETS_TAB_ENTITY_BG: VisibleEntries = (int)m_vEntityBgList.size(); break;
		case ASSETS_TAB_EXTRAS: VisibleEntries = (int)m_vExtrasList.size(); break;
		}

		if(SettingsAssetListShouldShowBlockingLoading(true, VisibleEntries))
		{
			const float SpinnerSize = 40.0f;
			CUIRect SpinnerRect{CustomList.x + (CustomList.w - SpinnerSize) * 0.5f, CustomList.y + (CustomList.h - SpinnerSize) * 0.5f - 20.0f, SpinnerSize, SpinnerSize};
			ui_widget::DrawProgressRing(Ui(), SpinnerRect.Center(), SpinnerSize * 0.4f);

			// Loading text
			CUIRect LoadingTextRect;
			CustomList.HSplitTop(SpinnerRect.y - CustomList.y + SpinnerSize + 10.0f, nullptr, &LoadingTextRect);
			LoadingTextRect.h = 20.0f;
			DoSettingsMenuLabel(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, "assets-loading-list", &LoadingTextRect, Localize("Loading assets..."), ContentMetrics.m_BodySize, TEXTALIGN_MC);
		}
	}

	// 资源列表重建会替换搜索索引与卡片条目，必须在「下一帧开始」时执行：
	// 之前是下载完成当帧就清空重建并 return，用户看到的就是右侧面板闪一下。
	// 标记 1 表示整表重载，标记 2 表示实体层层级同步。同帧请求可以同时生效。
	static std::array<int, NUMBER_OF_ASSETS_TABS> s_aPendingLocalListRefresh{};
	auto QueueLocalListRefresh = [](int Tab, int Kind) {
		// 下载/删除等成员变化走同身份卡片换位与新增卡片的内容入场，
		// 不再重放整列淡入；整列入场只留给子页签切换。
		s_aPendingLocalListRefresh[Tab] |= Kind;
	};
	auto FlushPendingLocalListRefresh = [&](int Tab) {
		const int Kind = s_aPendingLocalListRefresh[Tab];
		if(Kind == 0)
			return;
		s_aPendingLocalListRefresh[Tab] = 0;
		if((Kind & 2) != 0 && Tab == ASSETS_TAB_ENTITY_BG)
			RefreshEntityBgHierarchyView();
		if((Kind & 1) == 0)
			return;

		VisitOwnedSettingsAssetList(Tab, [](auto &Items) {
			for(auto &Item : Items)
				if(Item.m_PreviewState == SCustomItem::PREVIEW_STATE_FAILED)
					Item.m_PreviewState = SCustomItem::PREVIEW_STATE_UNLOADED;
		});
		// 软重扫：不清列表、不卸贴图，只把加载状态复位，让后台重扫一遍目录。
		// 合并时按名字去重（已有的条目原样保留），扫完再摘掉已经不存在的条目。
		// 用户只会看到「多一张 / 少一张」，不会看到整页闪。
		m_aAssetLoadStates[Tab] = ASSET_LOAD_STATE_UNLOADED;
		m_aAssetLoadRetryAt[Tab] = std::chrono::nanoseconds(0);
		gs_aAssetWarmupReady[Tab] = false;
		gs_NextAssetWarmupTab = Tab;
	};
	FlushPendingLocalListRefresh(s_CurCustomTab);

	auto LocalAssetListContainsName = [&](int Tab, const char *pName) -> bool {
		if(pName == nullptr || pName[0] == '\0')
			return false;
		bool Found = false;
		VisitOwnedSettingsAssetList(Tab, [&](auto &Items) {
			if(Found)
				return;
			for(const auto &Item : Items)
			{
				if(str_comp(Item.m_aName, pName) == 0)
				{
					Found = true;
					break;
				}
			}
		});
		return Found;
	};

	if(gs_aInitCustomList[s_CurCustomTab])
	{
		CPerfTimer SearchTimer;
		size_t ListSize = 0;
		bool Rebuilt = false;
		if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
		{
			ListSize = m_vEntitiesList.size();
			const char *pFilter = s_aFilterInputs[s_CurCustomTab].GetString();
			Rebuilt = TryBuildSettingsAssetSearchView(gs_vpSearchEntitiesList, m_vEntitiesList, [pFilter](const SCustomEntities &Item) {
				return pFilter[0] == '\0' || str_utf8_find_nocase(Item.m_aName, pFilter) != nullptr;
			});
		}
		else if(s_CurCustomTab == ASSETS_TAB_GAME)
		{
			ListSize = m_vGameList.size();
			Rebuilt = InitSearchList(gs_vpSearchGamesList, m_vGameList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
		{
			ListSize = m_vEmoticonList.size();
			Rebuilt = InitSearchList(gs_vpSearchEmoticonsList, m_vEmoticonList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
		{
			ListSize = m_vParticlesList.size();
			Rebuilt = InitSearchList(gs_vpSearchParticlesList, m_vParticlesList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_HUD)
		{
			ListSize = m_vHudList.size();
			Rebuilt = InitSearchList(gs_vpSearchHudList, m_vHudList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR)
		{
			ListSize = m_vGuiCursorList.size();
			Rebuilt = InitSearchList(gs_vpSearchGuiCursorList, m_vGuiCursorList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_ARROW)
		{
			ListSize = m_vArrowList.size();
			Rebuilt = InitSearchList(gs_vpSearchArrowList, m_vArrowList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_STRONG_WEAK)
		{
			ListSize = m_vStrongWeakList.size();
			Rebuilt = InitSearchList(gs_vpSearchStrongWeakList, m_vStrongWeakList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
		{
			ListSize = m_vEntityBgList.size();
			Rebuilt = InitSearchList(gs_vpSearchEntityBgList, m_vEntityBgList);
		}
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
		{
			ListSize = m_vExtrasList.size();
			Rebuilt = InitSearchList(gs_vpSearchExtrasList, m_vExtrasList);
		}
		if(Rebuilt)
		{
			switch(s_CurCustomTab)
			{
			case ASSETS_TAB_ENTITIES: SortLocalAssetView(gs_vpSearchEntitiesList); break;
			case ASSETS_TAB_GAME: SortLocalAssetView(gs_vpSearchGamesList); break;
			case ASSETS_TAB_EMOTICONS: SortLocalAssetView(gs_vpSearchEmoticonsList); break;
			case ASSETS_TAB_PARTICLES: SortLocalAssetView(gs_vpSearchParticlesList); break;
			case ASSETS_TAB_HUD: SortLocalAssetView(gs_vpSearchHudList); break;
			case ASSETS_TAB_GUI_CURSOR: SortLocalAssetView(gs_vpSearchGuiCursorList); break;
			case ASSETS_TAB_ARROW: SortLocalAssetView(gs_vpSearchArrowList); break;
			case ASSETS_TAB_STRONG_WEAK: SortLocalAssetView(gs_vpSearchStrongWeakList); break;
			case ASSETS_TAB_ENTITY_BG: SortLocalAssetView(gs_vpSearchEntityBgList); break;
			case ASSETS_TAB_EXTRAS: SortLocalAssetView(gs_vpSearchExtrasList); break;
			default: break;
			}
			gs_aInitCustomList[s_CurCustomTab] = false;
			gs_aCustomListSize[s_CurCustomTab] = ListSize;
			char aExtra[160];
			str_format(aExtra, sizeof(aExtra), "tab=%d list_size=%zu filter_len=%d",
				s_CurCustomTab, ListSize, (int)str_length(s_aFilterInputs[s_CurCustomTab].GetString()));
			LogAssetsFramePerfStage("assets_search_rebuild", SearchTimer.ElapsedMs(), true, aExtra);
		}
		// 同owner的旧视图仍可画；换表已撤回借用，失败保留dirty，下帧重试。
	}

	int OldSelected = -1;
	float Margin = 10;
	// 卡片圆角取圆角标尺的菜单档（与列表卡片组件的默认档不同：资源卡片更小一档）。
	constexpr float AssetCardRadius = ui_token::radius::MENU;
	float TextureWidth = 128;
	float TextureHeight = 128;
	SMenuAssetScanUser LazyLoadUser;
	LazyLoadUser.m_pUser = this;
	constexpr size_t MaxPreviewUploadBytesPerFrame = ASSET_PREVIEW_UPLOAD_MAX_BYTES_PER_FRAME;
	constexpr int MaxPreviewDecodeFinalizesPerFrame = 16;
	constexpr double MaxPreviewDecodeFinalizeMsPerFrame = 2.0;
	constexpr int PreviewPrefetchRows = 2;
	IEngineGraphics *pEngineGraphics = Kernel()->RequestInterface<IEngineGraphics>();
	const bool WindowActive = pEngineGraphics == nullptr || pEngineGraphics->WindowActive() != 0;
	static bool s_AssetsWindowActive = true;
	static int s_AssetsFocusPerfFrames = 0;
	int UploadedPreviewsThisFrame = 0;
	int ResizedPreviewsThisFrame = 0;
	int PreviewDecodeStartsThisFrame = 0;
	int PreviewDecodeFinalizesThisFrame = 0;
	int WorkshopThumbStartsThisFrame = 0;
	SSettingsAssetsVisibleAdmission CombinedVisibleAdmission;
	SSettingsAssetsVisiblePreflight *pActiveVisiblePreflight = nullptr;
	int VisiblePreviewStartsDuringDraw = 0;
	size_t SearchListSize = 0;
	auto &vDecodeQueue = m_aaCustomPreviewDecodeQueue[s_CurCustomTab];
	auto &vReadyQueue = m_aaCustomPreviewReadyQueue[s_CurCustomTab];
	auto &vReadyQueued = m_aaCustomPreviewReadyQueued[s_CurCustomTab];
	const unsigned PreviewEpoch = m_aCustomPreviewEpoch[s_CurCustomTab];
	static bool s_AssetsScrollActiveLastFrame = false;
	static int s_AssetsScrollCooldownFrames = 0;
	static int s_AssetsPostScrollRecoveryFrames = 0;
	static int s_AssetsScrollUploadCooldownFrames = 0;
	static float s_aAssetsLastLocalScrollOffsetY[NUMBER_OF_ASSETS_TABS] = {};
	static float s_aAssetsLastWorkshopScrollOffsetY[NUMBER_OF_ASSETS_TABS] = {};
	static int s_AssetsLastFirstVisibleIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_AssetsLastLastVisibleIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_AssetsLastFirstVisibleCombinedIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_AssetsLastLastVisibleCombinedIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_AssetsLastFirstVisibleDownloadableIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_AssetsLastLastVisibleDownloadableIndex[NUMBER_OF_ASSETS_TABS] = {-1};
	static int s_aAssetsLastGeometryColumns[NUMBER_OF_ASSETS_TABS] = {};
	static float s_aAssetsLastGeometryRowHeight[NUMBER_OF_ASSETS_TABS] = {};
	const bool AssetsScrollInteraction = m_SettingsScrollActive || s_AssetsScrollActiveLastFrame;
	const int PreviousAssetsScrollCooldownFrames = s_AssetsScrollCooldownFrames;
	s_AssetsScrollCooldownFrames = SettingsScrollInteractionCooldown(AssetsScrollInteraction, s_AssetsScrollCooldownFrames, 3);
	s_AssetsPostScrollRecoveryFrames = SettingsScrollInteractionRecovery(
		AssetsScrollInteraction, PreviousAssetsScrollCooldownFrames, s_AssetsScrollCooldownFrames, s_AssetsPostScrollRecoveryFrames, 2);
	const SSettingsResourceFrameContext ResourceFrameContext = SettingsBuildFrameContext(
		s_AssetsScrollCooldownFrames > 0, m_SettingsScrollActive, false, s_AssetsPostScrollRecoveryFrames);
	int RemainingHeavyResourceBatches = SettingsResourceSharedHeavyBudget(ResourceFrameContext, 4, 1);
	const SQmPerformanceMetrics &PerfSnapshot = GameClient()->m_QmMonitoring.Snapshot().m_Performance;
	const bool AssetsPageSwitchActive = m_SettingsPageSwitchActive;
	const bool AssetsTabSwitchFirstFrame = s_AssetsTabSwitchFirstFrame > 0;
	const bool AssetsTabSwitchCooldownActive = s_AssetsTabSwitchCooldownFrames > 0;
	const bool AssetsShellOnlyFrame = AssetsTabSwitchFirstFrame || AssetsPageSwitchActive;
	if(AssetsTabSwitchFirstFrame)
	{
		char aShellFirstExtra[160];
		str_format(aShellFirstExtra, sizeof(aShellFirstExtra), "operation=settings_assets_tab_switch page=settings:assets tab=%s frame=%" PRIu64 " tab_switch_shell_only=1", AssetsSettingsTabName(s_CurCustomTab), Client()->PerfFrame());
		LogAssetsFramePerfStage("assets_tab_switch_shell_first", 0.0, true, aShellFirstExtra);
	}
	SSettingsAdaptiveBudgetInput AdaptiveBudgetInput;
	AdaptiveBudgetInput.m_FrameId = Client()->PerfFrame();
	str_copy(AdaptiveBudgetInput.m_aOperation, SettingsPerfActiveOperation(), sizeof(AdaptiveBudgetInput.m_aOperation));
	str_copy(AdaptiveBudgetInput.m_aPage, "settings:assets", sizeof(AdaptiveBudgetInput.m_aPage));
	str_copy(AdaptiveBudgetInput.m_aTab, AssetsSettingsTabName(s_CurCustomTab), sizeof(AdaptiveBudgetInput.m_aTab));
	str_copy(AdaptiveBudgetInput.m_aContext, SettingsPerfContextName(), sizeof(AdaptiveBudgetInput.m_aContext));
	AdaptiveBudgetInput.m_FrameMsAverage = QmUiCpuMsAverage();
	AdaptiveBudgetInput.m_FrameMsP95 = QmUiCpuMsP95();
	AdaptiveBudgetInput.m_TargetFrameMs = QmUiTargetFrameMs();
	AdaptiveBudgetInput.m_ScrollActive = ResourceFrameContext.m_ScrollActive;
	AdaptiveBudgetInput.m_JumpScrollActive = ResourceFrameContext.m_JumpScrollActive;
	AdaptiveBudgetInput.m_TabSwitchFirstFrame = AssetsTabSwitchFirstFrame || AssetsPageSwitchActive;
	AdaptiveBudgetInput.m_PostScrollRecoveryFrames = ResourceFrameContext.m_PostScrollRecoveryFrames;
	AdaptiveBudgetInput.m_BackgroundBacklog = (int)vDecodeQueue.size() + (int)vReadyQueue.size();
	AdaptiveBudgetInput.m_WindowActive = WindowActive;
	const SSettingsAdaptiveBudgetOutput AdaptiveBudget = BeginSettingsUiFrameScheduler(EFrameSchedulerConsumer::Assets, "assets", AdaptiveBudgetInput);
	(void)CurrentSettingsUiFrameBudget();
	const bool AssetsScrollPressure = ResourceFrameContext.m_ScrollActive || ResourceFrameContext.m_JumpScrollActive;
	const bool AssetsContentWarmupBlocked = AssetsShellOnlyFrame || AssetsScrollPressure;
	const bool AssetsRenderCardMetadataFallback = !AssetsShellOnlyFrame;
	constexpr int AssetsScrollUploadCooldownFrames = 6;
	const int AdaptivePrefetchTokens = AssetsScrollPressure ? 0 : AdaptiveBudget.m_PrefetchTokens;
	const int AdaptiveBackgroundTokens = AssetsScrollPressure ? 0 : AdaptiveBudget.m_BackgroundTokens;
	const int AdaptiveMetadataLayoutTokens = AdaptiveBudget.m_MetadataLayoutTokens;
	const int AdaptivePreviewArtifactTokens = AdaptiveBudget.m_PreviewArtifactTokens;
	const int AdaptiveTextureUploadTokens = AdaptiveBudget.m_TextureUploadTokens;
	const int AssetsInitialMetadataLayoutTokens = std::max(1, std::min(AdaptiveBudget.m_VisibleTokens, 4));
	const int AssetsMetadataLayoutTokensThisFrame = AssetsShellOnlyFrame ? AssetsInitialMetadataLayoutTokens : (AssetsScrollPressure ? AssetsInitialMetadataLayoutTokens : AdaptiveMetadataLayoutTokens);
	const int AssetsPreviewArtifactTokensThisFrame = AssetsContentWarmupBlocked ? 0 : AdaptivePreviewArtifactTokens;
	// 滚动期间后台/预取仍全停（原设计），但**可见卡片**的缩略图保留涓流推进：
	// 之前滚动期启动/上传全部清零，用户滚到哪都是空占位、停下后才慢慢补，
	// 体感就是"每页只加载那么多材质"。涓流上限 2/帧，GPU 上传限流器与逐帧
	// 字节预算仍然生效，不会造成滚动掉帧。壳帧（tab 切换首帧/翻页）保持全停。
	const int AssetsVisibleTrickleTokens = AssetsShellOnlyFrame ? 0 : std::max(1, std::min(2, AdaptiveBudget.m_VisibleTokens));
	const int AssetsTextureUploadTokensThisFrame = AssetsShellOnlyFrame ? 0 : (AssetsScrollPressure ? AssetsVisibleTrickleTokens : AdaptiveTextureUploadTokens);
	const int MaxPreviewDecodeStartsPerFrame = AssetsShellOnlyFrame ? 0 : (AssetsScrollPressure ? AssetsVisibleTrickleTokens : std::max(1, AdaptiveBudget.m_VisibleTokens + AdaptivePrefetchTokens + AdaptiveBackgroundTokens));
	const int MaxPreviewHighPriorityDecodeStartsPerFrame = AssetsShellOnlyFrame ? 0 : std::max(MaxPreviewDecodeStartsPerFrame, AssetsScrollPressure ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_VisibleTokens + AdaptivePrefetchTokens);
	const int MaxWorkshopThumbStartsPerFrameAdaptive = AssetsShellOnlyFrame ? 0 : (AssetsScrollPressure ? AssetsVisibleTrickleTokens : std::max(1, AdaptiveBudget.m_VisibleTokens + AdaptivePrefetchTokens + AdaptiveBackgroundTokens));
	const int MaxWorkshopThumbHighPriorityStartsPerFrame = AssetsShellOnlyFrame ? 0 : std::max(MaxWorkshopThumbStartsPerFrameAdaptive, AssetsScrollPressure ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_VisibleTokens);
	const int MaxWorkshopThumbJumpStartsPerFrame = std::max(1, std::min(MaxWorkshopThumbStartsPerFrameAdaptive, AssetsScrollPressure ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_VisibleTokens));
	constexpr int MaxAssetsTabSwitchVisibleThumbStartsFirstFrame = 2;
	constexpr int MaxAssetsTabSwitchVisibleThumbStartsPerFrame = 2;
	const int VisibleThumbStartLimitThisFrame = AssetsShellOnlyFrame ? 0 : (AssetsTabSwitchFirstFrame ? MaxAssetsTabSwitchVisibleThumbStartsFirstFrame : (AssetsTabSwitchCooldownActive ? MaxAssetsTabSwitchVisibleThumbStartsPerFrame : MaxWorkshopThumbStartsPerFrameAdaptive));
	auto DecayAssetsScrollUploadCooldown = [&]() {
		if(s_AssetsScrollUploadCooldownFrames > 0)
			--s_AssetsScrollUploadCooldownFrames;
	};
	auto RefreshAssetsScrollUploadCooldown = [&](bool ScrollActive, bool ScrollOffsetChanged, bool ScrollOffsetJump) {
		if(ScrollActive || ScrollOffsetChanged || ScrollOffsetJump)
			s_AssetsScrollUploadCooldownFrames = AssetsScrollUploadCooldownFrames;
	};
	auto AssetsUploadBlockFrameContextName = [&](const SSettingsResourceFrameContext &FrameContext) {
		if(s_AssetsScrollUploadCooldownFrames > 0)
			return "scroll_cooldown";
		return AssetsResourceFrameContextName(FrameContext);
	};
	DecayAssetsScrollUploadCooldown();
	bool AssetsDirectScrollUploadBlocked = s_AssetsScrollUploadCooldownFrames > 0;
	bool AssetsUploadBlocked = AssetsContentWarmupBlocked || AssetsDirectScrollUploadBlocked;
	const char *pAssetsUploadBlockFrameContext = AssetsDirectScrollUploadBlocked ? "scroll_cooldown" : (AssetsShellOnlyFrame ? "shell_only" : (AssetsScrollPressure ? "scroll_pressure" : "active"));
	// 本地预览上传与商店缩略图同规：滚动期保留涓流。共享上传调度器的排空预算
	// 也源自这里——若滚动期清零，积压的调度器队列会反过来把商店上传的
	// "调度器空时才放行"闸门永久关死，涓流彻底失效。
	int MaxPreviewUploadsPerFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_GpuUploadTokens);
	auto RefreshAssetsUploadBudget = [&]() {
		AssetsDirectScrollUploadBlocked = s_AssetsScrollUploadCooldownFrames > 0;
		AssetsUploadBlocked = AssetsContentWarmupBlocked || AssetsDirectScrollUploadBlocked;
		pAssetsUploadBlockFrameContext = AssetsDirectScrollUploadBlocked ? "scroll_cooldown" : (AssetsShellOnlyFrame ? "shell_only" : (AssetsScrollPressure ? "scroll_pressure" : "active"));
		MaxPreviewUploadsPerFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_GpuUploadTokens);
	};
	auto RefreshAssetsScrollUploadCooldownForOffset = [&](bool ScrollActive, float CurrentScrollOffsetY, float &PreviousScrollOffsetY, float RowHeight, bool JumpScrollActive) {
		const bool ScrollOffsetChanged = absolute(CurrentScrollOffsetY - PreviousScrollOffsetY) > 0.01f;
		const bool ScrollOffsetJump = absolute(CurrentScrollOffsetY - PreviousScrollOffsetY) >= RowHeight;
		PreviousScrollOffsetY = CurrentScrollOffsetY;
		RefreshAssetsScrollUploadCooldown(ScrollActive, ScrollOffsetChanged, ScrollOffsetJump || JumpScrollActive);
		RefreshAssetsUploadBudget();
	};
	RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudget(MaxPreviewUploadsPerFrame, ResourceFrameContext, 4, 1);
	m_SettingsFrameBudget.m_MaxGpuUploads = std::max(m_SettingsFrameBudget.m_MaxGpuUploads, MaxPreviewUploadsPerFrame);
	const uint64_t TextureMemoryUsageBytes = Graphics()->TextureMemoryUsage();
	auto CountResidentPreviewBytes = [&]() {
		// 其它页的搜索指针可能尚未重建；统计只读取当前拥有条目的列表。
		return SettingsAssetPreviewResidentBytes(m_vEntitiesList) +
		       SettingsAssetPreviewResidentBytes(m_vGameList) +
		       SettingsAssetPreviewResidentBytes(m_vEmoticonList) +
		       SettingsAssetPreviewResidentBytes(m_vParticlesList) +
		       SettingsAssetPreviewResidentBytes(m_vHudList) +
		       SettingsAssetPreviewResidentBytes(m_vGuiCursorList) +
		       SettingsAssetPreviewResidentBytes(m_vArrowList) +
		       SettingsAssetPreviewResidentBytes(m_vStrongWeakList) +
		       SettingsAssetPreviewResidentBytes(m_vEntityBgList) +
		       SettingsAssetPreviewResidentBytes(m_vExtrasList);
	};

	auto CountWorkshopResidentPreviewBytes = [&]() {
		uint64_t ResidentBytes = 0;
		for(int Tab = ASSETS_TAB_ENTITIES; Tab < NUMBER_OF_ASSETS_TABS; ++Tab)
		{
			const SWorkshopHudState *pWorkshopState = WorkshopStateByTab(Tab);
			if(pWorkshopState == nullptr)
				continue;
			for(const SWorkshopHudAsset &Asset : pWorkshopState->m_vAssets)
			{
				if(Asset.m_ThumbTexture.IsValid())
					ResidentBytes += Asset.m_ThumbResidentBytes;
			}
		}
		return ResidentBytes;
	};
	const bool ShouldCollectFocusResidentStats = AssetsPerfDebugEnabled() && (WindowActive != s_AssetsWindowActive || s_AssetsFocusPerfFrames > 0);
	const uint64_t ResidentPreviewBytes = ShouldCollectFocusResidentStats ? CountResidentPreviewBytes() : 0;
	const uint64_t WorkshopResidentPreviewBytes = ShouldCollectFocusResidentStats ? CountWorkshopResidentPreviewBytes() : 0;
	const uint64_t PreviewBudgetBytes = SettingsAssetPreviewResidentBudgetBytes(
		(size_t)g_Config.m_QmAssetsPreviewBudgetMbOverride,
		g_Config.m_QmAssetsPreviewBudgetPercent,
		PerfSnapshot.m_GpuDedicatedVramBudgetMb);

	auto LogAssetsFocusState = [&](const char *pEvent) {
		int WorkshopDecodePending = 0;
		int WorkshopReadyPending = 0;
		if(const SWorkshopHudState *pWorkshopState = WorkshopStateByTab(s_CurCustomTab))
		{
			WorkshopDecodePending = (int)pWorkshopState->m_vDecodeThumbQueue.size();
			WorkshopReadyPending = (int)pWorkshopState->m_vReadyThumbQueue.size();
		}
		char aExtra[768];
		str_format(aExtra, sizeof(aExtra),
			"event=%s window_active=%d gfx_backgroundrender=%d cl_refresh_rate_inactive=%d page=%s tab=%s local_decode_queue=%d local_ready_queue=%d workshop_decode_queue=%d workshop_ready_queue=%d texture_memory_usage=%llu resident_preview_bytes=%llu workshop_resident_preview_bytes=%llu preview_budget_bytes=%llu",
			pEvent, WindowActive ? 1 : 0, g_Config.m_GfxBackgroundRender, g_Config.m_ClRefreshRateInactive,
			"assets", AssetsSettingsTabName(s_CurCustomTab), (int)m_aaCustomPreviewDecodeQueue[s_CurCustomTab].size(),
			(int)m_aaCustomPreviewReadyQueue[s_CurCustomTab].size(), WorkshopDecodePending, WorkshopReadyPending,
			static_cast<unsigned long long>(TextureMemoryUsageBytes), static_cast<unsigned long long>(ResidentPreviewBytes), static_cast<unsigned long long>(WorkshopResidentPreviewBytes), static_cast<unsigned long long>(PreviewBudgetBytes));
		LogAssetsPerfStageForClient(Client(), "assets_window_focus", 0.0, true, aExtra);
	};
	if(WindowActive != s_AssetsWindowActive)
	{
		LogAssetsFocusState(WindowActive ? "gained" : "lost");
		s_AssetsWindowActive = WindowActive;
		s_AssetsFocusPerfFrames = WindowActive ? 10 : 0;
	}

	auto FindCustomItemByPreviewHandle = [this](const SSettingsAssetPreviewHandle &Handle) -> SCustomItem * {
		SCustomItem *pFound = nullptr;
		VisitOwnedSettingsAssetList(Handle.m_Tab, [&](auto &Items) { pFound = FindSettingsAssetPreviewOwner(Items, Handle.m_Tab, Handle); });
		return pFound;
	};

	auto QueueReadyPreview = [&](SCustomItem *pItem, std::optional<size_t> ViewIndex = std::nullopt, bool HighPriority = false) {
		const SCustomItem *pFrontItem = !vReadyQueue.empty() ? FindCustomItemByPreviewHandle(vReadyQueue.front()) : nullptr;
		const bool Promote = SettingsAssetPreviewShouldUploadHighPriorityFirst(pFrontItem != nullptr && pFrontItem->m_PreviewHighPriority, pItem->m_PreviewHighPriority || HighPriority);
		const size_t Before = vReadyQueue.size();
		const bool Tracked = TryQueueSettingsAssetReadyPreview(*pItem, s_CurCustomTab, PreviewEpoch,
			ViewIndex.value_or(pItem->m_PreviewListIndex), pItem->m_PreviewHighPriority || HighPriority, vReadyQueue, vReadyQueued, Promote);
		if(Tracked && vReadyQueue.size() > Before)
		{
			char aExtra[160];
			str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s queue_size=%d bytes=%u",
				s_CurCustomTab, pItem->m_aName, (int)vReadyQueue.size(), (unsigned)pItem->m_PreviewBytes);
			LogAssetsPerfStageForClient(Client(), "assets_preview_upload_queue_push", 0.0, true, aExtra);
		}
		return Tracked;
	};

	auto StartPreviewDecode = [&](size_t Index, bool HighPriority) {
		const int CurTab = s_CurCustomTab;
		if(CurTab < ASSETS_TAB_ENTITIES || CurTab >= NUMBER_OF_ASSETS_TABS)
			return false;
		if(!SettingsAssetListCanStartPreviewDecode(
			   m_aAssetLoadStates[CurTab] == ASSET_LOAD_STATE_LOADING,
			   m_aAssetLoadStates[CurTab] == ASSET_LOAD_STATE_MERGING,
			   m_aAssetLoadStates[CurTab] == ASSET_LOAD_STATE_LOADED))
			return false;
		if(!SettingsAssetWorkAllowedWhileWindowInactive(WindowActive, HighPriority))
			return false;
		SCustomItem *pItem = GetCustomItemMutable(CurTab, Index);
		if(pItem == nullptr)
			return false;
		if(CurTab == ASSETS_TAB_ENTITY_BG && static_cast<SCustomEntityBg *>(pItem)->m_IsDirectory)
			return false;
		if(pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_READY)
		{
			// 视图/列表重建可以清队列；已完成像素重新登记，不重复解码或扣启动预算。
			QueueReadyPreview(pItem, Index, HighPriority);
			return false;
		}
		if(!SettingsResourceCanUseHighPriorityBudget(PreviewDecodeStartsThisFrame, MaxPreviewDecodeStartsPerFrame, MaxPreviewHighPriorityDecodeStartsPerFrame, HighPriority))
			return false;
		if(CurTab == ASSETS_TAB_ENTITY_BG)
		{
			if(SWorkshopHudState *pWorkshopState = WorkshopStateByTab(CurTab))
			{
				ESettingsAssetImageAdmission InstalledAdmission = ESettingsAssetImageAdmission::FAILED;
				if(EnsureInstalledWorkshopEntityBgThumbReady(
					   *pWorkshopState,
					   pItem->m_aName,
					   WindowActive,
					   HighPriority,
					   CurTab,
					   PreviewEpoch,
					   PreviewBudgetBytes,
					   TextureMemoryUsageBytes,
					   WorkshopThumbStartsThisFrame,
					   MaxWorkshopThumbStartsPerFrameAdaptive,
					   MaxWorkshopThumbHighPriorityStartsPerFrame,
					   CombinedVisibleAdmission.m_VisibleStarts,
					   VisibleThumbStartLimitThisFrame,
					   Storage(),
					   Engine(),
					   Http(),
					   Client(), &InstalledAdmission))
					return false;
				if(InstalledAdmission == ESettingsAssetImageAdmission::DEFERRED)
				{
					RecoverSettingsAssetCpuPressure(CurTab, true);
					return false;
				}
			}
		}
		if(pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_LOADING)
		{
			if(HighPriority)
			{
				pItem->m_PreviewHighPriority = true;
				auto It = std::find_if(vDecodeQueue.begin(), vDecodeQueue.end(), [&](const SSettingsAssetPreviewHandle &QueuedHandle) {
					return SettingsAssetPreviewHandleMatches(QueuedHandle, CurTab, PreviewEpoch, pItem->m_PreviewListIndex, pItem->m_aName);
				});
				if(It != vDecodeQueue.end())
				{
					SettingsAssetQueuePromote(vDecodeQueue, It);
				}
			}
			return false;
		}
		if(pItem->m_RenderTexture.IsValid() && pItem->m_PreviewResidentBytes >= PreviewTextureSizeBytesEstimate(pItem->m_PreviewRequestedTextureSize))
			return false;
		if(pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_LOADED ||
			pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_FAILED)
			return false;
		const bool HadJob = pItem->m_pDecodeJob != nullptr;
		const int TargetTextureSize = HadJob ? pItem->m_PreviewRequestedTextureSize : SettingsAssetPreviewBudgetedTextureSize(LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE, ASSET_PREVIEW_MIN_TEXTURE_SIZE, PreviewBudgetBytes, TextureMemoryUsageBytes, pItem->m_PreviewResidentBytes);
		if(!HadJob && !SettingsAssetPreviewDecodeStartNeeded(false, pItem->m_RenderTexture.IsValid(), pItem->m_PreviewResidentBytes, TargetTextureSize, false))
			return false;
		ESettingsAssetImageAdmission Admission = ESettingsAssetImageAdmission::DEFERRED;
		auto pJob = SettingsAssetQueueTryStart(vDecodeQueue, HighPriority, [&] { return SSettingsAssetPreviewHandle{CurTab, PreviewEpoch, Index, pItem->m_aName}; }, [](const auto &Left, const auto &Right) { return SettingsAssetPreviewHandleMatches(Left, Right.m_Tab, Right.m_Epoch, Right.m_Index, Right.m_Name.c_str()); }, [&]() -> std::shared_ptr<IJob> {
				if(pItem->m_pDecodeJob)
					return pItem->m_pDecodeJob;
				if(CurTab == ASSETS_TAB_ENTITIES)
				{
					SCustomEntities *pEntity = gs_vpSearchEntitiesList[Index];
					return StartEntitiesDecode(pEntity, Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_GAME)
				{
					SCustomGame *pGame = gs_vpSearchGamesList[Index];
					return StartAssetDecode(pGame, "game", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_EMOTICONS)
				{
					SCustomEmoticon *pEmoticon = gs_vpSearchEmoticonsList[Index];
					return StartAssetDecode(pEmoticon, "emoticons", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_PARTICLES)
				{
					SCustomParticle *pParticle = gs_vpSearchParticlesList[Index];
					return StartAssetDecode(pParticle, "particles", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_HUD)
				{
					SCustomHud *pHud = gs_vpSearchHudList[Index];
					return StartAssetDecode(pHud, "hud", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_GUI_CURSOR)
				{
					SCustomGuiCursor *pGuiCursor = gs_vpSearchGuiCursorList[Index];
					return StartAssetDecode(pGuiCursor, "gui_cursor", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_ARROW)
				{
					SCustomArrow *pArrow = gs_vpSearchArrowList[Index];
					return StartAssetDecode(pArrow, "arrow", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_STRONG_WEAK)
				{
					SCustomStrongWeak *pStrongWeak = gs_vpSearchStrongWeakList[Index];
					return StartAssetDecode(pStrongWeak, "strong_weak", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_ENTITY_BG)
				{
					SCustomEntityBg *pEntityBg = gs_vpSearchEntityBgList[Index];
					return StartEntityBgDecode(pEntityBg, Storage(), Engine(), TargetTextureSize, &Admission);
				}
				else if(CurTab == ASSETS_TAB_EXTRAS)
				{
					SCustomExtras *pExtras = gs_vpSearchExtrasList[Index];
					return StartAssetDecode(pExtras, "extras", Storage(), Engine(), TargetTextureSize, &Admission);
				}
				return nullptr; });
		if(!pJob)
		{
			if(Admission == ESettingsAssetImageAdmission::DEFERRED)
				RecoverSettingsAssetCpuPressure(CurTab, true);
			return false;
		}
		pItem->FreePreviewCpuImage();
		pItem->m_pDecodeJob = std::move(pJob);
		pItem->m_PreviewEpoch = PreviewEpoch;
		pItem->m_PreviewListIndex = Index;
		pItem->m_PreviewState = SCustomItem::PREVIEW_STATE_LOADING;
		pItem->m_PreviewBytes = 0;
		pItem->m_PreviewRequestedTextureSize = TargetTextureSize;
		pItem->m_PreviewResized = false;
		pItem->m_PreviewHighPriority = HighPriority;
		if(HadJob)
			return false;
		++PreviewDecodeStartsThisFrame;
		if(HighPriority && pActiveVisiblePreflight != nullptr)
			++pActiveVisiblePreflight->m_ThumbStartsBeforeVisible;
		else if(HighPriority && pActiveVisiblePreflight == nullptr)
			++VisiblePreviewStartsDuringDraw;
		return true;
	};

	auto SchedulePreviewRange = [&](int FirstIndex, int LastIndex, int ItemsPerRow) {
		if(SearchListSize == 0 || FirstIndex < 0 || LastIndex < 0)
			return;
		for(int Index = FirstIndex; Index <= LastIndex && PreviewDecodeStartsThisFrame < MaxPreviewHighPriorityDecodeStartsPerFrame; ++Index)
		{
			const bool Started = StartPreviewDecode((size_t)Index, SettingsAssetPreviewShouldPrioritizeVisibleRange(Index, FirstIndex, LastIndex));
			if(Started)
				CombinedVisibleAdmission.Record(true, false);
		}

		const int PrefetchItems = std::max(1, ItemsPerRow) * PreviewPrefetchRows;
		const int FirstRelevant = std::max(0, FirstIndex - PrefetchItems);
		const int LastRelevant = std::min((int)SearchListSize - 1, LastIndex + PrefetchItems);
		for(int Index = FirstRelevant; Index <= LastRelevant && PreviewDecodeStartsThisFrame < MaxPreviewDecodeStartsPerFrame; ++Index)
		{
			if(SettingsAssetPreviewShouldPrioritizeVisibleRange(Index, FirstIndex, LastIndex))
				continue;
			const bool Started = StartPreviewDecode((size_t)Index, false);
			if(Started)
				CombinedVisibleAdmission.Record(false, true);
		}
	};

	auto SelectedCustomAssetIndex = [&](int Tab, size_t CurrentSearchListSize) {
		for(size_t Index = 0; Index < CurrentSearchListSize; ++Index)
		{
			const SCustomItem *pItem = GetCustomItem(Tab, Index);
			if(pItem != nullptr && IsCustomAssetSelectedByTab(Tab, pItem->m_aName))
				return (int)Index;
		}
		return -1;
	};

	auto SelectedCombinedAssetIndex = [&](int Tab, const std::vector<size_t> &vVisibleLocalAssetIndices) {
		for(size_t CombinedIndex = 0; CombinedIndex < vVisibleLocalAssetIndices.size(); ++CombinedIndex)
		{
			const SCustomItem *pItem = GetCustomItem(Tab, vVisibleLocalAssetIndices[CombinedIndex]);
			if(pItem != nullptr && IsCustomAssetSelectedByTab(Tab, pItem->m_aName))
				return (int)CombinedIndex;
		}
		return -1;
	};

	auto FindInstalledWorkshopAssetByLocalName = [&](const char *pLocalName) -> const SWorkshopHudAsset * {
		const SWorkshopHudState *pWorkshopStateForTab = WorkshopStateByTab(s_CurCustomTab);
		if(pLocalName == nullptr || pLocalName[0] == '\0' || pCurrentCategory == nullptr || !pCurrentCategory->m_WorkshopEnabled || pWorkshopStateForTab == nullptr)
			return nullptr;
		for(const SWorkshopHudAsset &Asset : pWorkshopStateForTab->m_vAssets)
		{
			if(!Asset.m_Installed || Asset.m_LocalName.empty())
				continue;
			if(str_comp(Asset.m_LocalName.c_str(), pLocalName) == 0)
				return &Asset;
		}
		return nullptr;
	};

	auto ResolveLocalAssetStatusLabel = [&](const SCustomItem *pItem, bool ShowLocalOnlyBadge) -> const char * {
		if(pItem == nullptr || ShowLocalOnlyBadge)
			return nullptr;
		if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && static_cast<const SCustomEntityBg *>(pItem)->m_IsDirectory)
			return nullptr;
		const SWorkshopHudAsset *pWorkshopAsset = FindInstalledWorkshopAssetByLocalName(pItem->m_aName);
		return pWorkshopAsset != nullptr ? Localize("Downloaded") : Localize("Local");
	};

	auto RenderCardBadge = [&](const CUIRect &Rect, const char *pLabel, const ColorRGBA &FillColor, float FontSize) {
		(void)FontSize; // 标签字号固定，调用点不再传。
		CUIRect BadgeRect = Rect;
		ui_tag::DrawInRect(Ui(), BadgeRect, pLabel, ui_tag::EColorMode::FIXED, FillColor);
	};

	auto ComputePreviewDrawRect = [&](const CUIRect &TextureRect, float ContentWidth, float ContentHeight) {
		const float SafeContentWidth = std::max(ContentWidth, 1.0f);
		const float SafeContentHeight = std::max(ContentHeight, 1.0f);
		const float FrameScale = std::min(TextureRect.w / SafeContentWidth, TextureRect.h / SafeContentHeight);
		const float DrawWidth = SafeContentWidth * FrameScale;
		const float DrawHeight = SafeContentHeight * FrameScale;
		return CUIRect{
			TextureRect.x + (TextureRect.w - DrawWidth) / 2.0f,
			TextureRect.y + (TextureRect.h - DrawHeight) / 2.0f,
			DrawWidth,
			DrawHeight};
	};

	auto DrawPreviewFrame = [&](const CUIRect &TextureRect) -> CUIRect {
		CUIRect PreviewFrame = TextureRect;
		PreviewFrame.Margin(3.0f, &PreviewFrame);
		// 不再给预览区叠第二层圆角底：卡片壳已是唯一容器，贴图直接落在壳面
		// 上。此前壳(0.16)与框(0.18)两层填充色差极小，却因半径不同多出一整圈
		// 圆角线，加上实体图块本身的环形内容，读作"一圈圈的嵌套"。几何不变。
		if(s_CurCustomTab != ASSETS_TAB_GAME && s_CurCustomTab != ASSETS_TAB_STRONG_WEAK)
			PreviewFrame.Margin(8.0f, &PreviewFrame);
		return PreviewFrame;
	};

	auto RenderAssetsCardShell = [&](const SSettingsAssetsCardShell &Shell) {
		// 卡片几何与圆角统一走列表卡片组件（qm_list_card）：资源贴图、工坊资源、
		// 指令工坊预设是同一个视觉件。这里只画静态壳——命中与悬浮白边由外层
		// CListBox 负责，不能再登记一次交互。
		qm_list_card::SMetrics CardFrame;
		CardFrame.m_UiScale = 1.0f;
		CardFrame.m_Radius = AssetCardRadius;
		const ColorRGBA ShellFill = Ui()->ScaleControlAlpha(ResolveConfiguredControlSurface());
		qm_list_card::DrawStaticShell(Ui(), qm_list_card::ResolveLayout(Shell.m_CardRect, CardFrame.Scaled(), {}), ShellFill);
	};

	constexpr float AssetCardFooterSpacing = 8.0f;
	constexpr float AssetCardHeaderHeightSingleLine = 30.0f;
	constexpr float AssetCardHeaderHeightWithAuthor = 40.0f;
	constexpr float AssetCardHeaderMargin = 6.0f;
	constexpr float AssetCardTextReserveSingleLine = 26.0f;
	constexpr float AssetCardTextReserveWithAuthor = 40.0f;
	auto LayoutAssetsCardShell = [&](const CUIRect &CardRect, const char *pStatusLabel, bool ShowLocalOnlyBadge, bool ShowAuthorRow) {
		SSettingsAssetsCardShell Shell;
		Shell.m_CardRect = CardRect;
		CUIRect HeaderRect;
		CUIRect BodyRect = CardRect;
		const float AssetCardHeaderHeight = ShowAuthorRow ? AssetCardHeaderHeightWithAuthor : AssetCardHeaderHeightSingleLine;
		BodyRect.HSplitTop(AssetCardHeaderHeight, &HeaderRect, &Shell.m_TextureRect);
		// 标题区与贴图之间不再额外留缝（原 8）：贴图直接顶到文本预留区下缘，
		// 视觉上比原来紧约 10px（贴图在框内垂直居中，留缝会两边摊一半）。
		CUIRect TitleRect = HeaderRect;
		// 文字到卡片四边统一留 6：标题、作者、右侧徽标一起内缩，左右与上下对称。
		TitleRect.Margin(AssetCardHeaderMargin, &TitleRect);

		const float BadgeGap = 2.0f;
		const float TitleMinWidth = 12.0f;
		auto ComputeBadgeWidth = [&](const char *pLabel) {
			if(pLabel == nullptr || pLabel[0] == '\0')
				return AssetsCardStatusTagMinWidth;
			// 宽度 = 文本实测宽 + 标签自己的固定内边距（ui_tag::PADDING_X × 2）。
			return std::max(AssetsCardStatusTagMinWidth, ui_tag::MeasureWidth(TextRender(), pLabel));
		};
		auto ReserveTrailingRect = [&](CUIRect &AvailableRect, float DesiredWidth, float DesiredMinWidth, CUIRect &OutRect, bool &OutVisible) {
			if(AvailableRect.w <= 0.0f)
				return;
			const float ReservedTitleWidth = std::min(TitleMinWidth, AvailableRect.w);
			const float MaxWidth = std::max(0.0f, AvailableRect.w - ReservedTitleWidth);
			if(MaxWidth < DesiredMinWidth)
				return;
			const float Width = std::min(DesiredWidth, MaxWidth);
			AvailableRect.VSplitRight(Width, &AvailableRect, &OutRect);
			OutVisible = true;
			if(AvailableRect.w > BadgeGap)
				AvailableRect.VSplitRight(std::min(BadgeGap, AvailableRect.w), &AvailableRect, nullptr);
		};
		if(pStatusLabel != nullptr && pStatusLabel[0] != '\0')
		{
			ReserveTrailingRect(TitleRect, ComputeBadgeWidth(pStatusLabel), AssetsCardStatusTagMinWidth, Shell.m_StatusTagRect, Shell.m_HasStatusTag);
			if(Shell.m_HasStatusTag)
			{
				// 标签高度固定（ui_tag::HEIGHT），在头部行里垂直居中。
				const float TagHeight = std::min(ui_tag::HEIGHT, Shell.m_StatusTagRect.h);
				Shell.m_StatusTagRect.y += (Shell.m_StatusTagRect.h - TagHeight) * 0.5f;
				Shell.m_StatusTagRect.h = TagHeight;
			}
		}
		if(ShowLocalOnlyBadge)
		{
			ReserveTrailingRect(TitleRect, ComputeBadgeWidth(Localize("Local-only")), AssetsCardStatusTagMinWidth, Shell.m_LocalOnlyBadgeRect, Shell.m_HasLocalOnlyBadge);
			if(Shell.m_HasLocalOnlyBadge)
			{
				const float TagHeight = std::min(ui_tag::HEIGHT, Shell.m_LocalOnlyBadgeRect.h);
				Shell.m_LocalOnlyBadgeRect.y += (Shell.m_LocalOnlyBadgeRect.h - TagHeight) * 0.5f;
				Shell.m_LocalOnlyBadgeRect.h = TagHeight;
			}
		}
		Shell.m_HasAuthorRow = ShowAuthorRow;
		if(Shell.m_HasAuthorRow)
			// 标题行高跟着标题字号走（大标题档）：写死 11 是当年正文一档的尺寸，
			// 换成大一号标题后会把 14 号字压在 11 高的行里。
			TitleRect.HSplitTop(ContentMetrics.m_HeadlineSize, &Shell.m_TitleRect, &Shell.m_AuthorRect);
		else
			Shell.m_TitleRect = TitleRect;
		return Shell;
	};

	constexpr float AssetCardHoverActionSize = ui_token::assets_card::ACTION_BUTTON_SIZE;
	constexpr float AssetCardHoverActionInset = ui_token::assets_card::ACTION_INSET;
	constexpr float AssetCardHoverActionGap = ui_token::assets_card::ACTION_GAP;
	constexpr const char *AssetCardPreviewFallbackIcon = FONT_ICON_MAGNIFYING_GLASS;

	auto LayoutAssetsCardActions = [&](SAssetsCardVisualState &CardState, const CUIRect &TextureRect, bool Hovered, bool ShowPreview, bool ShowPrimary) -> SAssetsCardActionLayout {
		SAssetsCardActionLayout Layout;
		const int64_t Now = time_get();
		const int64_t Freq = std::max<int64_t>(1, time_freq());
		const bool Motion = g_Config.m_QmUiMotionLevel > 0;
		const bool Interactive = !Ui()->MeasurementOnly() && !Ui()->RenderOnly();
		const uint32_t Present = Hovered ? ((ShowPreview ? 1u : 0u) | (ShowPrimary ? 1u << 1 : 0u)) : 0u;
		const float EaseSeconds = ui_token::motion::HOVER_FADE.m_DurationSec;
		CardState.m_HoverActions.Update(Now, Freq, Motion, Present, EaseSeconds, Interactive);
		CUIRect Row = TextureRect;
		Row.x += AssetCardHoverActionInset;
		Row.y += AssetCardHoverActionInset;
		Row.w = std::max(0.0f, Row.w - 2.0f * AssetCardHoverActionInset);
		Row.h = std::min(Row.h, AssetCardHoverActionSize);
		CUIRect aRects[2];
		CardState.m_HoverActions.Layout(Row, AssetCardHoverActionSize, AssetCardHoverActionGap, Now, Freq, EaseSeconds, aRects);
		Layout.m_PreviewRect = aRects[0];
		Layout.m_PrimaryRect = aRects[1];
		Layout.m_PreviewPresence = CardState.m_HoverActions.Presence(0, Now, Freq, EaseSeconds);
		Layout.m_PrimaryPresence = CardState.m_HoverActions.Presence(1, Now, Freq, EaseSeconds);
		const float Right = Row.x + Row.w;
		const float ActionY = Row.y + (Row.h - AssetCardHoverActionSize) * 0.5f;
		auto SlotRect = [&](int SlotFromRight) {
			return CUIRect{Right - AssetCardHoverActionSize * (SlotFromRight + 1) - AssetCardHoverActionGap * SlotFromRight, ActionY, AssetCardHoverActionSize, AssetCardHoverActionSize};
		};
		if(ShowPrimary)
			Layout.m_PrimaryAnchorRect = SlotRect(0);
		if(ShowPreview)
			Layout.m_PreviewAnchorRect = SlotRect(ShowPrimary ? 1 : 0);
		return Layout;
	};

	// 卡片正文右上角的悬浮动作按钮：外观、悬浮/按下反馈与点击逻辑统一复用公共图标按钮
	// （ui_widget::DoIconButton），这里只负责出场淡入与 tooltip。图标盒 18、图形 10；
	// 常态保留深色哑光底，保证亮贴图上的图标可读。
	auto DrawAssetsCardHoverAction = [&](CButtonContainer *pButton, const CUIRect &Rect, float Presence, EQmIcon Icon, const char *pFallbackIcon, const char *pTooltip, bool Enabled) -> bool {
		if(Presence <= 0.001f || Rect.w <= 0.5f || Rect.h <= 0.5f)
			return false;
		const float Alpha = std::clamp(Presence, 0.0f, 1.0f);
		const CUiScopedControlAlphaScale Fade(Ui(), Alpha);
		const bool Clicked = ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), pButton, Icon, pFallbackIcon,
					     Enabled ? 0 : -1, Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Enabled,
					     std::nullopt, false, nullptr, nullptr, -1.0f,
					     std::nullopt, ui_token::assets_card::ACTION_ICON_SIZE) != 0;
		if(pTooltip != nullptr && !Ui()->PreLayoutInput() && !Ui()->DrawingSuppressed())
			GameClient()->m_Tooltips.DoToolTip(pButton, &Rect, pTooltip);
		return Clicked;
	};

	auto OpenAssetsPreviewOverlay = [&](const CUIRect &OriginRect, const IGraphics::CTextureHandle &Texture, float ContentWidth, float ContentHeight, const char *pTitle, const char *pAuthor, const char *pStatus, bool DrawEntityTileArtifact) {
		if(!Texture.IsValid())
			return;
		s_AssetsPreviewOverlay.Reset();
		s_AssetsPreviewOverlay.m_Open = true;
		s_AssetsPreviewOverlay.m_OriginRect = OriginRect;
		s_AssetsPreviewOverlay.m_Texture = Texture;
		s_AssetsPreviewOverlay.m_ContentWidth = std::max(ContentWidth, 1.0f);
		s_AssetsPreviewOverlay.m_ContentHeight = std::max(ContentHeight, 1.0f);
		s_AssetsPreviewOverlay.m_DrawEntityTileArtifact = DrawEntityTileArtifact;
		s_AssetsPreviewOverlay.m_Title = pTitle != nullptr && pTitle[0] != '\0' ? pTitle : "--";
		s_AssetsPreviewOverlay.m_Author = pAuthor != nullptr && pAuthor[0] != '\0' ? pAuthor : "--";
		s_AssetsPreviewOverlay.m_Status = pStatus != nullptr ? pStatus : "";
		s_AssetsPreviewOverlay.m_OpenedFrame = Ui()->PopupSourceFrame();
		s_AssetsPreviewOverlay.m_pUi = Ui();
		if(CUiV2AnimationRuntime *pAnim = Ui()->QmAnimationRuntime())
			pAnim->SetValue(AssetsPreviewOverlayAnimKey(), EUiAnimProperty::ALPHA, 0.0f);
	};

	auto AssetsCardHovered = [&](const void *pCardId, const void *pPreviewButton, const void *pPrimaryButton) {
		if(Ui()->PointerInputBlocked())
			return false;
		const void *pHot = Ui()->HotItem();
		return pHot == pCardId || (pPreviewButton != nullptr && pHot == pPreviewButton) || (pPrimaryButton != nullptr && pHot == pPrimaryButton);
	};

	auto ComputeAssetPreviewContentSize = [&](bool WorkshopCard, bool MapPreview = false) {
		float ContentWidth = TextureWidth;
		float ContentHeight = TextureHeight;
		const bool EntityTilePreview = s_CurCustomTab == ASSETS_TAB_ENTITIES && gs_SettingsAssetsEntityGamePreview;
		if(MapPreview)
		{
			ContentWidth = 160.0f;
			ContentHeight = 90.0f;
		}
		else if(EntityTilePreview)
		{
			const float TileContentSize = WorkshopCard ? 112.0f : 104.0f;
			ContentWidth = TileContentSize;
			ContentHeight = TileContentSize;
		}
		else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR || s_CurCustomTab == ASSETS_TAB_ARROW)
		{
			ContentWidth = 76.0f;
			ContentHeight = 76.0f;
		}
		return std::pair<float, float>(ContentWidth, ContentHeight);
	};
	// 全屏预览对所有资源开放；「实体层预览」开关只决定实体层材质的预览内容
	// （7×7 瓦片场景或原始贴图），不再作为能否打开预览的条件。

	auto RenderAssetsEntityTilePreviewArtifact = [&](const CUIRect &PreviewFrameRect, IGraphics::CTextureHandle Texture, float AppearAlpha) {
		const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(true);
		const CUIRect PreviewRect = ComputePreviewDrawRect(PreviewFrameRect, PreviewContentWidth, PreviewContentHeight);
		DrawAssetsEntityTileArtifactQuads(Graphics(), PreviewRect, Texture, AppearAlpha);
	};

	// 预览贴图就绪淡入：返回 0..1 的内容出场系数（不含外层显隐）。
	// 时间戳挂在稳定身份上而不是按宽度分桶的预览缓存：拖宽窗口、滚动条让位
	// 或缓存重建时不会把已经出现过的贴图重新从 0 淡入。关动效直接就位。
	auto ResolveAssetsCardPreviewFade = [&](const char *pCardKey) -> float {
		if(pCardKey == nullptr || pCardKey[0] == '\0' || g_Config.m_QmUiMotionLevel <= 0)
			return 1.0f;
		const float AppearDuration = g_Config.m_QmUiMotionLevel == 1 ? ui_token::motion::ASSETS_CARD_APPEAR_FADE_REDUCED.m_DurationSec : ui_token::motion::ASSETS_CARD_APPEAR_FADE.m_DurationSec;
		const int64_t Now = time_get();
		int64_t &AppearStart = GetAssetsCardVisualState(s_CurCustomTab, pCardKey).m_PreviewAppearStart;
		if(AppearStart == 0)
			AppearStart = Now;
		const float AppearElapsed = static_cast<float>(Now - AppearStart) / static_cast<float>(std::max<int64_t>(1, time_freq()));
		const float AppearT = std::clamp(AppearElapsed / AppearDuration, 0.0f, 1.0f);
		return AppearT * AppearT * (3.0f - 2.0f * AppearT);
	};

	auto EnsureAssetsCardPreviewArtifact = [&](const SSettingsAssetsCardPreviewState &PreviewState, const CUIRect &PreviewFrameRect, bool WorkshopCard, float FinalAlpha) {
		if(!PreviewState.m_Texture.IsValid())
			return;
		// 贴图是裸 quad，不经过 CUi 显隐系数；调用方先把父层显隐与内容淡入
		// 合成成单个最终 alpha，这里不再二次相乘。
		const float AppearAlpha = std::clamp(FinalAlpha, 0.0f, 1.0f);
		if(PreviewState.m_DrawEntityTileArtifact)
		{
			RenderAssetsEntityTilePreviewArtifact(PreviewFrameRect, PreviewState.m_Texture, AppearAlpha);
			return;
		}
		{
			const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(WorkshopCard, PreviewState.m_EntityBgMapPreview);
			const CUIRect PreviewRect = ComputePreviewDrawRect(PreviewFrameRect, PreviewContentWidth, PreviewContentHeight);
			Graphics()->WrapClamp();
			Graphics()->TextureSet(PreviewState.m_Texture);
			Graphics()->QuadsBegin();
			Graphics()->SetColor(1, 1, 1, AppearAlpha);
			IGraphics::CQuadItem QuadItem(PreviewRect.x, PreviewRect.y, PreviewRect.w, PreviewRect.h);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
			Graphics()->WrapNormal();
		}
	};

	auto DrawResourcePreviewPlaceholder = [&](const CUIRect &PreviewFrameRect, bool WorkshopCard, bool MapPreview, ESettingsResourcePreviewDrawResult DrawResult, float PlaceholderRatio = 1.0f) {
		const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(WorkshopCard, MapPreview);
		CUIRect LoadingRect = ComputePreviewDrawRect(PreviewFrameRect, PreviewContentWidth, PreviewContentHeight);
		const ColorRGBA BaseColor = DrawResult == ESettingsResourcePreviewDrawResult::FAILED_PLACEHOLDER ? ColorRGBA(0.18f, 0.08f, 0.10f, 0.16f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.10f);
		const ColorRGBA PlaceholderColor = Ui()->ScaleControlAlpha(BaseColor.WithMultipliedAlpha(std::clamp(PlaceholderRatio, 0.0f, 1.0f)));
		DrawRoundedSurface(Ui(), LoadingRect, PlaceholderColor, ColorRGBA(), 6.0f);
	};

	auto RenderAssetsCardPreview = [&](const SSettingsAssetsCardShell &Shell, const SSettingsAssetsCardPreviewState &PreviewState, bool WorkshopCard, bool RenderPreview, const char *pCardKey) {
		CUIRect PreviewFrameRect = DrawPreviewFrame(Shell.m_TextureRect);
		if(PreviewState.m_DrawFolderIcon)
		{
			CUIRect IconRect = Shell.m_TextureRect;
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
			if(PreviewState.m_FolderIsWorkshopRoot)
				TextRender()->TextColor(Ui()->ScaleControlAlpha(ColorRGBA(1.0f, 0.78f, 0.78f, 1.0f)));
			Ui()->DoLabel_QmIcon(&IconRect, PreviewState.m_FolderIsParent ? EQmIcon::FOLDER_OPEN : EQmIcon::FOLDER, PreviewState.m_FolderIsParent ? FONT_ICON_FOLDER_OPEN : FONT_ICON_FOLDER, 36.0f, TEXTALIGN_MC);
			TextRender()->TextColor(PreviousTextColor);
			TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
			return;
		}
		if(PreviewState.m_Texture.IsValid())
		{
			if(!RenderPreview)
			{
				DrawResourcePreviewPlaceholder(PreviewFrameRect, WorkshopCard, PreviewState.m_EntityBgMapPreview, ESettingsResourcePreviewDrawResult::PLACEHOLDER);
				return;
			}
			const float ParentAlpha = std::clamp(Ui()->ControlAlphaScale(), 0.0f, 1.0f);
			if(ParentAlpha <= 0.0001f)
				return;
			const float ContentFade = ResolveAssetsCardPreviewFade(pCardKey);
			// 列表入场与内容出场取较小值，避免两条 ease-out 相乘把淡入拖成 ease²；
			// 占位底按同一差值退场，贴图淡入期间不会先空出一块。
			const float AppearFade = std::min(ParentAlpha, ContentFade);
			const float PlaceholderRatio = (ParentAlpha - AppearFade) / ParentAlpha;
			if(PlaceholderRatio > 0.001f)
				DrawResourcePreviewPlaceholder(PreviewFrameRect, WorkshopCard, PreviewState.m_EntityBgMapPreview, ESettingsResourcePreviewDrawResult::PLACEHOLDER, PlaceholderRatio);
			EnsureAssetsCardPreviewArtifact(PreviewState, PreviewFrameRect, WorkshopCard, AppearFade);
			return;
		}
		if(PreviewState.m_Loading)
		{
			const SResourcePreviewState PlaceholderState;
			const ESettingsResourcePreviewDrawResult DrawResult = SettingsResourcePreviewDrawResult(PlaceholderState);
			DrawResourcePreviewPlaceholder(PreviewFrameRect, WorkshopCard, PreviewState.m_EntityBgMapPreview, DrawResult);
		}
	};

	auto RenderAssetsCardLoadingShells = [&](const CUIRect &ListArea, float RowHeight, int Columns, bool WorkshopCard) {
		if(RowHeight <= 0.0f || Columns <= 0 || ListArea.w <= 0.0f || ListArea.h <= 0.0f)
			return;
		CUIRect RowView = ListArea;
		const int VisibleRows = std::max(1, std::min(3, (int)std::ceil(ListArea.h / RowHeight)));
		const bool ShowAuthorRow = AssetsCardShellShowsAuthorRow(s_CurCustomTab, WorkshopCard, false);
		for(int Row = 0; Row < VisibleRows; ++Row)
		{
			CUIRect RowRect;
			RowView.HSplitTop(RowHeight, &RowRect, &RowView);
			for(int Column = 0; Column < Columns; ++Column)
			{
				CUIRect ItemRect;
				RowRect.VSplitLeft(RowRect.w / (Columns - Column), &ItemRect, &RowRect);
				ItemRect.Margin(Margin / 2.0f, &ItemRect);
				const SSettingsAssetsCardShell Shell = LayoutAssetsCardShell(ItemRect, WorkshopCard ? Localize("Not downloaded") : nullptr, false, ShowAuthorRow);
				RenderAssetsCardShell(Shell);
				SSettingsAssetsCardPreviewState PreviewState;
				PreviewState.m_Loading = true;
				RenderAssetsCardPreview(Shell, PreviewState, WorkshopCard, false, nullptr);
			}
		}
	};

	// 卡片文字淡入：元数据按预算逐帧水合、fallback（直接绘制）与 streamed（缓存
	// 容器）两条文本路径在滚动/预热帧交替出现；若迟到文字以满不透明度整块出现，
	// 入场期看起来就是闪烁。两条路径共用稳定身份上的同一盖章时刻，切换路径时
	// 透明度连续。返回叠在当前父层显隐上的附加系数，使最终透明度取父层与文字
	// 出场的较小值，而不是两层 ease-out 相乘。只在文字真正绘制时盖章；关动效直接就位。
	auto ResolveAssetsCardTextFadeScale = [&](const char *pCardKey, bool TextWillRender) -> float {
		const int MotionLevel = g_Config.m_QmUiMotionLevel;
		if(MotionLevel <= 0 || !TextWillRender || pCardKey == nullptr || pCardKey[0] == '\0')
			return 1.0f;
		const float ParentAlpha = std::clamp(Ui()->ControlAlphaScale(), 0.0f, 1.0f);
		if(ParentAlpha <= 0.0001f)
			return 1.0f;
		SAssetsCardVisualState &State = GetAssetsCardVisualState(s_CurCustomTab, pCardKey);
		const int64_t Now = time_get();
		if(State.m_TextAppearStart == 0)
			State.m_TextAppearStart = Now;
		const float Elapsed = static_cast<float>(Now - State.m_TextAppearStart) / static_cast<float>(std::max<int64_t>(1, time_freq()));
		const float ContentFade = QmListEntryFade(Elapsed, MotionLevel);
		return std::clamp(std::min(ParentAlpha, ContentFade) / ParentAlpha, 0.0f, 1.0f);
	};

	auto RenderAssetsCardMetadata = [&](const SSettingsAssetsCardShell &Shell, SSettingsAssetsCardMetadataCacheEntry &Metadata, SAssetsCardVisualState &CardState, const char *pCardKey, bool Render) {
		// 元素创建/容器预热在预热通道也要执行；状态标签与徽章只随可见通道绘制。
		if(Metadata.m_pTitleElement == nullptr)
			Metadata.m_pTitleElement = std::make_unique<CUIElement>();
		if(!Metadata.m_pTitleElement->IsRegistered())
			Metadata.m_pTitleElement->Init(Ui(), 1);
		SLabelProperties TitleProps;
		TitleProps.m_MaxWidth = static_cast<int>(Shell.m_TitleRect.w);
		TitleProps.m_StopAtEnd = true;
		TitleProps.m_EllipsisAtEnd = true;
		DoMenuLabelStreamed(MENU_TEXT_SCOPE_SETTINGS, *Metadata.m_pTitleElement, &Shell.m_TitleRect, Metadata.m_Title.c_str(), ContentMetrics.m_HeadlineSize, TEXTALIGN_ML, TitleProps, -1, nullptr, Render);

		if(Shell.m_HasAuthorRow)
		{
			if(Metadata.m_pAuthorElement == nullptr)
				Metadata.m_pAuthorElement = std::make_unique<CUIElement>();
			if(!Metadata.m_pAuthorElement->IsRegistered())
				Metadata.m_pAuthorElement->Init(Ui(), 1);
			SLabelProperties AuthorProps;
			AuthorProps.m_MaxWidth = static_cast<int>(Shell.m_AuthorRect.w);
			AuthorProps.m_MinimumFontSize = ContentMetrics.m_SmallSize;
			AuthorProps.m_StopAtEnd = true;
			AuthorProps.m_EllipsisAtEnd = true;
			// 副标题与标题分色：streamed 文本容器按绘制时的文字色缓存，这里切换一次
			// 并立刻还原，标题、状态标签和后续卡片都不受影响。
			const ColorRGBA PrimaryColor = TextRender()->GetTextColor();
			TextRender()->TextColor(Ui()->ScaleControlAlpha(ui_token::color::TEXT_SUBTITLE));
			DoMenuLabelStreamed(MENU_TEXT_SCOPE_SETTINGS, *Metadata.m_pAuthorElement, &Shell.m_AuthorRect, Metadata.m_Author.c_str(), ContentMetrics.m_SmallSize, TEXTALIGN_ML, AuthorProps, -1, nullptr, Render);
			TextRender()->TextColor(PrimaryColor);
		}
		if(!Render)
			return;
		if(Shell.m_HasStatusTag)
		{
			// 状态词切换（网络→已下载/本地）走竖向上滚、新词下进的胶囊过渡，
			// 宽度与底色随进度一起变化，不再做整块透明度淡入淡出。
			const bool Positive = Metadata.m_Installed || Metadata.m_LocalOnly;
			const bool FromPositive = CardState.m_TagPositiveInitialized ? CardState.m_TagPositive : Positive;
			const uint64_t TagContentId = static_cast<uint64_t>(str_quickhash(Metadata.m_StatusLabel.c_str())) + 1;
			const uint64_t TagNodeKey = BuildUiAnimNodeKey(AssetsCardCtx.m_ScopeHash ^ 0x54414753ULL, static_cast<uint64_t>(str_quickhash(pCardKey)));
			const qm_text_swap::SBinding TagBinding = qm_text_swap::Resolve(AssetsCardCtx, CardState.m_TagSwap, TagNodeKey, TagContentId, Metadata.m_StatusLabel.c_str());
			CardState.m_TagPositive = Positive;
			CardState.m_TagPositiveInitialized = true;
			const ColorRGBA FromColor = FromPositive ? AssetsCardStatusReadyColor : AssetsCardStatusNetworkColor;
			const ColorRGBA ToColor = Positive ? AssetsCardStatusReadyColor : AssetsCardStatusNetworkColor;
			ui_tag::DrawSwapInRect(Ui(), Shell.m_StatusTagRect, TagBinding, ui_tag::EColorMode::FIXED, FromColor, ToColor);
		}
		if(Shell.m_HasLocalOnlyBadge)
			RenderCardBadge(Shell.m_LocalOnlyBadgeRect, Localize("Local-only"), ColorRGBA(0.46f, 0.41f, 0.20f, 0.88f), 7.5f);
		if(Metadata.m_DownloadFailed)
		{
			if(Metadata.m_pErrorElement == nullptr)
				Metadata.m_pErrorElement = std::make_unique<CUIElement>();
			if(!Metadata.m_pErrorElement->IsRegistered())
				Metadata.m_pErrorElement->Init(Ui(), 1);
			CUIRect ErrorRect = Shell.m_CardRect;
			ErrorRect.HSplitBottom(14.0f, nullptr, &ErrorRect);
			DoMenuLabelStreamed(MENU_TEXT_SCOPE_SETTINGS, *Metadata.m_pErrorElement, &ErrorRect, Localize("Download failed"), ContentMetrics.m_SmallSize, TEXTALIGN_MC, SLabelProperties(), -1, nullptr, Render);
		}
	};

	auto RenderEntityBgFallback = [&](const CUIRect &Rect, bool MapPreview, bool Failed) {
		CUIRect FallbackRect = MapPreview ? ComputePreviewDrawRect(Rect, 160.0f, 90.0f) : Rect;
		FallbackRect.Margin(6.0f, &FallbackRect);
		DrawRoundedSurface(Ui(), FallbackRect, Ui()->ScaleControlAlpha(ColorRGBA(0.14f, 0.16f, 0.18f, 0.9f)), ColorRGBA(), 8.0f);

		CUIRect LabelRect = FallbackRect;
		LabelRect.Margin(8.0f, &LabelRect);
		Ui()->DoLabel(&LabelRect, Failed ? Localize("Preview unavailable") : Localize("Loading..."), ContentMetrics.m_SmallSize, TEXTALIGN_MC);
	};

	// “default”是合成的内置条目：游戏内等价于不指定背景地图，只显示
	// cl_background_entities_color。这里直接画这份颜色，避免合成一个永远
	// 找不到 map 文件的加载任务。
	auto RenderEntityBgDefaultPreview = [&](const CUIRect &Rect) {
		// 与普通缩略图共用 PreviewFrameRect 的内缩；游戏内的 default 就是
		// 整屏实体背景色，因此这里必须铺满整个预览框，而不是再按 16:9
		// 裁成小图留下上下两条深色底。
		const CUIRect PreviewFrameRect = DrawPreviewFrame(Rect);
		DrawRoundedSurface(Ui(), PreviewFrameRect, Ui()->ScaleControlAlpha(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClBackgroundEntitiesColor))), ColorRGBA(), 8.0f);
	};

	auto RenderEntityBgVideoFallback = [&](const CUIRect &Rect) {
		CUIRect FallbackRect = Rect;
		FallbackRect.Margin(6.0f, &FallbackRect);
		DrawRoundedSurface(Ui(), FallbackRect, Ui()->ScaleControlAlpha(ColorRGBA(0.12f, 0.14f, 0.19f, 0.92f)), ColorRGBA(), 8.0f);

		CUIRect IconRect, LabelRect;
		FallbackRect.HSplitTop(FallbackRect.h * 0.58f, &IconRect, &LabelRect);
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		Ui()->DoLabel_QmIcon(&IconRect, EQmIcon::PLAY, FONT_ICON_PLAY, 30.0f, TEXTALIGN_MC);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		LabelRect.Margin(6.0f, &LabelRect);
		Ui()->DoLabel(&LabelRect, Localize("Video Background"), ContentMetrics.m_SmallSize, TEXTALIGN_MC);
	};

	if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
	{
		SearchListSize = gs_vpSearchEntitiesList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_GAME)
	{
		SearchListSize = gs_vpSearchGamesList.size();
		TextureHeight = 64;
	}
	else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
	{
		SearchListSize = gs_vpSearchEmoticonsList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
	{
		SearchListSize = gs_vpSearchParticlesList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_HUD)
	{
		SearchListSize = gs_vpSearchHudList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR)
	{
		SearchListSize = gs_vpSearchGuiCursorList.size();
		TextureWidth = 96;
		TextureHeight = 96;
	}
	else if(s_CurCustomTab == ASSETS_TAB_ARROW)
	{
		SearchListSize = gs_vpSearchArrowList.size();
		TextureWidth = 96;
		TextureHeight = 96;
	}
	else if(s_CurCustomTab == ASSETS_TAB_STRONG_WEAK)
	{
		SearchListSize = gs_vpSearchStrongWeakList.size();
		TextureHeight = 44;
	}
	else if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
	{
		SearchListSize = gs_vpSearchEntityBgList.size();
	}
	else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
	{
		SearchListSize = gs_vpSearchExtrasList.size();
	}

	const float AssetCardTextReserve = s_CurCustomTab == ASSETS_TAB_ENTITY_BG ? AssetCardTextReserveSingleLine : AssetCardTextReserveWithAuthor;
	auto FinalizeReadyPreviewDecodes = [&](const SSettingsResourceFrameContext &FinalizeFrameContext) {
		if(!WindowActive)
			return;
		RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudgetWithScrollTrickle(
			RemainingHeavyResourceBatches, FinalizeFrameContext, 4, 1, AssetsVisibleTrickleTokens);
		CPerfTimer ScanTimer;
		CPerfTimer DecodeFinalizeTimer;
		int ReadyCount = 0;
		int DroppedStale = 0;
		int DeferredCompleted = 0;
		constexpr size_t MaxPreviewDecodePollsPerFrame = 24;
		const size_t PendingCount = vDecodeQueue.size();
		const size_t DecodePolls = std::min(PendingCount, MaxPreviewDecodePollsPerFrame);
		for(size_t i = 0; i < DecodePolls; ++i)
		{
			const SSettingsAssetPreviewHandle &Handle = vDecodeQueue.front();
			if(Handle.m_Tab != s_CurCustomTab || Handle.m_Epoch != PreviewEpoch)
			{
				++DroppedStale;
				char aDropExtra[160];
				str_format(aDropExtra, sizeof(aDropExtra), "tab=%d asset=%s epoch=%u current_epoch=%u",
					Handle.m_Tab, Handle.m_Name.c_str(), Handle.m_Epoch, PreviewEpoch);
				LogAssetsPerfStageForClient(Client(), "assets_preview_decode_drop_stale", 0.0, true, aDropExtra);
				vDecodeQueue.pop_front();
				continue;
			}
			SCustomItem *pItem = FindCustomItemByPreviewHandle(Handle);
			if(pItem == nullptr)
			{
				vDecodeQueue.pop_front();
				continue;
			}
			// 按名字认领：软重扫合并会重排列表，句柄里的下标可能已经过期，
			// 但那不代表这张卡的解码结果作废——按旧下标比对会把刚解码好的
			// 贴图整个丢掉，用户看到的就是「加载完又变回灰块」。
			if(pItem->m_PreviewEpoch != Handle.m_Epoch || !SettingsAssetPreviewHandleReferencesAsset(Handle, pItem->m_aName))
			{
				++DroppedStale;
				char aDropExtra[128];
				str_format(aDropExtra, sizeof(aDropExtra), "tab=%d asset=%s", s_CurCustomTab, Handle.m_Name.c_str());
				LogAssetsPerfStageForClient(Client(), "assets_preview_decode_drop_stale", 0.0, true, aDropExtra);
				vDecodeQueue.pop_front();
				continue;
			}
			if(!pItem->m_pDecodeJob)
			{
				if(pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_READY && pItem->m_PreviewImage.m_pData && !QueueReadyPreview(pItem))
				{
					if(!SettingsAssetQueueDeferFront(vDecodeQueue))
						break;
					continue;
				}
				if(pItem->m_PreviewState == SCustomItem::PREVIEW_STATE_LOADING)
					pItem->m_PreviewState = SCustomItem::PREVIEW_STATE_UNLOADED;
				vDecodeQueue.pop_front();
				continue;
			}

			auto pDecodeJob = std::static_pointer_cast<CFullAsyncImageLoadJob>(pItem->m_pDecodeJob);
			if(!pDecodeJob->IsCompleted())
			{
				if(!SettingsAssetQueueDeferFront(vDecodeQueue))
					break;
				continue;
			}

			const ESettingsResourcePriority FinalizePriority = pItem->m_PreviewHighPriority ? ESettingsResourcePriority::VISIBLE : ESettingsResourcePriority::BACKGROUND;
			// 滚动期可见优先级保留涓流，否则滚动过程中解码完成的预览永远无法落盘。
			const int MaxFinalizesForFrame = SettingsResourceFrameStageBudget(FinalizeFrameContext, FinalizePriority, MaxPreviewDecodeFinalizesPerFrame, std::min(MaxPreviewDecodeFinalizesPerFrame, AssetsVisibleTrickleTokens));
			if(SettingsAssetPreviewShouldDeferFinalize(PreviewDecodeFinalizesThisFrame, DecodeFinalizeTimer.ElapsedMs(), MaxFinalizesForFrame, MaxPreviewDecodeFinalizeMsPerFrame))
			{
				if(!SettingsAssetQueueDeferFront(vDecodeQueue))
					break;
				++DeferredCompleted;
				continue;
			}
			if(!SettingsResourceConsumeSharedHeavyBudget(RemainingHeavyResourceBatches))
			{
				if(!SettingsAssetQueueDeferFront(vDecodeQueue))
					break;
				++DeferredCompleted;
				continue;
			}

			CPerfTimer DecodeFinalizeBatchTimer;
			CPerfTimer FinalizeTimer;
			CFullAsyncImageLoadJob::SResult Result;
			{
				CPerfTimer GetResultTimer;
				Result = pDecodeJob->GetResult();
				LogAssetsPerfStageForClient(Client(), "assets_finalize_get_result", GetResultTimer.ElapsedMs(), false, pItem->m_aName);
			}
			pItem->m_pDecodeJob.reset();
			if(!Result.m_Success || !Result.m_Image.m_pData)
			{
				Result.m_Image.Free();
				Result.m_MemoryLease.Reset();
				pItem->m_PreviewState = SCustomItem::PREVIEW_STATE_FAILED;
				vDecodeQueue.pop_front();
				continue;
			}

			const bool ResizedPreview = Result.m_Resized;
			{
				CPerfTimer TargetSizeTimer;
				char aTargetSizeExtra[160];
				str_format(aTargetSizeExtra, sizeof(aTargetSizeExtra), "asset=%s src=%dx%d dst=%dx%d resized=%d",
					pItem->m_aName, Result.m_SourceWidth > 0 ? Result.m_SourceWidth : (int)Result.m_Image.m_Width,
					Result.m_SourceHeight > 0 ? Result.m_SourceHeight : (int)Result.m_Image.m_Height,
					(int)Result.m_Image.m_Width, (int)Result.m_Image.m_Height, ResizedPreview ? 1 : 0);
				LogAssetsPerfStageForClient(Client(), "assets_finalize_target_size_calc", TargetSizeTimer.ElapsedMs(), false, aTargetSizeExtra);
			}

			{
				CPerfTimer PostProcessTimer;
				pItem->m_PreviewImage = std::move(Result.m_Image);
				pItem->m_MemoryLease = std::move(Result.m_MemoryLease);
				pItem->m_PreviewBytes = pItem->m_PreviewImage.DataSize();
				if(pItem->m_PreviewRequestedTextureSize <= 0)
					pItem->m_PreviewRequestedTextureSize = LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE;
				pItem->m_PreviewResized = ResizedPreview;
				char aPostProcessExtra[160];
				str_format(aPostProcessExtra, sizeof(aPostProcessExtra), "asset=%s bytes=%u resized=%d",
					pItem->m_aName, (unsigned)pItem->m_PreviewBytes, ResizedPreview ? 1 : 0);
				LogAssetsPerfStageForClient(Client(), "assets_finalize_postprocess_pixels", PostProcessTimer.ElapsedMs(), false, aPostProcessExtra);
			}
			pItem->m_PreviewState = SCustomItem::PREVIEW_STATE_READY;
			if(QueueReadyPreview(pItem))
				vDecodeQueue.pop_front();
			else if(!SettingsAssetQueueDeferFront(vDecodeQueue))
				break;
			++ReadyCount;
			++PreviewDecodeFinalizesThisFrame;
			char aFinalizeTotalExtra[192];
			str_format(aFinalizeTotalExtra, sizeof(aFinalizeTotalExtra), "tab=%d asset=%s resized=%d bytes=%u",
				s_CurCustomTab, pItem->m_aName, ResizedPreview ? 1 : 0, (unsigned)pItem->m_PreviewBytes);
			LogAssetsPerfStageForClient(Client(), "assets_finalize_total", FinalizeTimer.ElapsedMs(), false, aFinalizeTotalExtra);
			char aReadyExtra[160];
			str_format(aReadyExtra, sizeof(aReadyExtra), "tab=%d asset=%s w=%u h=%u bytes=%u resized=%d",
				s_CurCustomTab, pItem->m_aName, (unsigned)pItem->m_PreviewImage.m_Width,
				(unsigned)pItem->m_PreviewImage.m_Height, (unsigned)pItem->m_PreviewBytes, ResizedPreview ? 1 : 0);
			LogAssetsPerfStageForClient(Client(), "assets_preview_decode_ready", 0.0, true, aReadyExtra);
			char aFinalizeExtra[192];
			str_format(aFinalizeExtra, sizeof(aFinalizeExtra), "tab=%d asset=%s finalized=%d deferred=%d resized=%d bytes=%u",
				s_CurCustomTab, pItem->m_aName, PreviewDecodeFinalizesThisFrame, DeferredCompleted, ResizedPreview ? 1 : 0,
				(unsigned)pItem->m_PreviewBytes);
			LogAssetsPerfStageForClient(Client(), "assets_preview_decode_finalize_batch", DecodeFinalizeBatchTimer.ElapsedMs(), false, aFinalizeExtra);
		}
		char aFinalizeTotalExtra[160];
		str_format(aFinalizeTotalExtra, sizeof(aFinalizeTotalExtra), "tab=%d finalized=%d deferred=%d polled=%d pending_after=%d budget_ms=%.1f used_ms=%.3f frame_context=%s",
			s_CurCustomTab, PreviewDecodeFinalizesThisFrame, DeferredCompleted, (int)DecodePolls, (int)vDecodeQueue.size(),
			MaxPreviewDecodeFinalizeMsPerFrame, DecodeFinalizeTimer.ElapsedMs(), AssetsResourceFrameContextName(FinalizeFrameContext));
		LogAssetsPerfStageForClient(Client(), "assets_preview_decode_finalize_total", DecodeFinalizeTimer.ElapsedMs(), false, aFinalizeTotalExtra);

		char aExtra[224];
		str_format(aExtra, sizeof(aExtra), "tab=%d search_list=%d decode_pending=%d ready_queue=%d ready=%d dropped_stale=%d uploads=%d resized=%d finalized=%d deferred=%d finalize_budget_ms=%.1f scroll_cooldown=%d recovery_frames=%d heavy_batches_left=%d frame_context=%s jump_scroll=%d",
			s_CurCustomTab, (int)SearchListSize, (int)vDecodeQueue.size(), (int)vReadyQueue.size(),
			ReadyCount, DroppedStale, UploadedPreviewsThisFrame, ResizedPreviewsThisFrame, PreviewDecodeFinalizesThisFrame, DeferredCompleted,
			MaxPreviewDecodeFinalizeMsPerFrame, s_AssetsScrollCooldownFrames, s_AssetsPostScrollRecoveryFrames, RemainingHeavyResourceBatches,
			AssetsResourceFrameContextName(FinalizeFrameContext), FinalizeFrameContext.m_JumpScrollActive ? 1 : 0);
		LogAssetsFramePerfStage("assets_preview_gpu_upload_scan", ScanTimer.ElapsedMs(), false, aExtra);
	};
	auto DrainSharedResourcePreviewUploadQueue = [&](int MaxUploads, SResourcePreviewTelemetry &Telemetry) {
		if(AssetsShellOnlyFrame || MaxUploads <= 0 || gs_SettingsAssetsResourcePreviewUploadScheduler.QueueDepth() == 0)
			return 0;
		SSettingsResourceMergeBudget UploadBudget;
		UploadBudget.m_MaxGpuUploads = MaxUploads;
		SResourcePreviewUploadBudget PreviewUploadBudget;
		PreviewUploadBudget.m_MaxUploads = MaxUploads;
		PreviewUploadBudget.m_pMergeBudget = &UploadBudget;
		PreviewUploadBudget.m_pFrameBudget = SettingsFrameBudget();
		PreviewUploadBudget.m_pGpuUploadLimiter = GameClient()->GpuUploadLimiter();
		return gs_SettingsAssetsResourcePreviewUploadScheduler.Drain(PreviewUploadBudget, Telemetry, gs_SettingsAssetsResourcePreviewCache, Graphics());
	};
	auto DrainReadyPreviewUploadsAfterList = [&](const SSettingsResourceFrameContext &UploadFrameContext) {
		if(!WindowActive)
			return;
		RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudgetWithScrollTrickle(
			RemainingHeavyResourceBatches, UploadFrameContext, 4, 1, AssetsVisibleTrickleTokens);
		size_t UploadedBytesThisFrame = 0;
		int OversizedUploadsThisFrame = 0;
		ESettingsWarmupMissReason UploadBlockReason = ESettingsWarmupMissReason::NONE;
		bool UploadBlocked = false;
		SSettingsResourceMergeBudget UploadBudget;
		UploadBudget.m_MaxGpuUploads = MaxPreviewUploadsPerFrame - UploadedPreviewsThisFrame;
		SResourcePreviewUploadBudget PreviewUploadBudget;
		PreviewUploadBudget.m_MaxUploads = MaxPreviewUploadsPerFrame - UploadedPreviewsThisFrame;
		PreviewUploadBudget.m_pMergeBudget = &UploadBudget;
		PreviewUploadBudget.m_pFrameBudget = SettingsFrameBudget();
		PreviewUploadBudget.m_pGpuUploadLimiter = GameClient()->GpuUploadLimiter();
		SResourcePreviewTelemetry PreviewUploadTelemetry;
		UploadedPreviewsThisFrame += DrainSharedResourcePreviewUploadQueue(MaxPreviewUploadsPerFrame - UploadedPreviewsThisFrame, PreviewUploadTelemetry);
		if(gs_SettingsAssetsResourcePreviewUploadScheduler.QueueDepth() > 0)
		{
			UploadBlocked = true;
			UploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
		}
		while(gs_SettingsAssetsResourcePreviewUploadScheduler.QueueDepth() == 0 && !vReadyQueue.empty() && UploadedPreviewsThisFrame < MaxPreviewUploadsPerFrame)
		{
			SCustomItem *pItem = nullptr;
			size_t ItemBytes = 0;
			bool PreviewWasResized = false;
			bool HeavyReserved = false, Admitted = false;
			ESettingsResourcePriority UploadPriority = ESettingsResourcePriority::BACKGROUND;
			CPerfTimer UploadBatchTimer(false);
			const bool Consumed = SettingsAssetQueueTryConsumeFront(vReadyQueue, vReadyQueued, [](const auto &Handle) { return SettingsAssetPreviewHandleKey(Handle); }, [&](const SSettingsAssetPreviewHandle &Handle) {
					if(Handle.m_Tab != s_CurCustomTab || Handle.m_Epoch != PreviewEpoch)
						return true;
					pItem = FindCustomItemByPreviewHandle(Handle);
					if(pItem == nullptr)
						return true;
					if(pItem->m_PreviewEpoch != Handle.m_Epoch || !SettingsAssetPreviewHandleReferencesAsset(Handle, pItem->m_aName) ||
						pItem->m_PreviewState != SCustomItem::PREVIEW_STATE_READY || !pItem->m_PreviewImage.m_pData)
					{
						if(pItem->m_PreviewEpoch == Handle.m_Epoch)
							ResetCustomItemPreviewState(*pItem);
						return true;
					}
					UploadPriority = pItem->m_PreviewHighPriority ? ESettingsResourcePriority::VISIBLE : ESettingsResourcePriority::BACKGROUND;
					// 与商店上传同规：滚动期可见优先级保留涓流（调度器积压也能继续排空）。
					const int MaxUploadsForFrame = SettingsResourceFrameStageBudget(UploadFrameContext, UploadPriority, MaxPreviewUploadsPerFrame, std::min(MaxPreviewUploadsPerFrame, AssetsVisibleTrickleTokens));
					if(UploadedPreviewsThisFrame >= MaxUploadsForFrame)
					{
						UploadBlocked = true;
						UploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
						return false;
					}
					ItemBytes = pItem->m_PreviewBytes;
					if(!SettingsResourceUploadWithinByteBudget(UploadedPreviewsThisFrame, UploadedBytesThisFrame, ItemBytes, MaxPreviewUploadBytesPerFrame))
					{
						if(!SettingsResourceOversizedUploadAllowed(UploadFrameContext, m_SettingsPageSwitchActive, UploadPriority, OversizedUploadsThisFrame, ItemBytes, MaxPreviewUploadBytesPerFrame))
						{
							UploadBlocked = true;
							UploadBlockReason = ItemBytes > MaxPreviewUploadBytesPerFrame ?
										    ESettingsWarmupMissReason::OVERSIZED_UPLOAD_DEFERRED :
										    ESettingsWarmupMissReason::UPLOAD_BYTES_BUDGET;
							return false;
						}
					}
					if(!SettingsResourceConsumeSharedHeavyBudget(RemainingHeavyResourceBatches))
					{
						UploadBlocked = true;
						UploadBlockReason = ESettingsWarmupMissReason::SHARED_HEAVY_BUDGET;
						return false;
					}
					PreviewWasResized = pItem->m_PreviewResized;
					HeavyReserved = true;
					UploadBatchTimer = CPerfTimer();
					const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pItem->m_aName, s_CurCustomTab, false, Graphics()->ScreenHiDPIScale(), TextureWidth);
					SResourcePreviewState &PreviewCacheState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
					// 空白材质的缩略图应当是「什么都没有」，而不是将被屏蔽掉的默认贴图；
					// 解码仍走内置默认图（只为拿到尺寸与格式），上传前把像素清空即可。
					if(IsBlankAssetName(pItem->m_aName) && pItem->m_PreviewImage.m_pData != nullptr)
						ClearImageToTransparent(pItem->m_PreviewImage);
					if(!gs_SettingsAssetsResourcePreviewUploadScheduler.EnqueueUploadToTarget(
						   PreviewKey,
						   std::move(pItem->m_PreviewImage),
						   // 上传可能延后到下一帧，查找器与句柄都由回调按值持有。
						   [&] { return [this, FindCustomItemByPreviewHandle, UploadHandle = Handle](bool TextureValid, IGraphics::CTextureHandle Texture) {
								 SCustomItem *pUploadItem = FindCustomItemByPreviewHandle(UploadHandle);
								 if(pUploadItem == nullptr || pUploadItem->m_PreviewEpoch != UploadHandle.m_Epoch)
								 {
									 if(Texture.IsValid())
										 Graphics()->UnloadTexture(&Texture);
									 return;
								 }
								 if(TextureValid && Texture.IsValid())
								 {
									 if(pUploadItem->m_RenderTexture.IsValid())
										 Graphics()->UnloadTexture(&pUploadItem->m_RenderTexture);
									 pUploadItem->m_RenderTexture = Texture;
									 pUploadItem->m_PreviewResidentBytes = PreviewTextureSizeBytesEstimate(pUploadItem->m_PreviewRequestedTextureSize);
								 }
								 pUploadItem->m_PreviewBytes = 0;
								 pUploadItem->m_PreviewState = pUploadItem->m_RenderTexture.IsValid() ? CMenus::SCustomItem::PREVIEW_STATE_LOADED : CMenus::SCustomItem::PREVIEW_STATE_UNLOADED;
								 pUploadItem->m_PreviewHighPriority = false;
								 pUploadItem->m_PreviewResized = false;
							 }; },
						   pItem->m_aName, &pItem->m_MemoryLease))
						return false;
					PreviewCacheState.m_UploadPending = true;
					Admitted = true;
					return true; });
			if(!Consumed)
			{
				if(HeavyReserved)
					++RemainingHeavyResourceBatches;
				UploadBlocked = true;
				if(UploadBlockReason == ESettingsWarmupMissReason::NONE)
					UploadBlockReason = ESettingsWarmupMissReason::DEPENDENCY_NOT_READY;
				break;
			}
			if(!Admitted)
				continue;
			if(!gs_SettingsAssetsResourcePreviewUploadScheduler.DrainOne(PreviewUploadBudget, PreviewUploadTelemetry, gs_SettingsAssetsResourcePreviewCache, Graphics()))
			{
				UploadBlocked = true;
				UploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
				++RemainingHeavyResourceBatches;
				break;
			}
			char aFinalizeUploadExtra[160];
			str_format(aFinalizeUploadExtra, sizeof(aFinalizeUploadExtra), "tab=%d asset=%s bytes=%u",
				s_CurCustomTab, pItem->m_aName, (unsigned)ItemBytes);
			LogAssetsPerfStageForClient(Client(), "assets_finalize_load_texture_raw_move", UploadBatchTimer.ElapsedMs(), false, aFinalizeUploadExtra);
			UploadedBytesThisFrame += ItemBytes;
			++UploadedPreviewsThisFrame;
			if(ItemBytes > MaxPreviewUploadBytesPerFrame)
				++OversizedUploadsThisFrame;
			if(PreviewWasResized)
				++ResizedPreviewsThisFrame;
			char aUploadExtra[192];
			str_format(aUploadExtra, sizeof(aUploadExtra), "tab=%d asset=%s uploads_this_frame=%d bytes=%u bytes_used=%u bytes_budget=%u oversized=%d frame_context=%s jump_scroll=%d priority=%s queue_remaining=%d resized=%d",
				s_CurCustomTab, pItem->m_aName, UploadedPreviewsThisFrame, (unsigned)ItemBytes,
				(unsigned)UploadedBytesThisFrame, (unsigned)MaxPreviewUploadBytesPerFrame, ItemBytes > MaxPreviewUploadBytesPerFrame ? 1 : 0,
				AssetsUploadBlockFrameContextName(UploadFrameContext), UploadFrameContext.m_JumpScrollActive ? 1 : 0, AssetsResourcePriorityName(UploadPriority),
				(int)vReadyQueue.size(), PreviewWasResized ? 1 : 0);
			LogAssetsFramePerfStage("assets_preview_gpu_upload_batch", 0.0, true, aUploadExtra);
		}
		if(!vReadyQueue.empty() && !UploadBlocked && UploadedPreviewsThisFrame >= MaxPreviewUploadsPerFrame)
		{
			UploadBlocked = true;
			UploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
		}
		LogSettingsResourcePerf(SETTINGS_ASSETS, "upload", UploadedPreviewsThisFrame, MaxPreviewUploadsPerFrame, (int)vReadyQueue.size(), UploadBlocked ? UploadBlockReason : ESettingsWarmupMissReason::NONE, 0.0);
		char aDrainExtra[256];
		str_format(aDrainExtra, sizeof(aDrainExtra), "tab=%d processed=%d bytes_budget=%u queue_remaining=%d bytes_used=%u scroll_upload_cooldown=%d frame_context=%s upload_block=%s",
			s_CurCustomTab, UploadedPreviewsThisFrame, (unsigned)MaxPreviewUploadBytesPerFrame, (int)vReadyQueue.size(),
			(unsigned)UploadedBytesThisFrame, s_AssetsScrollUploadCooldownFrames,
			AssetsUploadBlockFrameContextName(UploadFrameContext), pAssetsUploadBlockFrameContext);
		LogAssetsFramePerfStage("assets_preview_upload_queue_drain", 0.0, true, aDrainExtra);
	};

	if(!UsesCombinedAssetList(pCurrentCategory))
	{
		static CListBox s_ListBox;
		s_ListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_OUTER);
		// 大面积卡片网格：入场整列同步淡入，不位移（整卡上下浮读作"晃"）。
		// 胶囊行：选中/悬浮走主题轨道（选中 = Theme.m_Selected 填充、无描边），
		// 滚动条回到覆盖式细轨。行距必须保持 0——行高里已经含 Margin 档作为卡片
		// 间距，组件再叠半档行距会让 SkipItems 的可见范围与滚动步进错位。
		const float LocalRowHeight = TextureHeight + AssetCardTextReserve + AssetCardFooterSpacing + Margin;
		s_ListBox.SetCapsuleRows(ContentMetrics.m_BodySize);
		s_ListBox.DoAutoSpacing(0.0f);
		// 选中与悬浮反馈统一取主题强调色（qm_ui_accent_color）：白 8%/14%
		// 的旧 token 不再参与行反馈，两种反馈同一份颜色、强度由组件统一补偿。
		const ColorRGBA LocalRowFeedbackColor = Ui()->QmControlTheme().m_Selected;
		s_ListBox.SetItemColors(LocalRowFeedbackColor, LocalRowFeedbackColor, LocalRowFeedbackColor);
		// 整数行：列表高度停在整行边界，底部不再裁出半张卡。
		s_ListBox.SetVisibleRowRange(1, std::max(1, (int)std::floor(std::max(0.0f, CustomList.h) / LocalRowHeight)));
		// 反馈矩形贴合卡片（卡片与格子之间有半格间隙）。卡片是独立视觉件，
		// 悬浮时勾一圈白边才读作「这张卡被指向」，行式列表仍保持纯填充。
		s_ListBox.SetItemSelectionInset(Margin / 2.0f);
		s_ListBox.SetRowFeedbackBorder(true);
		// 列宽按「行让位」这一份宽度算，与行胶囊右缘同源，不再写 ScrollbarWidthMax。
		const CUIRect StableCustomList = AssetsCardListAreaWithStableScrollbar(CustomList, s_ListBox.RowReserveWidth());
		const int LocalColumns = std::max(1, (int)(StableCustomList.w / (Margin + TextureWidth)));
		OldSelected = SelectedCustomAssetIndex(s_CurCustomTab, SearchListSize);
		static int s_LastEntryRestartSeq = -1;
		if(s_LastEntryRestartSeq != s_AssetsListEntryRestartSeq)
		{
			s_ListBox.RestartEntryAnimation();
			s_LastEntryRestartSeq = s_AssetsListEntryRestartSeq;
		}
		if(s_AssetsResetListScrollOnTabSwitch)
		{
			s_ListBox.ResetScroll();
			s_AssetsResetListScrollOnTabSwitch = false;
		}
		s_ListBox.DoStart(LocalRowHeight, SearchListSize, LocalColumns, 1, OldSelected, &CustomList, false);
		static std::vector<CButtonContainer> s_vLocalDeleteButtons;
		s_vLocalDeleteButtons.resize(SearchListSize);
		static std::vector<CButtonContainer> s_vLocalPreviewButtons;
		s_vLocalPreviewButtons.resize(SearchListSize);
		static char s_aPendingDeleteName[IO_MAX_PATH_LENGTH] = "";
		static SQmPopconfirmContext s_DeleteConfirmPopup;
		static CUIRect s_DeleteConfirmAnchor;
		// 目标行本帧是否仍在列表里：滚出视口就自动取消确认。
		static bool s_DeleteConfirmAnchorVisible = false;
		s_DeleteConfirmAnchorVisible = false;
		bool DeleteLocalRequested = false;
		char aDeleteLocalName[IO_MAX_PATH_LENGTH] = "";
		int FirstVisibleIndex = -1;
		int LastVisibleIndex = -1;
		// 换位追随的时间基准：切页/冷却/关动效时直接对齐，不做插值。
		{
			const double ReflowNow = time_get();
			const float ReflowDt = s_LocalReflowLastSec > 0.0 ? (float)((ReflowNow - s_LocalReflowLastSec) / time_freq()) : 0.0f;
			s_LocalReflowLastSec = ReflowNow;
			s_LocalCardReflow.BeginFrame(ReflowDt, LocalColumns, g_Config.m_QmUiMotionLevel == 0 || AssetsTabSwitchCooldownActive);
		}
		const SSettingsSkinListVisibleRange LocalVisibleRange = SettingsSkinListVisibleRangeForScroll(
			s_ListBox.ScrollOffsetY(), s_ListBox.ViewHeight(), LocalRowHeight, LocalColumns, (int)SearchListSize, 1);
		SResourcePreviewTelemetry LocalResourcePreviewTelemetry;
		DrainAssetsCardMetadataHydrationRequests(AssetsMetadataLayoutTokensThisFrame, LocalResourcePreviewTelemetry);
		SSettingsAssetsCardHydrationScheduler LocalCardHydrationScheduler = BeginAssetsCardHydrationFrame(
			AssetsShellOnlyFrame, AssetsTabSwitchCooldownActive, LocalVisibleRange.m_RenderedItems, AssetsMetadataLayoutTokensThisFrame, AssetsPreviewArtifactTokensThisFrame);
		CSettingsResourcePreviewScheduler LocalPreviewPipelineScheduler;
		LocalPreviewPipelineScheduler.BeginFrame(AssetsPreviewArtifactTokensThisFrame, LocalColumns, AssetsScrollPressure ? 0 : AdaptiveBudget.m_BackgroundTokens, AssetsTextureUploadTokensThisFrame);
		LocalPreviewPipelineScheduler.SetShellOnlyFrame(AssetsShellOnlyFrame);
		// 预览 key 的列宽按最终让位宽度算（与滚动条是否出现、让位动画进度无关），
		// 这样滚动条收放或动画中间帧都不会不停换 key、重复发起预览任务。
		const float LocalCardWidth = std::max(1.0f, StableCustomList.w / (float)LocalColumns - Margin);
		auto PrepareAssetsLocalVisibleContentBudgeted = [&]() {
			const bool ShowLocalOnlyBadge = pCurrentCategory != nullptr && pCurrentCategory->m_LocalOnlyBadge && !pCurrentCategory->m_WorkshopEnabled;
			for(int VisibleIndex = LocalVisibleRange.m_FirstItem; VisibleIndex < LocalVisibleRange.m_EndItem; ++VisibleIndex)
			{
				const SCustomItem *pItem = GetCustomItem(s_CurCustomTab, VisibleIndex);
				if(pItem == nullptr)
					continue;
				const char *pLocalStatusLabel = ResolveLocalAssetStatusLabel(pItem, ShowLocalOnlyBadge);
				// 空白材质没有作者行，把副标题位置用来提示它是「隐藏该类素材」的效果。
				const char *pAuthorLabel = pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : (IsBlankAssetName(pItem->m_aName) ? Localize("Blank: hides this asset") : "--");
				const std::string CardKey = BuildLocalAssetCardKey(s_CurCustomTab, pItem->m_aName);
				const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
				if(FindAssetsCardMetadata(CardCacheKey) == nullptr)
					RequestAssetsCardMetadataHydration(CardCacheKey, AssetCardDisplayName(pItem), pAuthorLabel, pLocalStatusLabel, true, false, ShowLocalOnlyBadge, LocalCardHydrationScheduler, LocalPreviewPipelineScheduler, LocalResourcePreviewTelemetry, true);
				if(AssetsContentWarmupBlocked)
					continue;
				if(s_CurCustomTab != ASSETS_TAB_ENTITY_BG || pItem->m_RenderTexture.IsValid())
					continue;
				if(str_comp(pItem->m_aName, "default") == 0)
					continue;
				// 与卡片绘制使用同一列宽，否则预取任务落在另一个 key 上，地图缩略图永远不会显示。
				const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pItem->m_aName, s_CurCustomTab, false, Graphics()->ScreenHiDPIScale(), LocalCardWidth);
				const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey);
				if(pPipelineState != nullptr && (pPipelineState->m_Texture.IsValid() || pPipelineState->m_PreviewJobPending || pPipelineState->m_UploadPending))
					continue;
				if(EntityBgPreviewStartBlocked(PreviewKey, GameClient(), pPipelineState))
					continue;
				if(!LocalPreviewPipelineScheduler.HasPreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE))
					break;
				const int ArtifactTextureSize = SettingsAssetPreviewBudgetedTextureSize(
					LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
					ASSET_PREVIEW_MIN_TEXTURE_SIZE,
					PreviewBudgetBytes,
					TextureMemoryUsageBytes,
					pItem->m_PreviewResidentBytes);
				if(StartAssetsEntityBgPreviewArtifactJob(PreviewKey, *static_cast<const SCustomEntityBg *>(pItem), Storage(), ArtifactTextureSize, Engine(), GameClient(), Ui(), LocalResourcePreviewTelemetry))
				{
					LocalPreviewPipelineScheduler.ConsumePreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE);
					++LocalResourcePreviewTelemetry.m_PreviewAdmissions;
				}
			}
		};
		PrepareAssetsLocalVisibleContentBudgeted();
		s_ListBox.SkipItems(LocalVisibleRange.m_FirstItem);
		for(size_t i = LocalVisibleRange.m_FirstItem; i < (size_t)LocalVisibleRange.m_EndItem; ++i)
		{
			const SCustomItem *pItem = GetCustomItem(s_CurCustomTab, i);
			if(pItem == nullptr)
				continue;

			const CListboxItem Item = s_ListBox.DoNextItem(pItem, OldSelected >= 0 && (size_t)OldSelected == i, AssetCardRadius);
			CUIRect ItemRect = Item.m_Rect;
			ItemRect.Margin(Margin / 2, &ItemRect);
			if(!Item.m_Visible)
				continue;
			const std::string CardKey = BuildLocalAssetCardKey(s_CurCustomTab, pItem->m_aName);
			// 槽位变了就滑过去：删除后后面整列上移，下载完成后新卡插进来其余让位。
			const vec2 SlotReflowOffset = s_LocalCardReflow.Track(CardKey.c_str(), (int)i, StableCustomList.w / (float)LocalColumns, LocalRowHeight);
			ItemRect.x += SlotReflowOffset.x;
			ItemRect.y += SlotReflowOffset.y;
			auto GaussianBlurSuppression = Item.SuppressGaussianBlur();
			if(FirstVisibleIndex < 0)
				FirstVisibleIndex = (int)i;
			LastVisibleIndex = (int)i;

			const CUIRect CardRect = ItemRect;
			const bool HasDeleteButton = CanDeleteLocalAssetByTab(Storage(), s_CurCustomTab, pItem->m_aName);
			const bool ShowLocalOnlyBadge = pCurrentCategory != nullptr && pCurrentCategory->m_LocalOnlyBadge && !pCurrentCategory->m_WorkshopEnabled;
			const bool ShowAuthorRow = AssetsCardShellShowsAuthorRow(s_CurCustomTab, false, false);
			const char *pLocalStatusLabel = ResolveLocalAssetStatusLabel(pItem, ShowLocalOnlyBadge);
			SSettingsAssetsCardShell Shell = LayoutAssetsCardShell(CardRect, pLocalStatusLabel, ShowLocalOnlyBadge, ShowAuthorRow);
			RenderAssetsCardShell(Shell);
			const bool CombinedVisible = i >= (size_t)LocalVisibleRange.m_FirstItem && i < (size_t)LocalVisibleRange.m_EndItem;
			const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
			const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pItem->m_aName, s_CurCustomTab, false, Graphics()->ScreenHiDPIScale(), LocalCardWidth);
			SResourcePreviewState &ResourcePreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
			SSettingsAssetsCardMetadataCacheEntry *pMetadata = SyncAssetsCardMetadata(CardCacheKey, AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, true, false, ShowLocalOnlyBadge);
			// 文字在「就绪」后淡入：fallback/streamed 两条路径共用同一透明度，避免
			// 水合逐帧到达时整块跳出、路径切换时闪烁（见 ResolveAssetsCardTextFadeScale）。
			SAssetsCardVisualState &CardState = GetAssetsCardVisualState(s_CurCustomTab, CardKey.c_str());
			std::optional<CUiScopedControlAlphaScale> TextFadeScope;
			const bool CardTextWillRender = pMetadata != nullptr || AssetsRenderCardMetadataFallback;
			const float TextFadeScale = ResolveAssetsCardTextFadeScale(CardKey.c_str(), CardTextWillRender);
			if(TextFadeScale < 0.999f)
				TextFadeScope.emplace(Ui(), TextFadeScale);
			if(pMetadata != nullptr)
			{
				// 滚动/壳帧期预热 streamed 文本容器（只排队构建、不绘制），
				// 切回 streamed 渲染时容器已就绪，文本区域不再空帧闪烁。
				if(AssetsContentWarmupBlocked)
				{
					RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, false);
					RenderAssetsCardMetadataFallback(Ui(), Shell, pMetadata->m_Title.c_str(), pMetadata->m_Author.c_str(), pMetadata->m_StatusLabel.c_str(), pMetadata->m_Installed || pMetadata->m_LocalOnly, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
				}
				else
					RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, true);
			}
			else if(AssetsRenderCardMetadataFallback)
				RenderAssetsCardMetadataFallback(Ui(), Shell, AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, true, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
			TextFadeScope.reset();
			SSettingsAssetsCardPreviewState PreviewState;
			PreviewState.m_EntityBgMapPreview = ResourcePreviewState.m_EntityBgMapPreview;
			PreviewState.m_Texture = pItem->m_RenderTexture;
			if(!PreviewState.m_Texture.IsValid())
			{
				const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey);
				if(pPipelineState != nullptr && pPipelineState->m_Texture.IsValid())
					PreviewState.m_Texture = pPipelineState->m_Texture;
			}
			// 刚下载装好的资源：商店缩略图早就在显存里，先借来顶住本地预览
			// 解码的那几帧，等管线出图后自然替换——不再出现「灰块闪一下」。
			if(!PreviewState.m_Texture.IsValid())
			{
				const SWorkshopHudState *pLocalWorkshopState = WorkshopStateByTab(s_CurCustomTab);
				if(pLocalWorkshopState != nullptr)
				{
					for(const SWorkshopHudAsset &Asset : pLocalWorkshopState->m_vAssets)
					{
						if(Asset.m_LocalName == pItem->m_aName && Asset.m_ThumbTexture.IsValid())
						{
							PreviewState.m_Texture = Asset.m_ThumbTexture;
							break;
						}
					}
				}
			}
			const ESettingsResourcePreviewDrawResult PipelineDrawResult = SettingsResourcePreviewDrawResult(ResourcePreviewState);
			const bool PreviewReady = PipelineDrawResult == ESettingsResourcePreviewDrawResult::READY_TEXTURE || PreviewState.m_Texture.IsValid();
			ResourcePreviewState.m_TextureReady = PreviewReady;
			if(PreviewReady)
			{
				++LocalResourcePreviewTelemetry.m_ReadyTextureCount;
			}
			else
			{
				++LocalResourcePreviewTelemetry.m_PlaceholderCount;
				PreviewState.m_Loading = true;
			}
			// 兜底：列表最后一行的格子宽度可能和预取时的均分宽度不同。
			// 绘制侧拿到真实 CardRect.w 后若仍没有任务，就用这个 key 再启动一次；
			// 已存在的预取任务会让 Start... 直接返回 false，不会重复渲染。
			const bool IsEntityBgDirectory = s_CurCustomTab == ASSETS_TAB_ENTITY_BG && static_cast<const SCustomEntityBg *>(pItem)->m_IsDirectory;
			if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && !PreviewReady && !IsEntityBgDirectory &&
				str_comp(pItem->m_aName, "default") != 0 &&
				!ResourcePreviewState.m_PreviewJobPending && !ResourcePreviewState.m_UploadPending && !ResourcePreviewState.m_Failed &&
				!EntityBgPreviewStartBlocked(PreviewKey, GameClient(), &ResourcePreviewState) &&
				LocalPreviewPipelineScheduler.HasPreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE))
			{
				const int ArtifactTextureSize = SettingsAssetPreviewBudgetedTextureSize(
					LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
					ASSET_PREVIEW_MIN_TEXTURE_SIZE,
					PreviewBudgetBytes,
					TextureMemoryUsageBytes,
					pItem->m_PreviewResidentBytes);
				if(StartAssetsEntityBgPreviewArtifactJob(PreviewKey, *static_cast<const SCustomEntityBg *>(pItem), Storage(), ArtifactTextureSize, Engine(), GameClient(), Ui(), LocalResourcePreviewTelemetry))
				{
					LocalPreviewPipelineScheduler.ConsumePreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE);
					++LocalResourcePreviewTelemetry.m_PreviewAdmissions;
				}
			}
			const bool IsEntityBgDefault = s_CurCustomTab == ASSETS_TAB_ENTITY_BG && str_comp(pItem->m_aName, "default") == 0;
			if(IsEntityBgDefault)
			{
				// default 不是图片资源：先画普通占位会留下一个与整框纯色不同形状的
				// 底块，看起来像纯色溢出或没有铺满。直接独占绘制整框。
				RenderEntityBgDefaultPreview(Shell.m_TextureRect);
			}
			else
			{
				RenderAssetsCardPreview(Shell, PreviewState, false, LocalCardHydrationScheduler.CanRenderPreview(CombinedVisible, PreviewReady), CardKey.c_str());
				if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && !PreviewReady)
				{
					if(IsEntityBgVideoAsset(pItem->m_aName))
						RenderEntityBgVideoFallback(Shell.m_TextureRect);
					else
					{
						// 实体层背景条目全部来自 .map 扫描；传统图片解码失败状态只用于
						// 阻止重复探测，不能当作地图渲染失败的结论。
						const bool FallbackFailed = ResourcePreviewState.m_Failed;
						RenderEntityBgFallback(Shell.m_TextureRect, PreviewState.m_EntityBgMapPreview, FallbackFailed);
					}
				}
			}

			const bool HasPreviewButton = PreviewReady && PreviewState.m_Texture.IsValid() && !IsEntityBgDirectory && !IsEntityBgDefault;
			const bool CardHovered = AssetsCardHovered(pItem, HasPreviewButton ? &s_vLocalPreviewButtons[i] : nullptr, HasDeleteButton ? &s_vLocalDeleteButtons[i] : nullptr);
			const SAssetsCardActionLayout ActionLayout = LayoutAssetsCardActions(CardState, Shell.m_TextureRect, CardHovered, HasPreviewButton, HasDeleteButton);
			if(HasDeleteButton)
			{
				if(s_aPendingDeleteName[0] != '\0' && str_comp(pItem->m_aName, s_aPendingDeleteName) == 0)
				{
					s_DeleteConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
					s_DeleteConfirmAnchorVisible = true;
				}
				if(DrawAssetsCardHoverAction(&s_vLocalDeleteButtons[i], ActionLayout.m_PrimaryRect, ActionLayout.m_PrimaryPresence, EQmIcon::TRASH, FONT_ICON_TRASH, Localize("Delete"), true))
				{
					DeleteLocalRequested = true;
					str_copy(aDeleteLocalName, pItem->m_aName, sizeof(aDeleteLocalName));
					// 记下按钮矩形：删除确认要贴在这一行上，而不是跳到屏幕中央。
					s_DeleteConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
				}
			}
			if(HasPreviewButton && DrawAssetsCardHoverAction(&s_vLocalPreviewButtons[i], ActionLayout.m_PreviewRect, ActionLayout.m_PreviewPresence, EQmIcon::SEARCH, AssetCardPreviewFallbackIcon, Localize("Preview"), true))
			{
				const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(false, PreviewState.m_EntityBgMapPreview);
				OpenAssetsPreviewOverlay(ActionLayout.m_PreviewAnchorRect, PreviewState.m_Texture, PreviewContentWidth, PreviewContentHeight,
					AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, PreviewState.m_DrawEntityTileArtifact);
			}
		}
		s_ListBox.SkipItems((int)SearchListSize - LocalVisibleRange.m_EndItem);
		char aLocalListFrameExtra[192];
		str_format(aLocalListFrameExtra, sizeof(aLocalListFrameExtra), "tab=%d items_total=%d items_rendered=%d items_skipped=%d rows_total=%d rows_visible=%d first=%d end=%d",
			s_CurCustomTab, LocalVisibleRange.m_TotalItems, LocalVisibleRange.m_RenderedItems, LocalVisibleRange.m_SkippedItems,
			LocalVisibleRange.m_TotalRows, LocalVisibleRange.m_VisibleRows, LocalVisibleRange.m_FirstItem, LocalVisibleRange.m_EndItem);
		LogAssetsFramePerfStage("assets_local_list_frame", 0.0, true, aLocalListFrameExtra);
		const int NewSelected = s_ListBox.DoEnd();
		const bool ListScrollActive = QmMenuUiScrollPerfActive(s_ListBox.WheelConsumedThisFrame(), s_ListBox.ScrollbarActive(), s_ListBox.ScrollbarAnimating());
		if(ListScrollActive)
		{
			StartSettingsPerfScrollWindow("assets_grid_scroll", SettingsPerfContextName(), "settings:assets", "none");
			SQmMenuUiFramePerf MenuUiPerf;
			MenuUiPerf.m_pPage = "settings:assets";
			MenuUiPerf.m_pOperation = "assets_grid_scroll";
			MenuUiPerf.m_ItemsTotal = LocalVisibleRange.m_TotalItems;
			MenuUiPerf.m_ItemsVisible = LocalVisibleRange.m_RenderedItems;
			MenuUiPerf.m_ItemsProcessed = LocalVisibleRange.m_RenderedItems;
			MenuUiPerf.m_ItemsSkipped = LocalVisibleRange.m_SkippedItems;
			MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? (float)std::chrono::duration<double, std::milli>(time_get_nanoseconds() - AssetsUiBudgetStartTime).count() : -1.0f;
			MenuUiPerf.m_CacheHits = gs_SettingsAssetsCardMetadataCacheHits;
			MenuUiPerf.m_CacheMisses = gs_SettingsAssetsCardMetadataCacheMisses;
			MenuUiPerf.m_CacheEvictions = gs_SettingsAssetsCardMetadataCacheEvictions;
			QmLogMenuUiFramePerf(MenuUiPerf, Client());
		}
		const int PreviousFirstVisibleIndex = s_AssetsLastFirstVisibleIndex[s_CurCustomTab];
		const int PreviousLastVisibleIndex = s_AssetsLastLastVisibleIndex[s_CurCustomTab];
		const int VisibleJumpThreshold = std::max(1, LocalColumns) * 2;
		const bool ListJumpScrollActive =
			FirstVisibleIndex >= 0 && PreviousFirstVisibleIndex >= 0 &&
			(abs(FirstVisibleIndex - PreviousFirstVisibleIndex) >= VisibleJumpThreshold ||
				abs(LastVisibleIndex - PreviousLastVisibleIndex) >= VisibleJumpThreshold);
		RefreshAssetsScrollUploadCooldownForOffset(ListScrollActive, s_ListBox.ScrollOffsetY(), s_aAssetsLastLocalScrollOffsetY[s_CurCustomTab], LocalRowHeight, ListJumpScrollActive);
		s_AssetsLastFirstVisibleIndex[s_CurCustomTab] = FirstVisibleIndex;
		s_AssetsLastLastVisibleIndex[s_CurCustomTab] = LastVisibleIndex;
		m_SettingsScrollActive = m_SettingsScrollActive || ListScrollActive;
		s_AssetsScrollActiveLastFrame = ListScrollActive;
		const SSettingsResourceFrameContext PreviewUploadFrameContext = SettingsBuildFrameContext(
			s_AssetsScrollCooldownFrames > 0, ListScrollActive, ListJumpScrollActive, s_AssetsPostScrollRecoveryFrames);
		RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudget(
			RemainingHeavyResourceBatches, PreviewUploadFrameContext, 4, 1);
		if(!AssetsContentWarmupBlocked && FirstVisibleIndex >= 0)
		{
			SchedulePreviewRange(FirstVisibleIndex, LastVisibleIndex, LocalColumns);
			char aVisibleExtra[160];
			str_format(aVisibleExtra, sizeof(aVisibleExtra), "tab=%d first=%d last=%d starts=%d",
				s_CurCustomTab, FirstVisibleIndex, LastVisibleIndex, PreviewDecodeStartsThisFrame);
			LogAssetsFramePerfStage("assets_preview_decode_start_visible", 0.0, PreviewDecodeStartsThisFrame > 0, aVisibleExtra);
		}
		if(!AssetsContentWarmupBlocked)
		{
			FinalizeReadyPreviewDecodes(PreviewUploadFrameContext);
			DrainReadyPreviewUploadsAfterList(PreviewUploadFrameContext);
		}
		auto ResetSelectedAssetToDefault = [&](const char *pDeletedName) {
			if(s_CurCustomTab == ASSETS_TAB_ENTITIES && str_comp(g_Config.m_ClAssetsEntities, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetsEntities, "default");
				GameClient()->m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
			}
			else if(s_CurCustomTab == ASSETS_TAB_GAME && str_comp(g_Config.m_ClAssetGame, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetGame, "default");
				GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
			}
			else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS && str_comp(g_Config.m_ClAssetEmoticons, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetEmoticons, "default");
				GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
			}
			else if(s_CurCustomTab == ASSETS_TAB_PARTICLES && str_comp(g_Config.m_ClAssetParticles, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetParticles, "default");
				GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
			}
			else if(s_CurCustomTab == ASSETS_TAB_HUD && str_comp(g_Config.m_ClAssetHud, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetHud, "default");
				GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
			}
			else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR && str_comp(g_Config.m_ClAssetGuiCursor, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetGuiCursor, "default");
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
			}
			else if(s_CurCustomTab == ASSETS_TAB_ARROW && str_comp(g_Config.m_ClAssetArrow, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetArrow, "default");
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
			}
			else if(s_CurCustomTab == ASSETS_TAB_STRONG_WEAK && str_comp(g_Config.m_ClAssetStrongWeak, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetStrongWeak, "default");
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);
			}
			else if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && IsEntityBgConfigSelected(pDeletedName))
			{
				g_Config.m_ClBackgroundEntities[0] = '\0';
				GameClient()->m_Background.LoadBackground();
			}
			else if(s_CurCustomTab == ASSETS_TAB_EXTRAS && str_comp(g_Config.m_ClAssetExtras, pDeletedName) == 0)
			{
				str_copy(g_Config.m_ClAssetExtras, "default");
				GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
			}
		};

		if(DeleteLocalRequested)
		{
			str_copy(s_aPendingDeleteName, aDeleteLocalName, sizeof(s_aPendingDeleteName));
			s_DeleteConfirmPopup.Reset();
			s_DeleteConfirmPopup.DefaultButtons();
			str_format(s_DeleteConfirmPopup.m_aMessage, sizeof(s_DeleteConfirmPopup.m_aMessage), Localize("Delete \"%s\"?"), s_aPendingDeleteName);
			s_DeleteConfirmPopup.m_ToneDanger = true;
			s_DeleteConfirmAnchorVisible = true;
		}

		// 每帧按目标行的当前矩形重放一次：列表滚动时气泡跟着按钮走；
		// 目标滚出视口（本帧没渲染到）则直接关闭并判定为取消。
		// 已经出结果就不要再重开（确认后的下一帧结果还没被消费）。
		if(s_aPendingDeleteName[0] != '\0' && !s_DeleteConfirmPopup.m_Confirmed && !s_DeleteConfirmPopup.m_Canceled)
		{
			if(s_DeleteConfirmAnchorVisible)
				QmShowPopconfirm(Ui(), &s_DeleteConfirmPopup, s_DeleteConfirmAnchor, &s_ListBox.ClipRect());
			else if(Ui()->IsPopupVisible(&s_DeleteConfirmPopup))
				Ui()->ClosePopupMenu(&s_DeleteConfirmPopup);
		}

		if(s_DeleteConfirmPopup.m_Confirmed)
		{
			SWorkshopHudState *pWorkshopState = WorkshopStateByTab(s_CurCustomTab);
			SWorkshopHudAsset *pWorkshopAsset = pWorkshopState != nullptr ? FindWorkshopAssetByLocalName(pWorkshopState, s_aPendingDeleteName) : nullptr;
			if(DeleteLocalAssetByTab(Storage(), s_CurCustomTab, s_aPendingDeleteName, pWorkshopAsset != nullptr ? pWorkshopAsset->m_InstallPath.c_str() : nullptr))
			{
				InvalidateAssetsResourcePreviewScope(s_CurCustomTab, Graphics(), false, s_aPendingDeleteName, false);
				CancelLocalAssetPreview(s_CurCustomTab, s_aPendingDeleteName);
				// 删除后旧本地卡片立即退出，同身份商店卡片若存在就从旧位置滑回商店区；
				// 重扫落地前不再画旧条目，也不会重复出现两张卡。删除前记录两种身份，
				// 避免本地名与工坊条目不完全一致时漏清挂起态。
				auto MarkDeletedCardState = [&](const std::string &CardKey) {
					SAssetsCardVisualState &DeletedState = GetAssetsCardVisualState(s_CurCustomTab, CardKey.c_str());
					DeletedState.m_PendingLocalRemoval = true;
					DeletedState.m_PendingLocalPromotion = false;
					DeletedState.m_PendingLocalName = s_aPendingDeleteName;
				};
				MarkDeletedCardState(BuildLocalAssetCardKey(s_CurCustomTab, s_aPendingDeleteName));
				MarkDeletedCardState(std::string("l:") + s_aPendingDeleteName);
				if(pWorkshopAsset != nullptr)
				{
					MarkDeletedCardState(BuildWorkshopAssetCardKey(*pWorkshopAsset));
					pWorkshopAsset->m_Installed = false;
					pWorkshopAsset->m_DownloadFailed = false;
					pWorkshopAsset->m_pDownloadTask.reset();
				}
				char aToastText[IO_MAX_PATH_LENGTH + 64];
				str_format(aToastText, sizeof(aToastText), Localize("Deleted \"%s\""), s_aPendingDeleteName);
				qm_ui::Toast(EQmToastKind::SUCCESS, aToastText);
				ResetSelectedAssetToDefault(s_aPendingDeleteName);
				// 本地 PNG 删除后，商店条目必须回到可下载区；缩略图 webp
				// 属于商店缓存，保留在 qmclient/cache/workshop/thumbs 下供回迁后的卡片继续预览。
				if(pWorkshopState != nullptr)
				{
					for(SWorkshopHudAsset &Asset : pWorkshopState->m_vAssets)
					{
						if(str_comp(Asset.m_LocalName.c_str(), s_aPendingDeleteName) == 0)
						{
							Asset.m_Installed = false;
							Asset.m_DownloadFailed = false;
							Asset.m_pDownloadTask.reset();
							break;
						}
					}
				}
				if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
				{
					// 实体层只摘掉这一条：整表重载会把「商店资源」文件夹一起清掉，
					// 用户会以为商店里的资源也被删了。
					const auto EntryIt = std::find(m_vEntityBgSourceNames.begin(), m_vEntityBgSourceNames.end(), std::string(s_aPendingDeleteName));
					if(EntryIt != m_vEntityBgSourceNames.end())
						m_vEntityBgSourceNames.erase(EntryIt);
					const auto SourceIt = m_vEntityBgSourceKinds.find(s_aPendingDeleteName);
					if(SourceIt != m_vEntityBgSourceKinds.end() && SourceIt->second == EEntityBgHierarchyEntrySource::WORKSHOP)
						m_vEntityBgSourceKinds.erase(SourceIt);
					if(SWorkshopHudState *pEntityBgWorkshopState = WorkshopStateByTab(ASSETS_TAB_ENTITY_BG))
					{
						for(SWorkshopHudAsset &Asset : pEntityBgWorkshopState->m_vAssets)
						{
							if(str_comp(Asset.m_LocalName.c_str(), s_aPendingDeleteName) == 0)
							{
								Asset.m_Installed = false;
								break;
							}
						}
					}
					QueueLocalListRefresh(s_CurCustomTab, 2);
				}
				else
				{
					// 同样延到下一帧：删除后本帧仍画旧卡片，下一帧才少一张。
					QueueLocalListRefresh(s_CurCustomTab, 1);
				}
			}
			else
			{
				char aToastText[IO_MAX_PATH_LENGTH + 64];
				str_format(aToastText, sizeof(aToastText), Localize("Could not delete \"%s\""), s_aPendingDeleteName);
				qm_ui::Toast(EQmToastKind::FAILED, aToastText);
				dbg_msg("assets", "failed to delete local asset '%s' in tab %d", s_aPendingDeleteName, s_CurCustomTab);
			}
			s_DeleteConfirmPopup.Reset();
			s_aPendingDeleteName[0] = '\0';
		}
		else if(s_DeleteConfirmPopup.m_Canceled)
		{
			s_DeleteConfirmPopup.Reset();
			s_aPendingDeleteName[0] = '\0';
		}

		if(!DeleteLocalRequested && !s_DeleteConfirmPopup.m_Confirmed && !s_DeleteConfirmPopup.m_Canceled && s_ListBox.WasItemSelected() && NewSelected >= 0 && OldSelected != NewSelected)
		{
			const SCustomItem *pSelectedItem = GetCustomItem(s_CurCustomTab, NewSelected);
			if(pSelectedItem->m_aName[0] != '\0')
			{
				if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
				{
					const auto *pEntityBgItem = static_cast<const SCustomEntityBg *>(pSelectedItem);
					if(pEntityBgItem->m_IsDirectory)
					{
						if(IsEntityBgParentFolderPath(pSelectedItem->m_aName))
						{
							char aParentFolder[IO_MAX_PATH_LENGTH];
							BuildEntityBgParentFolder(m_aEntityBgCurrentFolder, aParentFolder, sizeof(aParentFolder));
							str_copy(m_aEntityBgCurrentFolder, aParentFolder, sizeof(m_aEntityBgCurrentFolder));
						}
						else
						{
							str_copy(m_aEntityBgCurrentFolder, pSelectedItem->m_aName, sizeof(m_aEntityBgCurrentFolder));
						}
						QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);
						return;
					}
				}

				if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
				{
					str_copy(g_Config.m_ClAssetsEntities, pSelectedItem->m_aName);
					GameClient()->m_MapImages.ChangeEntitiesPath(pSelectedItem->m_aName);
				}
				else if(s_CurCustomTab == ASSETS_TAB_GAME)
				{
					str_copy(g_Config.m_ClAssetGame, pSelectedItem->m_aName);
					GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
				}
				else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
				{
					str_copy(g_Config.m_ClAssetEmoticons, pSelectedItem->m_aName);
					GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
				}
				else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
				{
					str_copy(g_Config.m_ClAssetParticles, pSelectedItem->m_aName);
					GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
				}
				else if(s_CurCustomTab == ASSETS_TAB_HUD)
				{
					str_copy(g_Config.m_ClAssetHud, pSelectedItem->m_aName);
					GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
				}
				else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR)
				{
					str_copy(g_Config.m_ClAssetGuiCursor, pSelectedItem->m_aName);
					GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
				}
				else if(s_CurCustomTab == ASSETS_TAB_ARROW)
				{
					str_copy(g_Config.m_ClAssetArrow, pSelectedItem->m_aName);
					GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
				}
				else if(s_CurCustomTab == ASSETS_TAB_STRONG_WEAK)
				{
					str_copy(g_Config.m_ClAssetStrongWeak, pSelectedItem->m_aName);
					GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);
				}
				else if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
				{
					ApplyEntityBgSelection(GameClient(), pSelectedItem->m_aName);
				}
				else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
				{
					str_copy(g_Config.m_ClAssetExtras, pSelectedItem->m_aName);
					GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
				}
			}
		}
	}

	if(const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(s_CurCustomTab); UsesCombinedAssetList(pCategory) && WorkshopHudView.h > 0.0f)
	{
		SWorkshopHudState *pWorkshopState = WorkshopStateByTab(s_CurCustomTab);
		dbg_assert(pWorkshopState != nullptr, "workshop asset state must exist");
		SWorkshopHudState &WorkshopState = *pWorkshopState;
		const char *pInstallFolder = pCategory->m_pInstallFolder;

		auto IsLocalAssetSelected = [&](const char *pName) {
			switch(s_CurCustomTab)
			{
			case ASSETS_TAB_HUD: return str_comp(pName, g_Config.m_ClAssetHud) == 0;
			case ASSETS_TAB_GAME: return str_comp(pName, g_Config.m_ClAssetGame) == 0;
			case ASSETS_TAB_EMOTICONS: return str_comp(pName, g_Config.m_ClAssetEmoticons) == 0;
			case ASSETS_TAB_PARTICLES: return str_comp(pName, g_Config.m_ClAssetParticles) == 0;
			case ASSETS_TAB_GUI_CURSOR: return str_comp(pName, g_Config.m_ClAssetGuiCursor) == 0;
			case ASSETS_TAB_ARROW: return str_comp(pName, g_Config.m_ClAssetArrow) == 0;
			case ASSETS_TAB_STRONG_WEAK: return str_comp(pName, g_Config.m_ClAssetStrongWeak) == 0;
			case ASSETS_TAB_ENTITY_BG: return IsEntityBgConfigSelected(pName);
			case ASSETS_TAB_EXTRAS: return str_comp(pName, g_Config.m_ClAssetExtras) == 0;
			case ASSETS_TAB_ENTITIES: return str_comp(pName, g_Config.m_ClAssetsEntities) == 0;
			default: return false;
			}
		};

		auto ApplyLocalAssetSelection = [&](const char *pName) {
			switch(s_CurCustomTab)
			{
			case ASSETS_TAB_HUD:
				str_copy(g_Config.m_ClAssetHud, pName);
				GameClient()->LoadHudSkin(g_Config.m_ClAssetHud);
				break;
			case ASSETS_TAB_GAME:
				str_copy(g_Config.m_ClAssetGame, pName);
				GameClient()->LoadGameSkin(g_Config.m_ClAssetGame);
				break;
			case ASSETS_TAB_EMOTICONS:
				str_copy(g_Config.m_ClAssetEmoticons, pName);
				GameClient()->LoadEmoticonsSkin(g_Config.m_ClAssetEmoticons);
				break;
			case ASSETS_TAB_PARTICLES:
				str_copy(g_Config.m_ClAssetParticles, pName);
				GameClient()->LoadParticlesSkin(g_Config.m_ClAssetParticles);
				break;
			case ASSETS_TAB_GUI_CURSOR:
				str_copy(g_Config.m_ClAssetGuiCursor, pName);
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", g_Config.m_ClAssetGuiCursor);
				break;
			case ASSETS_TAB_ARROW:
				str_copy(g_Config.m_ClAssetArrow, pName);
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", g_Config.m_ClAssetArrow);
				break;
			case ASSETS_TAB_STRONG_WEAK:
				str_copy(g_Config.m_ClAssetStrongWeak, pName);
				GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", g_Config.m_ClAssetStrongWeak);
				break;
			case ASSETS_TAB_ENTITY_BG:
				ApplyEntityBgSelection(GameClient(), pName);
				break;
			case ASSETS_TAB_EXTRAS:
				str_copy(g_Config.m_ClAssetExtras, pName);
				GameClient()->LoadExtrasSkin(g_Config.m_ClAssetExtras);
				break;
			case ASSETS_TAB_ENTITIES:
				str_copy(g_Config.m_ClAssetsEntities, pName);
				GameClient()->m_MapImages.ChangeEntitiesPath(g_Config.m_ClAssetsEntities);
				break;
			default:
				break;
			}
		};

		auto StartWorkshopListTask = [&](bool StaticCatalog) {
			WorkshopState.m_UsingStaticCatalog = StaticCatalog;
			auto pTask = HttpGet(StaticCatalog ? WORKSHOP_STATIC_CATALOG_URL : WORKSHOP_TEXTURES_URL);
			pTask->Timeout(CTimeout{10000, 20000, 200, 10});
			pTask->LogProgress(HTTPLOG::FAILURE);
			pTask->FailOnErrorStatus(false);
			WorkshopState.m_pListTask = std::move(pTask);
			WorkshopState.m_RefreshRequested = false;
			WorkshopState.m_LoadFailed = false;
			str_copy(WorkshopState.m_aError, "");
			Http()->Run(WorkshopState.m_pListTask);
		};

		// 缓存可先铺出目录，等待主动同步结果时也可以继续使用。
		if(!WorkshopState.m_Requested && !WorkshopState.m_pListTask && WorkshopState.m_vAssets.empty())
		{
			const char *pCacheFile = GetWorkshopCacheFilename(s_CurCustomTab);
			if(pCacheFile && LoadWorkshopCache(WorkshopState, Storage(), pCacheFile))
			{
				WorkshopState.m_CacheTime = Client()->LocalTime();
				WorkshopState.m_Requested = true; // Mark as loaded from cache
				gs_aInitCustomList[s_CurCustomTab] = true;
				if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
					QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);
				// Don't set m_LastRefreshTime here, so we won't auto-refresh
			}
		}

		if(pCategory->m_WorkshopEnabled && !WorkshopState.m_pListTask &&
			(WorkshopState.m_RefreshRequested || (!WorkshopState.m_Requested && WorkshopState.m_vAssets.empty())))
		{
			StartWorkshopListTask(false);
		}

		if(WorkshopState.m_pListTask && WorkshopState.m_pListTask->Done())
		{
			bool Parsed = false;
			char aError[sizeof(WorkshopState.m_aError)] = "";
			std::vector<SWorkshopHudAsset> vParsedAssets;
			const EHttpState ListTaskState = WorkshopState.m_pListTask->State();
			if(ListTaskState == EHttpState::DONE)
			{
				if(WorkshopState.m_pListTask->StatusCode() == 200)
				{
					json_value *pJson = WorkshopState.m_pListTask->ResultJson();
					if(pJson)
					{
						Parsed = ParseWorkshopAssets(pJson, *pCategory, vParsedAssets, aError, sizeof(aError));
						json_value_free(pJson);
					}
					else
					{
						str_copy(aError, "Workshop json parse failed", sizeof(aError));
					}
				}
				else
				{
					str_format(aError, sizeof(aError), "Workshop request failed (%d)", WorkshopState.m_pListTask->StatusCode());
				}
			}
			else if(ListTaskState == EHttpState::ABORTED)
			{
				str_copy(aError, "Workshop request aborted", sizeof(aError));
			}
			else
			{
				str_copy(aError, "Workshop request failed", sizeof(aError));
			}

			WorkshopState.m_pListTask.reset();

			if(!Parsed && ListTaskState != EHttpState::ABORTED && !WorkshopState.m_UsingStaticCatalog)
			{
				// 每次同步最多回退一次，下次同步仍优先请求紧凑目录。
				StartWorkshopListTask(true);
			}
			else if(Parsed)
			{
				// Incremental update: merge new data with existing data
				// Build a map of existing assets by ID for quick lookup
				std::unordered_map<std::string, size_t> ExistingAssetIndexMap;
				for(size_t i = 0; i < WorkshopState.m_vAssets.size(); ++i)
				{
					ExistingAssetIndexMap[WorkshopState.m_vAssets[i].m_Id] = i;
				}

				// Track which existing assets are still present in new data
				std::unordered_set<std::string> NewAssetIds;

				for(SWorkshopHudAsset &NewAsset : vParsedAssets)
				{
					if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
						NormalizeEntityBgWorkshopAsset(NewAsset, Storage());
					NewAsset.m_Installed = Storage()->FileExists(NewAsset.m_InstallPath.c_str(), IStorage::TYPE_SAVE);
					NewAssetIds.insert(NewAsset.m_Id);

					auto It = ExistingAssetIndexMap.find(NewAsset.m_Id);
					if(It != ExistingAssetIndexMap.end())
					{
						// Update existing asset: preserve texture and tasks
						SWorkshopHudAsset &ExistingAsset = WorkshopState.m_vAssets[It->second];
						if(!NewAsset.m_Installed &&
							pCategory->m_Kind == EAssetResourceKind::NAMED_SINGLE_FILE &&
							ExistingAsset.m_Installed &&
							!ExistingAsset.m_InstallPath.empty() &&
							Storage()->FileExists(ExistingAsset.m_InstallPath.c_str(), IStorage::TYPE_SAVE))
						{
							NewAsset.m_Installed = true;
							NewAsset.m_InstallPath = ExistingAsset.m_InstallPath;
							if(!ExistingAsset.m_LocalName.empty())
								NewAsset.m_LocalName = ExistingAsset.m_LocalName;
						}
						if(NewAsset.m_DownloadUrl == ExistingAsset.m_DownloadUrl && NewAsset.m_ContentHash == ExistingAsset.m_ContentHash &&
							NewAsset.m_InstallPath == ExistingAsset.m_InstallPath)
							NewAsset.m_pDownloadTask = std::move(ExistingAsset.m_pDownloadTask);
						else if(ExistingAsset.m_pDownloadTask)
							ExistingAsset.m_pDownloadTask->Abort();
						if(NewAsset.m_PreviewUrl != ExistingAsset.m_PreviewUrl)
						{
							// 同一条目更换预览时丢弃旧图以及仍在排队的预览结果。
							InvalidateAssetsResourcePreviewScope(s_CurCustomTab, Graphics(), true, ExistingAsset.m_Id.c_str());
							ResetWorkshopAssetRuntimeState(ExistingAsset, Graphics(), true);
							Storage()->RemoveFile(ExistingAsset.m_ThumbCachePath.c_str(), IStorage::TYPE_SAVE);
						}
						else
						{
							NewAsset.m_ThumbTexture = ExistingAsset.m_ThumbTexture;
							ExistingAsset.m_ThumbTexture = IGraphics::CTextureHandle();
							NewAsset.m_ThumbImage = std::move(ExistingAsset.m_ThumbImage);
							NewAsset.m_MemoryLease = std::move(ExistingAsset.m_MemoryLease);
							NewAsset.m_ThumbBytes = ExistingAsset.m_ThumbBytes;
							NewAsset.m_ThumbResized = ExistingAsset.m_ThumbResized;
							NewAsset.m_ThumbRequestedTextureSize = ExistingAsset.m_ThumbRequestedTextureSize;
							NewAsset.m_ThumbResidentBytes = ExistingAsset.m_ThumbResidentBytes;
							NewAsset.m_ThumbQueuedTier = ExistingAsset.m_ThumbQueuedTier;
							NewAsset.m_ThumbQueuedEpoch = ExistingAsset.m_ThumbQueuedEpoch;
							NewAsset.m_ThumbQueuedTab = ExistingAsset.m_ThumbQueuedTab;
							ExistingAsset.m_ThumbBytes = 0;
							ExistingAsset.m_ThumbResized = false;
							ExistingAsset.m_ThumbRequestedTextureSize = 0;
							ExistingAsset.m_ThumbResidentBytes = 0;
							ExistingAsset.m_ThumbQueuedTier = 0;
							ExistingAsset.m_ThumbQueuedEpoch = 0;
							ExistingAsset.m_ThumbQueuedTab = -1;
							NewAsset.m_ThumbDecodeFromRemote = ExistingAsset.m_ThumbDecodeFromRemote;
							NewAsset.m_pDecodeJob = std::move(ExistingAsset.m_pDecodeJob);
							NewAsset.m_pThumbTask = std::move(ExistingAsset.m_pThumbTask);
						}
						// Replace the existing asset with updated data
						ExistingAsset = std::move(NewAsset);
						if(ExistingAsset.m_Installed)
							PersistLocalAssetAuthorForWorkshopAsset(s_CurCustomTab, ExistingAsset, Storage());
						continue;
					}
					if(NewAsset.m_Installed)
						PersistLocalAssetAuthorForWorkshopAsset(s_CurCustomTab, NewAsset, Storage());
					// New asset: add to list
					WorkshopState.m_vAssets.push_back(std::move(NewAsset));
				}

				// Remove assets that are no longer in the remote list
				for(SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
				{
					if(!NewAssetIds.contains(Asset.m_Id))
					{
						InvalidateAssetsResourcePreviewScope(s_CurCustomTab, Graphics(), true, Asset.m_Id.empty() ? Asset.m_Name.c_str() : Asset.m_Id.c_str());
						ResetWorkshopAssetRuntimeState(Asset, Graphics(), true);
					}
				}
				WorkshopState.m_vAssets.erase(
					std::remove_if(WorkshopState.m_vAssets.begin(), WorkshopState.m_vAssets.end(),
						[&NewAssetIds](const SWorkshopHudAsset &Asset) {
							return !NewAssetIds.contains(Asset.m_Id);
						}),
					WorkshopState.m_vAssets.end());

				PruneWorkshopDecodeThumbQueue(WorkshopState);
				PruneWorkshopReadyThumbQueue(WorkshopState);

				WorkshopState.m_Requested = true;
				WorkshopState.m_LastRefreshTime = Client()->LocalTime();
				gs_aInitCustomList[s_CurCustomTab] = true;
				if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
					QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);

				// Save to local cache
				const char *pCacheFile = GetWorkshopCacheFilename(s_CurCustomTab);
				if(pCacheFile)
					SaveWorkshopCache(WorkshopState, Storage(), pCacheFile);
				FlushPersistedLocalAssetAuthorsIfDirty(Storage(), s_CurCustomTab);
				RefreshPublishedLocalAssetAuthorsForTab(s_CurCustomTab);
			}
			else
			{
				// Parsing failed, keep existing data
				WorkshopState.m_Requested = true;
				if(WorkshopState.m_vAssets.empty())
				{
					WorkshopState.m_LoadFailed = true;
					str_copy(WorkshopState.m_aError, aError);
				}
			}
		}

		bool RefreshLocalList = false;

		constexpr int MaxWorkshopThumbDecodeFinalizesPerFrame = 16;
		// 解码落盘是纯 CPU 操作，滚动期保留小流量让 ready 队列不断供，
		// 否则涓流上传恢复时也无图可传。
		int MaxWorkshopThumbDecodeFinalizesThisFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? 4 : MaxWorkshopThumbDecodeFinalizesPerFrame);
		int MaxWorkshopThumbUploadsPerFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_GpuUploadTokens);
		constexpr size_t MaxWorkshopThumbUploadBytesPerFrame = ASSET_PREVIEW_UPLOAD_MAX_BYTES_PER_FRAME;
		constexpr double MaxWorkshopThumbDecodeFinalizeMsPerFrame = 1.0;
		int WorkshopGpuUploadsThisFrame = 0;
		int WorkshopThumbFinalizesThisFrame = 0;
		int DeferredWorkshopThumbs = 0;
		size_t WorkshopThumbUploadedBytesThisFrame = 0;
		auto RefreshWorkshopAssetsUploadBudget = [&]() {
			RefreshAssetsUploadBudget();
			MaxWorkshopThumbDecodeFinalizesThisFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? 4 : MaxWorkshopThumbDecodeFinalizesPerFrame);
			MaxWorkshopThumbUploadsPerFrame = AssetsShellOnlyFrame ? 0 : (AssetsUploadBlocked ? AssetsVisibleTrickleTokens : AdaptiveBudget.m_GpuUploadTokens);
		};

		for(SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
		{
			if(Asset.m_pThumbTask && Asset.m_pThumbTask->Done())
			{
				bool ThumbOk = false;
				if(Asset.m_pThumbTask->State() == EHttpState::DONE)
				{
					CHttpResponseValidation Validation(*Asset.m_pThumbTask);
					ThumbOk = Asset.m_pThumbTask->StatusCode() == 200 && Validation.Commit();
				}
				Asset.m_pThumbTask.reset();
				if(ThumbOk && !Asset.m_ThumbTexture.IsValid() && !Asset.m_pDecodeJob)
				{
					Asset.m_ThumbRemoteFailed = false;
					Asset.m_ThumbCacheFailed = false;
					if(!SettingsAssetWorkAllowedWhileWindowInactive(WindowActive, Asset.m_ThumbHighPriority))
					{
						// HTTP 已完成；解除旧认领，激活后沿本地缓存入口继续准备。
						ClearWorkshopThumbRequestMarker(Asset);
						continue;
					}
					Asset.m_ThumbDecodeFromRemote = true;
					ESettingsAssetImageAdmission Admission = ESettingsAssetImageAdmission::DEFERRED;
					if(!StartBackgroundDecode(WorkshopState, Asset, Storage(), Engine(), Asset.m_ThumbRequestedTextureSize > 0 ? Asset.m_ThumbRequestedTextureSize : WORKSHOP_ASSET_PREVIEW_MAX_TEXTURE_SIZE, s_CurCustomTab, Client(), &Admission))
					{
						Asset.m_ThumbDecodeFromRemote = false;
						ClearWorkshopThumbRequestMarker(Asset);
						if(Admission == ESettingsAssetImageAdmission::DEFERRED)
							RecoverSettingsAssetCpuPressure(s_CurCustomTab, true);
						else
							Asset.m_ThumbRemoteFailed = true;
					}
				}
				else if(ThumbOk && !Asset.m_pDecodeJob)
				{
					// 旧低档贴图仍可显示，解除已完成下载的认领后再由缓存入口安排升档。
					Asset.m_ThumbRemoteFailed = false;
					Asset.m_ThumbCacheFailed = false;
					ClearWorkshopThumbRequestMarker(Asset);
				}
				else if(!ThumbOk)
				{
					Asset.m_ThumbRemoteFailed = true;
					ClearWorkshopThumbRequestMarker(Asset);
				}
			}

			if(Asset.m_pDownloadTask && Asset.m_pDownloadTask->Done())
			{
				bool DownloadOk = false;
				if(Asset.m_pDownloadTask->State() == EHttpState::DONE)
				{
					CHttpResponseValidation Validation(*Asset.m_pDownloadTask);
					DownloadOk = Asset.m_pDownloadTask->StatusCode() == 200 &&
						     Asset.MatchesDownloadHash(Asset.m_pDownloadTask->ResultSha256()) && Validation.Commit();
				}
				Asset.m_pDownloadTask.reset();
				Asset.m_DownloadFailed = !DownloadOk;
				char aToastText[512];
				if(DownloadOk)
				{
					Asset.m_Installed = true;
					// 本地重扫异步落地：先让同身份商店卡片留在原处（状态词立刻切到已下载），
					// 本地卡片合并出来后再按同一身份滑到本地位置，避免整卡消失重闪。
					SAssetsCardVisualState &CardState = GetAssetsCardVisualState(s_CurCustomTab, BuildWorkshopAssetCardKey(Asset).c_str());
					CardState.m_PendingLocalPromotion = true;
					CardState.m_PendingLocalRemoval = false;
					CardState.m_PendingLocalName = Asset.m_LocalName;
					PersistLocalAssetAuthorForWorkshopAsset(s_CurCustomTab, Asset, Storage());
					FlushPersistedLocalAssetAuthorsIfDirty(Storage(), s_CurCustomTab);
					RefreshLocalList = true;
					str_format(aToastText, sizeof(aToastText), Localize("Downloaded \"%s\""), Asset.m_Name.c_str());
					qm_ui::Toast(EQmToastKind::SUCCESS, aToastText);
				}
				else
				{
					str_format(aToastText, sizeof(aToastText), Localize("Could not download \"%s\""), Asset.m_Name.c_str());
					qm_ui::Toast(EQmToastKind::FAILED, aToastText);
				}
			}
		}
		auto FinalizeWorkshopReadyThumbs = [&](const SSettingsResourceFrameContext &FinalizeFrameContext) {
			if(!WindowActive)
				return;
			RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudgetWithScrollTrickle(
				RemainingHeavyResourceBatches, FinalizeFrameContext, 4, 1, AssetsVisibleTrickleTokens);
			CPerfTimer WorkshopDecodeFinalizeTimer;
			constexpr size_t MaxWorkshopThumbDecodePollsPerFrame = 24;
			const size_t PendingWorkshopDecodes = WorkshopState.m_vDecodeThumbQueue.size();
			const size_t WorkshopDecodePolls = std::min(PendingWorkshopDecodes, MaxWorkshopThumbDecodePollsPerFrame);
			for(size_t Poll = 0; Poll < WorkshopDecodePolls; ++Poll)
			{
				const std::string &AssetId = WorkshopState.m_vDecodeThumbQueue.front();
				auto Consume = [&] {
					WorkshopState.m_vDecodeThumbQueued.erase(WorkshopState.m_vDecodeThumbQueue.front());
					WorkshopState.m_vDecodeThumbQueue.pop_front();
				};
				auto Defer = [&](bool HighPriority) {
					return HighPriority || SettingsAssetQueueDeferFront(WorkshopState.m_vDecodeThumbQueue);
				};

				SWorkshopHudAsset *pAsset = FindWorkshopAssetById(WorkshopState, AssetId);
				if(pAsset == nullptr)
				{
					Consume();
					continue;
				}
				if(!pAsset->m_pDecodeJob)
				{
					if(pAsset->m_ThumbImage.m_pData && !QueueWorkshopReadyThumb(WorkshopState, *pAsset, s_CurCustomTab, Client()))
					{
						if(!Defer(pAsset->m_ThumbHighPriority))
							break;
						continue;
					}
					Consume();
					continue;
				}
				if(!pAsset->m_pDecodeJob->IsCompleted())
				{
					if(!Defer(pAsset->m_ThumbHighPriority))
						break;
					continue;
				}
				if(pAsset->m_ThumbTexture.IsValid() &&
					SettingsAssetPreviewResidentTextureSatisfiesRequest(
						true,
						pAsset->m_ThumbResidentBytes,
						pAsset->m_ThumbRequestedTextureSize))
				{
					pAsset->m_pDecodeJob.reset();
					Consume();
					continue;
				}

				const ESettingsResourcePriority FinalizePriority = pAsset->m_ThumbHighPriority ? ESettingsResourcePriority::VISIBLE : ESettingsResourcePriority::BACKGROUND;
				// 滚动期可见优先级保留涓流落盘：此前第 4 参传 0，把 6522 行
				// "滚动期保留 4 次落盘"的预算整个清零，涓流上传恢复时也无图可传。
				const int MaxFinalizesForFrame = SettingsResourceFrameStageBudget(FinalizeFrameContext, FinalizePriority, MaxWorkshopThumbDecodeFinalizesThisFrame, std::min(MaxWorkshopThumbDecodeFinalizesThisFrame, AssetsVisibleTrickleTokens));
				if(SettingsAssetPreviewShouldDeferFinalize(WorkshopThumbFinalizesThisFrame, WorkshopDecodeFinalizeTimer.ElapsedMs(), MaxFinalizesForFrame, MaxWorkshopThumbDecodeFinalizeMsPerFrame))
				{
					if(!Defer(pAsset->m_ThumbHighPriority))
						break;
					++DeferredWorkshopThumbs;
					continue;
				}
				if(!SettingsResourceConsumeSharedHeavyBudget(RemainingHeavyResourceBatches))
				{
					if(!Defer(pAsset->m_ThumbHighPriority))
						break;
					++DeferredWorkshopThumbs;
					continue;
				}

				CPerfTimer DecodeFinalizeBatchTimer;
				CFullAsyncImageLoadJob::SResult Result = pAsset->m_pDecodeJob->GetResult();
				pAsset->m_pDecodeJob.reset();
				if(Result.m_Success && Result.m_Image.m_pData)
				{
					const bool WasHighPriority = pAsset->m_ThumbHighPriority;
					const bool ResizedPreview = Result.m_Resized;
					// 解码交接保留最新请求代际与页签，上传回调仍需按它们认领结果。
					ResetWorkshopThumbReadyState(*pAsset, true);
					pAsset->m_ThumbHighPriority = WasHighPriority;
					pAsset->m_ThumbImage = std::move(Result.m_Image);
					pAsset->m_MemoryLease = std::move(Result.m_MemoryLease);
					pAsset->m_ThumbBytes = pAsset->m_ThumbImage.DataSize();
					if(pAsset->m_ThumbRequestedTextureSize <= 0)
						pAsset->m_ThumbRequestedTextureSize = WORKSHOP_ASSET_PREVIEW_MAX_TEXTURE_SIZE;
					pAsset->m_ThumbResized = ResizedPreview;
					if(QueueWorkshopReadyThumb(WorkshopState, *pAsset, s_CurCustomTab, Client()))
						Consume();
					else if(!Defer(pAsset->m_ThumbHighPriority))
						break;
					++WorkshopThumbFinalizesThisFrame;
					char aDecodeExtra[160];
					str_format(aDecodeExtra, sizeof(aDecodeExtra), "tab=%d asset=%s resized=%d finalized=%d w=%u h=%u",
						s_CurCustomTab, pAsset->m_Name.c_str(), ResizedPreview ? 1 : 0, WorkshopThumbFinalizesThisFrame,
						(unsigned)pAsset->m_ThumbImage.m_Width, (unsigned)pAsset->m_ThumbImage.m_Height);
					LogAssetsFramePerfStage("assets_workshop_thumb_decode_finalize_batch", DecodeFinalizeBatchTimer.ElapsedMs(), false, aDecodeExtra);
				}
				else
				{
					Result.m_Image.Free();
					Result.m_MemoryLease.Reset();
					const bool DecodeFromRemote = pAsset->m_ThumbDecodeFromRemote;
					pAsset->m_ThumbDecodeFromRemote = false;
					pAsset->m_ThumbCacheFailed = true;
					if(!pAsset->m_ThumbCachePath.empty())
					{
						Storage()->RemoveFile(pAsset->m_ThumbCachePath.c_str(), IStorage::TYPE_SAVE);
					}
					if(DecodeFromRemote)
						pAsset->m_ThumbRemoteFailed = true;
					ClearWorkshopThumbRequestMarker(*pAsset);
					Consume();
				}
			}
		};
		auto DrainWorkshopReadyThumbUploads = [&](const SSettingsResourceFrameContext &UploadFrameContext) {
			if(!WindowActive)
				return;
			RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudgetWithScrollTrickle(
				RemainingHeavyResourceBatches, UploadFrameContext, 4, 1, AssetsVisibleTrickleTokens);
			SSettingsResourceMergeBudget UploadBudget;
			UploadBudget.m_MaxGpuUploads = MaxWorkshopThumbUploadsPerFrame - WorkshopGpuUploadsThisFrame;
			SResourcePreviewUploadBudget WorkshopPreviewUploadBudget;
			WorkshopPreviewUploadBudget.m_MaxUploads = MaxWorkshopThumbUploadsPerFrame - WorkshopGpuUploadsThisFrame;
			WorkshopPreviewUploadBudget.m_pMergeBudget = &UploadBudget;
			WorkshopPreviewUploadBudget.m_pFrameBudget = SettingsFrameBudget();
			WorkshopPreviewUploadBudget.m_pGpuUploadLimiter = GameClient()->GpuUploadLimiter();
			SResourcePreviewTelemetry WorkshopPreviewUploadTelemetry;
			int WorkshopOversizedUploadsThisFrame = 0;
			ESettingsWarmupMissReason WorkshopUploadBlockReason = ESettingsWarmupMissReason::NONE;
			bool WorkshopUploadBlocked = false;
			WorkshopGpuUploadsThisFrame += DrainSharedResourcePreviewUploadQueue(MaxWorkshopThumbUploadsPerFrame - WorkshopGpuUploadsThisFrame, WorkshopPreviewUploadTelemetry);
			if(gs_SettingsAssetsResourcePreviewUploadScheduler.QueueDepth() > 0)
			{
				WorkshopUploadBlocked = true;
				WorkshopUploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
			}
			while(gs_SettingsAssetsResourcePreviewUploadScheduler.QueueDepth() == 0 && !WorkshopState.m_vReadyThumbQueue.empty() && WorkshopGpuUploadsThisFrame < MaxWorkshopThumbUploadsPerFrame)
			{
				SWorkshopHudAsset *pAsset = nullptr;
				size_t AssetBytes = 0;
				bool ThumbWasResized = false;
				bool HeavyReserved = false, Admitted = false;
				ESettingsResourcePriority UploadPriority = ESettingsResourcePriority::BACKGROUND;
				CPerfTimer UploadBatchTimer(false);
				const bool Consumed = SettingsAssetQueueTryConsumeFront(WorkshopState.m_vReadyThumbQueue, WorkshopState.m_vReadyThumbQueued, [](const auto &Id) { return Id; }, [&](const std::string &ReadyAssetId) {

						pAsset = FindWorkshopAssetById(WorkshopState, ReadyAssetId);
						if(pAsset == nullptr)
							return true;
						if(pAsset->m_ThumbTexture.IsValid())
						{
							ResetWorkshopThumbReadyState(*pAsset);
							return true;
						}
						if(pAsset->m_ThumbImage.m_pData == nullptr)
							return true;

						AssetBytes = pAsset->m_ThumbBytes;
						UploadPriority = pAsset->m_ThumbHighPriority ? ESettingsResourcePriority::VISIBLE : ESettingsResourcePriority::BACKGROUND;
						// 滚动上下文里可见优先级保留涓流预算（ScrollActiveVisibleBudget），
						// 之前传 0 等于把框架自带的滚动期可见涓流关死了。
						const int MaxUploadsForFrame = SettingsResourceFrameStageBudget(UploadFrameContext, UploadPriority, MaxWorkshopThumbUploadsPerFrame, std::min(MaxWorkshopThumbUploadsPerFrame, AssetsVisibleTrickleTokens));
						if(WorkshopGpuUploadsThisFrame >= MaxUploadsForFrame)
						{
							WorkshopUploadBlocked = true;
							WorkshopUploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
							return false;
						}
						if(!SettingsResourceUploadWithinByteBudget(WorkshopGpuUploadsThisFrame, WorkshopThumbUploadedBytesThisFrame, AssetBytes, MaxWorkshopThumbUploadBytesPerFrame))
						{
							if(!SettingsResourceOversizedUploadAllowed(UploadFrameContext, m_SettingsPageSwitchActive, UploadPriority, WorkshopOversizedUploadsThisFrame, AssetBytes, MaxWorkshopThumbUploadBytesPerFrame))
							{
								WorkshopUploadBlocked = true;
								WorkshopUploadBlockReason = AssetBytes > MaxWorkshopThumbUploadBytesPerFrame ?
												    ESettingsWarmupMissReason::OVERSIZED_UPLOAD_DEFERRED :
												    ESettingsWarmupMissReason::UPLOAD_BYTES_BUDGET;
								return false;
							}
						}
						if(!SettingsResourceConsumeSharedHeavyBudget(RemainingHeavyResourceBatches))
						{
							WorkshopUploadBlocked = true;
							WorkshopUploadBlockReason = ESettingsWarmupMissReason::SHARED_HEAVY_BUDGET;
							return false;
						}
						HeavyReserved = true;
					UploadBatchTimer = CPerfTimer();
						ThumbWasResized = pAsset->m_ThumbResized;
						const std::string UploadAssetId = pAsset->m_Id;
						const unsigned UploadEpoch = pAsset->m_ThumbQueuedEpoch;
						const int UploadTab = pAsset->m_ThumbQueuedTab;
						const int UploadTextureSize = pAsset->m_ThumbRequestedTextureSize;
						const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pAsset->m_Id.empty() ? pAsset->m_Name.c_str() : pAsset->m_Id.c_str(), s_CurCustomTab, true, Graphics()->ScreenHiDPIScale(), TextureWidth);
						SResourcePreviewState &PreviewCacheState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
						if(!gs_SettingsAssetsResourcePreviewUploadScheduler.EnqueueUploadToTarget(
							   PreviewKey,
							   std::move(pAsset->m_ThumbImage),
							   [&] { return [this, UploadAssetId, UploadEpoch, UploadTab, UploadTextureSize](bool TextureValid, IGraphics::CTextureHandle Texture) {
									 SWorkshopHudState *pUploadState = WorkshopStateByTab(UploadTab);
									 SWorkshopHudAsset *pUploadAsset = pUploadState != nullptr ? FindWorkshopAssetById(*pUploadState, UploadAssetId) : nullptr;
									 if(pUploadAsset == nullptr || pUploadAsset->m_ThumbQueuedEpoch != UploadEpoch || pUploadAsset->m_ThumbQueuedTab != UploadTab)
									 {
										 if(Texture.IsValid())
											 Graphics()->UnloadTexture(&Texture);
										 return;
									 }
									 if(TextureValid && Texture.IsValid())
									 {
										 if(pUploadAsset->m_ThumbTexture.IsValid())
											 Graphics()->UnloadTexture(&pUploadAsset->m_ThumbTexture);
										 pUploadAsset->m_ThumbTexture = Texture;
										 pUploadAsset->m_ThumbResidentBytes = PreviewTextureSizeBytesEstimate(UploadTextureSize);
									 }
									 ResetWorkshopThumbReadyState(*pUploadAsset);
								 }; },
							   pAsset->m_Name.c_str(), &pAsset->m_MemoryLease))
							return false;
						PreviewCacheState.m_UploadPending = true;
						Admitted = true;
						return true; });
				if(!Consumed)
				{
					if(HeavyReserved)
						++RemainingHeavyResourceBatches;
					WorkshopUploadBlocked = true;
					if(WorkshopUploadBlockReason == ESettingsWarmupMissReason::NONE)
						WorkshopUploadBlockReason = ESettingsWarmupMissReason::DEPENDENCY_NOT_READY;
					break;
				}
				if(!Admitted)
					continue;
				if(!gs_SettingsAssetsResourcePreviewUploadScheduler.DrainOne(WorkshopPreviewUploadBudget, WorkshopPreviewUploadTelemetry, gs_SettingsAssetsResourcePreviewCache, Graphics()))
				{
					WorkshopUploadBlocked = true;
					WorkshopUploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
					++RemainingHeavyResourceBatches;
					break;
				}
				WorkshopThumbUploadedBytesThisFrame += AssetBytes;
				++WorkshopGpuUploadsThisFrame;
				if(AssetBytes > MaxWorkshopThumbUploadBytesPerFrame)
					++WorkshopOversizedUploadsThisFrame;
				char aExtra[192];
				str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s uploads_this_frame=%d bytes=%u bytes_used=%u bytes_budget=%u oversized=%d frame_context=%s priority=%s queue_remaining=%d resized=%d",
					s_CurCustomTab, pAsset->m_Name.c_str(), WorkshopGpuUploadsThisFrame, (unsigned)AssetBytes,
					(unsigned)WorkshopThumbUploadedBytesThisFrame, (unsigned)MaxWorkshopThumbUploadBytesPerFrame, AssetBytes > MaxWorkshopThumbUploadBytesPerFrame ? 1 : 0,
					AssetsUploadBlockFrameContextName(UploadFrameContext), AssetsResourcePriorityName(UploadPriority),
					(int)WorkshopState.m_vReadyThumbQueue.size(), ThumbWasResized ? 1 : 0);
				LogAssetsFramePerfStage("assets_workshop_thumb_upload_batch", UploadBatchTimer.ElapsedMs(), false, aExtra);
			}
			if(!WorkshopState.m_vReadyThumbQueue.empty() && !WorkshopUploadBlocked && WorkshopGpuUploadsThisFrame >= MaxWorkshopThumbUploadsPerFrame)
			{
				WorkshopUploadBlocked = true;
				WorkshopUploadBlockReason = ESettingsWarmupMissReason::GPU_UPLOAD_BUDGET;
			}
			LogSettingsResourcePerf(SETTINGS_ASSETS, "upload", WorkshopGpuUploadsThisFrame, MaxWorkshopThumbUploadsPerFrame, (int)WorkshopState.m_vReadyThumbQueue.size(), WorkshopUploadBlocked ? WorkshopUploadBlockReason : ESettingsWarmupMissReason::NONE, 0.0);
			char aWorkshopFinalizeExtra[160];
			str_format(aWorkshopFinalizeExtra, sizeof(aWorkshopFinalizeExtra), "tab=%d finalized=%d deferred=%d ready_queue=%d recovery_frames=%d heavy_batches_left=%d scroll_upload_cooldown=%d frame_context=%s upload_block=%s",
				s_CurCustomTab, WorkshopThumbFinalizesThisFrame, DeferredWorkshopThumbs, (int)WorkshopState.m_vReadyThumbQueue.size(),
				s_AssetsPostScrollRecoveryFrames, RemainingHeavyResourceBatches, s_AssetsScrollUploadCooldownFrames,
				AssetsUploadBlockFrameContextName(UploadFrameContext), pAssetsUploadBlockFrameContext);
			LogAssetsFramePerfStage("assets_workshop_thumb_decode_finalize_total", 0.0, WorkshopThumbFinalizesThisFrame > 0 || DeferredWorkshopThumbs > 0 || !WorkshopState.m_vReadyThumbQueue.empty(), aWorkshopFinalizeExtra);
		};
		if(DeferredWorkshopThumbs > 0)
		{
			char aDeferredExtra[128];
			str_format(aDeferredExtra, sizeof(aDeferredExtra), "tab=%d deferred=%d uploads=%d ready_queue=%d",
				s_CurCustomTab, DeferredWorkshopThumbs, WorkshopGpuUploadsThisFrame, (int)WorkshopState.m_vReadyThumbQueue.size());
			LogAssetsPerfStageForClient(Client(), "assets_workshop_thumb_decode_deferred", 0.0, true, aDeferredExtra);
		}
		if(s_AssetsFocusPerfFrames > 0)
		{
			const char *pFocusFrameContext = AssetsResourceFrameContextName(ResourceFrameContext);
			char aFocusExtra[768];
			str_format(aFocusExtra, sizeof(aFocusExtra),
				"window_active=%d page=%s tab=%s frame_context=%s focus_resume=%d focus_frames_left=%d local_decode_queue=%d local_ready_queue=%d workshop_decode_queue=%d workshop_ready_queue=%d preview_finalize=%d preview_upload=%d workshop_finalize=%d workshop_upload=%d texture_memory_usage=%llu resident_preview_bytes=%llu workshop_resident_preview_bytes=%llu graphics_swap=see_perf_main_thread",
				WindowActive ? 1 : 0, "assets", AssetsSettingsTabName(s_CurCustomTab), pFocusFrameContext,
				1, s_AssetsFocusPerfFrames, (int)m_aaCustomPreviewDecodeQueue[s_CurCustomTab].size(), (int)m_aaCustomPreviewReadyQueue[s_CurCustomTab].size(),
				(int)WorkshopState.m_vDecodeThumbQueue.size(), (int)WorkshopState.m_vReadyThumbQueue.size(),
				PreviewDecodeFinalizesThisFrame, UploadedPreviewsThisFrame, WorkshopThumbFinalizesThisFrame, WorkshopGpuUploadsThisFrame,
				static_cast<unsigned long long>(TextureMemoryUsageBytes), static_cast<unsigned long long>(ResidentPreviewBytes), static_cast<unsigned long long>(WorkshopResidentPreviewBytes));
			LogAssetsPerfStageForClient(Client(), "assets_focus_observation", 0.0, true, aFocusExtra);
			--s_AssetsFocusPerfFrames;
		}
		if(RefreshLocalList)
		{
			// 排队到下一帧开头执行：本帧照常把旧列表画完，用户看不到「空一帧」。
			// 实体层走层级同步（贴图会被带走复用），其它页走整表重载。
			QueueLocalListRefresh(s_CurCustomTab, s_CurCustomTab == ASSETS_TAB_ENTITY_BG ? 2 : 1);
		}

		DrawRoundedSurface(Ui(), WorkshopHudView, Ui()->ScaleBackgroundAlpha(ui_token::list::CONTAINER_BACKGROUND), ColorRGBA(), 8.0f);
		WorkshopHudView.Margin(8.0f, &WorkshopHudView);

		CUIRect WorkshopListArea = WorkshopHudView;
		WorkshopListArea.HSplitTop(4.0f, nullptr, &WorkshopListArea);
		auto &CardVisualStates = gs_aSettingsAssetsCardVisualStates[std::clamp(s_CurCustomTab, (int)ASSETS_TAB_ENTITIES, (int)NUMBER_OF_ASSETS_TABS - 1)];
		for(auto &Entry : CardVisualStates)
		{
			SAssetsCardVisualState &State = Entry.second;
			if(!State.m_PendingLocalPromotion && !State.m_PendingLocalRemoval)
				continue;
			// 以卡片身份判断本地条目是否在场：同名条目与商店卡不共用身份时也不会误清。
			bool LocalPresent = false;
			VisitOwnedSettingsAssetList(s_CurCustomTab, [&](auto &Items) {
				if(LocalPresent)
					return;
				for(const auto &Item : Items)
				{
					if(BuildLocalAssetCardKey(s_CurCustomTab, Item.m_aName) == Entry.first)
					{
						LocalPresent = true;
						break;
					}
				}
			});
			if(!LocalPresent)
				LocalPresent = LocalAssetListContainsName(s_CurCustomTab, State.m_PendingLocalName.c_str());
			bool WorkshopInstalled = false;
			for(const SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
			{
				if(BuildWorkshopAssetCardKey(Asset) == Entry.first)
				{
					WorkshopInstalled = Asset.m_Installed;
					break;
				}
			}
			// 本地重扫已经合并出条目：商店侧过渡卡片退出，同身份本地卡片接手位置。
			if(State.m_PendingLocalPromotion && (LocalPresent || !WorkshopInstalled))
			{
				State.m_PendingLocalPromotion = false;
				State.m_PendingLocalName.clear();
			}
			// 重扫已经摘掉已删除条目：移除旧本地卡片的隐藏标记。
			if(State.m_PendingLocalRemoval && !LocalPresent)
			{
				State.m_PendingLocalRemoval = false;
				State.m_PendingLocalName.clear();
			}
		}
		const size_t LocalAssetTotalCount = SearchListSize;
		std::vector<size_t> vVisibleLocalAssetIndices;
		vVisibleLocalAssetIndices.reserve(LocalAssetTotalCount);
		for(size_t LocalIndex = 0; LocalIndex < LocalAssetTotalCount; ++LocalIndex)
		{
			const SCustomItem *pItem = GetCustomItem(s_CurCustomTab, LocalIndex);
			if(pItem == nullptr)
				continue;
			const std::string CardKey = BuildLocalAssetCardKey(s_CurCustomTab, pItem->m_aName);
			const auto StateIt = CardVisualStates.find(CardKey);
			if(StateIt != CardVisualStates.end() && StateIt->second.m_PendingLocalRemoval)
				continue;
			vVisibleLocalAssetIndices.push_back(LocalIndex);
		}
		const size_t LocalAssetCount = vVisibleLocalAssetIndices.size();

		const size_t AssetCount = WorkshopState.m_vAssets.size();
		static std::array<std::vector<CButtonContainer>, NUMBER_OF_ASSETS_TABS> s_avWorkshopActionButtons;
		auto &vWorkshopActionButtons = s_avWorkshopActionButtons[s_CurCustomTab];
		vWorkshopActionButtons.resize(AssetCount);
		static std::array<std::vector<CButtonContainer>, NUMBER_OF_ASSETS_TABS> s_avWorkshopPreviewButtons;
		auto &vWorkshopPreviewButtons = s_avWorkshopPreviewButtons[s_CurCustomTab];
		vWorkshopPreviewButtons.resize(AssetCount);

		std::vector<size_t> vVisibleDownloadableAssetIndices;
		vVisibleDownloadableAssetIndices.reserve(AssetCount);
		auto ShouldShowEntityBgWorkshopAssetsInCurrentFolder = [&]() {
			return m_ShowWorkshopAssets && IsEntityBgWorkshopFolderOrChild(m_aEntityBgCurrentFolder);
		};
		auto WorkshopAssetMatchesCurrentEntityBgFolder = [&](const SWorkshopHudAsset &Asset) {
			if(!ShouldShowEntityBgWorkshopAssetsInCurrentFolder())
				return false;
			return EntityBgWorkshopAssetMatchesFolder(Asset.m_LocalName, m_aEntityBgCurrentFolder);
		};
		const char *pWorkshopFilter = s_aFilterInputs[s_CurCustomTab].GetString();
		for(size_t AssetIndex = 0; AssetIndex < AssetCount; ++AssetIndex)
		{
			const SWorkshopHudAsset &Asset = WorkshopState.m_vAssets[AssetIndex];
			const std::string CardKey = BuildWorkshopAssetCardKey(Asset);
			const auto StateIt = CardVisualStates.find(CardKey);
			const bool PendingPromotion = StateIt != CardVisualStates.end() && StateIt->second.m_PendingLocalPromotion && Asset.m_Installed;
			// 已安装但本地重扫尚未落地：商店卡片留到本地卡片可选时再让位，
			// 避免下载完成的瞬间整张卡消失一帧。
			if(Asset.m_Installed && !PendingPromotion)
				continue;
			if(!m_ShowWorkshopAssets)
				continue;
			if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && !WorkshopAssetMatchesCurrentEntityBgFolder(Asset))
				continue;
			if(!SearchFilterMatches(pWorkshopFilter, Asset.m_Name.c_str(), Asset.m_Author.c_str()) && !Asset.MatchesTag(pWorkshopFilter))
				continue;
			vVisibleDownloadableAssetIndices.push_back(AssetIndex);
		}
		// 本地始终排在网络前面；网络区内部按当前排序字段独立排序。
		std::sort(vVisibleDownloadableAssetIndices.begin(), vVisibleDownloadableAssetIndices.end(), [&](size_t LeftIndex, size_t RightIndex) {
			const SWorkshopHudAsset &Left = WorkshopState.m_vAssets[LeftIndex];
			const SWorkshopHudAsset &Right = WorkshopState.m_vAssets[RightIndex];
			return AssetsLibrarySortBefore(
				{Left.m_Name.c_str(), Left.m_Name.c_str(), Left.m_Author.c_str()},
				{Right.m_Name.c_str(), Right.m_Name.c_str(), Right.m_Author.c_str()},
				s_AssetsSortState);
		});

		const size_t CombinedCount = LocalAssetCount + vVisibleDownloadableAssetIndices.size();
		// 卡片网格的统一外观：本地+商店混合列表与空/加载态共用同一份列宽估算。
		static CListBox s_WorkshopAssetsListBox;
		s_WorkshopAssetsListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_OUTER);
		// 大面积卡片网格：入场整列同步淡入，不位移。
		// 胶囊行：选中/悬浮走主题轨道（选中 = Theme.m_Selected 填充、无描边），
		// 滚动条回到覆盖式细轨；行高已含 Margin 卡片间距，行距保持 0，
		// SkipItems 的可见范围与滚动步进才和行高一致。
		const float WorkshopRowHeight = TextureHeight + AssetCardTextReserve + AssetCardFooterSpacing + Margin;
		s_WorkshopAssetsListBox.SetCapsuleRows(ContentMetrics.m_BodySize);
		s_WorkshopAssetsListBox.DoAutoSpacing(0.0f);
		// 选中与悬浮反馈统一取主题强调色，与本地资源网格、语言/主题列表同一口径。
		const ColorRGBA WorkshopRowFeedbackColor = Ui()->QmControlTheme().m_Selected;
		s_WorkshopAssetsListBox.SetItemColors(WorkshopRowFeedbackColor, WorkshopRowFeedbackColor, WorkshopRowFeedbackColor);
		// 反馈矩形贴合卡片（卡片与格子之间有半格间隙），悬浮勾白边，与本地资源网格一致。
		s_WorkshopAssetsListBox.SetItemSelectionInset(Margin / 2.0f);
		s_WorkshopAssetsListBox.SetRowFeedbackBorder(true);
		if(CombinedCount == 0)
		{
			const CUIRect StableWorkshopListArea = AssetsCardListAreaWithStableScrollbar(WorkshopListArea, s_WorkshopAssetsListBox.RowReserveWidth());
			const int Columns = std::max(1, static_cast<int>(StableWorkshopListArea.w / (Margin + TextureWidth)));
			const bool AssetsInitialEntryLoading = m_aAssetLoadStates[s_CurCustomTab] == ASSET_LOAD_STATE_LOADING || WorkshopState.m_pListTask != nullptr;
			if(AssetsInitialEntryLoading)
			{
				RenderAssetsCardLoadingShells(StableWorkshopListArea, WorkshopRowHeight, Columns, true);
				char aGeometryExtra[224];
				str_format(aGeometryExtra, sizeof(aGeometryExtra), "stage=assets_card_geometry tab=%d columns=%d row_height=%.2f first=%d end=%d stable=%d geometry_changed=%d loading_shell=1",
					s_CurCustomTab, Columns, WorkshopRowHeight, 0, 0, 1, 0);
				LogAssetsFramePerfStage("assets_card_geometry", 0.0, true, aGeometryExtra);
			}
			else if(WorkshopState.m_LoadFailed)
			{
				char aText[192];
				str_format(aText, sizeof(aText), "%s: %s", Localize("Failed to load"), WorkshopState.m_aError[0] != '\0' ? WorkshopState.m_aError : "unknown");
				SLabelProperties LabelProps;
				LabelProps.m_MaxWidth = static_cast<int>(WorkshopListArea.w);
				Ui()->DoLabel(&WorkshopListArea, aText, ContentMetrics.m_BodySize, TEXTALIGN_MC, LabelProps);
			}
			else
			{
				DoSettingsMenuLabel(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, "assets-workshop-no-assets", &WorkshopListArea, Localize("No assets"), ContentMetrics.m_BodySize, TEXTALIGN_MC);
			}
		}
		else
		{
			static int s_WorkshopEntryRestartSeq = -1;
			if(s_WorkshopEntryRestartSeq != s_AssetsListEntryRestartSeq)
			{
				s_WorkshopAssetsListBox.RestartEntryAnimation();
				s_WorkshopEntryRestartSeq = s_AssetsListEntryRestartSeq;
			}
			// 列宽按「行让位」这一份宽度算，与行胶囊右缘同源，不再写 ScrollbarWidthMax。
			const CUIRect StableWorkshopListArea = AssetsCardListAreaWithStableScrollbar(WorkshopListArea, s_WorkshopAssetsListBox.RowReserveWidth());
			const int Columns = std::max(1, static_cast<int>(StableWorkshopListArea.w / (Margin + TextureWidth)));
			const int OldCombinedSelected = SelectedCombinedAssetIndex(s_CurCustomTab, vVisibleLocalAssetIndices);
			if(s_AssetsResetListScrollOnTabSwitch)
			{
				s_WorkshopAssetsListBox.ResetScroll();
				s_AssetsResetListScrollOnTabSwitch = false;
			}
			// 整数行：列表高度停在整行边界，底部不再裁出半张卡。
			s_WorkshopAssetsListBox.SetVisibleRowRange(1, std::max(1, (int)std::floor(std::max(0.0f, WorkshopListArea.h) / WorkshopRowHeight)));
			s_WorkshopAssetsListBox.DoStart(WorkshopRowHeight, CombinedCount, Columns, 1, OldCombinedSelected, &WorkshopListArea, false, IGraphics::CORNER_ALL);
			{
				const double ReflowNow = time_get();
				const float ReflowDt = s_CombinedReflowLastSec > 0.0 ? (float)((ReflowNow - s_CombinedReflowLastSec) / time_freq()) : 0.0f;
				s_CombinedReflowLastSec = ReflowNow;
				// 下载/删除会让卡片跨「本地/商店」分区换槽（可能跨好几行）：
				// 用可视高度作夹取半径，保留方向与连续滑动，不直接瞬移或飞成一条长线。
				s_CombinedCardReflow.SetMaxOffsetPixels(std::max(WorkshopRowHeight, WorkshopHudView.h));
				s_CombinedCardReflow.BeginFrame(ReflowDt, Columns, g_Config.m_QmUiMotionLevel == 0 || AssetsTabSwitchCooldownActive);
			}

			static std::vector<CButtonContainer> s_vWorkshopLocalDeleteButtons;
			s_vWorkshopLocalDeleteButtons.resize(LocalAssetTotalCount);
			static std::vector<CButtonContainer> s_vWorkshopLocalPreviewButtons;
			s_vWorkshopLocalPreviewButtons.resize(LocalAssetTotalCount);

			static char s_aWorkshopPendingDeleteName[IO_MAX_PATH_LENGTH] = "";
			static SQmPopconfirmContext s_WorkshopDeleteConfirmPopup;
			static CUIRect s_WorkshopDeleteConfirmAnchor;
			static size_t s_PendingDownloadAssetIndex = SIZE_MAX;
			static SQmPopconfirmContext s_WorkshopDownloadConfirmPopup;
			static CUIRect s_WorkshopDownloadConfirmAnchor;
			static bool s_WorkshopDeleteAnchorVisible = false;
			static bool s_WorkshopDownloadAnchorVisible = false;
			s_WorkshopDeleteAnchorVisible = false;
			s_WorkshopDownloadAnchorVisible = false;

			bool DeleteLocalRequested = false;
			char aDeleteLocalName[IO_MAX_PATH_LENGTH] = "";
			bool DownloadRequested = false;
			size_t RequestedDownloadAssetIndex = SIZE_MAX;
			bool WorkshopActionTriggered = false;
			CPerfTimer WorkshopCardsTimer;
			int FirstVisibleLocalIndex = -1;
			int FirstVisibleDownloadableIndex = -1;
			int LastVisibleDownloadableIndex = -1;
			const SSettingsSkinListVisibleRange WorkshopVisibleRange = SettingsSkinListVisibleRangeForScroll(
				s_WorkshopAssetsListBox.ScrollOffsetY(), s_WorkshopAssetsListBox.ViewHeight(), WorkshopRowHeight, Columns, (int)CombinedCount, 1);
			CombinedVisibleAdmission.m_FirstCombined = WorkshopVisibleRange.m_FirstItem;
			CombinedVisibleAdmission.m_EndCombined = WorkshopVisibleRange.m_EndItem;
			CombinedVisibleAdmission.m_LocalCount = (int)LocalAssetCount;
			const int PreviousFirstVisibleCombinedIndex = s_AssetsLastFirstVisibleCombinedIndex[s_CurCustomTab];
			const int PreviousLastVisibleCombinedIndex = s_AssetsLastLastVisibleCombinedIndex[s_CurCustomTab];
			const int WorkshopVisibleJumpThreshold = std::max(1, Columns) * 2;
			const bool WorkshopListJumpScrollActive =
				WorkshopVisibleRange.m_FirstItem < WorkshopVisibleRange.m_EndItem && PreviousFirstVisibleCombinedIndex >= 0 &&
				(abs(WorkshopVisibleRange.m_FirstItem - PreviousFirstVisibleCombinedIndex) >= WorkshopVisibleJumpThreshold ||
					abs((WorkshopVisibleRange.m_EndItem - 1) - PreviousLastVisibleCombinedIndex) >= WorkshopVisibleJumpThreshold);
			const int WorkshopThumbStartLimitThisFrame = WorkshopListJumpScrollActive ? MaxWorkshopThumbJumpStartsPerFrame : MaxWorkshopThumbStartsPerFrameAdaptive;
			auto StartWorkshopThumb = [&](SWorkshopHudAsset &Asset, bool HighPriority) {
				if(HighPriority && CombinedVisibleAdmission.m_VisibleStarts >= VisibleThumbStartLimitThisFrame)
					return false;
				const int TargetTextureSize = SettingsAssetPreviewBudgetedTextureSize(
					WORKSHOP_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
					ASSET_PREVIEW_MIN_TEXTURE_SIZE,
					PreviewBudgetBytes,
					TextureMemoryUsageBytes,
					Asset.m_ThumbResidentBytes);
				if(SettingsAssetPreviewResidentTextureSatisfiesRequest(
					   Asset.m_ThumbTexture.IsValid(),
					   Asset.m_ThumbResidentBytes,
					   TargetTextureSize))
					return false;
				if(Asset.m_ThumbQueuedTier == TargetTextureSize && Asset.m_ThumbQueuedEpoch == PreviewEpoch && Asset.m_ThumbQueuedTab == s_CurCustomTab)
					return false;
				if(HighPriority)
					Asset.m_ThumbHighPriority = true;
				if(Asset.m_ThumbImage.m_pData != nullptr)
				{
					Asset.m_ThumbQueuedTier = TargetTextureSize;
					Asset.m_ThumbQueuedEpoch = PreviewEpoch;
					Asset.m_ThumbQueuedTab = s_CurCustomTab;
					QueueWorkshopReadyThumb(WorkshopState, Asset, s_CurCustomTab, Client());
					return false;
				}
				if(Asset.m_pDecodeJob)
				{
					Asset.m_ThumbQueuedTier = TargetTextureSize;
					Asset.m_ThumbQueuedEpoch = PreviewEpoch;
					Asset.m_ThumbQueuedTab = s_CurCustomTab;
					QueueWorkshopDecodeThumb(WorkshopState, Asset, s_CurCustomTab, Client());
					return false;
				}
				if(Asset.m_pThumbTask)
					return false;
				if(!SettingsResourceCanUseHighPriorityBudget(WorkshopThumbStartsThisFrame, WorkshopThumbStartLimitThisFrame, MaxWorkshopThumbHighPriorityStartsPerFrame, HighPriority))
					return false;
				if(!SettingsAssetWorkAllowedWhileWindowInactive(WindowActive, HighPriority))
					return false;

				const bool HasUsableInstalledThumb = WorkshopAssetCanDecodePreviewFromInstall(Asset, s_CurCustomTab);
				const bool HasUsableThumbCache = !Asset.m_ThumbCacheFailed && !Asset.m_ThumbCachePath.empty() && Storage()->FileExists(Asset.m_ThumbCachePath.c_str(), IStorage::TYPE_SAVE);
				if(HasUsableInstalledThumb || HasUsableThumbCache)
				{
					CPerfTimer ThumbStartTimer;
					ESettingsAssetImageAdmission Admission = ESettingsAssetImageAdmission::DEFERRED;
					if(StartBackgroundDecode(WorkshopState, Asset, Storage(), Engine(), TargetTextureSize, s_CurCustomTab, Client(), &Admission))
					{
						Asset.m_ThumbDecodeFromRemote = false;
						Asset.m_ThumbQueuedTier = TargetTextureSize;
						Asset.m_ThumbQueuedEpoch = PreviewEpoch;
						Asset.m_ThumbQueuedTab = s_CurCustomTab;
						++WorkshopThumbStartsThisFrame;
						const ESettingsWorkshopBytesSource BytesSource = HasUsableInstalledThumb ? ESettingsWorkshopBytesSource::LOCAL_INSTALL : ESettingsWorkshopBytesSource::LOCAL_THUMB_CACHE;
						char aExtra[240];
						str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s started=%d source=%s catalog_source=%s bytes_source=%s",
							s_CurCustomTab, Asset.m_Name.c_str(), WorkshopThumbStartsThisFrame, HasUsableInstalledThumb ? "installed" : "cache",
							SettingsWorkshopCatalogSourceName(ESettingsWorkshopCatalogSource::WORKSHOP_CACHE),
							SettingsWorkshopBytesSourceName(BytesSource));
						LogAssetsPerfStageForClient(Client(), "assets_workshop_thumb_start_local", ThumbStartTimer.ElapsedMs(), false, aExtra);
						return true;
					}
					if(Admission == ESettingsAssetImageAdmission::DEFERRED)
					{
						RecoverSettingsAssetCpuPressure(s_CurCustomTab, true);
						return false;
					}
				}

				if(Asset.m_PreviewUrl.empty())
					return false;
				if(Asset.m_ThumbRemoteFailed)
					return false;

				CPerfTimer ThumbStartTimer;
				if(!StartWorkshopRemoteThumbRequest(Asset, s_CurCustomTab, PreviewEpoch, TargetTextureSize, WorkshopThumbStartsThisFrame, Storage(), Http()))
					return false;
				char aExtra[240];
				str_format(aExtra, sizeof(aExtra), "tab=%d asset=%s started=%d source=remote catalog_source=%s bytes_source=%s",
					s_CurCustomTab, Asset.m_Name.c_str(), WorkshopThumbStartsThisFrame,
					SettingsWorkshopCatalogSourceName(ESettingsWorkshopCatalogSource::WORKSHOP_CACHE),
					SettingsWorkshopBytesSourceName(ESettingsWorkshopBytesSource::REMOTE_THUMB_HTTP));
				LogAssetsPerfStageForClient(Client(), "assets_workshop_thumb_start_remote", ThumbStartTimer.ElapsedMs(), false, aExtra);
				return true;
			};
			double WorkshopCardLayoutTextMs = 0.0;
			double WorkshopCardPreviewDrawMs = 0.0;
			double WorkshopCardThumbSchedulingMs = 0.0;
			int EntityBgHeavyPreviewDeferredCount = 0;
			SResourcePreviewTelemetry ResourcePreviewTelemetry;
			ResourcePreviewTelemetry.m_VisibleCount = WorkshopVisibleRange.m_RenderedItems;
			SSettingsAssetsVisiblePreflight VisiblePreflight;
			CSettingsResourcePreviewScheduler PreviewPipelineScheduler;
			PreviewPipelineScheduler.BeginFrame(AssetsPreviewArtifactTokensThisFrame, Columns, AssetsScrollPressure ? 0 : AdaptiveBudget.m_BackgroundTokens, AssetsTextureUploadTokensThisFrame);
			PreviewPipelineScheduler.SetShellOnlyFrame(AssetsShellOnlyFrame);
			SSettingsAssetsCardHydrationScheduler CardHydrationScheduler = BeginAssetsCardHydrationFrame(AssetsShellOnlyFrame, AssetsTabSwitchCooldownActive, WorkshopVisibleRange.m_RenderedItems, AssetsMetadataLayoutTokensThisFrame, AssetsPreviewArtifactTokensThisFrame);
			// 列宽取「稳定让位后」的格子宽，不跟随滚动条让位动画的中间帧：
			// 预取与绘制共用同一预览 key，动画过程不会反复触发解码/上传。
			const float WorkshopCardWidth = std::max(1.0f, StableWorkshopListArea.w / (float)Columns - Margin);
			auto PrepareAssetsVisibleContentBudgeted = [&]() {
				CPerfTimer ThumbSchedulingTimer;
				VisiblePreflight.m_State = EAssetsVisiblePreflightState::PLANNING;
				VisiblePreflight.m_VisibleCount = std::max(0, WorkshopVisibleRange.m_EndItem - WorkshopVisibleRange.m_FirstItem);
				VisiblePreflight.m_HalfVisibleCount = Columns;
				VisiblePreflight.m_GeometryStable = CombinedCount > 0 && Columns > 0 && WorkshopRowHeight > 0.0f;

				if(WorkshopVisibleRange.m_FirstItem < WorkshopVisibleRange.m_EndItem)
				{
					const int FirstLocalListIndex = WorkshopVisibleRange.m_FirstItem;
					const int LastLocalListIndex = std::min(WorkshopVisibleRange.m_EndItem - 1, (int)LocalAssetCount - 1);
					if(FirstLocalListIndex <= LastLocalListIndex)
					{
						for(int LocalListIndex = FirstLocalListIndex; LocalListIndex <= LastLocalListIndex; ++LocalListIndex)
						{
							const size_t LocalAssetIndex = vVisibleLocalAssetIndices[LocalListIndex];
							const SCustomItem *pLocalItem = GetCustomItem(s_CurCustomTab, LocalAssetIndex);
							if(pLocalItem != nullptr && pLocalItem->m_RenderTexture.IsValid())
								++VisiblePreflight.m_ReadyCount;
							else
								++VisiblePreflight.m_NotReadyCount;
							if(pLocalItem != nullptr)
							{
								const bool ShowLocalOnlyBadge = pCategory->m_LocalOnlyBadge && !pCategory->m_WorkshopEnabled;
								const char *pLocalStatusLabel = ResolveLocalAssetStatusLabel(pLocalItem, ShowLocalOnlyBadge);
								const std::string CardKey = BuildLocalAssetCardKey(s_CurCustomTab, pLocalItem->m_aName);
								const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
								if(FindAssetsCardMetadata(CardCacheKey) == nullptr)
									RequestAssetsCardMetadataHydration(CardCacheKey, AssetCardDisplayName(pLocalItem), pLocalItem->m_aAuthor[0] != '\0' ? pLocalItem->m_aAuthor : "--", pLocalStatusLabel, true, false, ShowLocalOnlyBadge, CardHydrationScheduler, PreviewPipelineScheduler, ResourcePreviewTelemetry, true);
							}
							if(!AssetsContentWarmupBlocked && pLocalItem != nullptr && s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
							{
								if(str_comp(pLocalItem->m_aName, "default") == 0)
									continue;
								// 与卡片绘制使用同一列宽，避免预取与绘制 key 不一致。
								const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pLocalItem->m_aName, s_CurCustomTab, false, Graphics()->ScreenHiDPIScale(), WorkshopCardWidth);
								const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey);
								const bool PreviewReady = (pPipelineState != nullptr && pPipelineState->m_Texture.IsValid()) || pLocalItem->m_RenderTexture.IsValid();
								const bool PreviewBusy = pPipelineState != nullptr && (pPipelineState->m_PreviewJobPending || pPipelineState->m_UploadPending);
								if(!PreviewReady && !PreviewBusy && !EntityBgPreviewStartBlocked(PreviewKey, GameClient(), pPipelineState) &&
									PreviewPipelineScheduler.HasPreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE))
								{
									const int ArtifactTextureSize = SettingsAssetPreviewBudgetedTextureSize(
										LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
										ASSET_PREVIEW_MIN_TEXTURE_SIZE,
										PreviewBudgetBytes,
										TextureMemoryUsageBytes,
										pLocalItem->m_PreviewResidentBytes);
									if(StartAssetsEntityBgPreviewArtifactJob(PreviewKey, *static_cast<const SCustomEntityBg *>(pLocalItem), Storage(), ArtifactTextureSize, Engine(), GameClient(), Ui(), ResourcePreviewTelemetry))
									{
										PreviewPipelineScheduler.ConsumePreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE);
										++ResourcePreviewTelemetry.m_PreviewAdmissions;
									}
								}
							}
						}
						const int FirstLocalAsset = (int)vVisibleLocalAssetIndices[FirstLocalListIndex];
						const int LastLocalAsset = (int)vVisibleLocalAssetIndices[LastLocalListIndex];
						pActiveVisiblePreflight = &VisiblePreflight;
						if(!AssetsContentWarmupBlocked)
							SchedulePreviewRange(FirstLocalAsset, LastLocalAsset, Columns);
						pActiveVisiblePreflight = nullptr;
					}
				}

				VisiblePreflight.m_State = EAssetsVisiblePreflightState::WARMING_VISIBLE;
				const int PrefetchEnd = std::min((int)CombinedCount, WorkshopVisibleRange.m_EndItem + (AssetsScrollPressure ? 0 : Columns));
				for(int CombinedIndex = WorkshopVisibleRange.m_FirstItem; CombinedIndex < PrefetchEnd; ++CombinedIndex)
				{
					if(CombinedIndex < (int)LocalAssetCount)
						continue;
					const int DownloadableIndex = CombinedIndex - (int)LocalAssetCount;
					if(DownloadableIndex < 0 || DownloadableIndex >= (int)vVisibleDownloadableAssetIndices.size())
						continue;
					SWorkshopHudAsset &Asset = WorkshopState.m_vAssets[vVisibleDownloadableAssetIndices[DownloadableIndex]];
					const bool Visible = CombinedVisibleAdmission.IsCombinedVisible(CombinedIndex);
					const char *pWorkshopStatusLabel = Localize(Asset.m_Installed ? "Downloaded" : "Network");
					const std::string CardKey = BuildWorkshopAssetCardKey(Asset);
					const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
					if(FindAssetsCardMetadata(CardCacheKey) == nullptr)
						RequestAssetsCardMetadataHydration(CardCacheKey, Asset.m_Name.c_str(), Asset.m_Author.empty() ? "--" : Asset.m_Author.c_str(), pWorkshopStatusLabel, Asset.m_Installed, Asset.m_DownloadFailed, false, CardHydrationScheduler, PreviewPipelineScheduler, ResourcePreviewTelemetry, Visible);
					if(Visible)
					{
						if(Asset.m_ThumbTexture.IsValid())
							++VisiblePreflight.m_ReadyCount;
						else
							++VisiblePreflight.m_NotReadyCount;
					}
					if(StartWorkshopThumb(Asset, Visible))
					{
						CombinedVisibleAdmission.Record(Visible, !Visible);
						++VisiblePreflight.m_ThumbStartsBeforeVisible;
					}
				}
				VisiblePreflight.m_ThumbStartsDuringDraw = VisiblePreviewStartsDuringDraw;
				VisiblePreflight.m_VisibleReady = VisiblePreflight.m_NotReadyCount == 0;
				VisiblePreflight.m_State = VisiblePreflight.m_VisibleReady ? EAssetsVisiblePreflightState::READY_TO_SHOW : EAssetsVisiblePreflightState::WARMING_VISIBLE;
				const double PreflightMs = ThumbSchedulingTimer.ElapsedMs();
				WorkshopCardThumbSchedulingMs += PreflightMs;
				const bool GeometryChanged =
					s_aAssetsLastGeometryColumns[s_CurCustomTab] != 0 &&
					(s_aAssetsLastGeometryColumns[s_CurCustomTab] != Columns ||
						absolute(s_aAssetsLastGeometryRowHeight[s_CurCustomTab] - WorkshopRowHeight) > 0.01f);
				s_aAssetsLastGeometryColumns[s_CurCustomTab] = Columns;
				s_aAssetsLastGeometryRowHeight[s_CurCustomTab] = WorkshopRowHeight;
				char aPreflightExtra[256];
				str_format(aPreflightExtra, sizeof(aPreflightExtra), "stage=assets_visible_preflight status=%d visible_count=%d half_visible_count=%d ready_count=%d not_ready_count=%d visible_ready=%d geometry_stable=%d thumb_starts_before_visible=%d thumb_starts_during_draw=%d",
					(int)VisiblePreflight.m_State, VisiblePreflight.m_VisibleCount, VisiblePreflight.m_HalfVisibleCount, VisiblePreflight.m_ReadyCount, VisiblePreflight.m_NotReadyCount,
					VisiblePreflight.m_VisibleReady ? 1 : 0, VisiblePreflight.m_GeometryStable ? 1 : 0, VisiblePreflight.m_ThumbStartsBeforeVisible, VisiblePreflight.m_ThumbStartsDuringDraw);
				LogAssetsFramePerfStage("assets_visible_preflight", PreflightMs, true, aPreflightExtra);
				char aGeometryExtra[224];
				str_format(aGeometryExtra, sizeof(aGeometryExtra), "stage=assets_card_geometry tab=%d columns=%d row_height=%.2f first=%d end=%d stable=%d geometry_changed=%d",
					s_CurCustomTab, Columns, WorkshopRowHeight, WorkshopVisibleRange.m_FirstItem, WorkshopVisibleRange.m_EndItem, VisiblePreflight.m_GeometryStable ? 1 : 0, GeometryChanged ? 1 : 0);
				LogAssetsFramePerfStage("assets_card_geometry", 0.0, true, aGeometryExtra);
				VisiblePreflight.m_State = EAssetsVisiblePreflightState::VISIBLE;
			};
			PrepareAssetsVisibleContentBudgeted();
			const int AssetsMetadataHydratedThisFrame = DrainAssetsCardMetadataHydrationRequests(AssetsMetadataLayoutTokensThisFrame, ResourcePreviewTelemetry);
			SSettingsResourceMergeBudget ResourcePreviewUploadMergeBudget;
			ResourcePreviewUploadMergeBudget.m_MaxGpuUploads = AssetsShellOnlyFrame ? 0 : std::min(AssetsTextureUploadTokensThisFrame, GameClient()->GpuUploadLimiter()->RemainingUploads());
			SResourcePreviewUploadBudget ResourcePreviewUploadBudget;
			ResourcePreviewUploadBudget.m_MaxUploads = ResourcePreviewUploadMergeBudget.m_MaxGpuUploads;
			ResourcePreviewUploadBudget.m_pMergeBudget = &ResourcePreviewUploadMergeBudget;
			ResourcePreviewUploadBudget.m_pFrameBudget = SettingsFrameBudget();
			ResourcePreviewUploadBudget.m_pGpuUploadLimiter = GameClient()->GpuUploadLimiter();
			if(!AssetsShellOnlyFrame)
				ProcessAssetsResourcePreviewJobs(GameClient(), Ui(), Storage(), Graphics(), ResourcePreviewTelemetry, ResourcePreviewUploadBudget);
			auto CountResourcePreviewPlaceholder = [&]() {
				++ResourcePreviewTelemetry.m_PlaceholderCount;
			};

			s_WorkshopAssetsListBox.SkipItems(WorkshopVisibleRange.m_FirstItem);
			for(size_t ListIndex = WorkshopVisibleRange.m_FirstItem; ListIndex < (size_t)WorkshopVisibleRange.m_EndItem; ++ListIndex)
			{
				if(ListIndex < LocalAssetCount)
				{
					const size_t LocalIndex = vVisibleLocalAssetIndices[ListIndex];
					const SCustomItem *pItem = GetCustomItem(s_CurCustomTab, LocalIndex);
					if(pItem == nullptr)
						continue;

					const bool Selected = IsLocalAssetSelected(pItem->m_aName);

					const CListboxItem Item = s_WorkshopAssetsListBox.DoNextItem(pItem, Selected, AssetCardRadius);
					CUIRect ItemRect = Item.m_Rect;
					ItemRect.Margin(Margin / 2, &ItemRect);
					if(!Item.m_Visible)
						continue;
					const std::string CardKey = BuildLocalAssetCardKey(s_CurCustomTab, pItem->m_aName);
					// 槽位变了就滑过去：新下载的卡片插进来、删除后整列让位。
					const vec2 SlotReflowOffset = s_CombinedCardReflow.Track(CardKey.c_str(), (int)ListIndex, StableWorkshopListArea.w / (float)Columns, WorkshopRowHeight);
					ItemRect.x += SlotReflowOffset.x;
					ItemRect.y += SlotReflowOffset.y;
					auto GaussianBlurSuppression = Item.SuppressGaussianBlur();
					if(FirstVisibleLocalIndex < 0)
						FirstVisibleLocalIndex = (int)LocalIndex;
					CPerfTimer CardLayoutTextTimer;
					const CUIRect CardRect = ItemRect;
					const bool IsEntityBgDirectory = s_CurCustomTab == ASSETS_TAB_ENTITY_BG && static_cast<const SCustomEntityBg *>(pItem)->m_IsDirectory;
					const bool HasDeleteButton = !IsEntityBgDirectory && CanDeleteLocalAssetByTab(Storage(), s_CurCustomTab, pItem->m_aName);
					const bool ShowLocalOnlyBadge = pCategory->m_LocalOnlyBadge && !pCategory->m_WorkshopEnabled;
					const bool ShowAuthorRow = AssetsCardShellShowsAuthorRow(s_CurCustomTab, true, IsEntityBgDirectory);
					const char *pLocalStatusLabel = ResolveLocalAssetStatusLabel(pItem, ShowLocalOnlyBadge);
					SSettingsAssetsCardShell Shell = LayoutAssetsCardShell(CardRect, pLocalStatusLabel, ShowLocalOnlyBadge, ShowAuthorRow);
					RenderAssetsCardShell(Shell);
					const bool CombinedVisible = CombinedVisibleAdmission.IsCombinedVisible((int)ListIndex);
					const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
					const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(pItem->m_aName, s_CurCustomTab, false, Graphics()->ScreenHiDPIScale(), WorkshopCardWidth);
					SResourcePreviewState &ResourcePreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
					SSettingsAssetsCardMetadataCacheEntry *pMetadata = SyncAssetsCardMetadata(CardCacheKey, AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, true, false, ShowLocalOnlyBadge);
					// 文字在「就绪」后淡入：fallback/streamed 两条路径共用同一透明度，避免
					// 水合逐帧到达时整块跳出、路径切换时闪烁（见 ResolveAssetsCardTextFadeScale）。
					SAssetsCardVisualState &CardState = GetAssetsCardVisualState(s_CurCustomTab, CardKey.c_str());
					std::optional<CUiScopedControlAlphaScale> TextFadeScope;
					const bool CardTextWillRender = pMetadata != nullptr || AssetsRenderCardMetadataFallback;
					const float TextFadeScale = ResolveAssetsCardTextFadeScale(CardKey.c_str(), CardTextWillRender);
					if(TextFadeScale < 0.999f)
						TextFadeScope.emplace(Ui(), TextFadeScale);
					if(pMetadata != nullptr)
					{
						// 滚动/壳帧期预热 streamed 文本容器（只排队构建、不绘制），
						// 切回 streamed 渲染时容器已就绪，文本区域不再空帧闪烁。
						if(AssetsContentWarmupBlocked)
						{
							RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, false);
							RenderAssetsCardMetadataFallback(Ui(), Shell, pMetadata->m_Title.c_str(), pMetadata->m_Author.c_str(), pMetadata->m_StatusLabel.c_str(), pMetadata->m_Installed || pMetadata->m_LocalOnly, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
						}
						else
							RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, true);
					}
					else if(AssetsRenderCardMetadataFallback)
						RenderAssetsCardMetadataFallback(Ui(), Shell, AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, true, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
					TextFadeScope.reset();
					WorkshopCardLayoutTextMs += CardLayoutTextTimer.ElapsedMs();

					CPerfTimer CardPreviewDrawTimer;
					SSettingsAssetsCardPreviewState PreviewState;
					PreviewState.m_EntityBgMapPreview = ResourcePreviewState.m_EntityBgMapPreview;
					if(IsEntityBgDirectory)
					{
						const bool IsWorkshopRootFolder = IsEntityBgDirectory &&
										  IsEntityBgWorkshopFolderPath(pItem->m_aName);
						PreviewState.m_DrawFolderIcon = true;
						PreviewState.m_FolderIsParent = IsEntityBgParentFolderPath(pItem->m_aName);
						PreviewState.m_FolderIsWorkshopRoot = IsWorkshopRootFolder;
					}
					else if(s_CurCustomTab == ASSETS_TAB_ENTITIES && gs_SettingsAssetsEntityGamePreview)
					{
						const auto *pEntitiesItem = static_cast<const SCustomEntities *>(pItem);
						for(int m = 0; m < MAP_IMAGE_MOD_TYPE_COUNT && !PreviewState.m_Texture.IsValid(); m++)
							PreviewState.m_Texture = pEntitiesItem->m_aImages[m].m_Texture;
						if(!PreviewState.m_Texture.IsValid())
							PreviewState.m_Texture = pItem->m_RenderTexture;
						if(!PreviewState.m_Texture.IsValid())
						{
							for(const auto &Asset : WorkshopState.m_vAssets)
							{
								if(Asset.m_Name == pItem->m_aName && Asset.m_ThumbTexture.IsValid())
								{
									PreviewState.m_Texture = Asset.m_ThumbTexture;
									break;
								}
							}
						}
						PreviewState.m_DrawEntityTileArtifact = PreviewState.m_Texture.IsValid();
					}
					else
					{
						PreviewState.m_Texture = pItem->m_RenderTexture;
						if(!PreviewState.m_Texture.IsValid())
						{
							for(const auto &Asset : WorkshopState.m_vAssets)
							{
								if(Asset.m_LocalName == pItem->m_aName && Asset.m_ThumbTexture.IsValid())
								{
									PreviewState.m_Texture = Asset.m_ThumbTexture;
									break;
								}
							}
						}
						const bool DeferEntityBgHeavyPreview = s_CurCustomTab == ASSETS_TAB_ENTITY_BG && AssetsTabSwitchCooldownActive;
						PreviewState.m_EntityBgHeavyPreviewDeferred = DeferEntityBgHeavyPreview && !PreviewState.m_Texture.IsValid();
						if(PreviewState.m_EntityBgHeavyPreviewDeferred)
							++EntityBgHeavyPreviewDeferredCount;
						PreviewState.m_Loading = !PreviewState.m_Texture.IsValid();
					}
					if(!PreviewState.m_Texture.IsValid() && !PreviewState.m_DrawFolderIcon)
					{
						const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey);
						if(pPipelineState != nullptr && pPipelineState->m_Texture.IsValid())
							PreviewState.m_Texture = pPipelineState->m_Texture;
					}
					const ESettingsResourcePreviewDrawResult PipelineDrawResult = SettingsResourcePreviewDrawResult(ResourcePreviewState);
					const bool PreviewReady = PipelineDrawResult == ESettingsResourcePreviewDrawResult::READY_TEXTURE || PreviewState.m_Texture.IsValid();
					ResourcePreviewState.m_TextureReady = PreviewReady;
					if(PreviewReady)
					{
						++ResourcePreviewTelemetry.m_ReadyTextureCount;
					}
					else if(!PreviewState.m_DrawFolderIcon)
					{
						CountResourcePreviewPlaceholder();
					}
					// 组合列表同样用真实格子宽度兜底，覆盖最后一行均分宽度
					// 与预取宽度不一致的情况。
					if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && !PreviewReady && !IsEntityBgDirectory &&
						str_comp(pItem->m_aName, "default") != 0 &&
						!ResourcePreviewState.m_PreviewJobPending && !ResourcePreviewState.m_UploadPending && !ResourcePreviewState.m_Failed &&
						!EntityBgPreviewStartBlocked(PreviewKey, GameClient(), &ResourcePreviewState) &&
						PreviewPipelineScheduler.HasPreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE))
					{
						const int ArtifactTextureSize = SettingsAssetPreviewBudgetedTextureSize(
							LOCAL_ASSET_PREVIEW_MAX_TEXTURE_SIZE,
							ASSET_PREVIEW_MIN_TEXTURE_SIZE,
							PreviewBudgetBytes,
							TextureMemoryUsageBytes,
							pItem->m_PreviewResidentBytes);
						if(StartAssetsEntityBgPreviewArtifactJob(PreviewKey, *static_cast<const SCustomEntityBg *>(pItem), Storage(), ArtifactTextureSize, Engine(), GameClient(), Ui(), ResourcePreviewTelemetry))
						{
							PreviewPipelineScheduler.ConsumePreviewJobBudget(ESettingsResourcePreviewPriority::VISIBLE);
							++ResourcePreviewTelemetry.m_PreviewAdmissions;
						}
					}
					const bool IsEntityBgDefault = s_CurCustomTab == ASSETS_TAB_ENTITY_BG && str_comp(pItem->m_aName, "default") == 0;
					if(IsEntityBgDefault)
					{
						RenderEntityBgDefaultPreview(Shell.m_TextureRect);
					}
					else
					{
						RenderAssetsCardPreview(Shell, PreviewState, true, CardHydrationScheduler.CanRenderPreview(CombinedVisible, PreviewReady, PreviewState.m_EntityBgHeavyPreviewDeferred), CardKey.c_str());
						if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && !PreviewReady && !PreviewState.m_DrawFolderIcon)
						{
							if(IsEntityBgVideoAsset(pItem->m_aName))
								RenderEntityBgVideoFallback(Shell.m_TextureRect);
							else
							{
								// 同本地列表：地图条目不使用图片解码失败状态判断预览失败。
								const bool FallbackFailed = ResourcePreviewState.m_Failed;
								RenderEntityBgFallback(Shell.m_TextureRect, PreviewState.m_EntityBgMapPreview, FallbackFailed);
							}
						}
					}
					WorkshopCardPreviewDrawMs += CardPreviewDrawTimer.ElapsedMs();

					const bool HasPreviewButton = PreviewReady && PreviewState.m_Texture.IsValid() && !IsEntityBgDirectory && !IsEntityBgDefault;
					const bool CardHovered = AssetsCardHovered(pItem, HasPreviewButton ? &s_vWorkshopLocalPreviewButtons[LocalIndex] : nullptr, HasDeleteButton ? &s_vWorkshopLocalDeleteButtons[LocalIndex] : nullptr);
					const SAssetsCardActionLayout ActionLayout = LayoutAssetsCardActions(CardState, Shell.m_TextureRect, CardHovered, HasPreviewButton, HasDeleteButton);
					if(HasDeleteButton)
					{
						if(s_aWorkshopPendingDeleteName[0] != '\0' && str_comp(pItem->m_aName, s_aWorkshopPendingDeleteName) == 0)
						{
							s_WorkshopDeleteConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
							s_WorkshopDeleteAnchorVisible = true;
						}
						if(DrawAssetsCardHoverAction(&s_vWorkshopLocalDeleteButtons[LocalIndex], ActionLayout.m_PrimaryRect, ActionLayout.m_PrimaryPresence, EQmIcon::TRASH, FONT_ICON_TRASH, Localize("Delete"), true))
						{
							DeleteLocalRequested = true;
							str_copy(aDeleteLocalName, pItem->m_aName, sizeof(aDeleteLocalName));
							s_WorkshopDeleteConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
						}
					}
					if(HasPreviewButton && DrawAssetsCardHoverAction(&s_vWorkshopLocalPreviewButtons[LocalIndex], ActionLayout.m_PreviewRect, ActionLayout.m_PreviewPresence, EQmIcon::SEARCH, AssetCardPreviewFallbackIcon, Localize("Preview"), true))
					{
						const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(true, PreviewState.m_EntityBgMapPreview);
						OpenAssetsPreviewOverlay(ActionLayout.m_PreviewAnchorRect, PreviewState.m_Texture, PreviewContentWidth, PreviewContentHeight,
							AssetCardDisplayName(pItem), pItem->m_aAuthor[0] != '\0' ? pItem->m_aAuthor : "--", pLocalStatusLabel, PreviewState.m_DrawEntityTileArtifact);
					}
				}
				else
				{
					const size_t DownloadableIndex = ListIndex - LocalAssetCount;
					const size_t AssetIndex = vVisibleDownloadableAssetIndices[DownloadableIndex];
					SWorkshopHudAsset &Asset = WorkshopState.m_vAssets[AssetIndex];

					const CListboxItem Item = s_WorkshopAssetsListBox.DoNextItem(&Asset, false, AssetCardRadius);
					CUIRect ItemRect = Item.m_Rect;
					ItemRect.Margin(Margin / 2, &ItemRect);
					if(!Item.m_Visible)
						continue;
					const std::string CardKey = BuildWorkshopAssetCardKey(Asset);
					// 商店卡片同样按槽位让位：本地列表多一张，整排往下滑一格。
					const vec2 SlotReflowOffset = s_CombinedCardReflow.Track(CardKey.c_str(), (int)ListIndex, StableWorkshopListArea.w / (float)Columns, WorkshopRowHeight);
					ItemRect.x += SlotReflowOffset.x;
					ItemRect.y += SlotReflowOffset.y;
					auto GaussianBlurSuppression = Item.SuppressGaussianBlur();

					const int VisibleDownloadableIndex = static_cast<int>(DownloadableIndex);
					if(FirstVisibleDownloadableIndex < 0)
						FirstVisibleDownloadableIndex = VisibleDownloadableIndex;
					LastVisibleDownloadableIndex = VisibleDownloadableIndex;
					const bool CombinedVisible = CombinedVisibleAdmission.IsCombinedVisible((int)ListIndex);

					CPerfTimer CardLayoutTextTimer;
					const CUIRect CardRect = ItemRect;
					const bool Downloading = Asset.m_pDownloadTask && !Asset.m_pDownloadTask->Done();
					const bool ShowAuthorRow = AssetsCardShellShowsAuthorRow(s_CurCustomTab, true, false);
					const char *pWorkshopStatusLabel = Localize(Asset.m_Installed ? "Downloaded" : "Network");
					SSettingsAssetsCardShell Shell = LayoutAssetsCardShell(CardRect, pWorkshopStatusLabel, false, ShowAuthorRow);
					RenderAssetsCardShell(Shell);
					const SSettingsAssetsCardCacheKey CardCacheKey = BuildAssetsCardCacheKey(CardKey.c_str(), s_CurCustomTab, Graphics()->ScreenHiDPIScale());
					const SResourcePreviewKey PreviewKey = BuildAssetsResourcePreviewKey(Asset.m_Id.empty() ? Asset.m_Name.c_str() : Asset.m_Id.c_str(), s_CurCustomTab, true, Graphics()->ScreenHiDPIScale(), WorkshopCardWidth);
					SResourcePreviewState &ResourcePreviewState = gs_SettingsAssetsResourcePreviewCache.GetOrCreate(PreviewKey);
					SSettingsAssetsCardMetadataCacheEntry *pMetadata = SyncAssetsCardMetadata(CardCacheKey, Asset.m_Name.c_str(), Asset.m_Author.empty() ? "--" : Asset.m_Author.c_str(), pWorkshopStatusLabel, Asset.m_Installed, Asset.m_DownloadFailed, false);
					// 文字在「就绪」后淡入：fallback/streamed 两条路径共用同一透明度，避免
					// 水合逐帧到达时整块跳出、路径切换时闪烁（见 ResolveAssetsCardTextFadeScale）。
					SAssetsCardVisualState &CardState = GetAssetsCardVisualState(s_CurCustomTab, CardKey.c_str());
					const bool PendingPromotion = CardState.m_PendingLocalPromotion && Asset.m_Installed;
					std::optional<CUiScopedControlAlphaScale> TextFadeScope;
					const bool CardTextWillRender = pMetadata != nullptr || AssetsRenderCardMetadataFallback;
					const float TextFadeScale = ResolveAssetsCardTextFadeScale(CardKey.c_str(), CardTextWillRender);
					if(TextFadeScale < 0.999f)
						TextFadeScope.emplace(Ui(), TextFadeScale);
					if(pMetadata != nullptr)
					{
						// 滚动/壳帧期预热 streamed 文本容器（只排队构建、不绘制），
						// 切回 streamed 渲染时容器已就绪，文本区域不再空帧闪烁。
						if(AssetsContentWarmupBlocked)
						{
							RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, false);
							RenderAssetsCardMetadataFallback(Ui(), Shell, pMetadata->m_Title.c_str(), pMetadata->m_Author.c_str(), pMetadata->m_StatusLabel.c_str(), pMetadata->m_Installed || pMetadata->m_LocalOnly, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
						}
						else
							RenderAssetsCardMetadataCached(Shell, pMetadata, CardState, CardKey.c_str(), RenderAssetsCardMetadata, true);
					}
					else if(AssetsRenderCardMetadataFallback)
						RenderAssetsCardMetadataFallback(Ui(), Shell, Asset.m_Name.c_str(), Asset.m_Author.empty() ? "--" : Asset.m_Author.c_str(), pWorkshopStatusLabel, Asset.m_Installed, ShowAuthorRow, ContentMetrics.m_HeadlineSize, ContentMetrics.m_SmallSize, ContentMetrics.m_SmallSize);
					TextFadeScope.reset();
					WorkshopCardLayoutTextMs += CardLayoutTextTimer.ElapsedMs();

					CPerfTimer CardPreviewDrawTimer;
					SSettingsAssetsCardPreviewState PreviewState;
					PreviewState.m_Texture = Asset.m_ThumbTexture;
					if(!PreviewState.m_Texture.IsValid())
					{
						const SResourcePreviewState *pPipelineState = gs_SettingsAssetsResourcePreviewCache.Find(PreviewKey);
						if(pPipelineState != nullptr && pPipelineState->m_Texture.IsValid())
							PreviewState.m_Texture = pPipelineState->m_Texture;
					}
					PreviewState.m_Loading = !Asset.m_ThumbTexture.IsValid();
					const ESettingsResourcePreviewDrawResult PipelineDrawResult = SettingsResourcePreviewDrawResult(ResourcePreviewState);
					const bool PreviewReady = PipelineDrawResult == ESettingsResourcePreviewDrawResult::READY_TEXTURE || PreviewState.m_Texture.IsValid();
					ResourcePreviewState.m_TextureReady = PreviewReady;
					if(PreviewReady)
					{
						++ResourcePreviewTelemetry.m_ReadyTextureCount;
					}
					else
					{
						CountResourcePreviewPlaceholder();
					}
					PreviewState.m_DrawEntityTileArtifact = s_CurCustomTab == ASSETS_TAB_ENTITIES && gs_SettingsAssetsEntityGamePreview && PreviewState.m_Texture.IsValid();
					RenderAssetsCardPreview(Shell, PreviewState, true, CardHydrationScheduler.CanRenderPreview(CombinedVisible, PreviewReady), CardKey.c_str());
					WorkshopCardPreviewDrawMs += CardPreviewDrawTimer.ElapsedMs();

					const bool HasPreviewButton = PreviewReady && PreviewState.m_Texture.IsValid();
					const bool CardHovered = AssetsCardHovered(&Asset, HasPreviewButton ? &vWorkshopPreviewButtons[AssetIndex] : nullptr, &vWorkshopActionButtons[AssetIndex]);
					const SAssetsCardActionLayout ActionLayout = LayoutAssetsCardActions(CardState, Shell.m_TextureRect, CardHovered, HasPreviewButton, true);
					if(HasPreviewButton && DrawAssetsCardHoverAction(&vWorkshopPreviewButtons[AssetIndex], ActionLayout.m_PreviewRect, ActionLayout.m_PreviewPresence, EQmIcon::SEARCH, AssetCardPreviewFallbackIcon, Localize("Preview"), true))
					{
						const auto [PreviewContentWidth, PreviewContentHeight] = ComputeAssetPreviewContentSize(true, PreviewState.m_EntityBgMapPreview);
						OpenAssetsPreviewOverlay(ActionLayout.m_PreviewAnchorRect, PreviewState.m_Texture, PreviewContentWidth, PreviewContentHeight,
							Asset.m_Name.c_str(), Asset.m_Author.empty() ? "--" : Asset.m_Author.c_str(), pWorkshopStatusLabel, PreviewState.m_DrawEntityTileArtifact);
					}
					if(s_PendingDownloadAssetIndex == AssetIndex)
					{
						s_WorkshopDownloadConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
						s_WorkshopDownloadAnchorVisible = true;
					}

					const EQmIcon ActionIconEnum = Downloading ? EQmIcon::ARROW_ROTATE_RIGHT : EQmIcon::DOWNLOAD_SIMPLE;
					const char *pActionIcon = Downloading ? FONT_ICON_ARROW_ROTATE_RIGHT : FONT_ICON_DOWNLOAD_SIMPLE;
					if(DrawAssetsCardHoverAction(&vWorkshopActionButtons[AssetIndex], ActionLayout.m_PrimaryRect, ActionLayout.m_PrimaryPresence, ActionIconEnum, pActionIcon,
						   Downloading ? Localize("Downloading…") : Localize("Download"), !Downloading && !Asset.m_Installed && !PendingPromotion))
					{
						DownloadRequested = true;
						RequestedDownloadAssetIndex = AssetIndex;
						// 确认气泡贴在下载按钮下方，归属感来自锚点而不是屏幕中央。
						s_WorkshopDownloadConfirmAnchor = ActionLayout.m_PrimaryAnchorRect;
						WorkshopActionTriggered = true;
					}
				}
			}
			s_WorkshopAssetsListBox.SkipItems((int)CombinedCount - WorkshopVisibleRange.m_EndItem);
			char aExtra[768];
			str_format(aExtra, sizeof(aExtra), "tab=%d combined=%d local_total=%d remote_total=%d rendered=%d thumb_starts=%d visible_first=1 visible_starts=%d prefetch_starts=%d background_starts=%d visible_ready=%d geometry_stable=%d thumb_starts_before_visible=%d thumb_starts_during_draw=%d tab_switch_first_frame=%d tab_switch_cooldown_frames=%d tab_switch_shell_only=%d visible_thumb_start_limit=%d entity_bg_preview_deferred=%d entity_bg_preview_deferred_count=%d layout_text_ms=%.3f preview_draw_ms=%.3f thumb_scheduling_ms=%.3f preview_jobs_started=%d preview_jobs_done=%d preview_uploads=%d preview_admissions=%d preview_artifact_ms=%.3f metadata_hydrate_ms=%.3f metadata_hydrated=%d placeholder_count=%d ready_texture_count=%d visible_ready_ratio=%.3f",
				s_CurCustomTab, (int)CombinedCount, (int)LocalAssetCount, (int)vVisibleDownloadableAssetIndices.size(), WorkshopVisibleRange.m_RenderedItems, WorkshopThumbStartsThisFrame,
				CombinedVisibleAdmission.m_VisibleStarts, CombinedVisibleAdmission.m_PrefetchStarts, CombinedVisibleAdmission.m_BackgroundStarts,
				VisiblePreflight.m_VisibleReady ? 1 : 0, VisiblePreflight.m_GeometryStable ? 1 : 0, VisiblePreflight.m_ThumbStartsBeforeVisible, VisiblePreflight.m_ThumbStartsDuringDraw,
				AssetsTabSwitchFirstFrame ? 1 : 0, s_AssetsTabSwitchCooldownFrames, CardHydrationScheduler.m_TabSwitchShellOnlyFrame ? 1 : 0, VisibleThumbStartLimitThisFrame,
				s_CurCustomTab == ASSETS_TAB_ENTITY_BG && AssetsTabSwitchCooldownActive ? 1 : 0, EntityBgHeavyPreviewDeferredCount, WorkshopCardLayoutTextMs, WorkshopCardPreviewDrawMs, WorkshopCardThumbSchedulingMs,
				ResourcePreviewTelemetry.m_PreviewJobsStarted, ResourcePreviewTelemetry.m_PreviewJobsDone, ResourcePreviewTelemetry.m_PreviewUploads, ResourcePreviewTelemetry.m_PreviewAdmissions, ResourcePreviewTelemetry.m_PreviewArtifactMs, ResourcePreviewTelemetry.m_MetadataHydrateMs,
				AssetsMetadataHydratedThisFrame, ResourcePreviewTelemetry.m_PlaceholderCount, ResourcePreviewTelemetry.m_ReadyTextureCount, SettingsResourcePreviewVisibleReadyRatio(ResourcePreviewTelemetry.m_ReadyTextureCount, ResourcePreviewTelemetry.m_VisibleCount));
			LogAssetsFramePerfStage("assets_preview_draw_workshop_cards", WorkshopCardsTimer.ElapsedMs(), false, aExtra);
			LogAssetsFramePerfStage("assets_preview_draw_workshop_cards_layout_text", WorkshopCardLayoutTextMs, false, aExtra);
			LogAssetsFramePerfStage("assets_preview_draw_workshop_cards_preview_draw", WorkshopCardPreviewDrawMs, false, aExtra);
			LogAssetsFramePerfStage("assets_preview_draw_workshop_cards_thumb_scheduling", WorkshopCardThumbSchedulingMs, false, aExtra);
			SSettingsUiBudgetFrame UiBudget;
			UiBudget.m_LayoutMs = WorkshopCardsTimer.ElapsedMs();
			UiBudget.m_TextMs = WorkshopCardLayoutTextMs;
			UiBudget.m_TextNew = 0;
			UiBudget.m_TextReused = 0;
			UiBudget.m_DrawCalls = WorkshopVisibleRange.m_RenderedItems;
			UiBudget.m_Vertices = WorkshopVisibleRange.m_RenderedItems * 4;
			UiBudget.m_Indices = WorkshopVisibleRange.m_RenderedItems * 6;
			UiBudget.m_HeapAllocs = 0;
			UiBudget.m_VisibleWidgets = WorkshopVisibleRange.m_RenderedItems;
			UiBudget.m_Tab = s_CurCustomTab;
			UiBudget.m_Subtab = 0;
			LogSettingsUiBudget("settings:assets", UiBudget);
			char aWorkshopListFrameExtra[192];
			str_format(aWorkshopListFrameExtra, sizeof(aWorkshopListFrameExtra), "tab=%d items_total=%d items_rendered=%d items_skipped=%d rows_total=%d rows_visible=%d first=%d end=%d",
				s_CurCustomTab, WorkshopVisibleRange.m_TotalItems, WorkshopVisibleRange.m_RenderedItems, WorkshopVisibleRange.m_SkippedItems,
				WorkshopVisibleRange.m_TotalRows, WorkshopVisibleRange.m_VisibleRows, WorkshopVisibleRange.m_FirstItem, WorkshopVisibleRange.m_EndItem);
			LogAssetsFramePerfStage("assets_workshop_list_frame", 0.0, true, aWorkshopListFrameExtra);
			const int NewCombinedSelected = s_WorkshopAssetsListBox.DoEnd();
			const bool WorkshopListScrollActive = QmMenuUiScrollPerfActive(s_WorkshopAssetsListBox.WheelConsumedThisFrame(), s_WorkshopAssetsListBox.ScrollbarActive(), s_WorkshopAssetsListBox.ScrollbarAnimating());
			if(WorkshopListScrollActive)
			{
				StartSettingsPerfScrollWindow("assets_grid_scroll", SettingsPerfContextName(), "settings:assets", "none");
				SQmMenuUiFramePerf MenuUiPerf;
				MenuUiPerf.m_pPage = "settings:assets";
				MenuUiPerf.m_pOperation = "assets_grid_scroll";
				MenuUiPerf.m_ItemsTotal = WorkshopVisibleRange.m_TotalItems;
				MenuUiPerf.m_ItemsVisible = WorkshopVisibleRange.m_RenderedItems;
				MenuUiPerf.m_ItemsProcessed = WorkshopVisibleRange.m_RenderedItems;
				MenuUiPerf.m_ItemsSkipped = WorkshopVisibleRange.m_SkippedItems;
				MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? (float)std::chrono::duration<double, std::milli>(time_get_nanoseconds() - AssetsUiBudgetStartTime).count() : -1.0f;
				MenuUiPerf.m_CacheHits = gs_SettingsAssetsCardMetadataCacheHits;
				MenuUiPerf.m_CacheMisses = gs_SettingsAssetsCardMetadataCacheMisses;
				MenuUiPerf.m_CacheEvictions = gs_SettingsAssetsCardMetadataCacheEvictions;
				QmLogMenuUiFramePerf(MenuUiPerf, Client());
			}
			RefreshAssetsScrollUploadCooldownForOffset(WorkshopListScrollActive, s_WorkshopAssetsListBox.ScrollOffsetY(), s_aAssetsLastWorkshopScrollOffsetY[s_CurCustomTab], WorkshopRowHeight, WorkshopListJumpScrollActive);
			RefreshWorkshopAssetsUploadBudget();
			s_AssetsLastFirstVisibleCombinedIndex[s_CurCustomTab] = WorkshopVisibleRange.m_FirstItem < WorkshopVisibleRange.m_EndItem ? WorkshopVisibleRange.m_FirstItem : -1;
			s_AssetsLastLastVisibleCombinedIndex[s_CurCustomTab] = WorkshopVisibleRange.m_FirstItem < WorkshopVisibleRange.m_EndItem ? WorkshopVisibleRange.m_EndItem - 1 : -1;
			s_AssetsLastFirstVisibleDownloadableIndex[s_CurCustomTab] = FirstVisibleDownloadableIndex;
			s_AssetsLastLastVisibleDownloadableIndex[s_CurCustomTab] = LastVisibleDownloadableIndex;
			m_SettingsScrollActive = m_SettingsScrollActive || WorkshopListScrollActive;
			s_AssetsScrollActiveLastFrame = WorkshopListScrollActive;
			const SSettingsResourceFrameContext WorkshopUploadFrameContext = SettingsBuildFrameContext(
				s_AssetsScrollCooldownFrames > 0, WorkshopListScrollActive, WorkshopListJumpScrollActive, s_AssetsPostScrollRecoveryFrames);
			RemainingHeavyResourceBatches = SettingsResourceClampSharedHeavyBudget(
				RemainingHeavyResourceBatches, WorkshopUploadFrameContext, 4, 1);
			FinalizeReadyPreviewDecodes(WorkshopUploadFrameContext);
			DrainReadyPreviewUploadsAfterList(WorkshopUploadFrameContext);
			FinalizeWorkshopReadyThumbs(WorkshopUploadFrameContext);
			DrainWorkshopReadyThumbUploads(WorkshopUploadFrameContext);
			if(DeleteLocalRequested)
			{
				str_copy(s_aWorkshopPendingDeleteName, aDeleteLocalName, sizeof(s_aWorkshopPendingDeleteName));
				s_WorkshopDeleteConfirmPopup.Reset();
				s_WorkshopDeleteConfirmPopup.DefaultButtons();
				str_format(s_WorkshopDeleteConfirmPopup.m_aMessage, sizeof(s_WorkshopDeleteConfirmPopup.m_aMessage), Localize("Delete \"%s\"?"), s_aWorkshopPendingDeleteName);
				s_WorkshopDeleteConfirmPopup.m_ToneDanger = true;
				s_WorkshopDeleteAnchorVisible = true;
			}
			if(DownloadRequested && RequestedDownloadAssetIndex < WorkshopState.m_vAssets.size())
			{
				s_PendingDownloadAssetIndex = RequestedDownloadAssetIndex;
				s_WorkshopDownloadConfirmPopup.Reset();
				s_WorkshopDownloadConfirmPopup.DefaultButtons();
				str_format(s_WorkshopDownloadConfirmPopup.m_aMessage, sizeof(s_WorkshopDownloadConfirmPopup.m_aMessage), Localize("Download \"%s\"?"), WorkshopState.m_vAssets[RequestedDownloadAssetIndex].m_Name.c_str());
				s_WorkshopDownloadAnchorVisible = true;
			}

			// 与本地删除同规则：跟着按钮走，目标滚出视口就关闭并取消。
			if(s_aWorkshopPendingDeleteName[0] != '\0' && !s_WorkshopDeleteConfirmPopup.m_Confirmed && !s_WorkshopDeleteConfirmPopup.m_Canceled)
			{
				if(s_WorkshopDeleteAnchorVisible)
					QmShowPopconfirm(Ui(), &s_WorkshopDeleteConfirmPopup, s_WorkshopDeleteConfirmAnchor, &s_WorkshopAssetsListBox.ClipRect());
				else if(Ui()->IsPopupVisible(&s_WorkshopDeleteConfirmPopup))
					Ui()->ClosePopupMenu(&s_WorkshopDeleteConfirmPopup);
			}
			if(s_PendingDownloadAssetIndex != SIZE_MAX && !s_WorkshopDownloadConfirmPopup.m_Confirmed && !s_WorkshopDownloadConfirmPopup.m_Canceled)
			{
				if(s_WorkshopDownloadAnchorVisible)
					QmShowPopconfirm(Ui(), &s_WorkshopDownloadConfirmPopup, s_WorkshopDownloadConfirmAnchor, &s_WorkshopAssetsListBox.ClipRect());
				else if(Ui()->IsPopupVisible(&s_WorkshopDownloadConfirmPopup))
					Ui()->ClosePopupMenu(&s_WorkshopDownloadConfirmPopup);
			}

			if(s_WorkshopDeleteConfirmPopup.m_Confirmed)
			{
				SWorkshopHudAsset *pWorkshopAsset = FindWorkshopAssetByLocalName(&WorkshopState, s_aWorkshopPendingDeleteName);
				if(DeleteLocalAssetByTab(Storage(), s_CurCustomTab, s_aWorkshopPendingDeleteName, pWorkshopAsset != nullptr ? pWorkshopAsset->m_InstallPath.c_str() : nullptr))
				{
					InvalidateAssetsResourcePreviewScope(s_CurCustomTab, Graphics(), false, s_aWorkshopPendingDeleteName, false);
					CancelLocalAssetPreview(s_CurCustomTab, s_aWorkshopPendingDeleteName);
					// 删除后旧本地卡片立即退出，同身份商店卡片（m_Installed=false 后由
					// 商店区接替）从旧槽位滑回去；图文出场时间戳不重置，不再闪字。
					// 两种身份都清掉挂起晋升，否则商店卡片会卡在「已下载」且下载按钮禁用。
					auto MarkDeletedCardState = [&](const std::string &CardKey) {
						SAssetsCardVisualState &DeletedState = GetAssetsCardVisualState(s_CurCustomTab, CardKey.c_str());
						DeletedState.m_PendingLocalRemoval = true;
						DeletedState.m_PendingLocalPromotion = false;
						DeletedState.m_PendingLocalName = s_aWorkshopPendingDeleteName;
					};
					MarkDeletedCardState(BuildLocalAssetCardKey(s_CurCustomTab, s_aWorkshopPendingDeleteName));
					MarkDeletedCardState(std::string("l:") + s_aWorkshopPendingDeleteName);
					if(pWorkshopAsset != nullptr)
					{
						MarkDeletedCardState(BuildWorkshopAssetCardKey(*pWorkshopAsset));
						pWorkshopAsset->m_Installed = false;
						pWorkshopAsset->m_DownloadFailed = false;
						pWorkshopAsset->m_pDownloadTask.reset();
					}
					char aToastText[IO_MAX_PATH_LENGTH + 64];
					str_format(aToastText, sizeof(aToastText), Localize("Deleted \"%s\""), s_aWorkshopPendingDeleteName);
					qm_ui::Toast(EQmToastKind::SUCCESS, aToastText);
					if(IsLocalAssetSelected(s_aWorkshopPendingDeleteName))
						ApplyLocalAssetSelection("default");
					for(SWorkshopHudAsset &Asset : WorkshopState.m_vAssets)
					{
						if(str_comp(Asset.m_LocalName.c_str(), s_aWorkshopPendingDeleteName) == 0)
						{
							Asset.m_Installed = false;
							Asset.m_DownloadFailed = false;
							Asset.m_pDownloadTask.reset();
							break;
						}
					}
					if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
					{
						const auto EntryIt = std::find(m_vEntityBgSourceNames.begin(), m_vEntityBgSourceNames.end(), std::string(s_aWorkshopPendingDeleteName));
						if(EntryIt != m_vEntityBgSourceNames.end())
							m_vEntityBgSourceNames.erase(EntryIt);
						const auto SourceIt = m_vEntityBgSourceKinds.find(s_aWorkshopPendingDeleteName);
						if(SourceIt != m_vEntityBgSourceKinds.end() && SourceIt->second == EEntityBgHierarchyEntrySource::WORKSHOP)
							m_vEntityBgSourceKinds.erase(SourceIt);
						QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);
					}
					else
					{
						QueueLocalListRefresh(s_CurCustomTab, 1);
					}
				}
				else
				{
					char aToastText[IO_MAX_PATH_LENGTH + 64];
					str_format(aToastText, sizeof(aToastText), Localize("Could not delete \"%s\""), s_aWorkshopPendingDeleteName);
					qm_ui::Toast(EQmToastKind::FAILED, aToastText);
					dbg_msg("assets", "failed to delete local asset '%s' in tab %d", s_aWorkshopPendingDeleteName, s_CurCustomTab);
				}
				s_WorkshopDeleteConfirmPopup.Reset();
				s_aWorkshopPendingDeleteName[0] = '\0';
			}
			else if(s_WorkshopDeleteConfirmPopup.m_Canceled)
			{
				s_WorkshopDeleteConfirmPopup.Reset();
				s_aWorkshopPendingDeleteName[0] = '\0';
			}

			if(s_WorkshopDownloadConfirmPopup.m_Confirmed && s_PendingDownloadAssetIndex < WorkshopState.m_vAssets.size())
			{
				SWorkshopHudAsset &Asset = WorkshopState.m_vAssets[s_PendingDownloadAssetIndex];
				Storage()->CreateFolder("assets", IStorage::TYPE_SAVE);
				Storage()->CreateFolder(pInstallFolder, IStorage::TYPE_SAVE);

				auto pDownloadTask = HttpGetFile(Asset.m_DownloadUrl.c_str(), Storage(), Asset.m_InstallPath.c_str(), IStorage::TYPE_SAVE);
				pDownloadTask->Timeout(CTimeout{10000, 30000, 100, 10});
				pDownloadTask->LogProgress(HTTPLOG::FAILURE);
				pDownloadTask->FailOnErrorStatus(false);
				pDownloadTask->SkipByFileTime(false);
				pDownloadTask->ValidateBeforeOverwrite(true);
				Asset.m_pDownloadTask = std::move(pDownloadTask);
				Asset.m_DownloadFailed = false;
				Http()->Run(Asset.m_pDownloadTask);
				WorkshopActionTriggered = true;
				s_WorkshopDownloadConfirmPopup.Reset();
				s_PendingDownloadAssetIndex = SIZE_MAX;
			}
			else if(s_WorkshopDownloadConfirmPopup.m_Canceled)
			{
				s_WorkshopDownloadConfirmPopup.Reset();
				s_PendingDownloadAssetIndex = SIZE_MAX;
			}

			if(!DeleteLocalRequested && !s_WorkshopDeleteConfirmPopup.m_Confirmed && !s_WorkshopDeleteConfirmPopup.m_Canceled && !s_WorkshopDownloadConfirmPopup.m_Confirmed && !s_WorkshopDownloadConfirmPopup.m_Canceled && !WorkshopActionTriggered && s_WorkshopAssetsListBox.WasItemSelected() && NewCombinedSelected >= 0 && NewCombinedSelected != OldCombinedSelected && static_cast<size_t>(NewCombinedSelected) < LocalAssetCount)
			{
				const size_t LocalIndex = vVisibleLocalAssetIndices[static_cast<size_t>(NewCombinedSelected)];
				const SCustomItem *pNewItem = GetCustomItem(s_CurCustomTab, LocalIndex);
				if(pNewItem && pNewItem->m_aName[0] != '\0')
				{
					if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG && static_cast<const SCustomEntityBg *>(pNewItem)->m_IsDirectory)
					{
						if(IsEntityBgParentFolderPath(pNewItem->m_aName))
						{
							char aParentFolder[IO_MAX_PATH_LENGTH];
							BuildEntityBgParentFolder(m_aEntityBgCurrentFolder, aParentFolder, sizeof(aParentFolder));
							str_copy(m_aEntityBgCurrentFolder, aParentFolder, sizeof(m_aEntityBgCurrentFolder));
						}
						else
						{
							str_copy(m_aEntityBgCurrentFolder, pNewItem->m_aName, sizeof(m_aEntityBgCurrentFolder));
						}
						QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);
					}
					else
					{
						ApplyLocalAssetSelection(pNewItem->m_aName);
					}
				}
			}
		}
	}

	// Quick search + 排序控件 - 底部按钮栏布局
	CUIRect Footer;
	MainView.HSplitBottom(FooterHeight, &MainView, &Footer);
	CUIRect AssetsEditorButton, AssetsDirButton, EntityPreviewButton, ShowWorkshopAssetsButton, WorkshopSyncButton;
	CUIRect ToolbarArea;
	CUIRect SearchFieldRect, SortFieldRect, SortDirectionRect;
	{
		CUIRect FirstRow = Footer;
		FirstRow.h = FooterLayout.m_RowHeight;
		CUIRect LeftCluster;
		FirstRow.VSplitLeft(LeftFooterClusterWidth, &LeftCluster, &ToolbarArea);
		LeftCluster.VSplitLeft(ResolvedSearchWidth, &SearchFieldRect, &LeftCluster);
		LeftCluster.VSplitLeft(AssetsSortGap, nullptr, &LeftCluster);
		LeftCluster.VSplitLeft(AssetsSortFieldWidth, &SortFieldRect, &LeftCluster);
		LeftCluster.VSplitLeft(AssetsSortGap, nullptr, &LeftCluster);
		LeftCluster.VSplitLeft(AssetsSortDirectionWidth, &SortDirectionRect, &LeftCluster);
	}
	auto InsetFooterControl = [&](CUIRect &Rect) {
		if(Rect.h > FooterControlInsetY)
		{
			Rect.y += FooterControlInsetY;
			Rect.h -= FooterControlInsetY;
		}
	};
	InsetFooterControl(SearchFieldRect);
	InsetFooterControl(SortFieldRect);
	InsetFooterControl(SortDirectionRect);
	ui_widget::SInputFieldOptions AssetsSearchOptions;
	AssetsSearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	AssetsSearchOptions.m_Clearable = true;
	AssetsSearchOptions.m_SearchHotkeyEnabled = !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive();
	AssetsSearchOptions.m_FontSize = ContentMetrics.m_BodySize;
	if(ui_widget::InputField(AssetsSearchCtx, &s_aFilterInputs[s_CurCustomTab], SearchFieldRect, AssetsSearchOptions).m_Changed)
	{
		gs_aInitCustomList[s_CurCustomTab] = true;
	}

	static CUi::SDropDownState s_AssetsSortDropDownState;
	CUi::SDropDownProperties SortProps;
	SortProps.m_FontSize = ContentMetrics.m_BodySize;
	const int NewSortField = DoSettingsDropDown(&SortFieldRect, (int)s_AssetsSortState.m_Field, apSortFieldLabels, 2, s_AssetsSortDropDownState, SortProps);
	bool SortChanged = false;
	if(NewSortField != (int)s_AssetsSortState.m_Field)
	{
		s_AssetsSortState.m_Field = (EAssetsLibrarySortField)NewSortField;
		SortChanged = true;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_AssetsSortDropDownState.m_ButtonContainer, &SortFieldRect, Localize("Sort"));
	static CButtonContainer s_AssetsSortDirectionId;
	const bool SortAscending = s_AssetsSortState.m_Ascending;
	const EQmIcon SortIcon = SortAscending ? EQmIcon::SORT_UP : EQmIcon::SORT_DOWN;
	const char *pSortFallbackIcon = SortAscending ? FONT_ICON_SORT_UP : FONT_ICON_SORT_DOWN;
	if(DoButton_Menu_QmIcon(&s_AssetsSortDirectionId, SortIcon, pSortFallbackIcon, 0, &SortDirectionRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::BASE))
	{
		s_AssetsSortState.m_Ascending = !s_AssetsSortState.m_Ascending;
		SortChanged = true;
	}
	GameClient()->m_Tooltips.DoToolTip(&s_AssetsSortDirectionId, &SortDirectionRect, SortAscending ? Localize("Ascending") : Localize("Descending"));
	if(SortChanged)
	{
		gs_aInitCustomList[s_CurCustomTab] = true;
		s_AssetsResetListScrollOnTabSwitch = true;
		s_LocalCardReflow.Reset();
		s_CombinedCardReflow.Reset();
	}

	const float ToolbarAvailableWidth = FooterLayout.m_ToolbarInline ? ToolbarArea.w : Footer.w;
	const float ToolbarLeft = FooterLayout.m_ToolbarInline ? ToolbarArea.x + std::max(0.0f, ToolbarArea.w - FooterLayout.m_ToolbarWidth) : Footer.x;
	float ToolbarX = ToolbarLeft;
	float ToolbarY = FooterLayout.m_ToolbarInline ? ToolbarArea.y : Footer.y + FooterLayout.m_RowHeight + FooterLayout.m_RowGap;
	float ToolbarRowWidth = 0.0f;
	auto PlaceToolbarButton = [&](CUIRect &ButtonRect, float ButtonWidth) {
		const float Width = std::clamp(ButtonWidth, 0.0f, std::max(0.0f, ToolbarAvailableWidth));
		if(ToolbarRowWidth > 0.0f && ToolbarRowWidth + ToolbarGap + Width > ToolbarAvailableWidth + 0.001f)
		{
			ToolbarRowWidth = 0.0f;
			ToolbarX = ToolbarLeft;
			ToolbarY += FooterLayout.m_RowHeight + FooterLayout.m_RowGap;
		}
		if(ToolbarRowWidth > 0.0f)
		{
			ToolbarX += ToolbarGap;
			ToolbarRowWidth += ToolbarGap;
		}
		ButtonRect = {ToolbarX, ToolbarY + FooterControlInsetY, Width, FooterControlHeight};
		ToolbarX += Width;
		ToolbarRowWidth += Width;
	};
	if(ShowEntityPreviewToggle)
		PlaceToolbarButton(EntityPreviewButton, EntityPreviewButtonWidth);
	PlaceToolbarButton(AssetsDirButton, AssetsDirButtonWidth);
	static CButtonContainer s_AssetsEditorButton;
	if(SupportsAssetsEditor)
	{
		PlaceToolbarButton(AssetsEditorButton, AssetsEditorButtonWidth);
		if(DoSettingsButton_Menu(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, &s_AssetsEditorButton, "assets-toolbar-editor", Localize("Assets editor"), 0, &AssetsEditorButton))
		{
			int AssetsEditorType = ASSETS_EDITOR_TYPE_GAME;
			if(s_CurCustomTab == ASSETS_TAB_ENTITIES)
				AssetsEditorType = ASSETS_EDITOR_TYPE_ENTITIES;
			else if(s_CurCustomTab == ASSETS_TAB_EMOTICONS)
				AssetsEditorType = ASSETS_EDITOR_TYPE_EMOTICONS;
			else if(s_CurCustomTab == ASSETS_TAB_PARTICLES)
				AssetsEditorType = ASSETS_EDITOR_TYPE_PARTICLES;
			else if(s_CurCustomTab == ASSETS_TAB_HUD)
				AssetsEditorType = ASSETS_EDITOR_TYPE_HUD;
			else if(s_CurCustomTab == ASSETS_TAB_GUI_CURSOR)
				AssetsEditorType = ASSETS_EDITOR_TYPE_GUI_CURSOR;
			else if(s_CurCustomTab == ASSETS_TAB_ARROW)
				AssetsEditorType = ASSETS_EDITOR_TYPE_ARROW;
			else if(s_CurCustomTab == ASSETS_TAB_STRONG_WEAK)
				AssetsEditorType = ASSETS_EDITOR_TYPE_STRONG_WEAK;
			else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
				AssetsEditorType = ASSETS_EDITOR_TYPE_EXTRAS;
			AssetsEditorOpen(AssetsEditorType);
			return;
		}
	}
	if(SupportsWorkshopSync)
	{
		PlaceToolbarButton(WorkshopSyncButton, WorkshopSyncButtonWidth);
		PlaceToolbarButton(ShowWorkshopAssetsButton, ShowWorkshopAssetsButtonWidth);
	}
	PlaceToolbarButton(ReloadButton, 25.0f);

	// Entity Preview 按钮（仅实体层标签页显示）
	if(ShowEntityPreviewToggle)
	{
		static CButtonContainer s_EntityPreviewToggleId;
		if(DoSettingsButton_Menu(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, &s_EntityPreviewToggleId, "assets-toolbar-entity-preview", Localize("Entity Preview"), gs_SettingsAssetsEntityGamePreview, &EntityPreviewButton))
		{
			gs_SettingsAssetsEntityGamePreview = !gs_SettingsAssetsEntityGamePreview;
		}
		GameClient()->m_Tooltips.DoToolTip(&s_EntityPreviewToggleId, &EntityPreviewButton, Localize("Toggle between game scene preview and raw texture"));
	}

	static CButtonContainer s_AssetsDirId;
	static CButtonContainer s_ShowWorkshopAssetsId;
	static CButtonContainer s_WorkshopSyncId;
	if(SupportsWorkshopSync && DoSettingsButton_Menu(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, &s_ShowWorkshopAssetsId, "assets-toolbar-show-workshop-assets", Localize("Show Workshop Assets"), m_ShowWorkshopAssets, &ShowWorkshopAssetsButton))
	{
		m_ShowWorkshopAssets = !m_ShowWorkshopAssets;
		// 只改变商店区条目的显示/隐藏：既有本地卡片保持原位，不重放整列淡入；
		// 新出现的商店卡片各自走内容出场，滚动条让位由列表宽度过渡承担。
		if(s_CurCustomTab == ASSETS_TAB_ENTITY_BG)
			QueueLocalListRefresh(ASSETS_TAB_ENTITY_BG, 2);
	}
	if(SupportsWorkshopSync)
		GameClient()->m_Tooltips.DoToolTip(&s_ShowWorkshopAssetsId, &ShowWorkshopAssetsButton, Localize("Show Workshop Assets"));

	if(SupportsWorkshopSync && DoSettingsButton_Menu(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, &s_WorkshopSyncId, "assets-toolbar-sync-workshop-assets", Localize("Sync Workshop Assets"), 0, &WorkshopSyncButton))
	{
		if(SWorkshopHudState *pWorkshopState = WorkshopStateByTab(s_CurCustomTab))
		{
			InvalidateAssetsResourcePreviewScope(s_CurCustomTab, Graphics(), true);
			ResetWorkshopState(*pWorkshopState, Graphics(), true);
			pWorkshopState->m_RefreshRequested = true;
		}
	}
	if(SupportsWorkshopSync)
		GameClient()->m_Tooltips.DoToolTip(&s_WorkshopSyncId, &WorkshopSyncButton, Localize("Sync Workshop Assets"));

	if(DoSettingsButton_Menu(SETTINGS_ASSETS, s_CurCustomTab, s_CurCustomTab, &s_AssetsDirId, "assets-toolbar-directory", Localize("Assets directory"), 0, &AssetsDirButton))
	{
		char aBuf[IO_MAX_PATH_LENGTH];
		char aBufFull[IO_MAX_PATH_LENGTH + 7];
		const SAssetResourceCategory *pCategory = AssetResourceCategoryByTab(s_CurCustomTab);
		if(pCategory != nullptr)
			str_copy(aBufFull, pCategory->m_pInstallFolder);
		else if(s_CurCustomTab == ASSETS_TAB_EXTRAS)
			str_copy(aBufFull, "assets/extras");
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, aBufFull, aBuf, sizeof(aBuf));
		Storage()->CreateFolder("assets", IStorage::TYPE_SAVE);
		Storage()->CreateFolder(aBufFull, IStorage::TYPE_SAVE);
		Client()->ViewFile(aBuf);
	}
	GameClient()->m_Tooltips.DoToolTip(&s_AssetsDirId, &AssetsDirButton, Localize("Open the directory to add custom assets"));

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
	static CButtonContainer s_AssetsReloadBtnId;
	if(DoButton_Menu_QmIcon(&s_AssetsReloadBtnId, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &ReloadButton) || (!s_AssetsPreviewOverlay.m_Open && (Input()->KeyPress(KEY_F5) || (Input()->KeyPress(KEY_R) && Input()->ModifierIsPressed()))))
	{
		FlushPersistedLocalAssetAuthorsIfDirty(Storage(), s_CurCustomTab);
		// 刷新只重新扫描和同步，保留当前卡片、预览贴图和滚动几何；
		// 清空列表会触发骨架屏闪烁，并把已有贴图全部变成重新加载。
		QueueLocalListRefresh(s_CurCustomTab, 1);
		if(SWorkshopHudState *pWorkshopState = WorkshopStateByTab(s_CurCustomTab))
		{
			if(pWorkshopState->m_pListTask)
				pWorkshopState->m_pListTask->Abort();
			pWorkshopState->m_pListTask.reset();
			pWorkshopState->m_RefreshRequested = true;
			pWorkshopState->m_Requested = false;
		}
	}
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	if(s_AssetsPreviewOverlay.m_Open)
	{
		SPopupMenuProperties Props;
		Props.m_CenterInViewport = true;
		Props.m_BlockUnderlyingPointerInput = true;
		Props.m_BlockUnderlyingScroll = true;
		Props.m_AutoReposition = false;
		Props.m_Animate = false;
		Props.m_ContentInset = 0.0f;
		Props.m_TransparentShell = true;
		s_AssetsPreviewOverlay.m_pUi = Ui();
		const CUIRect ScreenRect = *Ui()->Screen();
		Ui()->DoPopupMenu(&s_AssetsPreviewOverlayPopupId, ScreenRect.x, ScreenRect.y, ScreenRect.w, ScreenRect.h, &s_AssetsPreviewOverlay, RenderAssetsPreviewOverlayPopup, Props);
		s_AssetsPreviewOverlay.m_PopupSubmitted = true;
	}

	if(s_AssetsTabSwitchFirstFrame > 0)
		--s_AssetsTabSwitchFirstFrame;
	if(s_AssetsTabSwitchCooldownFrames > 0)
		--s_AssetsTabSwitchCooldownFrames;
}

void CMenus::ConchainAssetsEntities(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetsEntities) != 0)
		{
			pThis->GameClient()->m_MapImages.ChangeEntitiesPath(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetGame(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetGame) != 0)
		{
			pThis->GameClient()->LoadGameSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetParticles(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetParticles) != 0)
		{
			pThis->GameClient()->LoadParticlesSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetEmoticons(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetEmoticons) != 0)
		{
			pThis->GameClient()->LoadEmoticonsSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetHud(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetHud) != 0)
		{
			pThis->GameClient()->LoadHudSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetExtras(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetExtras) != 0)
		{
			pThis->GameClient()->LoadExtrasSkin(pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetArrow(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetArrow) != 0)
		{
			pThis->GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_ARROW, "arrow", pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetGuiCursor(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetGuiCursor) != 0)
		{
			pThis->GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_CURSOR, "gui_cursor", pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

void CMenus::ConchainAssetStrongWeak(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CMenus *pThis = (CMenus *)pUserData;
	if(pResult->NumArguments() == 1)
	{
		const char *pArg = pResult->GetString(0);
		if(str_comp(pArg, g_Config.m_ClAssetStrongWeak) != 0)
		{
			pThis->GameClient()->ReloadNamedSingleFileAssetImage(IMAGE_STRONGWEAK, "strong_weak", pArg);
		}
	}

	pfnCallback(pResult, pCallbackUserData);
}

int CMenus::CurrentSettingsAssetsTab() const
{
	return std::clamp(s_CurCustomTab, (int)ASSETS_TAB_ENTITIES, NUMBER_OF_ASSETS_TABS - 1);
}
