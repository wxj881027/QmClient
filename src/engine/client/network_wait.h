#ifndef ENGINE_CLIENT_NETWORK_WAIT_H
#define ENGINE_CLIENT_NETWORK_WAIT_H

#include <base/system.h>

#include <engine/shared/network.h>
#include <engine/shared/qm_loading_frame_budget.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <limits>
#include <utility>

// 收包预算和等待使用同一个时间窗口。等待只传递一次有包提示，不保存套接字或数据指针。
class CNetworkWait
{
	using TTime = std::chrono::nanoseconds;
	TTime m_LoadingStart{};
	TTime m_LoadingEnd{};
	TTime m_LoadingBudget{};
	TTime m_LoadingSpent{};
	bool m_ReadWake = false;

public:
	// Win32 在同一队列里分别报告“已有”和“刚新增”的输入类型。残留的同一条提示只唤醒一次，
	// 即使类型未变，新到的移动或按键依旧必须立即唤醒。SDL 自己的队列独立检查。
	class CInputHint
	{
		uint32_t m_Observed = 0;

	public:
		bool Observe(uint32_t Pending, uint32_t Added)
		{
			const uint32_t New = Pending & (Added | ~m_Observed);
			m_Observed = Pending;
			return New != 0;
		}

		bool NewInputOnly() const { return m_Observed != 0; }
	};

	struct SConnection
	{
		bool m_Open;
		bool m_Buffered;
	};

	struct SState
	{
		SConnection m_Main;
		SConnection m_Dummy;
		bool m_DummyConnected;
		bool m_DummyConnecting;
		bool m_Loading;
		bool m_WriterPaused;
		bool m_ContactPending = false;
	};

	struct SReaders
	{
		bool m_Main;
		bool m_Dummy;
		bool m_Contact;
	};

	// 调速中的预测时钟可能先于等速估算跨过发送边界。只在确实会越界时查找更早的
	// 唤醒时刻，绝不延后原本的渲染、网络或等速截止时间。
	template<typename TClock>
	static int64_t PredictionDeadline(int64_t Start, int64_t Deadline, int64_t TickStart, TClock &&Predicted)
	{
		if(Start >= Deadline)
			return Deadline;
		const int64_t Current = Predicted(Start);
		if(Current >= TickStart)
			return Start;
		int64_t Upper = Start + std::min(Deadline - Start, TickStart - Current);
		if(Predicted(Upper) <= TickStart)
			return Upper;
		while(Upper - Start > 1)
		{
			const int64_t Mid = Start + (Upper - Start) / 2;
			if(Predicted(Mid) >= TickStart)
				Upper = Mid;
			else
				Start = Mid;
		}
		return Upper;
	}

	TTime BeginPump(TTime Now, bool Loading, int DisplayRate, TTime OnlineBudget)
	{
		if(!Loading)
		{
			m_LoadingEnd = {};
			return OnlineBudget;
		}
		const auto Budget = QmLoadingFrameBudget(DisplayRate);
		if(m_LoadingEnd == TTime::zero() || Now - m_LoadingStart >= Budget.m_Frame)
		{
			m_LoadingStart = Now;
			m_LoadingSpent = {};
		}
		m_LoadingEnd = m_LoadingStart + Budget.m_Frame;
		m_LoadingBudget = Budget.m_Network;
		return std::max(TTime::zero(), m_LoadingBudget - m_LoadingSpent);
	}

	struct SPumpResult
	{
		int m_Chunks;
		int m_NextFirst;
		unsigned m_Drained = 0;

		// 预算耗尽、写盘暂停和读取失败均不能证明回复已经收空。
		bool Drained(int Conn) const { return (m_Drained & (1u << Conn)) != 0; }
	};

