#include <base/secure.h>
#include <base/system.h>

#include <engine/client/qm_timeout_disconnect.h>
#include <engine/shared/network.h>

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>

using namespace qm_timeout_disconnect;

TEST(QmTimeoutDisconnect, ParseActionHandlesDefaultKnownAndInvalidInputs)
{
	EXPECT_EQ(ParseAction(nullptr), EAction::ALL);
	EXPECT_EQ(ParseAction(""), EAction::ALL);
	EXPECT_EQ(ParseAction("AlL"), EAction::ALL);
	EXPECT_EQ(ParseAction("DuMmY"), EAction::DUMMY);
	EXPECT_EQ(ParseAction("RECONNECT"), EAction::RECONNECT);
	EXPECT_EQ(ParseAction("detach"), EAction::DETACH);
	EXPECT_EQ(ParseAction("dummy2"), EAction::INVALID);
	EXPECT_EQ(ParseAction(" detach"), EAction::INVALID);
}

TEST(QmTimeoutDisconnect, EvaluateProtectionStatusCoversAllStates)
{
	for(const int State : {IClient::STATE_OFFLINE, IClient::STATE_CONNECTING, IClient::STATE_LOADING,
		    IClient::STATE_DEMOPLAYBACK, IClient::STATE_QUITTING, IClient::STATE_RESTARTING})
	{
		SCOPED_TRACE(State);
		EXPECT_EQ(EvaluateProtectionStatus({State, false, true, true, true}), EProtectionStatus::NOT_IN_GAME);
	}
	const struct
	{
		SProtectionInput m_Input;
		EProtectionStatus m_Status;
		const char *m_pReason;
	} aCases[] = {
		{{IClient::STATE_LOADING, true, false, false, false}, EProtectionStatus::NOT_IN_GAME, "Silent disconnect (disconnected before entering game)"},
		{{IClient::STATE_ONLINE, true, false, false, false}, EProtectionStatus::UNSUPPORTED_SERVER, "Silent disconnect (server does not advertise timeout protection)"},
		{{IClient::STATE_ONLINE, true, true, false, false}, EProtectionStatus::SIXUP_CLIENT_LIMITATION, "Silent disconnect (0.7 clients cannot reclaim timeout-protected Tees)"},
		{{IClient::STATE_ONLINE, false, true, false, false}, EProtectionStatus::MISSING_TIMEOUT_CODE, "Silent disconnect (no timeout code configured)"},
		{{IClient::STATE_ONLINE, false, true, false, true}, EProtectionStatus::PENDING_POST_CONNECT, "Silent disconnect (timeout code not sent yet; Tee may not be protected)"},
		{{IClient::STATE_ONLINE, false, true, true, true}, EProtectionStatus::PROTECTED, "Silent disconnect (timeout protection active)"},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pReason);
		EXPECT_EQ(EvaluateProtectionStatus(Case.m_Input), Case.m_Status);
		EXPECT_STREQ(ProtectionReasonText(Case.m_Status), Case.m_pReason);
	}
}

TEST(QmTimeoutDisconnect, DetachedTimeoutStoreMatchesOnlySameServerAndBuildsReclaimCommand)
{
	CDetachedTimeoutStore Store;
	Store.Record("Game.Example:8303", "main-code", "dummy-code", true, true);
	ASSERT_TRUE(Store.Valid());
	EXPECT_TRUE(Store.HadDummy());
	EXPECT_TRUE(Store.WasProtected());
	EXPECT_STREQ(Store.ServerAddress(), "Game.Example:8303");
	EXPECT_TRUE(Store.MatchesServer("game.example:8303"));
	EXPECT_FALSE(Store.MatchesServer("game.example:8304"));
	EXPECT_FALSE(Store.MatchesServer("other.example:8303"));
	EXPECT_FALSE(Store.MatchesServer(""));
	EXPECT_FALSE(Store.MatchesServer(nullptr));

	char aCommand[64];
	ASSERT_TRUE(Store.BuildReclaimChatCommand(false, aCommand, sizeof(aCommand)));
	EXPECT_STREQ(aCommand, "/timeout main-code");
	ASSERT_TRUE(Store.BuildReclaimChatCommand(true, aCommand, sizeof(aCommand)));
	EXPECT_STREQ(aCommand, "/timeout dummy-code");
	EXPECT_FALSE(Store.BuildReclaimChatCommand(true, aCommand, sizeof("/timeout dummy-code") - 1));
	EXPECT_STREQ(aCommand, "");

	Store.Record("Other.Example:8303", "new-code", "", false, false);
	EXPECT_FALSE(Store.MatchesServer("game.example:8303"));
	EXPECT_FALSE(Store.HadDummy());
	EXPECT_FALSE(Store.WasProtected());
	EXPECT_FALSE(Store.BuildReclaimChatCommand(true, aCommand, sizeof(aCommand)));
	ASSERT_TRUE(Store.BuildReclaimChatCommand(false, aCommand, sizeof(aCommand)));
	EXPECT_STREQ(aCommand, "/timeout new-code");

	const std::string LongAddress(256, 'a');
	EXPECT_FALSE(Store.Record(LongAddress.c_str(), "main", "dummy", true, true));
	EXPECT_FALSE(Store.MatchesServer(LongAddress.substr(0, 255).c_str()));
	EXPECT_TRUE(Store.MatchesServer("Other.Example:8303"));
}

