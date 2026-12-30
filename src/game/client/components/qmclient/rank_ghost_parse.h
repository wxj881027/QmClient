#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_PARSE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_PARSE_H

// 后台任务独占播放器、协议处理器和临时文件，完成后由主线程接收轨迹、回合起点和时间线。

#include "rank_ghost.h"

#include <base/hash.h>
#include <base/mem.h>

#include <engine/client/ghost.h>
#include <engine/shared/demo.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>
#include <engine/shared/network.h>
#include <engine/shared/protocol.h>
#include <engine/shared/snapshot.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/components/ghost.h>
#include <game/teamscore.h>

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <vector>

// 源录像的回合起点与当前在线服务器无关。只读取布局完整的游戏状态对象。
inline std::optional<int> QmReplayRoundStart(const CSnapshot &Snapshot, bool Sixup)
{
	const int Type = Sixup ? static_cast<int>(protocol7::NETOBJTYPE_GAMEDATA) : static_cast<int>(NETOBJTYPE_GAMEINFO);
	const int Index = Snapshot.GetItemIndex(Type << 16);
	if(Index < 0)
		return std::nullopt;
	const int Size = Snapshot.GetItemSize(Index);
	if(Sixup && Size == sizeof(protocol7::CNetObj_GameData))
	{
		protocol7::CNetObj_GameData Data;
		mem_copy(&Data, Snapshot.GetItem(Index)->Data(), sizeof(Data));
		return Data.m_GameStartTick;
	}
	if(!Sixup && Size == sizeof(CNetObj_GameInfo))
	{
		CNetObj_GameInfo Info;
		mem_copy(&Info, Snapshot.GetItem(Index)->Data(), sizeof(Info));
		return Info.m_RoundStartTick;
	}
	return std::nullopt;
}

// 单个参与者的轨迹与外观（主选手与多轨模式下的其他 Tee 共用）
struct STrackContext
{
	qm_ghost_path::CChunkedPath<CGhostCharacter> m_Path;
	std::string m_Filename;
	CGhostSkin m_Skin{};
	char m_aOwner[MAX_NAME_LENGTH] = "";
	int m_Cid = -1;
	// 首次记录到有效帧时的队伍号：sidecar/HUD 分组按跑图队伍，而不是 demo 末尾退队后的 0。
	int m_Team = -1;
	bool m_FoundClientInfo = false;
	bool m_SawDeepFreeze = false;

	// 结算时玩家可能已离队/重置，轨迹归属优先采用跑图期间记录的首个有效队伍。
	int TeamOr(int LiveTeam) const
	{
		return m_Team >= TEAM_FLOCK && m_Team < NUM_DDRACE_TEAMS ? m_Team : LiveTeam;
	}

	bool AddFrame(const CGhostCharacter &Frame, const CNetObj_DDNetCharacter *pCharacter)
	{
		if(!m_Path.Add(Frame))
			return false;
		if(pCharacter && pCharacter->m_FreezeEnd == -1)
			m_SawDeepFreeze = true;
		return true;
	}
};

class CReplayRoster
{
	std::array<bool, MAX_CLIENTS> m_aListed{};
	bool m_AllowTeammates = false;

public:
	void Init(const qmclient::rank_demo::SEntry &Entry)
	{
		m_aListed.fill(!Entry.m_HasGhosts);
		m_AllowTeammates = Entry.m_HasGhosts && !Entry.m_vGhosts.empty();
		for(int Cid : Entry.m_vGhosts)
			if(Cid >= 0 && Cid < MAX_CLIENTS)
				m_aListed[Cid] = true;
	}

	bool IsListed(int Cid) const
	{
		return Cid >= 0 && Cid < MAX_CLIENTS && m_aListed[Cid];
	}

	// 官方名单可能只有完赛者。名单外只暂存与主选手同属非公共队伍的轨迹，
	// 直到确认深冻再用于回放，保留分身进入深冻前的位置。
	bool CanRecord(int Cid, int PrimaryTeam, int Team) const
	{
		return IsListed(Cid) || (m_AllowTeammates && PrimaryTeam > TEAM_FLOCK && PrimaryTeam < TEAM_SUPER && Team == PrimaryTeam);
	}

	bool IsPlayable(const STrackContext &Track) const
	{
		constexpr int MIN_PATH_TICKS = 25;
		return Track.m_Path.Size() >= MIN_PATH_TICKS && (IsListed(Track.m_Cid) || (m_AllowTeammates && Track.m_SawDeepFreeze));
	}

	// 官方名单外的同队轨迹只用于保留深冻分身，且结算时仍须属于主选手队伍；
	// 中途加入又离队的玩家即使曾经同队并深冻过，也不能混进影子或写成队伍 0。
	bool IsPlayableForTeam(const STrackContext &Track, int TrackTeam, int PrimaryTeam) const
	{
		if(IsListed(Track.m_Cid))
			return IsPlayable(Track);
		if(PrimaryTeam <= TEAM_FLOCK || PrimaryTeam >= TEAM_SUPER || TrackTeam != PrimaryTeam)
			return false;
		return IsPlayable(Track);
	}

