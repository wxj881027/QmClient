/* Copyright © 2026 BestProject Team */
// Rank 1 回放的 demo 解析：快照解码、按 cid 分轨、生成 .gho 与查看时间线。
// 与清单拉取、查看模式分开，解析状态只在这里维护。

#include "rank_ghost_parse.h"

#include "ghost_team_metadata.h"
#include "rank_demo_cache.h"
#include "rank_view_timeline.h"

#include <base/log.h>
#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/client/ghost.h>
#include <engine/engine.h>
#include <engine/map.h>
#include <engine/shared/compression.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/network.h>
#include <engine/shared/protocolglue.h>
#include <engine/shared/qm_rank_ghost.h>
#include <engine/shared/snapshot.h>
#include <engine/storage.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/components/ghost.h>
#include <game/client/gameclient.h>
#include <game/gamecore.h>
#include <game/localization.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace qmclient::rank_ghost
{
	// sidecar 缓存路径：多轨组 <base>/events.qmevt，单轨迹 <base>.qmevt。
	bool ViewTimelinePathFor(IStorage *pStorage, const char *pGhostStoragePath, char *pBuf, size_t BufSize)
	{
		if(pStorage == nullptr || pGhostStoragePath == nullptr || pBuf == nullptr || BufSize == 0)
			return false;
		char aBase[IO_MAX_PATH_LENGTH];
		str_copy(aBase, pGhostStoragePath, sizeof(aBase));
		const size_t Len = str_length(aBase);
		if(Len > 4 && str_endswith(aBase, ".gho"))
			aBase[Len - 4] = '\0';
		if(pStorage->FolderExists(aBase, IStorage::TYPE_SAVE) && !qmclient::rank_demo::ListCacheFiles(pStorage, aBase, ".gho").empty())
		{
			str_format(pBuf, BufSize, "%s/events.qmevt", aBase);
			return true;
		}
		str_format(pBuf, BufSize, "%s.qmevt", aBase);
		return true;
	}

	// 统一事务写入路径；失败由调用方记录到可见状态，不再静默吞掉。
	bool WriteViewTimelineFile(IStorage *pStorage, const char *pGhostStoragePath, const SViewTimeline &Timeline)
	{
		char aPath[IO_MAX_PATH_LENGTH];
		if(pStorage == nullptr || !ViewTimelinePathFor(pStorage, pGhostStoragePath, aPath, sizeof(aPath)))
			return false;
		// 空时间线也要清掉旧 sidecar，否则损坏的旧缓存会让下次加载持续失败并反复触发重建。
		if(Timeline.m_vEvents.empty() && Timeline.m_vSwitchStates.empty() && Timeline.m_vMessages.empty())
		{
			pStorage->RemoveFile(aPath, IStorage::TYPE_SAVE);
			return true;
		}
		try
		{
			demo_output::CTransaction Output;
			if(!Output.Prepare(*pStorage, aPath))
			{
				log_error("rank_ghost", "failed to prepare view timeline transaction '%s'", aPath);
				return false;
			}
			std::unique_ptr<void, decltype(&io_close)> pFile(io_open(Output.Filename(), IOFLAG_WRITE), io_close);
			if(!pFile)
			{
				log_error("rank_ghost", "failed to open view timeline '%s'", aPath);
				return false;
			}
			const bool Written = qmclient::rank_ghost::WriteViewTimeline(pFile.get(), Timeline) &&
					     io_flush(pFile.get()) == 0 && io_error(pFile.get()) == 0;
			const bool Closed = io_close(pFile.release()) == 0;
			if(!Written || !Closed || !Output.Publish())
			{
				log_error("rank_ghost", "failed to publish view timeline '%s'", aPath);
				return false;
			}
			log_info("rank_ghost", "view timeline written: %d events, %d switch states, %d messages ('%s')",
				(int)Timeline.m_vEvents.size(), (int)Timeline.m_vSwitchStates.size(), (int)Timeline.m_vMessages.size(), aPath);
			return true;
		}
		catch(const std::exception &Exception)
		{
			log_error("rank_ghost", "failed to publish view timeline: %s", Exception.what());
			return false;
		}
	}
} // namespace qmclient::rank_ghost

namespace
{
	constexpr auto PARSE_TIME_BUDGET = std::chrono::milliseconds(1);

	using qmclient::rank_demo::ListCacheFiles;
	using qmclient::rank_demo::SCacheNameTime;

	// 按 CGhostRecorder 的格式写 ghost 文件。
	// 不使用 recorder 类是因为它的 Kernel() 依赖接口注册时才注入的指针，
	// 组件内直接构造的实例无法取得 storage。
	class CGhostFileWriter
	{
		IOHANDLE m_File = nullptr;
		alignas(uint32_t) unsigned char m_aBuffer[MAX_CHUNK_SIZE] = {};
		size_t m_BufferUsed = 0;
		int m_BufferNumItems = 0;
		int m_BufferType = -1;
		size_t m_BufferItemSize = 0;
		bool m_Failed = false;

		void ResetBuffer()
		{
			m_BufferUsed = 0;
			m_BufferNumItems = 0;
			m_BufferType = -1;
			m_BufferItemSize = 0;
		}

		bool FlushChunk()
		{
			if(m_BufferNumItems == 0)
			{
				ResetBuffer();
				return !m_Failed;
			}
			uint8_t *pData = nullptr;
			size_t DataSize = 0;
			char aError[256];
			if(!qm_rank_ghost_encode_chunk(m_BufferType, m_aBuffer, m_BufferNumItems, m_BufferItemSize, &pData, &DataSize, aError, sizeof(aError)) || pData == nullptr)
			{
				m_Failed = true;
				ResetBuffer();
				return false;
			}
			const bool Written = DataSize >= 4 && io_write(m_File, pData, 4) == 4 && io_write(m_File, pData + 4, static_cast<unsigned>(DataSize - 4)) == DataSize - 4;
			qm_rank_ghost_free_bytes(pData, DataSize);
			if(!Written)
			{
				m_Failed = true;
				ResetBuffer();
				return false;
			}
			ResetBuffer();
			return true;
		}

	public:
		bool Open(IStorage *pStorage, const char *pPath, const char *pMap, const SHA256_DIGEST &MapSha256, const char *pOwner, int NumTicks, int TimeMs)
		{
			m_File = pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
			if(m_File == nullptr)
				return false;

			CGhostHeader Header;
			mem_zero(&Header, sizeof(Header));
			mem_copy(Header.m_aMarker, "TWGHOST", 7);
			Header.m_Version = 6;
			str_copy(Header.m_aOwner, pOwner);
			str_copy(Header.m_aMap, pMap);
			Header.m_MapSha256 = MapSha256;
			uint_to_bytes_be(Header.m_aNumTicks, NumTicks);
			uint_to_bytes_be(Header.m_aTime, TimeMs);
			if(io_write(m_File, &Header, sizeof(Header)) != sizeof(Header))
			{
				io_close(m_File);
				m_File = nullptr;
				return false;
			}

			m_Failed = false;
			ResetBuffer();
			return true;
		}

		bool WriteData(int Type, const void *pData, size_t Size)
		{
			if(m_File == nullptr || m_Failed || pData == nullptr || Size == 0 || Size > MAX_ITEM_SIZE || Size % sizeof(uint32_t) != 0)
				return false;
			if(m_BufferNumItems != 0 && (m_BufferType != Type || m_BufferItemSize != Size))
			{
				if(!FlushChunk())
					return false;
			}
			if(m_BufferUsed + Size > sizeof(m_aBuffer) || m_BufferNumItems >= NUM_ITEMS_PER_CHUNK)
			{
				if(!FlushChunk())
					return false;
			}
			mem_copy(m_aBuffer + m_BufferUsed, pData, Size);
			m_BufferUsed += Size;
			m_BufferType = Type;
			m_BufferItemSize = Size;
			m_BufferNumItems++;
			if(m_BufferNumItems >= NUM_ITEMS_PER_CHUNK)
				FlushChunk();
			return !m_Failed;
		}

