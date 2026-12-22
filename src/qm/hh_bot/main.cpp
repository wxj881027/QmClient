#include "snapshots.h"
#include "trainer.h"

#include <base/logger.h>
#include <base/os.h>
#include <base/system.h>
#include <base/time.h>

#include <engine/client/message_repack.h>
#include <engine/shared/map.h>
#include <engine/shared/network.h>
#include <engine/shared/protocol_ex.h>
#include <engine/storage.h>

#include <game/collision.h>
#include <game/layers.h>
#include <game/version.h>

#include <array>
#include <bit>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <memory>

namespace hh_bot
{
static constexpr const char *TOOL = "qm-hh-bot";
static volatile std::sig_atomic_t s_Stop = 0;

static void HandleStop(int)
{
	s_Stop = 1;
}

class CPracticeClient
{
	enum class EState
	{
		CONNECTING,
		WAIT_MAP,
		WAIT_CONNECTION,
		WAIT_ENTER,
		PLAYING,
	};

	CNetClient m_Net;
	CNetObjHandler m_Handler;
	CSnapshots m_Snapshots;
	CTeamsCore m_Teams;
	CTrainer m_Trainer;
	SFrame m_aFrames[2];
	int m_Current = 0;
	EState m_State = EState::CONNECTING;
	CCollision &m_Collision;
	const CMap &m_Map;
	int64_t m_LastSnapshot = 0;
	int64_t m_LastRelease = 0;
	int64_t m_NextReply = 0;

	bool Send(const CMsgPacker &Msg, bool Vital = true)
	{
		CPacker Data;
		if(!client_message::Repack(Msg, Data, false, g_UuidManager, Vital ? MSGFLAG_VITAL : 0))
			return false;
		CNetChunk Packet{};
		Packet.m_Flags = NETSENDFLAG_FLUSH | (Vital ? NETSENDFLAG_VITAL : 0);
		Packet.m_pData = Data.Data();
		Packet.m_DataSize = Data.Size();
		return m_Net.Send(&Packet) >= 0;
	}

	template<typename T>
	bool SendGame(const T &Message)
	{
		CMsgPacker Packed(&Message);
		return !Message.Pack(&Packed) && Send(Packed);
	}

	bool Login()
	{
		const CUuid Id = RandomUuid();
		CMsgPacker Version(NETMSG_CLIENTVER, true);
		Version.AddRaw(&Id, sizeof(Id));
		Version.AddInt(DDNET_VERSION_NUMBER);
		Version.AddString("Qm HH practice bot");
		CMsgPacker Info(NETMSG_INFO, true);
		Info.AddString(GAME_NETVERSION);
		const char *pPassword = std::getenv("QM_HH_PASSWORD");
		Info.AddString(pPassword ? pPassword : "", 0, false);
		m_State = EState::WAIT_MAP;
		return Send(Version) && Send(Info);
	}

	bool SendInput(const CNetObj_PlayerInput &Input, int Ack)
	{
		CMsgPacker Msg(NETMSG_INPUT, true);
		Msg.AddInt(Ack);
		Msg.AddInt(m_Snapshots.Tick() + 1);
		Msg.AddInt(sizeof(Input));
		for(int Value : std::bit_cast<std::array<int, sizeof(Input) / sizeof(int)>>(Input))
			Msg.AddInt(Value);
		return Send(Msg, false);
	}

	bool HandleSnapshot(int Msg, CUnpacker &Packet)
	{
		const auto Result = m_Snapshots.Receive(Msg, Packet);
		if(Result == CSnapshots::EResult::IGNORE)
			return true;
		if(Result == CSnapshots::EResult::RESYNC)
			return SendInput(m_Trainer.StopActions(), -1);

		m_LastSnapshot = time_get();
		const SFrame &Prev = m_aFrames[m_Current];
		m_Current ^= 1;
		SFrame &Frame = m_aFrames[m_Current];
		m_Snapshots.ReadFrame(m_Collision, m_Teams, Frame);
		if(Prev.m_LocalId < 0 && Frame.m_LocalId >= 0)
			log_info(TOOL, "ready, client %d", Frame.m_LocalId);
		const int Partner = m_Trainer.Partner();
		const auto Input = m_Trainer.Step(Prev, Frame);
		if(Partner >= 0 && m_Trainer.Partner() < 0)
			log_info(TOOL, "released client %d", Partner);
		return SendInput(Input, Frame.m_Tick);
	}

