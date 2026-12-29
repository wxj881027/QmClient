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
				TrackIt = Parse.m_Tracks.try_emplace(Cid).first;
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
			if(Track.m_Path.Size() && Track.m_Path.Get(Track.m_Path.Size() - 1)->m_Tick >= Tick)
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

SParseContext::SParseContext()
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

void CRankGhost::StartParse(bool MetadataOnly)
{
	m_Stage = EStage::IDLE;
	m_pParse = std::make_shared<SParseState>();
	auto &Job = *m_pParse;
	Job.m_pStorage = Storage();
	Job.m_pSourceOwner = m_pImport;
	Job.m_Filename = m_aDemoStoragePath;
	Job.m_GhostFilename = m_aGhostStoragePath;
	Job.m_Owner = m_ActiveEntry.m_Names;
	Job.m_MetadataOnly = MetadataOnly;
	Job.m_RebuildOnly = m_EventRebuildOnly;
	if(m_EventRebuildOnly)
	{
		char aTimelinePath[IO_MAX_PATH_LENGTH];
		ViewTimelinePath(aTimelinePath, sizeof(aTimelinePath));
		Job.m_TimelinePath = aTimelinePath;
	}
	if(m_pImport)
	{
		const auto *pMap = GameClient()->Map();
		if(Client()->State() != IClient::STATE_ONLINE || !pMap || !pMap->IsLoaded())
		{
			Fail(Localize("Error playing demo"));
			return;
		}
		Job.m_Map = Client()->GetCurrentMap();
		Job.m_MapSha = pMap->Sha256();
		Job.m_MapCrc = pMap->Crc();
	}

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
	if(!Engine()->TryAddJob(m_pParse))
	{
		Fail(Localize("Error playing demo"));
		return;
	}
	m_Stage = EStage::PARSE;
	if(!MetadataOnly)
		Echo(m_pImport ? Localize("Loading Demo") : Localize("Rank ghost: converting the replay ..."));
}

void CRankGhost::SParseState::Run()
{
	auto &Parse = m_Context;
	// 后台解码不能刷新在线游戏的全局帧时钟。
	Parse.m_pPlayer = std::make_unique<CDemoPlayer>(&Parse.m_Delta, &Parse.m_DeltaSixup, false, nullptr, CDemoPlayer::ETimeMode::UNCACHED);
	struct SStopPlayer
	{
		CDemoPlayer *m_pPlayer;
		~SStopPlayer() { m_pPlayer->Stop(); }
	} Stop{Parse.m_pPlayer.get()};

	if(Parse.m_pPlayer->Load(m_pStorage, m_Filename.c_str(), IStorage::TYPE_SAVE, false) == -1)
	{
		m_Result = EResult::LOAD_FAILED;
		return;
	}
	if(State() == STATE_ABORTED)
		return;
	m_Metadata.emplace(*Parse.m_pPlayer->BaseInfo(), m_pSourceOwner != nullptr);
	Parse.m_pPlayer->SetListener(this);
	if(m_MetadataOnly)
	{
		// 旧缓存未保存回合起点，后台只读取起跑附近的快照，不重建轨迹或改写缓存。
		const auto Tick = m_Metadata->RoundProbeTick();
		if(Tick && !Parse.m_pPlayer->SetPos(*Tick))
			m_Metadata->m_RoundStarts = {};
		return;
	}
	Decode();
	if(m_Result == EResult::SUCCESS && State() != STATE_ABORTED)
		PrepareTimeline();
}

