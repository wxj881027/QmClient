/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_NETWORK_H
#define ENGINE_SHARED_NETWORK_H

#include "ringbuffer.h"
#include "stun.h"

#include <base/types.h>

#include <array>
#include <memory>
#include <optional>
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

enum
{
	NETSTATE_OFFLINE = 0,
	NETSTATE_CONNECTING,
	NETSTATE_ONLINE,
};

enum class ENetTransport
{
	LEGACY,
	KCP,
};

struct SNetTransportStats
{
	int m_RttMs = -1;
	int m_LossPermille = 0;
	int m_ResendCount = 0;
	int m_JitterMs = 0;
	int m_SnapshotDelayMs = 0;
	int m_SendQueueDepth = 0;
	int m_RecvQueueDepth = 0;
	int m_BandwidthDown = 0;
	int m_BandwidthUp = 0;
	int m_SessionCount = 0;
	int64_t m_SessionId = 0;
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
	NET_KCP_HEADER_SIZE = 9,
	NET_KCP_MTU = NET_MAX_PACKETSIZE - NET_KCP_HEADER_SIZE,
	NET_KCP_SOFT_PENDING_SEGMENTS = 192,
	NET_KCP_MAX_PENDING_SEGMENTS = 384,

	NET_TOKENCACHE_ADDRESSEXPIRY = 64,
	NET_TOKENCACHE_PACKETEXPIRY = 5,
};

const char *NetTransportName(ENetTransport Transport);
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

struct IKCPCB;

class CNetKcpSession
{
	IKCPCB *m_pKcp = nullptr;
	NETSOCKET m_Socket = nullptr;
	NETADDR m_PeerAddr = {};
	uint32_t m_Conv = 0;
	int64_t m_LastInputTime = 0;
	int64_t m_LastOutputTime = 0;
	uint64_t m_BytesSent = 0;
	uint64_t m_BytesRecv = 0;
	uint64_t m_PacketsSent = 0;
	uint64_t m_PacketsRecv = 0;
	uint64_t m_FastRetransmits = 0;
	uint64_t m_TimeoutRetransmits = 0;
	int m_LastXmit = 0;
	int m_LastRttMs = -1;
	int m_LastJitterMs = 0;
	int m_LastWindow = 0;

	static int KcpOutput(const char *pData, int DataSize, IKCPCB *pKcp, void *pUser);
	void ApplyTuning();
	void UpdateStats();

public:
	CNetKcpSession() = default;
	~CNetKcpSession();
	CNetKcpSession(const CNetKcpSession &) = delete;
	CNetKcpSession &operator=(const CNetKcpSession &) = delete;
	CNetKcpSession(CNetKcpSession &&Other) noexcept;
	CNetKcpSession &operator=(CNetKcpSession &&Other) noexcept;

	bool Init(NETSOCKET Socket, const NETADDR &PeerAddr, uint32_t Conv);
	void Reset();
	bool IsActive() const { return m_pKcp != nullptr; }
	uint32_t Conv() const { return m_Conv; }
	const NETADDR *PeerAddress() const { return &m_PeerAddr; }
	void SetPeerAddress(const NETADDR &PeerAddr);
	bool IsPeerAddress(const NETADDR &Addr) const;
	bool IsPeerAddressNoPort(const NETADDR &Addr) const;

	static bool IsKcpPacket(const unsigned char *pData, int DataSize);
	static bool UnpackHeader(const unsigned char *pData, int DataSize, uint32_t *pConv, const unsigned char **ppPayload, int *pPayloadSize);
	static int PacketOutput(void *pUser, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup);

	bool Input(const NETADDR &Addr, const unsigned char *pData, int DataSize, bool AllowRebind);
	int Send(const void *pData, int DataSize);
	int SendPacket(CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup);
	int Recv(void *pData, int MaxSize);
	int PeekSize() const;
	void Update();
	void Flush();
	bool TimedOut(int TimeoutSeconds) const;
	int PendingSegments() const;
	SNetTransportStats Stats() const;
};

typedef int (*NETFUNC_PACKETOUTPUT)(void *pUser, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup);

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

	class CProtocol
	{
		int m_Index;
		NETSOCKET m_Socket;
		IOperations *m_pOperations;
		CStunData m_Stun;
		bool m_HaveStunServer = false;
		NETADDR m_StunServer;
		bool m_HaveAddr = false;
		NETADDR m_Addr;
		int64_t m_LastResponse = -1;
		int64_t m_NextTry = -1;
		int m_NumUnsuccessfulTries = -1;
		int m_NumSendFailures = 0;

	public:
		CProtocol(int Index, NETSOCKET Socket, IOperations *pOperations);
		void FeedStunServer(NETADDR StunServer);
		void Refresh();
		void Update();
		bool OnPacket(NETADDR Addr, unsigned char *pData, int DataSize);
		CONNECTIVITY GetConnectivity(NETADDR *pGlobalAddr);
	};
	CProtocol m_aProtocols[2];

