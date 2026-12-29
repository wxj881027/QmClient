// 官方 Rank 影子：从 ddnet.org/watch 的预生成回放里提取指定名次玩家的轨迹，
// 转换成本地 ghost 后加载渲染，让玩家正常跑图时跟随对照（不打断游戏连接）。
//
// 数据来源与官方 watch 页面（https://ddnet.org/watch/）一致：
//   https://ddnet.org/watch/watchable.jsonl   预生成回放索引（地图 + 名次）
//   https://ddnet.org/watch/demos/<file>      回放文件（标准 demo，内嵌地图）
//
// 处理流程：下载索引 -> 按地图/名次查找 -> 下载回放 -> 顺序解析 run 区间轨迹
//           -> 写 ghost 文件 -> 交给 CGhost 加载（出发时自动播放）。
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_H

#include "online_replay_player.h"
#include "rank_demo_manifest.h"
#include "rank_list_controller.h"
#include "rank_replay_seek.h"
#include "rank_view_timeline.h"

#include <base/hash.h>
#include <base/str.h>
#include <base/vmath.h>

#include <engine/console.h>
#include <engine/http.h>
#include <engine/shared/demo.h>
#include <engine/shared/jobs.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/shadow_gun_replay.h>
#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/projectile_data.h>
#include <game/gamecore.h>

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>
class CSnapshot;
struct CTeeRenderInfo;
class CGameWorld;
class CQmRankGhostParseLoadJob;
class CQmRankGhostWriteJob;
class IClient;
class IEngine;
enum class EQmToastKind;
struct CRankGhostTestAccess;

enum ERankGhostTestRequestKind
{
	RANK_GHOST_TEST_REQUEST_HEAD = 0,
	RANK_GHOST_TEST_REQUEST_GET_BOTH,
	RANK_GHOST_TEST_REQUEST_GET_FILE,
};

// 测试接缝：只替换客户端外部边界；默认路径始终走真实 CGameClient/HTTP/存储/引擎。
struct SRankGhostTestHooks
{
	void *m_pUser = nullptr;
	IStorage *m_pStorage = nullptr;
	IHttp *m_pHttp = nullptr;
	IEngine *m_pEngine = nullptr;
	IClient *m_pClient = nullptr;
	void (*m_pEcho)(void *pUser, const char *pMessage) = nullptr;
	void (*m_pToast)(void *pUser, int Kind, const char *pMessage) = nullptr;
	std::unique_ptr<IHttpRequest> (*m_pCreateRequest)(void *pUser, int Kind, const char *pUrl, const char *pFile) = nullptr;
	bool (*m_pGetMapInfo)(void *pUser, char *pName, size_t NameSize, SHA256_DIGEST *pSha, unsigned *pCrc) = nullptr;
	int (*m_pFreeGhostSlots)(void *pUser) = nullptr;
	int (*m_pPublishGhost)(void *pUser, void *pItem) = nullptr;
	void (*m_pUnloadGhost)(void *pUser, int Slot) = nullptr;
	void (*m_pRefreshGhostList)(void *pUser) = nullptr;
	void (*m_pStartRenderGhost)(void *pUser, int Tick) = nullptr;
	int (*m_pLastRaceTick)(void *pUser) = nullptr;
};

namespace qmclient::rank_ghost
{
	// 元数据与回合记录一起交接，切换场次或等待地图时不借用上一次回放的时钟。
	struct SReplayMetadata
	{
		IDemoPlayer::CInfo m_Source;
		bool m_HasRunMarkers;
		CViewRoundStarts m_RoundStarts;

		SReplayMetadata(const IDemoPlayer::CInfo &Source, bool Imported) :
			m_Source(Source), m_HasRunMarkers(!Imported && Source.m_NumTimelineMarkers >= 2)
		{
		}

		int FirstTick() const { return m_HasRunMarkers ? m_Source.m_aTimelineMarkers[0] : m_Source.m_FirstTick; }

		std::optional<int> RoundProbeTick() const
		{
			const int Start = FirstTick();
			if(Start < 0 || Start >= m_Source.m_LastTick)
				return std::nullopt;
			// SetPos 要求传入目标快照的下一刻。
			return Start + 1;
		}

		void RecordRoundStart(int Tick, int Start, bool MetadataOnly)
		{
			// 缓存只取起跑时的相位，跳转预读到的后续回合不能覆盖它。
			if(!MetadataOnly || Tick <= FirstTick())
				m_RoundStarts.Record(Tick, Start);
		}
	};

