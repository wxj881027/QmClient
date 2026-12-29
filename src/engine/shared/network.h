/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_NETWORK_H
#define ENGINE_SHARED_NETWORK_H

#include "ringbuffer.h"
#include "stun.h"

#include <base/types.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class CHuffman;
class CNetBan;
class CPacker;

/*

CURRENT:
	packet header: 3 bytes
		unsigned char flags_ack; // 6bit flags, 2bit ack
			0.6:   ORNCaaAA
			0.6.5: ORNCT-AA
			0.7:   --NORCAA

		O = flag compression
		R = flag resend
		N = flag connless
		C = flag control
		T = flag token (0.6.5 only not supported by ddnet)
		- = unused, should be zero
		a = should be zero otherwise it messes up the ack number
		A = bit of ack number


		unsigned char ack; // 8 bit ack
		unsigned char num_chunks; // 8 bit chunks

		(unsigned char padding[3])	// 24 bit extra in case it's a connection less packet
									// this is to make sure that it's compatible with the
									// old protocol

	chunk header: 2-3 bytes
		unsigned char flags_size; // 2bit flags, 6 bit size
		unsigned char size_seq; // 4bit size, 4bit seq
		(unsigned char seq;) // 8bit seq, if vital flag is set
*/

enum
{
	NETSENDFLAG_VITAL = 1 << 0,
	NETSENDFLAG_CONNLESS = 1 << 1,
	NETSENDFLAG_FLUSH = 1 << 2,
	NETSENDFLAG_EXTENDED = 1 << 3,
};

// 仅决定本机提交策略，不占用协议标记。
enum class ENetSubmission
{
	STANDARD,
	PLAYER_INPUT,
};

enum
{
	NETSTATE_OFFLINE = 0,
	NETSTATE_CONNECTING,
	NETSTATE_ONLINE,
};

enum
{
	NET_MAX_PACKETSIZE = 1400,
	NET_MAX_CONNLESS_PAYLOAD = NET_MAX_PACKETSIZE - 6,
	/**
	 * The maximum size of a chunk within a connection-oriented packet.
	 *
	 * This is 1023 because the size is packed into 10 bits in the chunk header.
	 */
	NET_MAX_CHUNK_SIZE = 1023,
	NET_MAX_CHUNKHEADERSIZE = 3,
	NET_PACKETHEADERSIZE = 3,
	NET_CONNLESS_EXTRA_SIZE = 4,
	NET_MAX_CLIENTS = 128,
	NET_MAX_CONSOLE_CLIENTS = 4,
	NET_MAX_SEQUENCE = 1 << 10,
	NET_MAX_PACKET_CHUNKS = 0xFF,

	NET_PACKETFLAG_UNUSED = 1 << 0,
	NET_PACKETFLAG_TOKEN = 1 << 1,
	NET_PACKETFLAG_CONTROL = 1 << 2,
	NET_PACKETFLAG_CONNLESS = 1 << 3,
	NET_PACKETFLAG_RESEND = 1 << 4,
	NET_PACKETFLAG_COMPRESSION = 1 << 5,
	// NOT SENT VIA THE NETWORK DIRECTLY:
	NET_PACKETFLAG_EXTENDED = 1 << 6,

	NET_CHUNKFLAG_VITAL = 1,
	NET_CHUNKFLAG_RESEND = 2,

	NET_CTRLMSG_KEEPALIVE = 0,
	NET_CTRLMSG_CONNECT = 1,
	NET_CTRLMSG_CONNECTACCEPT = 2,
	NET_CTRLMSG_ACCEPT = 3,
	NET_CTRLMSG_CLOSE = 4,

	NET_CONN_BUFFERSIZE = 1024 * 32,

	// `sv_connlimit` 跟踪的地址，按最近最少使用策略淘汰。
	NET_CONNLIMIT_IPS = 256,
	NET_FAKE_MAX_DELAYED_PACKETS = 1024,
	NET_TOKENCACHE_ADDRESSEXPIRY = 64,
	NET_TOKENCACHE_PACKETEXPIRY = 5,
};

enum
{
	NET_TOKEN_MAX = 0xffffffff,
	NET_TOKEN_NONE = NET_TOKEN_MAX,
	NET_TOKEN_MASK = NET_TOKEN_MAX,

	NET_TOKENREQUEST_DATASIZE = 512,
};

typedef int SECURITY_TOKEN;
typedef unsigned int TOKEN;

SECURITY_TOKEN ToSecurityToken(const unsigned char *pData);
void WriteSecurityToken(unsigned char *pData, SECURITY_TOKEN Token);

extern const unsigned char SECURITY_TOKEN_MAGIC[4];

enum
{
	NET_SECURITY_TOKEN_UNKNOWN = -1,
	NET_SECURITY_TOKEN_UNSUPPORTED = 0,
};

