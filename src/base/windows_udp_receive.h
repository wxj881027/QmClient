#ifndef BASE_WINDOWS_UDP_RECEIVE_H
#define BASE_WINDOWS_UDP_RECEIVE_H

#include "detect.h"

#if defined(CONF_FAMILY_WINDOWS)

#include "dbg.h"
#include "system.h"

#include <winsock2.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <limits>

// 在套接字事件后预留一格给主线程已有的自动复位计时器。计时器和窗口通知只唤醒调用者，
// 不读取报文或派发消息。注入系统调用，便于在不生成桌面键鼠输入的情况下验证等待边界。
template<size_t Capacity, typename TArmTimer, typename TWait>
ENetUdpWake WindowsWaitForUdpInput(WSAEVENT (&aEvents)[Capacity], DWORD EventCount, std::chrono::nanoseconds Timeout,
	HANDLE pTimer, bool NewInputOnly, TArmTimer ArmTimer, TWait Wait)
{
	using namespace std::chrono;
	static_assert(Capacity < MAXIMUM_WAIT_OBJECTS);
	dbg_assert(EventCount < Capacity, "Missing timer slot");
	DWORD WaitCount = EventCount;
	DWORD TimeoutMs = static_cast<DWORD>(std::clamp<int64_t>(duration_cast<milliseconds>(Timeout).count(), 0, std::numeric_limits<int>::max()));
	if(pTimer && Timeout >= nanoseconds(100))
	{
		LARGE_INTEGER Due;
		Due.QuadPart = -(Timeout.count() / 100);
		if(ArmTimer(pTimer, &Due, 0, nullptr, nullptr, FALSE))
		{
			aEvents[WaitCount++] = pTimer;
			// 计时器负责精确唤醒。附加有限超时，避免计时器失效后无限阻塞。
			TimeoutMs = std::max<DWORD>(TimeoutMs, 1);
		}
	}
	// 缺少高精度计时器时，不能把亚毫秒尾段改为整毫秒阻塞。
	if(!TimeoutMs)
		return ENetUdpWake::FALLBACK;
	const auto Wake = Wait(WaitCount, aEvents, TimeoutMs, QS_INPUT, NewInputOnly ? 0 : MWMO_INPUTAVAILABLE);
	if(Wake == WAIT_FAILED)
		return ENetUdpWake::FALLBACK;
	if(Wake == WAIT_TIMEOUT || (WaitCount > EventCount && Wake == WAIT_OBJECT_0 + EventCount))
		return ENetUdpWake::QUIET;
	if(Wake == WAIT_OBJECT_0 + WaitCount)
		return ENetUdpWake::LOCAL_INPUT;
	return ENetUdpWake::READABLE;
}

// 一个地址族独占一条有界接收队列。完成通知可能乱序，只按投递顺序读取队首。
// 主线程照常解包与确认，绘图期间 Winsock 可同时接收连续的快照分片。
template<int PacketSize>
class CWindowsUdpReceive
{
	struct SRequest
	{
		WSAEVENT m_Event = WSA_INVALID_EVENT;
		WSAOVERLAPPED m_Operation{};
		WSABUF m_Buffer{};
		sockaddr_storage m_Address{};
		int m_Length = 0;
		DWORD m_Flags = 0;
		int m_Error = 0;
		bool m_Pending = false;
		char m_aData[PacketSize];

		~SRequest()
		{
			if(m_Event == WSA_INVALID_EVENT)
				return;
			// closesocket 只发出取消请求。每笔未完成的读取都必须等自己的事件到达，
			// 才能释放内核仍可能写入的地址、缓冲区和 OVERLAPPED。
			if(m_Pending)
			{
				const auto Result = WSAWaitForMultipleEvents(1, &m_Event, TRUE, WSA_INFINITE, FALSE);
				dbg_assert(Result == WSA_WAIT_EVENT_0, "UDP close did not complete");
			}
			WSACloseEvent(m_Event);
		}

