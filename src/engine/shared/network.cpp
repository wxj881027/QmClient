/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "network.h"

#include "config.h"
#include "huffman.h"

#include <base/bytes.h>
#include <base/log.h>
#include <base/system.h>
#include <base/types.h>

#include <engine/shared/protocolglue.h>

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

const unsigned char SECURITY_TOKEN_MAGIC[4] = {'T', 'K', 'E', 'N'};

SECURITY_TOKEN ToSecurityToken(const unsigned char *pData)
{
	return bytes_be_to_uint(pData);
}

void WriteSecurityToken(unsigned char *pData, SECURITY_TOKEN Token)
{
	uint_to_bytes_be(pData, Token);
}

void CNetChunk::AssertSizeSanity() const
{
	if(m_Flags & NETSENDFLAG_CONNLESS)
	{
		dbg_assert(m_DataSize <= NET_MAX_CONNLESS_PAYLOAD, "connless packet too large, size=%d", m_DataSize);
	}
	else
	{
		dbg_assert(m_DataSize <= NET_MAX_CHUNK_SIZE, "chunk too large, size=%d", m_DataSize);
	}
}

CNetPacketConstruct &CPacketChunkUnpacker::BeginPacket()
{
	dbg_assert(!HasPacket(), "Chunk unpacker is already unpacking");
	m_pConnection = nullptr;
	m_ReceivedAt = -1;
	m_pCursor = m_Data.m_aChunkData;
	return m_Data;
}

std::optional<CPacketChunkUnpacker::SReceived> CPacketChunkUnpacker::ReadPacket(unsigned char *pBuffer, int Size, bool &Sixup, SECURITY_TOKEN *pSecurityToken, SECURITY_TOKEN *pResponseToken)
{
	BeginPacket();
	if(CNetBase::UnpackPayload(pBuffer, Size, &m_Data, Sixup, true, pSecurityToken, pResponseToken, nullptr, &m_pCursor) != 0)
	{
		Reset();
		return std::nullopt;
	}
	return SReceived{m_Data.m_Flags, {m_pCursor, static_cast<size_t>(m_Data.m_DataSize)},
		(m_Data.m_Flags & NET_PACKETFLAG_EXTENDED) ? m_Data.m_aExtraData : nullptr};
}

bool CPacketChunkUnpacker::AcceptPacket(NETADDR &Addr, CNetConnection &Connection, int ClientId, SECURITY_TOKEN SecurityToken, SECURITY_TOKEN ResponseToken, int64_t ReceivedAt)
{
	if(!m_pCursor || m_pConnection || (m_Data.m_Flags & NET_PACKETFLAG_CONNLESS))
		return false;
	// 连接校验会剥离 0.6 尾部令牌。必须在校验完成后再确定分块的终点。
	if(!Connection.FeedPayload(&m_Data, m_pCursor, &Addr, SecurityToken, ResponseToken))
	{
		Reset();
		return false;
	}
	if(!(m_Data.m_Flags & NET_PACKETFLAG_CONTROL) && m_Data.m_DataSize > 0 && m_Data.m_NumChunks > 0)
	{
		CommitPacket(Addr, &Connection, ClientId);
		if(HasPacket())
			m_ReceivedAt = ReceivedAt;
	}
	else
		Reset();
	return true;
}

void CPacketChunkUnpacker::FeedPacket(const NETADDR &Addr, const CNetPacketConstruct &Packet, CNetConnection *pConnection, int ClientId)
{
	auto &Copy = BeginPacket();
	if(static_cast<size_t>(Packet.m_DataSize) > sizeof(Copy.m_aChunkData))
	{
		Reset();
		return;
	}
	if(&Packet != &Copy)
	{
		Copy.m_Flags = Packet.m_Flags;
		Copy.m_NumChunks = Packet.m_NumChunks;
		Copy.m_DataSize = Packet.m_DataSize;
		mem_copy(Copy.m_aChunkData, Packet.m_aChunkData, Packet.m_DataSize);
	}
	CommitPacket(Addr, pConnection, ClientId);
}

void CPacketChunkUnpacker::CommitPacket(const NETADDR &Addr, CNetConnection *pConnection, int ClientId)
{
	dbg_assert(!HasPacket() && m_pCursor && !m_pConnection && pConnection, "Invalid packet commit");
	dbg_assert((m_Data.m_Flags & (NET_PACKETFLAG_CONNLESS | NET_PACKETFLAG_CONTROL)) == 0 && m_Data.m_DataSize > 0 && m_Data.m_NumChunks > 0,
		"Invalid packet for chunk unpacker: flags=%d size=%d chunks=%d", m_Data.m_Flags, m_Data.m_DataSize, m_Data.m_NumChunks);
	if(!pConnection || !m_pCursor || static_cast<size_t>(m_Data.m_DataSize) > sizeof(m_Data.m_aChunkData))
	{
		Reset();
		return;
	}
	m_Addr = Addr;
	m_pConnection = pConnection;
	m_ReceiveGeneration = pConnection->m_ReceiveGeneration;
	m_ClientId = ClientId;
	m_Remaining = m_Data.m_NumChunks;
	m_pEnd = m_pCursor + m_Data.m_DataSize;
}

