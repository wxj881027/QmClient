/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "config.h"
#include "network.h"

#include <base/system.h>
#include <base/thread.h>
#include <base/types.h>

#include <engine/shared/protocol7.h>

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <new>
#include <type_traits>
#include <utility>

static constexpr int CNET_QOS_MAX_ATTEMPTS = 3;
#if defined(CONF_FAMILY_WINDOWS)
static constexpr int CNET_QOS_RETRY_DELAY_SECONDS = 2;
#endif
// 控制包、STUN 包或无效包不能在单次 Recv 调用里长期占用主线程。
// 达到上限后由下一帧继续读取，UDP socket 本身不会丢弃尚未读取的数据。
static constexpr int CNET_MAX_DATAGRAMS_PER_RECV = 64;

#if defined(CONF_FAMILY_WINDOWS)
class CNetClient::CQosWorker
{
	std::mutex m_Mutex;
	std::condition_variable m_Wakeup;
	void *m_pThread;
	bool m_Stop = false;
	uint64_t m_Request = 0;
	uint64_t m_Completed = 0;
	std::shared_ptr<NETSOCKET_INTERNAL> m_pRequestedSocket;
	NETADDR m_Peer = {};
	ENetQosStatus m_Result = ENetQosStatus::PENDING;

	static void ThreadMain(void *pUser)
	{
		static_cast<CQosWorker *>(pUser)->Run();
	}

	void Run()
	{
		std::shared_ptr<NETSOCKET_INTERNAL> pActiveSocket;
		std::unique_ptr<std::remove_pointer_t<NETQOS>, decltype(&net_qos_remove_socket)> pFlow(nullptr, net_qos_remove_socket);
		uint64_t Handled = 0;
		for(;;)
		{
			std::shared_ptr<NETSOCKET_INTERNAL> pSocket;
			NETADDR Peer;
			{
				std::unique_lock Lock(m_Mutex);
				m_Wakeup.wait(Lock, [&] { return m_Stop || m_Request != Handled; });
				if(m_Stop)
					return;
				Handled = m_Request;
				pSocket = std::move(m_pRequestedSocket);
				Peer = m_Peer;
			}
			pFlow.reset();
			pActiveSocket = std::move(pSocket);
			ENetQosStatus Status = ENetQosStatus::DISABLED;
			if(pActiveSocket)
			{
				try
				{
					pFlow.reset(net_qos_add_socket(pActiveSocket.get(), &Peer, &Status));
				}
				catch(...)
				{
					Status = ENetQosStatus::FAILED;
				}
				if(!pFlow)
					pActiveSocket.reset();
			}
			{
				const std::lock_guard Lock(m_Mutex);
				m_Result = Status;
				m_Completed = Handled;
			}
		}
	}

public:
	CQosWorker() :
		m_pThread(nullptr)
	{
		m_pThread = thread_try_init(ThreadMain, this, "net-qos");
	}

	~CQosWorker()
	{
		if(!m_pThread)
			return;
		{
			const std::lock_guard Lock(m_Mutex);
			m_Stop = true;
		}
		m_Wakeup.notify_one();
		thread_wait(m_pThread);
	}

	bool Started() const { return m_pThread != nullptr; }

	void Request(std::shared_ptr<NETSOCKET_INTERNAL> pSocket, NETADDR Peer = {})
	{
		std::shared_ptr<NETSOCKET_INTERNAL> pSuperseded;
		{
			const std::lock_guard Lock(m_Mutex);
			pSuperseded = std::exchange(m_pRequestedSocket, std::move(pSocket));
			m_Peer = Peer;
			++m_Request;
		}
		m_Wakeup.notify_one();
	}

	bool Poll(ENetQosStatus &Status)
	{
		const std::lock_guard Lock(m_Mutex);
		if(m_Completed != m_Request)
			return false;
		Status = m_Result;
		return true;
	}
};
#endif

CNetClient::CNetClient()
{
	m_Connection.Init(nullptr, false);
}

CNetClient::~CNetClient()
{
	Close();
}

bool CNetClient::Open(NETADDR BindAddr, bool LowLatency)
try
{
	std::unique_ptr<NETSOCKET_INTERNAL, decltype(&net_udp_close)> pNewSocket(net_udp_create(BindAddr), net_udp_close);
	std::shared_ptr<NETSOCKET_INTERNAL> pSocket(std::move(pNewSocket));
	if(!pSocket)
		return false;

	auto pStun = std::make_unique<CStun>(pSocket.get());

	Close();
	m_PacketChunkUnpacker.BeginPacket() = {};

	m_pSocketOwner = std::move(pSocket);
	m_Socket = m_pSocketOwner.get();
	m_RequestedPort = BindAddr.port;
	m_LowLatency = LowLatency;
	m_QosStatus = LowLatency ? ENetQosStatus::PENDING : ENetQosStatus::DISABLED;
	m_pStun = std::move(pStun);
	m_Connection.Init(m_Socket, false);
	m_TokenCache.Init(m_Socket);
	// 由持有套接字的主线程预投递一批接收。服务端和原生 WebSocket 不使用客户端的预读缓冲。
	net_udp_prime_receive(m_Socket);

	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}

