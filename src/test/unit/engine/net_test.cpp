// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/network.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{

	int RejoinCallbackStub(int ClientId, void *pUser, bool Sixup, bool VanillaAuth)
	{
		return ClientId + (pUser != nullptr ? 100 : 0) + (Sixup ? 1 : 0) + (VanillaAuth ? 2 : 0);
	}

	void InitNetBase()
	{
		static bool s_Initialized = false;
		if(!s_Initialized)
		{
			CNetBase::Init();
			s_Initialized = true;
		}
	}

	int UnpackUncompressedPacket(int Size, CNetPacketConstruct *pPacket, bool AllowDecompression = true)
	{
		unsigned char aBuffer[NET_MAX_PACKETSIZE] = {};
		aBuffer[0] = 0; // no flags, ack 0
		aBuffer[1] = 0; // ack 0
		aBuffer[2] = 1; // one chunk
		bool Sixup = false;
		return CNetBase::UnpackPacket(aBuffer, Size, pPacket, Sixup, AllowDecompression);
	}

	int UnpackCompressedPacket(CNetPacketConstruct *pPacket, bool AllowDecompression, bool *pDecompressed = nullptr, int PayloadSize = 64)
	{
		InitNetBase();

		const unsigned char aPayload[4 * NET_MAX_PACKETSIZE] = {};
		unsigned char aBuffer[NET_MAX_PACKETSIZE] = {};
		aBuffer[0] = (NET_PACKETFLAG_COMPRESSION << 2) & 0xfc; // compression, ack 0
		aBuffer[1] = 0; // ack 0
		aBuffer[2] = 1; // one chunk
		const int CompressedSize = CNetBase::Compress(aPayload, PayloadSize,
			&aBuffer[NET_PACKETHEADERSIZE], NET_MAX_PACKETSIZE - NET_PACKETHEADERSIZE);
		bool Sixup = false;
		return CNetBase::UnpackPacket(aBuffer, NET_PACKETHEADERSIZE + CompressedSize, pPacket, Sixup, AllowDecompression, nullptr, nullptr, pDecompressed);
	}

	unsigned char *PackTestChunk(CNetPacketConstruct *pPacket, int Flags, int DataSize, const unsigned char *pData, bool Sixup, int Sequence = 17)
	{
		CNetChunkHeader Header;
		Header.m_Flags = Flags;
		Header.m_Size = DataSize;
		Header.m_Sequence = (Flags & NET_CHUNKFLAG_VITAL) ? Sequence : -1;
		unsigned char *pChunkData = Header.Pack(pPacket->m_aChunkData + pPacket->m_DataSize, Sixup ? 6 : 4);
		mem_copy(pChunkData, pData, DataSize);
		pPacket->m_DataSize = (int)(pChunkData + DataSize - pPacket->m_aChunkData);
		pPacket->m_NumChunks++;
		return pChunkData;
	}

	CNetPacketConstruct BuildTestPacket(bool Sixup)
	{
		CNetPacketConstruct Packet;
		mem_zero(&Packet, sizeof(Packet));
		Packet.m_Flags = 0;
		Packet.m_Ack = 234;
		const unsigned char aChunk1[] = {'h', 'e', 'l', 'l', 'o'};
		const unsigned char aChunk2[] = {'s', 'n', 'a', 'p'};
		PackTestChunk(&Packet, NET_CHUNKFLAG_VITAL, sizeof(aChunk1), aChunk1, Sixup);
		PackTestChunk(&Packet, 0, sizeof(aChunk2), aChunk2, Sixup);
		return Packet;
	}

	void ExpectPacketRoundtrip(const CNetPacketConstruct &Original, SECURITY_TOKEN SecurityToken, bool Sixup)
	{
		CNetPacketConstruct Packet = Original;
		unsigned char aBuffer[NET_MAX_PACKETSIZE];
		const int PackedSize = CNetBase::PackPacket(aBuffer, sizeof(aBuffer), &Packet, SecurityToken, Sixup);
		ASSERT_GT(PackedSize, 0);

		CNetPacketConstruct Unpacked;
		bool UnpackedSixup = Sixup;
		SECURITY_TOKEN UnpackedToken = NET_SECURITY_TOKEN_UNKNOWN;
		SECURITY_TOKEN ResponseToken = NET_SECURITY_TOKEN_UNKNOWN;
		ASSERT_EQ(CNetBase::UnpackPacket(aBuffer, PackedSize, &Unpacked, UnpackedSixup, true, &UnpackedToken, &ResponseToken), 0);
		EXPECT_EQ(UnpackedSixup, Sixup);
		EXPECT_EQ(Unpacked.m_Flags & ~NET_PACKETFLAG_COMPRESSION, Original.m_Flags);
		EXPECT_EQ(Unpacked.m_Ack, Original.m_Ack);
		EXPECT_EQ(Unpacked.m_NumChunks, Original.m_NumChunks);
		EXPECT_EQ(Unpacked.m_DataSize, Original.m_DataSize);
		EXPECT_EQ(mem_comp(Unpacked.m_aChunkData, Original.m_aChunkData, Original.m_DataSize), 0);
		if(Sixup)
			EXPECT_EQ(UnpackedToken, SecurityToken);
	}

	NETSOCKET BindUdpSocket(int Port)
	{
		NETADDR BindAddr = {};
		BindAddr.type = NETTYPE_IPV4;
		BindAddr.port = Port;
		return net_udp_create(BindAddr);
	}

} // namespace

TEST(Net, IdleCheckPreservesDatagramsAndDoesNotHideBufferedBatches)
{
	using TSocket = std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)>;
	NETADDR Target{};
	ASSERT_EQ(net_addr_from_str(&Target, "127.0.0.1"), 0);
	TSocket Sender(net_udp_create(Target), net_udp_close);
	TSocket Receiver(nullptr, net_udp_close);
	ASSERT_NE(Sender, nullptr);
	for(int i = 0; i < 25 && !Receiver; ++i)
	{
		Target.port = secure_rand_below(65535 - 1024) + 1024;
		Receiver.reset(net_udp_create(Target));
	}
	ASSERT_NE(Receiver, nullptr);
	const NETSOCKET aSockets[] = {Sender.get(), nullptr, Receiver.get()};
	EXPECT_TRUE(net_udp_queues_empty(aSockets, std::size(aSockets)));
	ASSERT_EQ(net_udp_send(Sender.get(), &Target, "a", 1), 1);
	ASSERT_EQ(net_udp_send(Sender.get(), &Target, "b", 1), 1);
	ASSERT_EQ(net_socket_read_wait(Receiver.get(), 1s), 1);
	for(const unsigned char Expected : {'a', 'b'})
	{
		ASSERT_FALSE(net_udp_queues_empty(aSockets, std::size(aSockets)));
		ASSERT_EQ(net_socket_read_wait(Receiver.get(), 1s), 1);
		NETADDR From{};
		unsigned char *pData = nullptr;
		ASSERT_EQ(net_udp_recv(Receiver.get(), &From, &pData), 1);
		ASSERT_NE(pData, nullptr);
		EXPECT_EQ(*pData, Expected);
	}
	EXPECT_TRUE(net_udp_queues_empty(aSockets, std::size(aSockets)));
}

namespace
{
	class CClientReceiveQueues : public testing::Test
	{
	protected:
		using TSocket = std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)>;
		TSocket m_Sender{nullptr, net_udp_close};
		TSocket m_Main{nullptr, net_udp_close};
		TSocket m_Dummy{nullptr, net_udp_close};
		NETADDR m_Target{};

		void SetUp() override
		{
			ASSERT_EQ(net_addr_from_str(&m_Target, "127.0.0.1"), 0);
			m_Sender.reset(net_udp_create(m_Target));
			m_Main.reset(net_udp_create(m_Target));
			for(int i = 0; i < 25 && !m_Dummy; ++i)
			{
				m_Target.port = secure_rand_below(65535 - 1024) + 1024;
				m_Dummy.reset(net_udp_create(m_Target));
			}
			ASSERT_NE(m_Sender, nullptr);
			ASSERT_NE(m_Main, nullptr);
			ASSERT_NE(m_Dummy, nullptr);
#if defined(CONF_FAMILY_WINDOWS)
			ASSERT_TRUE(net_udp_prime_receive(m_Main.get()));
			ASSERT_TRUE(net_udp_prime_receive(m_Dummy.get()));
#endif
		}
	};
}

TEST_F(CClientReceiveQueues, DummyCanWakeAnIdleMainAndPrefetchNeverOverwritesTheReturnedBytes)
{
	const NETSOCKET aSockets[] = {m_Main.get(), m_Dummy.get()};
	EXPECT_TRUE(net_udp_queues_empty(aSockets, std::size(aSockets)));
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "first", 5), 5);
	ASSERT_FALSE(net_udp_queues_empty(aSockets, std::size(aSockets), 1s));
