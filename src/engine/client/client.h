/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_CLIENT_H
#define ENGINE_CLIENT_CLIENT_H

#include "game_ping.h"
#include "graph.h"
#include "link_probe.h"
#include "map_download_file.h"
#include "qm_hang_diagnostics.h"
#include "qm_input_margin.h"
#include "qm_timeout_disconnect.h"
#include "smooth_time.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/types.h>

#include <engine/client.h>
#include <engine/client/checksum.h>
#include <engine/client/friends.h>
#include <engine/client/ghost.h>
#include <engine/client/serverbrowser.h>
#include <engine/client/updater.h>
#include <engine/client/video_export.h>
#include <engine/editor.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/shared/demo.h>
#include <engine/shared/fifo.h>
#include <engine/shared/network.h>
#include <engine/shared/qm_join_watchdog.h>
#include <engine/shared/snapshot.h>
#include <engine/textrender.h>
#include <engine/warning.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/perf_diagnostics.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// 性能日志文件的运行时开关包装（定义见 client.cpp）：CFutureLogger 只能 Set
// 一次，游戏内开/关通过切换内部 logger（文件 logger ↔ noop）实现。
class CQmPerfFileSwitchLogger;

class CDemoEdit;
class IDemoRecorder;
class CMsgPacker;
class CUnpacker;
class IConfigManager;
class IDiscord;
class CVideoExportTask;
class CMapLoadJob;
class CMapDownloadWriteJob;
class CConnectionLookupJob;
class IEngine;
class IEngineInput;
class IEngineMap;
class IEngineSound;
class IFriends;
class ILogger;
class ISteam;
class INotifications;
class IStorage;
class IUpdater;

// 输入快照已通过 CSnapshot::IsValid。只在录制改写期间隐藏容量不足的对象。
class CDemoSnapshotWriteGuard
{
	struct SItemKey
	{
		int m_Index;
		int m_Key;
	};

	CSnapshot &m_Snapshot;
	SItemKey m_aHiddenItems[CSnapshot::MAX_ITEMS];
	int m_NumHiddenItems = 0;

public:
	explicit CDemoSnapshotWriteGuard(CSnapshot &Snapshot) :
		m_Snapshot(Snapshot)
	{
		// 旧服务器发送前四个字段，只有 SpectatorCount 是可选尾字段。
		constexpr int CameraFieldsSize = offsetof(CNetObj_DDNetSpectatorInfo, m_SpectatorCount);
		constexpr int ProjectileSize = sizeof(CNetObj_Projectile);
		for(int Index = 0; Index < Snapshot.NumItems(); ++Index)
		{
			const int Size = Snapshot.GetItemSize(Index);
			if(Size >= CameraFieldsSize && Size >= ProjectileSize)
				continue;

			const CSnapshotItem *pItem = Snapshot.GetItem(Index);
			const int InternalType = pItem->InternalType();
			const bool ShortProjectile = InternalType == NETOBJTYPE_PROJECTILE && Size < ProjectileSize;
			const bool ShortSpectatorInfo = Size < CameraFieldsSize && InternalType >= CSnapshot::OFFSET_UUID_TYPE &&
							Snapshot.GetItemType(Index) == NETOBJTYPE_DDNETSPECTATORINFO;
			if(!ShortProjectile && !ShortSpectatorInfo)
				continue;

			m_aHiddenItems[m_NumHiddenItems++] = {Index, pItem->Key()};
			Snapshot.InvalidateItem(Index);
		}
	}

	CDemoSnapshotWriteGuard(const CDemoSnapshotWriteGuard &) = delete;

	~CDemoSnapshotWriteGuard()
	{
		for(int i = 0; i < m_NumHiddenItems; ++i)
		{
			const SItemKey &Item = m_aHiddenItems[i];
			const_cast<CSnapshotItem *>(m_Snapshot.GetItem(Item.m_Index))->m_TypeAndId = Item.m_Key;
		}
	}
};

#if defined(CONF_VIDEORECORDER)
// 线程句柄由客户端主线程管理，后台只写入拼接结果。
class CSegmentConcatWorker
{
	enum class EState
	{
		IDLE,
		PENDING,
		SUCCEEDED,
		FAILED,
	};

	std::thread m_Thread;
	std::atomic<EState> m_State{EState::IDLE};

public:
	~CSegmentConcatWorker() { Join(); }

	bool Pending() const { return m_State.load() == EState::PENDING; }
	bool Failed() const { return m_State.load() == EState::FAILED; }
	void ResetResult() { m_State.store(EState::IDLE); }
	void MarkFailed() { m_State.store(EState::FAILED); }

	void Join()
	{
		if(m_Thread.joinable())
			m_Thread.join();
	}

	template<typename F>
	void Start(F &&Task)
	{
		if(Pending())
			return;

		Join();
		m_State.store(EState::PENDING);
		try
		{
			m_Thread = std::thread([this, Concat = std::forward<F>(Task)]() mutable {
				try
				{
					m_State.store(Concat() ? EState::SUCCEEDED : EState::FAILED);
				}
				catch(...)
				{
					log_error("video_export", "Unexpected error while concatenating video segments.");
					MarkFailed();
				}
			});
		}
		catch(...)
		{
			MarkFailed();
			log_error("video_export", "Could not start the video concat thread.");
		}
	}
};
#endif

class CServerCapabilities
{
public:
	bool m_ChatTimeoutCode = false;
	bool m_AnyPlayerFlag = false;
	bool m_PingEx = false;
	bool m_AllowDummy = false;
	bool m_SyncWeaponInput = false;
};

class CClient : public IClient, public CDemoPlayer::IListener
{
	// needed interfaces
	IConfigManager *m_pConfigManager = nullptr;
	CConfig *m_pConfig = nullptr;
	IConsole *m_pConsole = nullptr;
	IDiscord *m_pDiscord = nullptr;
	std::unique_ptr<IEditor> m_pEditor;
	IEngine *m_pEngine = nullptr;
	IFavorites *m_pFavorites = nullptr;
	IGameClient *m_pGameClient = nullptr;
	IEngineGraphics *m_pGraphics = nullptr;
	IEngineInput *m_pInput = nullptr;
	IEngineMap *m_pMap = nullptr;
	IEngineSound *m_pSound = nullptr;
	ISteam *m_pSteam = nullptr;
	INotifications *m_pNotifications = nullptr;
	IStorage *m_pStorage = nullptr;
	IEngineTextRender *m_pTextRender = nullptr;
	IUpdater *m_pUpdater = nullptr;
	IEngineHttp *m_pHttp = nullptr;