	// 旧版多轨影子放在直属子目录里。清理范围必须留在旧缓存目录内。
	inline void CleanupLegacyGhosts(IStorage &Storage, const char *pDir)
	{
		const auto CleanDirectory = [&Storage](const std::string &Directory, bool CollectChildren) {
			struct SEntries
			{
				bool m_CollectChildren;
				std::vector<std::string> m_vFiles;
				std::vector<std::string> m_vChildren;
			};
			SEntries Entries{CollectChildren, {}, {}};
			const auto Scan = Storage.ListDirectoryChecked(
				IStorage::TYPE_SAVE, Directory.c_str(), [](const char *pName, int IsDir, int, void *pUser) {
					auto &Result = *static_cast<SEntries *>(pUser);
					if(IsDir)
					{
						if(Result.m_CollectChildren && str_comp(pName, ".") != 0 && str_comp(pName, "..") != 0)
							Result.m_vChildren.emplace_back(pName);
					}
					else if(str_endswith(pName, ".gho"))
						Result.m_vFiles.emplace_back(pName);
					return 0;
				},
				&Entries);
			if(Scan != EFsListDirectoryResult::SUCCESS)
				return std::vector<std::string>{};
			for(const std::string &Name : Entries.m_vFiles)
				Storage.RemoveFile((Directory + "/" + Name).c_str(), IStorage::TYPE_SAVE);
			return std::move(Entries.m_vChildren);
		};

		const std::string Directory(pDir);
		for(const std::string &Child : CleanDirectory(Directory, true))
			CleanDirectory(Directory + "/" + Child, false);
	}
}

class CRankGhost : public CComponent, private COnlineReplayPlayer::ISource
{
public:
	// 查看模式状态快照（供计分板控制条等 UI 读取）
	struct SViewState
	{
		bool m_Active = false;
		bool m_Playing = false;
		float m_Progress = 0.0f; // [0, 1]
		float m_CurSeconds = 0.0f;
		float m_TotalSeconds = 0.0f;
		bool m_Finished = false;
		float m_FinishSeconds = 0.0f;
		// 终点成绩差值（回放里 SV_RACEFINISH / SV_DDRACETIME 的真实值，单位秒）；
		// false = 回放没有带到差值，HUD 只显示成绩
		bool m_HasFinishDiff = false;
		float m_FinishDiffSeconds = 0.0f;
		bool m_FinishIsRecord = false;
		// 最近一次检查点差值（与原生 HUD 的 m_TimeCpDiff 同语义，单位秒）
		bool m_HasCpDiff = false;
		float m_CpDiffSeconds = 0.0f;
		float m_CpDiffAgeSeconds = 0.0f;
	};
	// 回放时主选手的状态（来自源 demo 快照；只在内存中重建）。
	struct SViewHudState
	{
		int m_Tick = 0;
		int m_X = 0;
		int m_Y = 0;
		int m_Health = 0;
		int m_Armor = 0;
		int m_Ammo = 0;
		int m_Weapon = 0;
		int m_Jumped = 0;
		bool m_HasExtendedData = false;
		int m_Flags = 0;
		int m_JumpedTotal = -1;
		int m_Jumps = 0;
		int m_NinjaActivationTick = -1;
		int m_FreezeEnd = 0;
	};

	CRankGhost();
	~CRankGhost() override;

	int Sizeof() const override { return sizeof(*this); }

	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnRender() override;
	void OnMapLoad() override;
	void OnReset() override;
	void OnShutdown() override;
	void OnGhostsUnloaded();
	void OnGhostLoaded(const char *pStoragePath, int Slot);
	void OnGhostUnloaded(int Slot);

	// 供菜单按钮调用：请求当前地图的官方 rank 影子
	void RequestCurrentMapGhost(int Rank = 1);

	// ===== 地图回放页面接口 =====
	const qmclient::rank_demo::SListSnapshot &ReplayList(const char *pMap, const char *pQuery, const qmclient::rank_demo::SSortState &Sort, const qmclient::rank_demo::SListSelection &Selection);
	const qmclient::rank_demo::SEntry *ViewedRun() const { return IsViewModeActive() && m_LoadedRun ? &*m_LoadedRun : nullptr; }
	bool HasAdjacentRun() const { return ViewedRun() && !m_NextRun.empty(); }
	void SwitchRun(int Direction);
	void LocateView();