bool CPacketChunkUnpacker::UnpackNextChunk(CNetChunk *pChunk)
{
	// 同一连接槽可能在两个分块之间被断开或重新接管。旧分块不能推进新连接的确认序号。
	if(m_Remaining > 0 && m_ReceiveGeneration != m_pConnection->m_ReceiveGeneration)
	{
		Reset();
		return false;
	}
	while(m_Remaining > 0)
	{
		// 普通分块头两字节，可靠分块还需要一个序号字节。
		const auto Left = m_pEnd - m_pCursor;
		if(Left < 2 || (Left < 3 && ((m_pCursor[0] >> 6) & NET_CHUNKFLAG_VITAL)))
			break;
		CNetChunkHeader Header;
		unsigned char *pData = Header.Unpack(m_pCursor, m_pConnection->m_Sixup ? 6 : 4);
		if(Header.m_Size < 0 || m_pEnd - pData < Header.m_Size)
			break;
		m_pCursor = pData + Header.m_Size;
		--m_Remaining;

		// handle sequence stuff
		if((Header.m_Flags & NET_CHUNKFLAG_VITAL) != 0)
		{
			// anti spoof: ignore unknown sequence
			if(Header.m_Sequence == (m_pConnection->m_Ack + 1) % NET_MAX_SEQUENCE || m_pConnection->m_UnknownSeq)
			{
				m_pConnection->m_ReceivedVitalChunks++;
				m_pConnection->m_LastMissingVitalSequence = -1;
				m_pConnection->m_UnknownSeq = false;

				// in sequence
				m_pConnection->m_Ack = Header.m_Sequence;
			}
			else
			{
				// old packet that we already got
				if(CNetBase::IsSeqInBackroom(Header.m_Sequence, m_pConnection->m_Ack))
					continue;

				// out of sequence, request resend
				if(g_Config.m_Debug)
					dbg_msg("conn", "asking for resend %d %d", Header.m_Sequence, (m_pConnection->m_Ack + 1) % NET_MAX_SEQUENCE);
				const int MissingSequence = (m_pConnection->m_Ack + 1) % NET_MAX_SEQUENCE;
				if(m_pConnection->m_LastMissingVitalSequence != MissingSequence)
				{
					m_pConnection->m_MissingVitalChunks++;
					m_pConnection->m_LastMissingVitalSequence = MissingSequence;
				}
				m_pConnection->SignalResend();
				continue; // take the next chunk in the packet
			}
		}

		// fill in the info
		pChunk->m_ClientId = m_ClientId;
		pChunk->m_Address = m_Addr;
		pChunk->m_Flags = Header.m_Flags;
		pChunk->m_DataSize = Header.m_Size;
		pChunk->m_pData = pData;
		return true;
	}
	if(m_pCursor)
		Reset();
	return false;
}

void CPacketChunkUnpacker::Reset()
{
	m_Remaining = 0;
	m_ReceivedAt = -1;
	m_pConnection = nullptr;
	m_pCursor = nullptr;
	m_pEnd = nullptr;
}

bool CNetBase::IsValidConnectionOrientedPacket(const CNetPacketConstruct *pPacket)
{
	if((pPacket->m_Flags & ~(NET_PACKETFLAG_CONTROL | NET_PACKETFLAG_RESEND | NET_PACKETFLAG_COMPRESSION)) != 0)
	{
		return false;
	}

	if((pPacket->m_Flags & NET_PACKETFLAG_CONTROL) != 0)
	{
		// At least one byte is required as the control message code in control packets.
		// Control packets always contain zero chunks and are never compressed.
		return pPacket->m_NumChunks == 0 &&
		       pPacket->m_DataSize > 0 &&
		       (pPacket->m_Flags & NET_PACKETFLAG_COMPRESSION) == 0;
	}

	// Packets are allowed to contain no chunks if they are used to request a resend,
	// otherwise at least one chunk is required or the packet would have no effect.
	const int MinChunks = (pPacket->m_Flags & NET_PACKETFLAG_RESEND) != 0 ? 0 : 1;
	return pPacket->m_NumChunks >= MinChunks &&
	       pPacket->m_NumChunks <= NET_MAX_PACKET_CHUNKS;
}

static bool SubmitUdp(NETSOCKET Socket, const NETADDR *pAddr, std::span<const unsigned char> Data, int64_t *pSentAt, int Copies = 1, ENetSubmission Submission = ENetSubmission::STANDARD)
{
	const auto Send = [&](std::span<const unsigned char> Wire, bool *pTransientFailure) {
		return net_udp_send(Socket, pAddr, Wire.data(), static_cast<int>(Wire.size()), pTransientFailure);
	};
	return CNetBase::SubmitDatagram(Data, Copies, Submission, pSentAt, Send, time_get_impl);
}