	CNetClient m_aNetClient[NUM_CONNS];
	CDemoPlayer m_DemoPlayer;
	CDemoRecorder m_aDemoRecorders[RECORDER_MAX];
	CDemoRecorder m_aDemoRecordersSixup[RECORDER_MAX];
	CDemoEditor m_DemoEditor;
	CGhostRecorder m_GhostRecorder;
	CGhostLoader m_GhostLoader;
	CServerBrowser m_ServerBrowser;
	CUpdater m_Updater;
	CFriends m_Friends;
	CFriends m_Foes;

	char m_aConnectAddressStr[sizeof(g_Config.m_UiServerAddress)] = "";

	CUuid m_ConnectionId = UUID_ZEROED;
	bool m_Sixup;

	bool m_HaveGlobalTcpAddr = false;
	NETADDR m_GlobalTcpAddr = NETADDR_ZEROED;

	uint64_t m_aSnapshotParts[NUM_DUMMIES] = {0, 0};
	int64_t m_LocalStartTime = 0;
	int64_t m_GlobalStartTime = 0;

	QmHangDiagnostics::CSnapshotStore m_HangInfo;
	EStartupStage m_HangStartupStage = EStartupStage::NONE;
	int64_t m_QmGraphicsLastPumpNetworkNs = 0;
	// 待应用的垂直同步状态：-1 表示没有等待中的切换。
	int m_QmPendingVSync = -1;
	// 已经真正下发到后端的垂直同步状态，用来跳过多余的交换链重建。
	int m_QmAppliedVSync = -1;
	// 连续多少帧界面动画都处于静止：只有连续静止才算"动画真的播完"，
	// 单帧恰好静止不能代表滑块液态回弹已经到位。
	int m_QmVSyncIdleFrames = 0;
	int64_t m_QmVSyncQueuedAt = 0;
	QmHangDiagnostics::CWatchdog m_HangWatchdog{m_HangInfo};
	char m_aHangDumpDir[IO_MAX_PATH_LENGTH] = "";
	int m_NetworkPumpFirstConn = 0;
	std::chrono::nanoseconds m_LoadingNetworkWindow{};
	std::chrono::nanoseconds m_LoadingNetworkSpent{};
	CQmJoinWatchdog m_QmJoinWatchdog;

	// 本进程内是否已经处理过图形致命错误：只处理一次，避免收口流程重入。
	bool m_QmGraphicsFatalErrorHandled = false;

	IGraphics::CTextureHandle m_DebugFont;

	int64_t m_LastRenderTime;

	// 隐藏窗口准备好首帧后只显示一次，随后在可见窗口上提交首帧。
	bool m_WindowShown = false;
	bool m_QuitRequestedWhileLoading = false;

	int m_SnapCrcErrors = 0;
	bool m_AutoScreenshotRecycle = false;
	bool m_AutoStatScreenshotRecycle = false;
	std::string m_AutoScreenshotCleanupPath;
	std::string m_AutoStatScreenshotCleanupPath;
	bool m_AutoCSVRecycle = false;
	bool m_EditorActive = false;

	int m_aAckGameTick[NUM_DUMMIES] = {-1, -1};
	int m_aCurrentRecvTick[NUM_DUMMIES] = {0, 0};
	int m_aRconAuthed[NUM_DUMMIES] = {0, 0};
	char m_aRconUsername[64] = "";
	char m_aRconPassword[sizeof(g_Config.m_SvRconPassword)] = "";
	int m_UseTempRconCommands = 0;
	int m_ExpectedRconCommands = -1;
	int m_GotRconCommands = 0;
	char m_aPassword[sizeof(g_Config.m_Password)] = "";
	bool m_SendPassword = false;

	int m_ExpectedMaplistEntries = -1;
	std::vector<std::string> m_vMaplistEntries;

	// version-checking
	char m_aVersionStr[10] = "0";

	// pinging
	SManualPingProbe m_ManualPingProbe;
	SGamePingProbe m_aGamePingProbes[NUM_DUMMIES];
	CLinkProbeTracker m_LinkProbeTracker;
	int64_t m_NextUpstreamProbeTime = 0;
	bool m_UpstreamProbeEnabled = false;

	char m_aCurrentMap[IO_MAX_PATH_LENGTH] = "";
	char m_aCurrentMapPath[IO_MAX_PATH_LENGTH] = "";
	// 缺少地图的合影：记下路径等界面来取，取走后清空。
	char m_aPendingPoseMapPath[IO_MAX_PATH_LENGTH] = "";

	char m_aTimeoutCodes[NUM_DUMMIES][32] = {"", ""};
	bool m_aDidPostConnect[NUM_DUMMIES] = {false, false};
	bool m_GenerateTimeoutSeed = true;
	bool m_LastDisconnectWasSilent = false;
	bool m_LastSilentDisconnectHadDummy = false;
	bool m_SuppressAutoReconnectOnNextOffline = false;
	bool m_UseEphemeralTimeoutCodesNextConnect = false;
	char m_aLastSilentDisconnectPassword[128] = "";
	qm_timeout_disconnect::CDetachedTimeoutStore m_DetachedTimeoutStore;
	NETADDR m_aDetachedPeerAddresses[NUM_DUMMIES] = {};

	int SendTimeoutChatCommand(int Conn, const char *pCommand);
	void HandleTimeoutDisconnect(qm_timeout_disconnect::EAction Action);
	bool ReopenSocketOnFreshPort(int Conn);
	bool ReopenDetachedSockets(bool HadDummy);

	// TClient
	std::array<bool, NUM_DUMMIES> m_aExecuteOnJoinDone = {};

	char m_aCmdConnect[sizeof(m_aConnectAddressStr)] = "";
	char m_aCmdPlayDemo[IO_MAX_PATH_LENGTH] = "";
	char m_aCmdOpenPoses[IO_MAX_PATH_LENGTH] = "";
	char m_aCmdEditMap[IO_MAX_PATH_LENGTH] = "";

