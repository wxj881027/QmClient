/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_SKINS_H
#define GAME_CLIENT_COMPONENTS_SKINS_H

#include <base/hash.h>
#include <base/lock.h>

#include <engine/client/enums.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>

#include <generated/protocol7.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/recent_tee_skins.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/components/qmclient/skin_catalog_parse.h>
#include <game/client/components/qmclient/skin_download_session.h>
#include <game/client/components/qmclient/skin_load_budget.h>
#include <game/client/components/qmclient/skin_name_index.h>
#include <game/client/components/qmclient/skin_prepared_textures.h>
#include <game/client/components/qmclient/skin_prepared_visuals.h>
#include <game/client/components/qmclient/skin_queue_rotation.h>
#include <game/client/components/qmclient/skin_sort_policy.h>
#include <game/client/components/qmclient/skin_source.h>
#include <game/client/components/qmclient/skin_source_job.h>
#include <game/client/components/qmclient/skin_source_registry.h>
#include <game/client/components/settings_resource_jobs.h>
#include <game/client/skin.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <limits>
#include <list>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class IHttpRequest;
class CSkins : public CComponent
{
private:
	using CSkinLoadData = SQmSkinSourceData;
	using CAbstractSkinLoadJob = CQmSkinSourceJob;

public:
	struct SSkinSpriteSpec
	{
		int m_GridX;
		int m_GridY;
		int m_X;
		int m_Y;
		int m_W;
		int m_H;
	};

	struct SSkinMetricPlan
	{
		int m_Width = 0;
		int m_Height = 0;
		int m_OffsetX = 0;
		int m_OffsetY = 0;
		int m_MaxWidth = 0;
		int m_MaxHeight = 0;
	};

	struct SSkinDataPlan
	{
		SSkinMetricPlan m_Body;
		SSkinMetricPlan m_Feet;
	};

	/**
	 * Container for a skin, its loading state, job and various meta data.
	 */
	class CSkinContainer
	{
		friend class CSkins;

	public:
		enum class EType
		{
			/**
			 * Skin should be loaded locally (from skins folder).
			 */
			LOCAL,
			/**
			 * Skin should be downloaded (or loaded from downloadedskins).
			 */
			DOWNLOAD,
		};

		enum class EState
		{
			/**
			 * Skin is unloaded and loading is not desired.
			 */
			UNLOADED,
			/**
			 * Skin was requested by the settings Tee source path but has not entered the admitted load queue yet.
			 */
			BACKGROUND_REQUESTED,
			/**
			 * Skin is unloaded and should be loaded when a slot is free. Skin will enter @link EState::LOADING @endlink
			 * state when maximum number of loaded skins is not exceeded.
			 */
			PENDING,
			/**
			 * Skin is currently loading a local job or an asynchronous download session.
			 */
			LOADING,
			/**
			 * Skin is loaded, iff @link m_pSkin @endlink is set.
			 */
			LOADED,
			/**
			 * Skin failed to be loaded due to an unexpected error.
			 */
			ERROR,
			/**
			 * Skin failed to be downloaded because it could not be found.
			 */
			NOT_FOUND,
		};

		enum class EStatusIndicator
		{
			NONE = 0,
			LOADING,
			NOT_FOUND,
			ERROR,
		};

		CSkinContainer(CSkinContainer &&Other) = default;
		CSkinContainer(CSkins *pSkins, const char *pName, EType Type, int StorageType);
		~CSkinContainer();

		bool operator<(const CSkinContainer &Other) const;
		CSkinContainer &operator=(CSkinContainer &&Other) = default;

		const char *Name() const { return m_aName; }
		EType Type() const { return m_Type; }
		int StorageType() const { return m_StorageType; }
		time_t LastModified() const { return m_LastModified; }
		void SetLastModified(time_t LastModified) { m_LastModified = LastModified; }
		int OfficialReleaseDate() const { return m_OfficialReleaseDate; }
		void SetOfficialReleaseDate(int OfficialReleaseDate) { m_OfficialReleaseDate = OfficialReleaseDate; }
		const char *OfficialCreator() const { return m_aOfficialCreator; }
		void SetOfficialCreator(const char *pOfficialCreator) { str_copy(m_aOfficialCreator, pOfficialCreator == nullptr ? "" : pOfficialCreator, sizeof(m_aOfficialCreator)); }
		bool IsVanilla() const { return m_Vanilla; }
		bool IsSpecial() const { return m_Special; }
		bool IsAlwaysLoaded() const { return m_AlwaysLoaded; }
		bool IsCatalogOnly() const { return m_CatalogOnly; }
		void SetCatalogOnly(bool CatalogOnly) { m_CatalogOnly = CatalogOnly; }
		ESkinSourceMask EffectiveSkinSources() const;
		ESkinSourceMask EffectiveRequestSources() const;
		void SetSkinSource(ESkinSource Source) { m_SkinSource = Source; }
		void SetCatalogSources(ESkinSourceMask DisplaySources, ESkinSourceMask RequestSources)
		{
			m_CatalogSources = DisplaySources;
			m_CatalogRequestSources = RequestSources;
		}
		EState State() const { return m_State; }
		const std::unique_ptr<CSkin> &Skin() const { return m_pSkin; }
		size_t SettingsSourceApproxBytes() const { return m_SettingsSourceApproxBytes; }
		struct SUsageTrackingUpdate
		{
			bool m_ShouldTouch = false;
			bool m_ShouldErase = false;
		};
		static bool TracksUsage(EState State, bool AlwaysLoaded)
		{
			return !AlwaysLoaded &&
			       (State == EState::PENDING || State == EState::LOADING || State == EState::LOADED);
		}
		static bool TracksPriorityUsage(EState State, bool AlwaysLoaded, ESettingsResourcePriority Priority)
		{
			return !AlwaysLoaded &&
			       Priority != ESettingsResourcePriority::BACKGROUND &&
			       (State == EState::BACKGROUND_REQUESTED || TracksUsage(State, AlwaysLoaded));
		}
		static bool SettingsResourcePriorityCanUpgrade(ESettingsResourcePriority Priority, ESettingsResourcePriority CurrentPriority)
		{
			return static_cast<int>(Priority) > static_cast<int>(CurrentPriority);
		}
		static SUsageTrackingUpdate UsageTrackingUpdate(EState State, bool AlwaysLoaded, bool HasUsageEntry)
		{
			const bool ShouldTrack = TracksUsage(State, AlwaysLoaded);
			return {ShouldTrack && !HasUsageEntry, !ShouldTrack && HasUsageEntry};
		}
		static SUsageTrackingUpdate UsageTrackingUpdate(EState State, bool AlwaysLoaded, bool HasUsageEntry, ESettingsResourcePriority Priority)
		{
			const bool ShouldTrack = TracksPriorityUsage(State, AlwaysLoaded, Priority);
			return {ShouldTrack && !HasUsageEntry, !ShouldTrack && HasUsageEntry};
		}
		static bool ShouldDiscardUsageEntryBeforeUnload(bool ExistsInSkinMap, EState State, bool AlwaysLoaded)
		{
			return !ExistsInSkinMap || (!TracksUsage(State, AlwaysLoaded) && State != EState::BACKGROUND_REQUESTED);
		}
		static bool StateChangeRequiresListRefresh(EState OldState, EState NewState)
		{
			return (OldState == EState::NOT_FOUND) != (NewState == EState::NOT_FOUND);
		}
		static bool ShouldDiscardPendingUpload(EState OldState, EState NewState)
		{
			return OldState == EState::LOADING && NewState != EState::LOADING && NewState != EState::LOADED;
		}
		static bool SourceDownloadAllowed(ESkinSource Source)
		{
			if(Source == ESkinSource::LOCAL)
				return true;
			return SourceDownloadAllowed(SkinSourceMaskFromSource(Source));
		}
		static bool SourceDownloadAllowed(ESkinSourceMask Sources)
		{
			return (g_Config.m_ClDownloadSkins && RequestSourcesAllowDownloadSlot(Sources, ESkinSource::OFFICIAL)) ||
			       (g_Config.m_ClDownloadCommunitySkins && RequestSourcesAllowDownloadSlot(Sources, ESkinSource::COMMUNITY)) ||
			       (g_Config.m_QmDownloadDdStatsSkins && RequestSourcesAllowDownloadSlot(Sources, ESkinSource::DDSTATS));
		}
		static bool CanLoadForPrefix(EType Type, bool AvailableLocally, ESkinSourceMask CatalogSources)
		{
			return Type == EType::LOCAL || AvailableLocally ||
			       (CatalogSources != ESkinSourceMask::NONE && SourceDownloadAllowed(CatalogSources));
		}
		static bool RequestSourcesAllowDownloadSlot(ESkinSourceMask Sources, ESkinSource Slot)
		{
			if(Sources == ESkinSourceMask::NONE)
				return true;
			switch(Slot)
			{
			case ESkinSource::OFFICIAL:
				return SkinSourceMaskHas(Sources, ESkinSourceMask::OFFICIAL);
			case ESkinSource::COMMUNITY:
				return SkinSourceMaskHas(Sources, ESkinSourceMask::COMMUNITY);
			case ESkinSource::DDSTATS:
				return SkinSourceMaskHas(Sources, ESkinSourceMask::DDSTATS);
			case ESkinSource::CUSTOM_OFFICIAL:
			case ESkinSource::CUSTOM_COMMUNITY:
			case ESkinSource::LOCAL:
			case ESkinSource::UNKNOWN:
				break;
			}
			return false;
		}
		static EState InitialStateForSource(EType Type, bool AlwaysLoaded, bool VanillaAllowed, bool DownloadAllowed, bool Cached = false, bool CatalogOnly = false)
		{
			if(AlwaysLoaded)
				return EState::PENDING;
			if(!VanillaAllowed)
				return EState::NOT_FOUND;
			if(CatalogOnly)
				return EState::UNLOADED;
			if(Type == EType::DOWNLOAD && !DownloadAllowed && !Cached)
				return EState::NOT_FOUND;
			return EState::UNLOADED;
		}
		static std::optional<EState> SourceRefreshState(const SQmSkinSourceIdentity &Current, const SQmSkinSourceIdentity &Scanned, EState State, bool AlwaysLoaded, bool VanillaAllowed, bool DownloadAllowed)
		{
			if(Current == Scanned)
				return std::nullopt;
			// 准入按扫描到的新来源判断，旧 DOWNLOAD 的禁用状态不能阻止本地替换。
			const EState InitialState = InitialStateForSource(Scanned.m_Download ? EType::DOWNLOAD : EType::LOCAL, AlwaysLoaded, VanillaAllowed, DownloadAllowed);
			if(InitialState == EState::NOT_FOUND)
				return InitialState;
			if(State == EState::LOADED || State == EState::LOADING || State == EState::PENDING)
				return EState::PENDING;
			if(State == EState::BACKGROUND_REQUESTED && InitialState == EState::UNLOADED)
				return EState::BACKGROUND_REQUESTED;
			return InitialState;
		}
		static bool IsUnresolved(EState State)
		{
			return State == EState::ERROR || State == EState::NOT_FOUND;
		}
		static EStatusIndicator StatusIndicator(EState State)
		{
			switch(State)
			{
			case EState::UNLOADED:
			case EState::BACKGROUND_REQUESTED:
			case EState::PENDING:
			case EState::LOADING:
				return EStatusIndicator::LOADING;
			case EState::NOT_FOUND:
				return EStatusIndicator::NOT_FOUND;
			case EState::ERROR:
				return EStatusIndicator::ERROR;
			case EState::LOADED:
				break;
			}
			return EStatusIndicator::NONE;
		}