	// 清单加载状态（页面据此显示加载中/失败）
	enum class EManifestState
	{
		UNKNOWN,
		LOADING,
		READY,
		FAILED,
	};
	EManifestState ManifestState() const;
	// 幂等：清单缺失或过期时自动拉取（不打断进行中的任务）
	// Force=true 用于显式用户请求：跳过失败冷却，立即重试。
	void EnsureManifest(bool Force = false);
	// 强制重新拉取清单（显式刷新操作，可打断当前任务）
	void RefreshManifest();
	// 收集指定地图与名次的条目：同一 demo 的多条成员记录合并为一条，solo 在前
	std::vector<qmclient::rank_demo::SEntry> CollectRankEntries(const char *pMap, int Rank) const;
	// 全清单搜索：按地图名子串（大小写不敏感）匹配指定名次的条目，按 demo 去重。
	// 这里不截断结果数：排序必须作用于全部匹配项，展示条数由界面排序后截取。
	std::vector<qmclient::rank_demo::SEntry> CollectSearchEntries(const char *pQuery, int Rank) const;
	// 创建 QmClient rank 回放缓存目录（层级创建，可安全重复调用）
	static void EnsureFolders(IStorage *pStorage);
	// 按 manifest 的 demo 文件名请求：下载并转换为影子（不退出服务器）
	void RequestGhostForDemo(const char *pDemoName);
	// 卸载当前加载的 rank 影子（qm_rank_ghost_off 的编程接口）
	void RequestGhostOff();
	// 按 manifest 的 demo 文件名仅下载回放到缓存（供回放播放/分享）
	void RequestDemoDownload(const char *pDemoName);
	bool IsDemoDownloadQueued(const char *pDemoName) const;
	// 影子转换/加载主任务是否进行中（并行回放下载由 HasDemoDownload 单独表达）
	bool IsBusy() const;
	// 是否存在排队/下载/校验中的回放下载任务
	bool HasDemoDownload() const { return !m_vDemoDownloads.empty(); }
	// 当前任务的进度描述（下载/转换百分比）；空闲时返回 false
	bool DescribeTask(char *pBuf, size_t BufSize) const;

	// 条目级任务进度：列表行据此显示下载/转换进度条。
	// 返回 false 表示当前任务不属于该条目；Phase 为 NONE 时 Percent 无意义。
	enum class EEntryTaskPhase
	{
		NONE,
		DOWNLOAD,
		CONVERT,
	};
	bool EntryTaskProgress(const qmclient::rank_demo::SEntry &Entry, EEntryTaskPhase &Phase, int &Percent) const;