	// map download
	char m_aMapDownloadUrl[256] = "";
	std::shared_ptr<IHttpRequest> m_pMapdownloadTask = nullptr;
	char m_aMapdownloadFilename[IO_MAX_PATH_LENGTH] = "";
	char m_aMapdownloadFilenameTemp[IO_MAX_PATH_LENGTH] = "";
	char m_aMapdownloadName[256] = "";
	char m_aMapServerUrl[256] = "";
	std::shared_ptr<CMapLoadJob> m_pMapLoadJob;
	std::shared_ptr<CConnectionLookupJob> m_pConnectionLookup;
	uint64_t m_ConnectionGeneration = 0;
	enum class EMapLoadSource
	{
		LOCAL,
		HTTP,
		GAME_SERVER,
	};
	EMapLoadSource m_MapLoadSource = EMapLoadSource::LOCAL;
	std::shared_ptr<CMapDownloadWriteJob> m_pMapDownloadWriter;
	uint64_t m_MapDownloadWriteSerial = 0;
	int m_MapdownloadChunk = 0;
	int m_MapdownloadCrc = 0;
	int m_MapdownloadAmount = -1;
	int m_MapdownloadTotalsize = -1;
	std::optional<SHA256_DIGEST> m_MapdownloadSha256;

	class CMapDetails
	{
	public:
		char m_aName[256];
		int m_Size;
		int m_Crc;
		SHA256_DIGEST m_Sha256;
		char m_aUrl[256];
	};
	std::optional<CMapDetails> m_MapDetails;

	EInfoState m_InfoState = EInfoState::ERROR;
	std::shared_ptr<IHttpRequest> m_pDDNetInfoTask = nullptr;

	// time
	CSmoothTime m_aGameTime[NUM_DUMMIES];
	CSmoothTime m_PredictedTime;

	// input
	struct // TODO: handle input better
	{
		int m_aData[MAX_INPUT_SIZE]; // the input data
		int m_Tick; // the tick that the input is for
		int64_t m_PredictedTime; // prediction latency when we sent this input
		int64_t m_PredictionMargin; // prediction margin when we sent this input
		int64_t m_Time;
	} m_aInputs[NUM_DUMMIES][200];

	int m_aCurrentInput[NUM_DUMMIES] = {0, 0};
	bool m_LastDummy = false;
	bool m_DummySendConnInfo = false;
	bool m_DummyConnecting = false;
	bool m_DummyConnected = false;
	float m_LastDummyConnectTime = 0.0f;
	bool m_DummyReconnectOnReload = false;
	bool m_DummyDeactivateOnReconnect = false;
#if defined(CONF_PLATFORM_IOS)
	bool m_DummyReconnectOnResume = false;
#endif

	// graphs
	CGraph m_aInputtimeMarginGraphs[NUM_DUMMIES];
	CGraph m_aGametimeMarginGraphs[NUM_DUMMIES];
	float m_aLastGameTimeMarginMs[NUM_DUMMIES] = {0.0f, 0.0f};

	// the game snapshots are modifiable by the game
	CSnapshotStorage m_aSnapshotStorage[NUM_DUMMIES];
	CSnapshotStorage::CHolder *m_aapSnapshots[NUM_DUMMIES][NUM_SNAPSHOT_TYPES];

	int m_aReceivedSnapshots[NUM_DUMMIES] = {0, 0};
	SClientSnapshotStats m_aSnapshotStats[NUM_DUMMIES];
	int64_t m_aLastSnapshotTime[NUM_DUMMIES] = {0, 0};
	CQmPerfSnapshotGap m_QmPerfSnapshotGap;
	int m_QmPerfSnapshotGapConn = -1;
	int64_t m_QmPerfFrameMaxPollGapNs = 0;
	int m_aLastSnapshotTick[NUM_DUMMIES] = {-1, -1};
	char m_aaSnapshotIncomingData[NUM_DUMMIES][CSnapshot::MAX_SIZE];
	int m_aSnapshotIncomingDataSize[NUM_DUMMIES] = {0, 0};

	CSnapshotStorage::CHolder m_aDemorecSnapshotHolders[NUM_SNAPSHOT_TYPES];
	CSnapshotBuffer m_aaDemorecSnapshotData[NUM_SNAPSHOT_TYPES][2];

	const CSnapshot *SnapshotForGame(int SnapId) const;
	class CQmSnapshotLookup *m_pSnapshotLookup = nullptr;
	void PublishSourceSnapshot(bool DummySwapped);

	CSnapshotDelta m_SnapshotDelta;
	CSnapshotDelta m_SnapshotDeltaSixup;
	CSnapshotDelta *SnapshotDelta();

	std::deque<std::shared_ptr<CDemoEdit>> m_EditJobs;

	std::chrono::nanoseconds m_PredictionMargin = std::chrono::milliseconds(10);
	CQmInputMargin m_InputMargin;
	int64_t m_AutoMarginLastSampleTime = 0;
	float m_AutoMarginLatencyAverageMs = 0.0f;
	float m_AutoMarginLatencyJitterMs = 0.0f;

	//
	bool m_CanReceiveServerCapabilities = false;
	bool m_ServerSentCapabilities = false;
	CServerCapabilities m_ServerCapabilities;

public:
	bool ServerCapAnyPlayerFlag() const override { return m_ServerCapabilities.m_AnyPlayerFlag; }

#if defined(CONF_VIDEORECORDER)
	const char *DemoPlayer_RenderClips(const SClipVideoExport &Request) override;
	bool ClipVideoExportActive() const override;
	int ClipVideoProgress() const override;
	std::vector<std::string> TakeClipVideoOutputs() override;
	void PauseClipVideoExport(bool Paused) override;
	void SetDemoExportWindowTitle(const char *pTitle) override;
	// 分段导出的后台拼接是否仍未结束。UI 用它推迟"渲染完成"弹窗，
	// 否则用户在成片写出前点"Videos directory"会看到文件不存在或不可播放。
	bool VideoExportConcatPending() const override
	{
		return m_SegmentConcat.Pending();
	}
	// 最近一次拼接是否失败（有尝试且未成功）。失败时 UI 不应宣称渲染完成。
	bool VideoExportConcatFailed() const override
	{
		return m_SegmentConcat.Failed();
	}
#endif

private:
	CServerInfo m_CurrentServerInfo;
	int64_t m_CurrentServerInfoRequestTime = -1; // >= 0 should request, == -1 got info

