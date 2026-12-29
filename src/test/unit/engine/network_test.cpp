#include <engine/shared/network.h>

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <vector>

static int UnpackUncompressedPacket(int Size, CNetPacketConstruct *pPacket)
{
	unsigned char aBuffer[NET_MAX_PACKETSIZE] = {};
	aBuffer[0] = 0; // no flags, ack 0
	aBuffer[1] = 0; // ack 0
	aBuffer[2] = 1; // one chunk
	bool Sixup = false;
	return CNetBase::UnpackPacket(aBuffer, Size, pPacket, Sixup);
}

TEST(Network, UnpackMaximumUncompressedPacket)
{
	CNetPacketConstruct Packet;
	EXPECT_EQ(UnpackUncompressedPacket(NET_PACKETHEADERSIZE + (int)sizeof(Packet.m_aChunkData), &Packet), 0);
	EXPECT_EQ(Packet.m_DataSize, (int)sizeof(Packet.m_aChunkData));
	EXPECT_EQ(UnpackUncompressedPacket(NET_MAX_PACKETSIZE, &Packet), 0);
}

TEST(Network, UnpackOversizedUncompressedPacket)
{
	CNetPacketConstruct Packet;
	EXPECT_EQ(UnpackUncompressedPacket(NET_PACKETHEADERSIZE + (int)sizeof(Packet.m_aChunkData) + 1, &Packet), -1);
}

TEST(Network, UnpackLegacyKeepaliveClearsHeaderSecurityToken)
{
	CNetPacketConstruct Packet = {};
	Packet.m_Flags = NET_PACKETFLAG_CONTROL;
	Packet.m_DataSize = 1;
	Packet.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;
	unsigned char aBuffer[NET_MAX_PACKETSIZE];
	const int Size = CNetBase::PackPacket(aBuffer, sizeof(aBuffer), &Packet, NET_SECURITY_TOKEN_UNSUPPORTED);
	ASSERT_GT(Size, 0);

	CNetPacketConstruct Unpacked;
	bool Sixup = false;
	SECURITY_TOKEN SecurityToken = NET_SECURITY_TOKEN_UNSUPPORTED;
	ASSERT_EQ(CNetBase::UnpackPacket(aBuffer, Size, &Unpacked, Sixup, true, &SecurityToken), 0);
	EXPECT_EQ(SecurityToken, NET_SECURITY_TOKEN_UNKNOWN);
}

TEST(Network, FeedRejectsLegacyControlWithoutCommand)
{
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	NETADDR Addr = {};
	Addr.type = NETTYPE_IPV4;
	constexpr SECURITY_TOKEN Token = 0x12345678;
	Connection.DirectInit(Addr, Token, NET_SECURITY_TOKEN_UNKNOWN, false);

	CNetPacketConstruct Packet = {};
	Packet.m_Flags = NET_PACKETFLAG_CONTROL;
	Packet.m_DataSize = sizeof(Token);
	WriteSecurityToken(Packet.m_aChunkData, Token);
	EXPECT_EQ(Connection.Feed(&Packet, &Addr), 0);

	Packet.m_aChunkData[0] = NET_CTRLMSG_KEEPALIVE;
	Packet.m_DataSize = 1 + sizeof(Token);
	WriteSecurityToken(Packet.m_aChunkData + 1, Token);
	EXPECT_EQ(Connection.Feed(&Packet, &Addr), 1);
}