typedef int (*NETFUNC_DELCLIENT)(int ClientId, const char *pReason, void *pUser);
typedef int (*NETFUNC_NEWCLIENT_CON)(int ClientId, void *pUser);
typedef int (*NETFUNC_NEWCLIENT)(int ClientId, void *pUser, bool Sixup);
typedef int (*NETFUNC_NEWCLIENT_NOAUTH)(int ClientId, void *pUser);
typedef int (*NETFUNC_CLIENTREJOIN)(int ClientId, void *pUser, bool Sixup, bool VanillaAuth);

struct CNetChunk
{
	// -1 means that it's a stateless packet
	// 0 on the client means the server
	int m_ClientId;
	NETADDR m_Address; // only used when client_id == -1
	int m_Flags;
	int m_DataSize;
	const void *m_pData;
	// only used if the flags contain NETSENDFLAG_EXTENDED and NETSENDFLAG_CONNLESS
	unsigned char m_aExtraData[NET_CONNLESS_EXTRA_SIZE];

	void AssertSizeSanity() const;
};

class CNetChunkHeader
{
public:
	int m_Flags;
	int m_Size;
	int m_Sequence;

	unsigned char *Pack(unsigned char *pData, int Split = 4) const;
	unsigned char *Unpack(unsigned char *pData, int Split = 4);
};

class CNetChunkResend
{
public:
	int m_Flags;
	int m_DataSize;
	unsigned char *m_pData;

	int m_Sequence;
	int64_t m_LastSendTime;
	int64_t m_FirstSendTime;
};

class CNetPacketConstruct
{
public:
	int m_Flags;
	int m_Ack;
	int m_NumChunks;
	int m_DataSize;
	unsigned char m_aChunkData[NET_MAX_PACKETSIZE - NET_PACKETHEADERSIZE];
	unsigned char m_aExtraData[NET_CONNLESS_EXTRA_SIZE];
};

enum class CONNECTIVITY
{
	UNKNOWN,
	CHECKING,
	UNREACHABLE,
	REACHABLE,
	ADDRESS_KNOWN,
};

class CStun
{
public:
	// 时钟须单调且Frequency为正；随机填充和发送沿用原生接口合同。
	class IOperations
	{
	public:
		virtual ~IOperations() = default;
		virtual int64_t Now() = 0;
		virtual int64_t Frequency() = 0;
		virtual void RandomFill(void *pData, unsigned Size) = 0;
		virtual int Send(NETSOCKET Socket, const NETADDR *pAddr, const void *pData, int Size) = 0;
	};

private:
	class CDefaultOperations final : public IOperations
	{
	public:
		int64_t Now() override;
		int64_t Frequency() override;
		void RandomFill(void *pData, unsigned Size) override;
		int Send(NETSOCKET Socket, const NETADDR *pAddr, const void *pData, int Size) override;
	};
	CDefaultOperations m_DefaultOperations;

	struct CProtocol
	{
		std::optional<NETADDR> m_StunServer;
		std::optional<NETADDR> m_Addr;
		std::optional<CStunData> m_Transaction;
		int64_t m_LastResponse = -1;
		int64_t m_NextTry = -1;
		int m_NumUnsuccessfulTries = -1;
		int m_NumSendFailures = 0;

		void Refresh(int64_t Now);
	};

	NETSOCKET m_Socket;
	IOperations &m_Operations;
	CProtocol m_aProtocols[2];

	void UpdatePending();
	void SendRequest(int Index, int64_t Now);
	bool HandleResponse(const NETADDR &Addr, const unsigned char *pData, int DataSize);

public:
	// 注入操作仅借用，须比本对象存活更久；默认操作由本对象拥有，不新增堆分配。
	CStun(NETSOCKET Socket, IOperations *pOperations = nullptr);
	CStun(const CStun &) = delete;
	CStun &operator=(const CStun &) = delete;
	void FeedStunServer(NETADDR StunServer);
	void Refresh();
	// 分身和服务器列表通常没有探测任务。正常游戏包也不必进入地址判定和解析。
	void Update()
	{
		if(m_aProtocols[0].m_NextTry >= 0 || m_aProtocols[1].m_NextTry >= 0)
			UpdatePending();
	}
	bool OnPacket(const NETADDR &Addr, const unsigned char *pData, int DataSize)
	{
		if(!m_aProtocols[0].m_Transaction && !m_aProtocols[1].m_Transaction)
			return false;
		return HandleResponse(Addr, pData, DataSize);
	}
	CONNECTIVITY GetConnectivity(int NetType, NETADDR *pGlobalAddr);
};

class CNetConnection
{
	// TODO: is this needed because this needs to be aware of
	// the ack sequencing number and is also responsible for updating
	// that. this should be fixed.
	friend class CPacketChunkUnpacker;

public:
	enum class EState
	{
		OFFLINE,
		WANT_TOKEN,
		CONNECT,
		PENDING,
		ONLINE,
		ERROR,
	};