		bool Close()
		{
			if(m_File == nullptr)
				return !m_Failed;
			const bool Flushed = FlushChunk() && io_flush(m_File) == 0 && io_error(m_File) == 0;
			const bool Closed = io_close(std::exchange(m_File, nullptr)) == 0;
			m_Failed |= !Flushed || !Closed;
			return !m_Failed;
		}
	};
	int FindObjItemIndex(const CSnapshot *pSnapshot, int Type, int Id)
	{
		const int NumItems = pSnapshot->NumItems();
		for(int i = 0; i < NumItems; i++)
		{
			if(pSnapshot->GetItemType(i) == Type && pSnapshot->GetItem(i)->Id() == Id)
				return i;
		}
		return -1;
	}

	// 演示影子只需要位置等渲染信息，提取方式与 CGhost::GetGhostCharacter 保持一致
	void CopyGhostCharacter(CGhostCharacter &Out, const CNetObj_Character &Char, const CNetObj_DDNetCharacter *pDDNetChar, int GhostTick)
	{
		Out.m_X = Char.m_X;
		Out.m_Y = Char.m_Y;
		Out.m_VelX = Char.m_VelX;
		// m_VelY 专用于显式冻结标记：转换产物不再用 WEAPON_NINJA 冒充冻结，
		// 真实忍者帧因此能正常显示；旧版 .gho 才回退到武器判定。
		Out.m_VelY = QmEncodeGhostFreezeMarker(pDDNetChar != nullptr ? QmGhostFreezeTicksFromEnd(pDDNetChar->m_FreezeEnd, GhostTick) : 0);
		Out.m_Angle = Char.m_Angle;
		Out.m_Direction = QmEncodeGhostDirection(Char.m_Direction, pDDNetChar != nullptr ? pDDNetChar->m_StrongWeakId : 0,
			(Char.m_Jumped & 1) != 0, (Char.m_Jumped & 2) != 0);
		Out.m_Weapon = Char.m_Weapon;
		Out.m_HookState = Char.m_HookState;
		Out.m_HookX = Char.m_HookX;
		Out.m_HookY = Char.m_HookY;
		Out.m_AttackTick = Char.m_AttackTick;
		Out.m_Tick = GhostTick;
	}

	// 队伍只写 sidecar，不改 .gho 二进制布局；旧缓存没有这份文件时按未知队伍处理。
	bool WriteGhostTeamMetadataForTracks(IStorage *pStorage, const char *pPath, bool Group, const std::vector<STrackContext *> &vpTracks, const SParseContext &Parse)
	{
		std::vector<SGhostTeamEntry> vEntries;
		for(size_t i = 0; i < vpTracks.size(); i++)
		{
			const STrackContext *pTrack = vpTracks[i];
			const int Team = pTrack->TeamOr(pTrack->m_Cid >= 0 && pTrack->m_Cid < MAX_CLIENTS ? Parse.m_aTeams[pTrack->m_Cid] : -1);
			if(Team < TEAM_FLOCK || Team >= NUM_DDRACE_TEAMS)
				continue;
			char aFilename[IO_MAX_PATH_LENGTH];
			if(Group)
				str_format(aFilename, sizeof(aFilename), "%02d.gho", (int)i);
			else
				str_copy(aFilename, QmGhostBasename(pPath).c_str(), sizeof(aFilename));
			vEntries.push_back({aFilename, Team});
		}

		char aMetadataPath[IO_MAX_PATH_LENGTH];
		if(Group)
			str_format(aMetadataPath, sizeof(aMetadataPath), "%s/%s", pPath, QmGhostTeamMetadataName());
		else
			str_copy(aMetadataPath, QmGhostTeamMetadataForSingleFile(pPath).c_str(), sizeof(aMetadataPath));
		return QmWriteGhostTeamMetadata(pStorage, aMetadataPath, vEntries);
	}

	// 尝试抓取某 cid 的皮肤与名字（ClientInfo 更新频率低，遇到就记下）
	void ExtractClientInfo(SParseContext &Parse, const CSnapshot *pSnapshot, int Cid, STrackContext &Track)
	{
		if(Track.m_FoundClientInfo)
			return;
		if(Parse.m_pPlayer->IsSixup())
		{
			const int Index = FindObjItemIndex(pSnapshot, protocol7::NETOBJTYPE_DE_CLIENTINFO, Cid);
			if(Index < 0 || Parse.m_NetObjHandler7.ValidateObj(protocol7::NETOBJTYPE_DE_CLIENTINFO, pSnapshot->GetItem(Index)->Data(), pSnapshot->GetItemSize(Index)) != 0)
				return;
			protocol7::CNetObj_De_ClientInfo Info;
			mem_copy(&Info, pSnapshot->GetItem(Index)->Data(), sizeof(Info));
			if(!IntsToStr(Info.m_aName, std::size(Info.m_aName), Track.m_aOwner, sizeof(Track.m_aOwner)))
				Track.m_aOwner[0] = '\0';
			Track.m_FoundClientInfo = true;
			return;
		}
		const int Index = FindObjItemIndex(pSnapshot, NETOBJTYPE_CLIENTINFO, Cid);
		if(Index < 0)
			return;

		CUnpacker Unpacker;
		Unpacker.Reset(pSnapshot->GetItem(Index)->Data(), pSnapshot->GetItemSize(Index));
		const void *pRaw = Parse.m_NetObjHandler.SecureUnpackObj(NETOBJTYPE_CLIENTINFO, &Unpacker);
		if(!pRaw)
			return;

		const CNetObj_ClientInfo *pInfo = (const CNetObj_ClientInfo *)pRaw;
		if(!IntsToStr(pInfo->m_aName, std::size(pInfo->m_aName), Track.m_aOwner, sizeof(Track.m_aOwner)))
			Track.m_aOwner[0] = '\0';
		mem_copy(Track.m_Skin.m_aSkin, pInfo->m_aSkin, sizeof(Track.m_Skin.m_aSkin));
		Track.m_Skin.m_UseCustomColor = pInfo->m_UseCustomColor;
		Track.m_Skin.m_ColorBody = pInfo->m_ColorBody;
		Track.m_Skin.m_ColorFeet = pInfo->m_ColorFeet;
		Track.m_FoundClientInfo = true;
	}

	// 解包某个 cid 的 Character（含 DDNet 扩展），返回是否成功。
	// SecureUnpackObj 返回的是处理器内部共享的暂存缓冲区，必须先完整拷贝再继续解包。
	bool UnpackCharacter(SParseContext &Parse, const CSnapshot *pSnapshot, int Cid, CNetObj_Character &OutChar, const CNetObj_DDNetCharacter *&pOutDDNet)
	{
		if(Parse.m_pPlayer->IsSixup())
		{
			const int Index = FindObjItemIndex(pSnapshot, protocol7::NETOBJTYPE_CHARACTER, Cid);
			if(Index < 0 || Parse.m_NetObjHandler7.ValidateObj(protocol7::NETOBJTYPE_CHARACTER, pSnapshot->GetItem(Index)->Data(), pSnapshot->GetItemSize(Index)) != 0)
				return false;
			protocol7::CNetObj_Character Char;
			mem_copy(&Char, pSnapshot->GetItem(Index)->Data(), sizeof(Char));
			OutChar = {};
			OutChar.m_X = Char.m_X;
			OutChar.m_Y = Char.m_Y;
			OutChar.m_VelX = Char.m_VelX;
			OutChar.m_Angle = Char.m_Angle;
			OutChar.m_Direction = Char.m_Direction;
			OutChar.m_Jumped = Char.m_Jumped;
			OutChar.m_Weapon = Char.m_Weapon;
			OutChar.m_HookState = Char.m_HookState;
			OutChar.m_HookX = Char.m_HookX;
			OutChar.m_HookY = Char.m_HookY;
			OutChar.m_AttackTick = Char.m_AttackTick;
			pOutDDNet = nullptr;
			return true;
		}
		const int Index = FindObjItemIndex(pSnapshot, NETOBJTYPE_CHARACTER, Cid);
		if(Index < 0)
			return false;

		CUnpacker Unpacker;
		Unpacker.Reset(pSnapshot->GetItem(Index)->Data(), pSnapshot->GetItemSize(Index));
		const void *pRawChar = Parse.m_NetObjHandler.SecureUnpackObj(NETOBJTYPE_CHARACTER, &Unpacker);
		if(!pRawChar)
			return false;
		mem_copy(&OutChar, pRawChar, sizeof(OutChar));

		pOutDDNet = nullptr;
		const int ExtIndex = FindObjItemIndex(pSnapshot, NETOBJTYPE_DDNETCHARACTER, Cid);
		if(ExtIndex >= 0)
		{
			CUnpacker ExtUnpacker;
			ExtUnpacker.Reset(pSnapshot->GetItem(ExtIndex)->Data(), pSnapshot->GetItemSize(ExtIndex));
			pOutDDNet = (const CNetObj_DDNetCharacter *)Parse.m_NetObjHandler.SecureUnpackObj(NETOBJTYPE_DDNETCHARACTER, &ExtUnpacker);
		}
		return true;
	}