static const unsigned char NET_HEADER_EXTENDED[] = {'x', 'e'};
// packs the data tight and sends it
bool CNetBase::SendPacketConnless(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, bool Extended, unsigned char aExtra[NET_CONNLESS_EXTRA_SIZE], int64_t *pSentAt)
{
	unsigned char aBuffer[NET_MAX_PACKETSIZE];
	static constexpr int DATA_OFFSET = sizeof(NET_HEADER_EXTENDED) + NET_CONNLESS_EXTRA_SIZE;
	dbg_assert(DataSize <= (int)sizeof(aBuffer) - DATA_OFFSET,
		"Invalid DataSize for CNetBase::SendPacketConnless: %d > %d", DataSize, (int)sizeof(aBuffer) - DATA_OFFSET);

	if(Extended)
	{
		mem_copy(aBuffer, NET_HEADER_EXTENDED, sizeof(NET_HEADER_EXTENDED));
		mem_copy(aBuffer + sizeof(NET_HEADER_EXTENDED), aExtra, NET_CONNLESS_EXTRA_SIZE);
	}
	else
	{
		std::fill(aBuffer, aBuffer + DATA_OFFSET, 0xFF);
	}
	if(DataSize)
		mem_copy(aBuffer + DATA_OFFSET, pData, DataSize);
	return SubmitUdp(Socket, pAddr, {aBuffer, static_cast<size_t>(DataSize + DATA_OFFSET)}, pSentAt);
}

bool CNetBase::SendPacketConnlessWithToken7(NETSOCKET Socket, NETADDR *pAddr, const void *pData, int DataSize, SECURITY_TOKEN Token, SECURITY_TOKEN ResponseToken, int64_t *pSentAt)
{
	unsigned char aBuffer[NET_MAX_PACKETSIZE];
	static constexpr int DATA_OFFSET = 1 + 2 * sizeof(SECURITY_TOKEN);
	dbg_assert(DataSize <= (int)sizeof(aBuffer) - DATA_OFFSET,
		"Invalid DataSize for CNetBase::SendPacketConnlessWithToken7: %d > %d", DataSize, (int)sizeof(aBuffer) - DATA_OFFSET);

	aBuffer[0] = (NET_PACKETFLAG_CONNLESS << 2) | 1;
	WriteSecurityToken(aBuffer + 1, Token);
	WriteSecurityToken(aBuffer + 1 + sizeof(SECURITY_TOKEN), ResponseToken);
	if(DataSize)
		mem_copy(aBuffer + DATA_OFFSET, pData, DataSize);
	return SubmitUdp(Socket, pAddr, {aBuffer, static_cast<size_t>(DataSize + DATA_OFFSET)}, pSentAt);
}

int CNetBase::PackPacket(unsigned char *pBuffer, int BufferSize, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup)
{
	dbg_assert(IsValidConnectionOrientedPacket(pPacket), "Invalid packet to send. Flags=%d Ack=%d NumChunks=%d Size=%d",
		pPacket->m_Flags, pPacket->m_Ack, pPacket->m_NumChunks, pPacket->m_DataSize);
	dbg_assert((pPacket->m_Flags & NET_PACKETFLAG_COMPRESSION) == 0, "Do not set NET_PACKETFLAG_COMPRESSION, it will be set automatically when appropriate");

	// 包的元数据和有效负载保持不变。0.6 只借用末尾保留的令牌空间，重发时不会再次增长。
	int DataSize = pPacket->m_DataSize;
	int Flags = pPacket->m_Flags;
	const bool AppendToken = !Sixup && SecurityToken != NET_SECURITY_TOKEN_UNSUPPORTED;
	if(static_cast<size_t>(DataSize) > sizeof(pPacket->m_aChunkData) - (AppendToken ? sizeof(SecurityToken) : 0))
		return -1;

	// log the data
	if(ms_DataLogSent)
	{
		int Type = 1;
		io_write(ms_DataLogSent, &Type, sizeof(Type));
		io_write(ms_DataLogSent, &pPacket->m_DataSize, sizeof(pPacket->m_DataSize));
		io_write(ms_DataLogSent, &pPacket->m_aChunkData, pPacket->m_DataSize);
		io_flush(ms_DataLogSent);
	}

	int HeaderSize = NET_PACKETHEADERSIZE;
	if(BufferSize < HeaderSize)
		return -1;
	if(Sixup)
	{
		HeaderSize += sizeof(SecurityToken);
		if(BufferSize < HeaderSize)
			return -1;
		WriteSecurityToken(pBuffer + 3, SecurityToken);
	}
	else if(AppendToken)
	{
		WriteSecurityToken(pPacket->m_aChunkData + DataSize, SecurityToken);
		DataSize += sizeof(SecurityToken);
	}

	// only compress non-control packets
	int CompressedSize = -1;
	if((Flags & NET_PACKETFLAG_CONTROL) == 0 && DataSize > 1 && BufferSize > HeaderSize)
	{
		CompressedSize = ms_Huffman.Compress(pPacket->m_aChunkData, DataSize, &pBuffer[HeaderSize], BufferSize - HeaderSize);
	}

	// check if the compression was enabled, successful and good enough
	int FinalSize;
	if(CompressedSize > 0 && CompressedSize < DataSize)
	{
		FinalSize = CompressedSize;
		Flags |= NET_PACKETFLAG_COMPRESSION;
	}
	else
	{
		// use uncompressed data
		FinalSize = DataSize;
		if(FinalSize > BufferSize - HeaderSize)
			return -1;
		if(DataSize)
			mem_copy(&pBuffer[HeaderSize], pPacket->m_aChunkData, DataSize);
	}

	if(Sixup)
	{
		Flags = PacketFlags_SixToSeven(Flags);
	}

	// set header and send the packet if all things are good
	if(FinalSize >= 0)
	{
		FinalSize += HeaderSize;
		pBuffer[0] = ((Flags << 2) & 0xfc) | ((pPacket->m_Ack >> 8) & 0x3);
		pBuffer[1] = pPacket->m_Ack & 0xff;
		pBuffer[2] = pPacket->m_NumChunks;

		// log raw socket data
		if(ms_DataLogSent)
		{
			int Type = 0;
			io_write(ms_DataLogSent, &Type, sizeof(Type));
			io_write(ms_DataLogSent, &FinalSize, sizeof(FinalSize));
			io_write(ms_DataLogSent, pBuffer, FinalSize);
			io_flush(ms_DataLogSent);
		}
	}
	return FinalSize;
}