	SECURITY_TOKEN m_SecurityToken;

private:
	unsigned short m_Sequence;
	unsigned short m_Ack;
	unsigned short m_PeerAck;
	EState m_State = EState::OFFLINE;
	int m_RemoteClosed;
	bool m_BlockCloseMsg;
	bool m_UnknownSeq;
	uint32_t m_ReceiveGeneration = 0;

	CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> m_Buffer;

	int64_t m_LastUpdateTime;
	int64_t m_LastRecvTime;
	int64_t m_LastSendTime;
	int64_t m_LastResendTime;
	bool m_ResendRequested;
	int m_LastRttMs = -1;

	char m_aErrorString[256];

	CNetPacketConstruct m_Construct;
	int m_QmUpstreamCopies = 1;

	NETADDR m_aConnectAddrs[16];
	int m_NumConnectAddrs;
	NETADDR m_PeerAddr;
	NETSOCKET m_Socket;
	NETSTATS m_Stats;
	uint64_t m_ReceivedVitalChunks = 0;
	uint64_t m_MissingVitalChunks = 0;
	int m_LastMissingVitalSequence = -1;

	std::array<char, NETADDR_MAXSTRSIZE> m_aPeerAddrStr;
	std::array<char, NETADDR_MAXSTRSIZE> m_aPeerAddrStrNoPort;
	// client 0.7
	static TOKEN GenerateToken7(const NETADDR *pPeerAddr);
	class CNetBase *m_pNetBase;
	bool IsSixup() const { return m_Sixup; }

	//
	bool IsPeerAddress(const NETADDR &Addr) const;
	void SetPeerAddr(const NETADDR *pAddr);
	void ClearPeerAddr();
	void ResetStats();
	void SetError(const char *pString);
	void AckChunks(int Ack);
	int FeedPayload(CNetPacketConstruct *pPacket, const unsigned char *pPayload, NETADDR *pAddr, SECURITY_TOKEN SecurityToken, SECURITY_TOKEN ResponseToken);

	int QueueChunkEx(int Flags, int DataSize, const void *pData, int Sequence);
	void SendConnect();
	void SendControl(int ControlMsg, const void *pExtra, int ExtraSize);
	void SendControlWithToken7(int ControlMsg, SECURITY_TOKEN ResponseToken);
	void ResendChunk(CNetChunkResend *pResend);
	void Resend();
	void AnswerResendRequest(int64_t Now);

public:
	bool m_TimeoutProtected;
	bool m_TimeoutSituation;

	void SetToken7(TOKEN Token);

	void Reset();
	void Init(NETSOCKET Socket, bool BlockCloseMsg);
	int Connect(const NETADDR *pAddr, int NumAddrs);
	int Connect7(const NETADDR *pAddr, int NumAddrs);
	void Disconnect(const char *pReason);
	void Drop(const char *pReason);
	void SetTimedOut(const char *pReason);

	int Update();
	int Flush(int64_t *pSentAt = nullptr, ENetSubmission Submission = ENetSubmission::STANDARD);
	bool HasPendingPacketData() const { return m_Construct.m_NumChunks > 0 || (m_Construct.m_Flags & NET_PACKETFLAG_RESEND) != 0; }

	int Feed(CNetPacketConstruct *pPacket, NETADDR *pAddr, SECURITY_TOKEN SecurityToken = NET_SECURITY_TOKEN_UNSUPPORTED, SECURITY_TOKEN ResponseToken = NET_SECURITY_TOKEN_UNSUPPORTED);
	int QueueChunk(int Flags, int DataSize, const void *pData);
	void SetQmUpstreamCopies(int Copies);

	const char *ErrorString();
	void SignalResend();
	EState State() const { return m_State; }
	const NETADDR *PeerAddress() const { return &m_PeerAddr; }
	const std::array<char, NETADDR_MAXSTRSIZE> &PeerAddressString(bool IncludePort) const
	{
		return IncludePort ? m_aPeerAddrStr : m_aPeerAddrStrNoPort;
	}
	void ConnectAddresses(const NETADDR **ppAddrs, int *pNumAddrs) const
	{
		*ppAddrs = m_aConnectAddrs;
		*pNumAddrs = m_NumConnectAddrs;
	}

	void ResetErrorString() { m_aErrorString[0] = 0; }
	const char *ErrorString() const { return m_aErrorString; }

	// Needed for GotProblems in NetClient
	int64_t LastRecvTime() const { return m_LastRecvTime; }
	int64_t ConnectTime() const { return m_LastUpdateTime; }
	int LastRttMs() const { return m_LastRttMs; }

	int AckSequence() const { return m_Ack; }
	int SeqSequence() const { return m_Sequence; }
	int SecurityToken() const { return m_SecurityToken; }
	float PacketLoss() const;
	int PendingResendCount() const;
	CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> *ResendBuffer() { return &m_Buffer; }
	const CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> *ResendBuffer() const { return &m_Buffer; }

	void ResumeConnection(const NETADDR *pAddr, int Sequence, int Ack, SECURITY_TOKEN SecurityToken, CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> *pResendBuffer, bool Sixup);
	bool UpdatePeerAddressForRebind(const NETADDR &Addr);