	// 正常流量仍按轮转顺序排空各连接。积压时为尚未轮到的连接同时保留时间和块数，
	// 空闲连接只探测一次。连续跳过控制包的连接也服从时间片，并可在其他连接之后接着读取。
	template<int Connections, typename TClock, typename TReceive>
	static SPumpResult PumpConnections(int First, TTime Start, TTime Budget, int MaxChunks, TClock &&Clock, TReceive &&Receive)
	{
		static_assert(Connections > 0 && Connections < std::numeric_limits<unsigned>::digits);
		SPumpResult Result{0, (First + 1) % Connections};
		if(Budget <= TTime::zero() || MaxChunks <= 0)
			return Result;

		const TTime Deadline = Start + Budget;
		TTime Now = Start;
		CNetClient::CReceiveTurn aTurns[Connections];
		unsigned Active = (1u << Connections) - 1;
		while(Active)
		{
			int Waiting = std::popcount(Active);
			for(int Offset = 0; Offset < Connections; ++Offset)
			{
				const int Conn = (First + Offset) % Connections;
				const unsigned Bit = 1u << Conn;
				if(!(Active & Bit))
					continue;

				const int ChunkEnd = Result.m_Chunks + std::max(1, (MaxChunks - Result.m_Chunks) / Waiting);
				const TTime SliceEnd = Now + (Deadline - Now) / Waiting;
				--Waiting;
				do
				{
					const auto Status = Receive(Conn, SliceEnd, aTurns[Conn]);
					if(Status == CNetClient::EReceive::CHUNK)
						++Result.m_Chunks;
					else if(Status != CNetClient::EReceive::YIELDED)
					{
						if(Status == CNetClient::EReceive::DRAINED)
							Result.m_Drained |= Bit;
						Active &= ~Bit;
						if(!Active)
							return Result;
					}

					// 即使这次只处理了控制包也要计时。单个操作不可中断，若它已耗尽预算，
					// 下一轮从还没轮到的连接开始，避免同一条繁忙连接连续排在它前面。
					Now = Clock();
					if(Now >= Deadline || Result.m_Chunks >= MaxChunks)
					{
						if(Waiting)
							Result.m_NextFirst = (Conn + 1) % Connections;
						return Result;
					}
					if(Status != CNetClient::EReceive::CHUNK)
						break;
				} while(Result.m_Chunks < ChunkEnd && Now < SliceEnd);
			}
		}
		return Result;
	}

	void AccountLoading(TTime Elapsed) { m_LoadingSpent += Elapsed; }
	bool ConsumeReadWake() { return std::exchange(m_ReadWake, false); }

	template<typename TClock, typename TPendingInput, typename TRead, typename TSleep>
	void Wait(TTime Start, TTime Deadline, const SState &State, TClock &&Clock, TPendingInput &&PendingInput, TRead &&Read, TSleep &&SleepFor)
	{
		using namespace std::chrono_literals;
		if(Start >= Deadline)
			return;

		// 加载预算用完时，未读包要到下一窗口才能消费。写盘积压只暂停主号。
		const bool Paused = State.m_Loading && m_LoadingEnd > Start && m_LoadingSpent >= m_LoadingBudget;
		const SReaders Readers{
			!Paused && !State.m_WriterPaused && State.m_Main.m_Open,
			!Paused && State.m_Dummy.m_Open && (State.m_DummyConnected || State.m_DummyConnecting),
			!Paused && State.m_ContactPending};
		if((Readers.m_Main && State.m_Main.m_Buffered) || (Readers.m_Dummy && State.m_Dummy.m_Buffered))
		{
			m_ReadWake = true;
			return;
		}

		if(PendingInput())
			return;
		if(Paused)
			Deadline = std::min(Deadline, m_LoadingEnd);
		if(State.m_WriterPaused)
			Deadline = std::min(Deadline, Start + 1ms);

		TTime Now = Clock();
		if(!Readers.m_Main && !Readers.m_Dummy && !Readers.m_Contact)
		{
			if(Deadline > Now)
				SleepFor(std::min(Deadline - Now, TTime(1ms)));
			return;
		}

		// 系统消息和 SDL 自身的队列并不等价。即便平台支持键鼠唤醒也保留原来的检查和尾段余量。
		// 这里只看就绪状态，事件仍全部由输入阶段按原顺序读取。
		bool WatchInput = true;
		TTime CheckInputAt = Start + 250us;
		while(Now < Deadline)
		{
			if(Now >= CheckInputAt)
			{
				if(PendingInput())
					return;
				CheckInputAt = Now + 250us;
			}
			auto Slice = std::clamp(Deadline - Now - 500us, 0ns, TTime(1ms));
#if defined(CONF_FAMILY_WINDOWS)
			// 旧的 Winsock 等待会把不足一毫秒的尾段截断成轮询。改用计时器后不能跨过
			// 下一次 SDL 检查，手柄和后台推送的 SDL 事件未必能唤醒窗口消息队列。
			if(WatchInput && Slice < 1ms)
				Slice = std::min(Slice, CheckInputAt - Now);
#endif
			const auto Wake = Read(Readers, Slice, WatchInput);
			if(Wake == ENetUdpWake::READABLE)
			{
				m_ReadWake = true;
				return;
			}
			if(Wake == ENetUdpWake::LOCAL_INPUT || Wake == ENetUdpWake::FALLBACK)
			{
				if(PendingInput())
					return;
				// 系统也可能为非输入通知唤醒。遇到空唤醒或平台等待失败，本轮回退普通网络等待。
				WatchInput = false;
			}
			Now = Clock();
		}
	}
};

#endif