#if defined(CONF_FAMILY_WINDOWS)
	// 已到达的分身报文无需启动计时器，重复查询也不能消费报文。
	EXPECT_EQ(net_udp_wait_input(aSockets, std::size(aSockets), 500us, nullptr, false), ENetUdpWake::READABLE);
	EXPECT_EQ(net_udp_wait_input(&aSockets[1], 1, 500us, nullptr, true), ENetUdpWake::READABLE);
#endif
	EXPECT_EQ(net_socket_read_wait(m_Main.get(), 0ns), 0);
	NETADDR From{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_udp_recv(m_Dummy.get(), &From, &pData), 5);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(From.type, NETTYPE_IPV4);
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "next", 4), 4);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
#if defined(CONF_FAMILY_WINDOWS)
	ASSERT_TRUE(net_udp_prime_receive(m_Dummy.get()));
#endif
	EXPECT_EQ(std::string(reinterpret_cast<char *>(pData), 5), "first");
	ASSERT_EQ(net_udp_recv(m_Dummy.get(), &From, &pData), 4);
	EXPECT_EQ(std::string(reinterpret_cast<char *>(pData), 4), "next");
	EXPECT_TRUE(net_udp_queues_empty(aSockets, std::size(aSockets)));
}

TEST_F(CClientReceiveQueues, BurstKeepsTheSourceAndOrderThroughRepeatedQueueWraps)
{
	constexpr int Count = 19;
	for(unsigned char Seq = 0; Seq < Count; ++Seq)
		ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, &Seq, 1), 1);

	const NETSOCKET aSockets[] = {m_Main.get(), nullptr, m_Dummy.get()};
	NETADDR Expected{};
	NETADDR From{};
	unsigned char *pData = nullptr;
	int Bytes = 0;
	for(int Seq = 0; Seq < Count; ++Seq)
	{
		ASSERT_FALSE(net_udp_queues_empty(aSockets, std::size(aSockets), 1s));
		ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 0ns), 1);
#if defined(CONF_FAMILY_WINDOWS)
		ASSERT_TRUE(net_udp_prime_receive(m_Dummy.get()));
#endif
		if(Seq > 0)
			EXPECT_EQ(*pData, Seq - 1);
		ASSERT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::PACKET);
		ASSERT_EQ(Bytes, 1);
		ASSERT_NE(pData, nullptr);
		EXPECT_EQ(*pData, Seq);
		if(Seq == 0)
			Expected = From;
		EXPECT_EQ(From, Expected);
	}
	EXPECT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::DRAINED);
	EXPECT_EQ(Bytes, 0);
	EXPECT_EQ(pData, nullptr);
	EXPECT_TRUE(net_udp_queues_empty(aSockets, std::size(aSockets)));
}

TEST_F(CClientReceiveQueues, ReusedAllocatorMemoryStartsEmptyAndAcceptsTheFirstDatagram)
{
	m_Dummy.reset();
	m_Dummy.reset(net_udp_create_with_allocator(m_Target, [](size_t Size) -> void * {
		void *pStorage = std::malloc(Size);
		if(pStorage)
			std::memset(pStorage, 0xa5, Size);
		return pStorage;
	}));
	ASSERT_NE(m_Dummy, nullptr);
	EXPECT_EQ(net_socket_read_wait(m_Dummy.get(), 0ns), 0);
	NETADDR From{};
	unsigned char *pData = nullptr;
	int Bytes = 0;
	ASSERT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::DRAINED);
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "fresh", 5), 5);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	ASSERT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::PACKET);
	ASSERT_EQ(Bytes, 5);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(mem_comp(pData, "fresh", 5), 0);
	EXPECT_EQ(From.type, NETTYPE_IPV4);
}

TEST_F(CClientReceiveQueues, EmptyPacketsAndTruncationCannotBeMistakenForIdleOrFullSizeData)
{
	char aData[NET_MAX_PACKETSIZE + 1]{};
	aData[NET_MAX_PACKETSIZE - 1] = 'x';
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, aData, 0), 0);
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, aData, sizeof(aData)), (int)sizeof(aData));
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, aData, NET_MAX_PACKETSIZE), NET_MAX_PACKETSIZE);
	NETADDR From{};
	unsigned char *pData = nullptr;
	int Bytes = 0;
	for(const auto Expected : {ENetUdpRead::EMPTY_DATAGRAM, ENetUdpRead::TRUNCATED})
	{
		ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
		EXPECT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), Expected);
		EXPECT_EQ(pData, nullptr);
		EXPECT_EQ(Bytes, 0);
	}
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	ASSERT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::PACKET);
	ASSERT_EQ(Bytes, NET_MAX_PACKETSIZE);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(pData[NET_MAX_PACKETSIZE - 1], 'x');
	EXPECT_EQ(net_udp_recv_one(m_Dummy.get(), From, pData, Bytes), ENetUdpRead::DRAINED);
}

TEST_F(CClientReceiveQueues, ClientSkipsTruncatedConnlessDataBeforeReturningTheNextCompletePacket)
{
	InitNetBase();
	m_Dummy.reset();
	CNetClient Client;
	ASSERT_TRUE(Client.Open(m_Target));
	unsigned char aOversized[NET_MAX_PACKETSIZE + 1] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, aOversized, sizeof(aOversized)), (int)sizeof(aOversized));
	CNetBase::SendPacketConnless(m_Sender.get(), &m_Target, "ok", 2, false, nullptr);
	CNetChunk Chunk{};
	SECURITY_TOKEN Token{};
	bool Drained = false;
	int GotPacket = 0;
	for(int Attempt = 0; Attempt < 2 && !GotPacket; ++Attempt)
	{
		ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
		GotPacket = Client.Recv(&Chunk, &Token, false, &Drained);
	}
	ASSERT_EQ(GotPacket, 1);
	EXPECT_FALSE(Drained);
	EXPECT_EQ(Chunk.m_ClientId, -1);
	ASSERT_EQ(Chunk.m_DataSize, 2);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "ok", 2), 0);
	EXPECT_EQ(Client.Recv(&Chunk, &Token, false, &Drained), 0);
	EXPECT_TRUE(Drained);
}

TEST_F(CClientReceiveQueues, ExpiredReadBudgetLeavesTheNextDatagramQueuedWithoutReportingDrain)
{
	InitNetBase();
	m_Dummy.reset();
	CNetClient Client;
	ASSERT_TRUE(Client.Open(m_Target));
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "", 0), 0);
	CNetBase::SendPacketConnless(m_Sender.get(), &m_Target, "next", 4, false, nullptr);

	CNetChunk Chunk{};
	SECURITY_TOKEN Token{};
	bool Drained = true;
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	// 直接使用过去的截止时间，结果不依赖机器快慢或线程调度。
	EXPECT_EQ(Client.Recv(&Chunk, &Token, false, &Drained, 0), 0);
	EXPECT_FALSE(Drained);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Client.Recv(&Chunk, &Token, false, &Drained, 0), 1);
	ASSERT_EQ(Chunk.m_DataSize, 4);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "next", 4), 0);
	EXPECT_FALSE(Drained);
	EXPECT_EQ(Client.Recv(&Chunk, &Token, false, &Drained, 0), 0);
	EXPECT_TRUE(Drained);
}

TEST_F(CClientReceiveQueues, ResumedControlOnlyReadsKeepTheirLimitAndAChunkResetsIt)
{
	InitNetBase();
	m_Dummy.reset();
	CNetClient Client;
	ASSERT_TRUE(Client.Open(m_Target));
	CNetChunk Chunk{};
	SECURITY_TOKEN Token{};
	CNetClient::CReceiveTurn Turn;
	using EReceive = CNetClient::EReceive;

	// 过去的截止时间确保每次仅消费一报。逐次送入避免依赖系统 UDP 缓冲大小。
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "", 0), 0);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Client.ReceiveChunk(&Chunk, &Token, false, Turn, 0), EReceive::YIELDED);
	CNetBase::SendPacketConnless(m_Sender.get(), &m_Target, "ok", 2, false, nullptr);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Client.ReceiveChunk(&Chunk, &Token, false, Turn, 0), EReceive::CHUNK);
	ASSERT_EQ(Chunk.m_DataSize, 2);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "ok", 2), 0);

	for(int i = 1; i <= 64; ++i)
	{
		ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "", 0), 0);
		ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
		ASSERT_EQ(Client.ReceiveChunk(&Chunk, &Token, false, Turn, 0), i == 64 ? EReceive::STOPPED : EReceive::YIELDED);
	}

	CNetClient::CReceiveTurn Next;
	EXPECT_EQ(Client.ReceiveChunk(&Chunk, &Token, false, Next, 0), EReceive::DRAINED);
	Client.Close();
	EXPECT_EQ(Client.ReceiveChunk(&Chunk, &Token, false, Next, 0), EReceive::STOPPED);
}