TEST(Network, UnpackChunks)
{
	constexpr int NumChunks = 3;
	const int aSizes[NumChunks] = {1, 100, 7};

	CNetPacketConstruct Packet = {};
	Packet.m_NumChunks = NumChunks;
	unsigned char *pData = Packet.m_aChunkData;
	for(int i = 0; i < NumChunks; i++)
	{
		CNetChunkHeader Header;
		Header.m_Flags = 0;
		Header.m_Size = aSizes[i];
		Header.m_Sequence = 0;
		pData = Header.Pack(pData);
		memset(pData, i, aSizes[i]);
		pData += aSizes[i];
	}
	Packet.m_DataSize = (int)(pData - Packet.m_aChunkData);

	CNetConnection Connection;
	Connection.m_Sixup = false;

	CPacketChunkUnpacker Unpacker;
	ASSERT_FALSE(Unpacker.HasPacket());
	Unpacker.FeedPacket(NETADDR{}, Packet, &Connection, 0);
	for(int i = 0; i < NumChunks; i++)
	{
		ASSERT_TRUE(Unpacker.HasPacket());
		CNetChunk Chunk;
		ASSERT_TRUE(Unpacker.UnpackNextChunk(&Chunk));
		EXPECT_EQ(Chunk.m_DataSize, aSizes[i]);
		for(int j = 0; j < Chunk.m_DataSize; j++)
			EXPECT_EQ(((const unsigned char *)Chunk.m_pData)[j], i);
	}
	CNetChunk Chunk;
	EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
	EXPECT_FALSE(Unpacker.HasPacket());
}

TEST(Network, UnpackChunksRejectsTruncatedHeadersAndPayloads)
{
	CNetConnection Connection;
	Connection.m_Sixup = false;

	const auto CheckInvalid = [&Connection](const unsigned char *pData, int DataSize, int NumChunks) {
		CNetPacketConstruct Packet = {};
		Packet.m_NumChunks = NumChunks;
		Packet.m_DataSize = DataSize;
		mem_copy(Packet.m_aChunkData, pData, DataSize);

		CPacketChunkUnpacker Unpacker;
		Unpacker.FeedPacket(NETADDR{}, Packet, &Connection, 0);
		CNetChunk Chunk;
		EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
		EXPECT_FALSE(Unpacker.UnpackNextChunk(&Chunk));
	};

	// A non-vital header needs two bytes.
	const unsigned char aTruncatedHeader[] = {0};
	CheckInvalid(aTruncatedHeader, sizeof(aTruncatedHeader), 1);

	// A vital header needs its third sequence byte as well.
	const unsigned char aTruncatedVitalHeader[] = {NET_CHUNKFLAG_VITAL << 6, 0};
	CheckInvalid(aTruncatedVitalHeader, sizeof(aTruncatedVitalHeader), 1);

	// The header is complete, but its payload extends past the packet.
	CNetChunkHeader Header;
	Header.m_Flags = 0;
	Header.m_Size = 4;
	Header.m_Sequence = 0;
	unsigned char aOversizedPayload[NET_MAX_CHUNKHEADERSIZE] = {};
	unsigned char *pEnd = Header.Pack(aOversizedPayload);
	CheckInvalid(aOversizedPayload, (int)(pEnd - aOversizedPayload), 1);
}

TEST(Network, ReusingTheConnectionSlotDropsUnreadChunksBeforeAcknowledgingThem)
{
	NETADDR Addr{};
	Addr.type = NETTYPE_IPV4;
	CNetConnection Connection;
	Connection.Init(nullptr, false);
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	CPacketChunkUnpacker Reader;
	unsigned char aWire[] = {0, 0, 2, 0, 1, 'a', NET_CHUNKFLAG_VITAL << 6, 1, 1, 'b'};
	bool Sixup = false;
	SECURITY_TOKEN Security, Response;
	ASSERT_TRUE(Reader.ReadPacket(aWire, sizeof(aWire), Sixup, &Security, &Response));
	ASSERT_TRUE(Reader.AcceptPacket(Addr, Connection, 3, Security, Response));
	CNetChunk Chunk{};
	ASSERT_TRUE(Reader.UnpackNextChunk(&Chunk));
	ASSERT_TRUE(Reader.HasPacket());
	Connection.Drop("reconnect");
	Connection.DirectInit(Addr, NET_SECURITY_TOKEN_UNSUPPORTED, NET_TOKEN_NONE, false);
	EXPECT_FALSE(Reader.UnpackNextChunk(&Chunk));
	EXPECT_FALSE(Reader.HasPacket());
	EXPECT_EQ(Connection.AckSequence(), 0);
}

namespace
{
	class CTokenTransport final : public CNetTokenCache::ITransport
	{
	public:
		struct SSent
		{
			NETADDR m_Addr;
			std::vector<unsigned char> m_vBytes;
			TOKEN m_Token;
			TOKEN m_Echo;
		};
		int64_t m_Now = 0;
		int64_t m_SubmitDuration = 0;
		std::vector<TOKEN> m_vRequests;
		std::vector<SSent> m_vSent;