		/**
		 * Always-loaded skins never queue through RequestLoad; they can only be reloaded
		 * from the built-in asset while in a transient state. Terminal failures
		 * (ERROR/NOT_FOUND) are excluded so a missing file is not retried every frame.
		 */
		static bool AlwaysLoadedSkinNeedsImmediateLoad(EState State)
		{
			return State == EState::UNLOADED || State == EState::PENDING || State == EState::BACKGROUND_REQUESTED;
		}

		/**
		 * Request that this skin should be loaded and should stay loaded.
		 */
		void RequestLoad(bool Immediate = false);
		void RequestLoad(ESettingsResourcePriority Priority);

	private:
		CSkins *m_pSkins;
		char m_aName[MAX_SKIN_LENGTH];
		EType m_Type;
		int m_StorageType;
		time_t m_LastModified = 0;
		std::optional<SQmSkinSourceIdentity> m_LoadedSource;
		int m_OfficialReleaseDate = 0;
		char m_aOfficialCreator[MAX_NAME_LENGTH] = {};
		ESkinSource m_SkinSource = ESkinSource::UNKNOWN;
		ESkinSourceMask m_CatalogSources = ESkinSourceMask::NONE;
		ESkinSourceMask m_CatalogRequestSources = ESkinSourceMask::NONE;
		bool m_CatalogOnly = false;
		bool m_Vanilla;
		bool m_Special;
		bool m_AlwaysLoaded;
		uint64_t m_CatalogRevision = 0;

		EState m_State = EState::UNLOADED;
		bool m_StateCounted = false;
		bool m_UnresolvedNotified = false;
		ESettingsResourcePriority m_LoadPriority = ESettingsResourcePriority::BACKGROUND;
		std::unique_ptr<CSkin> m_pSkin = nullptr;
		std::unique_ptr<CSkin> m_pPendingSkin;
		std::shared_ptr<CAbstractSkinLoadJob> m_pLoadJob = nullptr;
		std::unique_ptr<CQmSkinDownloadSession> m_pDownloadSession;
		CSkinLoadData m_SettingsPendingUploadData;
		size_t m_SettingsPendingUploadSprite = 0;
		std::chrono::nanoseconds m_SettingsPendingUploadStart{};
		size_t m_SettingsSourceApproxBytes = 0;

		/**
		 * The time when loading of this skin was first requested.
		 */
		std::optional<std::chrono::nanoseconds> m_FirstLoadRequest;
		/**
		 * The time when loading of this skin was most recently requested.
		 */
		std::optional<std::chrono::nanoseconds> m_LastLoadRequest;
		/**
		 * Iterator into @link CSkins::m_SkinsUsageList @endlink for this skin container.
		 */
		std::optional<std::list<std::string>::iterator> m_UsageEntryIterator;
		std::optional<std::list<std::string>::iterator> m_BackgroundEntryIterator;

		EState DetermineInitialState() const;
		bool IsBackgroundTracked() const { return m_BackgroundEntryIterator.has_value() && !m_UsageEntryIterator.has_value(); }
		/**
		 * An always-loaded skin that stops in a transient state has no other load entry,
		 * so reload it from the built-in asset.
		 */
		void EnsureAlwaysLoaded();
		void TouchUsage();
		void ClearUsage();
		void TouchBackgroundUsage();
		void ClearBackgroundUsage();
		void SetState(EState State, ESettingsResourcePriority Priority = ESettingsResourcePriority::VISIBLE);
	};

	class CUnresolvedSkinScanState
	{
	public:
		void OnStateChange(CSkinContainer::EState OldState, CSkinContainer::EState NewState)
		{
			if(OldState != NewState && CSkinContainer::IsUnresolved(NewState))
				m_Pending = true;
		}
		bool Consume() { return std::exchange(m_Pending, false); }

	private:
		bool m_Pending = false;
	};

	/**
	 * Represents a skin being displayed in a list in the UI.
	 */
	class CSkinListEntry
	{
	public:
		struct SColorKey
		{
			bool m_UseCustomColor = false;
			int m_ColorBody = 0;
			int m_ColorFeet = 0;
		};

		CSkinListEntry() :
			m_pSkinContainer(nullptr),
			m_Favorite(false),
			m_SelectedMain(false),
			m_SelectedDummy(false) {}
		CSkinListEntry(CSkinContainer *pSkinContainer, bool Favorite, bool SelectedMain, bool SelectedDummy, std::optional<SColorKey> ColorKey, std::optional<std::pair<int, int>> NameMatch) :
			m_pSkinContainer(pSkinContainer),
			m_Favorite(Favorite),
			m_SelectedMain(SelectedMain),
			m_SelectedDummy(SelectedDummy),
			m_ColorKey(ColorKey),
			m_NameMatch(NameMatch) {}

		bool operator<(const CSkinListEntry &Other) const;

		const CSkinContainer *SkinContainer() const { return m_pSkinContainer; }
		bool IsFavorite() const { return m_Favorite; }
		bool IsSelectedMain() const { return m_SelectedMain; }
		bool IsSelectedDummy() const { return m_SelectedDummy; }
		const std::optional<SColorKey> &ColorKey() const { return m_ColorKey; }
		const std::optional<std::pair<int, int>> &NameMatch() const { return m_NameMatch; }

		const void *ListItemId() const { return &m_ListItemId; }
		const void *FavoriteButtonId() const { return &m_FavoriteButtonId; }
		const void *ErrorTooltipId() const { return &m_ErrorTooltipId; }
		// 右键双击的目标角色判定需要独立状态：列表框左键双击用的是 ListItemId，
		// 共用会让一次左键单击把右键双击状态提前置位。
		const void *RightDoubleClickId() const { return &m_RightDoubleClickId; }