bool CNetClient::Rebind(NETADDR BindAddr, bool LowLatency)
{
	if(!m_Socket || State() != NETSTATE_OFFLINE)
		return false;

	if(BindAddr.port != 0 && BindAddr.port == m_RequestedPort)
	{
#if defined(CONF_FAMILY_WINDOWS)
		// 离线时 ResetQos 已发出撤销请求。工作线程在移除 flow 并交还套接字之后
		// 才发布 DISABLED。若尚未完成，保留原端口，不阻塞主线程或强关共享句柄。
		ENetQosStatus Status;
		if(m_pQosWorker && (!m_pQosWorker->Poll(Status) || Status != ENetQosStatus::DISABLED))
			return false;
#endif
		// 同一固定端口无法在旧套接字存活时再次独占绑定。先准备同地址的临时套接字，
		// 再由 Open 正常撤销旧借用和预投递接收。即使端口被抢占也不会留下空连接。
		NETADDR Spare = BindAddr;
		Spare.port = 0;
		if(!Open(Spare, LowLatency))
			return false;
	}
	return Open(BindAddr, LowLatency);
}

void CNetClient::Close()
{
	m_PacketChunkUnpacker.Reset();
	if(!m_Socket)
	{
		return;
	}
	m_QosPeerValidated = false;
	ResetQos();
	// 上层仍可能查询状态或重复断开。先撤销借用、清空未发分块，再让最后一个持有者回收套接字。
	m_pStun.reset();
	m_TokenCache = {};
	m_Connection.Init(nullptr, false);
	m_Socket = nullptr;
	m_RequestedPort = 0;
	m_pSocketOwner.reset();
}

void CNetClient::Disconnect(const char *pReason)
{
	m_PacketChunkUnpacker.Reset();
	m_QosPeerValidated = false;
	ResetQos();
	m_Connection.Disconnect(pReason);
}

void CNetClient::Drop(const char *pReason)
{
	m_PacketChunkUnpacker.Reset();
	m_QosPeerValidated = false;
	ResetQos();
	m_Connection.Drop(pReason);
}

void CNetClient::ResetQos()
{
#if defined(CONF_FAMILY_WINDOWS)
	if(m_pQosWorker)
		m_pQosWorker->Request(nullptr);
	m_QosResultPending = false;
#endif
	m_QosAttempted = false;
	m_QosAttemptCount = 0;
	m_QosNextAttempt = 0;
	m_QosStatus = m_LowLatency ? ENetQosStatus::PENDING : ENetQosStatus::DISABLED;
}

const char *CNetClient::QosStatusName() const
{
	switch(m_QosStatus)
	{
	case ENetQosStatus::DISABLED: return "disabled";
	case ENetQosStatus::PENDING: return "pending";
	case ENetQosStatus::ACTIVE: return "active";
	case ENetQosStatus::UNAVAILABLE: return "unavailable";
	case ENetQosStatus::FAILED: return "failed";
	}
	dbg_assert_failed("invalid QoS status");
}

void CNetClient::SetLowLatency(bool LowLatency)
{
	if(m_LowLatency == LowLatency)
		return;
	m_LowLatency = LowLatency;
	ResetQos();
	if(m_LowLatency)
		TryConfigureQos();
}