	int m_CurrentServerPingInfoType = -1;
	int m_CurrentServerPingBasicToken = -1;
	int m_CurrentServerPingToken = -1;
	CUuid m_CurrentServerPingUuid = UUID_ZEROED;
	int64_t m_CurrentServerCurrentPingTime = -1; // >= 0 request running
	int64_t m_CurrentServerNextPingTime = -1; // >= 0 should request

	// version info
	struct CVersionInfo
	{
		enum
		{
			STATE_INIT = 0,
			STATE_START,
			STATE_READY,
		};

		int m_State = STATE_INIT;
	} m_VersionInfo;

	std::mutex m_WarningsMutex;
	std::vector<SWarning> m_vWarnings;
	std::vector<SWarning> m_vQuittingWarnings;

	// QmClient: 启动时对存档目录做一次写探针，并记录进程完整性/受限令牌，
	// 供保存失败提示直接说明"写到哪里、以什么令牌写、哪一步被拒"。
	char m_aQmSaveDiagnostics[768] = "";
	bool m_QmSaveDirectoryWritable = true;

	CFifo m_Fifo;

	std::unique_ptr<void, decltype(&io_close)> m_pBenchmarkFile{nullptr, &io_close};
	int64_t m_BenchmarkStopTime = 0;

	CChecksum m_Checksum;
	int64_t m_OwnExecutableSize = 0;
	IOHANDLE m_OwnExecutable = nullptr;

	// favorite command handling
	bool m_FavoritesGroup = false;
	bool m_FavoritesGroupAllowPing = false;
	int m_FavoritesGroupNum = 0;
	NETADDR m_aFavoritesGroupAddresses[MAX_SERVER_ADDRESSES];

	void UpdateDemoIntraTimers();
	void PrepareMapLoad();
	void StartMapLoad(std::vector<std::string> vPaths, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc, EMapLoadSource Source, const char *pSearchMap = nullptr, const char *pDownloadTemp = nullptr);
	void StartMapSearch(const char *pMapName, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc);
	void StartMapDownload(const char *pMapUrl, int MapSize);
	void PollMapLoad();
	int MaxLatencyTicks() const;
	void ResetAutoPredictionMargin();
	void UpdatePredictionMargin();
	int PredictionMargin() const;
	void StartHangWatchdog();
	void StopHangWatchdog();
	void UpdateHangHeartbeat(QmHangDiagnostics::EMainStage Stage = QmHangDiagnostics::EMainStage::HEARTBEAT);
	void WriteHangReportAndDump(int64_t Now, const QmHangDiagnostics::SSnapshot &Snapshot);
	// 运行期图形致命错误的恢复入口：写诊断报告，尝试一次干净重启（下次启动走安全图形设置），
	// 避免落入断言模态框导致心跳停止、写出误导性 hang 报告。
	// @return true 表示已触发恢复（调用方应立即停止当前帧的图形操作）
	bool HandleQmGraphicsFatalError();
	void FinishQmConfigMigration();

	// 性能日志文件的运行时开关：CFutureLogger 只能 Set 一次，游戏内开/关
	// 通过 CQmPerfFileSwitchLogger 包装切换内部 logger（文件 ↔ noop）实现。
	std::shared_ptr<ILogger> m_pQmPerfFileSwitchLogger = nullptr; // 持有包装（基类引用，跨线程安全）
	CQmPerfFileSwitchLogger *m_pQmPerfFileSwitch = nullptr; // 具体类型指针，仅 client.cpp 使用
	bool m_QmPerfFileLoggerWanted = false; // 配置要求开启；打开失败时不置 active，等下次开关变化再试
	bool m_QmPerfFileLoggerActive = false; // 当前是否已打开性能日志文件
	// QmClient：生效配置快照（脱敏后写入性能日志），见 perf_diagnostics.h。
	CQmPerfConfigSnapshot m_QmPerfConfigSnapshot;
	CQmPerfFrameBatch m_QmPerfFrameBatch; // 逐帧阶段日志攒批：容量或耗时到阈值即落盘
	int64_t m_QmPerfLastConfigCheck = 0; // 上次写入配置增量快照的时间
	int64_t m_QmPerfLastFrameEnd = 0; // 上一渲染帧结束时间；0 表示会话刚开始
	double m_QmPerfLastSnapshotPredictMs = 0.0;
	// 单次 Update 的子阶段耗时；update_ms 超阈值时由主循环一次性汇总成 update_spike_detail。
	double m_QmPerfUpdatePumpMs = 0.0;
	double m_QmPerfUpdatePollMapLoadMs = 0.0;
	double m_QmPerfUpdateRedundancyMs = 0.0;
	double m_QmPerfUpdateResourcePrepareMs = 0.0;
	double m_QmPerfUpdateGameClientMs = 0.0;
	double m_QmPerfUpdateEditorMs = 0.0;
	double m_QmPerfUpdateServerBrowserMs = 0.0;
	double m_QmPerfUpdateDiscordSteamMs = 0.0;
	void FinishQmPerfSession(bool Shutdown);
	int m_QmPerfLogReopenCounter = 0; // 本进程内第几次开启性能日志（文件名序号，避免覆盖旧日志）

	std::shared_ptr<ILogger> m_pFileLogger = nullptr;
	std::shared_ptr<ILogger> m_pStdoutLogger = nullptr;
	std::shared_ptr<ILogger> m_pPerfFileLogger = nullptr;

	void UpdateNetStatsSnapshot() const;
	void UpdateGamePing();
	void UpdateUpstreamRedundancy();

	// Shared by RenderDebug and Qm monitoring.
	mutable NETSTATS m_NetstatsPrev = {};
	mutable NETSTATS m_NetstatsCurrent = {};
	mutable std::chrono::nanoseconds m_NetstatsLastUpdate = std::chrono::nanoseconds(0);
	mutable std::chrono::nanoseconds m_NetstatsSampleInterval = std::chrono::nanoseconds(0);

	// For DummyName function
	char m_aAutomaticDummyName[MAX_NAME_LENGTH];

public:
	IConfigManager *ConfigManager() { return m_pConfigManager; }
	CConfig *Config() { return m_pConfig; }
	IDiscord *Discord() { return m_pDiscord; }
	IEngine *Engine() { return m_pEngine; }
	IGameClient *GameClient() { return m_pGameClient; }
	IEngineGraphics *Graphics() { return m_pGraphics; }
	IEngineInput *Input() { return m_pInput; }
	IEngineSound *Sound() { return m_pSound; }
	ISteam *Steam() { return m_pSteam; }
	INotifications *Notifications() { return m_pNotifications; }
	IStorage *Storage() { return m_pStorage; }
	IEngineTextRender *TextRender() { return m_pTextRender; }
	IUpdater *Updater() { return m_pUpdater; }
	IHttp *Http() { return m_pHttp; }