public:
	// 注入操作仅借用，须比本对象存活更久；默认操作由本对象拥有，不新增堆分配。
	CStun(NETSOCKET Socket, IOperations *pOperations = nullptr);
	CStun(const CStun &) = delete;
	CStun &operator=(const CStun &) = delete;
	void FeedStunServer(NETADDR StunServer);
	void Refresh();
	void Update();
	bool OnPacket(NETADDR Addr, unsigned char *pData, int DataSize);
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

	CStaticRingBuffer<CNetChunkResend, NET_CONN_BUFFERSIZE> m_Buffer;

	int64_t m_LastUpdateTime;
	int64_t m_LastRecvTime;
	int64_t m_LastSendTime;
	int64_t m_LastResendTime;
	bool m_ResendRequested;
	int m_LastRttMs = -1;

	char m_aErrorString[256];

	CNetPacketConstruct m_Construct;
	NETFUNC_PACKETOUTPUT m_pfnPacketOutput = nullptr;
	void *m_pPacketOutputUser = nullptr;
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
	int Flush();
	bool HasPendingPacketData() const { return m_Construct.m_NumChunks > 0 || (m_Construct.m_Flags & NET_PACKETFLAG_RESEND) != 0; }

	int Feed(CNetPacketConstruct *pPacket, NETADDR *pAddr, SECURITY_TOKEN SecurityToken = NET_SECURITY_TOKEN_UNSUPPORTED, SECURITY_TOKEN ResponseToken = NET_SECURITY_TOKEN_UNSUPPORTED);
	int QueueChunk(int Flags, int DataSize, const void *pData);
	void SetPacketOutput(NETFUNC_PACKETOUTPUT pfnPacketOutput, void *pUser);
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
 * After a packet has been fed into the unpacker by calling @link FeedPacket @endlink, all chunks have
 * to be unpacked by calling @link UnpackNextChunk @endlink until the function returns `false`, before
 * the unpacker can be fed another packet.
 */
class CPacketChunkUnpacker
{
public:
	void FeedPacket(const NETADDR &Addr, const CNetPacketConstruct &Packet, CNetConnection *pConnection, int ClientId);
	bool UnpackNextChunk(CNetChunk *pChunk);
	void Reset();

private:
	bool m_Valid = false;
	NETADDR m_Addr;
	CNetConnection *m_pConnection;
	int m_CurrentChunk;
	// offset of the next chunk header in m_Data.m_aChunkData
	int m_CurrentOffset;
	int m_ClientId;
	CNetPacketConstruct m_Data;
};

// server side
class CNetServer
{
	struct CSlot
	{
	public:
		CNetConnection m_Connection;
		ENetTransport m_Transport = ENetTransport::LEGACY;
		CNetKcpSession m_Kcp;
		SNetTransportStats m_TransportStats;
		uint32_t m_PendingKcpConv = 0;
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
	CNetPacketConstruct m_RecvBuffer;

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
	bool FetchKcpChunk(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken);
	bool FeedKcpPacket(const NETADDR &Addr, const unsigned char *pData, int Bytes);
	int GetKcpClientSlot(uint32_t Conv, const NETADDR &Addr);
	int GetPendingKcpClientSlot(uint32_t Conv, const NETADDR &Addr);
	bool KcpConvInUse(uint32_t Conv) const;
	bool FakeNetEnabled() const;
	uint32_t FakeNetRandom();
	bool FakeNetChance(int Percent);
	int FakeNetDelayMs();
	bool FakeNetPopReadyPacket(NETADDR *pAddr, unsigned char *pData, int *pBytes);
	bool FakeNetQueuePacket(const NETADDR &Addr, const unsigned char *pData, int Bytes, int64_t DeliverTime);
	bool FakeNetFilterPacket(const NETADDR &Addr, const unsigned char *pData, int Bytes);