TEST_F(CClientReceiveQueues, ExplicitRebindKeepsTheFixedPortButDropsOldReceiveEvents)
{
	m_Dummy.reset();
	CNetClient Client;
	ASSERT_TRUE(Client.Open(m_Target, true));
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "old", 3), 3);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);

	ASSERT_TRUE(Client.Rebind(m_Target, true));
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	EXPECT_EQ(net_socket_read_wait(Client.m_Socket, 0ns), 0);
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "new", 3), 3);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	NETADDR From{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_udp_recv(Client.m_Socket, &From, &pData), 3);
	EXPECT_EQ(mem_comp(pData, "new", 3), 0);
}

TEST_F(CClientReceiveQueues, OccupiedRebindTargetKeepsOriginalSocketAndItsUnreadDatagram)
{
	CNetClient Client;
	NETADDR Bind = m_Target;
	Bind.port = 0;
	ASSERT_TRUE(Client.Open(Bind));
	const auto Original = Client.m_Socket;
	ASSERT_EQ(net_udp_send(Original, &m_Target, "probe", 5), 5);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	NETADDR Local{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_udp_recv(m_Dummy.get(), &Local, &pData), 5);
	ASSERT_EQ(net_udp_send(m_Dummy.get(), &Local, "keep", 4), 4);
	ASSERT_EQ(net_socket_read_wait(Original, 1s), 1);

	ASSERT_FALSE(Client.Rebind(m_Target));
	ASSERT_EQ(Client.m_Socket, Original);
	NETADDR From{};
	ASSERT_EQ(net_udp_recv(Client.m_Socket, &From, &pData), 4);
	EXPECT_EQ(mem_comp(pData, "keep", 4), 0);
}

TEST_F(CClientReceiveQueues, ClosingAConnectingClientDetachesAllSocketUsersBeforeReopen)
{
	InitNetBase();
	CNetClient Client;
	auto Bind = m_Target;
	Bind.port = 0;
	ASSERT_TRUE(Client.Open(Bind));
	Client.Connect(&m_Target, 1);
	ASSERT_EQ(Client.State(), NETSTATE_CONNECTING);
	EXPECT_FALSE(Client.Rebind(Bind));
	EXPECT_EQ(Client.State(), NETSTATE_CONNECTING);
	Client.Close();
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	EXPECT_EQ(Client.NetType(), NETTYPE_INVALID);
	EXPECT_EQ(Client.Flush(), -1);
	EXPECT_FALSE(Client.HasBufferedPacket());
	Client.Disconnect("already closed");
	Client.Connect7(&m_Target, 1);
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	Client.Close();
	ASSERT_TRUE(Client.Open(Bind));
	EXPECT_EQ(Client.NetType(), NETTYPE_IPV4);
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	EXPECT_EQ(Client.Flush(), 0);
	EXPECT_EQ(net_socket_read_wait(Client.m_Socket, 0ns), 0);
}

TEST_F(CClientReceiveQueues, EachAddressFamilyKeepsItsOwnInOrderStream)
{
	constexpr int Families = NETTYPE_IPV4 | NETTYPE_IPV6;
	NETADDR Bind{};
	Bind.type = Families;
	TSocket Sender(net_udp_create(Bind), net_udp_close);
	TSocket Receiver(nullptr, net_udp_close);
	for(int i = 0; i < 25 && !Receiver; ++i)
	{
		Bind.port = secure_rand_below(65535 - 1024) + 1024;
		Receiver.reset(net_udp_create(Bind));
	}
	ASSERT_NE(Sender, nullptr);
	ASSERT_NE(Receiver, nullptr);
	if(net_socket_type(Sender.get()) != Families || net_socket_type(Receiver.get()) != Families)
		GTEST_SKIP() << "IPv6 loopback is unavailable";
#if defined(CONF_FAMILY_WINDOWS)
	ASSERT_TRUE(net_udp_prime_receive(Receiver.get()));
#else
	(void)net_udp_prime_receive(Receiver.get());
#endif
	NETADDR aTargets[2]{};
	ASSERT_EQ(net_addr_from_str(&aTargets[0], "127.0.0.1"), 0);
	ASSERT_EQ(net_addr_from_str(&aTargets[1], "[::1]"), 0);
	for(auto &Target : aTargets)
		Target.port = Bind.port;
	// 先确认 IPv6 队首已就绪。每取一报再给两边各补一报，IPv4 一直有数据也不能饿死 IPv6。
	const unsigned char First = 0;
	ASSERT_EQ(net_udp_send(Sender.get(), &aTargets[1], &First, 1), 1);
	ASSERT_EQ(net_socket_read_wait(Receiver.get(), 1s), 1);
	constexpr int Count = 24;
	int aNext[2]{};
	for(int i = 0; i < Count * 2; ++i)
	{
		if(i < Count)
		{
			const auto Seq = static_cast<unsigned char>(i);
			ASSERT_EQ(net_udp_send(Sender.get(), &aTargets[0], &Seq, 1), 1);
			if(i)
				ASSERT_EQ(net_udp_send(Sender.get(), &aTargets[1], &Seq, 1), 1);
			// 重复启用不能把轮转进度清零。
			(void)net_udp_prime_receive(Receiver.get());
		}
		ASSERT_EQ(net_socket_read_wait(Receiver.get(), 1s), 1);
		NETADDR From{};
		unsigned char *pData = nullptr;
		ASSERT_EQ(net_udp_recv(Receiver.get(), &From, &pData), 1);
		ASSERT_NE(pData, nullptr);
		ASSERT_TRUE(From.type == NETTYPE_IPV4 || From.type == NETTYPE_IPV6);
		const int Family = From.type == NETTYPE_IPV6;
		EXPECT_EQ(*pData, aNext[Family]++);
		if(i == Count - 1)
		{
			EXPECT_GT(aNext[0], 0);
			EXPECT_GT(aNext[1], 0);
		}
	}
	EXPECT_EQ(aNext[0], Count);
	EXPECT_EQ(aNext[1], Count);
}

TEST_F(CClientReceiveQueues, OversizedDatagramIsDiscardedAndTheNextDatagramSurvives)
{
	char aTooLarge[1600]{};
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, aTooLarge, sizeof(aTooLarge)), (int)sizeof(aTooLarge));
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "ok", 2), 2);
	NETADDR From{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	EXPECT_EQ(net_udp_recv(m_Dummy.get(), &From, &pData), -1);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	ASSERT_EQ(net_udp_recv(m_Dummy.get(), &From, &pData), 2);
	EXPECT_EQ(std::string(reinterpret_cast<char *>(pData), 2), "ok");
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(CClientReceiveQueues, DataQueuedBeforePrimingAndShutdownWithAnOutstandingRead)
{
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "probe", 5), 5);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	NETADDR Reply{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_udp_recv(m_Dummy.get(), &Reply, &pData), 5);
	ASSERT_EQ(net_udp_send(m_Dummy.get(), &Reply, "reply", 5), 5);
	ASSERT_EQ(net_socket_read_wait(m_Sender.get(), 1s), 1);
	ASSERT_TRUE(net_udp_prime_receive(m_Sender.get()));
	ASSERT_EQ(net_socket_read_wait(m_Sender.get(), 1s), 1);
	ASSERT_EQ(net_udp_recv(m_Sender.get(), &Reply, &pData), 5);
	EXPECT_EQ(std::string(reinterpret_cast<char *>(pData), 5), "reply");
	m_Sender.reset();
	m_Main.reset();
	m_Dummy.reset();
	TSocket Reopened(net_udp_create(m_Target), net_udp_close);
	ASSERT_NE(Reopened, nullptr);
	ASSERT_TRUE(net_udp_prime_receive(Reopened.get()));
	EXPECT_EQ(net_socket_read_wait(Reopened.get(), 0ns), 0);
}
#endif

TEST(Net, Ipv4AndIpv6Work)
{
	NETADDR Bindaddr = {};
	NETSOCKET Socket1;
	NETSOCKET Socket2;

	Bindaddr.type = NETTYPE_IPV4 | NETTYPE_IPV6;
	Socket2 = net_udp_create(Bindaddr);
	do
	{
		Bindaddr.port = secure_rand_below(65535 - 1024) + 1024;
	} while(!(Socket1 = net_udp_create(Bindaddr)));

	NETADDR LocalhostV4;
	NETADDR LocalhostV6;
	NETADDR TargetV4;
	NETADDR TargetV6;
	ASSERT_FALSE(net_addr_from_str(&LocalhostV4, "127.0.0.1"));
	ASSERT_FALSE(net_addr_from_str(&LocalhostV6, "[::1]"));
	TargetV4 = LocalhostV4;
	TargetV6 = LocalhostV6;
	TargetV4.port = Bindaddr.port;
	TargetV6.port = Bindaddr.port;

	NETADDR Addr;
	unsigned char *pData;

	EXPECT_EQ(net_udp_send(Socket2, &TargetV4, "abc", 3), 3);

	EXPECT_EQ(net_socket_read_wait(Socket1, 10s), 1);
	ASSERT_EQ(net_udp_recv(Socket1, &Addr, &pData), 3);
	Addr.port = 0;
	EXPECT_EQ(Addr, LocalhostV4);
	EXPECT_EQ(mem_comp(pData, "abc", 3), 0);

	EXPECT_EQ(net_udp_send(Socket2, &TargetV6, "def", 3), 3);

	EXPECT_EQ(net_socket_read_wait(Socket1, 10s), 1);
	ASSERT_EQ(net_udp_recv(Socket1, &Addr, &pData), 3);
	Addr.port = 0;
	EXPECT_EQ(Addr, LocalhostV6);
	EXPECT_EQ(mem_comp(pData, "def", 3), 0);

	net_udp_close(Socket1);
	net_udp_close(Socket2);
}