TEST(QmTimeoutDisconnect, RecordingSameServerAgainUsesLatestCodesForBothTees)
{
	CDetachedTimeoutStore Store;
	ASSERT_TRUE(Store.Record("server", "first-main", "", false, false));
	ASSERT_TRUE(Store.Record("server", "second-main", "second-dummy", true, true));
	EXPECT_TRUE(Store.MatchesServer("server"));
	EXPECT_TRUE(Store.HadDummy());
	EXPECT_TRUE(Store.WasProtected());
	char aCommand[64];
	ASSERT_TRUE(Store.BuildReclaimChatCommand(false, aCommand, sizeof(aCommand)));
	EXPECT_STREQ(aCommand, "/timeout second-main");
	ASSERT_TRUE(Store.BuildReclaimChatCommand(true, aCommand, sizeof(aCommand)));
	EXPECT_STREQ(aCommand, "/timeout second-dummy");
}

TEST(QmTimeoutDisconnect, RejectingOverlongAddressPreservesFullPreviousRecord)
{
	CDetachedTimeoutStore Store;
	const std::string Address(255, 'a');
	ASSERT_TRUE(Store.Record(Address.c_str(), "saved-main", "saved-dummy", true, true));
	const std::string LongerAddress = Address + "b";
	ASSERT_FALSE(Store.Record(LongerAddress.c_str(), "new-main", "", false, false));
	EXPECT_TRUE(Store.MatchesServer(Address.c_str()));
	EXPECT_FALSE(Store.MatchesServer(LongerAddress.c_str()));
	EXPECT_STREQ(Store.MainTimeoutCode(), "saved-main");
	EXPECT_STREQ(Store.DummyTimeoutCode(), "saved-dummy");
	EXPECT_TRUE(Store.HadDummy());
	EXPECT_TRUE(Store.WasProtected());
}

TEST(QmTimeoutDisconnect, DetachedTimeoutStoreClearErasesStoredCodes)
{
	CDetachedTimeoutStore Store;
	Store.Record("server", "main secret", "dummy secret", true, true);
	Store.Clear();
	EXPECT_FALSE(Store.Valid());
	EXPECT_FALSE(Store.HadDummy());
	EXPECT_FALSE(Store.WasProtected());
	EXPECT_STREQ(Store.ServerAddress(), "");
	EXPECT_FALSE(Store.MatchesServer("server"));
	const char aZero[32]{};
	EXPECT_EQ(mem_comp(Store.MainTimeoutCode(), aZero, sizeof(aZero)), 0);
	EXPECT_EQ(mem_comp(Store.DummyTimeoutCode(), aZero, sizeof(aZero)), 0);
	char aCommand[64];
	EXPECT_FALSE(Store.BuildReclaimChatCommand(false, aCommand, sizeof(aCommand)));
	EXPECT_FALSE(Store.BuildReclaimChatCommand(true, aCommand, sizeof(aCommand)));
}