		/**
		 * Request that this skin should be loaded and should stay loaded.
		 */
		void RequestLoad(bool Immediate = false);
		void RequestLoad(ESettingsResourcePriority Priority);

	private:
		CSkinContainer *m_pSkinContainer;
		bool m_Favorite;
		bool m_SelectedMain;
		bool m_SelectedDummy;
		std::optional<SColorKey> m_ColorKey;
		std::optional<std::pair<int, int>> m_NameMatch;
		char m_ListItemId = 0;
		char m_FavoriteButtonId = 0;
		char m_ErrorTooltipId = 0;
		char m_RightDoubleClickId = 0;
	};

	class CSkinList
	{
		friend class CSkins;

	public:
		std::vector<CSkinListEntry> &Skins() { return m_vSkins; }
		const std::vector<CSkinListEntry> &Skins() const { return m_vSkins; }
		int UnfilteredCount() const { return m_UnfilteredCount; }
		// 计划发布后 m_vSkins 就是全量计划长度；未物化槽位为空，UI 用计划元数据画骨架。
		int ItemCount() const { return (int)m_vSkins.size(); }
		int MaterializedCount() const { return m_MaterializedCount; }
		uint64_t Revision() const { return m_Revision; }
		// 与 Revision 分开：原位填充只推进它，不触发收藏/最近集合的整表重建。
		uint64_t MaterializedRevision() const { return m_MaterializedRevision; }
		bool PlanKnown() const { return m_PlanKnown; }
		bool FullIndexMerged() const { return m_FullIndexMerged; }
		const SSettingsSkinListEntry *PlannedEntry(int Index) const
		{
			return Index >= 0 && (size_t)Index < m_vPlannedEntries.size() ? &m_vPlannedEntries[Index] : nullptr;
		}
		void ForceRefresh() { m_NeedsUpdate = true; }

	private:
		void ResetPlan(std::vector<SSettingsSkinListEntry> &&vPlannedEntries, int UnfilteredCount);
		void ClearPlan();

		std::vector<CSkinListEntry> m_vSkins;
		std::vector<SSettingsSkinListEntry> m_vPlannedEntries;
		size_t m_MergeCursor = 0;
		int m_MaterializedCount = 0;
		int m_UnfilteredCount = 0;
		uint64_t m_Revision = 0;
		uint64_t m_MaterializedRevision = 0;
		bool m_PlanKnown = false;
		bool m_FullIndexMerged = true;
		int m_ListFilter = -1;
		int m_SortMode = -1;
		std::string m_Search;
		std::array<std::string, NUM_DUMMIES> m_aSelectedNames;
		CSkinListEntry::SColorKey m_MainColorKey;
		CSkinListEntry::SColorKey m_DummyColorKey;
		bool m_NeedsUpdate = true;
	};

	class CSkinLoadingStats
	{
	public:
		size_t m_NumUnloaded = 0;
		size_t m_NumBackgroundRequested = 0;
		size_t m_NumPending = 0;
		size_t m_NumLoading = 0;
		size_t m_NumLoaded = 0;
		size_t m_NumError = 0;
		size_t m_NumNotFound = 0;

		size_t &StateCount(CSkinContainer::EState State)
		{
			switch(State)
			{
			case CSkinContainer::EState::UNLOADED: return m_NumUnloaded;
			case CSkinContainer::EState::BACKGROUND_REQUESTED: return m_NumBackgroundRequested;
			case CSkinContainer::EState::PENDING: return m_NumPending;
			case CSkinContainer::EState::LOADING: return m_NumLoading;
			case CSkinContainer::EState::LOADED: return m_NumLoaded;
			case CSkinContainer::EState::ERROR: return m_NumError;
			case CSkinContainer::EState::NOT_FOUND: return m_NumNotFound;
			}
			dbg_assert_failed("Invalid skin state: %d", (int)State);
		}
		void AddState(CSkinContainer::EState State) { ++StateCount(State); }

		bool HasQueuedRequests() const { return m_NumPending != 0 || m_NumBackgroundRequested != 0; }
		bool ShouldFinishLoading(bool RefreshUploadPending, size_t WaitingDownloads = 0) const
		{
			return m_NumLoading > WaitingDownloads || RefreshUploadPending;
		}
		CSkinContainer::EState FinishLoadingFailure(CSkinContainer::EState State, bool HasPublishedSkin, bool NotFound)
		{
			using EState = CSkinContainer::EState;
			dbg_assert(State == EState::LOADING || State == EState::LOADED, "Failed skin load must be loading or loaded");
			// 已发布皮肤的网络更新失败不重复计数；重载失败恢复旧皮肤的驻留状态。
			if(State == EState::LOADED)
				return State;
			--m_NumLoading;
			const EState NewState = HasPublishedSkin ? EState::LOADED : (NotFound ? EState::NOT_FOUND : EState::ERROR);
			AddState(NewState);
			return NewState;
		}

		size_t RealInflight() const { return m_NumPending + m_NumLoading; }
		bool AdmissionInvariantViolated(int CountFuseLimit) const
		{
			return CountFuseLimit >= 0 && RealInflight() > (size_t)CountFuseLimit;
		}
	};

	enum class ESkinProcessResult
	{
		CONTINUE,
		BREAK_GPU_LIMIT,
		BREAK_TIME_EXCEEDED,
		BREAK_UPLOAD,
	};

	// 处理单个皮肤时可能提升其他皮肤的优先级。每段开始时才复制当前队列，共用同一份计数和暂存区。
	template<typename TSkinMap, typename TProcess, typename TWait>
	static void FinalizeSkinQueues(const CSkinLoadingStats &Stats, bool RefreshUploadPending, int MaxSkinsPerFrame,
		TSkinMap &Skins, std::list<std::string> &Usage, const std::list<std::string> &Background,
		std::vector<std::string> &vNames, const TProcess &Process, const TWait &Wait)
	{
		using EState = CSkinContainer::EState;
		int Processed = 0;
		size_t TrackedLoading = 0;
		bool ProcessedHighPrioritySkin = false;
		const auto VisitQueue = [&](const std::list<std::string> &Names, bool HighPriority) {
			// 前一段已用尽本帧额度，只报告下一项，避免复制整份后台列表。
			if(Processed >= MaxSkinsPerFrame)
			{
				if(!Names.empty() && Stats.ShouldFinishLoading(RefreshUploadPending))
					Wait(Names.front().c_str(), "max_per_frame");
				return true;
			}
			vNames.assign(Names.begin(), Names.end());
			for(const std::string &Name : vNames)
			{
				if(!Stats.ShouldFinishLoading(RefreshUploadPending))
					return false;
				if(Processed >= MaxSkinsPerFrame)
				{
					Wait(Name.c_str(), "max_per_frame");
					break;
				}

				const auto It = Skins.find(Name);
				auto *pSkin = It == Skins.end() ? nullptr : It->second.get();
				if(HighPriority && CSkinContainer::ShouldDiscardUsageEntryBeforeUnload(pSkin != nullptr,
							   pSkin ? pSkin->m_State : EState::UNLOADED, pSkin && pSkin->m_AlwaysLoaded))
				{
					if(pSkin && pSkin->m_UsageEntryIterator)
						pSkin->ClearUsage();
					else
						Usage.remove(Name);
					continue;
				}
				if(!pSkin || (!HighPriority && pSkin->m_UsageEntryIterator))
					continue;
				if(Process(pSkin, Processed) != ESkinProcessResult::CONTINUE)
					return false;
				if(pSkin->m_State == EState::LOADING)
					++TrackedLoading;
				if(HighPriority && pSkin->m_State == EState::LOADED)
					ProcessedHighPrioritySkin = true;
			}
			return true;
		};

		if(!VisitQueue(Usage, true) || !Stats.ShouldFinishLoading(RefreshUploadPending) ||
			SettingsSkinFinalizeShouldDeferBackgroundSweep(ProcessedHighPrioritySkin, Processed, MaxSkinsPerFrame))
			return;
		if(!VisitQueue(Background, false) || Processed >= MaxSkinsPerFrame ||
			(Stats.m_NumLoading <= TrackedLoading && !RefreshUploadPending))
			return;

		// 直接加载的皮肤可能不在任一队列，剩余额度只处理这些容器。
		for(auto &[_, pSkin] : Skins)
		{
			if(!Stats.ShouldFinishLoading(RefreshUploadPending) || Processed >= MaxSkinsPerFrame)
				break;
			if(pSkin->m_UsageEntryIterator || pSkin->m_BackgroundEntryIterator)
				continue;
			if(Process(pSkin.get(), Processed) != ESkinProcessResult::CONTINUE)
				break;
		}
	}