	CClient();
	~CClient() override;

	// 性能日志文件运行时开/关（供 client.cpp 启动与主循环调用）。
	void SetQmPerfFileSwitch(std::shared_ptr<CQmPerfFileSwitchLogger> pSwitch);
	void UpdateQmPerfFileLogger();
	void QmProbeSaveDirectory();

	// ----- send functions -----
	int SendMsg(int Conn, CMsgPacker *pMsg, int Flags) override;
	// Send via the currently active client (main/dummy)
	int SendMsgActive(CMsgPacker *pMsg, int Flags) override;

	void SendTClientInfo(int Conn);
	void SendInfo(int Conn);
	void SendEnterGame(int Conn);
	void SendReady(int Conn);
	void SendMapRequest();
	void PollMapDownloadWriter();

	bool RconAuthed() const override { return m_aRconAuthed[g_Config.m_ClDummy] != 0; }
	bool UseTempRconCommands() const override { return m_UseTempRconCommands != 0; }
	void RconAuth(const char *pName, const char *pPassword, bool Dummy = g_Config.m_ClDummy) override;
	void Rcon(const char *pCmd) override;
	bool ReceivingRconCommands() const override { return m_ExpectedRconCommands > 0; }
	float GotRconCommandsPercentage() const override;
	bool ReceivingMaplist() const override { return m_ExpectedMaplistEntries > 0; }
	float GotMaplistPercentage() const override;
	const std::vector<std::string> &MaplistEntries() const override { return m_vMaplistEntries; }

	bool ConnectionProblems() const override;
	float PacketLoss() const override;

	IGraphics::CTextureHandle GetDebugFont() const override { return m_DebugFont; }

	void SendInput();

	// TODO: OPT: do this a lot smarter!
	int *GetInput(int Tick, int IsDummy) const override;
	void GetInputRange(int FirstTick, int IsDummy, std::span<const int *> Inputs) const override;

	const char *LatestVersion() const override;

	// ------ state handling -----
	void SetState(EClientState State);

	// called when the map is loaded and we should init for a new round
	void OnEnterGame(bool Dummy);
	void EnterGame(int Conn) override;

	// called once after being ingame for 1 second
	void OnPostConnect(int Conn);

	void Connect(const char *pAddress, const char *pPassword = nullptr) override;
	void ConnectInternal(const char *pAddress, const char *pPassword = nullptr, bool IsJoinWatchdogRetry = false);
	void PollConnectionLookup();
	void DisconnectWithReason(const char *pReason);
	void DisconnectInternal();
	void Disconnect() override;
	void DropCurrentServerConnection();
	bool LastDisconnectWasSilent() const override { return m_LastDisconnectWasSilent; }
	bool CanReconnectLastServer() const override { return m_LastDisconnectWasSilent && m_aConnectAddressStr[0] != '\0'; }
	void ReconnectLastServer() override;
	void ReconnectLastServerDetached() override;

	void DummyDisconnect(const char *pReason) override;
	void DummyConnect() override;
	bool DummyConnected() const override;
	bool DummyConnecting() const override;
	bool DummyConnectingDelayed() const override;
	bool DummyAllowed() const override;

	const CServerInfo &ServerInfo() const override;
	void GetServerInfo(CServerInfo *pServerInfo) const override;
	void ServerInfoRequest();
	void SetCurrentServerInfo(const CServerInfo &ServerInfo);

	void LoadDebugFont();

	// ---

	int GetPredictionTime() override;
	CSnapItem SnapGetItem(int SnapId, int Index) const override;
	int GetPredictionTick() override;
	float PingMs() const override;
	float PredictionLeadMs() const override;
	float PredictionMarginMs() const override;
	float PredictionJitterMs() const override;
	float GameTimeMarginMs() const override;
	bool IsGameConnectionAlive() const override;
	void NetStatsSnapshot(NETSTATS &Prev, NETSTATS &Current, std::chrono::nanoseconds &LastUpdate) const override;
	void SnapshotStats(SClientSnapshotStats &Stats) const override;
	int PendingResendCount() const override;
	const void *SnapFindItem(int SnapId, int Type, int Id) const override;
	const CSnapshot *CurrentSnapshotForConnection(int Conn) const override;
	int SnapNumItems(int SnapId) const override;
	int GetLocalClientId(int Conn) const override;
	void SnapSetStaticsize(int ItemType, int Size) override;
	void SnapSetStaticsize7(int ItemType, int Size) override;

	void Render();
	void RenderDebug();
	void RenderGraphs();

	void Restart() override;
	void Quit() override;
	bool ResetSocket();
#if defined(CONF_PLATFORM_IOS)
	void RecreateBrokenSockets();
#endif

	const char *PlayerName() const override;
	const char *DummyName() override;
	const char *ErrorString() const override;

	const char *LoadMap(const char *pName, const char *pFilename, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc);
	const char *LoadMapSearch(const char *pMapName, const std::optional<SHA256_DIGEST> &WantedSha256, int WantedCrc);

	int TranslateSysMsg(int *pMsgId, bool System, CUnpacker *pUnpacker, CPacker *pPacker, CNetChunk *pPacket, bool *pIsExMsg);

	bool PreprocessConnlessPacket7(CNetChunk *pPacket);
	void ProcessConnlessPacket(CNetChunk *pPacket);
	void ProcessServerInfo(int Type, NETADDR *pFrom, const void *pData, int DataSize);
	void ProcessServerPacket(CNetChunk *pPacket, int Conn, bool Dummy);

	int UnpackAndValidateSnapshot(CSnapshot *pFrom, CSnapshotBuffer *pTo);

	void ResetMapDownload(bool ResetActive);
	void FinishMapDownload(EMapLoadSource Source);
	void ReportMapDownloadSaveFailure(map_download::ESaveError Error);

	EInfoState InfoState() const override { return m_InfoState; }
	void RequestDDNetInfo() override;
	void ResetDDNetInfoTask();
	void LoadDDNetInfo(IHttpRequest *pResponse = nullptr);