		int64_t Now() const override { return m_Now; }
		void Request(const NETADDR &, TOKEN RequestToken) override { m_vRequests.push_back(RequestToken); }
		void Send(const NETADDR &Addr, std::span<const unsigned char> Data, TOKEN Token, TOKEN ResponseToken) override
		{
			m_Now += m_SubmitDuration;
			m_vSent.push_back({Addr, {Data.begin(), Data.end()}, Token, ResponseToken});
		}
	};
}

TEST(NetTokenCache, LookupKeepsTheFirstLiveReplyAcrossGrowthAndExpiration)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	std::array<NETADDR, 300> aServers{};
	for(size_t i = 0; i < aServers.size(); ++i)
	{
		auto &Addr = aServers[i];
		Addr.type = NETTYPE_IPV4 | NETTYPE_TW7;
		Addr.port = static_cast<unsigned short>(i + 1);
		Transport.m_Now = i;
		Cache.AddToken(&Addr, static_cast<TOKEN>(i + 1));
	}
	Transport.m_Now = aServers.size();
	Cache.AddToken(&aServers.front(), 999);
	Cache.AddToken(&aServers.back(), NET_TOKEN_NONE);

	constexpr auto Lifetime = time_freq() * NET_TOKENCACHE_ADDRESSEXPIRY;
	Transport.m_Now = Lifetime - 1;
	Cache.Update();
	for(size_t i = 0; i < aServers.size(); ++i)
		EXPECT_EQ(Cache.GetToken(&aServers[i]), i + 1);

	Transport.m_Now = Lifetime;
	Cache.Update();
	EXPECT_EQ(Cache.GetToken(&aServers.front()), 999u);
	EXPECT_EQ(Cache.GetToken(&aServers[1]), 2u);
	Transport.m_Now = Lifetime + 200;
	Cache.Update();
	EXPECT_EQ(Cache.GetToken(&aServers.front()), 999u);
	for(size_t i = 1; i < aServers.size(); ++i)
		EXPECT_EQ(Cache.GetToken(&aServers[i]), i <= 200 ? (TOKEN)NET_TOKEN_NONE : static_cast<TOKEN>(i + 1));

	Transport.m_Now = Lifetime + aServers.size();
	Cache.Update();
	EXPECT_EQ(Cache.GetToken(&aServers.front()), (TOKEN)NET_TOKEN_NONE);
	Cache.AddToken(&aServers.front(), 42);
	EXPECT_EQ(Cache.GetToken(&aServers.front()), 42u);
}

TEST(NetTokenCache, DualStackBroadcastOwnsItsBytesAndDeliversEachFamilyInRequestOrder)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	CNetChunk Packet{};
	Packet.m_Address.type = NETTYPE_IPV4 | NETTYPE_IPV6 | NETTYPE_LINK_BROADCAST | NETTYPE_TW7;
	Packet.m_Address.port = 1;
	unsigned char aBytes[] = {0, 0, 64};
	Packet.m_pData = aBytes;
	Packet.m_DataSize = sizeof(aBytes);
	for(unsigned char Id : {1, 2, 3})
	{
		aBytes[0] = Id;
		Cache.SendPacketConnless(&Packet);
	}
	aBytes[0] = 99;
	ASSERT_EQ(Transport.m_vRequests.size(), 3u);
	EXPECT_TRUE(Transport.m_vSent.empty());

	NETADDR Server{};
	Server.port = Packet.m_Address.port;
	Server.type = NETTYPE_IPV6 | NETTYPE_TW7;
	Server.ip[15] = 1;
	Cache.AddToken(&Server, 41);
	Cache.AddToken(&Server, 42);
	ASSERT_EQ(Transport.m_vSent.size(), 3u);
	Server.type = NETTYPE_IPV4 | NETTYPE_TW7;
	Cache.AddToken(&Server, 43);
	ASSERT_EQ(Transport.m_vSent.size(), 6u);
	for(size_t i = 0; i < Transport.m_vSent.size(); ++i)
	{
		const auto &Sent = Transport.m_vSent[i];
		const unsigned Family = i < 3 ? NETTYPE_IPV6 : NETTYPE_IPV4;
		EXPECT_EQ(Sent.m_Addr.type, Family | NETTYPE_LINK_BROADCAST | NETTYPE_TW7);
		EXPECT_EQ(Sent.m_Token, i < 3 ? 41u : 43u);
		ASSERT_EQ(Sent.m_vBytes.size(), sizeof(aBytes));
		EXPECT_EQ(Sent.m_vBytes[0], i % 3 + 1);
		EXPECT_EQ(Sent.m_vBytes[1], 0);
		EXPECT_EQ(Sent.m_vBytes[2], 64);
	}
}