TEST(Net, DualStackBindFailsWhenIpv4AddressInUse)
{
	NETADDR Ipv6Probe = {};
	ASSERT_EQ(net_addr_from_str(&Ipv6Probe, "[::1]"), 0);
	NETSOCKET Ipv6ProbeSocket = net_udp_create(Ipv6Probe);
	if(!Ipv6ProbeSocket)
		GTEST_SKIP() << "IPv6 loopback is unavailable";
	net_udp_close(Ipv6ProbeSocket);

	NETADDR BindAddr = {};
	BindAddr.type = NETTYPE_IPV4;
	NETSOCKET Ipv4Socket = nullptr;
	for(int Attempt = 0; Attempt < 100 && !Ipv4Socket; ++Attempt)
	{
		BindAddr.port = secure_rand_below(65535 - 1024) + 1024;
		Ipv4Socket = net_udp_create(BindAddr);
	}
	ASSERT_NE(Ipv4Socket, nullptr);

	BindAddr.type = NETTYPE_IPV4 | NETTYPE_IPV6;
	EXPECT_EQ(net_udp_create(BindAddr), nullptr);
	net_udp_close(Ipv4Socket);

	NETADDR TcpIpv6Probe = {};
	ASSERT_EQ(net_addr_from_str(&TcpIpv6Probe, "[::1]"), 0);
	NETSOCKET TcpIpv6ProbeSocket = net_tcp_create(TcpIpv6Probe);
	if(!TcpIpv6ProbeSocket)
		GTEST_SKIP() << "IPv6 loopback TCP is unavailable";
	net_tcp_close(TcpIpv6ProbeSocket);

	BindAddr.port = 0;
	NETSOCKET TcpIpv4Socket = nullptr;
	for(int Attempt = 0; Attempt < 100 && !TcpIpv4Socket; ++Attempt)
	{
		BindAddr.port = secure_rand_below(65535 - 1024) + 1024;
		TcpIpv4Socket = net_tcp_create(BindAddr);
	}
	ASSERT_NE(TcpIpv4Socket, nullptr);

	// 只是 bind 过的 TCP 套接字在 Linux 上还能被 SO_REUSEADDR 再绑一次，
	// listen 之后端口才算真正被占用，这样才能验到 address_in_use 的判定。
	ASSERT_EQ(net_tcp_listen(TcpIpv4Socket, 1), 0);

	BindAddr.type = NETTYPE_IPV4 | NETTYPE_IPV6;
	EXPECT_EQ(net_tcp_create(BindAddr), nullptr);
	net_tcp_close(TcpIpv4Socket);
}

TEST(Net, FailedUdpSendDoesNotCountAsSentTraffic)
{
	NETSOCKET Socket = BindUdpSocket(0);
	ASSERT_NE(Socket, nullptr);

	NETADDR IncompatibleTarget = {};
	ASSERT_FALSE(net_addr_from_str(&IncompatibleTarget, "[::1]:1"));

	NETSTATS Before = {};
	NETSTATS After = {};
	net_stats(&Before);
	EXPECT_EQ(net_udp_send(Socket, &IncompatibleTarget, "x", 1), -1);
	net_stats(&After);

	EXPECT_EQ(After.sent_packets, Before.sent_packets);
	EXPECT_EQ(After.sent_bytes, Before.sent_bytes);
	EXPECT_EQ(After.send_errors, Before.send_errors + 1);
	net_udp_close(Socket);
}

TEST(Net, SuccessfulUdpSendCountsAsSentTraffic)
{
	NETSOCKET Socket = BindUdpSocket(0);
	ASSERT_NE(Socket, nullptr);

	NETADDR Target = {};
	ASSERT_FALSE(net_addr_from_str(&Target, "127.0.0.1:1"));
	NETSTATS Before = {};
	NETSTATS After = {};
	net_stats(&Before);
	EXPECT_EQ(net_udp_send(Socket, &Target, "abc", 3), 3);
	net_stats(&After);

	EXPECT_EQ(After.sent_packets, Before.sent_packets + 1);
	EXPECT_EQ(After.sent_bytes, Before.sent_bytes + 3);
	EXPECT_EQ(After.send_errors, Before.send_errors);
	net_udp_close(Socket);
}

TEST(NetClient, DestructionReleasesUdpSocket)
{
	NETADDR BindAddr = {};
	ASSERT_EQ(net_addr_from_str(&BindAddr, "127.0.0.1"), 0);
	{
		CNetClient Client;
		bool Opened = false;
		for(int Attempt = 0; Attempt < 100 && !Opened; ++Attempt)
		{
			BindAddr.port = secure_rand_below(65535 - 1024 + 1) + 1024;
			Opened = Client.Open(BindAddr);
		}
		ASSERT_TRUE(Opened);
	}

	const std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)> pSocket(net_udp_create(BindAddr), net_udp_close);
	EXPECT_NE(pSocket, nullptr);
}

TEST(NetClient, QosCanBeDisabledAndReenabledWithoutAConnection)
{
	CNetClient Client;
	NETADDR BindAddr = {};
	BindAddr.type = NETTYPE_IPV4;
	ASSERT_TRUE(Client.Open(BindAddr, true));
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);

	Client.SetLowLatency(false);
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::DISABLED);

	Client.SetLowLatency(true);
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);
	EXPECT_STREQ(Client.QosStatusName(), "pending");

	NETADDR UnvalidatedPeer = {};
	ASSERT_FALSE(net_addr_from_str(&UnvalidatedPeer, "127.0.0.1:8303"));
	Client.Connect(&UnvalidatedPeer, 1);
	Client.SetLowLatency(false);
	Client.SetLowLatency(true);
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);

	Client.Disconnect("test");
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);

	Client.Connect7(&UnvalidatedPeer, 1);
	Client.SetLowLatency(false);
	Client.SetLowLatency(true);
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);
	Client.Disconnect("test");
	Client.SetLowLatency(false);
	Client.SetLowLatency(true);
	EXPECT_EQ(Client.QosStatus(), ENetQosStatus::PENDING);
	Client.Close();
}

TEST(NetClient, ConnectionlessSendFailsAfterClose)
{
	CNetClient Client{};
	NETADDR BindAddr{};
	ASSERT_EQ(net_addr_from_str(&BindAddr, "127.0.0.1"), 0);
	ASSERT_TRUE(Client.Open(BindAddr));
	Client.Close();

	const char aRequest[] = "request";
	CNetChunk Chunk{};
	Chunk.m_ClientId = -1;
	Chunk.m_Address = BindAddr;
	Chunk.m_Flags = NETSENDFLAG_CONNLESS;
	Chunk.m_pData = aRequest;
	Chunk.m_DataSize = sizeof(aRequest) - 1;

	EXPECT_EQ(Client.Send(&Chunk), -1);
	Chunk.m_Address.type |= NETTYPE_TW7;
	EXPECT_EQ(Client.Send(&Chunk), -1);
}

TEST(Net, ConnectionRejectsUnexpectedAddressWhileConnecting)
{
	InitNetBase();

	NETSOCKET Socket = BindUdpSocket(0);
	ASSERT_TRUE(Socket);

	NETADDR ConnectAddr = {};
	NETADDR AlternativeConnectAddr = {};
	NETADDR UnexpectedAddr = {};
	ASSERT_FALSE(net_addr_from_str(&ConnectAddr, "127.0.0.1:8303"));
	ASSERT_FALSE(net_addr_from_str(&AlternativeConnectAddr, "127.0.0.2:8303"));
	ASSERT_FALSE(net_addr_from_str(&UnexpectedAddr, "127.0.0.3:8303"));
	const NETADDR aConnectAddrs[] = {ConnectAddr, AlternativeConnectAddr};

	{
		CNetConnection Connection;
		Connection.Init(Socket, false);
		ASSERT_EQ(Connection.Connect(aConnectAddrs, std::size(aConnectAddrs)), 0);

		CNetPacketConstruct Packet = {};
		Packet.m_NumChunks = 1;
		Packet.m_DataSize = 1;
		EXPECT_EQ(Connection.Feed(&Packet, &UnexpectedAddr), 0);
		EXPECT_EQ(Connection.Feed(&Packet, &AlternativeConnectAddr), 1);
		EXPECT_EQ(Connection.State(), CNetConnection::EState::CONNECT);
	}

	net_udp_close(Socket);
}

TEST(Net, PackPacketKeepsLegacyRoundtrip)
{
	InitNetBase();

	ExpectPacketRoundtrip(BuildTestPacket(false), NET_SECURITY_TOKEN_UNSUPPORTED, false);
	ExpectPacketRoundtrip(BuildTestPacket(true), 0x1234567, true);
}