	// 每个精灵同时受设置页共享额度和全局上传限制约束，成功后才提交全局计数。
	class CSkinPreviewUploadBudget
	{
		SSettingsResourceMergeBudget m_MergeBudget;
		SResourcePreviewUploadBudget m_UploadBudget;

	public:
		CSkinPreviewUploadBudget(int MaxUploads, CGpuUploadLimiter *pGpuUploadLimiter, SSettingsWarmupFrameBudget *pFrameBudget)
		{
			m_MergeBudget.m_MaxGpuUploads = MaxUploads;
			m_UploadBudget.m_MaxUploads = MaxUploads;
			m_UploadBudget.m_pMergeBudget = &m_MergeBudget;
			m_UploadBudget.m_pFrameBudget = pFrameBudget;
			m_UploadBudget.m_pGpuUploadLimiter = pGpuUploadLimiter;
		}
		CSkinPreviewUploadBudget(const CSkinPreviewUploadBudget &) = delete;
		CSkinPreviewUploadBudget &operator=(const CSkinPreviewUploadBudget &) = delete;
		bool Consume() { return SettingsResourcePreviewConsumeUploadBudget(m_UploadBudget); }
		void Commit() { SettingsResourcePreviewCommitUploadBudget(m_UploadBudget); }
	};

	struct SSettingsSourceAdmissionTelemetry
	{
		int m_AdmittedDelta = 0;
		int m_StartedDelta = 0;
		int m_RealInflight = 0;
		int m_CountFuseLimit = 0;
		int m_VisibleReserve = 0;
		int m_LoadingWindowLimit = 0;
		int m_LoadingWindowUsed = 0;
		int m_GpuUploadLimitUnits = 0;
		int m_GpuUploadRemainingUnits = 0;
		int m_FinalizeBudgetLimit = 0;
		int m_VisibleBackgroundRequested = 0;
		int m_VisibleNonterminalWaiting = 0;
		int m_UnderfedStreak = 0;
		int m_FallbackSweepScanned = 0;
		int m_FallbackSweepStarted = 0;
		float m_FrameTimeAverageMs = 0.0f;
		float m_RenderFrameTimeMs = 0.0f;
		bool m_AdmissionInvariantViolated = false;
		bool m_AdmissionUnderfed = false;
		char m_aDynamicDecision[48] = "hold";
		char m_aControllerMode[32] = "idle_visible";
		char m_aControllerReason[32] = "none";
		char m_aLastWaitReason[32] = "none";
	};

	struct SSettingsTeeVisibleSnapshot
	{
		int m_VisibleTotal = 0;
		int m_VisibleReady = 0;
		int m_VisibleWaiting = 0;
		int m_VisibleBackgroundRequested = 0;
		int m_VisibleNonterminalWaiting = 0;
		char m_aRequestBudgetBlockReason[32] = "none";
	};

	CSkins();

	static bool BuildSkinDataPlan(CImageInfo &Image, const SSkinSpriteSpec &Body, const SSkinSpriteSpec &BodyOutline, const SSkinSpriteSpec &Feet, const SSkinSpriteSpec &FeetOutline, SSkinDataPlan &Plan, void (*pfnResize)(CImageInfo &, int, int) = ResizeImage)
	{
		if(Image.m_Format != CImageInfo::FORMAT_RGBA)
		{
			return false;
		}
		if(!PrepareSkinImage(Image, Body.m_GridX, Body.m_GridY, pfnResize))
		{
			return false;
		}
		if((size_t)Body.m_W * (Image.m_Width / Body.m_GridX) > Image.m_Width ||
			(size_t)Body.m_H * (Image.m_Height / Body.m_GridY) > Image.m_Height)
		{
			return false;
		}

		SSkinMetricPlan BodyPlan;
		const bool BodyHasPixels = MeasureSkinSprite(BodyPlan, Image, Body);
		SSkinMetricPlan BodyOutlinePlan;
		const bool BodyOutlineHasPixels = MeasureSkinSprite(BodyOutlinePlan, Image, BodyOutline);
		Plan.m_Body = BodyPlan;
		if(BodyOutlineHasPixels)
		{
			if(BodyHasPixels)
				MergeSkinMetricPlans(Plan.m_Body, BodyOutlinePlan);
			else
				Plan.m_Body = BodyOutlinePlan;
		}

		SSkinMetricPlan FeetPlan;
		const bool FeetHasPixels = MeasureSkinSprite(FeetPlan, Image, Feet);
		SSkinMetricPlan FeetOutlinePlan;
		const bool FeetOutlineHasPixels = MeasureSkinSprite(FeetOutlinePlan, Image, FeetOutline);
		Plan.m_Feet = FeetPlan;
		if(FeetOutlineHasPixels)
		{
			if(FeetHasPixels)
				MergeSkinMetricPlans(Plan.m_Feet, FeetOutlinePlan);
			else
				Plan.m_Feet = FeetOutlinePlan;
		}
		return true;
	}

	// 在上传前测量已拆出的掌心和轮廓，避免在 HUD 绘制时回读纹理。
	static CSkin::SHandMetrics MeasureHand(const CImageInfo &Hand, const CImageInfo &Outline)
	{
		SSkinMetricPlan Bounds;
		bool Found = false;
		for(const auto *pImage : {&Hand, &Outline})
		{
			if(!pImage->m_pData || pImage->m_Format != CImageInfo::FORMAT_RGBA || !pImage->m_Width || !pImage->m_Height)
				continue;
			SSkinMetricPlan Part;
			if(!MeasureSkinSprite(Part, *pImage, {1, 1, 0, 0, 1, 1}, 64))
				continue;
			if(!Found)
				Bounds = Part;
			else
				MergeSkinMetricPlans(Bounds, Part);
			Found = true;
		}
		if(!Found)
			return {};
		const vec2 Extent(Bounds.m_Width, Bounds.m_Height);
		const vec2 Full(Bounds.m_MaxWidth, Bounds.m_MaxHeight);
		const vec2 Center = (vec2(Bounds.m_OffsetX, Bounds.m_OffsetY) + Extent * 0.5f) / Full;
		return {Center - vec2(0.5f, 0.5f), std::max(Extent.x / Full.x, Extent.y / Full.y)};
	}

	typedef std::function<void()> TSkinLoadedCallback;

	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnInit() override;
	void OnShutdown() override;
	void OnUpdate() override;
	void OnRender() override;

	void RefreshEventSkins();
	void Refresh(TSkinLoadedCallback &&SkinLoadedCallback);
	CSkinLoadingStats LoadingStats() const;
	CSkinList &SkinList() { return m_SkinList; }
	const CQmRecentTeeSkins &RecentSkins() const { return m_RecentSkins; }
	std::optional<CSkinListEntry> RecentSkinListEntry(const SQmRecentTeeSkin &Skin);
	void RecordRecentSkin(int Dummy);
	void StageRecentSkin(const SQmRecentTeeSkin &Skin) { m_RecentSkins.Stage(Skin); }
	void CommitRecentSkins() { m_RecentSkins.CommitPending(); }
	void ClearRecentSkins() { m_RecentSkins.Clear(); }
	void RebuildSkinListPlan();
	bool SkinListSkeletonReady() const;
	bool SkinListReady() const;
	bool SkinListSourceDataReady();
	// 计划已知后，任意可见下标都可以按计划名字物化并请求加载；未物化时返回 false。
	bool MaterializeSkinListEntry(int Index);
	void MaterializeSkinListRange(int FirstIndex, int EndIndex, bool RequestVisible = false);
	void RequestSkinListLoad(int Index, ESettingsResourcePriority Priority);
	uint64_t SettingsSourceUploadsCompleted() const { return m_SettingsSourceUploadsCompleted; }
	uint64_t SettingsSourceLoadsCompleted() const { return m_SettingsSourceLoadsCompleted; }
	const SSettingsSourceAdmissionTelemetry &SettingsSourceAdmissionTelemetry() const { return m_SettingsSourceAdmissionTelemetry; }
	void SetSettingsTeeVisibleSnapshot(const SSettingsTeeVisibleSnapshot &Snapshot) { m_SettingsTeeVisibleSnapshot = Snapshot; }
	void SetSettingsVisibleSkinLoads(std::vector<std::string> &vNames, bool MeasurementOnly = false);
	void PrepareSettingsThroughputForFrame();
	void UpdateForSettingsWarmup();
	int SettingsGpuUploadLimiterUnitsForFrame() const { return m_SettingsThroughputControllerOutput.m_GpuUploadLimitUnits; }
	int SettingsGpuUploadFrameBudgetForFrame() const { return m_SettingsThroughputControllerOutput.m_GpuUploadFrameBudget; }
	int SettingsFinalizeBudgetForFrame() const { return m_SettingsThroughputControllerOutput.m_FinalizeBudgetLimit; }
	int SettingsNormalLoadingWindowForFrame() const { return m_SettingsThroughputControllerOutput.m_NormalLoadingWindow; }
	int SettingsVisibleLoadingWindowForFrame() const { return m_SettingsThroughputControllerOutput.m_VisibleLoadingWindow; }
	int SettingsVisibleReserveForFrame() const { return m_SettingsThroughputControllerOutput.m_VisibleReserve; }
	int SettingsBackgroundRequestBudgetForFrame() const { return m_SettingsThroughputControllerOutput.m_BackgroundRequestBudget; }
	int SettingsCountFuseLimitForFrame() const { return m_SettingsThroughputControllerOutput.m_CountFuseLimit; }
	bool SettingsBackgroundDrainActiveForFrame() const { return m_SettingsThroughputControllerOutput.m_BackgroundDrainActive; }
	const SSettingsSkinThroughputControllerOutput &SettingsThroughputControllerOutput() const { return m_SettingsThroughputControllerOutput; }
	void PrewarmByNames(const std::vector<std::string> &vNames, bool Immediate = false);
	bool PrewarmPlayerPreviewReady(int Dummy, int MaxEntries, bool ProgressiveListReady = false);