	bool IsSixup() const override { return m_Sixup; }

	const NETADDR *ServerAddress() const override { return m_aNetClient[CONN_MAIN].ServerAddress(); }
	int ConnectNetTypes() const override;
	const char *ConnectAddressString() const override { return m_aConnectAddressStr; }
	const char *MapDownloadName() const override { return m_aMapdownloadName; }
	int MapDownloadAmount() const override { return !m_pMapdownloadTask ? m_MapdownloadAmount : (int)m_pMapdownloadTask->Current(); }
	int MapDownloadTotalsize() const override
	{
		return map_download::ProgressTotalSize(m_pMapdownloadTask != nullptr, m_pMapDownloadWriter != nullptr, m_MapdownloadTotalsize, m_pMapdownloadTask ? (int)m_pMapdownloadTask->Size() : -1);
	}

	void PumpNetwork();

	void OnDemoPlayerSnapshot(void *pData, int Size) override;
	void OnDemoPlayerMessage(void *pData, int Size) override;

	void Update();
	void UpdateQmJoinWatchdog();

	void RegisterInterfaces();
	void RegisterEditor();
	void DestroyEditor() { m_pEditor.reset(); }
	void InitConfigCommands();
	void InitInterfaces();

	void Run();

	bool InitNetworkClient(char *pError, size_t ErrorSize);
	bool InitNetworkClientImpl(NETADDR BindAddr, int Conn, char *pError, size_t ErrorSize);
	bool CtrlShiftKey(int Key, bool &Last);

	static void Con_Connect(IConsole::IResult *pResult, void *pUserData);
	static void Con_Disconnect(IConsole::IResult *pResult, void *pUserData);
	static void Con_QmTimeoutDisconnect(IConsole::IResult *pResult, void *pUserData);
	template<qm_timeout_disconnect::EAction Action>
	static void Con_QmTimeoutAction(IConsole::IResult *, void *pUserData)
	{
		static_cast<CClient *>(pUserData)->HandleTimeoutDisconnect(Action);
	}
	static void Con_QmTimeoutReclaim(IConsole::IResult *pResult, void *pUserData);
	static void Con_QmNetQosStatus(IConsole::IResult *pResult, void *pUserData);

	static void Con_DummyConnect(IConsole::IResult *pResult, void *pUserData);
	static void Con_DummyDisconnect(IConsole::IResult *pResult, void *pUserData);
	static void Con_DummyResetInput(IConsole::IResult *pResult, void *pUserData);

	static void Con_Quit(IConsole::IResult *pResult, void *pUserData);
	static void Con_Restart(IConsole::IResult *pResult, void *pUserData);
	static void Con_DemoPlay(IConsole::IResult *pResult, void *pUserData);
	static void Con_DemoSpeed(IConsole::IResult *pResult, void *pUserData);
	static void Con_Minimize(IConsole::IResult *pResult, void *pUserData);
	static void Con_Ping(IConsole::IResult *pResult, void *pUserData);
	static void ConNetReset(IConsole::IResult *pResult, void *pUserData);
	static void Con_Screenshot(IConsole::IResult *pResult, void *pUserData);
	// 合影渲染三条入口，共用「读 .poses → 合成快照 → 应用」的同一段准备逻辑：
	//   poses_open    游戏内观看（与 demo 回放同一路径：相机可自由移动）
	//   poses_render  导出静态截图
	//   poses_video   导出视频（走与 demo 导出相同的录制管线）
	static void Con_RenderPoses(IConsole::IResult *pResult, void *pUserData);
	static void Con_PosesOpen(IConsole::IResult *pResult, void *pUserData);
#if defined(CONF_VIDEORECORDER)
	static void Con_PosesVideo(IConsole::IResult *pResult, void *pUserData);
#endif
	static void Con_PosesClose(IConsole::IResult *pResult, void *pUserData);

	// 读文件 + 解析 + 合成快照 + 应用两次。失败返回 false 并打印原因。
	// 成功后客户端进入合影会话（m_PoseSessionActive）。
	bool EnterPoseSession(const char *pPosesPath, int &TeeCountOut, const char *pMapPath = nullptr);
	bool EnsurePosePlaybackContext(const char *pMapPath);
	// 退出合影会话：清空合成快照，让普通渲染恢复。
	void LeavePoseSession(bool RestorePlaybackSnapshot = true);

#if defined(CONF_VIDEORECORDER)
	void StartVideo(const char *pFilename, bool WithTimestamp);
	static void Con_StartVideo(IConsole::IResult *pResult, void *pUserData);
	static void Con_StopVideo(IConsole::IResult *pResult, void *pUserData);
	const char *DemoPlayer_Render(const char *pFilename, int StorageType, const char *pVideoName, int SpeedIndex, bool StartPaused = false, float RangeStartSec = -1.0f, float RangeEndSec = -1.0f) override;

	// 分段渲染与断点续渲（M3）。任务为空指针表示未激活；
	// 进度持久化在 videos/<名>.progress，任务指纹不匹配或损坏时整单重渲。
	// 只有 FALLBACK 允许整段直录；FAILED 必须交回调用方报告错误。
	// 选区端点相对 demo 起点，负数表示该端点未指定。
	std::unique_ptr<CVideoExportTask> m_pVideoExportTask;
	enum class EVideoExportStartResult
	{
		FALLBACK,
		STARTED,
		FAILED,
	};
	EVideoExportStartResult StartSegmentedVideoExport(const char *pName, bool AppendTimestamp, float RangeStartSec = -1.0f, float RangeEndSec = -1.0f, const SClipVideoExport *pClips = nullptr);
	void CancelSegmentedVideoExport();
	void AdvanceClipVideoExport();
	void CollectClipVideoOutput();
	int m_NextClipVideoOutput = 0;
	bool m_ClipVideoPaused = false;
	std::string m_PublishingClipVideoOutput;
	std::vector<std::string> m_vPublishedClipVideoOutputs;
	std::optional<std::string> m_DemoExportWindowTitle;
	void FinishSegmentedExport();
	void DriveSegmentedExport(int CurrentTick);
	// 把全部已渲染段流复制拼接为最终输出（后台线程）；段缺失时跳过并保留独立片段。
	// 线程为可 join 成员：析构时等待完成（防止退出撕裂输出文件）；进行中拒绝新的拼接请求。
	void StartSegmentConcat(const CVideoExportTask *pTask, int OutputIndex = -1);
	// 导出容器扩展名（M6）：qm_video_container 的合法值（mp4/mov/mkv），非法回退 mp4。
	const char *ContainerName() const;
	// 拼接 muxer 格式名：mkv 对应 libavformat 的 "matroska"，mp4/mov 同名。
	const char *ConcatFormatName() const;
	CSegmentConcatWorker m_SegmentConcat;
#endif