	// anti spoof
	void DirectInit(const NETADDR &Addr, SECURITY_TOKEN SecurityToken, SECURITY_TOKEN Token, bool Sixup);
	void SetUnknownSeq() { m_UnknownSeq = true; }
	void SetSequence(int Sequence) { m_Sequence = Sequence; }

	bool m_Sixup;
	SECURITY_TOKEN m_Token;
};

class CConsoleNetConnection
{
public:
	enum class EState
	{
		OFFLINE,
		ONLINE,
		ERROR,
	};

private:
	EState m_State;

	NETADDR m_PeerAddr;
	std::array<char, NETADDR_MAXSTRSIZE> m_aPeerAddrStr;
	NETSOCKET m_Socket;

	char m_aBuffer[NET_MAX_PACKETSIZE];
	int m_BufferOffset;

	char m_aErrorString[256];

	bool m_LineEndingDetected;
	char m_aLineEnding[3];

	void SetPeerAddr(const NETADDR *pAddr);
	void ClearPeerAddr();

public:
	int Init(NETSOCKET Socket, const NETADDR *pAddr);
	void Disconnect(const char *pReason);

	EState State() const { return m_State; }
	const NETADDR *PeerAddress() const { return &m_PeerAddr; }
	const std::array<char, NETADDR_MAXSTRSIZE> &PeerAddressString() const { return m_aPeerAddrStr; }
	const char *ErrorString() const { return m_aErrorString; }

	void Reset();
	int Update();
	int Send(const char *pLine);
	int Recv(char *pLine, int MaxLength);
};

/**
 * Accepts a non-control packet containing one or more chunks and unpacks each chunk individually.
 * 通过 FeedPacket 复制外部包，或用 BeginPacket 和 CommitPacket 直接填充。
 * 还有未读分块时必须继续调用 UnpackNextChunk，或先 Reset 再接收新包。
 * 最后一个分块返回时 HasPacket 已为 false，分块数据可借用到下一次填充。
 */
class CPacketChunkUnpacker
{
public:
	// 只借用未压缩的连接数据包，调用者在消费完所有分块之前不得再次从该套接字收包。
	// 需要改写的无连接包、控制包和解压后的数据都保存在本对象内。
	struct SReceived
	{
		int m_Flags;
		std::span<const unsigned char> m_Data;
		const unsigned char *m_pExtraData;
	};

	CPacketChunkUnpacker() = default;
	CPacketChunkUnpacker(const CPacketChunkUnpacker &) = delete;
	CPacketChunkUnpacker &operator=(const CPacketChunkUnpacker &) = delete;

	std::optional<SReceived> ReadPacket(unsigned char *pBuffer, int Size, bool &Sixup, SECURITY_TOKEN *pSecurityToken, SECURITY_TOKEN *pResponseToken);
	bool AcceptPacket(NETADDR &Addr, CNetConnection &Connection, int ClientId, SECURITY_TOKEN SecurityToken, SECURITY_TOKEN ResponseToken, int64_t ReceivedAt = -1);
	// 输入来自短期临时存储时直接填入自有空间。校验通过后才能发布分块。
	CNetPacketConstruct &BeginPacket();
	void CommitPacket(const NETADDR &Addr, CNetConnection *pConnection, int ClientId);
	void FeedPacket(const NETADDR &Addr, const CNetPacketConstruct &Packet, CNetConnection *pConnection, int ClientId);
	bool UnpackNextChunk(CNetChunk *pChunk);
	bool HasPacket() const { return m_Remaining > 0; }
	// 数据报出队时刻，同一包的分块即使分多帧交付也共用该值。
	int64_t ReceivedAt() const { return m_ReceivedAt; }
	void Reset();

private:
	int m_Remaining = 0;
	int64_t m_ReceivedAt = -1;
	uint32_t m_ReceiveGeneration = 0;
	int m_ClientId;
	NETADDR m_Addr;
	CNetConnection *m_pConnection = nullptr;
	unsigned char *m_pCursor = nullptr;
	const unsigned char *m_pEnd = nullptr;
	CNetPacketConstruct m_Data;
};

class CNetServer
{
	struct CSlot
	{
	public:
		CNetConnection m_Connection;
	};

	struct CSpamConn
	{
		NETADDR m_Addr;
		int64_t m_Time;
		int64_t m_LastSeen;
		int m_Conns;
	};

	NETADDR m_Address;
	NETSOCKET m_Socket;
	CNetBan *m_pNetBan;
	CSlot m_aSlots[NET_MAX_CLIENTS];
	int m_MaxClients = NET_MAX_CLIENTS;
	int m_MaxClientsPerIp;

	bool m_FlushBatch = false;
	bool m_aFlushPending[NET_MAX_CLIENTS] = {};