TEST(Net, PackPacketRejectsTooSmallBuffer)
{
	InitNetBase();

	CNetPacketConstruct Packet;
	mem_zero(&Packet, sizeof(Packet));
	Packet.m_Flags = NET_PACKETFLAG_CONTROL;
	Packet.m_Ack = 1;
	Packet.m_DataSize = 1;
	Packet.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;

	unsigned char aBuffer[2];
	EXPECT_EQ(CNetBase::PackPacket(aBuffer, sizeof(aBuffer), &Packet, NET_SECURITY_TOKEN_UNSUPPORTED), -1);
}

TEST(Net, InPlaceChunksKeepBorrowedBytesUntilTheNextReadAndExposeNoPhantomWork)
{
	for(bool Sixup : {false, true})
	{
		CPacketChunkUnpacker Unpacker;
		CNetConnection Connection;
		Connection.m_Sixup = Sixup;
		auto &Packet = Unpacker.BeginPacket();
		Packet = {};
		const unsigned char aFirst[] = {'o', 'n', 'e'};
		const unsigned char aSecond[] = {'t', 'w', 'o'};
		const auto *pFirst = PackTestChunk(&Packet, 0, sizeof(aFirst), aFirst, Sixup);
		const auto *pSecond = PackTestChunk(&Packet, 0, sizeof(aSecond), aSecond, Sixup);
		EXPECT_FALSE(Unpacker.HasPacket());
		Unpacker.CommitPacket(NETADDR{}, &Connection, 7);
		CNetChunk Chunk{};
		ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Chunk.m_ClientId, 7);
		EXPECT_EQ(Chunk.m_pData, pFirst);
		EXPECT_TRUE(Unpacker.HasPacket());
		ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Chunk.m_pData, pSecond);
		EXPECT_FALSE(Unpacker.HasPacket());
		EXPECT_EQ(mem_comp(Chunk.m_pData, aSecond, sizeof(aSecond)), 0);
		EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
	}
}

TEST(Net, InPlaceRetryAndResetCannotLeakThePreviousPacketsChunks)
{
	CPacketChunkUnpacker Unpacker;
	CNetConnection Connection;
	Connection.m_Sixup = false;
	auto &Packet = Unpacker.BeginPacket();
	Packet = {};
	const unsigned char aStale[] = {'o', 'l', 'd'};
	PackTestChunk(&Packet, 0, sizeof(aStale), aStale, false);
	PackTestChunk(&Packet, 0, sizeof(aStale), aStale, false);
	Unpacker.CommitPacket(NETADDR{}, &Connection, 3);
	CNetChunk Chunk{};
	ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
	ASSERT_TRUE(Unpacker.HasPacket());
	Unpacker.Reset();
	ASSERT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
	EXPECT_EQ(UnpackUncompressedPacket(NET_MAX_PACKETSIZE + 1, &Unpacker.BeginPacket()), -1);
	EXPECT_FALSE(Unpacker.HasPacket());
	auto &Next = Unpacker.BeginPacket();
	Next = {};
	const unsigned char aNext[] = {'n', 'e', 'w'};
	PackTestChunk(&Next, 0, sizeof(aNext), aNext, false);
	Unpacker.CommitPacket(NETADDR{}, &Connection, 9);
	ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
	ASSERT_EQ(Chunk.m_DataSize, (int)sizeof(aNext));
	EXPECT_EQ(Chunk.m_ClientId, 9);
	EXPECT_EQ(mem_comp(Chunk.m_pData, aNext, sizeof(aNext)), 0);
	EXPECT_FALSE(Unpacker.HasPacket());
}

TEST(Net, PacketChunkUnpackerSkipsOldVitalChunk)
{
	CNetPacketConstruct Packet;
	mem_zero(&Packet, sizeof(Packet));
	const unsigned char aOldVital[] = {'o', 'l', 'd'};
	const unsigned char aNextChunk[] = {'n', 'e', 'x', 't'};
	PackTestChunk(&Packet, NET_CHUNKFLAG_VITAL, sizeof(aOldVital), aOldVital, false, 0);
	PackTestChunk(&Packet, 0, sizeof(aNextChunk), aNextChunk, false);

	NETADDR Addr = {};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);

	CPacketChunkUnpacker Unpacker;
	Unpacker.FeedPacket(Addr, Packet, &Connection, 0);

	CNetChunk Chunk;
	ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
	EXPECT_EQ(Chunk.m_DataSize, (int)sizeof(aNextChunk));
	EXPECT_EQ(mem_comp(Chunk.m_pData, aNextChunk, sizeof(aNextChunk)), 0);
	EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
}

TEST(Net, PacketChunkUnpackerRejectsMissingDeclaredChunk)
{
	CNetPacketConstruct Packet;
	mem_zero(&Packet, sizeof(Packet));
	const unsigned char aChunk[] = {'o', 'n', 'e'};
	PackTestChunk(&Packet, 0, sizeof(aChunk), aChunk, false);
	Packet.m_NumChunks++;

	NETADDR Addr = {};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);

	CPacketChunkUnpacker Unpacker;
	Unpacker.FeedPacket(Addr, Packet, &Connection, 0);

	CNetChunk Chunk;
	ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
	EXPECT_EQ(Chunk.m_DataSize, (int)sizeof(aChunk));
	EXPECT_EQ(mem_comp(Chunk.m_pData, aChunk, sizeof(aChunk)), 0);
	EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
}

TEST(Net, ClientRejoinCallbackCarriesProtocolAndAuth)
{
	// 官方 7131ad28b：重连回调签名带上协议与认证信息
	NETFUNC_CLIENTREJOIN pfnRejoin = RejoinCallbackStub;
	EXPECT_EQ(pfnRejoin(1, nullptr, true, false), 2);
	EXPECT_EQ(pfnRejoin(1, nullptr, false, true), 3);
}

TEST(Net, UnpackCompressedPacket)
{
	CNetPacketConstruct Packet;
	bool Decompressed = false;
	EXPECT_EQ(UnpackCompressedPacket(&Packet, true, &Decompressed), 0);
	EXPECT_EQ(Packet.m_DataSize, 64);
	EXPECT_TRUE(Decompressed);
}

TEST(Net, UnpackCompressedPacketWithoutDecompression)
{
	CNetPacketConstruct Packet;
	bool Decompressed = true;
	EXPECT_EQ(UnpackCompressedPacket(&Packet, false, &Decompressed), -1);
	EXPECT_FALSE(Decompressed);
}

TEST(Net, UnpackOversizedCompressedPacket)
{
	CNetPacketConstruct Packet;
	bool Decompressed = false;
	EXPECT_EQ(UnpackCompressedPacket(&Packet, true, &Decompressed, (int)sizeof(Packet.m_aChunkData) + 1), -1);
	EXPECT_TRUE(Decompressed);
}

TEST(Net, UnpackUncompressedPacketWithoutDecompression)
{
	CNetPacketConstruct Packet;
	EXPECT_EQ(UnpackUncompressedPacket(NET_PACKETHEADERSIZE + (int)sizeof(Packet.m_aChunkData), &Packet, false), 0);
}

TEST(Net, UnpackMaximumUncompressedPacket)
{
	CNetPacketConstruct Packet;
	EXPECT_EQ(UnpackUncompressedPacket(NET_PACKETHEADERSIZE + (int)sizeof(Packet.m_aChunkData), &Packet), 0);
	EXPECT_EQ(Packet.m_DataSize, (int)sizeof(Packet.m_aChunkData));
	EXPECT_EQ(UnpackUncompressedPacket(NET_MAX_PACKETSIZE, &Packet), 0);
}

TEST(Net, UnpackOversizedUncompressedPacket)
{
	CNetPacketConstruct Packet;
	EXPECT_EQ(UnpackUncompressedPacket(NET_PACKETHEADERSIZE + (int)sizeof(Packet.m_aChunkData) + 1, &Packet), -1);
}

