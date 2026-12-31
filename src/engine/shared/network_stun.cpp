#include "network.h"

#include <base/log.h>
#include <base/system.h>

#include <algorithm>

static int IndexFromNetType(int NetType)
{
	switch(NetType)
	{
	case NETTYPE_IPV6:
		return 0;
	case NETTYPE_IPV4:
		return 1;
	}
	return -1;
}

static const char *IndexToSystem(int Index)
{
	switch(Index)
	{
	case 0:
		return "stun/6";
	case 1:
		return "stun/4";
	}
	dbg_assert_failed("invalid index %d", Index);
}

static int RetryWaitSeconds(int NumUnsuccessfulTries)
{
	return (1 << std::clamp(NumUnsuccessfulTries, 0, 9));
}

// 连续发送失败达到该次数后停止该地址族的 STUN 尝试：发送层持续失败基本意味着
// 本机没有该地址族的路由（典型：无 IPv6 出口），指数退避重试只会长期刷日志。
// Refresh()/FeedStunServer() 重新武装时会清零计数。
static constexpr int STUN_SEND_FAILURES_BEFORE_GIVEUP = 3;

int64_t CStun::CDefaultOperations::Now()
{
	return time_get();
}

int64_t CStun::CDefaultOperations::Frequency()
{
	return time_freq();
}

void CStun::CDefaultOperations::RandomFill(void *pData, unsigned Size)
{
	secure_random_fill(pData, Size);
}

int CStun::CDefaultOperations::Send(NETSOCKET Socket, const NETADDR *pAddr, const void *pData, int Size)
{
	return net_udp_send(Socket, pAddr, pData, Size);
}

CStun::CStun(NETSOCKET Socket, IOperations *pOperations) :
	m_Socket(Socket),
	m_Operations(pOperations ? *pOperations : m_DefaultOperations)
{
}

void CStun::CProtocol::Refresh(int64_t Now)
{
	// 新请求真正发出之前，迟到的上轮回复不能取消这次刷新。继续保留已知地址。
	m_Transaction.reset();
	m_NextTry = Now;
	m_NumSendFailures = 0;
}

void CStun::FeedStunServer(NETADDR StunServer)
{
	const int Index = IndexFromNetType(StunServer.type);
	if(Index < 0)
		return;

	auto &Protocol = m_aProtocols[Index];
	if(Protocol.m_StunServer == StunServer)
		return;

	Protocol.m_StunServer = StunServer;
	Protocol.m_NumUnsuccessfulTries = 0;
	Protocol.Refresh(m_Operations.Now());
}

void CStun::Refresh()
{
	if(!m_aProtocols[0].m_StunServer && !m_aProtocols[1].m_StunServer)
		return;

	const int64_t Now = m_Operations.Now();
	for(auto &Protocol : m_aProtocols)
	{
		if(Protocol.m_StunServer)
			Protocol.Refresh(Now);
	}
}

void CStun::UpdatePending()
{
	// 同一轮两个地址族共享时刻，重试间隔和发送顺序仍然独立。
	const int64_t Now = m_Operations.Now();
	for(int Index : {0, 1})
	{
		const auto Deadline = m_aProtocols[Index].m_NextTry;
		if(Deadline >= 0 && Now >= Deadline)
			SendRequest(Index, Now);
	}
}

void CStun::SendRequest(int Index, int64_t Now)
{
	auto &Protocol = m_aProtocols[Index];
	Protocol.m_NextTry = Now + RetryWaitSeconds(Protocol.m_NumUnsuccessfulTries) * m_Operations.Frequency();
	++Protocol.m_NumUnsuccessfulTries;

	auto &Transaction = Protocol.m_Transaction.emplace();
	m_Operations.RandomFill(Transaction.m_aSecret, sizeof(Transaction.m_aSecret));
	unsigned char aBuf[32];
	const int Size = StunMessagePrepare(aBuf, sizeof(aBuf), Transaction);
	if(m_Operations.Send(m_Socket, &*Protocol.m_StunServer, aBuf, Size) != -1)
	{
		Protocol.m_NumSendFailures = 0;
		return;
	}

	Protocol.m_Transaction.reset();
	++Protocol.m_NumSendFailures;
	if(Protocol.m_NumSendFailures == 1)
		log_debug(IndexToSystem(Index), "couldn't send stun request");
	else if(Protocol.m_NumSendFailures >= STUN_SEND_FAILURES_BEFORE_GIVEUP)
	{
		log_debug(IndexToSystem(Index), "couldn't send stun request %d times in a row, giving up until refresh", Protocol.m_NumSendFailures);
		Protocol.m_NextTry = -1;
		Protocol.m_NumUnsuccessfulTries = std::max(Protocol.m_NumUnsuccessfulTries, 5);
	}
}

bool CStun::HandleResponse(const NETADDR &Addr, const unsigned char *pData, int DataSize)
{
	const int Index = IndexFromNetType(Addr.type);
	if(Index < 0 || DataSize < 0)
		return false;

	auto &Protocol = m_aProtocols[Index];
	if(!Protocol.m_Transaction || Protocol.m_StunServer != Addr)
		return false;
	bool Success;
	NETADDR StunAddr;
	if(StunMessageParse(pData, DataSize, &*Protocol.m_Transaction, &Success, &StunAddr))
		return false;

	Protocol.m_LastResponse = m_Operations.Now();
	if(!Success)
	{
		Protocol.m_Addr.reset();
		log_debug(IndexToSystem(Index), "got error response");
		return true;
	}

	Protocol.m_Transaction.reset();
	Protocol.m_NextTry = -1;
	Protocol.m_NumUnsuccessfulTries = -1;
	Protocol.m_Addr = StunAddr;

	char aStunAddr[NETADDR_MAXSTRSIZE];
	net_addr_str(&StunAddr, aStunAddr, sizeof(aStunAddr), true);
	log_debug(IndexToSystem(Index), "got address: %s", aStunAddr);
	return true;
}

CONNECTIVITY CStun::GetConnectivity(int NetType, NETADDR *pGlobalAddr)
{
	const int Index = IndexFromNetType(NetType);
	dbg_assert(Index != -1, "invalid nettype");
	const auto &Protocol = m_aProtocols[Index];
	if(!Protocol.m_StunServer)
		return CONNECTIVITY::UNKNOWN;

	if(Protocol.m_NumUnsuccessfulTries >= 5 &&
		(Protocol.m_LastResponse == -1 || m_Operations.Now() - Protocol.m_LastResponse >= 30 * m_Operations.Frequency()))
		return CONNECTIVITY::UNREACHABLE;
	if(Protocol.m_LastResponse == -1)
		return CONNECTIVITY::CHECKING;
	if(!Protocol.m_Addr)
		return CONNECTIVITY::REACHABLE;
	*pGlobalAddr = *Protocol.m_Addr;
	return CONNECTIVITY::ADDRESS_KNOWN;
}