TEST(NetTokenCache, PendingPacketExpiresIndependentlyFromCachedAddresses)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	CNetChunk Packet{};
	Packet.m_Address.type = NETTYPE_IPV4 | NETTYPE_LINK_BROADCAST | NETTYPE_TW7;
	Packet.m_Address.port = 9;
	unsigned char Byte = 17;
	Packet.m_pData = &Byte;
	Packet.m_DataSize = 1;
	Cache.SendPacketConnless(&Packet);
	Transport.m_Now = 1;
	Byte = 29;
	Cache.SendPacketConnless(&Packet);
	Transport.m_Now = time_freq() * NET_TOKENCACHE_PACKETEXPIRY;
	Cache.Update();

	NETADDR Server{};
	Server.type = NETTYPE_IPV4 | NETTYPE_TW7;
	Server.ip[0] = 127;
	Server.port = Packet.m_Address.port;
	Cache.AddToken(&Server, 81);
	ASSERT_EQ(Transport.m_vSent.size(), 1u);
	EXPECT_EQ(Transport.m_vSent.front().m_vBytes, (std::vector<unsigned char>{29}));
	Packet.m_Address = Server;
	Cache.SendPacketConnless(&Packet);
	ASSERT_EQ(Transport.m_vSent.size(), 2u);
	EXPECT_EQ(Transport.m_vSent.back().m_Addr, Server);
	EXPECT_EQ(Transport.m_vSent.back().m_Token, 81u);
	EXPECT_EQ(Transport.m_vRequests.size(), 2u);
}

TEST(NetTokenCache, FirstUnicastReplyDeliversOnlyItsMatchingQueryOnce)
{
	for(const unsigned Family : {NETTYPE_IPV4, NETTYPE_IPV6})
	{
		CTokenTransport Transport;
		CNetTokenCache Cache(Transport);
		CNetChunk Packet{};
		Packet.m_Address.type = Family | NETTYPE_TW7;
		Packet.m_Address.port = 8303;
		Packet.m_Address.ip[0] = 1;
		unsigned char aBytes[] = {11, 22, 33};
		Packet.m_pData = aBytes;
		Packet.m_DataSize = sizeof(aBytes);
		Cache.SendPacketConnless(&Packet);
		aBytes[0] = 44;
		ASSERT_EQ(Transport.m_vRequests.size(), 1u);
		const auto Request = Transport.m_vRequests.front();

		NETADDR Other = Packet.m_Address;
		++Other.port;
		Cache.AddToken(&Other, 51, Request);
		Other = Packet.m_Address;
		++Other.ip[0];
		Cache.AddToken(&Other, 51, Request);
		Other = Packet.m_Address;
		Other.type ^= NETTYPE_IPV4 | NETTYPE_IPV6;
		Cache.AddToken(&Other, 51, Request);
		Cache.AddToken(&Packet.m_Address, NET_TOKEN_NONE, Request);
		Cache.AddToken(&Packet.m_Address, 51, Request ^ 0x80000000u);
		EXPECT_TRUE(Transport.m_vSent.empty());

		Cache.AddToken(&Packet.m_Address, 51, Request);
		Cache.AddToken(&Packet.m_Address, 51, Request);
		ASSERT_EQ(Transport.m_vSent.size(), 1u);
		EXPECT_EQ(Transport.m_vSent.front().m_Addr, Packet.m_Address);
		EXPECT_EQ(Transport.m_vSent.front().m_Token, 51u);
		EXPECT_EQ(Transport.m_vSent.front().m_vBytes, (std::vector<unsigned char>{11, 22, 33}));

		Cache.SendPacketConnless(&Packet);
		ASSERT_EQ(Transport.m_vSent.size(), 2u);
		EXPECT_EQ(Transport.m_vSent.back().m_vBytes, (std::vector<unsigned char>{44, 22, 33}));
		EXPECT_EQ(Transport.m_vRequests.size(), 1u);
	}
}