void CRankGhost::SParseState::Decode()
{
	auto &Parse = m_Context;
	const IDemoPlayer::CInfo *pInfo = Parse.m_pPlayer->BaseInfo();
	if(pInfo->m_FirstTick < 0 || pInfo->m_LastTick <= pInfo->m_FirstTick || pInfo->m_LastTick == std::numeric_limits<int>::max())
		return;
	Parse.m_HasRunMarkers = m_Metadata->m_HasRunMarkers;
	if(Parse.m_HasRunMarkers)
	{
		Parse.m_RunStart = m_Metadata->FirstTick();
		Parse.m_RunEnd = pInfo->m_aTimelineMarkers[1];
		if(Parse.m_RunStart < 0 || Parse.m_RunEnd <= Parse.m_RunStart)
			return;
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

	const CMapInfo *pMapInfo = Parse.m_pPlayer->GetMapInfo();
	str_copy(Parse.m_aMapName, pMapInfo->m_aName);
	if(pMapInfo->m_Sha256.has_value())
		Parse.m_MapSha256 = pMapInfo->m_Sha256.value();
	else
		mem_zero(&Parse.m_MapSha256, sizeof(Parse.m_MapSha256));

	if(m_pSourceOwner)
	{
		if(m_Map != Parse.m_aMapName || (pMapInfo->m_Sha256 ? *pMapInfo->m_Sha256 != m_MapSha : pMapInfo->m_Crc != m_MapCrc))
		{
			m_Result = EResult::WRONG_MAP;
			return;
		}
		Parse.m_MapSha256 = m_MapSha;
	}

	CDemoPlayer *pPlayer = Parse.m_pPlayer.get();
	if(!pPlayer->Play())
		return;
	// SeekTick 会把最后一次跳转钳到尾帧之前。只在最后一个块上顺序读到 EOF，
	// 避免从关键帧重播、重复收集事件或遗漏间隔多个 tick 的最后一份快照。
	int PrevTick = pPlayer->Info()->m_Info.m_CurrentTick;
	const int64_t Duration = static_cast<int64_t>(Parse.m_RunEnd) - Parse.m_RunStart;
	while(pPlayer->IsPlaying() && !pPlayer->BaseInfo()->m_Paused)
	{
		if(State() == STATE_ABORTED || Parse.m_LimitExceeded)
			return;
		if(pPlayer->Info()->m_NextTick == pPlayer->BaseInfo()->m_LastTick)
		{
			pPlayer->Update(false);
			break;
		}
		if(!pPlayer->SeekTick(IDemoPlayer::TICK_NEXT) || pPlayer->Info()->m_Info.m_CurrentTick == PrevTick)
		{
			if(m_pSourceOwner)
				return;
			break;
		}
		PrevTick = pPlayer->Info()->m_Info.m_CurrentTick;
		const int64_t Elapsed = static_cast<int64_t>(PrevTick) - Parse.m_RunStart;
		m_Percent.store(static_cast<int>(std::clamp<int64_t>(Elapsed * 100 / Duration, 0, 100)), std::memory_order_relaxed);
	}
	if(State() == STATE_ABORTED || Parse.m_LimitExceeded ||
		(m_pSourceOwner && (pPlayer->ErrorMessage()[0] != '\0' || !pPlayer->IsPlaying())))
		return;
	PrepareTracks();
}

void CRankGhost::SParseState::PrepareTracks()
{
	auto &Parse = m_Context;
	// 无起止标记时以解析到的最后 tick 为终点（回放放完即这一轮结束）
	int RunEnd = Parse.m_HasRunMarkers ? Parse.m_RunEnd : std::max(Parse.m_LastSeenTick, Parse.m_RunStart + 1);
	// 有标记但文件比终点标记短：轨迹以实际看到的最后 tick 收尾，否则播放时间线
	// 长于轨迹，结尾会停在最后一帧。只差结尾 1 秒内视为正常收尾，截断在半路的
	// 回放仍按失败处理
	const bool TruncatedTail = Parse.m_HasRunMarkers && Parse.m_LastSeenTick > Parse.m_RunStart &&
				   Parse.m_RunEnd - Parse.m_LastSeenTick <= SERVER_TICK_SPEED;
	if(TruncatedTail)
		RunEnd = Parse.m_LastSeenTick;
	const int64_t RunTicks = static_cast<int64_t>(RunEnd) - Parse.m_RunStart;
	const int64_t DurationMs = RunTicks * 1000 / SERVER_TICK_SPEED;
	const int TimeMs = DurationMs > 0 && DurationMs <= std::numeric_limits<int>::max() ? static_cast<int>(DurationMs) : 0;
	// 有标记时 m_ReachedRunEnd 为假说明回放在 run 结束前就被截断，避免写出不完整的影子；
	// 只差结尾 1 秒内按完成处理（TruncatedTail），无标记时"回放放完"本身就是合法的结束条件
	const bool RunComplete = !Parse.m_HasRunMarkers || Parse.m_ReachedRunEnd || TruncatedTail;
	if(TruncatedTail)
		log_info("rank_ghost", "replay ends %d ticks before the run end marker, using the last seen tick", Parse.m_RunEnd - Parse.m_LastSeenTick);

	// 主选手轨迹在前，其余按 cid 排序；过短的轨迹（中途加入/离开）丢弃
	auto &vpTracks = m_vpTracks;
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
	if(!RunComplete || TimeMs <= 0)
		return;
	if(vpTracks.empty())
	{
		m_Result = EResult::NO_TRACKS;
		return;
	}
	m_TimeMs = TimeMs;
	if(m_RebuildOnly)
	{
		m_Result = EResult::SUCCESS;
		return;
	}
	// StartTick 必须是轨迹 tick 所在的原始时间轴（demo 绝对 tick）：
	// 渲染端用它把 AttackTick 重定基到当前时间，绝对/相对混用会导致开火等特效常驻。
	const int StartTick = Parse.m_RunStart;
	// 轨迹主人兜底：主选手用 manifest 名单，其余用 cid 标识
	for(size_t i = 0; i < vpTracks.size(); i++)
	{
		STrackContext *pTrack = vpTracks[i];
		if(pTrack->m_aOwner[0] == '\0')
		{
			if(i == 0)
				str_copy(pTrack->m_aOwner, m_Owner.c_str(), sizeof(pTrack->m_aOwner));
			else
				str_format(pTrack->m_aOwner, sizeof(pTrack->m_aOwner), "Tee %" PRIzu, i);
		}
	}

	// 只写任务独占的临时文件，取消或换图时由事务析构清理。主线程确认请求有效后发布。
	m_Result = EResult::WRITE_FAILED;
	if(vpTracks.size() > 1)
	{
		m_GroupDir = m_GhostFilename.substr(0, m_GhostFilename.size() - 4);
		m_pStorage->CreateFolder(m_GroupDir.c_str(), IStorage::TYPE_SAVE);
	}
	for(size_t i = 0; i < vpTracks.size(); ++i)
	{
		if(State() == STATE_ABORTED)
			return;
		auto *pTrack = vpTracks[i];
		auto pOutput = std::make_unique<demo_output::CTransaction>();
		char aPath[IO_MAX_PATH_LENGTH];
		if(m_GroupDir.empty())
			str_copy(aPath, m_GhostFilename.c_str());
		else
			str_format(aPath, sizeof(aPath), "%s/%02d.gho", m_GroupDir.c_str(), (int)i);
		pTrack->m_Filename = aPath;
		int ValidatedStart = StartTick;
		if(!qm_ghost_timeline::Prepare(pTrack->m_Path, true, ValidatedStart) || !pOutput->Prepare(*m_pStorage, aPath))
			return;
		CGhostFileWriter Writer;
		if(!Writer.Open(m_pStorage, pOutput->Filename(), Parse.m_aMapName, Parse.m_MapSha256, pTrack->m_aOwner, pTrack->m_Path.Size(), TimeMs))
			return;
		bool Ok = Writer.WriteData(GHOSTDATA_TYPE_START_TICK, &StartTick, sizeof(int));
		Ok = Ok && Writer.WriteData(GHOSTDATA_TYPE_SKIN, &pTrack->m_Skin, sizeof(CGhostSkin));
		for(int Frame = 0; Ok && Frame < pTrack->m_Path.Size() && State() != STATE_ABORTED; ++Frame)
			Ok = Writer.WriteData(GHOSTDATA_TYPE_CHARACTER, pTrack->m_Path.Get(Frame), sizeof(CGhostCharacter));
		if(!Writer.Close() || !Ok || State() == STATE_ABORTED)
			return;
		m_vpOutputs.push_back(std::move(pOutput));
	}
	m_TimelinePath = m_GroupDir.empty() ? m_GhostFilename.substr(0, m_GhostFilename.size() - 4) + ".qmevt" : m_GroupDir + "/events.qmevt";
	m_Result = EResult::SUCCESS;
}

void CRankGhost::UpdateParseStage()
{
	if(!m_pParse || !m_pParse->Done())
		return;
	if(m_pParse->State() != IJob::STATE_DONE)
	{
		Fail(Localize("Error playing demo"));
		return;
	}
	if(m_pParse->m_MetadataOnly)
	{
		m_PreparedMetadata = std::move(m_pParse->m_Metadata);
		m_pParse.reset();
		m_Stage = EStage::IDLE;
		LoadCachedGhost();
		return;
	}
	if(m_pImport && (Client()->State() != IClient::STATE_ONLINE || !GameClient()->Map() ||
				m_pParse->m_Map != Client()->GetCurrentMap() || m_pParse->m_MapSha != GameClient()->Map()->Sha256()))
	{
		Fail(Localize("Error playing demo"));
		return;
	}
	if(m_pParse->m_Result != SParseState::EResult::SUCCESS)
	{
		if(m_pParse->m_Result == SParseState::EResult::WRONG_MAP)
		{
			char aError[512];
			str_format(aError, sizeof(aError), "%s: %s (%s: %s)", Localize("Error playing demo"), m_pParse->m_Context.m_aMapName, Localize("Map"), Client()->GetCurrentMap());
			Fail(aError);
		}
		else if(m_pParse->m_Result == SParseState::EResult::NO_TRACKS)
			Fail(m_pImport ? Localize("Invalid Demo") : Localize("Rank ghost: could not extract the runner's path from the replay"));
		else if(m_pParse->m_Result == SParseState::EResult::WRITE_FAILED)
			Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
		else
		{
			if(!m_EventRebuildOnly && !m_pImport && !m_pParse->m_Context.m_LimitExceeded)
				Storage()->RemoveFile(m_aDemoStoragePath, IStorage::TYPE_SAVE);
			Fail(m_pImport ? Localize("Invalid Demo") : Localize("Rank ghost: the replay has an invalid run range"));
		}
		return;
	}
	FinishParse();
}

void CRankGhost::FinishParse()
{
	auto pState = std::move(m_pParse);
	m_Stage = EStage::IDLE;
	auto &Parse = pState->m_Context;
	const auto &vpTracks = pState->m_vpTracks;
	const int TimeMs = pState->m_TimeMs;
	const auto PublishTimeline = [&]() {
		if(pState->m_pTimeline && !pState->m_pTimeline->Publish())
			log_warn("rank_ghost", "failed to publish view timeline '%s'", pState->m_TimelinePath.c_str());
	};
	if(m_EventRebuildOnly)
	{
		m_EventRebuildOnly = false;
		PublishTimeline();
		if(m_LoadedRun && m_LoadedRun->m_Demo == m_ActiveEntry.m_Demo)
		{
			if(pState->m_Metadata && pState->m_Metadata->m_RoundStarts.Bytes() > 0)
				m_LoadedMetadata = std::move(pState->m_Metadata);
			AdoptTimeline(*pState);
		}
		return;
	}
	for(size_t i = 0; i < pState->m_vpOutputs.size(); ++i)
	{
		if(!pState->m_vpOutputs[i]->Publish())
		{
			for(size_t Written = 0; Written < i; ++Written)
			{
				char aPath[IO_MAX_PATH_LENGTH];
				str_format(aPath, sizeof(aPath), "%s/%02d.gho", pState->m_GroupDir.c_str(), (int)Written);
				Storage()->RemoveFile(aPath, IStorage::TYPE_SAVE);
			}
			Fail(m_pImport ? Localize("Error playing demo") : Localize("Rank ghost: failed to write the ghost file"));
			return;
		}
	}
	const char *pBase = pState->m_GroupDir.empty() ? m_aGhostStoragePath : pState->m_GroupDir.c_str();
	if(!WriteGhostTeamMetadataForTracks(Storage(), pBase, vpTracks.size() > 1, vpTracks, Parse))
		log_error("rank_ghost", "failed to write ghost team metadata for '%s'", m_aGhostStoragePath);
	m_PreparedMetadata = std::move(pState->m_Metadata);
	// 查看模式时间线随影子一起缓存到 sidecar 文件
	PublishTimeline();

	// 影子文件读取/预处理放到后台任务，完成后由主线程发布槽位并接管录制世界。
	m_RecordedWorld = {};
	const char *pOwner = vpTracks.empty() ? "" : vpTracks[0]->m_aOwner;
	StartGhostTargetLoadAfterParse(pOwner, (int)vpTracks.size(), TimeMs, std::move(pState->m_RecordedWorld));
}

void CRankGhost::SParseState::RecordViewItems(const CSnapshot &Snapshot, int Tick)
{
	auto &World = m_RecordedWorld;
	auto &Parse = m_Context;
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
				Hud.m_X = pChar->m_X;
				Hud.m_Y = pChar->m_Y;
				Hud.m_Health = pChar->m_Health;
				Hud.m_Armor = pChar->m_Armor;
				Hud.m_Ammo = pChar->m_AmmoCount;
				Hud.m_Weapon = pChar->m_Weapon;
				Hud.m_Jumped = pChar->m_Jumped;
			}
			else
			{
				const auto *pChar = static_cast<const CNetObj_Character *>(pData);
				Hud.m_X = pChar->m_X;
				Hud.m_Y = pChar->m_Y;
				Hud.m_Health = pChar->m_Health;
				Hud.m_Armor = pChar->m_Armor;
				Hud.m_Ammo = pChar->m_AmmoCount;
				Hud.m_Weapon = pChar->m_Weapon;
				Hud.m_Jumped = pChar->m_Jumped;
				const int ExtIndex = FindObjItemIndex(&Snapshot, NETOBJTYPE_DDNETCHARACTER, Parse.m_Cid);
				if(ExtIndex >= 0)
				{
					CUnpacker ExtUnpacker;
					ExtUnpacker.Reset(Snapshot.GetItem(ExtIndex)->Data(), Snapshot.GetItemSize(ExtIndex));
					const void *pRaw = Parse.m_NetObjHandler.SecureUnpackObj(NETOBJTYPE_DDNETCHARACTER, &ExtUnpacker);
					if(pRaw != nullptr)
					{
						CNetObj_DDNetCharacter ExtData;
						mem_copy(&ExtData, pRaw, sizeof(ExtData));
						Hud.m_HasExtendedData = true;
						Hud.m_Flags = ExtData.m_Flags;
						Hud.m_JumpedTotal = ExtData.m_JumpedTotal;
						Hud.m_Jumps = ExtData.m_Jumps;
						Hud.m_NinjaActivationTick = ExtData.m_NinjaActivationTick;
						Hud.m_FreezeEnd = ExtData.m_FreezeEnd;
					}
				}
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

void CRankGhost::SParseState::OnDemoPlayerSnapshot(void *pData, int Size)
{
	(void)Size;
	if(State() == STATE_ABORTED || m_Context.m_LimitExceeded)
		return;

	SParseContext &Parse = m_Context;
	const CSnapshot *pSnapshot = (const CSnapshot *)pData;
	const int Tick = Parse.m_pPlayer->Info()->m_Info.m_CurrentTick;

	if(const auto Start = QmReplayRoundStart(*pSnapshot, Parse.m_pPlayer->IsSixup()))
		m_Metadata->RecordRoundStart(Tick, *Start, m_MetadataOnly);
	if(m_MetadataOnly)
		return;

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
	if(m_pSourceOwner && !Parse.m_LimitExceeded)
		RecordViewItems(*pSnapshot, Tick);

	if(m_vEvents.size() * sizeof(SViewEvent) + m_vSwitchStates.size() * sizeof(SViewSwitchState) + m_vMessages.size() * sizeof(SViewMessage) > qmclient::rank_ghost::MAX_TIMELINE_BYTES)
		Parse.m_LimitExceeded = true;
	if(!Parse.m_LimitExceeded)
		ExtractCharacter(Parse, pSnapshot, Tick);
}

void CRankGhost::SParseState::OnDemoPlayerMessage(void *pData, int Size)
{
	// 轨迹来自 snapshot，但终点成绩/差值、检查点差值与全局音效只存在于消息流里。
	// 这里按消息类型挑出这几类记进查看时间线，其余消息一律忽略。
	if(m_MetadataOnly || State() == STATE_ABORTED || m_Context.m_LimitExceeded)
		return;
	SParseContext &Parse = m_Context;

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