	NETFUNC_NEWCLIENT m_pfnNewClient;
	NETFUNC_NEWCLIENT_NOAUTH m_pfnNewClientNoAuth;
	NETFUNC_DELCLIENT m_pfnDelClient;
	NETFUNC_CLIENTREJOIN m_pfnClientRejoin;
	void *m_pUser;

	unsigned char m_aSecurityTokenSeed[16];

	// vanilla connect flood detection
	int64_t m_VConnFirst;
	int m_VConnNum;

	// 未认证来源的接收预算；每批接收包预算在 Recv 中重置，其余按秒重置。
	int m_NumRecvPackets = 0;
	int64_t m_BudgetStart = 0;
	int m_NumPreConnDecompress = 0;
	int m_NumBanReplies = 0;
	int m_NumVanConnReplies = 0;

	CSpamConn m_aSpamConns[NET_CONNLIMIT_IPS] = {};

	CPacketChunkUnpacker m_PacketChunkUnpacker;

	struct CFakeNetDelayedPacket
	{
		NETADDR m_Addr;
		int m_DataSize;
		int64_t m_DeliverTime;
		unsigned char m_aData[NET_MAX_PACKETSIZE];
	};

	std::vector<CFakeNetDelayedPacket> m_vFakeNetDelayedPackets;
	uint32_t m_FakeNetSeed = 1;
	uint64_t m_FakeNetDropped = 0;
	uint64_t m_FakeNetDelayed = 0;

	void OnTokenCtrlMsg(NETADDR &Addr, int ControlMsg, const CNetPacketConstruct &Packet, int Slot);
	int OnSixupCtrlMsg(NETADDR &Addr, CNetChunk *pChunk, int ControlMsg, const CNetPacketConstruct &Packet, SECURITY_TOKEN &ResponseToken, SECURITY_TOKEN Token, int Slot);
	void OnPreConnMsg(NETADDR &Addr, CNetPacketConstruct &Packet, int Slot);
	bool ClientExists(const NETADDR &Addr) { return GetClientSlot(Addr) != -1; }
	int GetClientSlot(const NETADDR &Addr);
	void SendControl(NETADDR &Addr, int ControlMsg, const void *pExtra, int ExtraSize, SECURITY_TOKEN SecurityToken);
	int SendLegacy(CNetChunk *pChunk);
	int SendClient(CNetChunk *pChunk);
	bool FakeNetEnabled() const;
	uint32_t FakeNetRandom();
	bool FakeNetChance(int Percent);
	int FakeNetDelayMs();
	bool FakeNetPopReadyPacket(NETADDR *pAddr, unsigned char *pData, int *pBytes);
	bool FakeNetQueuePacket(const NETADDR &Addr, const unsigned char *pData, int Bytes, int64_t DeliverTime);
	bool FakeNetFilterPacket(const NETADDR &Addr, const unsigned char *pData, int Bytes);

	int TryAcceptClient(NETADDR &Addr, SECURITY_TOKEN SecurityToken, int Slot, bool VanillaAuth = false, bool Sixup = false, SECURITY_TOKEN Token = 0);
	int NumClientsWithAddr(NETADDR Addr);
	bool HasTimedOutClientWithAddr(NETADDR Addr);
	bool Connlimit(NETADDR Addr);
	void SendMsgs(NETADDR &Addr, const CPacker **ppMsgs, int Num);

public:
	int SetCallbacks(NETFUNC_NEWCLIENT pfnNewClient, NETFUNC_DELCLIENT pfnDelClient, void *pUser);
	int SetCallbacks(NETFUNC_NEWCLIENT pfnNewClient, NETFUNC_NEWCLIENT_NOAUTH pfnNewClientNoAuth, NETFUNC_CLIENTREJOIN pfnClientRejoin, NETFUNC_DELCLIENT pfnDelClient, void *pUser);

	//
	bool Open(NETADDR BindAddr, CNetBan *pNetBan, int MaxClients, int MaxClientsPerIp);
	void Close();

	//
	int Recv(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken);
	int Send(CNetChunk *pChunk);
	void Update();
	void BeginFlushBatch() { m_FlushBatch = true; }
	void EndFlushBatch();

	//
	void Drop(int ClientId, const char *pReason);

	// status requests
	const NETADDR *ClientAddr(int ClientId) const { return m_aSlots[ClientId].m_Connection.PeerAddress(); }
	const std::array<char, NETADDR_MAXSTRSIZE> &ClientAddrString(int ClientId, bool IncludePort) const { return m_aSlots[ClientId].m_Connection.PeerAddressString(IncludePort); }
	bool HasSecurityToken(int ClientId) const { return m_aSlots[ClientId].m_Connection.SecurityToken() != NET_SECURITY_TOKEN_UNSUPPORTED; }
	NETADDR Address() const { return m_Address; }
	NETSOCKET Socket() const { return m_Socket; }
	CNetBan *NetBan() const { return m_pNetBan; }
	int NetType() const { return net_socket_type(m_Socket); }
	int MaxClients() const { return m_MaxClients; }
	int FakeNetQueueDepth() const { return (int)m_vFakeNetDelayedPackets.size(); }
	uint64_t FakeNetDroppedPackets() const { return m_FakeNetDropped; }
	uint64_t FakeNetDelayedPackets() const { return m_FakeNetDelayed; }