TEST(NetTokenCache, InterleavedLanAndDirectRequestsRetainOriginalOrderAndRemainingFamily)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	NETADDR Lan{};
	Lan.type = NETTYPE_IPV4 | NETTYPE_IPV6 | NETTYPE_TW7 | NETTYPE_LINK_BROADCAST;
	Lan.port = 8303;
	NETADDR Peer{};
	Peer.type = NETTYPE_IPV4 | NETTYPE_TW7;
	Peer.ip[0] = 1;
	Peer.port = Lan.port;
	CNetChunk Packet{};
	unsigned char Byte = 0;
	Packet.m_pData = &Byte;
	Packet.m_DataSize = 1;
	for(const auto &Address : {Lan, Peer, Lan})
	{
		Packet.m_Address = Address;
		++Byte;
		Cache.SendPacketConnless(&Packet);
	}
	ASSERT_EQ(Transport.m_vRequests.size(), 3u);

	Cache.AddToken(&Peer, 61, Transport.m_vRequests[1]);
	Cache.AddToken(&Peer, 62, Transport.m_vRequests[1]);
	ASSERT_EQ(Transport.m_vSent.size(), 3u);
	EXPECT_EQ(Transport.m_vSent[1].m_Addr, Peer);
	for(size_t i = 0; i < 3; ++i)
		EXPECT_EQ(Transport.m_vSent[i].m_vBytes, (std::vector<unsigned char>{static_cast<unsigned char>(i + 1)}));

	Peer.type = NETTYPE_IPV6 | NETTYPE_TW7;
	Cache.AddToken(&Peer, 63);
	ASSERT_EQ(Transport.m_vSent.size(), 5u);
	EXPECT_EQ(Transport.m_vSent[3].m_vBytes, (std::vector<unsigned char>{1}));
	EXPECT_EQ(Transport.m_vSent[4].m_vBytes, (std::vector<unsigned char>{3}));
}

TEST(NetTokenCache, OutOfOrderRepliesKeepTheRightPayloadAfterGrowthAndCompaction)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	std::array<NETADDR, 301> aServers{};
	for(size_t i = 0; i < aServers.size(); ++i)
	{
		auto &Addr = aServers[i];
		Addr.type = NETTYPE_IPV4 | NETTYPE_TW7;
		Addr.port = 8303;
		Addr.ip[0] = static_cast<unsigned char>(i >> 8);
		Addr.ip[1] = static_cast<unsigned char>(i);
		CNetChunk Packet{};
		Packet.m_Address = Addr;
		Packet.m_pData = Addr.ip;
		Packet.m_DataSize = 2;
		Transport.m_Now = i;
		Cache.SendPacketConnless(&Packet);
	}
	ASSERT_EQ(Transport.m_vRequests.size(), aServers.size());
	for(size_t i = aServers.size() - 1; i > 1; --i)
	{
		Cache.AddToken(&aServers[i], 71, Transport.m_vRequests[i]);
		ASSERT_EQ(Transport.m_vSent.size(), aServers.size() - i);
		const auto &Sent = Transport.m_vSent.back();
		EXPECT_EQ(Sent.m_Addr, aServers[i]);
		EXPECT_EQ(Sent.m_vBytes, (std::vector<unsigned char>{aServers[i].ip[0], aServers[i].ip[1]}));
	}

	// 即使此次收包早于 Update，过期的首项也不能发送，后一个请求仍有效。
	Transport.m_Now = time_freq() * NET_TOKENCACHE_PACKETEXPIRY;
	Cache.AddToken(&aServers[0], 72, Transport.m_vRequests[0]);
	ASSERT_EQ(Transport.m_vSent.size(), aServers.size() - 2);
	Cache.Update();
	Cache.AddToken(&aServers[1], 73, Transport.m_vRequests[1]);
	ASSERT_EQ(Transport.m_vSent.size(), aServers.size() - 1);
	EXPECT_EQ(Transport.m_vSent.back().m_Addr, aServers[1]);
}