void CNetBase::SendPacket(NETSOCKET Socket, NETADDR *pAddr, CNetPacketConstruct *pPacket, SECURITY_TOKEN SecurityToken, bool Sixup, int NumCopies, int64_t *pSentAt, ENetSubmission Submission)
{
	// 在编码成 0.6/0.7 包头之前判断，避免把 0.7 的压缩标志当成控制包。
	const bool HasChunks = pPacket->m_NumChunks > 0 && (pPacket->m_Flags & NET_PACKETFLAG_CONTROL) == 0;
	const int Copies = HasChunks ? NumCopies : 1;
	unsigned char aBuffer[NET_MAX_PACKETSIZE];
	const int FinalSize = PackPacket(aBuffer, sizeof(aBuffer), pPacket, SecurityToken, Sixup);
	if(FinalSize < 0)
	{
		if(pSentAt)
			*pSentAt = -1;
		return;
	}

	SubmitUdp(Socket, pAddr, {aBuffer, static_cast<size_t>(FinalSize)}, pSentAt, Copies, HasChunks ? Submission : ENetSubmission::STANDARD);
}

std::optional<int> CNetBase::UnpackPacketFlags(unsigned char *pBuffer, int Size)
{
	if(Size < NET_PACKETHEADERSIZE || Size > NET_MAX_PACKETSIZE)
	{
		return std::nullopt;
	}
	return pBuffer[0] >> 2;
}

int CNetBase::UnpackPacket(unsigned char *pBuffer, int Size, CNetPacketConstruct *pPacket, bool &Sixup, bool AllowDecompression, SECURITY_TOKEN *pSecurityToken, SECURITY_TOKEN *pResponseToken, bool *pDecompressed)
{
	return UnpackPayload(pBuffer, Size, pPacket, Sixup, AllowDecompression, pSecurityToken, pResponseToken, pDecompressed, nullptr);
}