namespace
{
	using CUdpSocket = std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)>;

	struct SLoopbackReceiver
	{
		NETADDR m_BindAddr{};
		NETADDR m_Address{};
		CUdpSocket m_pSocket{nullptr, net_udp_close};

		void Open()
		{
			ASSERT_EQ(net_addr_from_str(&m_BindAddr, "127.0.0.1:0"), 0);
			m_pSocket.reset(net_udp_create(m_BindAddr));
			ASSERT_NE(m_pSocket, nullptr);

			// NETSOCKET 不公开绑定端口。向临时探针发一包，从源地址读出系统分配的端口。
			NETADDR ProbeAddr = m_BindAddr;
			CUdpSocket pProbe(nullptr, net_udp_close);
			for(int Attempt = 0; !pProbe && Attempt < 16; ++Attempt)
			{
				ProbeAddr.port = 49152 + secure_rand_below(16384);
				pProbe.reset(net_udp_create(ProbeAddr));
			}
			ASSERT_NE(pProbe, nullptr);
			ASSERT_EQ(net_udp_send(m_pSocket.get(), &ProbeAddr, "p", 1), 1);
			ASSERT_EQ(net_socket_read_wait(pProbe.get(), std::chrono::seconds(1)), 1);
			unsigned char *pData;
			ASSERT_EQ(net_udp_recv(pProbe.get(), &m_Address, &pData), 1);
			ASSERT_EQ(*pData, 'p');
			ASSERT_NE(m_Address.port, 0);
		}

		void ExpectControl(int Control, NETADDR &Sender) const
		{
			ASSERT_EQ(net_socket_read_wait(m_pSocket.get(), std::chrono::seconds(1)), 1);
			unsigned char *pData;
			const int Bytes = net_udp_recv(m_pSocket.get(), &Sender, &pData);
			ASSERT_GT(Bytes, 0);
			bool Sixup = false;
			CNetPacketConstruct Packet{};
			ASSERT_EQ(CNetBase::UnpackPacket(pData, Bytes, &Packet, Sixup), 0);
			ASSERT_NE(Packet.m_Flags & NET_PACKETFLAG_CONTROL, 0);
			ASSERT_GT(Packet.m_DataSize, 0);
			ASSERT_EQ(Packet.m_aChunkData[0], Control);
		}
	};
}

TEST(QmTimeoutDisconnect, NetClientDropDoesNotSendClosePacketWhileDisconnectDoes)
{
	SLoopbackReceiver Receiver;
	ASSERT_NO_FATAL_FAILURE(Receiver.Open());
	CNetClient Client{};
	ASSERT_TRUE(Client.Open(Receiver.m_BindAddr));
	NETADDR Sender{};
	auto Connect = [&]() {
		Client.Connect(&Receiver.m_Address, 1);
		ASSERT_NO_FATAL_FAILURE(Receiver.ExpectControl(NET_CTRLMSG_CONNECT, Sender));
		CNetBase::SendControlMsg(Receiver.m_pSocket.get(), &Sender, 0, NET_CTRLMSG_CONNECTACCEPT, nullptr, 0, NET_SECURITY_TOKEN_UNSUPPORTED);
		ASSERT_EQ(net_socket_read_wait(Client.m_Socket, std::chrono::seconds(1)), 1);
		CNetChunk Chunk{};
		SECURITY_TOKEN ResponseToken = NET_SECURITY_TOKEN_UNKNOWN;
		Client.Recv(&Chunk, &ResponseToken, false);
		ASSERT_EQ(Client.State(), NETSTATE_ONLINE);
		ASSERT_NO_FATAL_FAILURE(Receiver.ExpectControl(NET_CTRLMSG_ACCEPT, Sender));
	};

	ASSERT_NO_FATAL_FAILURE(Connect());
	Client.Disconnect("ordinary disconnect");
	ASSERT_NO_FATAL_FAILURE(Receiver.ExpectControl(NET_CTRLMSG_CLOSE, Sender));
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);

	ASSERT_NO_FATAL_FAILURE(Connect());
	Client.Drop("silent disconnect");
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	EXPECT_STREQ(Client.ErrorString(), "silent disconnect");
	Client.Disconnect("cleanup");
	EXPECT_STREQ(Client.ErrorString(), "silent disconnect");
	EXPECT_EQ(net_socket_read_wait(Receiver.m_pSocket.get(), std::chrono::milliseconds(100)), 0);
}

TEST(QmTimeoutDisconnect, NetClientReopenWithZeroPortAllocatesFreshLocalPort)
{
	SLoopbackReceiver Receiver;
	ASSERT_NO_FATAL_FAILURE(Receiver.Open());
	CNetClient Client{};
	auto OpenAndReadPort = [&](NETADDR &Sender) {
		ASSERT_TRUE(Client.Open(Receiver.m_BindAddr));
		ASSERT_EQ(net_udp_send(Client.m_Socket, &Receiver.m_Address, "x", 1), 1);
		ASSERT_EQ(net_socket_read_wait(Receiver.m_pSocket.get(), std::chrono::seconds(1)), 1);
		unsigned char *pData;
		ASSERT_EQ(net_udp_recv(Receiver.m_pSocket.get(), &Sender, &pData), 1);
		ASSERT_EQ(*pData, 'x');
	};
	NETADDR First{}, Second{};
	ASSERT_NO_FATAL_FAILURE(OpenAndReadPort(First));
	ASSERT_NO_FATAL_FAILURE(OpenAndReadPort(Second));
	EXPECT_NE(First.port, 0);
	EXPECT_NE(Second.port, 0);
	EXPECT_NE(First.port, Second.port);
}