TEST(NetTokenCache, DeferredTimeFollowsTheMatchingQueryAndExpiresWithItsAddress)
{
	CTokenTransport Transport;
	CNetTokenCache Cache(Transport);
	CNetChunk Query{};
	Query.m_Address.type = NETTYPE_IPV4 | NETTYPE_TW7;
	Query.m_Address.port = 8303;
	Query.m_Address.ip[0] = 127;
	unsigned char Data = 10;
	Query.m_pData = &Data;
	Query.m_DataSize = 1;
	constexpr int64_t Ms = time_freq() / 1000;
	Transport.m_Now = 10 * Ms;
	int64_t SentAt = 123;
	EXPECT_FALSE(Cache.SendPacketConnless(&Query, &SentAt));
	EXPECT_EQ(SentAt, -1);
	ASSERT_EQ(Transport.m_vRequests.size(), 1u);

	Transport.m_Now = 37 * Ms;
	// 模拟系统调用耗时，测量起点仍是交给系统之前。
	Transport.m_SubmitDuration = 2 * Ms;
	Cache.AddToken(&Query.m_Address, 31, Transport.m_vRequests.front());
	ASSERT_EQ(Transport.m_vSent.size(), 1u);
	const TOKEN Echo = Transport.m_vSent.front().m_Echo;
	EXPECT_EQ(Cache.DeferredSentAt(Query.m_Address, Echo), 37 * Ms);
	EXPECT_EQ(Cache.DeferredSentAt(Query.m_Address, Echo ^ 1u), -1);
	NETADDR Other = Query.m_Address;
	++Other.port;
	EXPECT_EQ(Cache.DeferredSentAt(Other, Echo), -1);

	// 后续命中缓存的请求立即提交，不能覆盖仍在途的首个查询。
	EXPECT_TRUE(Cache.SendPacketConnless(&Query, &SentAt));
	EXPECT_EQ(SentAt, 39 * Ms);
	EXPECT_EQ(Transport.m_Now, 41 * Ms);
	ASSERT_EQ(Transport.m_vSent.size(), 2u);
	Cache.AddToken(&Query.m_Address, 32);
	EXPECT_EQ(Cache.DeferredSentAt(Query.m_Address, Echo), 37 * Ms);
	Transport.m_Now = 37 * Ms + NET_TOKENCACHE_ADDRESSEXPIRY * time_freq();
	Cache.Update();
	EXPECT_EQ(Cache.DeferredSentAt(Query.m_Address, Echo), -1);
	EXPECT_EQ(Cache.GetToken(&Query.m_Address), 32u);
}

TEST(NetReplyTiming, OnlyTheActualQueryRoundTripCountsAndInvalidIntervalsCannotWrap)
{
	constexpr int64_t Ms = time_freq() / 1000;
	const SNetConnlessTiming Direct{88 * Ms + Ms / 2};
	EXPECT_EQ(Direct.LatencyMs(66 * Ms), 22);
	const SNetConnlessTiming Deferred{88 * Ms + Ms / 2, 79 * Ms};
	EXPECT_EQ(Deferred.LatencyMs(66 * Ms), 9);
	EXPECT_EQ(Direct.LatencyMs(-1), -1);
	EXPECT_EQ(Direct.LatencyMs(89 * Ms), -1);
	EXPECT_EQ(SNetConnlessTiming{}.LatencyMs(0), -1);
	const SNetConnlessTiming Invalid{80 * Ms, 85 * Ms};
	EXPECT_EQ(Invalid.LatencyMs(60 * Ms), -1);
	const SNetConnlessTiming LongWait{std::numeric_limits<int64_t>::max()};
	EXPECT_EQ(LongWait.LatencyMs(0), std::numeric_limits<int>::max());
}