	void SendTokenSixup(NETADDR &Addr, SECURITY_TOKEN Token);

	//
	void SetMaxClientsPerIp(int Max);
	bool HasErrored(int ClientId);
	void ResumeOldConnection(int ClientId, int OrigId);
	void IgnoreTimeouts(int ClientId);

	void ResetErrorString(int ClientId);
	const char *ErrorString(int ClientId);

	// anti spoof
	SECURITY_TOKEN GetGlobalToken();
	SECURITY_TOKEN GetToken(const NETADDR &Addr);
	SECURITY_TOKEN GetVanillaToken(const NETADDR &Addr);
};

class CNetConsole
{
	struct CSlot
	{
		CConsoleNetConnection m_Connection;
	};

	NETSOCKET m_Socket;
	CNetBan *m_pNetBan;
	CSlot m_aSlots[NET_MAX_CONSOLE_CLIENTS];

	NETFUNC_NEWCLIENT_CON m_pfnNewClient;
	NETFUNC_DELCLIENT m_pfnDelClient;
	void *m_pUser;

public:
	void SetCallbacks(NETFUNC_NEWCLIENT_CON pfnNewClient, NETFUNC_DELCLIENT pfnDelClient, void *pUser);

	//
	bool Open(NETADDR BindAddr, CNetBan *pNetBan);
	void Close();

	//
	int Recv(char *pLine, int MaxLength, int *pClientId = nullptr);
	int Send(int ClientId, const char *pLine);
	void Update();

	//
	int AcceptClient(NETSOCKET Socket, const NETADDR *pAddr);
	void Drop(int ClientId, const char *pReason);

	// status requests
	const NETADDR *ClientAddr(int ClientId) const { return m_aSlots[ClientId].m_Connection.PeerAddress(); }
	const std::array<char, NETADDR_MAXSTRSIZE> &ClientAddrString(int ClientId) const { return m_aSlots[ClientId].m_Connection.PeerAddressString(); }
	CNetBan *NetBan() const { return m_pNetBan; }
};

class CNetTokenCache
{
public:
	// 缓存拥有待发数据。替代传输只在调用期间借用有效字节，时钟和 time_get 使用同一单位。
	class ITransport
	{
	public:
		virtual ~ITransport() = default;
		virtual int64_t Now() const = 0;
		virtual void Request(const NETADDR &Addr, TOKEN RequestToken) = 0;
		virtual void Send(const NETADDR &Addr, std::span<const unsigned char> Data, TOKEN Token, TOKEN ResponseToken) = 0;
	};

	CNetTokenCache() = default;
	explicit CNetTokenCache(ITransport &Transport) :
		m_pTransport(&Transport) {}

	void Init(NETSOCKET Socket);
	// 仅当查询内容已交给套接字时返回 true。单独发出令牌请求不算提交查询。
	bool SendPacketConnless(CNetChunk *pChunk, int64_t *pSentAt = nullptr);
	void AddToken(const NETADDR *pAddr, TOKEN Token, std::optional<TOKEN> Request = std::nullopt);
	TOKEN GetToken(const NETADDR *pAddr);
	int64_t DeferredSentAt(const NETADDR &Addr, TOKEN Echo) const;
	TOKEN GenerateToken();
	void Update();

private:
	static constexpr unsigned FAMILIES = NETTYPE_IPV4 | NETTYPE_IPV6;
	static constexpr size_t BROADCAST_BUCKET = 64;
	struct CConnlessPacketInfo
	{
		NETADDR m_Addr;
		int64_t m_Expiry;
		TOKEN m_Request;
		std::vector<unsigned char> m_vData;
		size_t m_Next = 0;
	};

	struct CPacketQueue
	{
		size_t m_First = 0;
		size_t m_Last = 0;
	};

	struct CAddressInfo
	{
		NETADDR m_Addr;
		TOKEN m_Token;
		TOKEN m_QueryEcho;
		int64_t m_Expiry;
		size_t m_Previous = 0;
		int64_t m_DeferredSentAt = -1;
	};

	// 两个队列各自按到期顺序追加。索引用下标加一表示，空值为零，不借用向量地址。
	void IndexToken(size_t Position);
	void IndexPacket(size_t Position);
	void DeliverPackets(CAddressInfo &Entry, std::optional<TOKEN> Request, int64_t CurrentTime);
	void ReclaimPackets(int64_t CurrentTime);
	int64_t Now() const { return m_pTransport ? m_pTransport->Now() : time_get(); }
	bool Send(NETADDR &Addr, std::span<const unsigned char> Data, TOKEN Token, int64_t *pSentAt, TOKEN *pEcho = nullptr);
	ITransport *m_pTransport = nullptr;
	NETSOCKET m_Socket = nullptr;
	std::array<size_t, 128> m_aTokenHeads{};
	size_t m_FirstToken = 0;
	std::vector<CAddressInfo> m_vTokens;
	// 单播按请求编号分桶，广播单独保留原有的按端口和地址族匹配规则。
	std::array<CPacketQueue, BROADCAST_BUCKET + 1> m_aPacketQueues{};
	size_t m_FirstPacket = 0;
	size_t m_LivePackets = 0;
	std::vector<CConnlessPacketInfo> m_vPackets;
};