	bool HandleChat(CUnpacker &Packet)
	{
		const auto *pChat = static_cast<const CNetMsg_Sv_Chat *>(m_Handler.SecureUnpackMsg(NETMSGTYPE_SV_CHAT, &Packet));
		if(!pChat || pChat->m_Team == TEAM_WHISPER_SEND)
			return true;

		const char *pText;
		switch(m_Trainer.OnChat(m_aFrames[m_Current], pChat->m_ClientId, pChat->m_pMessage))
		{
		case CTrainer::EReply::CLAIMED:
			log_info(TOOL, "claimed by client %d", pChat->m_ClientId);
			pText = "HH 已配对。把我拉出冰再锤醒，发 !stop 结束。";
			break;
		case CTrainer::EReply::STOPPED:
			log_info(TOOL, "stopped by client %d", pChat->m_ClientId);
			if(!SendInput(m_Trainer.StopActions(), m_Snapshots.Tick()))
				return false;
			pText = "HH 陪练已结束。";
			break;
		case CTrainer::EReply::BUSY:
			pText = "HH 陪练中，请等这一组结束。";
			break;
		default:
			return true;
		}
		if(time_get() < m_NextReply)
			return true;
		m_NextReply = time_get() + time_freq();
		return SendGame(CNetMsg_Cl_Say{0, pText});
	}

	bool HandleGame(int Msg, CUnpacker &Packet)
	{
		if(Msg == NETMSGTYPE_SV_READYTOENTER && m_State == EState::WAIT_ENTER)
		{
			m_State = EState::PLAYING;
			return Send(CMsgPacker(NETMSG_ENTERGAME, true));
		}
		if(Msg == NETMSGTYPE_SV_TEAMSSTATE || Msg == NETMSGTYPE_SV_TEAMSSTATELEGACY)
		{
			CTeamsCore Teams;
			for(int i = 0; i < MAX_CLIENTS && Packet.RemainingSize() > 0; ++i)
			{
				const int Team = Packet.GetInt();
				if(Packet.Error() || Team < TEAM_FLOCK || Team >= NUM_DDRACE_TEAMS)
					return true;
				Teams.Team(i, Team);
			}
			m_Teams = Teams;
		}
		if(Msg == NETMSGTYPE_SV_CHAT && m_State == EState::PLAYING)
			return HandleChat(Packet);
		return true;
	}

	bool Process(const CNetChunk &Chunk)
	{
		CUnpacker Packet;
		Packet.Reset(Chunk.m_pData, Chunk.m_DataSize);
		int Msg;
		bool System;
		CMsgPacker Answer(NETMSG_EX, true);
		const int Status = UnpackMessageId(&Msg, &System, &Packet, &Answer);
		if(Status == UNPACKMESSAGE_ERROR)
			return true;
		if(Status == UNPACKMESSAGE_ANSWER)
			return Send(Answer);
		const bool Vital = (Chunk.m_Flags & NET_CHUNKFLAG_VITAL) != 0;
		if(!System)
			return !Vital || HandleGame(Msg, Packet);
		if(Msg == NETMSG_MAP_CHANGE && Vital)
		{
			const char *pName = Packet.GetString(CUnpacker::SANITIZE_CC);
			const unsigned Crc = Packet.GetInt();
			const int Size = Packet.GetInt();
			if(Packet.Error() || Crc != m_Map.Crc() || Size != m_Map.Size())
			{
				log_error(TOOL, "server map '%s' does not match the local .map", pName);
				return false;
			}
			m_Snapshots.Reset();
			m_aFrames[m_Current] = {};
			m_Trainer = {};
			m_Teams = CTeamsCore();
			m_State = EState::WAIT_CONNECTION;
			return Send(CMsgPacker(NETMSG_READY, true));
		}
		if(Msg == NETMSG_CON_READY && Vital && m_State == EState::WAIT_CONNECTION)
		{
			m_State = EState::WAIT_ENTER;
			return SendGame(CNetMsg_Cl_StartInfo{"HH Coach", "QmBot", -1, "default", 0, 0, 0});
		}
		if(Msg == NETMSG_PING)
			return Send(CMsgPacker(NETMSG_PING_REPLY, true), false);
		if(m_State == EState::PLAYING && (Msg == NETMSG_SNAP || Msg == NETMSG_SNAPSINGLE || Msg == NETMSG_SNAPEMPTY))
			return HandleSnapshot(Msg, Packet);
		return true;
	}

public:
	CPracticeClient(CCollision &Collision, const CMap &Map) :
		m_Collision(Collision), m_Map(Map)
	{
	}

