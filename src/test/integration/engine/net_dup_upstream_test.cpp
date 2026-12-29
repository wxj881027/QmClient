#include <base/system.h>
#include <base/time.h>

#include <engine/shared/network.h>
#include <engine/shared/protocol7.h>

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

using namespace std::chrono_literals;

namespace
{
	struct CProtocolCase
	{
		int m_NetType;
		bool m_Sixup;
	};

	class CQmUpstreamRedundancyLoopback : public ::testing::TestWithParam<CProtocolCase>
	{
	protected:
		using TPackets = std::vector<std::vector<unsigned char>>;
		NETSOCKET m_Receiver = nullptr;
		NETSOCKET m_Sender = nullptr;
		NETADDR m_Target = {};
		static constexpr SECURITY_TOKEN TOKEN = 0x12345678;

		void SetUp() override
		{
			CNetBase::Init();
			NETADDR BindAddr = {};
			ASSERT_EQ(net_addr_from_str(&BindAddr, GetParam().m_NetType == NETTYPE_IPV4 ? "127.0.0.1" : "[::1]"), 0);
			for(int Attempt = 0; Attempt < 100 && !m_Receiver; ++Attempt)
			{
				BindAddr.port = secure_rand_below(65535 - 1024) + 1024;
				m_Receiver = net_udp_create(BindAddr);
			}
			if(!m_Receiver && GetParam().m_NetType == NETTYPE_IPV6)
				GTEST_SKIP() << "IPv6 loopback is unavailable";
			ASSERT_NE(m_Receiver, nullptr);
			m_Target = BindAddr;
			BindAddr.port = 0;
			m_Sender = net_udp_create(BindAddr);
			ASSERT_NE(m_Sender, nullptr);
		}

		void TearDown() override
		{
			if(m_Receiver)
				net_udp_close(m_Receiver);
			if(m_Sender)
				net_udp_close(m_Sender);
		}

		TPackets ReceivePackets()
		{
			TPackets Packets;
			const auto Deadline = std::chrono::steady_clock::now() + 1s;
			while(std::chrono::steady_clock::now() < Deadline)
			{
				NETADDR From;
				unsigned char *pData;
				const int Size = net_udp_recv(m_Receiver, &From, &pData);
				if(Size > 0)
				{
					Packets.emplace_back(pData, pData + Size);
					continue;
				}
				// 先取空 net_udp_recv 的批量缓冲，再等待内核队列，整个接收过程有超时。
				if(net_socket_read_wait(m_Receiver, 50ms) != 1)
					break;
			}
			return Packets;
		}

		TPackets WaitForRetry(CNetConnection &Connection)
		{
			TPackets Retry;
			const auto Deadline = std::chrono::steady_clock::now() + 2s;
			while(Retry.empty() && std::chrono::steady_clock::now() < Deadline)
			{
				Connection.Update();
				Retry = ReceivePackets();
			}
			return Retry;
		}

		CNetPacketConstruct DataPacket(int PayloadSize = 1) const
		{
			CNetPacketConstruct Packet = {};
			Packet.m_NumChunks = 1;
			CNetChunkHeader Header;
			Header.m_Flags = 0;
			Header.m_Size = PayloadSize;
			Header.m_Sequence = -1;
			unsigned char *pPayload = Header.Pack(Packet.m_aChunkData, GetParam().m_Sixup ? 6 : 4);
			mem_zero(pPayload, PayloadSize);
			Packet.m_DataSize = (int)(pPayload + PayloadSize - Packet.m_aChunkData);
			return Packet;
		}

		TPackets SendPacket(CNetPacketConstruct Packet, int Copies)
		{
			CNetBase::SendPacket(m_Sender, &m_Target, &Packet, TOKEN, GetParam().m_Sixup, Copies);
			return ReceivePackets();
		}

		void InitConnection(CNetConnection &Connection)
		{
			Connection.Init(m_Sender, false);
			Connection.DirectInit(m_Target, TOKEN, TOKEN, GetParam().m_Sixup);
		}