	// 合影准备度：合成快照引用的皮肤是否都已可绘制。
	// 合影会话没有 demo 播放，皮肤只能靠这里主动预热；否则预览时还在
	// PENDING 的社区皮肤会让 CPlayers 回退 default，成片与预览对不上。
	// 返回 true 表示全部就绪（或已确定不可用），调用方可以开拍。
	bool PoseSkinsReady(const std::vector<std::string> &vNames, std::string *pOutPendingName = nullptr);

	// 某个容器状态是否算"等下去也没意义"：ERROR/NOT_FOUND 是终态，
	// 再等不会变成 LOADED，闸门必须提前放行，否则渲染会被拖到超时。
	// inline 在头里：testrunner 不编译 skins.cpp，纯判断放在这里才能被单测覆盖。
	static bool PoseSkinWaitIsFutile(CSkinContainer::EState State)
	{
		// PENDING/LOADING/BACKGROUND_REQUESTED 都还会前进，必须继续等；
		// UNLOADED 会因为下一帧的 RequestLoad 重新进入队列，同样不能提前放行。
		return State == CSkinContainer::EState::ERROR || State == CSkinContainer::EState::NOT_FOUND;
	}

	const CSkinContainer *FindContainerOrNullptr(const char *pName, bool RequestLoad = true);
	bool PlayerSkinUsesPrefix(const char *pName) const;
	const CSkin *FindOrNullptr(const char *pName);
	const CSkin *Find(const char *pName);
	// 设置页的皮肤列表与本地预览按条目原名取皮肤，不套 cl_skin_prefix。
	// 前缀只影响对局中的实际外观；否则填 santa 会让列表缩略图和玩家预览
	// 都变成 santa_*，与正在浏览/编辑的条目对不上。
	const CSkinContainer *FindContainerOrNullptrUnprefixed(const char *pName, bool RequestLoad = true);
	const CSkin *FindUnprefixed(const char *pName);
	const CSkin *FindOrNullptrUnprefixed(const char *pName);

	void AddFavorite(const char *pName);
	void RemoveFavorite(const char *pName);
	bool IsFavorite(const char *pName) const;

	class CSkinQueueEntry
	{
	public:
		std::string m_SkinName;
		bool m_UseCustomColor = false;
		int m_ColorBody = 0;
		int m_ColorFeet = 0;
		bool m_HasSixup = false;
		char m_aaSixupSkinPartNames[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_LENGTH] = {};
		int m_aSixupUseCustomColors[protocol7::NUM_SKINPARTS] = {};
		int m_aSixupSkinPartColors[protocol7::NUM_SKINPARTS] = {};

		bool operator==(const CSkinQueueEntry &Other) const
		{
			if(m_SkinName != Other.m_SkinName || m_UseCustomColor != Other.m_UseCustomColor || m_HasSixup != Other.m_HasSixup)
				return false;
			if(!m_UseCustomColor)
				return !m_HasSixup || SixupEquals(Other);
			return m_ColorBody == Other.m_ColorBody && m_ColorFeet == Other.m_ColorFeet && (!m_HasSixup || SixupEquals(Other));
		}

	private:
		bool SixupEquals(const CSkinQueueEntry &Other) const
		{
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				if(str_comp(m_aaSixupSkinPartNames[Part], Other.m_aaSixupSkinPartNames[Part]) != 0 ||
					m_aSixupUseCustomColors[Part] != Other.m_aSixupUseCustomColors[Part] ||
					m_aSixupSkinPartColors[Part] != Other.m_aSixupSkinPartColors[Part])
				{
					return false;
				}
			}
			return true;
		}
	};

	class CSkinQueuePreset
	{
	public:
		enum class EKind
		{
			USER,
			SERVER,
		};

		std::string m_Name;
		std::vector<CSkinQueueEntry> m_Queue;
		EKind m_Kind = EKind::USER;

		bool IsProtected() const { return m_Kind != EKind::USER; }
		EKind Kind() const { return m_Kind; }
	};

	const std::vector<CSkinQueueEntry> &SkinQueue(int Dummy) const { return m_aSkinQueue[Dummy]; }
	const std::vector<CSkinQueuePreset> &SkinQueuePresets(int Dummy) const { return m_vSkinQueuePresets; }
	int AppliedSkinQueuePresetIndex(int Dummy) const;
	bool SkinQueueDirty(int Dummy) const;
	static constexpr size_t SKIN_QUEUE_DEFAULT_PRESET = 0;
	static constexpr size_t SKIN_QUEUE_SERVER_PRESET = 1;
	static constexpr int SKIN_QUEUE_HARD_LIMIT = 1024;
	static constexpr int SkinQueueCapacity(int Configured, bool Restoring)
	{
		return Restoring ? SKIN_QUEUE_HARD_LIMIT : std::clamp(Configured, 0, SKIN_QUEUE_HARD_LIMIT);
	}
	bool IsBuiltInSkinQueuePreset(size_t PresetIndex) const { return PresetIndex < 2; }
	// A preset is writable (Save can overwrite it) when it exists and is not the
	// dynamic Server preset. Pure helper, defined inline so unit tests can call
	// it without linking the full CSkins object.
	static bool IsSkinQueuePresetWritable(int PresetIndex, size_t PresetCount)
	{
		return PresetIndex >= 0 && (size_t)PresetIndex < PresetCount && PresetIndex != (int)SKIN_QUEUE_SERVER_PRESET;
	}
	// After removing a preset, recompute a dummy's Applied index: the removed
	// preset → -1, anything above shifts down, anything below is unchanged.
	static int NextAppliedPresetIndexAfterRemove(int Current, int Removed)
	{
		if(Current == Removed)
			return -1;
		if(Current > Removed)
			return Current - 1;
		return Current;
	}
	bool IsInSkinQueue(const char *pName, int Dummy) const;
	bool IsInSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy) const;
	bool AddSkinQueue(const char *pName, int Dummy);
	bool AddSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy);
	bool AddActiveSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy);
	bool RemoveSkinQueue(const char *pName, int Dummy);
	bool RemoveSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy);
	bool RemoveSkinQueue(const CSkinQueueEntry &Entry, int Dummy);
	bool RemoveActiveSkinQueue(const char *pName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy);
	bool RemoveActiveSkinQueue(const CSkinQueueEntry &Entry, int Dummy);
	void MoveSkinQueueItem(size_t FromIndex, size_t ToIndex, int Dummy);
	void MoveActiveSkinQueueItem(size_t FromIndex, size_t ToIndex, int Dummy);
	// 随机重排后仍指向原来的完整条目，避免排序顺带换肤。
	static int ShuffleSkinQueueEntries(std::vector<CSkinQueueEntry> &Queue, int CurrentIndex, uint32_t Seed)
	{
		if(Queue.empty())
			return 0;
		CurrentIndex = std::clamp(CurrentIndex, 0, (int)Queue.size() - 1);
		const CSkinQueueEntry Current = Queue[CurrentIndex];
		std::mt19937 Generator(Seed);
		std::shuffle(Queue.begin(), Queue.end(), Generator);
		return (int)std::distance(Queue.begin(), std::find(Queue.begin(), Queue.end(), Current));
	}
	bool ShuffleSkinQueue(int Dummy);
	bool ApplySkinQueueIndex(size_t QueueIndex, int Dummy);
	bool RandomSkinQueueIndex(int Dummy);
	void TrimSkinQueueToLimit(int Dummy);
	void TrimActiveSkinQueueToLimit(int Dummy);
	bool AddSkinQueuePresetFromCurrent(int Dummy);
	enum class ESkinQueuePresetNameError
	{
		NONE,
		EMPTY,
		DUPLICATE,
		LIMIT
	};
	ESkinQueuePresetNameError ValidateSkinQueuePresetName(const char *pName, int PresetIndex) const;
	bool CreateNamedSkinQueuePreset(const char *pName, int Dummy);
	bool SaveSkinQueueToAppliedPreset(int Dummy);
	bool RenameSkinQueuePreset(size_t PresetIndex, const char *pName, int Dummy);
	void ClearSkinQueue(int Dummy);
	bool ApplySkinQueuePreset(size_t PresetIndex, int Dummy);
	bool RemoveSkinQueuePreset(size_t PresetIndex, int Dummy);

	void RandomizeSkin(int Dummy);

	const char *SkinPrefix() const;
	bool HasEventSkinPrefix() const;

	static bool IsSpecialSkin(const char *pName);
	/**
	 * Vanilla skins ship with the client and must use a local container; every other
	 * name may be downloaded. Kept inline so unit tests can cover it without linking
	 * skins.cpp.
	 */
	static CSkinContainer::EType PreferredContainerType(const char *pName)
	{
		for(const char *pVanillaSkin : VANILLA_SKINS)
		{
			if(str_comp(pName, pVanillaSkin) == 0)
				return CSkinContainer::EType::LOCAL;
		}
		return CSkinContainer::EType::DOWNLOAD;
	}

	/**
	 * 扫描到同名皮肤时的来源选择：本地资源高于下载缓存，用户目录高于随包数据。
	 * 只有来源相同时才用混合大小写名称改善显示，避免随包文件因大小写覆盖用户文件。
	 */
	static bool PreferScannedSkin(const char *pExistingName, int ExistingStorageType, int ExistingPriority,
		const char *pNewName, int NewStorageType, int NewPriority)
	{
		if(NewPriority != ExistingPriority)
			return NewPriority > ExistingPriority;
		const bool ExistingFromSave = ExistingStorageType == IStorage::TYPE_SAVE;
		const bool NewFromSave = NewStorageType == IStorage::TYPE_SAVE;
		if(ExistingFromSave != NewFromSave)
			return NewFromSave;
		return !SkinNameHasUpperCase(pExistingName) && SkinNameHasUpperCase(pNewName);
	}
	static bool ShouldRemoveStaleCatalogOnly(bool CatalogOnly, bool HasLoadedSkin, ESkinSource Source, bool Referenced, bool InAnyCatalog)
	{
		return CatalogOnly && !HasLoadedSkin && Source == ESkinSource::UNKNOWN && !Referenced && !InAnyCatalog;
	}

	/**
	 * 本地皮肤按磁盘上的 canonical 名称读取；下载容器仍使用请求名生成缓存身份。
	 */
	static const char *ResolveLoadName(CSkinContainer::EType Type, const char *pName, const CSkinNameIndex &Index)
	{
		if(Type != CSkinContainer::EType::LOCAL)
			return pName;
		const char *pCanonical = Index.Find(pName);
		return pCanonical != nullptr ? pCanonical : pName;
	}

	static int ParseOfficialSkinReleaseDateKey(const char *pDate)
	{
		return qm_skin_catalog::ParseReleaseDateKey(pDate);
	}