	// ===== 查看模式：影子按独立时间线播放（游戏内 demo 播放器，不与跑图同步） =====
	// 请求加载该 demo 的影子并直接进入查看模式；已加载时直接切换
	void RequestGhostViewForDemo(const char *pDemoName);
	// 快速练习 /pg 保存的影子组：加载组内所有轨 + events.qmevt，进入同一套查看模式。
	// 没有源 demo（练习是客户端分叉世界），播放效果与 Rank 1 完全一致。
	bool ViewPracticeGroup(const char *pGroupDir);
	void ImportDemo(const char *pFilename, int StorageType = IStorage::TYPE_ALL_OR_ABSOLUTE);
	bool ViewGhostFile(const char *pFilename);
	bool IsViewModeActive() const;
	// 当前查看模式是否带源 demo（Rank 1 回放）；练习影子组与独立影子文件没有源 demo，归入影子回放。
	bool ViewIsRankReplay() const;
	IDemoPlayer *ViewPlayer() { return &m_ViewPlayer; }
	// 查看模式下的开关状态画布：进入时复制一份服务器世界的开关，回放时间线只改
	// 这一份。非查看模式返回 nullptr，调用方回落到可玩时间线的权威开关。
	std::vector<SSwitchers> *ViewSwitchers() { return m_ViewSwitchersActive && IsViewModeActive() ? &m_vViewSwitchers : nullptr; }
	// 影子机关世界：只读几何，不接受 tick、不写共享碰撞。
	CGameWorld *ViewMechanismWorld() const;
	// 回放当前开关状态所属的录制队伍；无记录时返回 -1。
	struct SRecordedItem
	{
		int m_Id;
		std::variant<CProjectileData, CLaserData, CPickupData> m_Data;
	};
	bool HasRecordedWorld() const { return IsViewModeActive() && !m_RecordedWorld.m_vFrames.empty(); }
	std::span<const SRecordedItem> ViewRecordedItems(int Tick) const;
	bool GetViewHudState(SViewHudState &Out) const;
	int ViewSwitchTeam() const { return IsViewModeActive() ? m_ViewSwitchTeam : -1; }
	// 影子里最近的可被机关拖拽命中的 Tee；用于补全只读世界的拖拉光束。
	bool ViewDraggerTarget(vec2 Pos, vec2 *pTarget, bool IgnoreWalls) const;
	// 影子机关炮的只读等离子球，仅供渲染。
	const std::vector<qm_shadow_gun::SPlasma> &ViewPlasmas() const { return m_vViewPlasmas; }
	uint64_t ViewGeneration() const { return m_ViewGeneration; }
	std::optional<SDemoSliceSegment> ViewDemoBounds() const { return m_ViewDemoBounds; }
	std::shared_ptr<const void> ViewDemoSourceOwner() const;
	bool ViewMemberRenderInfo(int Index, CTeeRenderInfo *pInfo) const;
	bool ViewMemberPosition(int Index, vec2 *pPosition) const;
	// 回放成绩 HUD 状态快照（false = 当前无可用播放状态）
	bool GetViewState(SViewState &Out) const;
	// 退出查看模式：影子保持加载，恢复跑图同步模式
	void ViewStop();
	// ===== 旁观模式成员面板：列出虚影成员并锁定镜头跟随 =====
	// 成员顺序与多轨缓存文件顺序一致（00 = 主选手）
	int ViewSelectedMember() const { return m_ViewSelected; }
	void ViewSelectMember(int Index);
	bool ViewMultiMemberSelected(int Index) const { return Index >= 0 && m_ViewMembers.Selected(Index); }
	void ViewToggleMultiMember(int Index)
	{
		if(Index >= 0)
			m_ViewMembers.Toggle(Index);
	}
	// 查看模式相机：跟随选中成员 / 自由视角（镜头停在原地）/ 多人同框（框住全部成员并自动缩放）
	enum class EViewCameraMode
	{
		MEMBER,
		FREE,
		ALL_MEMBERS,
	};
	EViewCameraMode ViewCameraMode() const { return m_ViewCameraMode; }
	void ViewSetCameraMode(EViewCameraMode Mode);
	// 多人同框：自动取景之外的用户倍率（单位=zoom 档位，正=放大）。
	// 语义对齐 DDNet multiview 的 personal zoom：自动取景负责框住全部成员，
	// 用户倍率叠加其上，使 zoom+/- 在自动取景模式下仍然可用
	float ViewZoomPersonal() const { return m_ViewZoomPersonal; }
	void ViewAdjustZoomPersonal(float DeltaSteps);
	void ViewSetZoomPersonal(float Steps);
	// 多人同框：全部已加载成员的包围盒（中心 + 尺寸）；false = 无可用成员
	bool ViewFocusAllMembers(vec2 *pCenter, vec2 *pSize) const;
	// 自由视角：以鼠标增量平移相机（查看面板打开时由光标驱动）
	bool ViewFreeCameraCenter(vec2 *pOut) const;
	void ViewFreeCameraPan(float Dx, float Dy);
	// 查看模式下的成员数量（与已加载影子槽位一致）；非查看模式为 0
	int ViewMemberCount() const { return IsViewModeActive() ? (int)m_vLoadedSlots.size() : 0; }
	// 成员名字（ghost 文件头的所有者）；Index 越界返回 false
	bool ViewMemberName(int Index, char *pBuf, size_t BufSize) const;
	// 成员录制时的队伍号；未知（旧缓存）返回 false
	bool ViewMemberTeam(int Index, int *pTeam) const;
	// 当前选中成员的插值位置（供镜头跟随）；false = 暂无可用焦点
	bool ViewFocus(vec2 *pOut) const;
	// 是否有影子处于加载激活状态（含查看模式）
	bool IsGhostLoaded() const { return !m_vLoadedSlots.empty(); }
	// 当前加载的影子数量（多轨回放为参与者数）
	int LoadedGhostCount() const { return (int)m_vLoadedSlots.size(); }
	// 属于该条目的已加载数量（多轨组按目录前缀统计，排除玩家自录影子）
	int LoadedGhostCountForEntry(const qmclient::rank_demo::SEntry &Entry) const;
	// 条目缓存状态查询（路径出参返回可读缓存路径）
	bool IsEntryDemoCached(const qmclient::rank_demo::SEntry &Entry, char *pDemoPath, size_t DemoPathSize) const;
	bool IsEntryGhostCached(const qmclient::rank_demo::SEntry &Entry, char *pGhostPath, size_t GhostPathSize) const;
	qmclient::rank_demo::SReplayFiles ReplayFiles(int Index);
	// 该条目的影子是否已加载激活
	bool IsEntryGhostActive(const qmclient::rank_demo::SEntry &Entry) const;
	// 删除该条目的 demo 与 ghost 缓存（激活中的影子会先卸载）
	void DeleteEntryCache(const qmclient::rank_demo::SEntry &Entry);
	// 由条目构建可读的缓存路径：<map>_rank<N>_<kind>_<time>s_<uuid8>.demo/.gho
	static void BuildEntryCachePaths(const qmclient::rank_demo::SEntry &Entry, char *pDemoPath, size_t DemoPathSize, char *pGhostPath, size_t GhostPathSize);