	// 判断 cid 是否观战者（结果按 cid 缓存），观战者不参与跑图
	bool IsSpectatorCid(SParseContext &Parse, const CSnapshot *pSnapshot, int Cid)
	{
		const auto CacheIt = Parse.m_aSpectatorCache.find(Cid);
		if(CacheIt != Parse.m_aSpectatorCache.end())
			return CacheIt->second;
		bool Spectator = true;
		const int Index = FindObjItemIndex(pSnapshot, NETOBJTYPE_PLAYERINFO, Cid);
		if(Index >= 0)
		{
			CUnpacker Unpacker;
			Unpacker.Reset(pSnapshot->GetItem(Index)->Data(), pSnapshot->GetItemSize(Index));
			const void *pRaw = Parse.m_NetObjHandler.SecureUnpackObj(NETOBJTYPE_PLAYERINFO, &Unpacker);
			if(pRaw)
				Spectator = ((const CNetObj_PlayerInfo *)pRaw)->m_Team == TEAM_SPECTATORS;
		}
		Parse.m_aSpectatorCache.emplace(Cid, Spectator);
		return Spectator;
	}

	void ExtractCharacter(SParseContext &Parse, const CSnapshot *pSnapshot, int Tick)
	{
		// 单人成绩也可能有参与跑图的深冻分身。
		const int NumItems = pSnapshot->NumItems();
		for(int i = 0; i < NumItems; i++)
		{
			if(pSnapshot->GetItemType(i) != (Parse.m_pPlayer->IsSixup() ? (int)protocol7::NETOBJTYPE_CHARACTER : (int)NETOBJTYPE_CHARACTER))
				continue;
			const int Cid = pSnapshot->GetItem(i)->Id();
			if(Cid < 0 || Cid >= MAX_CLIENTS)
				continue;
			if(!Parse.m_Roster.CanRecord(Cid, Parse.m_aTeams[Parse.m_Cid], Parse.m_aTeams[Cid]))
				continue;
			auto TrackIt = Parse.m_Tracks.find(Cid);
			if(TrackIt == Parse.m_Tracks.end())
			{
				if((int)Parse.m_Tracks.size() >= SParseContext::MAX_TRACKS)
					continue;
				// 观战者不参与跑图，直接排除（避免静止 Tee 混入轨迹）
				if(!Parse.m_pPlayer->IsSixup() && IsSpectatorCid(Parse, pSnapshot, Cid))
					continue;
				TrackIt = Parse.m_Tracks.emplace(Cid, STrackContext{}).first;
				TrackIt->second.m_Cid = Cid;
				StrToInts(TrackIt->second.m_Skin.m_aSkin, std::size(TrackIt->second.m_Skin.m_aSkin), "default");
			}
			STrackContext &Track = TrackIt->second;
			if(Track.m_Team < TEAM_FLOCK || Track.m_Team >= NUM_DDRACE_TEAMS)
				Track.m_Team = Parse.m_aTeams[Cid];
			ExtractClientInfo(Parse, pSnapshot, Cid, Track);

			CNetObj_Character Char;
			const CNetObj_DDNetCharacter *pDDNetChar = nullptr;
			if(!UnpackCharacter(Parse, pSnapshot, Cid, Char, pDDNetChar))
				continue;
			CGhostCharacter GhostChar;
			CopyGhostCharacter(GhostChar, Char, pDDNetChar, Tick);
			if(!Track.m_vPath.empty() && Track.m_vPath.back().m_Tick >= Tick)
				continue;
			constexpr size_t MAX_PATH_SAMPLES = 256 * 1024 * 1024 / sizeof(CGhostCharacter);
			if(Parse.m_PathSamples >= MAX_PATH_SAMPLES)
			{
				Parse.m_PathSamples = Parse.m_Roster.KeepListedOnly(Parse.m_Tracks);
				if(!Parse.m_Roster.IsListed(Cid))
					continue;
			}
			if(Parse.m_PathSamples >= MAX_PATH_SAMPLES || !Track.AddFrame(GhostChar, pDDNetChar))
			{
				Parse.m_LimitExceeded = true;
				return;
			}
			++Parse.m_PathSamples;
		}
	}

} // namespace

SDemoDeltas::SDemoDeltas()
{
	// 与上游 demo_extract_chat 工具一致：snapshot delta 需要按对象类型设置静态大小
	CNetObjHandler NetObjHandler;
	for(int i = 0; i < NUM_NETOBJTYPES; i++)
		m_Delta.SetStaticsize(i, NetObjHandler.GetObjSize(i));

	protocol7::CNetObjHandler NetObjHandler7;
	// HACK: 只设置 0.7 首个版本存在的对象，避免新对象破坏 snapshot delta
	static const int OLD_NUM_NETOBJTYPES = 23;
	for(int i = 0; i < OLD_NUM_NETOBJTYPES; i++)
		m_DeltaSixup.SetStaticsize(i, NetObjHandler7.GetObjSize(i));
}

SParseContext::SParseContext() :
	m_pDeltas(std::make_unique<SDemoDeltas>())
{
}

// CDemoPlayer::Load 会读取并扫描整个 demo 找关键帧；放到后台工作线程后，
// 主线程只在完成时接回已载入的播放器。
class CQmRankGhostParseLoadJob final : public IJob
{
	std::unique_ptr<CRankGhost::SParseState> m_pState;
	IStorage *m_pStorage;
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	char m_aError[256] = "";
	bool m_Loaded = false;

	void Run() override
	{
		if(State() == STATE_ABORTED || !m_pState || !m_pState->m_Context.m_pPlayer)
			return;
		m_Loaded = m_pState->m_Context.m_pPlayer->Load(m_pStorage, m_aPath, IStorage::TYPE_SAVE, false) == 0;
		if(!m_Loaded)
			str_copy(m_aError, m_pState->m_Context.m_pPlayer->ErrorMessage(), sizeof(m_aError));
		if(m_Loaded && State() == STATE_ABORTED)
		{
			m_pState->m_Context.m_pPlayer->Stop();
			m_Loaded = false;
		}
	}

public:
	CQmRankGhostParseLoadJob(IStorage *pStorage, const char *pPath, std::unique_ptr<CRankGhost::SParseState> pState) :
		m_pState(std::move(pState)),
		m_pStorage(pStorage)
	{
		Abortable(true);
		str_copy(m_aPath, pPath);
	}

	~CQmRankGhostParseLoadJob() override
	{
		if(m_pState && m_pState->m_Context.m_pPlayer)
			m_pState->m_Context.m_pPlayer->Stop();
	}

	bool Loaded() const { return m_Loaded; }
	const char *Error() const { return m_aError; }
	std::unique_ptr<CRankGhost::SParseState> TakeState() { return std::move(m_pState); }
};