	bool Run(const NETADDR &Address)
	{
		NETADDR Bind{};
		Bind.type = Address.type;
		if(!m_Net.Open(Bind))
		{
			log_error(TOOL, "could not open UDP socket");
			return false;
		}
		m_Net.Connect(&Address, 1);
		m_LastSnapshot = time_get();
		while(m_Net.State() != NETSTATE_OFFLINE)
		{
			if(s_Stop)
			{
				m_Net.Disconnect("HH practice stopped");
				return true;
			}
			m_Net.Update();
			if(m_State == EState::CONNECTING && m_Net.State() == NETSTATE_ONLINE && !Login())
				break;
			CNetChunk Chunk;
			SECURITY_TOKEN Token;
			while(m_Net.Recv(&Chunk, &Token, false))
			{
				if(Chunk.m_ClientId == 0 && !Process(Chunk))
				{
					m_Net.Disconnect("HH practice stopped");
					return false;
				}
			}
			const int64_t Now = time_get();
			if(Now - m_LastSnapshot > 20 * time_freq())
			{
				m_Net.Disconnect("HH snapshot timeout");
				break;
			}
			// 丢快照时释放方向、跳跃和钩子，并请求新的完整快照。
			if(m_State == EState::PLAYING && Now - m_LastSnapshot > time_freq() / 4 && Now - m_LastRelease > time_freq() / 4)
			{
				m_LastRelease = Now;
				if(!SendInput(m_Trainer.StopActions(), -1))
					break;
			}
			net_socket_read_wait(m_Net.m_Socket, std::chrono::milliseconds(10));
		}
		log_error(TOOL, "disconnected: %s", m_Net.ErrorString());
		return false;
	}
};
}

int main(int argc, const char **argv)
{
	CCmdlineFix CmdlineFix(&argc, &argv);
	log_set_global_logger_default();
	if(argc != 3)
	{
		log_info(hh_bot::TOOL, "Usage: qm-hh-bot host[:port] practice.map (optional password in QM_HH_PASSWORD)");
		return 1;
	}

	auto pStorage = CreateLocalStorage();
	CMap Map(pStorage.get());
	if(!pStorage || !Map.Load(argv[2], IStorage::TYPE_ABSOLUTE))
	{
		log_error(hh_bot::TOOL, "could not load %s", argv[2]);
		return 1;
	}
	CLayers Layers;
	Layers.Init(&Map, false, false);
	CCollision Collision;
	Collision.Init(&Layers);
	if(!Layers.GameLayer() || Collision.GetWidth() <= 0 || Collision.GetHeight() <= 0)
	{
		log_error(hh_bot::TOOL, "missing game layer");
		return 1;
	}

	net_init();
	CNetBase::Init();
	NETADDR Address{};
	if(net_host_lookup(argv[1], &Address, NETTYPE_ALL))
	{
		log_error(hh_bot::TOOL, "invalid server address");
		return 1;
	}
	if(!Address.port)
		Address.port = 8303;
	std::signal(SIGINT, hh_bot::HandleStop);
	std::signal(SIGTERM, hh_bot::HandleStop);
	auto pClient = std::make_unique<hh_bot::CPracticeClient>(Collision, Map);
	return pClient->Run(Address) ? 0 : 1;
}