TEST(NetPacketRead, ConnectedChunksBorrowUncompressedWireBytesUntilTheLastChunk)
{
	constexpr SECURITY_TOKEN Token = 0x12345678;
	for(bool Sixup : {false, true})
	{
		NETADDR Addr{};
		Addr.type = NETTYPE_IPV4;
		CNetConnection Connection;
		Connection.Init(nullptr, false);
		Connection.DirectInit(Addr, Token, Token, Sixup);
		CNetPacketConstruct Payload{};
		const unsigned char aOne[] = {31, 32};
		const unsigned char aTwo[] = {41, 42, 43};
		PackTestChunk(&Payload, NET_CHUNKFLAG_VITAL, sizeof(aOne), aOne, Sixup, 1);
		PackTestChunk(&Payload, 0, sizeof(aTwo), aTwo, Sixup);

		unsigned char aWire[NET_MAX_PACKETSIZE] = {0, 0, 2};
		const int Start = NET_PACKETHEADERSIZE + (Sixup ? sizeof(Token) : 0);
		mem_copy(aWire + Start, Payload.m_aChunkData, Payload.m_DataSize);
		WriteSecurityToken(aWire + NET_PACKETHEADERSIZE + (Sixup ? 0 : Payload.m_DataSize), Token);

		CPacketChunkUnpacker Reader;
		SECURITY_TOKEN Security, Response;
		bool ReadSixup = Sixup;
		const auto Incoming = Reader.ReadPacket(aWire, NET_PACKETHEADERSIZE + Payload.m_DataSize + sizeof(Token), ReadSixup, &Security, &Response);
		ASSERT_TRUE(Incoming);
		EXPECT_EQ(Incoming->m_Data.data(), aWire + Start);
		ASSERT_FALSE(Reader.HasPacket());
		ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 4, Security, Response));
		CNetChunk Chunk{};
		ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Chunk.m_ClientId, 4);
		EXPECT_EQ(Chunk.m_pData, aWire + Start + 3);
		EXPECT_EQ(Connection.AckSequence(), 1);
		ASSERT_TRUE(Reader.HasPacket());
		ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Chunk.m_pData, aWire + Start + 3 + sizeof(aOne) + 2);
		EXPECT_EQ(mem_comp(Chunk.m_pData, aTwo, sizeof(aTwo)), 0);
		EXPECT_FALSE(Reader.HasPacket());
		EXPECT_FALSE(Reader.AcceptPacket(Addr, Connection, 4, Security, Response));
		EXPECT_FALSE(Reader.UnpackNextChunk(&Chunk));
	}
}

TEST(NetPacketRead, DatagramTimeBelongsToTheWholeValidatedPacketNotToTheChunk)
{
	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	unsigned char aWire[] = {0, 0, 2, 0, 1, 'a', 0, 1, 'b'};
	CPacketChunkUnpacker Reader;
	CNetChunk Chunk{};
	bool Sixup = false;
	SECURITY_TOKEN Security, Response;
	for(const int64_t At : {1200, 1860})
	{
		ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
		EXPECT_EQ(Reader.ReceivedAt(), -1);
		ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 0, Security, Response, At));
		ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Reader.ReceivedAt(), At);
		ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Reader.ReceivedAt(), At);
		EXPECT_FALSE(Reader.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Reader.ReceivedAt(), -1);
	}
	ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
	ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 0, Security, Response, 2100));
	ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
	Connection.Reset();
	EXPECT_FALSE(Reader.UnpackNextChunk(&Chunk));
	EXPECT_EQ(Reader.ReceivedAt(), -1);
}

TEST(NetPacketRead, LegacyTokenIsCheckedAndRemovedBeforeTheChunkBoundary)
{
	constexpr SECURITY_TOKEN Token = 0x23456789;
	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	Connection.DirectInit(Addr, Token, Token, false);
	CPacketChunkUnpacker Reader;
	SECURITY_TOKEN Security, Response;
	bool Sixup = false;
	unsigned char aWire[] = {0, 0, 1, 0, 2, 'a', 0, 0, 0, 0};
	WriteSecurityToken(aWire + 6, Token + 1);
	ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
	EXPECT_FALSE(Reader.AcceptPacket(Addr, Connection, 0, Security, Response));
	EXPECT_FALSE(Reader.HasPacket());

	WriteSecurityToken(aWire + 6, Token);
	ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
	ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 0, Security, Response));
	CNetChunk Chunk{};
	EXPECT_FALSE(Reader.UnpackNextChunk(&Chunk));
	EXPECT_FALSE(Reader.HasPacket());

	aWire[4] = 1;
	ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
	ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 0, Security, Response));
	ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
	EXPECT_EQ(Chunk.m_pData, aWire + 5);
	EXPECT_EQ(Chunk.m_DataSize, 1);
}

TEST(NetPacketRead, ConnectedCompressedBytesRemainOwnedAfterInputIsRecycled)
{
	InitNetBase();
	unsigned char aPayload[256]{};
	aPayload[7] = 23;
	CNetPacketConstruct Packet{};
	PackTestChunk(&Packet, 0, sizeof(aPayload), aPayload, false);
	unsigned char aWire[NET_MAX_PACKETSIZE];
	const int Size = CNetBase::PackPacket(aWire, sizeof(aWire), &Packet, NET_SECURITY_TOKEN_UNSUPPORTED);
	ASSERT_GT(Size, 0);
	ASSERT_NE((aWire[0] >> 2) & NET_PACKETFLAG_COMPRESSION, 0);

	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	CPacketChunkUnpacker Reader;
	SECURITY_TOKEN Security, Response;
	bool Sixup = false;
	ASSERT_TRUE(Reader.ReadPacket(aWire, Size, Sixup, &Security, &Response));
	mem_zero(aWire, sizeof(aWire));
	ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 2, Security, Response));
	CNetChunk Chunk{};
	ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
	ASSERT_EQ(Chunk.m_DataSize, (int)sizeof(aPayload));
	EXPECT_EQ(mem_comp(Chunk.m_pData, aPayload, sizeof(aPayload)), 0);
}

TEST(NetPacketRead, ConnectionlessPayloadRetainsTranslationStorageAndExtraData)
{
	CPacketChunkUnpacker Reader;
	SECURITY_TOKEN Security, Response;
	bool Sixup = false;
	unsigned char aWire[] = {'x', 'e', '1', '2', '3', '4', 'o', 'k'};
	const auto Extended = Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response);
	ASSERT_TRUE(Extended);
	mem_zero(aWire, sizeof(aWire));
	EXPECT_EQ(Extended->m_Flags, NET_PACKETFLAG_CONNLESS | NET_PACKETFLAG_EXTENDED);
	EXPECT_EQ(mem_comp(Extended->m_pExtraData, "1234", 4), 0);
	ASSERT_EQ(Extended->m_Data.size(), 2u);
	EXPECT_EQ(mem_comp(Extended->m_Data.data(), "ok", 2), 0);

	unsigned char aSeven[] = {(NET_PACKETFLAG_CONNLESS << 2) | 1, 0, 0, 0, 1, 0, 0, 0, 2, 'A'};
	const auto Seven = Reader.ReadPacket(aSeven, sizeof(aSeven), Sixup, &Security, &Response);
	ASSERT_TRUE(Seven);
	ASSERT_TRUE(Sixup);
	EXPECT_EQ(Security, 1);
	EXPECT_EQ(Response, 2);
	mem_zero(aSeven, sizeof(aSeven));
	ASSERT_EQ(Seven->m_Data.size(), 1u);
	EXPECT_EQ(Seven->m_Data.front(), 'A');
	EXPECT_FALSE(Reader.HasPacket());
}

TEST(NetPacketWrite, ReencodingDoesNotAppendAnotherTokenOrConvertFlagsTwice)
{
	InitNetBase();
	for(bool Sixup : {false, true})
	{
		const unsigned char aPayload[128] = {};
		CNetPacketConstruct Packet{};
		Packet.m_Ack = 12;
		Packet.m_Flags = NET_PACKETFLAG_RESEND;
		PackTestChunk(&Packet, 0, sizeof(aPayload), aPayload, Sixup);
		const auto Original = Packet;
		unsigned char aFirst[NET_MAX_PACKETSIZE];
		unsigned char aSecond[NET_MAX_PACKETSIZE];
		constexpr SECURITY_TOKEN Token = 0x12345678;
		const int Size = CNetBase::PackPacket(aFirst, sizeof(aFirst), &Packet, Token, Sixup);
		ASSERT_GT(Size, 0);
		ASSERT_EQ(Packet.m_DataSize, Original.m_DataSize);
		ASSERT_EQ(Packet.m_Flags, Original.m_Flags);
		EXPECT_EQ(mem_comp(Packet.m_aChunkData, Original.m_aChunkData, Original.m_DataSize), 0);
		ASSERT_EQ(CNetBase::PackPacket(aSecond, sizeof(aSecond), &Packet, Token, Sixup), Size);
		EXPECT_EQ(mem_comp(aFirst, aSecond, Size), 0);
	}
}

TEST(NetPacketWrite, LegacyTokenMustFitAndHeaderOnlyResendCanUseAnExactBuffer)
{
	CNetPacketConstruct Packet{};
	Packet.m_Flags = NET_PACKETFLAG_RESEND;
	unsigned char aWire[NET_MAX_PACKETSIZE];
	EXPECT_EQ(CNetBase::PackPacket(aWire, NET_PACKETHEADERSIZE, &Packet, NET_SECURITY_TOKEN_UNSUPPORTED), NET_PACKETHEADERSIZE);
	Packet.m_Flags = NET_PACKETFLAG_CONTROL;
	Packet.m_DataSize = sizeof(Packet.m_aChunkData);
	EXPECT_EQ(CNetBase::PackPacket(aWire, sizeof(aWire), &Packet, 12345), -1);
	Packet.m_DataSize -= sizeof(SECURITY_TOKEN);
	ASSERT_EQ(CNetBase::PackPacket(aWire, sizeof(aWire), &Packet, 12345), NET_MAX_PACKETSIZE);
	EXPECT_EQ(ToSecurityToken(aWire + NET_MAX_PACKETSIZE - sizeof(SECURITY_TOKEN)), 12345);
}