// 解析完成后的 ghost/时间线写盘放到后台工作线程；主线程完成状态发布、
// 加载槽位与提示，避免压缩和文件事务阻塞帧。
class CQmRankGhostWriteJob final : public IJob
{
public:
	enum class EResult
	{
		OK,
		INVALID,
		WRITE_FAILED,
		MULTI_WRITE_FAILED,
	};

private:
	std::unique_ptr<CRankGhost::SParseState> m_pState;
	IStorage *m_pStorage;
	bool m_EventRebuildOnly;
	char m_aGhostStoragePath[IO_MAX_PATH_LENGTH] = "";
	char m_aDefaultOwner[MAX_NAME_LENGTH] = "";
	EResult m_Result = EResult::INVALID;
	int m_NumTracks = 0;
	int m_TimeMs = 0;
	char m_aPrimaryOwner[MAX_NAME_LENGTH] = "";
	char m_aFailedPath[IO_MAX_PATH_LENGTH] = "";
	bool m_TimelineWriteFailed = false;

	void Run() override
	{
		if(State() == STATE_ABORTED || !m_pState)
			return;
		SParseContext &Parse = m_pState->m_Context;
		if(Parse.m_pPlayer)
			Parse.m_pPlayer->Stop();

		const int RunEnd = Parse.m_HasRunMarkers ? Parse.m_RunEnd : std::max(Parse.m_LastSeenTick, Parse.m_RunStart + 1);
		const bool TruncatedTail = Parse.m_HasRunMarkers && Parse.m_LastSeenTick > Parse.m_RunStart &&
					   Parse.m_LastSeenTick < Parse.m_RunEnd &&
					   Parse.m_RunEnd - Parse.m_LastSeenTick <= SERVER_TICK_SPEED;
		const int EffectiveRunEnd = TruncatedTail ? Parse.m_LastSeenTick : RunEnd;
		const int64_t RunTicks = static_cast<int64_t>(EffectiveRunEnd) - Parse.m_RunStart;
		const int64_t DurationMs = RunTicks * 1000 / SERVER_TICK_SPEED;
		m_TimeMs = DurationMs > 0 && DurationMs <= std::numeric_limits<int>::max() ? static_cast<int>(DurationMs) : 0;
		const bool RunComplete = !Parse.m_HasRunMarkers || Parse.m_ReachedRunEnd || TruncatedTail;
		if(TruncatedTail)
			log_info("rank_ghost", "replay ends %d ticks before the run end marker, using the last seen tick", Parse.m_RunEnd - Parse.m_LastSeenTick);

		std::vector<STrackContext *> vpTracks;
		// 结算阶段队伍可能已变化（完赛后离队/重置），但轨迹归属应使用跑图期间记录的首个有效队伍。
		const auto TeamOf = [&](const STrackContext &Track) {
			return Track.TeamOr(Track.m_Cid >= 0 && Track.m_Cid < MAX_CLIENTS ? Parse.m_aTeams[Track.m_Cid] : -1);
		};
		auto PrimaryIt = Parse.m_Tracks.find(Parse.m_Cid);
		const int PrimaryTeam = PrimaryIt != Parse.m_Tracks.end() ? TeamOf(PrimaryIt->second) :
									    (Parse.m_Cid >= 0 && Parse.m_Cid < MAX_CLIENTS ? Parse.m_aTeams[Parse.m_Cid] : -1);
		if(PrimaryIt != Parse.m_Tracks.end() && Parse.m_Roster.IsPlayableForTeam(PrimaryIt->second, TeamOf(PrimaryIt->second), PrimaryTeam))
			vpTracks.push_back(&PrimaryIt->second);
		for(auto &TrackEntry : Parse.m_Tracks)
		{
			if(TrackEntry.first == Parse.m_Cid || !Parse.m_Roster.IsPlayableForTeam(TrackEntry.second, TeamOf(TrackEntry.second), PrimaryTeam))
				continue;
			vpTracks.push_back(&TrackEntry.second);
		}

		if(vpTracks.empty() || !RunComplete || m_TimeMs <= 0)
		{
			m_Result = EResult::INVALID;
			return;
		}
		m_NumTracks = static_cast<int>(vpTracks.size());

		for(size_t i = 0; i < vpTracks.size(); i++)
		{
			STrackContext *pTrack = vpTracks[i];
			if(pTrack->m_aOwner[0] == '\0')
			{
				if(i == 0)
					str_copy(pTrack->m_aOwner, m_aDefaultOwner, sizeof(pTrack->m_aOwner));
				else
					str_format(pTrack->m_aOwner, sizeof(pTrack->m_aOwner), "Tee %" PRIzu, i);
			}
		}
		str_copy(m_aPrimaryOwner, vpTracks[0]->m_aOwner, sizeof(m_aPrimaryOwner));

		const auto WriteTimeline = [&]() {
			qmclient::rank_ghost::SViewTimeline Timeline;
			Timeline.m_vEvents.swap(m_pState->m_vEvents);
			Timeline.m_vSwitchStates.swap(m_pState->m_vSwitchStates);
			Timeline.m_vMessages.swap(m_pState->m_vMessages);
			m_TimelineWriteFailed = !qmclient::rank_ghost::WriteViewTimelineFile(m_pStorage, m_aGhostStoragePath, Timeline);
			Timeline.m_vEvents.swap(m_pState->m_vEvents);
			Timeline.m_vSwitchStates.swap(m_pState->m_vSwitchStates);
			Timeline.m_vMessages.swap(m_pState->m_vMessages);
		};

		if(m_EventRebuildOnly)
		{
			WriteTimeline();
			m_Result = EResult::OK;
			return;
		}

		const int StartTick = Parse.m_RunStart;
		auto WriteTrack = [&](CGhostFileWriter &Writer, STrackContext *pTrack, int NumTicks, const char *pPath) {
			if(!Writer.Open(m_pStorage, pPath, Parse.m_aMapName, Parse.m_MapSha256, pTrack->m_aOwner, NumTicks, m_TimeMs))
				return false;
			bool WriteOk = Writer.WriteData(GHOSTDATA_TYPE_START_TICK, &StartTick, sizeof(int));
			WriteOk = WriteOk && Writer.WriteData(GHOSTDATA_TYPE_SKIN, &pTrack->m_Skin, sizeof(CGhostSkin));
			for(const CGhostCharacter &Char : pTrack->m_vPath)
				WriteOk = WriteOk && Writer.WriteData(GHOSTDATA_TYPE_CHARACTER, &Char, sizeof(CGhostCharacter));
			return Writer.Close() && WriteOk;
		};

		if(vpTracks.size() == 1)
		{
			bool Published = false;
			try
			{
				demo_output::CTransaction Output;
				if(Output.Prepare(*m_pStorage, m_aGhostStoragePath))
				{
					CGhostFileWriter Writer;
					Published = WriteTrack(Writer, vpTracks[0], static_cast<int>(vpTracks[0]->m_vPath.size()), Output.Filename()) && Output.Publish();
				}
			}
			catch(const std::exception &Exception)
			{
				log_error("rank_ghost", "failed to publish ghost file: %s", Exception.what());
			}
			if(!Published)
			{
				m_Result = EResult::WRITE_FAILED;
				return;
			}
			if(!WriteGhostTeamMetadataForTracks(m_pStorage, m_aGhostStoragePath, false, vpTracks, Parse))
				log_error("rank_ghost", "failed to write ghost team metadata for '%s'", m_aGhostStoragePath);
		}
		else
		{
			char aGroupDir[IO_MAX_PATH_LENGTH];
			str_copy(aGroupDir, m_aGhostStoragePath, sizeof(aGroupDir));
			const size_t Len = str_length(aGroupDir);
			if(Len > 4 && str_endswith(aGroupDir, ".gho"))
				aGroupDir[Len - 4] = '\0';
			m_pStorage->CreateFolder(aGroupDir, IStorage::TYPE_SAVE);

			for(size_t i = 0; i < vpTracks.size(); i++)
			{
				char aWritePath[IO_MAX_PATH_LENGTH];
				str_format(aWritePath, sizeof(aWritePath), "%s/%02d.gho", aGroupDir, (int)i);
				auto pWriter = std::make_unique<CGhostFileWriter>();
				if(!WriteTrack(*pWriter, vpTracks[i], static_cast<int>(vpTracks[i]->m_vPath.size()), aWritePath))
				{
					str_copy(m_aFailedPath, aWritePath, sizeof(m_aFailedPath));
					for(const qmclient::rank_demo::SCacheNameTime &File : qmclient::rank_demo::ListCacheFiles(m_pStorage, aGroupDir, ".gho"))
					{
						char aPath[IO_MAX_PATH_LENGTH];
						str_format(aPath, sizeof(aPath), "%s/%s", aGroupDir, File.m_Name.c_str());
						m_pStorage->RemoveFile(aPath, IStorage::TYPE_SAVE);
					}
					m_Result = EResult::MULTI_WRITE_FAILED;
					return;
				}
			}
			log_info("rank_ghost", "multi-track ghost written: %d tracks", (int)vpTracks.size());
			if(!WriteGhostTeamMetadataForTracks(m_pStorage, aGroupDir, true, vpTracks, Parse))
				log_error("rank_ghost", "failed to write ghost team metadata for '%s'", aGroupDir);
		}

		WriteTimeline();
		m_Result = EResult::OK;
	}

public:
	CQmRankGhostWriteJob(IStorage *pStorage, const char *pGhostStoragePath, const char *pDefaultOwner, bool EventRebuildOnly, std::unique_ptr<CRankGhost::SParseState> pState) :
		m_pState(std::move(pState)),
		m_pStorage(pStorage),
		m_EventRebuildOnly(EventRebuildOnly)
	{
		str_copy(m_aGhostStoragePath, pGhostStoragePath);
		str_copy(m_aDefaultOwner, pDefaultOwner != nullptr ? pDefaultOwner : "");
	}