	// QmClient 专属目录：rank 回放相关数据与玩家自有 ghosts/demos 完全分离
	static constexpr const char *RANK1_ROOT = qm_storage::CONTENT_RANK1_DIR;
	static constexpr const char *GHOST_SUBDIR = "ghosts";
	static constexpr const char *DEMO_CACHE_DIR = qm_storage::CONTENT_RANK1_DEMOS_DIR;
	// 旧版本目录（一次性迁移/清理）
	static constexpr const char *LEGACY_GHOST_DIR = "ghosts/rank_ghost";
	static constexpr const char *LEGACY_DEMO_DIR = "demos/rank_ghost";

private:
	friend struct CRankGhostTestAccess;
	SRankGhostTestHooks *m_pTestHooks = nullptr;
	IStorage *Storage() const;
	IHttp *Http() const;
	IEngine *Engine() const;
	IClient *Client() const;
	std::unique_ptr<IHttpRequest> CreateRequest(int Kind, const char *pUrl, const char *pFile);
	void ShowToast(EQmToastKind Kind, const char *pMessage);
	bool QueryMapInfo(char *pName, size_t NameSize, SHA256_DIGEST &Sha, unsigned &Crc) const;
	int TestFreeGhostSlots() const;
	int PublishPreparedGhost(void *pItem);
	void UnloadGhostSlot(int Slot);
	void StartRenderGhost(int Tick);
	int LastRaceTick() const;

	// watchable.jsonl 中的一条预生成回放记录（解析实现与 demo 浏览器共用）
	using SEntry = qmclient::rank_demo::SEntry;

	enum class EStage
	{
		IDLE,
		COPY_DEMO,
		FETCH_DEMO,
		PARSE,
		// CDemoPlayer::Load/ScanFile 在后台工作线程执行
		PARSE_LOADING,
		// ghost 文件与时间线 sidecar 写出在后台工作线程执行
		PARSE_WRITING,
		// ghost 文件读取/解压与查看时间线读取在后台工作线程执行
		GHOST_LOADING,
		// 下载完成后解压/校验在后台工作线程执行
		DEMO_VALIDATING,
		// 仅下载回放（Rank 1 页面的“下载回放”动作），完成后不解析
		FETCH_DEMO_ONLY,
	};

	// 本次请求的目标：按地图名次自动挑选，或按 manifest 的 demo 名精确匹配
	enum class EPendingMode
	{
		GHOST,
		DEMO_ONLY,
	};

	// 解析期间的状态，定义在 cpp（避免头文件依赖 ghost/snapshot 数据结构）
	struct SParseState;
	struct SDemoImport;
	std::shared_ptr<SDemoImport> m_pImport;
	std::shared_ptr<SDemoImport> m_pLoadedImport;
	void UpdateImport();

	static constexpr const char *MANIFEST_URL = "https://ddnet.org/watch/watchable.jsonl";
	static constexpr const char *DEMO_URL_PREFIX = "https://ddnet.org/watch/demos";

	// 本次请求
	std::string m_PendingMap;
	int m_PendingRank = 1;
	// 按 manifest 的 demo 名精确请求时非空（优先于地图名次匹配）
	std::string m_PendingDemo;
	EPendingMode m_PendingMode = EPendingMode::GHOST;
	// 命令可能在 autoexec / 客户端初始化早期执行，此时不触碰网络与聊天组件，
	// 只登记请求，实际任务在主循环里启动
	bool m_StartPending = false;
	bool m_UnloadPending = false;
	std::string m_PendingNotify;
	// 仅下载回放的任务与影子转换任务解耦：转换仍走上面的单状态机，回放下载
	// 可以多条并行，不再因为另一个下载或转换占用主状态机而排队等待。
	struct SDemoDownloadTask
	{
		std::string m_Demo;
		char m_aDemoStoragePath[IO_MAX_PATH_LENGTH] = "";
		char m_aCandidatePath[IO_MAX_PATH_LENGTH] = "";
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<IJob> m_pValidateJob;
		enum class EPhase
		{
			ENTRY,
			DOWNLOADING,
			VALIDATING,
		};
		EPhase m_Phase = EPhase::ENTRY;
	};
	std::vector<SDemoDownloadTask> m_vDemoDownloads;