// 无连接查询只在对应报文的接收轮次内传递计时，不保留发送者或列表条目的指针。
struct SNetConnlessTiming
{
	int64_t m_ReceivedAt = -1;
	int64_t m_DeferredSentAt = -1;

	int LatencyMs(int64_t RequestedAt) const;
};

// client side
class CNetClient
{
	CNetConnection m_Connection;
	CPacketChunkUnpacker m_PacketChunkUnpacker;
	CNetTokenCache m_TokenCache;

	std::unique_ptr<CStun> m_pStun;
	std::shared_ptr<NETSOCKET_INTERNAL> m_pSocketOwner;
	unsigned short m_RequestedPort = 0;
#if defined(CONF_FAMILY_WINDOWS)
	class CQosWorker;
	std::unique_ptr<CQosWorker> m_pQosWorker;
	bool m_QosResultPending = false;
#endif
	bool m_LowLatency = false;
	bool m_QosAttempted = false;
	int m_QosAttemptCount = 0;
	int64_t m_QosNextAttempt = 0;
	bool m_QosPeerValidated = false;
	ENetQosStatus m_QosStatus = ENetQosStatus::DISABLED;

	void ResetQos();
	void TryConfigureQos();

	// 连接持有静态环形缓冲和内部借用，不能跨实例移动。
	CNetClient &operator=(CNetClient &&) = delete;

public:
	CNetClient();
	~CNetClient();

	NETSOCKET m_Socket = nullptr;
	// openness
	bool Open(NETADDR BindAddr, bool LowLatency = false);
	// 重建离线套接字。返回 false 时原有套接字或预先准备的备用套接字仍可用。
	bool Rebind(NETADDR BindAddr, bool LowLatency = false);
	void Close();
	void SetLowLatency(bool LowLatency);
	ENetQosStatus QosStatus() const { return m_QosStatus; }
	const char *QosStatusName() const;

	// connection state
	void Disconnect(const char *pReason);
	void Drop(const char *pReason);
	void Connect(const NETADDR *pAddr, int NumAddrs);
	void Connect7(const NETADDR *pAddr, int NumAddrs);

	// communication
	bool HasBufferedPacket() const { return m_PacketChunkUnpacker.HasPacket(); }
	int64_t ReceivedAt() const { return m_PacketChunkUnpacker.ReceivedAt(); }
	// 每个连接在一次轮转内独占一份进度。只保存连续跳过的报文数，不借用报文或套接字。
	class CReceiveTurn
	{
		friend class CNetClient;
		int m_Skipped = 0;
		SNetConnlessTiming m_ConnlessTiming;

	public:
		// 仅本次返回无连接 CHUNK 时可用。后续收包不会影响调用者已取走的值。
		SNetConnlessTiming ConnlessTiming() const { return m_ConnlessTiming; }
	};

	enum class EReceive
	{
		CHUNK,
		DRAINED,
		YIELDED, // 时间片用完，其他连接处理后仍可继续
		STOPPED, // 未打开、读取失败或本轮已到连续报文上限
	};

	// 首个数据报和已取出的分块总能继续处理。仅连续跳过内部包时，按 time_get_impl 的时间域限制本次读取。
	EReceive ReceiveChunk(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup, CReceiveTurn &Turn, int64_t Deadline);
	// 独立调用者只关心是否收到分块和底层队列是否确实收空。
	int Recv(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup, bool *pQueueDrained = nullptr, int64_t Deadline = -1);
	// 只有本次立即提交的业务数据报才返回发送时刻。等待令牌、未提交或全部提交失败时写入 -1。
	int Send(CNetChunk *pChunk, int64_t *pSentAt = nullptr, ENetSubmission Submission = ENetSubmission::STANDARD);
	void SetQmUpstreamCopies(int Copies) { m_Connection.SetQmUpstreamCopies(Copies); }

	// pumping
	void Update();
	int Flush();

	void ResetErrorString();

	// error and state
	int NetType() const { return m_Socket ? net_socket_type(m_Socket) : NETTYPE_INVALID; }
	bool SocketIsBroken() const { return m_Socket != nullptr && net_udp_is_broken(m_Socket); }
	int State() const;

	// 控制报文可以独立完成握手或关闭连接，此时队列里可能没有业务分块。
	// 保持 State() 原有的对外状态，单独告诉主循环下一轮是否已有工作可做。
	enum class ETransition
	{
		NONE,
		CONNECTED,
		DISCONNECT,
	};