TEST(CNetResendQueue, PartialAcknowledgementsPreserveCountAndBytesAcrossSequenceWrap)
{
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> Empty;
	Connection.ResumeConnection(&Addr, NET_MAX_SEQUENCE - 2, 0, NET_SECURITY_TOKEN_UNSUPPORTED, &Empty, false);
	CNetPacketConstruct Ack{};
	Ack.m_Flags = NET_PACKETFLAG_CONTROL;
	Ack.m_DataSize = 1;
	Ack.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;
	Ack.m_Ack = NET_MAX_SEQUENCE - 2;
	ASSERT_EQ(Connection.Feed(&Ack, &Addr), 1);
	ASSERT_EQ(Connection.PendingResendCount(), 0);

	for(int i = 1; i <= 3; ++i)
	{
		unsigned char Payload = i;
		ASSERT_EQ(Connection.QueueChunk(NET_CHUNKFLAG_VITAL, 1, &Payload), 0);
		ASSERT_EQ(Connection.QueueChunk(0, 1, &Payload), 0);
		EXPECT_EQ(Connection.PendingResendCount(), i);
	}
	EXPECT_EQ(Connection.SeqSequence(), 1);
	for(int i = 1; i <= 3; ++i)
	{
		const auto *pFirst = Connection.ResendBuffer()->First();
		ASSERT_NE(pFirst, nullptr);
		EXPECT_EQ(pFirst->m_pData[0], i);
		Ack.m_Ack = (NET_MAX_SEQUENCE - 2 + i) % NET_MAX_SEQUENCE;
		ASSERT_EQ(Connection.Feed(&Ack, &Addr), 1);
		EXPECT_EQ(Connection.PendingResendCount(), 3 - i);
		const int Sample = Connection.LastRttMs();
		ASSERT_EQ(Connection.Feed(&Ack, &Addr), 1);
		EXPECT_EQ(Connection.PendingResendCount(), 3 - i);
		EXPECT_EQ(Connection.LastRttMs(), Sample);
	}
}

TEST(CNetResendQueue, ResumedConnectionOwnsTheTransferredReliableChunks)
{
	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Old;
	Old.Init(nullptr, false);
	Old.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	for(unsigned char Byte = 1; Byte <= 8; ++Byte)
		ASSERT_EQ(Old.QueueChunk(NET_CHUNKFLAG_VITAL, 1, &Byte), 0);

	CNetConnection Current;
	Current.Init(nullptr, false);
	Current.ResumeConnection(&Addr, Old.SeqSequence(), Old.AckSequence(), Old.SecurityToken(), Old.ResendBuffer(), false);
	EXPECT_EQ(Old.PendingResendCount(), 0);
	EXPECT_EQ(Current.PendingResendCount(), 8);
	Old.Reset();
	Old.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	for(unsigned char Byte = 64; Byte < 72; ++Byte)
		ASSERT_EQ(Old.QueueChunk(NET_CHUNKFLAG_VITAL, 1, &Byte), 0);

	int Next = 1;
	auto *pQueue = Current.ResendBuffer();
	for(auto *pItem = pQueue->First(); pItem; pItem = pQueue->Next(pItem))
	{
		EXPECT_EQ(pItem->m_Sequence, Next);
		ASSERT_EQ(pItem->m_DataSize, 1);
		EXPECT_EQ(pItem->m_pData[0], Next);
		++Next;
	}
	EXPECT_EQ(Next, 9);
	Current.Drop("test");
	EXPECT_EQ(Current.PendingResendCount(), 0);
	EXPECT_EQ(Old.PendingResendCount(), 8);
}

TEST(NetInputSubmission, FirstLocalRefusalReusesTheWholeEncodedDatagramAndTheAcceptedTime)
{
	InitNetBase();
	for(const bool Sixup : {false, true})
	{
		auto Packet = BuildTestPacket(Sixup);
		ASSERT_EQ(Packet.m_NumChunks, 2);
		unsigned char aWire[NET_MAX_PACKETSIZE];
		const int Size = CNetBase::PackPacket(aWire, sizeof(aWire), &Packet, Sixup ? 0x1234567 : NET_SECURITY_TOKEN_UNSUPPORTED, Sixup);
		ASSERT_GT(Size, 0);
		const std::vector<unsigned char> vOriginal(aWire, aWire + Size);
		int Attempts = 0;
		int64_t Now = 1000;
		const auto Submit = [&](std::span<const unsigned char> Wire, bool *pTransient) {
			// 首个可靠分块、后续操作和包头在重试及副本间都必须保持原样。
			EXPECT_EQ(Wire.data(), &aWire[0]);
			EXPECT_EQ(Wire.size(), vOriginal.size());
			if(Wire.size() == vOriginal.size())
				EXPECT_EQ(mem_comp(Wire.data(), vOriginal.data(), Wire.size()), 0);
			Now += 100;
			if(++Attempts == 1)
			{
				EXPECT_NE(pTransient, nullptr);
				if(pTransient)
					*pTransient = true;
				return -1;
			}
			EXPECT_EQ(pTransient, nullptr);
			return Size;
		};
		int64_t SentAt = -1;
		CNetBase::SubmitDatagram({aWire, static_cast<size_t>(Size)}, 3, ENetSubmission::PLAYER_INPUT, &SentAt, Submit, [&] { return Now; });
		EXPECT_EQ(Attempts, 4);
		EXPECT_EQ(SentAt, 1100);
	}
}

TEST(NetInputSubmission, RetryIsBoundedAndOnlyForConfirmedTransientInputFailures)
{
	const unsigned char aData[] = {1, 2};
	for(const auto Policy : {ENetSubmission::STANDARD, ENetSubmission::PLAYER_INPUT})
	{
		for(const bool Transient : {false, true})
		{
			int Attempts = 0;
			const auto Reject = [&](std::span<const unsigned char>, bool *pTransient) {
				++Attempts;
				if(pTransient)
					*pTransient = Transient;
				return -1;
			};
			int64_t SentAt = 42;
			CNetBase::SubmitDatagram(aData, 3, Policy, &SentAt, Reject, [] { return 1000; });
			EXPECT_EQ(Attempts, Policy == ENetSubmission::PLAYER_INPUT && Transient ? 2 : 1);
			EXPECT_EQ(SentAt, -1);
		}
	}
}

TEST(NetInputSubmission, FailedCopyNeverReplaysTheFirstSuccessfulSubmission)
{
	const unsigned char aData[] = {1};
	int Attempts = 0;
	int64_t SentAt = -1;
	const auto Send = [&](std::span<const unsigned char>, bool *pTransient) {
		if(++Attempts == 1)
			return 1;
		EXPECT_EQ(pTransient, nullptr);
		return -1;
	};
	CNetBase::SubmitDatagram(aData, 3, ENetSubmission::PLAYER_INPUT, &SentAt, Send, [&] { return 1234 + Attempts; });
	EXPECT_EQ(Attempts, 2);
	EXPECT_EQ(SentAt, 1234);
}

TEST_F(CClientReceiveQueues, NativeSendClearsOldFailureHintsOnSuccessOrAnUnsupportedTarget)
{
	bool Transient = true;
	ASSERT_EQ(net_udp_send(m_Sender.get(), &m_Target, "a", 1, &Transient), 1);
	EXPECT_FALSE(Transient);
	NETADDR NoTarget{};
	Transient = true;
	EXPECT_EQ(net_udp_send(m_Sender.get(), &NoTarget, "b", 1, &Transient), -1);
	EXPECT_FALSE(Transient);
}

