#include <base/system.h>

#include <engine/shared/network.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

#include <chrono>
#include <iterator>
#include <memory>

namespace
{
	class NetClientAllocation : public ::testing::Test
	{
	protected:
		CNetClient m_Client{};
		NETADDR m_BindAddr{};

		static void SetUpTestSuite()
		{
			net_init();
		}

		void SetUp() override
		{
			m_BindAddr.type = NETTYPE_IPV4;
			m_BindAddr.ip[0] = 127;
			m_BindAddr.ip[3] = 1;
		}

		void TearDown() override
		{
			m_Client.Close();
		}

		void ExpectStunAllocationFailure()
		{
			bool Opened;
			bool AllocationFailed;
			{
				CPredictionAllocationFailure Failure;
				Opened = m_Client.Open(m_BindAddr);
				AllocationFailed = Failure.Triggered();
			}
			EXPECT_TRUE(AllocationFailed);
			EXPECT_FALSE(Opened);
		}
	};
}

TEST_F(NetClientAllocation, StunAllocationFailureLeavesClientClosedAndAllowsRetry)
{
	ExpectStunAllocationFailure();
	EXPECT_EQ(m_Client.m_Socket, nullptr);

	ASSERT_TRUE(m_Client.Open(m_BindAddr));
	EXPECT_NE(m_Client.m_Socket, nullptr);
}

TEST_F(NetClientAllocation, ReceiveDistinguishesClosedSocketFromIdleSocket)
{
	CNetChunk Chunk{};
	SECURITY_TOKEN ResponseToken{};
	bool QueueDrained = true;
	EXPECT_EQ(m_Client.Recv(&Chunk, &ResponseToken, false, &QueueDrained), 0);
	EXPECT_FALSE(QueueDrained);

	ASSERT_TRUE(m_Client.Open(m_BindAddr));
	EXPECT_EQ(m_Client.Recv(&Chunk, &ResponseToken, false, &QueueDrained), 0);
	EXPECT_TRUE(QueueDrained);
}

TEST_F(NetClientAllocation, StunAllocationFailurePreservesPreviouslyOpenedSocket)
{
	ASSERT_TRUE(m_Client.Open(m_BindAddr));
	const NETSOCKET PreviousSocket = m_Client.m_Socket;

	ExpectStunAllocationFailure();
	EXPECT_EQ(m_Client.m_Socket, PreviousSocket);
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(NetClientAllocation, ReceiveQueueAllocationFailurePreservesNativeDataAndAllowsPrimingRetry)
{
	ASSERT_TRUE(m_Client.Open(m_BindAddr));
	NETADDR Target = m_BindAddr;
	std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)> pReceiver(nullptr, net_udp_close);
	for(int Attempt = 0; Attempt < 25 && !pReceiver; ++Attempt)
	{
		Target.port = secure_rand_below(65535 - 1024) + 1024;
		pReceiver.reset(net_udp_create(Target));
	}
	ASSERT_NE(pReceiver, nullptr);
	ASSERT_EQ(net_udp_send(m_Client.m_Socket, &Target, "native", 6), 6);
	bool Primed;
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		Primed = net_udp_prime_receive(pReceiver.get());
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_FALSE(Primed);
	const NETSOCKET aSockets[] = {m_Client.m_Socket, pReceiver.get()};
	ASSERT_FALSE(net_udp_queues_empty(aSockets, std::size(aSockets), std::chrono::seconds(1)));
	NETADDR From{};
	unsigned char *pData = nullptr;
	ASSERT_EQ(net_udp_recv(pReceiver.get(), &From, &pData), 6);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(mem_comp(pData, "native", 6), 0);
	ASSERT_EQ(net_udp_send(m_Client.m_Socket, &Target, "posted", 6), 6);
	ASSERT_TRUE(net_udp_prime_receive(pReceiver.get()));
	ASSERT_FALSE(net_udp_queues_empty(aSockets, std::size(aSockets), std::chrono::seconds(1)));
	EXPECT_EQ(mem_comp(pData, "native", 6), 0);
	ASSERT_EQ(net_udp_recv(pReceiver.get(), &From, &pData), 6);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(mem_comp(pData, "posted", 6), 0);
}
#endif

TEST_F(NetClientAllocation, ConnlessQueueAllocationFailureSkipsTokenRequestAndAllowsRetry)
{
	ASSERT_TRUE(m_Client.Open(m_BindAddr));

	NETADDR Target = m_BindAddr;
	std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)> pReceiver(nullptr, net_udp_close);
	for(int Attempt = 0; Attempt < 25 && !pReceiver; ++Attempt)
	{
		Target.port = secure_rand_below(65535 - 1024) + 1024;
		pReceiver.reset(net_udp_create(Target));
	}
	ASSERT_NE(pReceiver, nullptr);

	const unsigned char aPayload[] = {'i', 'n', 'f', 'o'};
	CNetChunk Packet{};
	Packet.m_Address = Target;
	Packet.m_Address.type |= NETTYPE_TW7;
	Packet.m_Flags = NETSENDFLAG_CONNLESS;
	Packet.m_DataSize = sizeof(aPayload);
	Packet.m_pData = aPayload;

	// 有效载荷和排队记录中的任一分配失败都不能留下半份请求。
	for(size_t BeforeFailure : {0u, 1u})
	{
		bool AllocationFailed;
		{
			CPredictionAllocationFailure Failure(BeforeFailure);
			m_Client.Send(&Packet);
			AllocationFailed = Failure.Triggered();
		}
		ASSERT_TRUE(AllocationFailed);
		EXPECT_EQ(net_socket_read_wait(pReceiver.get(), std::chrono::nanoseconds::zero()), 0);
	}

	EXPECT_EQ(m_Client.Send(&Packet), 0);
	EXPECT_EQ(net_socket_read_wait(pReceiver.get(), std::chrono::seconds(1)), 1);
}

TEST_F(NetClientAllocation, TokenCacheAllocationFailureLeavesCacheReadyForRetry)
{
	CNetTokenCache Cache{};
	constexpr TOKEN Token = 1;

	bool AllocationFailed;
	{
		CPredictionAllocationFailure Failure;
		Cache.AddToken(&m_BindAddr, Token);
		AllocationFailed = Failure.Triggered();
	}
	ASSERT_TRUE(AllocationFailed);
	EXPECT_EQ(Cache.GetToken(&m_BindAddr), (TOKEN)NET_TOKEN_NONE);

	Cache.AddToken(&m_BindAddr, Token);
	EXPECT_EQ(Cache.GetToken(&m_BindAddr), Token);
}