int CNetBase::UnpackPayload(unsigned char *pBuffer, int Size, CNetPacketConstruct *pPacket, bool &Sixup, bool AllowDecompression, SECURITY_TOKEN *pSecurityToken, SECURITY_TOKEN *pResponseToken, bool *pDecompressed, unsigned char **ppBorrowed)
{
	if(pDecompressed != nullptr)
		*pDecompressed = false;

	if(pSecurityToken != nullptr)
	{
		*pSecurityToken = NET_SECURITY_TOKEN_UNKNOWN;
	}
	if(pResponseToken != nullptr)
	{
		*pResponseToken = NET_SECURITY_TOKEN_UNKNOWN;
	}

	std::optional<int> Flags = UnpackPacketFlags(pBuffer, Size);
	if(!Flags)
	{
		return -1;
	}

	// log the data
	if(ms_DataLogRecv)
	{
		int Type = 0;
		io_write(ms_DataLogRecv, &Type, sizeof(Type));
		io_write(ms_DataLogRecv, &Size, sizeof(Size));
		io_write(ms_DataLogRecv, pBuffer, Size);
		io_flush(ms_DataLogRecv);
	}

	// read the packet
	pPacket->m_Flags = *Flags;

	if(pPacket->m_Flags & NET_PACKETFLAG_CONNLESS)
	{
		Sixup = (pBuffer[0] & 0x3) == 1;
		if(Sixup && (pSecurityToken == nullptr || pResponseToken == nullptr))
			return -1;
		int Offset = Sixup ? 9 : 6;
		if(Size < Offset)
			return -1;

		if(Sixup)
		{
			*pSecurityToken = ToSecurityToken(pBuffer + 1);
			*pResponseToken = ToSecurityToken(pBuffer + 5);
		}

		pPacket->m_Flags = NET_PACKETFLAG_CONNLESS;
		pPacket->m_Ack = 0;
		pPacket->m_NumChunks = 0;
		pPacket->m_DataSize = Size - Offset;
		dbg_assert((size_t)pPacket->m_DataSize <= sizeof(pPacket->m_aChunkData), "invalid packet size reached mem_copy, size=%d", pPacket->m_DataSize);
		mem_copy(pPacket->m_aChunkData, pBuffer + Offset, pPacket->m_DataSize);

		if(!Sixup && mem_comp(pBuffer, NET_HEADER_EXTENDED, sizeof(NET_HEADER_EXTENDED)) == 0)
		{
			pPacket->m_Flags |= NET_PACKETFLAG_EXTENDED;
			mem_copy(pPacket->m_aExtraData, pBuffer + sizeof(NET_HEADER_EXTENDED), sizeof(pPacket->m_aExtraData));
		}
	}
	else
	{
		if(pPacket->m_Flags & NET_PACKETFLAG_UNUSED)
			Sixup = true;
		if(Sixup && pSecurityToken == nullptr)
			return -1;
		int DataStart = Sixup ? 7 : NET_PACKETHEADERSIZE;
		if(Size < DataStart)
			return -1;

		pPacket->m_Ack = ((pBuffer[0] & 0x3) << 8) | pBuffer[1];
		pPacket->m_NumChunks = pBuffer[2];
		pPacket->m_DataSize = Size - DataStart;

		if(Sixup)
		{
			pPacket->m_Flags = PacketFlags_SevenToSix(pPacket->m_Flags);
			*pSecurityToken = ToSecurityToken(pBuffer + 3);
		}

		if(!IsValidConnectionOrientedPacket(pPacket))
		{
			return -1;
		}

		if((pPacket->m_Flags & NET_PACKETFLAG_COMPRESSION) != 0)
		{
			if(!AllowDecompression)
				return -1;
			if(pDecompressed != nullptr)
				*pDecompressed = true;
			pPacket->m_DataSize = ms_Huffman.Decompress(&pBuffer[DataStart], pPacket->m_DataSize, pPacket->m_aChunkData, sizeof(pPacket->m_aChunkData));
			if(pPacket->m_DataSize < 0)
			{
				return -1;
			}
		}
		else if(ppBorrowed && !(pPacket->m_Flags & NET_PACKETFLAG_CONTROL))
		{
			// 只有客户端连接数据包的来源在跨帧读取时持续有效。其余路径保持原来的可写容量。
			*ppBorrowed = pBuffer + DataStart;
		}
		else
		{
			dbg_assert((size_t)pPacket->m_DataSize <= sizeof(pPacket->m_aChunkData), "invalid packet size reached mem_copy, size=%d", pPacket->m_DataSize);
			mem_copy(pPacket->m_aChunkData, &pBuffer[DataStart], pPacket->m_DataSize);
		}
	}

	// set the response token (a bit hacky because this function shouldn't know about control packets)
	if((pPacket->m_Flags & NET_PACKETFLAG_CONTROL) && pResponseToken != nullptr)
	{
		if(pPacket->m_DataSize >= 1 + (int)sizeof(SECURITY_TOKEN)) // control byte + token
		{
			if(pPacket->m_aChunkData[0] == NET_CTRLMSG_CONNECT || (Sixup && pPacket->m_aChunkData[0] == protocol7::NET_CTRLMSG_TOKEN))
			{
				*pResponseToken = ToSecurityToken(&pPacket->m_aChunkData[1]);
			}
		}
	}

	// log the data
	if(ms_DataLogRecv)
	{
		int Type = 1;
		io_write(ms_DataLogRecv, &Type, sizeof(Type));
		io_write(ms_DataLogRecv, &pPacket->m_DataSize, sizeof(pPacket->m_DataSize));
		io_write(ms_DataLogRecv, ppBorrowed ? *ppBorrowed : pPacket->m_aChunkData, pPacket->m_DataSize);
		io_flush(ms_DataLogRecv);
	}

	// return success
	return 0;
}

void CNetBase::SendControlMsg(NETSOCKET Socket, NETADDR *pAddr, int Ack, int ControlMsg, const void *pExtra, int ExtraSize, SECURITY_TOKEN SecurityToken, bool Sixup)
{
	CNetPacketConstruct Construct;
	Construct.m_Flags = NET_PACKETFLAG_CONTROL;
	Construct.m_Ack = Ack;
	Construct.m_NumChunks = 0;
	Construct.m_DataSize = 1 + ExtraSize;
	Construct.m_aChunkData[0] = ControlMsg;
	if(pExtra)
		mem_copy(&Construct.m_aChunkData[1], pExtra, ExtraSize);

	CNetBase::SendPacket(Socket, pAddr, &Construct, SecurityToken, Sixup);
}