		TPackets SendConnection(CNetConnection &Connection)
		{
			const unsigned char aData[] = {1, 2, 3};
			EXPECT_EQ(Connection.QueueChunk(0, sizeof(aData), aData), 0);
			EXPECT_EQ(Connection.Flush(), 1);
			return ReceivePackets();
		}
	};
}

TEST_P(CQmUpstreamRedundancyLoopback, DataPacketsUseConfiguredCopyCount)
{
	for(int Copies : {1, 2, 3})
	{
		SCOPED_TRACE(Copies);
		EXPECT_EQ(SendPacket(DataPacket(), Copies).size(), (size_t)Copies);
	}
}

TEST_P(CQmUpstreamRedundancyLoopback, CopyCountStaysWithinOneAndThree)
{
	EXPECT_EQ(SendPacket(DataPacket(), 0).size(), 1u);
	EXPECT_EQ(SendPacket(DataPacket(), 10).size(), 3u);
}

TEST_P(CQmUpstreamRedundancyLoopback, CompressedPacketsRetainEveryCopy)
{
	auto Packets = SendPacket(DataPacket(128), 3);
	ASSERT_EQ(Packets.size(), 3u);
	for(auto &Bytes : Packets)
	{
		bool Sixup = GetParam().m_Sixup;
		// 六人协议的数据包头部带安全令牌，UnpackPacket 在 Sixup 时必须能写回它。
		SECURITY_TOKEN SecurityToken = NET_SECURITY_TOKEN_UNKNOWN;
		CNetPacketConstruct Packet = {};
		EXPECT_EQ(CNetBase::UnpackPacket(Bytes.data(), (int)Bytes.size(), &Packet, Sixup, true, Sixup ? &SecurityToken : nullptr), 0);
		EXPECT_NE(Packet.m_Flags & NET_PACKETFLAG_COMPRESSION, 0);
		EXPECT_EQ(Packet.m_NumChunks, 1);
	}
}

TEST_P(CQmUpstreamRedundancyLoopback, CopiesHaveIdenticalPackedBytes)
{
	const auto Packets = SendPacket(DataPacket(128), 3);
	ASSERT_EQ(Packets.size(), 3u);
	EXPECT_EQ(Packets[0], Packets[1]);
	EXPECT_EQ(Packets[0], Packets[2]);
}

TEST_P(CQmUpstreamRedundancyLoopback, ResendDataPacketsRetainEveryCopy)
{
	auto Packet = DataPacket();
	Packet.m_Flags = NET_PACKETFLAG_RESEND;
	EXPECT_EQ(SendPacket(Packet, 2).size(), 2u);
}