	// 索引：Rust 句柄负责过滤/排序，C++ 侧保留物化副本供条目查找与下载/渲染读取。
	qmclient::rank_demo::CManifest m_Manifest;
	std::vector<SEntry> m_vEntries;
	bool m_ManifestLoaded = false;
	// 0 表示磁盘缓存刚载入、尚未向服务端确认；成功后写入当前时间。
	uint64_t m_ManifestGeneration = 0;
	qmclient::rank_demo::CListCache m_ListCache;
	std::optional<SEntry> m_LoadedRun;
	std::string m_PreviousRun;
	std::string m_NextRun;
	void UpdateRunNeighbors();
	int64_t m_ManifestLoadedAt = 0;
	bool m_ManifestFailed = false;
	int64_t m_ManifestFailedAt = 0;
	// 磁盘缓存是否已尝试载入，避免缓存缺失/损坏时每帧重复开任务。
	bool m_ManifestCacheLoadAttempted = false;
	// 与磁盘缓存正文一致的 sha256；用于响应 200 时判断内容是否真的变化。
	SHA256_DIGEST m_ManifestSha256{};
	bool m_ManifestHasSha256 = false;
	// 缓存对应的远端 Last-Modified；HEAD 校验一致时直接复用磁盘缓存。
	int64_t m_ManifestRemoteLastModified = 0;
	bool m_ManifestHasRemoteLastModified = false;
	std::shared_ptr<IHttpRequest> m_pManifestHeadRequest;
	std::shared_ptr<IHttpRequest> m_pManifestRequest;
	// 清单解析与磁盘缓存读取放到后台任务，避免 1 万条 JSON 阻塞主线程。
	std::shared_ptr<IJob> m_pManifestParseJob;
	std::shared_ptr<IJob> m_pManifestLoadJob;

	// 当前阶段输入
	SEntry m_ActiveEntry;
	std::shared_ptr<IHttpRequest> m_pDemoRequest;
	char m_aDemoStoragePath[IO_MAX_PATH_LENGTH] = "";
	char m_aGhostStoragePath[IO_MAX_PATH_LENGTH] = "";
	EStage m_Stage = EStage::IDLE;
	std::shared_ptr<SParseState> m_pParse;
	std::optional<qmclient::rank_ghost::SReplayMetadata> m_PreparedMetadata;
	std::optional<qmclient::rank_ghost::SReplayMetadata> m_LoadedMetadata;
	// 影子文件在后台工作线程读取和预处理，主线程只发布准备好的轨迹。
	std::shared_ptr<IJob> m_pGhostLoadJob;
	enum class EGhostLoadPurpose
	{
		LOOKUP,
		RETRY,
		AFTER_PARSE,
	};
	EGhostLoadPurpose m_GhostLoadPurpose = EGhostLoadPurpose::LOOKUP;
	char m_aPendingGhostOwner[MAX_NAME_LENGTH] = "";
	int m_PendingGhostTimeMs = 0;
	int m_PendingGhostTracks = 0;
	void UpdateGhostLoadStage();
	void CompleteGhostLoadResult(EGhostLoadPurpose Purpose, bool TargetLoaded, bool HaveTimeline);
	void StartGhostTargetLoad(EGhostLoadPurpose Purpose);

	// 已加载的 ghost 槽位与对应存储路径（多轨回放为多条）
	std::vector<int> m_vLoadedSlots;
	std::vector<std::string> m_vLoadedGhostPaths;
	// 与 m_vLoadedSlots 对齐的队伍号；-1 = 旧缓存没有 sidecar
	std::vector<int> m_vLoadedGhostTeams;
	// 当前组/单文件 sidecar 的 basename → 队伍号，RegisterLoadedGhost 时查表
	std::map<std::string, int> m_GhostTeamsByFile;
	// 组加载期间接受的前缀（目录内所有 .gho 都登记）
	char m_aLoadingGroupPrefix[IO_MAX_PATH_LENGTH] = "";
	// 影子已按哪一次跑图（LastRaceTick）对齐过；-1 表示尚未对齐
	int m_LastAlignedRaceTick = -1;
	// ghost 已缓存但地图还没加载时，等待地图出现再加载
	bool m_RetryLoadPending = false;
	int64_t m_RetryLoadDeadline = 0;
	int64_t m_RetryLoadNextAttempt = 0;

