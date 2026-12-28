#ifndef BASE_WINDOWS_UDP_RECEIVE_H
#define BASE_WINDOWS_UDP_RECEIVE_H

#include "detect.h"

#if defined(CONF_FAMILY_WINDOWS)

#include "dbg.h"

#include <winsock2.h>

#include <windows.h>

// 每个地址族始终只挂一笔读取。Winsock 在绘图期间写入下一块，调用方持有上一块直到再次接收。
// 主线程按原来的连接、地址族、包顺序消费，解包、确认和统计均不进入完成回调。
template<int PacketSize>
class CWindowsUdpReceive
{
	enum class EState
	{
		DIRECT,
		PENDING,
		COMPLETE,
		ERROR_READY,
	};

	WSAEVENT m_Event = WSA_INVALID_EVENT;
	WSAOVERLAPPED m_Operation{};
	WSABUF m_Buffer{};
	sockaddr_storage m_Address{};
	int m_Length = 0;
	DWORD m_Flags = 0;
	int m_Error = 0;
	EState m_State = EState::DIRECT;
	unsigned m_Write = 0;
	char m_aaData[2][PacketSize];

	void Post(SOCKET Socket)
	{
		m_State = EState::DIRECT;
		if(!WSAResetEvent(m_Event))
			return;
		m_Operation = {};
		m_Operation.hEvent = m_Event;
		m_Length = sizeof(m_Address);
		m_Flags = 0;
		m_Buffer = {PacketSize, m_aaData[m_Write]};
		if(WSARecvFrom(Socket, &m_Buffer, 1, nullptr, &m_Flags, reinterpret_cast<sockaddr *>(&m_Address), &m_Length, &m_Operation, nullptr) == 0)
			m_State = EState::COMPLETE;
		else
		{
			m_Error = WSAGetLastError();
			if(m_Error == WSA_IO_PENDING)
				m_State = EState::PENDING;
			else if(m_Error == WSAEMSGSIZE || m_Error == WSAECONNRESET)
				m_State = EState::ERROR_READY;
			// 未发起异步请求时可以直接交回 recvfrom；已经收到的包不重读。
		}
	}

public:
	CWindowsUdpReceive() = default;
	CWindowsUdpReceive(const CWindowsUdpReceive &) = delete;
	CWindowsUdpReceive &operator=(const CWindowsUdpReceive &) = delete;

	~CWindowsUdpReceive()
	{
		if(m_Event == WSA_INVALID_EVENT)
			return;
		// closesocket 已发出取消请求。事件到达前内核仍可能使用地址、缓冲区和 OVERLAPPED。
		if(m_State == EState::PENDING)
		{
			const auto Result = WSAWaitForMultipleEvents(1, &m_Event, TRUE, WSA_INFINITE, FALSE);
			dbg_assert(Result == WSA_WAIT_EVENT_0, "UDP close did not complete");
		}
		WSACloseEvent(m_Event);
	}

	void Start(SOCKET Socket)
	{
		m_Event = WSACreateEvent();
		if(m_Event != WSA_INVALID_EVENT)
			Post(Socket);
	}

	bool Active() const { return m_State != EState::DIRECT; }
	WSAEVENT Event() const { return m_Event; }

	bool Ready()
	{
		if(m_State != EState::PENDING)
			return Active();
		// 仅 WSA_IO_PENDING 允许查询完成位。绝大多数空帧不进入内核，读取结果前仍检查事件。
		const volatile WSAOVERLAPPED *pOperation = &m_Operation;
		if(!HasOverlappedIoCompleted(pOperation) || WSAWaitForMultipleEvents(1, &m_Event, FALSE, 0, FALSE) != WSA_WAIT_EVENT_0)
			return false;
		m_State = EState::COMPLETE;
		return true;
	}

	int Receive(SOCKET Socket, sockaddr_storage &Address, int &Length, unsigned char **ppData)
	{
		if(!Ready())
		{
			WSASetLastError(WSAEWOULDBLOCK);
			return -1;
		}

		DWORD Bytes = 0;
		DWORD Flags = 0;
		int Error = m_State == EState::ERROR_READY ? m_Error : 0;
		if(!Error && !WSAGetOverlappedResult(Socket, &m_Operation, &Bytes, FALSE, &Flags))
		{
			Error = WSAGetLastError();
			if(Error == WSA_IO_INCOMPLETE)
			{
				m_State = EState::PENDING;
				WSASetLastError(WSAEWOULDBLOCK);
				return -1;
			}
		}
		if(!Error && ((Flags & MSG_PARTIAL) || Bytes > PacketSize))
			Error = WSAEMSGSIZE;
		if(!Error && Bytes)
		{
			Address = m_Address;
			Length = m_Length;
			*ppData = reinterpret_cast<unsigned char *>(m_aaData[m_Write]);
			m_Write ^= 1;
		}
		Post(Socket);
		if(Error)
		{
			WSASetLastError(Error);
			return -1;
		}
		return static_cast<int>(Bytes);
	}
};

#endif // CONF_FAMILY_WINDOWS
#endif