TEST_P(CQmUpstreamRedundancyLoopback, ControlPacketsStaySingle)
{
	CNetPacketConstruct Packet = {};
	Packet.m_Flags = NET_PACKETFLAG_CONTROL;
	Packet.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;
	Packet.m_DataSize = 1;
	EXPECT_EQ(SendPacket(Packet, 3).size(), 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, SixupHandshakeWaitsForCompleteTokenReply)
{
	if(!GetParam().m_Sixup)
		GTEST_SKIP() << "Token replies are part of the 0.7 handshake";

	CNetConnection Connection;
	Connection.Init(m_Sender, false);
	ASSERT_EQ(Connection.Connect7(&m_Target, 1), 0);

	CNetPacketConstruct Reply = {};
	Reply.m_Flags = NET_PACKETFLAG_CONTROL;
	Reply.m_DataSize = 1;
	Reply.m_aChunkData[0] = protocol7::NET_CTRLMSG_TOKEN;
	EXPECT_EQ(Connection.Feed(&Reply, &m_Target, Connection.m_Token, NET_SECURITY_TOKEN_UNKNOWN), 0);
	EXPECT_EQ(Connection.State(), CNetConnection::EState::WANT_TOKEN);
}

TEST_P(CQmUpstreamRedundancyLoopback, LostTokenReplyRetriesOncePerIntervalWithoutExtendingTimeout)
{
	if(!GetParam().m_Sixup)
		GTEST_SKIP() << "Token replies are part of the 0.7 handshake";

	CNetConnection Connection;
	Connection.Init(m_Sender, false);
	ASSERT_EQ(Connection.Connect7(&m_Target, 1), 0);
	Connection.SetQmUpstreamCopies(3);
	const auto Start = Connection.LastRecvTime();
	const auto First = ReceivePackets();
	ASSERT_EQ(First.size(), 1u);

	// 丢弃首个请求，确认自动重试仍用同一份令牌，不延长连接超时。
	ASSERT_EQ(WaitForRetry(Connection), First);
	EXPECT_GT(time_get() - Start, time_freq() / 2);
	ASSERT_EQ(Connection.State(), CNetConnection::EState::WANT_TOKEN);
	EXPECT_EQ(Connection.LastRecvTime(), Start);

	CNetPacketConstruct Reply = {};
	Reply.m_Flags = NET_PACKETFLAG_CONTROL;
	Reply.m_DataSize = 1 + sizeof(TOKEN);
	Reply.m_aChunkData[0] = protocol7::NET_CTRLMSG_TOKEN;
	WriteSecurityToken(Reply.m_aChunkData + 1, TOKEN);
	ASSERT_EQ(Connection.Feed(&Reply, &m_Target, Connection.m_Token, TOKEN), 1);
	ASSERT_EQ(Connection.State(), CNetConnection::EState::CONNECT);
	const auto Connect = ReceivePackets();
	ASSERT_EQ(Connect.size(), 1u);
	EXPECT_NE(Connect, First);

	// 迟到的同一回复不应再次触发连接。
	EXPECT_EQ(Connection.Feed(&Reply, &m_Target, Connection.m_Token, TOKEN), 1);
	EXPECT_TRUE(ReceivePackets().empty());
}

TEST_P(CQmUpstreamRedundancyLoopback, ConnectRetrySendsTheSameControlRequest)
{
	CNetConnection Connection;
	Connection.Init(m_Sender, false);
	if(GetParam().m_Sixup)
	{
		ASSERT_EQ(Connection.Connect7(&m_Target, 1), 0);
		ASSERT_EQ(ReceivePackets().size(), 1u);

		CNetPacketConstruct Reply = {};
		Reply.m_Flags = NET_PACKETFLAG_CONTROL;
		Reply.m_DataSize = 1 + sizeof(TOKEN);
		Reply.m_aChunkData[0] = protocol7::NET_CTRLMSG_TOKEN;
		WriteSecurityToken(Reply.m_aChunkData + 1, TOKEN);
		ASSERT_EQ(Connection.Feed(&Reply, &m_Target, Connection.m_Token, TOKEN), 1);
	}
	else
	{
		ASSERT_EQ(Connection.Connect(&m_Target, 1), 0);
	}
	ASSERT_EQ(Connection.State(), CNetConnection::EState::CONNECT);

	const auto First = ReceivePackets();
	ASSERT_EQ(First.size(), 1u);

	EXPECT_EQ(WaitForRetry(Connection), First);
}

TEST_P(CQmUpstreamRedundancyLoopback, EmptyResendRequestsStaySingle)
{
	CNetPacketConstruct Packet = {};
	Packet.m_Flags = NET_PACKETFLAG_RESEND;
	EXPECT_EQ(SendPacket(Packet, 3).size(), 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, TrafficCountersIncludeAllSuccessfulCopies)
{
	NETSTATS Before;
	net_stats(&Before);
	const auto Packets = SendPacket(DataPacket(), 3);
	NETSTATS After;
	net_stats(&After);
	ASSERT_EQ(Packets.size(), 3u);
	EXPECT_EQ(After.sent_packets - Before.sent_packets, 3u);
	EXPECT_EQ(After.sent_bytes - Before.sent_bytes, 3u * Packets[0].size());
}

TEST_P(CQmUpstreamRedundancyLoopback, SendFailureStopsRemainingCopiesAndCountsError)
{
	NETSTATS Before;
	net_stats(&Before);
	NETADDR Unsupported = {};
	auto Packet = DataPacket();
	CNetBase::SendPacket(m_Sender, &Unsupported, &Packet, TOKEN, GetParam().m_Sixup, 3);
	NETSTATS After;
	net_stats(&After);
	EXPECT_EQ(After.sent_packets, Before.sent_packets);
	EXPECT_EQ(After.sent_bytes, Before.sent_bytes);
	EXPECT_EQ(After.send_errors - Before.send_errors, 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, CopySettingIsLocalToOneConnection)
{
	CNetConnection First;
	CNetConnection Second;
	InitConnection(First);
	InitConnection(Second);
	First.SetQmUpstreamCopies(3);
	EXPECT_EQ(SendConnection(First).size(), 3u);
	EXPECT_EQ(SendConnection(Second).size(), 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, ResetRemovesPreviousSessionCopySetting)
{
	CNetConnection Connection;
	InitConnection(Connection);
	Connection.SetQmUpstreamCopies(3);
	Connection.Reset();
	Connection.DirectInit(m_Target, TOKEN, TOKEN, GetParam().m_Sixup);
	EXPECT_EQ(SendConnection(Connection).size(), 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, DisablingCopiesRestoresSingleSend)
{
	CNetConnection Connection;
	InitConnection(Connection);
	Connection.SetQmUpstreamCopies(3);
	EXPECT_EQ(SendConnection(Connection).size(), 3u);
	Connection.SetQmUpstreamCopies(1);
	EXPECT_EQ(SendConnection(Connection).size(), 1u);
}

TEST_P(CQmUpstreamRedundancyLoopback, SixupBrowserQueryLeavesOnFirstMatchingTokenReply)
{
	if(!GetParam().m_Sixup)
		GTEST_SKIP() << "Token replies are part of the 0.7 handshake";

	CNetClient Client;
	NETADDR Bind = m_Target;
	Bind.port = 0;
	ASSERT_TRUE(Client.Open(Bind));
	const unsigned char aBytes[] = {1, 2, 3, 4};
	CNetChunk Query{};
	Query.m_Address = m_Target;
	Query.m_Address.type |= NETTYPE_TW7;
	Query.m_ClientId = -1;
	Query.m_Flags = NETSENDFLAG_CONNLESS;
	Query.m_pData = aBytes;
	Query.m_DataSize = sizeof(aBytes);
	int64_t SubmittedAt = 42;
	ASSERT_EQ(Client.Send(&Query, &SubmittedAt), 0);
	EXPECT_EQ(SubmittedAt, -1);

	ASSERT_EQ(net_socket_read_wait(m_Receiver, 1s), 1);
	NETADDR Peer{};
	unsigned char *pWire = nullptr;
	const int Size = net_udp_recv(m_Receiver, &Peer, &pWire);
	ASSERT_GT(Size, 0);
	SECURITY_TOKEN HeaderToken;
	SECURITY_TOKEN Echo;
	CNetPacketConstruct Packet{};
	bool Sixup = false;
	ASSERT_EQ(CNetBase::UnpackPacket(pWire, Size, &Packet, Sixup, true, &HeaderToken, &Echo), 0);
	ASSERT_TRUE(Sixup);
	ASSERT_TRUE(Packet.m_Flags & NET_PACKETFLAG_CONTROL);
	ASSERT_EQ(Packet.m_aChunkData[0], protocol7::NET_CTRLMSG_TOKEN);
	CNetBase::SendControlMsgWithToken7(m_Receiver, &Peer, Echo, 0, protocol7::NET_CTRLMSG_TOKEN, TOKEN, false);

	// 服务器列表使用独立的未连接套接字，客户端当前也可能在玩 0.6。
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	CNetChunk Received{};
	const auto BeforeDelivery = time_get_impl();
	ASSERT_EQ(Client.Recv(&Received, &HeaderToken, false), 0);
	const auto AfterDelivery = time_get_impl();
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);

	auto Replies = ReceivePackets();
	ASSERT_EQ(Replies.size(), 1u);
	Sixup = false;
	ASSERT_EQ(CNetBase::UnpackPacket(Replies.front().data(), static_cast<int>(Replies.front().size()), &Packet, Sixup, true, &HeaderToken, &Echo), 0);
	ASSERT_TRUE(Sixup);
	EXPECT_TRUE(Packet.m_Flags & NET_PACKETFLAG_CONNLESS);
	EXPECT_EQ(HeaderToken, TOKEN);
	ASSERT_EQ(Packet.m_DataSize, static_cast<int>(sizeof(aBytes)));
	EXPECT_EQ(mem_comp(Packet.m_aChunkData, aBytes, sizeof(aBytes)), 0);

	ASSERT_TRUE(CNetBase::SendPacketConnlessWithToken7(m_Receiver, &Peer, aBytes, sizeof(aBytes), Echo, TOKEN));
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	CNetClient::CReceiveTurn Turn;
	const auto BeforeReply = time_get_impl();
	ASSERT_EQ(Client.ReceiveChunk(&Received, &HeaderToken, false, Turn, -1), CNetClient::EReceive::CHUNK);
	const auto Timing = Turn.ConnlessTiming();
	EXPECT_GE(Timing.m_DeferredSentAt, BeforeDelivery);
	EXPECT_LE(Timing.m_DeferredSentAt, AfterDelivery);
	EXPECT_GE(Timing.m_ReceivedAt, BeforeReply);
	EXPECT_LE(Timing.m_ReceivedAt, time_get_impl());

	const auto CachedStart = time_get_impl();
	ASSERT_EQ(Client.Send(&Query, &SubmittedAt), 0);
	EXPECT_GE(SubmittedAt, CachedStart);
	EXPECT_LE(SubmittedAt, time_get_impl());
}

TEST_P(CQmUpstreamRedundancyLoopback, LegacyBrowserQueryReportsOnlySubmittedBytes)
{
	if(GetParam().m_Sixup)
		GTEST_SKIP() << "Immediate submission uses the legacy protocol";
	CNetClient Client;
	NETADDR Bind = m_Target;
	Bind.port = 0;
	ASSERT_TRUE(Client.Open(Bind));
	const unsigned char aBytes[] = {1, 2};
	CNetChunk Query{};
	Query.m_ClientId = -1;
	Query.m_Flags = NETSENDFLAG_CONNLESS | NETSENDFLAG_EXTENDED;
	Query.m_Address = m_Target;
	Query.m_pData = aBytes;
	Query.m_DataSize = sizeof(aBytes);
	const auto Start = time_get_impl();
	int64_t SentAt = -1;
	ASSERT_EQ(Client.Send(&Query, &SentAt), 0);
	EXPECT_GE(SentAt, Start);
	EXPECT_LE(SentAt, time_get_impl());
	ASSERT_EQ(ReceivePackets().size(), 1u);
	Query.m_Address.type = NETTYPE_INVALID;
	Client.Send(&Query, &SentAt);
	EXPECT_EQ(SentAt, -1);
}

TEST_P(CQmUpstreamRedundancyLoopback, ConnectionlessAndRawUdpTrafficStaySingle)
{
	CNetConnection Connection;
	InitConnection(Connection);
	Connection.SetQmUpstreamCopies(3);
	const unsigned char aData[] = {0, 0, 1, 2, 3};
	CNetBase::SendPacketConnless(m_Sender, &m_Target, aData, sizeof(aData), false, nullptr);
	EXPECT_EQ(ReceivePackets().size(), 1u);
	ASSERT_EQ(net_udp_send(m_Sender, &m_Target, aData, sizeof(aData)), (int)sizeof(aData));
	EXPECT_EQ(ReceivePackets().size(), 1u);
}

INSTANTIATE_TEST_SUITE_P(Protocols, CQmUpstreamRedundancyLoopback,
	::testing::Values(CProtocolCase{NETTYPE_IPV4, false}, CProtocolCase{NETTYPE_IPV4, true}, CProtocolCase{NETTYPE_IPV6, false}, CProtocolCase{NETTYPE_IPV6, true}),
	[](const ::testing::TestParamInfo<CProtocolCase> &Info) {
		return std::string(Info.param.m_NetType == NETTYPE_IPV4 ? "IPv4" : "IPv6") + (Info.param.m_Sixup ? "Sixup" : "Legacy");
	});