	static void Con_Rcon(IConsole::IResult *pResult, void *pUserData);
	static void Con_RconAuth(IConsole::IResult *pResult, void *pUserData);
	static void Con_RconLogin(IConsole::IResult *pResult, void *pUserData);
	static void Con_BeginFavoriteGroup(IConsole::IResult *pResult, void *pUserData);
	static void Con_EndFavoriteGroup(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddFavorite(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveFavorite(IConsole::IResult *pResult, void *pUserData);
	static void Con_Play(IConsole::IResult *pResult, void *pUserData);
	static void Con_Record(IConsole::IResult *pResult, void *pUserData);
	static void Con_StopRecord(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddDemoMarker(IConsole::IResult *pResult, void *pUserData);
	static void Con_BenchmarkQuit(IConsole::IResult *pResult, void *pUserData);
	static void ConchainServerBrowserUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainFullscreen(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainWindowBordered(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainWindowScreen(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainWindowVSync(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainWindowResize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainTimeoutSeed(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainPassword(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainReplays(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainInputFifo(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainNetReset(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainLoglevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void ConchainStdoutOutputLevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);

	static void Con_DemoSlice(IConsole::IResult *pResult, void *pUserData);
	static void Con_DemoSliceBegin(IConsole::IResult *pResult, void *pUserData);
	static void Con_DemoSliceEnd(IConsole::IResult *pResult, void *pUserData);
	static void Con_SaveReplay(IConsole::IResult *pResult, void *pUserData);

	void RegisterCommands();

	const char *DemoPlayer_Play(const char *pFilename, int StorageType) override;
	bool IsForegroundDemoPlayback() const override;
	void DemoRecorder_Start(const char *pFilename, bool WithTimestamp, int Recorder) override;
	void DemoRecorder_HandleAutoStart() override;
	void DemoRecorder_UpdateReplayRecorder() override;
	void DemoRecorder_Stop(int Recorder);
	bool DemoRecorder_AddDemoMarker(int Recorder);
	IDemoRecorder *DemoRecorder(int Recorder) override;
	CDemoRecorder (&DemoRecorders())[RECORDER_MAX];

	// 合影渲染：把外部合成的快照装成当前快照，让既有渲染管线照常绘制。
	// 只接受完整快照（不走 delta），并直接替换 SNAP_CURRENT / SNAP_PREV 两个槽。
	bool ApplySyntheticSnapshot(const void *pData, int Size, int Tick) override;
	void ClearSyntheticSnapshot() override;
	bool RequestPoseScreenshot(const char *pFilename, int Scale = 1, bool KeepSession = false) override;
	// 本帧是否要把整幅画面画进超采样离屏目标（Begin 失败时为 false，退回窗口截图）。
	bool m_PoseOffscreenActive = false;
	// 请求的倍数（1 = 直接抓窗口帧缓冲）；越界值在 RequestPoseScreenshot 里归一。
	int m_PoseScreenshotScale = 1;
	// 拍摄期间临时覆盖的 cl_overlay_entities；-1 表示没有覆盖。
	int m_PoseEntityOverlayPrevious = -1;
	// 开始/结束超采样离屏帧：结束时读回图像并按截图规则落盘，失败则退回窗口截图。
	bool BeginPoseOffscreenCapture();
	void FinishPoseOffscreenCapture();

	// 挂起的合影截图：非空时渲染完成后立即抓帧，然后把合成快照撤掉。
	char m_aPoseScreenshotPath[IO_MAX_PATH_LENGTH] = "";
	bool m_PoseScreenshotPending = false;
	// 本帧已提交截图请求，Swap 之后用它触发合成快照复位。
	bool m_PoseScreenshotHandled = false;
	// 进入会话的那一帧画的还是菜单/上一份画面：等合影真正画过两帧再抓图。
	int m_PoseScreenshotWarmupFrames = 0;
	// 皮肤等待的起始时刻（0 = 没在等）。社区皮肤是异步加载的，等太久必须放行，
	// 否则断网/下载失败时渲染会永远卡住。
	int64_t m_PoseSkinWaitStart = 0;
	// 皮肤闸门一次抓帧只判定一次：判定通过后渲染前/渲染后两次检查都直接放行。
	// 否则渲染后那次会把等待计时重置，离屏帧刚开画又要等最多 5 秒，这期间客户端
	// 一直按 N 倍分辨率渲染（Vulkan 上还会带着活动渲染目标 Swap）。
	bool m_PoseSkinsGatePassed = false;

	// 合影会话是否进行中。进行中时 demo 播放器被暂停，合成快照不会被覆盖。
	bool m_PoseSessionActive = false;
	CSnapshotBuffer m_aPosePresentationSnapshots[NUM_SNAPSHOT_TYPES];
	int m_PoseCurrentSnapshot = -1;
	int m_PosePreviousSnapshot = -1;
	// 合影取景：进入会话时按所有 Tee 的包围盒算一次，之后由预览 HUD 缩放/平移。
	vec2 m_PoseCameraCenter = vec2(0.0f, 0.0f);
	float m_PoseCameraZoom = 1.0f;
	// 自动适配出来的取景原样保留，HUD 的「适配取景」直接回到这一份。
	vec2 m_PoseFitCenter = vec2(0.0f, 0.0f);
	float m_PoseFitZoom = 1.0f;
	// zoom=1 时可见世界宽高：把 HUD 的像素位移换算成世界位移。
	float m_PoseViewBaseWidth = 0.0f;
	float m_PoseViewBaseHeight = 0.0f;
	// 当前会话的 .poses 路径（HUD 拼输出文件名的默认值）。
	char m_aPoseSource[IO_MAX_PATH_LENGTH] = "";
	// 拍一张后继续留在预览里（HUD 连拍），渲染则出图即收尾。
	bool m_PoseCaptureKeepSession = false;
	// 成片锐化强度（0-100，0 = 不处理）。只作用于超采样离屏成片。
	int m_PoseSharpenAmount = 0;
	// 合影会话保持的合成快照（退出时用来恢复，以及视频导出期间反复应用）。
	CSnapshotBuffer m_PoseSnapshot;
	int m_PoseSnapshotSize = 0;
	int m_PoseSnapshotTick = 0;
	// 合影视频导出：还要录多少秒（<= 0 表示不在录制）。
	float m_PoseVideoSecondsLeft = 0.0f;
	// 目标总秒数与已写帧数：用帧数判断结束，避免浮点累减提前/延后一帧。
	float m_PoseVideoTotalSeconds = 0.0f;
	int m_PoseVideoFramesWritten = 0;
	// 录制起步同样要跳过菜单帧，否则成片开头会出现回放列表。
	int m_PoseVideoWarmupFrames = 0;
	// 合影视频导出期间主动推进一帧录制；秒数用完就收尾。
	void AdvancePoseVideo();
	// 抓帧前的皮肤闸门：就绪或超时才放行，期间负责推进皮肤加载。
	bool PoseSkinsReadyForCapture();

	// 视频导出离屏帧：导出 FSAA（qm_video_fsaa）或输出大于窗口时，整段录制把
	// 每帧画面画进跨帧复用的离屏目标（可选多采样），读回后经 SubmitOffscreenFrame
	// 提交编码；窗口照常回绘预览。Begin 失败时一次性降级回读窗口帧缓冲的旧路径。
	SVideoOffscreenPlan m_VideoOffscreenPlan;
	bool m_VideoOffscreenFailed = false;

	void AutoScreenshot_Start() override;
	void AutoStatScreenshot_Start() override;
	void AutoScreenshot_Cleanup();
	void AutoStatScreenshot_Cleanup();

	void AutoCSV_Start() override;
	void AutoCSV_Cleanup();

	void ServerBrowserUpdate() override;

	void HandleConnectAddress(const NETADDR *pAddr);
	void HandleConnectLink(const char *pLink);
	void HandleDemoPath(const char *pPath);
	void HandlePosesPath(const char *pPath);
	void HandleMapPath(const char *pPath);

	virtual void InitChecksum();
	virtual int HandleChecksum(int Conn, CUuid Uuid, CUnpacker *pUnpacker);

	// gfx
	void Notify(const char *pTitle, const char *pMessage) override;
	void OnWindowResize() override;
	void QueueVSyncChange(bool State) override;
	void BenchmarkQuit(int Seconds, const char *pFilename);

	void EnsureWindowShown();
	void OnStartupProgress(EStartupStage Stage) override;
	void UpdateAndSwap() override;

	// DDRace

	void GenerateTimeoutSeed() override;
	void GenerateTimeoutCodes(const NETADDR *pAddrs, int NumAddrs);

	const char *GetCurrentMap() const override;
	const char *GetCurrentMapPath() const override;
	bool PoseSessionActive() const override { return m_PoseSessionActive; }
	// 抓帧那几帧为真：HUD/状态栏/聊天据此让位，成片只留世界与名字牌。
	bool PoseCaptureActive() const override { return m_PoseScreenshotPending || m_PoseScreenshotHandled || m_PoseOffscreenActive; }
	const char *PendingPoseMapPath() const override { return m_aPendingPoseMapPath; }
	void ClearPendingPoseMapPath() override { m_aPendingPoseMapPath[0] = '\0'; }
	bool PoseCameraView(vec2 *pCenter, float *pZoom) const override;
	void PoseCameraZoomBy(float Factor) override;
	void PoseCameraPanFraction(float FracX, float FracY) override;
	void PoseCameraFit() override;
	float PoseCameraZoomLevel() const override;
	const char *PoseSource() const override { return m_aPoseSource; }
	bool RequestPoseCapture(const char *pFilename, int Scale, bool KeepSession, int Sharpen = 0, bool EntityLayer = false) override;

	void RaceRecord_Start(const char *pFilename) override;
	void RaceRecord_Stop() override;
	bool RaceRecord_IsRecording() override;
	EDemoMarkerResult AddDemoMarker() override;

	int m_DemoSourceStorageType = IStorage::TYPE_ALL_OR_ABSOLUTE;
	int DemoSourceStorageType() const override { return m_DemoSourceStorageType; }
	std::shared_ptr<CDemoExportJob> StartDemoExport(const std::string &Source, const std::string &Destination, const std::vector<SDemoSliceSegment> &vSegments,
		DEMOFUNC_FILTER pFilter, bool ReplaceExisting, std::function<bool()> &&ExportCamera) override;
	void DemoSliceBegin() override;
	void DemoSliceEnd() override;
	bool DemoSlice(const char *pDstPath, CLIENTFUNC_FILTER pfnFilter, void *pUser) override;
	bool DemoSlice(const char *pDstPath, const std::vector<SDemoSliceSegment> &vSegments, CLIENTFUNC_FILTER pfnFilter, void *pUser) override;
	void SaveReplay(int Length, const char *pFilename = "") override;

	bool EditorHasUnsavedData() const override { return m_pEditor && m_pEditor->HasUnsavedData(); }

	IFriends *Foes() override { return &m_Foes; }

	void GetSmoothFreezeTick(int *pSmoothTick, float *pSmoothIntraTick, float MixAmount) override;
	void GetSmoothTick(int *pSmoothTick, float *pSmoothIntraTick, float MixAmount) override;

	void AddWarning(const SWarning &Warning) override;
	std::optional<SWarning> CurrentWarning() override;
	std::vector<SWarning> &&QuittingWarnings() { return std::move(m_vQuittingWarnings); }

	CChecksumData *ChecksumData() override { return &m_Checksum.m_Data; }
	EConnectivity UdpConnectivity(int NetType) override;

	bool ViewLink(const char *pLink) override;
	bool ViewFile(const char *pFilename) override;

#if defined(CONF_FAMILY_WINDOWS)
	void ShellRegister() override;
	void ShellUnregister() override;
#endif

	std::optional<int> ShowMessageBox(const IGraphics::CMessageBox &MessageBox) override;
	void GetGpuInfoString(char (&aGpuInfo)[512]) override;
	void SetLoggers(std::shared_ptr<ILogger> &&pFileLogger, std::shared_ptr<ILogger> &&pStdoutLogger, std::shared_ptr<ILogger> &&pPerfFileLogger);
};

#endif