void CNetBase::SendControlMsgWithToken7(NETSOCKET Socket, NETADDR *pAddr, TOKEN Token, int Ack, int ControlMsg, TOKEN MyToken, bool Extended)
{
	dbg_assert((Token & ~NET_TOKEN_MASK) == 0, "token out of range");
	dbg_assert((MyToken & ~NET_TOKEN_MASK) == 0, "resp token out of range");

	unsigned char aRequestTokenBuf[NET_TOKENREQUEST_DATASIZE] = {};
	aRequestTokenBuf[0] = (MyToken >> 24) & 0xff;
	aRequestTokenBuf[1] = (MyToken >> 16) & 0xff;
	aRequestTokenBuf[2] = (MyToken >> 8) & 0xff;
	aRequestTokenBuf[3] = (MyToken) & 0xff;
	const int Size = Extended ? sizeof(aRequestTokenBuf) : sizeof(TOKEN);
	CNetBase::SendControlMsg(Socket, pAddr, Ack, ControlMsg, aRequestTokenBuf, Size, Token, true);
}

unsigned char *CNetChunkHeader::Pack(unsigned char *pData, int Split) const
{
	dbg_assert(m_Size >= 0 && m_Size < 1 << (Split + 6), "Invalid network chunk size: %d", m_Size);

	pData[0] = ((m_Flags & 3) << 6) | ((m_Size >> Split) & 0x3f);
	pData[1] = (m_Size & ((1 << Split) - 1));
	if(m_Flags & NET_CHUNKFLAG_VITAL)
	{
		pData[1] |= (m_Sequence >> 2) & (~((1 << Split) - 1));
		pData[2] = m_Sequence & 0xff;
		return pData + 3;
	}
	return pData + 2;
}

unsigned char *CNetChunkHeader::Unpack(unsigned char *pData, int Split)
{
	m_Flags = (pData[0] >> 6) & 3;
	m_Size = ((pData[0] & 0x3f) << Split) | (pData[1] & ((1 << Split) - 1));
	m_Sequence = -1;
	if(m_Flags & NET_CHUNKFLAG_VITAL)
	{
		m_Sequence = ((pData[1] & (~((1 << Split) - 1))) << 2) | pData[2];
		return pData + 3;
	}
	return pData + 2;
}

bool CNetBase::IsSeqInBackroom(int Seq, int Ack)
{
	int Bottom = (Ack - NET_MAX_SEQUENCE / 2);
	if(Bottom < 0)
	{
		if(Seq <= Ack)
			return true;
		if(Seq >= (Bottom + NET_MAX_SEQUENCE))
			return true;
	}
	else
	{
		if(Seq <= Ack && Seq >= Bottom)
			return true;
	}

	return false;
}

IOHANDLE CNetBase::ms_DataLogSent = nullptr;
IOHANDLE CNetBase::ms_DataLogRecv = nullptr;
CHuffman CNetBase::ms_Huffman;

void CNetBase::OpenLog(IOHANDLE DataLogSent, IOHANDLE DataLogRecv)
{
	if(DataLogSent)
	{
		ms_DataLogSent = DataLogSent;
		dbg_msg("network", "logging sent packages");
	}
	else
	{
		dbg_msg("network", "failed to start logging sent packages");
	}

	if(DataLogRecv)
	{
		ms_DataLogRecv = DataLogRecv;
		dbg_msg("network", "logging recv packages");
	}
	else
	{
		dbg_msg("network", "failed to start logging recv packages");
	}
}

void CNetBase::CloseLog()
{
	if(ms_DataLogSent)
	{
		dbg_msg("network", "stopped logging sent packages");
		io_close(ms_DataLogSent);
		ms_DataLogSent = nullptr;
	}

	if(ms_DataLogRecv)
	{
		dbg_msg("network", "stopped logging recv packages");
		io_close(ms_DataLogRecv);
		ms_DataLogRecv = nullptr;
	}
}

int CNetBase::Compress(const void *pData, int DataSize, void *pOutput, int OutputSize)
{
	return ms_Huffman.Compress(pData, DataSize, pOutput, OutputSize);
}

int CNetBase::Decompress(const void *pData, int DataSize, void *pOutput, int OutputSize)
{
	return ms_Huffman.Decompress(pData, DataSize, pOutput, OutputSize);
}

void CNetBase::Init()
{
	ms_Huffman.Init();
}

int SNetConnlessTiming::LatencyMs(int64_t RequestedAt) const
{
	// 0.7 初次查询先等令牌。只把实际查询送交套接字到回复出队的时间计为往返。
	const int64_t Start = m_DeferredSentAt >= 0 ? m_DeferredSentAt : RequestedAt;
	if(Start < 0 || m_ReceivedAt < Start)
		return -1;
	return static_cast<int>(std::min<int64_t>((m_ReceivedAt - Start) / (time_freq() / 1000), std::numeric_limits<int>::max()));
}

void CNetTokenCache::Init(NETSOCKET Socket)
{
	m_Socket = Socket;
}