	int TryAcceptClient(NETADDR &Addr, SECURITY_TOKEN SecurityToken, int Slot, bool VanillaAuth = false, bool Sixup = false, SECURITY_TOKEN Token = 0);
	int NumClientsWithAddr(NETADDR Addr);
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
	int SendLegacyBypass(CNetChunk *pChunk);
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
	ENetTransport ClientTransport(int ClientId) const { return m_aSlots[ClientId].m_Transport; }
	const char *ClientTransportName(int ClientId) const { return NetTransportName(ClientTransport(ClientId)); }
	SNetTransportStats ClientTransportStats(int ClientId) const;
	int KcpSessionCount() const;
	uint32_t NewKcpConv();
	void PrepareKcpUpgrade(int ClientId, uint32_t Conv);
	bool ActivateKcp(int ClientId, uint32_t Conv);
	void DeactivateKcp(int ClientId);
	bool IsKcpPending(int ClientId) const { return m_aSlots[ClientId].m_PendingKcpConv != 0; }
	bool IsKcpActive(int ClientId) const { return m_aSlots[ClientId].m_Transport == ENetTransport::KCP && m_aSlots[ClientId].m_Kcp.IsActive(); }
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
	void Init(NETSOCKET Socket);
	void SendPacketConnless(CNetChunk *pChunk);
	void FetchToken(NETADDR *pAddr);
	void AddToken(const NETADDR *pAddr, TOKEN Token);
	TOKEN GetToken(const NETADDR *pAddr);
	TOKEN GenerateToken();
	void Update();

private:
	class CConnlessPacketInfo
	{
	public:
		NETADDR m_Addr;
		int m_DataSize;
		unsigned char m_aData[NET_MAX_CONNLESS_PAYLOAD];
		int64_t m_Expiry;
	};

	class CAddressInfo
	{
	public:
		NETADDR m_Addr;
		TOKEN m_Token;
		int64_t m_Expiry;
	};

	NETSOCKET m_Socket;
	std::vector<CAddressInfo> m_TokenCache;
	std::vector<CConnlessPacketInfo> m_ConnlessPackets;
};

// client side
class CNetClient
{
	CNetConnection m_Connection;
	CPacketChunkUnpacker m_PacketChunkUnpacker;
	CNetPacketConstruct m_RecvBuffer;
	CNetTokenCache m_TokenCache;
	ENetTransport m_Transport = ENetTransport::LEGACY;
	CNetKcpSession m_Kcp;
	SNetTransportStats m_TransportStats;

	CStun *m_pStun = nullptr;
	std::shared_ptr<NETSOCKET_INTERNAL> m_pSocketOwner;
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

	bool FetchKcpChunk(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup);
	int SendLegacyBypass(CNetChunk *pChunk);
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
	int Recv(CNetChunk *pChunk, SECURITY_TOKEN *pResponseToken, bool Sixup, bool *pQueueDrained = nullptr);
	int Send(CNetChunk *pChunk);
	void SetQmUpstreamCopies(int Copies) { m_Connection.SetQmUpstreamCopies(IsKcpActive() ? 1 : Copies); }

	// pumping
	void Update();
	int Flush();

	void ResetErrorString();
	bool ActivateKcp(uint32_t Conv);
	void DeactivateKcp();
	bool IsKcpActive() const { return m_Transport == ENetTransport::KCP && m_Kcp.IsActive(); }
	ENetTransport Transport() const { return m_Transport; }
	const char *TransportName() const { return NetTransportName(m_Transport); }
	SNetTransportStats TransportStats() const;

	// error and state
	int NetType() const { return net_socket_type(m_Socket); }
	bool SocketIsBroken() const { return m_Socket != nullptr && net_udp_is_broken(m_Socket); }
	int State() const;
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
	static void SendPacketConnless(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, bool Extended, unsigned char aExtra[NET_CONNLESS_EXTRA_SIZE]);
	static void SendPacketConnlessWithToken7(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, SECURITY_TOKEN Token, SECURITY_TOKEN ResponseToken);
	static int PackPacket(unsigned char *pBuffer, int BufferSize, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup = false);
	static void SendPacket(NETSOCKET Socket, NETADDR *pAddr, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup = false, int NumCopies = 1);

	static std::optional<int> UnpackPacketFlags(unsigned char *pBuffer, int Size);
	static int UnpackPacket(unsigned char *pBuffer, int Size, CNetPacketConstruct *pPacket, bool &Sixup, bool AllowDecompression = true, SECURITY_TOKEN *pSecurityToken = nullptr, SECURITY_TOKEN *pResponseToken = nullptr, bool *pDecompressed = nullptr);

	// The backroom is ack-NET_MAX_SEQUENCE/2. Used for knowing if we acked a packet or not
	static bool IsSeqInBackroom(int Seq, int Ack);
};

#endif