	// 查看模式
	COnlineReplayPlayer m_ViewPlayer{*this};
	IDemoPlayer::CInfo m_ViewPlaybackMetadata{};
	std::optional<SDemoSliceSegment> m_ViewDemoBounds;
	uint64_t m_ViewGeneration = 0;
	char m_aViewPlaybackFilename[IO_MAX_PATH_LENGTH] = "";
	char m_aLoadedReplayFilename[IO_MAX_PATH_LENGTH] = "";
	IDemoPlayer::CInfo PlaybackInfo() const override;
	bool PlaybackActive() const override { return IsViewModeActive(); }
	int PlaybackTickSpeed() const override;
	void PlaybackSeek(int Tick) override;
	int PlaybackAdjacentTick(int Tick, IDemoPlayer::ETickOffset Offset) const override;
	void PlaybackSetPlaying(bool Playing) override;
	void PlaybackSetSpeed(float Speed) override;
	const char *PlaybackFilename() const override { return m_aViewPlaybackFilename; }
	IDemoPlayer *PlaybackMetadataReader() const override;
	bool m_ViewMode = false;
	// 回放的开关状态独立存放：服务器世界与练习分支世界都是可玩时间线的权威状态，
	// 回放时间线只改自己的只读画布；主世界与练习机关、命中盒读取
	// GameClient()->PlayableSwitchers()，两边不能共用同一个 vector。
	std::vector<SSwitchers> m_vViewSwitchers;
	bool m_ViewSwitchersActive = false;
	// 影子机关世界与回放开关共用同一条只读时间线。
	std::unique_ptr<CGameWorld> m_pViewMechanismWorld;
	int m_ViewSwitchTeam = -1;
	std::vector<qm_shadow_gun::SGun> m_vViewGuns;
	std::vector<qm_shadow_gun::SPlasma> m_vViewPlasmas;
	int m_ViewGunTick = -1;
	// 旁观面板选中的跟随成员（多轨顺序索引，0 = 主选手）
	int m_ViewSelected = 0;
	COnlineReplayMembers m_ViewMembers;
	// 相机跟随选中成员；关闭为自由视角（相机停在当前位置）
	EViewCameraMode m_ViewCameraMode = EViewCameraMode::MEMBER;
	// 自由视角的相机位置（进入模式时锚定当前镜头，之后随鼠标平移）
	vec2 m_ViewFreeCameraCenter = vec2(0.0f, 0.0f);
	bool m_ViewFreeCameraValid = false;
	// 多人同框的用户倍率（zoom 档位）；离开查看模式时归零，避免影响下一次取景
	float m_ViewZoomPersonal = 0.0f;
	// 用户倍率上限（档位）：约 0.23x ~ 4.3x，防止自动取景被推到极端
	static constexpr float VIEW_ZOOM_PERSONAL_LIMIT = 10.0f;
	// 加载完成后自动进入查看模式（Rank 1 页“画面内回放”）
	bool m_PendingView = false;
	struct SRunSwitch
	{
		vec2 m_Position{};
		qmclient::rank_ghost::SSeekSource m_Source;
		char m_aName[MAX_NAME_LENGTH] = "";
		float m_Speed = 1.0f;
		float m_Zoom = 0.0f;
		bool m_Playing = false;
		EViewCameraMode m_Camera = EViewCameraMode::MEMBER;
	};
	std::optional<SRunSwitch> m_RunSwitch;
	void CancelRunSwitch();
	bool LocateTrack(vec2 Position, const char *pName, int Checkpoint, bool LeadIn, const qmclient::rank_ghost::SSeekContext &Context = {});

	// ===== 查看模式时间线：demo 交互事件与地图开关状态 =====
	// 影子只存了轨迹，demo 浏览器里的交互反馈（锤击/爆炸/伤害指示/世界音效）
	// 和开关类机关的表现都来自快照。解析时按 tick 顺手记录，查看模式下按
	// 轨迹相对 tick 重放，行为对齐 demo 浏览器。坐标为服务端世界坐标，直接可播。
	using SViewEvent = qmclient::rank_ghost::SViewEvent;
	using SViewSwitchState = qmclient::rank_ghost::SViewSwitchState;
	std::vector<SViewEvent> m_vViewEvents;
	std::vector<SViewSwitchState> m_vViewSwitchStates;

	// 消息类时间线：终点成绩/差值、检查点差值与全局音效只存在于 demo 的网络
	// 消息流里（快照与事件都没有），解析时按消息记录，查看模式按播放头重放。
	using EViewMessageType = qmclient::rank_ghost::EViewMessageType;
	using SViewMessage = qmclient::rank_ghost::SViewMessage;
	std::vector<SViewMessage> m_vViewMessages;
	struct SRecordedWorld
	{
		struct SFrame
		{
			int m_Tick;
			size_t m_FirstItem;
		};
		std::vector<SFrame> m_vFrames;
		std::vector<SRecordedItem> m_vItems;
		std::vector<SViewHudState> m_vHud;
	};
	SRecordedWorld m_RecordedWorld;
	SRecordedWorld m_PendingGhostWorld;
	void StartGhostTargetLoadAfterParse(const char *pOwner, int Tracks, int TimeMs, SRecordedWorld &&World);
	// 消息播放游标：全局音效只播一次，状态类消息只保留最后一条
	size_t m_ViewMessageCursor = 0;

	// 播放游标：下一条待派发事件下标 / 已应用的状态记录下标
	size_t m_ViewEventCursor = 0;
	int m_ViewAppliedSwitch = -1;
	int m_ViewLastTick = -1;
	// 旧缓存补齐：只重放回放收集时间线，不重写、不重载影子
	bool m_EventRebuildOnly = false;