bool CNetTokenCache::Send(NETADDR &Addr, std::span<const unsigned char> Data, TOKEN Token, int64_t *pSentAt, TOKEN *pEcho)
{
	const TOKEN Response = GenerateToken();
	if(m_pTransport)
	{
		const auto Submit = [&](std::span<const unsigned char> Bytes, bool *) {
			m_pTransport->Send(Addr, Bytes, Token, Response);
			return static_cast<int>(Bytes.size());
		};
		CNetBase::SubmitDatagram(Data, 1, ENetSubmission::STANDARD, pSentAt, Submit, [this] { return m_pTransport->Now(); });
	}
	else if(!CNetBase::SendPacketConnlessWithToken7(m_Socket, &Addr, Data.data(), static_cast<int>(Data.size()), Token, Response, pSentAt))
		return false;
	if(pEcho)
		*pEcho = Response;
	return true;
}

bool CNetTokenCache::SendPacketConnless(CNetChunk *pChunk, int64_t *pSentAt)
{
	if(pSentAt)
		*pSentAt = -1;
	constexpr int MaxPayload = NET_MAX_PACKETSIZE - 1 - 2 * sizeof(SECURITY_TOKEN);
	if(pChunk->m_DataSize < 0 || pChunk->m_DataSize > MaxPayload || (pChunk->m_DataSize && !pChunk->m_pData))
		return false;
	const TOKEN Token = GetToken(&pChunk->m_Address);
	if(Token != NET_TOKEN_NONE)
		return Send(pChunk->m_Address, {static_cast<const unsigned char *>(pChunk->m_pData), static_cast<size_t>(pChunk->m_DataSize)}, Token, pSentAt);

	const TOKEN Request = GenerateToken();
	if(pChunk->m_Address.type & FAMILIES)
	{
		// 双栈共用一次入队和一份有效载荷，收到回复后各自清除已发送的地址族。
		try
		{
			CConnlessPacketInfo Packet{pChunk->m_Address, Now() + time_freq() * NET_TOKENCACHE_PACKETEXPIRY, Request, {}};
			if(pChunk->m_DataSize)
			{
				const auto *pBytes = static_cast<const unsigned char *>(pChunk->m_pData);
				Packet.m_vData.assign(pBytes, pBytes + pChunk->m_DataSize);
			}
			m_vPackets.push_back(std::move(Packet));
			IndexPacket(m_vPackets.size() - 1);
			++m_LivePackets;
		}
		catch(const std::bad_alloc &)
		{
			log_warn("network", "could not queue connectionless packet: out of memory");
			return false;
		}
	}
	if(m_pTransport)
		m_pTransport->Request(pChunk->m_Address, Request);
	else
		CNetBase::SendControlMsgWithToken7(m_Socket, &pChunk->m_Address, NET_TOKEN_NONE, 0, protocol7::NET_CTRLMSG_TOKEN, Request, true);
	return false;
}

void CNetTokenCache::IndexPacket(size_t Position)
{
	auto &Packet = m_vPackets[Position];
	auto &Queue = m_aPacketQueues[(Packet.m_Addr.type & NETTYPE_LINK_BROADCAST) ? BROADCAST_BUCKET : Packet.m_Request % BROADCAST_BUCKET];
	Packet.m_Next = 0;
	if(Queue.m_Last)
		m_vPackets[Queue.m_Last - 1].m_Next = Position + 1;
	else
		Queue.m_First = Position + 1;
	Queue.m_Last = Position + 1;
}

void CNetTokenCache::DeliverPackets(CAddressInfo &Entry, std::optional<TOKEN> Request, int64_t CurrentTime)
{
	const NETADDR &Addr = Entry.m_Addr;
	const unsigned Family = Addr.type & FAMILIES;
	if(Family != NETTYPE_IPV4 && Family != NETTYPE_IPV6)
		return;

	NETADDR Broadcast = NETADDR_ZEROED;
	Broadcast.port = Addr.port;
	Broadcast.type = (Addr.type & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)) | NETTYPE_LINK_BROADCAST;

	// 同一回复可能同时命中单播和局域网查询。按原入队次序合并两个桶，其他请求无需扫描或搬移。
	size_t Direct = Request ? m_aPacketQueues[*Request % BROADCAST_BUCKET].m_First : 0;
	size_t Lan = m_aPacketQueues[BROADCAST_BUCKET].m_First;
	while(Direct || Lan)
	{
		const bool IsLan = Lan && (!Direct || Lan < Direct);
		size_t &Link = IsLan ? Lan : Direct;
		auto &Packet = m_vPackets[Link - 1];
		Link = Packet.m_Next;
		if(!(Packet.m_Addr.type & Family) || Packet.m_Expiry <= CurrentTime)
			continue;

		NETADDR Target = Packet.m_Addr;
		Target.type = (Target.type & ~FAMILIES) | Family;
		if(IsLan ? Target != Broadcast : (Target != Addr || Packet.m_Request != *Request))
			continue;

		Packet.m_Addr.type &= ~Family;
		if(!(Packet.m_Addr.type & FAMILIES))
			--m_LivePackets;
		// 单播与广播同时命中时优先关联精确的单播请求。其他回复保留各自原有的查询起点。
		const bool TrackSubmission = !IsLan || Entry.m_DeferredSentAt < 0;
		int64_t SentAt = -1;
		TOKEN Echo = NET_TOKEN_NONE;
		if(Send(Target, Packet.m_vData, Entry.m_Token, TrackSubmission ? &SentAt : nullptr, &Echo) && TrackSubmission)
		{
			Entry.m_QueryEcho = Echo;
			Entry.m_DeferredSentAt = SentAt;
		}
	}
	ReclaimPackets(CurrentTime);
}