void CNetClient::TryConfigureQos()
{
	if(!m_LowLatency || !m_QosPeerValidated || !m_Socket)
		return;
#if defined(CONF_FAMILY_WINDOWS)
	if(m_QosResultPending)
	{
		if(!m_pQosWorker->Poll(m_QosStatus))
			return;
		m_QosResultPending = false;
		if(m_QosStatus == ENetQosStatus::FAILED && m_QosAttemptCount < CNET_QOS_MAX_ATTEMPTS)
			m_QosNextAttempt = time_get() + (int64_t)CNET_QOS_RETRY_DELAY_SECONDS * time_freq();
		return;
	}
#endif
	if(m_QosAttempted && (m_QosNextAttempt == 0 || time_get() < m_QosNextAttempt))
		return;
	if(m_QosAttemptCount >= CNET_QOS_MAX_ATTEMPTS)
		return;
	const NETADDR *pPeerAddr = m_Connection.PeerAddress();
	if((pPeerAddr->type & (NETTYPE_IPV4 | NETTYPE_IPV6)) == 0)
		return;

	// qWAVE 由系统策略决定实际标记；Windows IPv4 仍保留原有低延迟 TOS，IPv6 回退为 Best Effort。
	m_QosAttempted = true;
	m_QosAttemptCount++;
	m_QosNextAttempt = 0;
#if defined(CONF_FAMILY_WINDOWS)
	if(!m_pQosWorker)
	{
		try
		{
			auto pWorker = std::make_unique<CQosWorker>();
			if(pWorker->Started())
				m_pQosWorker = std::move(pWorker);
		}
		catch(const std::bad_alloc &)
		{
		}
	}
	if(m_pQosWorker)
	{
		m_pQosWorker->Request(m_pSocketOwner, *pPeerAddr);
		m_QosResultPending = true;
		m_QosStatus = ENetQosStatus::PENDING;
	}
	else
	{
		m_QosStatus = ENetQosStatus::FAILED;
		if(m_QosAttemptCount < CNET_QOS_MAX_ATTEMPTS)
			m_QosNextAttempt = time_get() + (int64_t)CNET_QOS_RETRY_DELAY_SECONDS * time_freq();
	}
#else
	m_QosStatus = ENetQosStatus::UNAVAILABLE;
#endif
}

void CNetClient::Update()
{
	if(!m_Socket)
		return;

	m_Connection.Update();
	TryConfigureQos();
	if(m_Connection.State() == CNetConnection::EState::ERROR)
		Disconnect(m_Connection.ErrorString());
	if(m_pStun)
		m_pStun->Update();
	m_TokenCache.Update();
}

void CNetClient::Connect(const NETADDR *pAddr, int NumAddrs)
{
	if(!m_Socket)
		return;
	m_QosPeerValidated = false;
	ResetQos();
	m_Connection.Connect(pAddr, NumAddrs);
}

void CNetClient::Connect7(const NETADDR *pAddr, int NumAddrs)
{
	if(!m_Socket)
		return;
	m_QosPeerValidated = false;
	ResetQos();
	m_Connection.Connect7(pAddr, NumAddrs);
}

void CNetClient::ResetErrorString()
{
	m_Connection.ResetErrorString();
}

int CNetClient::Recv(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup, bool *pQueueDrained, int64_t Deadline)
{
	CReceiveTurn Turn;
	const auto Result = ReceiveChunk(pChunk, pResponseToken, Sixup, Turn, Deadline);
	if(pQueueDrained)
		*pQueueDrained = Result == EReceive::DRAINED;
	return Result == EReceive::CHUNK;
}

CNetClient::EReceive CNetClient::ReceiveChunk(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup, CReceiveTurn &Turn, int64_t Deadline)
{
	const int Skipped = std::exchange(Turn.m_Skipped, 0);
	if(!m_Socket)
		return EReceive::STOPPED;

	int NumDatagrams = Skipped;
	while(true)
	{
		// Unpack next chunk from stored packet if available
		if(m_PacketChunkUnpacker.UnpackNextChunk(pChunk))
		{
			if(m_Connection.State() != CNetConnection::EState::OFFLINE)
				return EReceive::CHUNK;
			m_PacketChunkUnpacker.Reset();
		}
		// 连续控制包或重复包不会交给外层计时。只在准备取下一报时看截止时间，
		// 不拆开已经取得的报文，也不能把本轮让出时间误报成队列已空。
		if(NumDatagrams >= CNET_MAX_DATAGRAMS_PER_RECV)
			return EReceive::STOPPED;
		if(NumDatagrams > Skipped && Deadline >= 0 && time_get_impl() >= Deadline)
		{
			// 让出时间不等于收空。恢复时不重置 64 报限制，也不保留已消费的报文内容。
			Turn.m_Skipped = NumDatagrams;
			return EReceive::YIELDED;
		}

		// 一个空包或超长包也消耗一份预算。遇到这些包时继续取后面的有效数据，不能将队列误报为空。
		NETADDR Addr;
		unsigned char *pData;
		int Bytes;
		const auto Result = net_udp_recv_one(m_Socket, Addr, pData, Bytes);
		if(Result == ENetUdpRead::DRAINED)
			return EReceive::DRAINED;
		if(Result == ENetUdpRead::FAILED)
			return EReceive::STOPPED;
		++NumDatagrams;
		if(Result != ENetUdpRead::PACKET)
			continue;

		// 此处只知道数据报离开接收队列的时间，不推测网卡或系统缓冲内的等待时间。
		const int64_t ReceivedAt = time_get_impl();
		if(m_pStun && m_pStun->OnPacket(Addr, pData, Bytes))
		{
			continue;
		}

		SECURITY_TOKEN Token;
		bool PacketSixup = Sixup;
		const auto Packet = m_PacketChunkUnpacker.ReadPacket(pData, Bytes, PacketSixup, &Token, pResponseToken);
		if(!Packet)
			continue;
		if(PacketSixup)
			Addr.type |= NETTYPE_TW7;

		if(Packet->m_Flags & NET_PACKETFLAG_CONNLESS)
		{
			Turn.m_ConnlessTiming = {ReceivedAt, PacketSixup ? m_TokenCache.DeferredSentAt(Addr, static_cast<TOKEN>(Token)) : -1};
			pChunk->m_Flags = NETSENDFLAG_CONNLESS;
			pChunk->m_ClientId = -1;
			pChunk->m_Address = Addr;
			pChunk->m_DataSize = static_cast<int>(Packet->m_Data.size());
			pChunk->m_pData = Packet->m_Data.data();
			if(Packet->m_Flags & NET_PACKETFLAG_EXTENDED)
			{
				pChunk->m_Flags |= NETSENDFLAG_EXTENDED;
				mem_copy(pChunk->m_aExtraData, Packet->m_pExtraData, sizeof(pChunk->m_aExtraData));
			}
			return EReceive::CHUNK;
		}

		if(PacketSixup &&
			(Packet->m_Flags & NET_PACKETFLAG_CONTROL) &&
			Packet->m_Data.size() >= 1 + sizeof(SECURITY_TOKEN) &&
			Packet->m_Data[0] == protocol7::NET_CTRLMSG_TOKEN)
		{
			m_TokenCache.AddToken(&Addr, *pResponseToken, static_cast<TOKEN>(Token));
		}
		if(m_Connection.State() != CNetConnection::EState::OFFLINE &&
			m_Connection.State() != CNetConnection::EState::ERROR &&
			m_PacketChunkUnpacker.AcceptPacket(Addr, m_Connection, 0, Token, *pResponseToken, ReceivedAt))
		{
			m_QosPeerValidated = true;
			// 首个有效响应确定服务器地址后再创建仅针对该目标的 QoS flow。
			TryConfigureQos();
		}
	}
}