	ETransition PendingTransition(bool AwaitingConnect) const
	{
		if(!m_Socket)
			return ETransition::NONE;
		if(m_Connection.State() == CNetConnection::EState::ERROR)
			return ETransition::DISCONNECT;
		if(AwaitingConnect && m_Connection.State() == CNetConnection::EState::ONLINE)
			return ETransition::CONNECTED;
		return ETransition::NONE;
	}

	const NETADDR *ServerAddress() const { return m_Connection.PeerAddress(); }
	void ConnectAddresses(const NETADDR **ppAddrs, int *pNumAddrs) const { m_Connection.ConnectAddresses(ppAddrs, pNumAddrs); }
	bool GotProblems(int64_t MaxLatency) const;
	float PacketLoss() const;
	int PendingResendCount() const;
	const char *ErrorString() const;

	// stun
	void FeedStunServer(NETADDR StunServer);
	void RefreshStun();
	CONNECTIVITY GetConnectivity(int NetType, NETADDR *pGlobalAddr);
};

// TODO: both, fix these. This feels like a junk class for stuff that doesn't fit anywhere
class CNetBase
{
	friend class CPacketChunkUnpacker;
	static int UnpackPayload(unsigned char *pBuffer, int Size, CNetPacketConstruct *pPacket, bool &Sixup, bool AllowDecompression, SECURITY_TOKEN *pSecurityToken, SECURITY_TOKEN *pResponseToken, bool *pDecompressed, unsigned char **ppBorrowed);
	static IOHANDLE ms_DataLogSent;
	static IOHANDLE ms_DataLogRecv;
	static CHuffman ms_Huffman;

public:
	static void OpenLog(IOHANDLE DataLogSent, IOHANDLE DataLogRecv);
	static void CloseLog();
	static void Init();
	static int Compress(const void *pData, int DataSize, void *pOutput, int OutputSize);
	static int Decompress(const void *pData, int DataSize, void *pOutput, int OutputSize);

	static bool IsValidConnectionOrientedPacket(const CNetPacketConstruct *pPacket);

	static void SendControlMsg(NETSOCKET Socket, NETADDR *pAddr, int Ack, int ControlMsg, const void *pExtra, int ExtraSize, SECURITY_TOKEN SecurityToken, bool Sixup = false);
	static void SendControlMsgWithToken7(NETSOCKET Socket, NETADDR *pAddr, TOKEN Token, int Ack, int ControlMsg, TOKEN MyToken, bool Extended);
	static bool SendPacketConnless(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, bool Extended, unsigned char aExtra[NET_CONNLESS_EXTRA_SIZE], int64_t *pSentAt = nullptr);
	static bool SendPacketConnlessWithToken7(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, SECURITY_TOKEN Token, SECURITY_TOKEN ResponseToken, int64_t *pSentAt = nullptr);
	static int PackPacket(unsigned char *pBuffer, int BufferSize, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup = false);
	static void SendPacket(NETSOCKET Socket, NETADDR *pAddr, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup = false, int NumCopies = 1, int64_t *pSentAt = nullptr, ENetSubmission Submission = ENetSubmission::STANDARD);

	// 所有报文在交给系统前取样，只有第一份成功提交后才发布时刻并返回 true。
	// 上行副本计数只包含已提交的报文。首份输入被系统暂时拒绝时，原地补交同一份
	// 已编码报文一次，不重新分配可靠序号、不拆开同包的其他消息，也不跨帧保存输入。
	template<typename TSend, typename TClock>
	static bool SubmitDatagram(std::span<const unsigned char> Data, int Copies, ENetSubmission Submission, int64_t *pSentAt, TSend &&Send, TClock &&Clock)
	{
		if(pSentAt)
			*pSentAt = -1;
		bool TransientFailure = false;
		int64_t Submitted = pSentAt ? Clock() : -1;
		if(Send(Data, Submission == ENetSubmission::PLAYER_INPUT ? &TransientFailure : nullptr) < 0)
		{
			if(!TransientFailure)
				return false;
			Submitted = pSentAt ? Clock() : -1;
			if(Send(Data, nullptr) < 0)
				return false;
		}
		if(pSentAt)
			*pSentAt = Submitted;
		const int Count = std::clamp(Copies, 1, 3);
		for(int Copy = 1; Copy < Count; ++Copy)
		{
			if(Send(Data, nullptr) < 0)
				break;
		}
		return true;
	}

	static std::optional<int> UnpackPacketFlags(unsigned char *pBuffer, int Size);
	static int UnpackPacket(unsigned char *pBuffer, int Size, CNetPacketConstruct *pPacket, bool &Sixup, bool AllowDecompression = true, SECURITY_TOKEN *pSecurityToken = nullptr, SECURITY_TOKEN *pResponseToken = nullptr, bool *pDecompressed = nullptr);

	// The backroom is ack-NET_MAX_SEQUENCE/2. Used for knowing if we acked a packet or not
	static bool IsSeqInBackroom(int Seq, int Ack);
};

#endif