	// 额外轨迹不能挤占原名单的采样预算。到达上限时退回只回放名单内的角色。
	size_t KeepListedOnly(std::map<int, STrackContext> &Tracks)
	{
		m_AllowTeammates = false;
		size_t Remaining = 0;
		for(auto &[Cid, Track] : Tracks)
		{
			if(IsListed(Cid))
				Remaining += Track.m_Path.Size();
			else
				Track.m_Path.Reset();
		}
		return Remaining;
	}
};

// demo 解析期间的状态，独立于主客户端，避免打断正常游戏
struct SParseContext
{
	CSnapshotDelta m_Delta;
	CSnapshotDelta m_DeltaSixup;
	std::unique_ptr<CDemoPlayer> m_pPlayer;
	CNetObjHandler m_NetObjHandler;
	// 0.7 回放的消息用独立协议解包（对象类型编号与 0.6 不同）
	protocol7::CNetObjHandler m_NetObjHandler7;

	// 按 cid 分轨：单轨模式只有主选手一条，多轨模式包含回放里所有 Tee
	std::map<int, STrackContext> m_Tracks;
	char m_aMapName[64] = "";
	SHA256_DIGEST m_MapSha256{};

	size_t m_PathSamples = 0;
	bool m_LimitExceeded = false;
	int m_RunStart = 0;
	int m_RunEnd = 0;
	// 官方 watch 回放不一定带 race 起止标记：缺标记时按"整段回放就是这一轮"处理
	bool m_HasRunMarkers = true;
	// 无标记时的实际结束 tick（解析过程中观察到的最大 tick）
	int m_LastSeenTick = 0;
	int m_Cid = 0;
	CReplayRoster m_Roster;
	int m_aTeams[MAX_CLIENTS] = {};
	// 观战者判定缓存（cid → 是否观战）
	std::map<int, bool> m_aSpectatorCache;
	// 是否在解析中看到过 run 终点之后的快照，用于识别被截断的回放
	bool m_ReachedRunEnd = false;

	// 与服务端最大客户端数一致；旧值 64 会在大房间回放里静默丢掉后半玩家。
	static constexpr int MAX_TRACKS = MAX_CLIENTS;

	SParseContext();
};

// 查看时间线的 sidecar 路径与事务写入由解析/查看/job 共用，避免三处各写一套。
namespace qmclient::rank_ghost
{
	bool ViewTimelinePathFor(IStorage *pStorage, const char *pGhostStoragePath, char *pBuf, size_t BufSize);
	bool WriteViewTimelineFile(IStorage *pStorage, const char *pGhostStoragePath, const SViewTimeline &Timeline);
}

// 头文件中前向声明的解析状态
struct CRankGhost::SParseState final : public IJob, private CDemoPlayer::IListener
{
	enum class EResult
	{
		INVALID,
		LOAD_FAILED,
		WRONG_MAP,
		NO_TRACKS,
		WRITE_FAILED,
		SUCCESS,
	};

	IStorage *m_pStorage = nullptr;
	std::shared_ptr<SDemoImport> m_pSourceOwner;
	std::string m_Filename;
	std::string m_GhostFilename;
	std::string m_Owner;
	std::string m_Map;
	SHA256_DIGEST m_MapSha{};
	unsigned m_MapCrc = 0;
	bool m_MetadataOnly = false;
	bool m_RebuildOnly = false;
	std::atomic<int> m_Percent{0};
	EResult m_Result = EResult::INVALID;
	std::optional<qmclient::rank_ghost::SReplayMetadata> m_Metadata;

	SParseState() { Abortable(true); }
	void Run() override;
	void Decode();
	void PrepareTracks();
	void PrepareTimeline();
	std::unique_ptr<demo_output::CTransaction> m_pTimeline;
	std::string m_TimelinePath;
	void OnDemoPlayerSnapshot(void *pData, int Size) override;
	void OnDemoPlayerMessage(void *pData, int Size) override;
	void RecordViewTimeline(const CSnapshot *pSnapshot, int RelTick, int SwitchTeam);
	void RecordViewMessage(int RelTick, EViewMessageType Type, const int *pData, int NumInts);
	void RecordViewItems(const CSnapshot &Snapshot, int Tick);

	std::vector<STrackContext *> m_vpTracks;
	std::vector<std::unique_ptr<demo_output::CTransaction>> m_vpOutputs;
	std::string m_GroupDir;
	int m_TimeMs = 0;
	SParseContext m_Context;
	SRecordedWorld m_RecordedWorld;
	std::vector<SViewEvent> m_vEvents;
	std::vector<SViewSwitchState> m_vSwitchStates;
	std::vector<SViewMessage> m_vMessages;
};

#endif