		bool Post(SOCKET Socket)
		{
			if(m_Event == WSA_INVALID_EVENT)
			{
				m_Event = WSACreateEvent();
				if(m_Event == WSA_INVALID_EVENT)
					return false;
			}
			else if(!WSAResetEvent(m_Event))
				return false;
			m_Operation = {};
			m_Operation.hEvent = m_Event;
			m_Length = sizeof(m_Address);
			m_Flags = 0;
			m_Error = 0;
			m_Buffer = {PacketSize, m_aData};
			if(WSARecvFrom(Socket, &m_Buffer, 1, nullptr, &m_Flags, reinterpret_cast<sockaddr *>(&m_Address), &m_Length, &m_Operation, nullptr) == 0)
				return true;
			const int Error = WSAGetLastError();
			if(Error == WSA_IO_PENDING)
			{
				m_Pending = true;
				return true;
			}
			// 已取走的超长包或连接错误也占一个位置，避免后面的包越过错误。
			if(Error == WSAEMSGSIZE || Error == WSAECONNRESET)
			{
				m_Error = Error;
				return true;
			}
			return false;
		}

		bool Ready()
		{
			if(!m_Pending)
				return true;
			// 空帧只查询队首完成位，取结果前仍等待事件可见。
			const volatile WSAOVERLAPPED *pOperation = &m_Operation;
			if(!HasOverlappedIoCompleted(pOperation) || WSAWaitForMultipleEvents(1, &m_Event, FALSE, 0, FALSE) != WSA_WAIT_EVENT_0)
				return false;
			m_Pending = false;
			return true;
		}
	};

	// 四笔在途读取之外始终保留一格。调用方借用当前包期间，补投绝不会覆盖它。
	static constexpr unsigned DEPTH = 4;
	static constexpr unsigned CAPACITY = DEPTH + 1;
	SRequest m_aQueue[CAPACITY];
	unsigned m_First = 0;
	unsigned m_Count = 0;

	bool Append(SOCKET Socket)
	{
		if(!m_aQueue[(m_First + m_Count) % CAPACITY].Post(Socket))
			return false;
		++m_Count;
		return true;
	}

public:
	CWindowsUdpReceive() = default;
	CWindowsUdpReceive(const CWindowsUdpReceive &) = delete;
	CWindowsUdpReceive &operator=(const CWindowsUdpReceive &) = delete;

	void Start(SOCKET Socket)
	{
		// 重新启用时只补空缺，已有队列和上一包的借用不变。
		while(m_Count < DEPTH)
		{
			if(!Append(Socket))
				break;
		}
	}

	bool Active() const { return m_Count != 0; }
	WSAEVENT Event() const { return m_aQueue[m_First].m_Event; }
	bool Ready() { return Active() && m_aQueue[m_First].Ready(); }

	int Receive(SOCKET Socket, const sockaddr *&pAddress, int &Length, unsigned char *&pData)
	{
		if(!Ready())
		{
			WSASetLastError(WSAEWOULDBLOCK);
			return -1;
		}

		auto &Request = m_aQueue[m_First];
		DWORD Bytes = 0;
		DWORD Flags = 0;
		int Error = Request.m_Error;
		if(!Error && !WSAGetOverlappedResult(Socket, &Request.m_Operation, &Bytes, FALSE, &Flags))
		{
			Error = WSAGetLastError();
			if(Error == WSA_IO_INCOMPLETE)
			{
				Request.m_Pending = true;
				WSASetLastError(WSAEWOULDBLOCK);
				return -1;
			}
		}
		if(!Error && ((Flags & MSG_PARTIAL) || Bytes > PacketSize))
			Error = WSAEMSGSIZE;
		if(!Error && Bytes)
		{
			pAddress = reinterpret_cast<const sockaddr *>(&Request.m_Address);
			Length = Request.m_Length;
			pData = reinterpret_cast<unsigned char *>(Request.m_aData);
		}
		m_First = (m_First + 1) % CAPACITY;
		--m_Count;
		// 每次只补一笔。资源紧张时逐步缩短队列，已投递的数据全部消耗后再退回 recvfrom。
		Append(Socket);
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