	static void ConRankGhost(IConsole::IResult *pResult, void *pUserData);
	static void ConRankGhostOff(IConsole::IResult *pResult, void *pUserData);
	static void ConRankGhostView(IConsole::IResult *pResult, void *pUserData);

	void StartLookup(const char *pMap, int Rank);
	void StartPendingLookup(const char *pDemoName, EPendingMode Mode);
	void LookupInManifest();

	// 下载/转换阶段与百分比只在这里计算一次，状态栏文案与列表行进度条共用，
	// 避免两套分支对“任务是否已真正开始”给出不同答案。
	struct STaskProgress
	{
		EStage m_Stage = EStage::IDLE;
		int m_Percent = 0;
	};
	STaskProgress TaskProgress() const;

	void StartManifestRefresh(bool PreferHead);
	bool StartManifestCacheLoad();
	void StartManifestGet();
	void CancelManifestIO();
	bool ManifestIOInProgress() const;
	void UpdateManifest();
	void StartDemoFetch(bool TryBrowser = true);
	enum class EDemoSource
	{
		CACHE,
		BROWSER,
		DOWNLOAD,
	};
	struct SPrepareJob;
	std::shared_ptr<SPrepareJob> m_pPrepareJob;
	void AbortFetchJobs();
	void PrepareDemo(const char *pPath, EDemoSource Source);
	void UpdatePreparedDemo();
	// 多条回放下载任务并行推进；失败/完成各自清理，不影响主状态机。
	void UpdateDemoDownloads();
	bool StartDemoDownloadTask(SDemoDownloadTask &Task);
	bool BeginDemoDownloadValidate(SDemoDownloadTask &Task, const char *pCandidate);
	void CancelDemoDownloads();
	// 仅下载请求：确保选中场次的 demo 落到精确缓存路径，不经过影子缓存/解析
	void EnsureDemoOnlyReady();
	void StartParse(bool MetadataOnly = false);
	void FinishParse();
	void LoadCachedGhost();

	// ===== 查看模式时间线：录制 / 缓存 / 回放 =====

	// 最近一条不晚于 RelTick 的成绩类消息（终点/检查点）；无则返回 nullptr
	const SViewMessage *FindLatestViewMessage(EViewMessageType Type, int RelTick) const;
	// 时间线随影子缓存到 sidecar 文件（.qmevt），重看无需重新解析
	void AdoptTimeline(SParseState &Prepared);
	bool LoadViewTimeline();
	bool ViewTimelinePath(char *pBuf, size_t BufSize) const;
	// 旧缓存缺时间线时后台重放一次回放补齐（不重写影子，不打断查看）
	void KickViewTimelineRebuild();
	// 查看模式每帧：按播放头派发事件、应用开关状态
	void UpdateViewTimeline();
	void DispatchViewEvent(const SViewEvent &Event);
	void DispatchViewMessage(const SViewMessage &Msg);
	void ApplyViewSwitchState(const SViewSwitchState &State);

	void UpdateDemoStage();
	void UpdateParseStage();

	bool LoadGhostFile(const char *pStoragePath);
	bool LoadGhostGroup(const char *pDir);
	bool LoadGhostTarget(bool *pHaveTimeline, SParseState *pPrepared);
	bool LoadGhostFile(const char *pStoragePath, SParseState *pPrepared);
	bool LoadGhostGroup(const char *pDir, SParseState *pPrepared);
	int LoadTrack(const char *pPath, SParseState *pPrepared);
	void RegisterLoadedGhost(const char *pStoragePath, int Slot);
	void UnloadGhost();
	// 加载成功后的公共收尾：按需进入查看模式
	void AfterGhostLoaded();
	void EnterViewMode();
	// 查看模式收尾的唯一出口：停独立时钟、结束 LocalWorld 查看会话、清回放开关画布。
	// 换图、引擎清空槽位和显式退出都必须走这里，否则会留下残余会话状态。
	void EndViewSessionState();

	void RefreshGhostList();
	// 玩家已在跑图时，让影子立即按当前进度对齐播放；此后每次重新出发都会重新对齐
	void AlignToCurrentRun();
	void NotifyLoaded(const char *pOwner, const char *pTimeText);

	// 失败提示：下载/影子两套文案由这里按当前模式选择，调用点只提供文字
	void Fail(const char *pDownloadMessage, const char *pGhostMessage);
	void Fail(const char *pMessage);
	void AbortTask();
	// 请求到达终态（成功/失败/等待地图）后清空目标，避免清单刷新时重放上次请求
	void ClearPendingRequest();
	void Echo(const char *pMessage) const;
};

#endif