int CNetClient::Send(CNetChunk *pChunk, int64_t *pSentAt, ENetSubmission Submission)
{
	if(pSentAt)
		*pSentAt = -1;
	if(!m_Socket)
		return -1;

	pChunk->AssertSizeSanity();

	if(pChunk->m_Flags & NETSENDFLAG_CONNLESS)
	{
		if(pChunk->m_Address.type & NETTYPE_TW7)
			m_TokenCache.SendPacketConnless(pChunk, pSentAt);
		else
			CNetBase::SendPacketConnless(m_Socket, &pChunk->m_Address, pChunk->m_pData, pChunk->m_DataSize,
				pChunk->m_Flags & NETSENDFLAG_EXTENDED, pChunk->m_aExtraData, pSentAt);
	}
	else
	{
		int Flags = 0;
		dbg_assert(pChunk->m_ClientId == 0, "erroneous client id");

		if(pChunk->m_Flags & NETSENDFLAG_VITAL)
			Flags = NET_CHUNKFLAG_VITAL;

		const int Result = m_Connection.QueueChunk(Flags, pChunk->m_DataSize, pChunk->m_pData);
		if(Result < 0)
			return Result;

		if(pChunk->m_Flags & NETSENDFLAG_FLUSH)
		{
			const int FlushResult = m_Connection.Flush(pSentAt, Submission);
			if(FlushResult < 0)
				return FlushResult;
		}
	}
	return 0;
}

int CNetClient::State() const
{
	if(m_Connection.State() == CNetConnection::EState::ONLINE)
		return NETSTATE_ONLINE;
	if(m_Connection.State() == CNetConnection::EState::OFFLINE)
		return NETSTATE_OFFLINE;
	return NETSTATE_CONNECTING;
}

int CNetClient::Flush()
{
	return m_Socket ? m_Connection.Flush() : -1;
}

bool CNetClient::GotProblems(int64_t MaxLatency) const
{
	return time_get() - m_Connection.LastRecvTime() > MaxLatency;
}

float CNetClient::PacketLoss() const
{
	return m_Connection.PacketLoss();
}

int CNetClient::PendingResendCount() const
{
	return m_Connection.PendingResendCount();
}

const char *CNetClient::ErrorString() const
{
	return m_Connection.ErrorString();
}

void CNetClient::FeedStunServer(NETADDR StunServer)
{
	if(m_pStun)
		m_pStun->FeedStunServer(StunServer);
}

void CNetClient::RefreshStun()
{
	if(m_pStun)
		m_pStun->Refresh();
}

CONNECTIVITY CNetClient::GetConnectivity(int NetType, NETADDR *pGlobalAddr)
{
	if(!m_pStun)
		return CONNECTIVITY::UNKNOWN;
	return m_pStun->GetConnectivity(NetType, pGlobalAddr);
}