TEST_F(CClientReceiveQueues, OnlySubmittedDataGetsATimestampAcrossFlushesAndCopies)
{
	InitNetBase();
	CNetConnection Connection;
	Connection.Init(m_Sender.get(), false);
	Connection.DirectInit(m_Target, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	Connection.SetQmUpstreamCopies(3);
	int64_t SentAt = 123;
	EXPECT_EQ(Connection.Flush(&SentAt), 0);
	EXPECT_EQ(SentAt, -1);
	ASSERT_EQ(Connection.QueueChunk(0, 1, "q"), 0);
	const int64_t Before = time_get_impl();
	ASSERT_EQ(Connection.Flush(&SentAt), 1);
	EXPECT_GE(SentAt, Before);
	EXPECT_LE(SentAt, time_get_impl());
	for(int Copy = 0; Copy < 3; ++Copy)
	{
		ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
		NETADDR Peer{};
		unsigned char *pWire = nullptr;
		ASSERT_GT(net_udp_recv(m_Dummy.get(), &Peer, &pWire), 0);
	}
	EXPECT_EQ(Connection.Flush(&SentAt), 0);
	EXPECT_EQ(SentAt, -1);
}

TEST_F(CClientReceiveQueues, FailedUdpSubmissionNeverStampsAnInputAsSent)
{
	InitNetBase();
	NETADDR WrongFamily{};
	ASSERT_EQ(net_addr_from_str(&WrongFamily, "[::1]"), 0);
	WrongFamily.port = m_Target.port;
	CNetConnection Connection;
	Connection.Init(m_Sender.get(), false);
	Connection.DirectInit(WrongFamily, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	ASSERT_EQ(Connection.QueueChunk(0, 1, "q"), 0);
	int64_t SentAt = 123;
	// 保持连接层的已处理分块计数，只有实际成功提交才允许输入环记录网络样本。
	EXPECT_EQ(Connection.Flush(&SentAt), 1);
	EXPECT_EQ(SentAt, -1);
	EXPECT_FALSE(Connection.HasPendingPacketData());
}

TEST_F(CClientReceiveQueues, FailedReliableEnqueueDoesNotReserveSequenceOrForgetOldestBytes)
{
	InitNetBase();
	CNetConnection Connection;
	Connection.Init(m_Sender.get(), false);
	Connection.DirectInit(m_Target, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	int Count = 0;
	for(; Count < NET_MAX_SEQUENCE; ++Count)
	{
		const unsigned char Payload = static_cast<unsigned char>(Count);
		if(Connection.QueueChunk(NET_CHUNKFLAG_VITAL, 1, &Payload) < 0)
			break;
	}
	ASSERT_GT(Count, 2);
	ASSERT_LT(Count, NET_MAX_SEQUENCE);
	ASSERT_EQ(Connection.SeqSequence(), Count);
	EXPECT_EQ(Connection.PendingResendCount(), Count);
	ASSERT_NE(Connection.ResendBuffer()->First(), nullptr);
	EXPECT_EQ(Connection.ResendBuffer()->First()->m_pData[0], 0);
	CNetPacketConstruct Ack{};
	Ack.m_Flags = NET_PACKETFLAG_CONTROL;
	Ack.m_DataSize = 1;
	Ack.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;
	Ack.m_Ack = Count / 2;
	ASSERT_EQ(Connection.Feed(&Ack, &m_Target), 1);
	EXPECT_EQ(Connection.PendingResendCount(), Count - Ack.m_Ack);
	const unsigned char Next = 0xaa;
	ASSERT_EQ(Connection.QueueChunk(NET_CHUNKFLAG_VITAL, 1, &Next), 0);
	EXPECT_EQ(Connection.SeqSequence(), Count + 1);
	EXPECT_EQ(Connection.PendingResendCount(), Count + 1 - Ack.m_Ack);
	Ack.m_Ack = Count + 1;
	ASSERT_EQ(Connection.Feed(&Ack, &m_Target), 1);
	EXPECT_EQ(Connection.PendingResendCount(), 0);
}

TEST_F(CClientReceiveQueues, ControlOnlyHandshakeAndCloseRequireServiceEvenWithAnEmptyQueue)
{
	InitNetBase();
	using ETransition = CNetClient::ETransition;
	NETADDR Bind = m_Target;
	Bind.port = 0;
	CNetClient Client;
	EXPECT_EQ(Client.PendingTransition(true), ETransition::NONE);
	ASSERT_TRUE(Client.Open(Bind));
	Client.Connect(&m_Target, 1);
	ASSERT_EQ(Client.PendingTransition(true), ETransition::NONE);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	NETADDR Peer{};
	unsigned char *pConnect = nullptr;
	ASSERT_GT(net_udp_recv(m_Dummy.get(), &Peer, &pConnect), 0);

	CNetChunk Chunk{};
	SECURITY_TOKEN Token{};
	bool Drained = false;
	CNetBase::SendControlMsg(m_Dummy.get(), &Peer, 0, NET_CTRLMSG_CONNECTACCEPT, nullptr, 0, NET_SECURITY_TOKEN_UNSUPPORTED);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Client.Recv(&Chunk, &Token, false, &Drained), 0);
	ASSERT_TRUE(Drained);
	EXPECT_FALSE(Client.HasBufferedPacket());
	ASSERT_EQ(Client.State(), NETSTATE_ONLINE);
	EXPECT_EQ(Client.PendingTransition(true), ETransition::CONNECTED);
	// 握手变化未消费前可重复查询。资料发送后，已在线的连接不再触发空转。
	EXPECT_EQ(Client.PendingTransition(true), ETransition::CONNECTED);
	EXPECT_EQ(Client.PendingTransition(false), ETransition::NONE);

	CNetBase::SendControlMsg(m_Dummy.get(), &Peer, 0, NET_CTRLMSG_CLOSE, nullptr, 0, NET_SECURITY_TOKEN_UNSUPPORTED);
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Client.Recv(&Chunk, &Token, false, &Drained), 0);
	ASSERT_TRUE(Drained);
	EXPECT_EQ(Client.PendingTransition(false), ETransition::DISCONNECT);
	EXPECT_EQ(Client.PendingTransition(true), ETransition::DISCONNECT);
	Client.Update();
	EXPECT_EQ(Client.State(), NETSTATE_OFFLINE);
	EXPECT_EQ(Client.PendingTransition(false), ETransition::NONE);
	Client.Close();
	EXPECT_EQ(Client.PendingTransition(true), ETransition::NONE);
}

TEST_F(CClientReceiveQueues, ClientDrainsBorrowedChunksBeforeReadingAnotherDatagramOrClosing)
{
	InitNetBase();
	NETADDR Bind = m_Target;
	Bind.port = 0;
	CNetClient Client;
	ASSERT_TRUE(Client.Open(Bind));
	Client.Connect(&m_Target, 1);
	ASSERT_EQ(net_socket_read_wait(m_Dummy.get(), 1s), 1);
	NETADDR Peer{};
	unsigned char *pConnect = nullptr;
	ASSERT_GT(net_udp_recv(m_Dummy.get(), &Peer, &pConnect), 0);
	CNetBase::SendControlMsg(m_Dummy.get(), &Peer, 0, NET_CTRLMSG_CONNECTACCEPT, nullptr, 0, NET_SECURITY_TOKEN_UNSUPPORTED);
	const unsigned char aFirst[] = {0, 0, 2, 0, 1, 'a', 0, 1, 'b'};
	const unsigned char aSecond[] = {0, 0, 2, 0, 1, 'c', 0, 1, 'd'};
	ASSERT_EQ(net_udp_send(m_Dummy.get(), &Peer, aFirst, sizeof(aFirst)), (int)sizeof(aFirst));
	CNetChunk Chunk{};
	SECURITY_TOKEN Token{};
	bool Drained = true;
	int Received = 0;
	for(int Attempt = 0; Attempt < 2 && !Received; ++Attempt)
	{
		ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
		Received = Client.Recv(&Chunk, &Token, false, &Drained);
	}
	ASSERT_EQ(Received, 1);
	ASSERT_EQ(Client.State(), NETSTATE_ONLINE);
	const int64_t FirstRead = Client.ReceivedAt();
	ASSERT_GE(FirstRead, 0);
	EXPECT_LE(FirstRead, time_get_impl());
	ASSERT_TRUE(Client.HasBufferedPacket());
	EXPECT_FALSE(Drained);
	ASSERT_EQ(net_udp_send(m_Dummy.get(), &Peer, aSecond, sizeof(aSecond)), (int)sizeof(aSecond));
	ASSERT_EQ(net_socket_read_wait(Client.m_Socket, 1s), 1);
	ASSERT_EQ(Chunk.m_DataSize, 1);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "a", 1), 0);
	// 当前包已经取出，截止时间仅影响继续读取后面的数据报。
	ASSERT_EQ(Client.Recv(&Chunk, &Token, false, &Drained, 0), 1);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "b", 1), 0);
	EXPECT_EQ(Client.ReceivedAt(), FirstRead);
	EXPECT_FALSE(Client.HasBufferedPacket());
	ASSERT_EQ(Client.Recv(&Chunk, &Token, false, &Drained), 1);
	EXPECT_EQ(mem_comp(Chunk.m_pData, "c", 1), 0);
	EXPECT_GE(Client.ReceivedAt(), FirstRead);
	EXPECT_TRUE(Client.HasBufferedPacket());

	const int64_t Before = time_get_impl();
	CNetChunk Reply{};
	Reply.m_Flags = NETSENDFLAG_FLUSH;
	Reply.m_DataSize = 1;
	Reply.m_pData = "q";
	int64_t SentAt = -1;
	ASSERT_EQ(Client.Send(&Reply, &SentAt), 0);
	EXPECT_GE(SentAt, Before);
	EXPECT_LE(SentAt, time_get_impl());
	Client.Close();
	EXPECT_EQ(Client.ReceivedAt(), -1);
	EXPECT_LT(Client.Send(&Reply, &SentAt), 0);
	EXPECT_EQ(SentAt, -1);
	EXPECT_FALSE(Client.HasBufferedPacket());
	ASSERT_TRUE(Client.Open(Bind));
	EXPECT_EQ(Client.Recv(&Chunk, &Token, false, &Drained), 0);
	EXPECT_TRUE(Drained);
}