	~CQmRankGhostWriteJob() override
	{
		if(m_pState && m_pState->m_Context.m_pPlayer)
			m_pState->m_Context.m_pPlayer->Stop();
	}

	EResult Result() const { return m_Result; }
	int NumTracks() const { return m_NumTracks; }
	int TimeMs() const { return m_TimeMs; }
	const char *PrimaryOwner() const { return m_aPrimaryOwner; }
	const char *FailedPath() const { return m_aFailedPath; }
	bool TimelineWriteFailed() const { return m_TimelineWriteFailed; }
	std::unique_ptr<CRankGhost::SParseState> TakeState() { return std::move(m_pState); }
};

void CRankGhost::StartParse()
{
	m_Stage = EStage::IDLE;

	m_pParse = std::make_unique<SParseState>();
	SParseContext &Parse = m_pParse->m_Context;
	Parse.m_Cid = m_ActiveEntry.m_Cid;
	// 队伍消息缺失时保持 -1：回放阶段回落到查看者当前队伍，而不是误判成 flock。
	std::fill(std::begin(Parse.m_aTeams), std::end(Parse.m_aTeams), -1);
	Parse.m_Roster.Init(m_ActiveEntry);
	if(m_ActiveEntry.m_HasGhosts)
	{
		const auto &vGhosts = m_ActiveEntry.m_vGhosts;
		if(vGhosts.empty())
		{
			m_pParse.reset();
			if(!m_EventRebuildOnly)
				Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
			Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: this replay has no playable tee"));
			return;
		}
		if(!Parse.m_Roster.IsListed(Parse.m_Cid))
			Parse.m_Cid = vGhosts.front();
		m_ActiveEntry.m_Cid = Parse.m_Cid;
	}
	if(Parse.m_Cid < 0 || Parse.m_Cid >= MAX_CLIENTS)
	{
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: this replay has no playable tee"));
		return;
	}
	STrackContext &Primary = Parse.m_Tracks[Parse.m_Cid];
	Primary.m_Cid = Parse.m_Cid;
	StrToInts(Primary.m_Skin.m_aSkin, std::size(Primary.m_Skin.m_aSkin), "default");
	Primary.m_Skin.m_UseCustomColor = 0;
	Primary.m_Skin.m_ColorBody = 0;
	Primary.m_Skin.m_ColorFeet = 0;

	Parse.m_pPlayer = std::make_unique<CDemoPlayer>(&Parse.m_pDeltas->m_Delta, &Parse.m_pDeltas->m_DeltaSixup, false);

	std::shared_ptr<CQmRankGhostParseLoadJob> pJob;
	try
	{
		pJob = std::make_shared<CQmRankGhostParseLoadJob>(Storage(), m_aDemoStoragePath, std::move(m_pParse));
	}
	catch(const std::bad_alloc &)
	{
		m_pParse.reset();
		if(!m_EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to load the replay"));
		return;
	}
	if(!Engine()->TryAddJob(pJob))
	{
		pJob.reset();
		if(!m_EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to load the replay"));
		return;
	}
	m_pParseLoadJob = pJob;
	m_Stage = EStage::PARSE_LOADING;
}

void CRankGhost::UpdateParseLoadStage()
{
	if(!m_pParseLoadJob)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	if(!m_pParseLoadJob->Finished())
		return;
	auto pJob = std::static_pointer_cast<CQmRankGhostParseLoadJob>(m_pParseLoadJob);
	m_pParseLoadJob.reset();
	if(pJob->State() != IJob::STATE_DONE)
	{
		// 作业异常退出时释放已加载的播放器，避免预留句柄阻止清理损坏缓存。
		std::unique_ptr<SParseState> pFailedState = pJob->TakeState();
		if(pFailedState && pFailedState->m_Context.m_pPlayer)
			pFailedState->m_Context.m_pPlayer->Stop();
		pFailedState.reset();
		m_Stage = EStage::IDLE;
		if(m_EventRebuildOnly)
		{
			m_EventRebuildOnly = false;
			log_error("rank_ghost", "view timeline rebuild failed to load the cached replay");
			return;
		}
		Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to load the replay"));
		return;
	}
	m_pParse = pJob->TakeState();
	if(!pJob->Loaded() || !m_pParse || !m_pParse->m_Context.m_pPlayer)
	{
		if(m_pParse && m_pParse->m_Context.m_pPlayer)
			m_pParse->m_Context.m_pPlayer->Stop();
		m_pParse.reset();
		if(!m_EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		char aBuf[512];
		if(m_pImport)
			str_copy(aBuf, Localize("Invalid Demo"));
		else if(pJob->Error()[0] != '\0')
			str_format(aBuf, sizeof(aBuf), Localize("Rank ghost: failed to load the replay: %s"), pJob->Error());
		else
			str_copy(aBuf, Localize("Rank ghost: failed to load the replay"));
		Fail(aBuf);
		return;
	}
	ContinueParseAfterLoad();
}

void CRankGhost::ContinueParseAfterLoad()
{
	if(!m_pParse || !m_pParse->m_Context.m_pPlayer)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	SParseContext &Parse = m_pParse->m_Context;
	Parse.m_pPlayer->SetListener(this);

	const IDemoPlayer::CInfo *pInfo = Parse.m_pPlayer->BaseInfo();
	if(pInfo->m_FirstTick < 0 || pInfo->m_LastTick <= pInfo->m_FirstTick || pInfo->m_LastTick == std::numeric_limits<int>::max())
	{
		Parse.m_pPlayer->Stop();
		m_pParse.reset();
		if(!m_EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: the replay has an invalid run range"));
		return;
	}
	Parse.m_HasRunMarkers = !m_pImport && pInfo->m_NumTimelineMarkers >= 2;
	if(Parse.m_HasRunMarkers)
	{
		Parse.m_RunStart = pInfo->m_aTimelineMarkers[0];
		Parse.m_RunEnd = pInfo->m_aTimelineMarkers[1];
		if(Parse.m_RunStart < 0 || Parse.m_RunEnd <= Parse.m_RunStart)
		{
			Parse.m_pPlayer->Stop();
			m_pParse.reset();
			if(!m_EventRebuildOnly)
				Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
			Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: the replay has an invalid run range"));
			return;
		}
	}
	else
	{
		// 没有起止标记：整段回放就是这一轮，从回放起点开始、到回放结束为止。
		// m_RunEnd 用回放自身的末尾 tick 作上界——不能取"无穷大"，否则轨迹预留会按
		// 上界申请巨额内存；真正的结束 tick 由解析中观察到的最大 tick 决定。
		Parse.m_RunStart = std::max(0, pInfo->m_FirstTick);
		Parse.m_RunEnd = std::max(pInfo->m_LastTick, Parse.m_RunStart < std::numeric_limits<int>::max() ? Parse.m_RunStart + 1 : Parse.m_RunStart);
		log_info("rank_ghost", "demo has no run start/end markers, using the whole replay");
	}

	m_ParsedDemoInfo = *pInfo;
	str_copy(m_aParsedDemoPath, m_aDemoStoragePath);
	m_HasParsedDemoInfo = true;

	const CMapInfo *pMapInfo = Parse.m_pPlayer->GetMapInfo();
	str_copy(Parse.m_aMapName, pMapInfo->m_aName);
	if(pMapInfo->m_Sha256.has_value())
		Parse.m_MapSha256 = pMapInfo->m_Sha256.value();
	else
		mem_zero(&Parse.m_MapSha256, sizeof(Parse.m_MapSha256));

	if(m_pImport)
	{
		const auto *pMap = GameClient()->Map();
		if(Client()->State() != IClient::STATE_ONLINE || !pMap || str_comp(Client()->GetCurrentMap(), Parse.m_aMapName) != 0 ||
			(pMapInfo->m_Sha256 ? *pMapInfo->m_Sha256 != pMap->Sha256() : pMapInfo->m_Crc != pMap->Crc()))
		{
			char aError[512];
			str_format(aError, sizeof(aError), "%s: %s (%s: %s)", Localize("Error playing demo"), Parse.m_aMapName, Localize("Map"), Client()->GetCurrentMap());
			Fail(aError);
			return;
		}
		Parse.m_MapSha256 = pMap->Sha256();
	}
	if(!Parse.m_pPlayer->Play())
	{
		Parse.m_pPlayer->Stop();
		m_pParse.reset();
		if(!m_EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: the replay has an invalid run range"));
		return;
	}

	m_Stage = EStage::PARSE;
	log_info("rank_ghost", "parsing demo: run ticks [%d, %d], cid=%d", Parse.m_RunStart, Parse.m_RunEnd, Parse.m_Cid);
	Echo(m_pImport ? Localize("Loading Demo") : Localize("Rank ghost: converting the replay ..."));
}

void CRankGhost::UpdateParseStage()
{
	if(!m_pParse)
	{
		m_Stage = EStage::IDLE;
		return;
	}

	CDemoPlayer *pPlayer = m_pParse->m_Context.m_pPlayer.get();
	if(!pPlayer)
	{
		m_pParse.reset();
		m_Stage = EStage::IDLE;
		return;
	}

	// SeekTick 会把最后一次跳转钳到尾帧之前。只在最后一个块上顺序读到 EOF，
	// 避免从关键帧重播、重复收集事件或遗漏间隔多个 tick 的最后一份快照。
	const auto Deadline = time_get_nanoseconds() + PARSE_TIME_BUDGET;
	int Processed = 0;
	bool Failed = false;
	bool Stalled = false;
	int PrevTick = pPlayer->Info()->m_Info.m_CurrentTick;
	while(pPlayer->IsPlaying() && !pPlayer->BaseInfo()->m_Paused)
	{
		if(pPlayer->Info()->m_NextTick == pPlayer->BaseInfo()->m_LastTick)
		{
			pPlayer->Update(false);
			break;
		}
		if(!pPlayer->SeekTick(IDemoPlayer::TICK_NEXT))
		{
			Failed = true;
			break;
		}
		Processed++;
		const int CurTick = pPlayer->Info()->m_Info.m_CurrentTick;
		if(CurTick == PrevTick)
		{
			Stalled = true;
			break;
		}
		PrevTick = CurTick;
		if(m_pParse->m_Context.m_LimitExceeded || Processed >= PARSE_TICKS_PER_FRAME || time_get_nanoseconds() >= Deadline)
			break;
	}

	if(m_pImport && pPlayer->ErrorMessage()[0] != '\0')
	{
		char aError[512];
		str_format(aError, sizeof(aError), "%s: %s", Localize("Error playing demo"), pPlayer->ErrorMessage());
		Fail(aError);
		return;
	}
	if(m_pParse->m_Context.m_LimitExceeded || (m_pImport && (Failed || !pPlayer->IsPlaying() || Stalled)))
	{
		const bool EventRebuildOnly = m_EventRebuildOnly;
		pPlayer->Stop();
		m_pParse.reset();
		if(!EventRebuildOnly)
			Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: the replay has an invalid run range"));
		return;
	}
	if(!Failed && !Stalled && pPlayer->IsPlaying() && !pPlayer->BaseInfo()->m_Paused)
		return;

	FinishParse();
}

void CRankGhost::FinishParse()
{
	if(!m_pParse)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	if(m_pParse->m_Context.m_pPlayer)
		m_pParse->m_Context.m_pPlayer->Stop();

	std::shared_ptr<CQmRankGhostWriteJob> pJob;
	try
	{
		pJob = std::make_shared<CQmRankGhostWriteJob>(Storage(), m_aGhostStoragePath, m_ActiveEntry.m_Names.c_str(), m_EventRebuildOnly, std::move(m_pParse));
	}
	catch(const std::bad_alloc &)
	{
		m_pParse.reset();
		m_Stage = EStage::IDLE;
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		return;
	}
	if(!Engine()->TryAddJob(pJob))
	{
		m_pParse.reset();
		m_Stage = EStage::IDLE;
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		return;
	}
	m_pWriteJob = pJob;
	m_Stage = EStage::PARSE_WRITING;
}

void CRankGhost::UpdateFinishStage()
{
	if(!m_pWriteJob)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	if(!m_pWriteJob->Finished())
		return;
	auto pJob = std::static_pointer_cast<CQmRankGhostWriteJob>(m_pWriteJob);
	m_pWriteJob.reset();
	if(pJob->State() != IJob::STATE_DONE)
	{
		const bool EventRebuildOnly = m_EventRebuildOnly;
		m_EventRebuildOnly = false;
		m_Stage = EStage::IDLE;
		if(EventRebuildOnly)
		{
			log_error("rank_ghost", "view timeline rebuild failed");
			return;
		}
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		return;
	}
	if(pJob->TimelineWriteFailed())
		log_error("rank_ghost", "view timeline write failed; replay may need another rebuild on next load");
	std::unique_ptr<SParseState> pState = pJob->TakeState();
	const CQmRankGhostWriteJob::EResult Result = pJob->Result();
	const bool EventRebuildOnly = m_EventRebuildOnly;
	m_EventRebuildOnly = false;
	m_Stage = EStage::IDLE;

	if(Result == CQmRankGhostWriteJob::EResult::INVALID)
	{
		if(EventRebuildOnly)
		{
			log_error("rank_ghost", "view timeline rebuild failed: invalid run range");
			return;
		}
		Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: could not extract the runner's path from the replay"));
		return;
	}
	if(Result == CQmRankGhostWriteJob::EResult::WRITE_FAILED)
	{
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		return;
	}
	if(Result == CQmRankGhostWriteJob::EResult::MULTI_WRITE_FAILED)
	{
		log_error("rank_ghost", "failed to write multi-track ghost file '%s'", pJob->FailedPath());
		Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		return;
	}

	const auto PublishTimeline = [&]() {
		m_vViewEvents = std::move(pState->m_vEvents);
		m_vViewSwitchStates = std::move(pState->m_vSwitchStates);
		m_vViewMessages = std::move(pState->m_vMessages);
		m_ViewLastTick = -1;
		m_ViewMessageCursor = m_ViewEventCursor = 0;
		m_ViewAppliedSwitch = -1;
	};
	if(EventRebuildOnly)
	{
		m_RecordedWorld = std::move(pState->m_RecordedWorld);
		PublishTimeline();
		return;
	}

	PublishTimeline();
	StartGhostTargetLoadAfterParse(pJob->PrimaryOwner(), pJob->NumTracks(), pJob->TimeMs(), std::move(pState->m_RecordedWorld));
}
void CRankGhost::RecordViewItems(const CSnapshot &Snapshot, int Tick)
{
	auto &World = m_pParse->m_RecordedWorld;
	auto &Parse = m_pParse->m_Context;
	if(!World.m_vFrames.empty() && World.m_vFrames.back().m_Tick >= Tick)
		return;
	World.m_vFrames.push_back({Tick, World.m_vItems.size()});
	const bool Sixup = Parse.m_pPlayer->IsSixup();
	for(int Index = 0; Index < Snapshot.NumItems(); ++Index)
	{
		const int Type = Snapshot.GetItemType(Index);
		const auto *pItem = Snapshot.GetItem(Index);
		const void *pData = pItem->Data();
		const int Size = Snapshot.GetItemSize(Index);
		const int Id = pItem->Id();
		if(Sixup && Type == protocol7::NETOBJTYPE_PICKUP)
		{
			if(Size != sizeof(protocol7::CNetObj_Pickup))
				continue;
			const auto *pPickup = static_cast<const protocol7::CNetObj_Pickup *>(pData);
			CNetObj_Pickup Pickup{};
			Pickup.m_X = pPickup->m_X;
			Pickup.m_Y = pPickup->m_Y;
			PickupType_SevenToSix(pPickup->m_Type, Pickup.m_Type, Pickup.m_Subtype);
			World.m_vItems.push_back({Id, ExtractPickupInfo(NETOBJTYPE_PICKUP, &Pickup, nullptr)});
			continue;
		}
		if(Size == (Sixup ? (int)sizeof(protocol7::CNetObj_Character) : (int)sizeof(CNetObj_Character)) &&
			Type == (Sixup ? (int)protocol7::NETOBJTYPE_CHARACTER : (int)NETOBJTYPE_CHARACTER) &&
			Id == Parse.m_Cid)
		{
			SViewHudState Hud{};
			Hud.m_Tick = Tick;
			if(Sixup)
			{
				const auto *pChar = static_cast<const protocol7::CNetObj_Character *>(pData);
				Hud.m_Health = pChar->m_Health;
				Hud.m_Armor = pChar->m_Armor;
				Hud.m_Ammo = pChar->m_AmmoCount;
				Hud.m_Weapon = pChar->m_Weapon;
			}
			else
			{
				const auto *pChar = static_cast<const CNetObj_Character *>(pData);
				Hud.m_Health = pChar->m_Health;
				Hud.m_Armor = pChar->m_Armor;
				Hud.m_Ammo = pChar->m_AmmoCount;
				Hud.m_Weapon = pChar->m_Weapon;
			}
			World.m_vHud.push_back(Hud);
			continue;
		}
		if(Sixup && Type != protocol7::NETOBJTYPE_PROJECTILE && Type != protocol7::NETOBJTYPE_LASER)
			continue;
		const int ExIndex = Sixup ? -1 : FindObjItemIndex(&Snapshot, NETOBJTYPE_ENTITYEX, Id);
		const auto *pExtra = ExIndex >= 0 && Snapshot.GetItemSize(ExIndex) == sizeof(CNetObj_EntityEx) ?
					     static_cast<const CNetObj_EntityEx *>(static_cast<const void *>(Snapshot.GetItem(ExIndex)->Data())) :
					     nullptr;
		if((Type == NETOBJTYPE_PROJECTILE && Size == sizeof(CNetObj_Projectile)) ||
			(Type == NETOBJTYPE_DDRACEPROJECTILE && Size == sizeof(CNetObj_DDRaceProjectile)) ||
			(Type == NETOBJTYPE_DDNETPROJECTILE && Size == sizeof(CNetObj_DDNetProjectile)))
			World.m_vItems.push_back({Id, ExtractProjectileInfo(Type, pData, nullptr, pExtra)});
		else if((Type == NETOBJTYPE_LASER && Size == sizeof(CNetObj_Laser)) || (Type == NETOBJTYPE_DDNETLASER && Size == sizeof(CNetObj_DDNetLaser)))
			World.m_vItems.push_back({Id, ExtractLaserInfo(Type, pData, nullptr, pExtra)});
		else if((Type == NETOBJTYPE_PICKUP && Size == sizeof(CNetObj_Pickup)) || (Type == NETOBJTYPE_DDNETPICKUP && Size == sizeof(CNetObj_DDNetPickup)))
			World.m_vItems.push_back({Id, ExtractPickupInfo(Type, pData, pExtra)});
	}
	if(World.m_vFrames.size() * sizeof(SRecordedWorld::SFrame) + World.m_vItems.size() * sizeof(SRecordedItem) + World.m_vHud.size() * sizeof(SViewHudState) > qmclient::rank_ghost::MAX_TIMELINE_BYTES)
		Parse.m_LimitExceeded = true;
}

std::span<const CRankGhost::SRecordedItem> CRankGhost::ViewRecordedItems(int Tick) const
{
	const auto &vFrames = m_RecordedWorld.m_vFrames;
	const auto Next = std::upper_bound(vFrames.begin(), vFrames.end(), Tick, [](int Target, const SRecordedWorld::SFrame &Frame) { return Target < Frame.m_Tick; });
	if(Next == vFrames.begin())
		return {};
	const size_t Start = std::prev(Next)->m_FirstItem;
	const size_t End = Next == vFrames.end() ? m_RecordedWorld.m_vItems.size() : Next->m_FirstItem;
	return std::span(m_RecordedWorld.m_vItems).subspan(Start, End - Start);
}

bool CRankGhost::GetViewHudState(SViewHudState &Out) const
{
	if(!IsViewModeActive() || m_RecordedWorld.m_vHud.empty())
		return false;
	const int Tick = GameClient()->m_Ghost.ManualTimeline().ToAbsolute(GameClient()->m_Ghost.ManualPlaybackTick());
	const auto &vHud = m_RecordedWorld.m_vHud;
	const auto It = std::upper_bound(vHud.begin(), vHud.end(), Tick, [](int Target, const SViewHudState &State) { return Target < State.m_Tick; });
	if(It == vHud.begin())
		return false;
	Out = *std::prev(It);
	return true;
}

void CRankGhost::OnDemoPlayerSnapshot(void *pData, int Size)
{
	(void)Size;
	if(!m_pParse || !m_pParse->m_Context.m_pPlayer)
		return;

	SParseContext &Parse = m_pParse->m_Context;
	const CSnapshot *pSnapshot = (const CSnapshot *)pData;
	const int Tick = Parse.m_pPlayer->Info()->m_Info.m_CurrentTick;

	// 皮肤/名字可能在 run 开始前就已出现，尽早抓取
	ExtractClientInfo(Parse, pSnapshot, Parse.m_Cid, Parse.m_Tracks[Parse.m_Cid]);

	if(Tick < Parse.m_RunStart)
		return;
	if(Tick > Parse.m_LastSeenTick)
		Parse.m_LastSeenTick = Tick;
	if(Parse.m_HasRunMarkers)
	{
		if(Tick >= Parse.m_RunEnd)
			Parse.m_ReachedRunEnd = true;
		if(Tick > Parse.m_RunEnd)
		{
			Parse.m_pPlayer->Pause();
			return;
		}
	}

	// run 区间内顺手记录交互事件与开关状态，供查看模式回放
	RecordViewTimeline(pSnapshot, Tick - Parse.m_RunStart, Parse.m_aTeams[Parse.m_Cid]);
	if(!Parse.m_LimitExceeded)
		RecordViewItems(*pSnapshot, Tick);

	if(m_pParse->m_vEvents.size() * sizeof(SViewEvent) + m_pParse->m_vSwitchStates.size() * sizeof(SViewSwitchState) + m_pParse->m_vMessages.size() * sizeof(SViewMessage) > qmclient::rank_ghost::MAX_TIMELINE_BYTES)
		Parse.m_LimitExceeded = true;
	if(!Parse.m_LimitExceeded)
		ExtractCharacter(Parse, pSnapshot, Tick);
}

void CRankGhost::OnDemoPlayerMessage(void *pData, int Size)
{
	// 轨迹来自 snapshot，但终点成绩/差值、检查点差值与全局音效只存在于消息流里。
	// 这里按消息类型挑出这几类记进查看时间线，其余消息一律忽略。
	if(!m_pParse || !m_pParse->m_Context.m_pPlayer)
		return;
	SParseContext &Parse = m_pParse->m_Context;

	CUnpacker Unpacker;
	Unpacker.Reset(pData, Size);
	CMsgPacker Packer(NETMSG_EX, true);

	int Msg;
	bool Sys;
	if(UnpackMessageId(&Msg, &Sys, &Unpacker, &Packer) == UNPACKMESSAGE_ERROR || Sys)
		return;
	// 消息按 tick 顺序到达。终点成绩可能紧跟在 run 结束标记之后（服务端在终点帧
	// 才发送），因此允许越过终点两个 tick，并把相对 tick 钳在轨迹长度内，
	// 否则播放头永远到不了这条记录。
	const int Tick = Parse.m_pPlayer->Info()->m_Info.m_CurrentTick;
	if(Msg == NETMSGTYPE_SV_TEAMSSTATE || Msg == NETMSGTYPE_SV_TEAMSSTATELEGACY)
	{
		// demo 的开关状态不携带队伍号，必须从同一时间线的队伍消息恢复。
		// run 结束后玩家陆续退队/重置产生的队伍变化不能覆盖结算时的队伍归属，
		// 否则深冻分身的 sidecar 会被写成 team 0，旁观面板里像脱离了队伍。
		// run 开始前的队伍消息仍要记录，后续帧和回放机关都要用。
		if(static_cast<int64_t>(Tick) > static_cast<int64_t>(Parse.m_RunEnd) + 2)
			return;
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			const int Team = Unpacker.GetInt();
			if(Unpacker.Error())
				break;
			Parse.m_aTeams[i] = Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS ? Team : -1;
		}
		return;
	}

	if(Tick < Parse.m_RunStart || static_cast<int64_t>(Tick) > static_cast<int64_t>(Parse.m_RunEnd) + 2)
		return;
	const int RelTick = std::min(Tick - Parse.m_RunStart, Parse.m_RunEnd - Parse.m_RunStart);

	if(Parse.m_pPlayer->IsSixup())
	{
		// 0.7：Sv_RaceFinish 是普通消息，检查点差值走 Sv_Checkpoint。
		// 官方服务端用 MSGFLAG_NORECORD 发送 Sv_RaceFinish（见 CGameContext::SendFinish），
		// 这种消息不会进 demo；保留分支是为兼容不设该标志的服务端。
		if(Msg == protocol7::NETMSGTYPE_SV_RACEFINISH)
		{
			const protocol7::CNetMsg_Sv_RaceFinish *pMsg = (const protocol7::CNetMsg_Sv_RaceFinish *)Parse.m_NetObjHandler7.SecureUnpackMsg(Msg, &Unpacker);
			if(pMsg == nullptr || pMsg->m_ClientId != Parse.m_Cid)
				return;
			const int aData[5] = {pMsg->m_ClientId, pMsg->m_Time, pMsg->m_Diff, pMsg->m_RecordPersonal ? 1 : 0, pMsg->m_RecordServer ? 1 : 0};
			RecordViewMessage(RelTick, EViewMessageType::RACE_FINISH, aData, (int)std::size(aData));
		}
		else if(Msg == protocol7::NETMSGTYPE_SV_CHECKPOINT)
		{
			const protocol7::CNetMsg_Sv_Checkpoint *pMsg = (const protocol7::CNetMsg_Sv_Checkpoint *)Parse.m_NetObjHandler7.SecureUnpackMsg(Msg, &Unpacker);
			if(pMsg == nullptr)
				return;
			// 与 sixup_translate_game 的换算一致：0.7 的 m_Diff 是毫秒，0.6 的 m_Check 是厘秒。
			// 0.7 没有对应的成绩时间，m_Time 用占位值（只有 Finish 消息的 m_Time 有意义）。
			const int aData[5] = {10, pMsg->m_Diff / 10, 0, 0, 0};
			RecordViewMessage(RelTick, EViewMessageType::RACE_TIME, aData, 3);
		}
		return;
	}

	if(Msg == NETMSGTYPE_SV_RACEFINISH)
	{
		const CNetMsg_Sv_RaceFinish *pMsg = (const CNetMsg_Sv_RaceFinish *)Parse.m_NetObjHandler.SecureUnpackMsg(Msg, &Unpacker);
		// 只关心主选手（回放主人）的终点；其他参与者的成绩不驱动 Finish HUD
		if(pMsg == nullptr || pMsg->m_ClientId != Parse.m_Cid)
			return;
		const int aData[5] = {pMsg->m_ClientId, pMsg->m_Time, pMsg->m_Diff, pMsg->m_RecordPersonal ? 1 : 0, pMsg->m_RecordServer ? 1 : 0};
		RecordViewMessage(RelTick, EViewMessageType::RACE_FINISH, aData, (int)std::size(aData));
	}
	else if(Msg == NETMSGTYPE_SV_DDRACETIME || Msg == NETMSGTYPE_SV_DDRACETIMELEGACY)
	{
		const auto RecordRaceTime = [&](const auto *pMsg) {
			if(pMsg == nullptr)
				return;
			const int64_t TimeMs = static_cast<int64_t>(pMsg->m_Time) * 10;
			if(TimeMs < std::numeric_limits<int>::min() || TimeMs > std::numeric_limits<int>::max())
				return;
			const int aData[] = {static_cast<int>(TimeMs), pMsg->m_Check, pMsg->m_Finish};
			RecordViewMessage(RelTick, EViewMessageType::RACE_TIME, aData, static_cast<int>(std::size(aData)));
		};
		const void *pMessage = Parse.m_NetObjHandler.SecureUnpackMsg(Msg, &Unpacker);
		if(Msg == NETMSGTYPE_SV_DDRACETIME)
			RecordRaceTime(static_cast<const CNetMsg_Sv_DDRaceTime *>(pMessage));
		else
			RecordRaceTime(static_cast<const CNetMsg_Sv_DDRaceTimeLegacy *>(pMessage));
	}
	else if(Msg == NETMSGTYPE_SV_SOUNDGLOBAL)
	{
		const CNetMsg_Sv_SoundGlobal *pMsg = (const CNetMsg_Sv_SoundGlobal *)Parse.m_NetObjHandler.SecureUnpackMsg(Msg, &Unpacker);
		if(pMsg == nullptr)
			return;
		const int aData[5] = {pMsg->m_SoundId, 0, 0, 0, 0};
		RecordViewMessage(RelTick, EViewMessageType::SOUND_GLOBAL, aData, 1);
	}
	else if(Msg == NETMSGTYPE_SV_MAPSOUNDGLOBAL)
	{
		const CNetMsg_Sv_MapSoundGlobal *pMsg = (const CNetMsg_Sv_MapSoundGlobal *)Parse.m_NetObjHandler.SecureUnpackMsg(Msg, &Unpacker);
		if(pMsg == nullptr)
			return;
		const int aData[5] = {pMsg->m_SoundId, 0, 0, 0, 0};
		RecordViewMessage(RelTick, EViewMessageType::MAP_SOUND_GLOBAL, aData, 1);
	}
}