void CNetTokenCache::ReclaimPackets(int64_t CurrentTime)
{
	// 按到期顺序跳过已发和过期的前缀，失效项至少占一半时再集中回收并重建下标。
	while(m_FirstPacket < m_vPackets.size())
	{
		auto &Packet = m_vPackets[m_FirstPacket];
		if(Packet.m_Addr.type & FAMILIES)
		{
			if(Packet.m_Expiry > CurrentTime)
				break;
			Packet.m_Addr.type &= ~FAMILIES;
			--m_LivePackets;
		}
		++m_FirstPacket;
	}
	if(m_LivePackets > m_vPackets.size() / 2)
		return;
	std::erase_if(m_vPackets, [](const CConnlessPacketInfo &Packet) { return !(Packet.m_Addr.type & FAMILIES); });
	m_FirstPacket = 0;
	m_aPacketQueues.fill({});
	for(size_t i = 0; i < m_vPackets.size(); ++i)
		IndexPacket(i);
}

void CNetTokenCache::IndexToken(size_t Position)
{
	auto &Entry = m_vTokens[Position];
	auto &Head = m_aTokenHeads[std::hash<NETADDR>{}(Entry.m_Addr) % m_aTokenHeads.size()];
	Entry.m_Previous = std::exchange(Head, Position + 1);
}

void CNetTokenCache::AddToken(const NETADDR *pAddr, TOKEN Token, std::optional<TOKEN> Request)
{
	if(Token == NET_TOKEN_NONE)
		return;

	const int64_t CurrentTime = Now();
	CAddressInfo Entry{*pAddr, Token, static_cast<TOKEN>(NET_TOKEN_NONE), CurrentTime + time_freq() * NET_TOKENCACHE_ADDRESSEXPIRY};
	if(!m_vPackets.empty())
		DeliverPackets(Entry, Request, CurrentTime);

	try
	{
		m_vTokens.push_back(Entry);
		IndexToken(m_vTokens.size() - 1);
	}
	catch(const std::bad_alloc &)
	{
		log_warn("network", "could not cache server token: out of memory");
	}
}

TOKEN CNetTokenCache::GetToken(const NETADDR *pAddr)
{
	if(m_vTokens.empty())
		return NET_TOKEN_NONE;

	// 逆向链只覆盖同桶地址。若同一服务器多次回复，保留原先最早未过期的一项。
	TOKEN Token = NET_TOKEN_NONE;
	for(size_t Link = m_aTokenHeads[std::hash<NETADDR>{}(*pAddr) % m_aTokenHeads.size()]; Link > m_FirstToken;)
	{
		const auto &Entry = m_vTokens[Link - 1];
		if(Entry.m_Addr == *pAddr)
			Token = Entry.m_Token;
		Link = Entry.m_Previous;
	}
	return Token;
}

int64_t CNetTokenCache::DeferredSentAt(const NETADDR &Addr, TOKEN Echo) const
{
	// 只使用服务器原样回送的本次查询编号。地址相同的其他查询不能借用这次的时刻。
	for(size_t Link = m_aTokenHeads[std::hash<NETADDR>{}(Addr) % m_aTokenHeads.size()]; Link > m_FirstToken;)
	{
		const auto &Entry = m_vTokens[Link - 1];
		if(Entry.m_DeferredSentAt >= 0 && Entry.m_QueryEcho == Echo && Entry.m_Addr == Addr)
			return Entry.m_DeferredSentAt;
		Link = Entry.m_Previous;
	}
	return -1;
}

TOKEN CNetTokenCache::GenerateToken()
{
	TOKEN Token;
	secure_random_fill(&Token, sizeof(Token));
	return Token;
}

void CNetTokenCache::Update()
{
	if(m_vTokens.empty() && m_vPackets.empty())
		return;
	const int64_t CurrentTime = Now();
	if(!m_vTokens.empty() && m_vTokens[m_FirstToken].m_Expiry <= CurrentTime)
	{
		do
			++m_FirstToken;
		while(m_FirstToken < m_vTokens.size() && m_vTokens[m_FirstToken].m_Expiry <= CurrentTime);

		// 过期前缀可直接跳过。只有旧项至少占一半空间时才集中压紧下标。
		if(m_FirstToken >= m_vTokens.size() - m_FirstToken)
		{
			m_vTokens.erase(m_vTokens.begin(), m_vTokens.begin() + m_FirstToken);
			m_FirstToken = 0;
			m_aTokenHeads.fill(0);
			for(size_t i = 0; i < m_vTokens.size(); ++i)
				IndexToken(i);
		}
	}
	if(!m_vPackets.empty() && m_vPackets[m_FirstPacket].m_Expiry <= CurrentTime)
		ReclaimPackets(CurrentTime);
}