private:
	static bool IsVanillaSkin(const char *pName);
	static bool PrepareSkinImage(CImageInfo &Image, int DivX, int DivY, void (*pfnResize)(CImageInfo &, int, int))
	{
		dbg_assert(DivX != 0 && DivY != 0, "Passing 0 to this function is not allowed.");
		const bool WidthBroken = Image.m_Width == 0 || (Image.m_Width % DivX) != 0;
		const bool HeightBroken = Image.m_Height == 0 || (Image.m_Height % DivY) != 0;
		if(!WidthBroken && !HeightBroken)
		{
			return true;
		}
		if(Image.m_Width == 0 || Image.m_Height == 0)
		{
			return false;
		}

		int NewWidth = DivX;
		int NewHeight = DivY;
		if(WidthBroken)
		{
			NewWidth = std::max<int>(HighestBit(Image.m_Width), DivX);
			NewHeight = (NewWidth / DivX) * DivY;
		}
		else
		{
			NewHeight = std::max<int>(HighestBit(Image.m_Height), DivY);
			NewWidth = (NewHeight / DivY) * DivX;
		}
		pfnResize(Image, NewWidth, NewHeight);
		// 缩放后仍须保有 RGBA 格式和目标尺寸才能读取透明度。
		return Image.m_Format == CImageInfo::FORMAT_RGBA &&
		       Image.m_Width == (size_t)NewWidth && Image.m_Height == (size_t)NewHeight;
	}
	static bool MeasureSkinSprite(SSkinMetricPlan &Plan, const CImageInfo &Image, const SSkinSpriteSpec &Sprite, unsigned char AlphaThreshold = 0)
	{
		const int GridPixelsWidth = Image.m_Width / Sprite.m_GridX;
		const int GridPixelsHeight = Image.m_Height / Sprite.m_GridY;
		const int CheckWidth = Sprite.m_W * GridPixelsWidth;
		const int CheckHeight = Sprite.m_H * GridPixelsHeight;
		const int ImgX = Sprite.m_X * GridPixelsWidth;
		const int ImgY = Sprite.m_Y * GridPixelsHeight;
		const size_t Pitch = Image.m_Width * Image.PixelSize();
		int MaxY = -1;
		int MinY = CheckHeight + 1;
		int MaxX = -1;
		int MinX = CheckWidth + 1;

		for(int y = 0; y < CheckHeight; y++)
		{
			for(int x = 0; x < CheckWidth; x++)
			{
				const size_t OffsetAlpha = (y + ImgY) * Pitch + (x + ImgX) * Image.PixelSize() + 3;
				if(Image.m_pData[OffsetAlpha] > AlphaThreshold)
				{
					MaxY = std::max(MaxY, y);
					MinY = std::min(MinY, y);
					MaxX = std::max(MaxX, x);
					MinX = std::min(MinX, x);
				}
			}
		}

		Plan.m_MaxWidth = CheckWidth;
		Plan.m_MaxHeight = CheckHeight;
		if(MaxX < 0 || MaxY < 0)
		{
			Plan.m_Width = 1;
			Plan.m_Height = 1;
			Plan.m_OffsetX = 0;
			Plan.m_OffsetY = 0;
			return false;
		}

		Plan.m_Width = std::clamp((MaxX - MinX) + 1, 1, CheckWidth);
		Plan.m_Height = std::clamp((MaxY - MinY) + 1, 1, CheckHeight);
		Plan.m_OffsetX = std::clamp(MinX, 0, CheckWidth - 1);
		Plan.m_OffsetY = std::clamp(MinY, 0, CheckHeight - 1);
		return true;
	}

	static void MergeSkinMetricPlans(SSkinMetricPlan &Plan, const SSkinMetricPlan &Other)
	{
		const int MinX = std::min(Plan.m_OffsetX, Other.m_OffsetX);
		const int MinY = std::min(Plan.m_OffsetY, Other.m_OffsetY);
		const int MaxX = std::max(Plan.m_OffsetX + Plan.m_Width, Other.m_OffsetX + Other.m_Width);
		const int MaxY = std::max(Plan.m_OffsetY + Plan.m_Height, Other.m_OffsetY + Other.m_Height);

		Plan.m_OffsetX = MinX;
		Plan.m_OffsetY = MinY;
		Plan.m_Width = MaxX - MinX;
		Plan.m_Height = MaxY - MinY;
		Plan.m_MaxWidth = std::max(Plan.m_MaxWidth, Other.m_MaxWidth);
		Plan.m_MaxHeight = std::max(Plan.m_MaxHeight, Other.m_MaxHeight);
	}

	/**
	 * Names of all vanilla and special skins.
	 *
	 * The names have to be in lower case for efficient comparison.
	 */
	constexpr static const char *VANILLA_SKINS[] = {"bluekitty", "bluestripe", "brownbear",
		"cammo", "cammostripes", "coala", "default", "limekitty",
		"pinky", "redbopp", "redstripe", "saddo", "toptri",
		"twinbop", "twintri", "warpaint", "x_ninja", "x_spec"};

	class CSkinLoadJob : public CAbstractSkinLoadJob
	{
	public:
		CSkinLoadJob(CSkins *pSkins, const char *pName, int StorageType);

	protected:
		void Run() override;

	private:
		CSkins *m_pSkins;
		int m_StorageType;
	};

	struct SSkinListSnapshotEntry
	{
		std::string m_Name;
		std::optional<CSkinListEntry::SColorKey> m_ColorKey;
		bool m_SelectedMain = false;
		bool m_SelectedDummy = false;
		bool m_Favorite = false;
		bool m_NotFound = false;
		bool m_Special = false;
		bool m_ForceShowNotFound = false;
		int m_OfficialReleaseDate = 0;
		time_t m_LastModified = 0;
	};

	class CSkinListPlanJob : public IJob
	{
	public:
		CSkinListPlanJob(std::vector<SSkinListSnapshotEntry> vEntries, std::string Filter, int Generation, int SortMode);

		struct SResult
		{
			int m_Generation = 0;
			int m_UnfilteredCount = 0;
			SSettingsSkinListPlan m_Plan;
			std::string m_Filter;
		};

		SResult TakeResult() { return std::move(m_Result); }

	protected:
		void Run() override;

	private:
		std::vector<SSkinListSnapshotEntry> m_vEntries;
		std::string m_Filter;
		int m_SortMode = 0;
		SResult m_Result;
	};

	class CSkinDirectoryScanJob : public IJob
	{
	public:
		CSkinDirectoryScanJob(IStorage *pStorage);

		struct SResult
		{
			struct SEntry
			{
				std::string m_Name;
				CSkinContainer::EType m_Type = CSkinContainer::EType::LOCAL;
				int m_StorageType = IStorage::TYPE_ALL;
				time_t m_LastModified = 0;
			};
			std::vector<SEntry> m_vEntries;
		};

		SResult TakeResult() { return std::move(m_Result); }

	protected:
		void Run() override;

	private:
		static int ScanCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser);
		void ScanDirectory(const char *pDirectory, CSkinContainer::EType Type);

		IStorage *m_pStorage;
		SResult m_Result;
		CSkinContainer::EType m_CurrentScanType = CSkinContainer::EType::LOCAL;
		std::unordered_map<std::string, size_t> m_EntryByKey;
	};

	struct SSkinCatalogSource
	{
		std::string m_Url;
		std::string m_CachePath;
		qm_skin_catalog::EFormat m_Format = qm_skin_catalog::EFormat::DIRECTORY_HTML;
		ESkinSourceMask m_DisplaySources = ESkinSourceMask::NONE;
		ESkinSourceMask m_RequestSources = ESkinSourceMask::NONE;
	};

	struct SSkinCatalogSnapshot
	{
		bool m_Loaded = false;
		std::optional<SHA256_DIGEST> m_ContentHash;
		qm_skin_catalog::TEntryMap m_Entries;
	};

	// 目录解析（DDNet JSON / DDStats / directory HTML）在主线程外完成；
	// 结果只在主线程发布，避免 HTTP 完成那一帧出现 10ms+ 的解析停顿。
	class CSkinCatalogParseJob : public IJob
	{
	public:
		CSkinCatalogParseJob(SSkinCatalogSource Source, std::vector<unsigned char> vData);

		SSkinCatalogSnapshot TakeSnapshot() { return std::move(m_Snapshot); }
		bool Success() const { return m_Success; }

	protected:
		void Run() override;

	private:
		SSkinCatalogSource m_Source;
		std::vector<unsigned char> m_vData;
		SSkinCatalogSnapshot m_Snapshot;
		bool m_Success = false;
	};

	struct SSkinCatalogRuntime
	{
		SSkinCatalogSource m_Source;
		SSkinCatalogSnapshot m_Snapshot;
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<CSkinCatalogParseJob> m_pParseJob;
		bool m_RequestIssued = false;
	};

	static bool PrepareSkinData(const char *pName, CSkinLoadData &Data);
	static bool ParseSkinCatalogData(const SSkinCatalogSource &Source, const void *pFileData, size_t FileSize, SSkinCatalogSnapshot &Snapshot);
	void LoadSkinFinish(CSkinContainer *pSkinContainer, CSkinLoadData &Data);
	bool BeginSkinPreviewUpload(CSkinContainer *pSkinContainer, CSkinLoadData &&Data);
	bool UploadNextSkinPreviewSprite(CSkinContainer *pSkinContainer, size_t *pPreparedBytes = nullptr);
	void FinishSkinPreviewUpload(CSkinContainer *pSkinContainer);
	void DiscardSkinPreviewUpload(CSkinContainer *pSkinContainer);
	void LoadSkinDirect(const char *pName);
	const CSkinContainer *FindPrefixedContainer(const std::string &Name, bool RequestLoad);
	const CSkinContainer *FindContainerImpl(const char *pName, bool RequestLoad = true);
	const CSkinContainer *FindValidatedContainer(const char *pName, const std::string &Key, bool RequestLoad);
	static int SkinScan(const char *pName, int IsDir, int StorageType, void *pUser);

	void UpdateUnloadSkins(CSkinLoadingStats &Stats);
	void UpdateDeviceMemoryBudget(bool TeeSettingsActive);
	size_t DeviceSkinSourceBytesBudget(size_t ConfiguredBudgetBytes) const;
	int DeviceLoadedSkinLimit(int ConfiguredLimit, size_t SourceBytesBudget) const;
	void UnloadLoadedSkinTextures(CSkinContainer *pSkinContainer);
	void QueueSkinTexturesUnloaded(const char *pSkinName);
	bool CatalogOnlySkinReferenced(const CSkinContainer *pSkinContainer) const;
	void RemoveSkinContainer(const char *pSkinName);
	bool ReclaimBackgroundSkinForPriorityRequest(const char *pRequesterName, int CountFuseLimit);
	void ReleaseSettingsSkinRequest(const char *pSkinName);
	void ReleaseSettingsSkinLoadRequests();
	bool SkinNameInActiveUse(const char *pSkinName) const;
	void FlushSkinSourcesSave(std::chrono::nanoseconds Now);
	const std::vector<std::string> &SettingsSkinNameSnapshot(const std::list<std::string> &Names, bool Reverse = false);
	void UpdateStartLoading(CSkinLoadingStats &Stats);
	void UpdateSkinDownloads(CSkinLoadingStats &Stats);
	std::unique_ptr<CQmSkinDownloadSession> TryCreateTrackedSkinDownloadSession(const CSkinContainer *pSkinContainer);
	std::vector<std::string> m_vSkinDownloadNames;
	CQmSkinCacheWrites m_SkinCacheWrites;
	const char *CanonicalSkinName(const char *pName) const
	{
		const char *pCanonical = m_SkinNameIndex.Find(pName);
		return pCanonical == nullptr ? pName : pCanonical;
	}
	void UpdateFinishLoading(CSkinLoadingStats &Stats, std::chrono::nanoseconds StartTime, std::chrono::nanoseconds MaxTime);
	void CollectUnresolvedSkins();
	size_t LoadedSkinLimit() const;
	void QueueSkinDirectoryScanJob();
	void ProcessSkinDirectoryScanJob();
	void BuildSkinCatalogSources();
	void LoadSkinCatalogCaches();
	bool LoadSkinCatalogCache(SSkinCatalogRuntime &Catalog);
	bool ParseSkinCatalog(const SSkinCatalogSource &Source, const void *pFileData, size_t FileSize, SSkinCatalogSnapshot &Snapshot) const;
	void PublishSkinCatalog(SSkinCatalogRuntime &Catalog, SSkinCatalogSnapshot &&Snapshot);
	void QueueSkinCatalogRequests();
	void ProcessSkinCatalogRequests();
	void RefreshSkinCatalogSourceMasks();
	void ProcessPendingSkinCatalogEntries();
	qm_skin_catalog::SSourceMasks CatalogSourcesForKey(const std::string &Key) const;
	void ApplyCatalogSources(CSkinContainer *pSkinContainer) const;
	bool SkinListSourcesPending() const;
	bool SkinListFilterCurrent() const;
	bool SkinListPlanQueryCurrent() const;
	void RecordSkinSource(CSkinContainer *pSkinContainer, ESkinSource Source);
	void QueueSkinListPlanJob();
	void ProcessSkinListPlanJob();
	void ApplySkinListPlan(std::vector<SSettingsSkinListEntry> &&vPlannedEntries, int UnfilteredCount);
	bool MergeSkinListEntries();
	void FinishSkinListMaterialization();
	CSkinListEntry MakeSkinListEntry(const CSkinContainer *pSkinContainer, const CSkinListEntry::SColorKey &ColorKey) const;
	CSkinListEntry MakeSkinListEntry(const SSettingsSkinListEntry &PlannedEntry, const CSkinContainer *pSkinContainer) const;

	static void ConAddFavoriteSkin(IConsole::IResult *pResult, void *pUserData);
	static void ConRemFavoriteSkin(IConsole::IResult *pResult, void *pUserData);
	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);
	static void ConRecentSkin(IConsole::IResult *pResult, void *pUserData);
	static void ConfigSaveRecentSkinsCallback(IConfigManager *pConfigManager, void *pUserData);
	void OnConfigSave(IConfigManager *pConfigManager);
	static void ConAddSkinQueue(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDummySkinQueue(IConsole::IResult *pResult, void *pUserData);
	static void ConAddSkinQueueEx(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDummySkinQueueEx(IConsole::IResult *pResult, void *pUserData);
	static void ConRandomSkinQueue(IConsole::IResult *pResult, void *pUserData);
	static void ConRandomDummySkinQueue(IConsole::IResult *pResult, void *pUserData);
	static void ConAddSkinQueuePreset(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDummySkinQueuePreset(IConsole::IResult *pResult, void *pUserData);
	static void ConAddSkinQueuePresetItem(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDummySkinQueuePresetItem(IConsole::IResult *pResult, void *pUserData);
	static void ConAddSkinQueuePresetItemEx(IConsole::IResult *pResult, void *pUserData);
	static void ConAddDummySkinQueuePresetItemEx(IConsole::IResult *pResult, void *pUserData);
	static void ConAppliedSkinQueuePreset(IConsole::IResult *pResult, void *pUserData);
	static void ConfigSaveQueueCallback(IConfigManager *pConfigManager, void *pUserData);
	void OnQueueConfigSave(IConfigManager *pConfigManager);
	static void ConchainRefreshSkinList(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	void UpdateSkinQueue(std::chrono::nanoseconds Now, int Dummy);
	void SyncSkinQueueFromMapPlayers(int Dummy);
	void ApplySkinQueueCurrent(int Dummy);
	void ClampSkinQueueIndex(int Dummy);
	void PrepareSkinQueueEdit(int Dummy, int Applied);
	bool AddSkinQueuePreset(const char *pName, int Dummy);
	bool AddSkinQueuePresetItem(int PresetIndex, const char *pSkinName, int Dummy);
	bool AddSkinQueuePresetItem(int PresetIndex, const char *pSkinName, bool UseCustomColor, int ColorBody, int ColorFeet, int Dummy);
	bool AddSkinQueueImpl(const CSkinQueueEntry &Entry, int Dummy);
	bool RemoveSkinQueueImpl(const CSkinQueueEntry &Entry, int Dummy);

	friend class CSkinProfiles;

	std::unordered_map<std::string, std::unique_ptr<CSkinContainer>, SSkinNameHash, SSkinNameEqual> m_Skins;
	CSkinNameIndex m_SkinNameIndex;
	CManagedSkinNames m_ManagedSkinNames;
	CSkinSourceRegistry m_SkinSources;
	std::unordered_map<std::string, std::pair<std::string, time_t>, SSkinNameHash, SSkinNameEqual> m_VerifiedSkinCacheUrls;
	std::unordered_set<std::string> m_SkinNotFoundKeys;
	bool m_HasInitialSkinDirectoryScan = false;
	std::optional<std::chrono::nanoseconds> m_ContainerUpdateTime;
	CSkinLoadingStats m_LoadingStats;
	CQmSkinUploadFrameBudget m_SkinUploadFrameBudget;
	CQmSkinSourceBytesTracker m_SkinSourceBytes;
	CUnresolvedSkinScanState m_UnresolvedSkinScanState;
	std::vector<std::string> m_vSkinsUnresolvedThisFrame;
	std::vector<std::string> m_vSkinsTexturesUnloadedThisFrame;
	/**
	 * Sorted from most recently to least recently used. Must be kept synchronized with the skin containers.
	 * Contains prioritized skins in pending/loading/loaded states so visible items can be started and finished first.
	 */
	std::list<std::string> m_SkinsUsageList;
	std::list<std::string> m_SkinsBackgroundList;

	CSkinList m_SkinList;
	std::shared_ptr<CSkinDirectoryScanJob> m_pSkinDirectoryScanJob;
	std::shared_ptr<CSkinListPlanJob> m_pSkinListPlanJob;
	std::vector<SSkinCatalogRuntime> m_vSkinCatalogs;
	uint64_t m_CatalogRevision = 1;
	std::vector<qm_skin_catalog::SEntry> m_vPendingSkinCatalogEntries;
	size_t m_SkinCatalogMergeCursor = 0;
	std::vector<CSkinListEntry> m_vPendingSkinListEntries;
	int m_SkinListPlanGeneration = 0;
	std::vector<CSkinDirectoryScanJob::SResult::SEntry> m_vPendingSkinDirectoryEntries;
	size_t m_SkinDirectoryMergeCursor = 0;
	std::set<std::string> m_Favorites;
	CQmRecentTeeSkins m_RecentSkins;
	std::array<std::vector<CSkinQueueEntry>, NUM_DUMMIES> m_aSkinQueue;
	std::vector<CSkinQueuePreset> m_vSkinQueuePresets;
	std::array<int, NUM_DUMMIES> m_aAppliedSkinQueuePresetIndex = {};
	std::array<bool, NUM_DUMMIES> m_aSkinQueuePresetIdentityKnown = {};
	std::array<bool, NUM_DUMMIES> m_aSkinQueueDirty = {};
	std::array<CQmSkinQueueRotation, NUM_DUMMIES> m_aSkinQueueRotation;
	bool m_RestoringSkinQueues = true;

	CSkin m_PlaceholderSkin;
	char m_aEventSkinPrefix[MAX_SKIN_LENGTH];
	uint64_t m_SettingsSourceUploadsCompleted = 0;
	uint64_t m_SettingsSourceLoadsCompleted = 0;
	CSettingsResourcePreviewUploadScheduler m_SettingsSkinPreviewUploadScheduler;
	uint64_t m_SettingsSourceLoadsAtLastStartLoading = 0;
	uint64_t m_SettingsSourceUploadsAtLastControllerFrame = 0;
	uint64_t m_SettingsSourceLoadsAtLastControllerFrame = 0;
	int m_SettingsBackgroundLoadingWindowLimit = 0;
	int m_SettingsBackgroundWindowHealthyFrames = 0;
	SSettingsTeeVisibleSnapshot m_SettingsTeeVisibleSnapshot;
	CSettingsSkinLoadViewport m_SettingsLoadViewport;
	SSettingsSourceAdmissionTelemetry m_SettingsSourceAdmissionTelemetry;
	SSettingsSkinThroughputControllerState m_SettingsThroughputControllerState;
	SSettingsSkinThroughputControllerOutput m_SettingsThroughputControllerOutput;
	IGraphics::SDeviceMemoryBudget m_SettingsDeviceMemoryBudget;
	int64_t m_SettingsDeviceMemoryBudgetLastQueryNs = 0;
	int m_SettingsDeviceLoadedSkinLimit = 0;
	bool m_SettingsDeviceMemoryBudgetAvailable = false;
	bool m_SettingsDeviceMemoryConstrained = false;
	bool m_SettingsTeePageActiveLastUpdate = false;
	bool m_SkinSourcesSavePending = false;
	std::shared_ptr<CSkinSourceSaveJob> m_pSkinSourcesSaveJob;
	std::optional<std::chrono::nanoseconds> m_SkinSourcesSaveLast;
	bool m_SkinListRefreshPending = false;
	std::optional<std::chrono::nanoseconds> m_SkinListRefreshDirtyAt;
	std::chrono::nanoseconds m_SettingsFinalizeTimeBudget = std::chrono::milliseconds(1);
	std::vector<std::string> m_vSettingsSkinNameSnapshot;
	std::vector<uint8_t> m_vSettingsSkinLoadRanks;

	/**
	 * Maximum number of skins to process per frame in UpdateFinishLoading.
	 * This limit prevents frame stuttering caused by uploading too many textures at once.
	 * Each skin requires approximately 14 texture uploads (7 original + 7 colorable).
	 */
	static constexpr int MAX_SKINS_PER_FRAME = 12;

	ESkinProcessResult ProcessSkinContainer(CSkinContainer *pSkinContainer, CSkinLoadingStats &Stats,
		int &SkinsProcessedThisFrame, std::chrono::nanoseconds StartTime,
		std::chrono::nanoseconds MaxTime);
	ESkinProcessResult DrainSettingsSkinPreviewUpload(CSkinContainer *pSkinContainer, CSkinLoadingStats &Stats,
		int &SkinsProcessedThisFrame, std::chrono::nanoseconds StartTime,
		std::chrono::nanoseconds MaxTime);
};

#endif
