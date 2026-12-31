#ifndef GAME_CLIENT_PREDICTION_EVENT_QUEUE_H
#define GAME_CLIENT_PREDICTION_EVENT_QUEUE_H

#include "tick_shift.h"

#include <game/client/components/qmclient/collision_position.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

// 服务器只发爆炸位置，练习世界还能区分同一发炮弹撞人和撞墙产生的两次爆炸。
enum class EExplosionOrigin : uint8_t
{
	DEFAULT,
	PRACTICE_CHARACTER,
	PRACTICE_WALL,
};

class CPredictedEvent
{
public:
	int m_EventId;
	vec2 m_Pos; // 网络事件的位置使用整数坐标。
	int m_Id; // 用于合并重复事件。
	int m_Tick;

	int m_ExtraInfo;
	int m_VisualOwner = -1; // 仅供渲染取透明度，事件标识仍用于去重。
	int m_HammerFire = -1; // 挥锤与各目标命中共享的按下计数，-1 表示没有按键边沿。
	bool m_Handled = false;
	bool m_ServerConfirmed = false;
	EExplosionOrigin m_ExplosionOrigin = EExplosionOrigin::DEFAULT;

	CPredictedEvent(int EventId, vec2 Pos, int Id, int Tick, int ExtraInfo = -1) :
		m_EventId(EventId), m_Pos(Pos), m_Id(Id), m_Tick(Tick), m_ExtraInfo(ExtraInfo)
	{
		// 无效位置保留为无效值，不能通过截断转换生成可参与匹配的事件。
		if(HasValidPosition())
			m_Pos = vec2(static_cast<int>(Pos.x), static_cast<int>(Pos.y));
	}

	bool HasValidPosition() const { return QmCollision::CanRoundPosition(m_Pos); }
};

// 事件按首次出现的顺序播放。同一拍的回滚、服务器修正和练习跳转都可能打乱事件时间，
// 不能按 tick 重新排序，也不能用最后一项的时间代表整条队列。
class CPredictedEventQueue
{
	friend class CGameWorld;
	static constexpr int64_t NEVER = std::numeric_limits<int64_t>::max();

	struct SWindow
	{
		int64_t m_OldestHandled = NEVER;
		int64_t m_NextDue = NEVER;
		int m_LastTick = std::numeric_limits<int>::min();
		bool m_Ordered = true;
		size_t m_FirstPending = std::numeric_limits<size_t>::max();

		void Add(const CPredictedEvent &Event, size_t Offset)
		{
			m_Ordered = m_Ordered && Event.m_Tick >= m_LastTick;
			m_LastTick = Event.m_Tick;
			if(Event.m_Handled)
				m_OldestHandled = std::min<int64_t>(m_OldestHandled, Event.m_Tick);
			else
			{
				m_FirstPending = std::min(m_FirstPending, Offset);
				m_NextDue = std::min<int64_t>(m_NextDue, Event.m_Tick);
			}
		}
	};

	std::vector<CPredictedEvent> m_vEvents;
	uint64_t m_Revision = 0;
	// 追加和正常播放只推进队列。丢弃、改写或替换历史会让已经确认的播放依据失效。
	uint64_t m_HistoryRevision = 0;
	mutable SWindow m_Window;
	mutable bool m_Dirty = false;

	[[nodiscard]] bool TryAppend(const CPredictedEvent &Event) noexcept
	{
		try
		{
			return Append(Event);
		}
		catch(...)
		{
			// 事件是值数据；扩容失败只丢弃本次记录，保留已有队列供后续帧使用。
			return false;
		}
	}

	void Changed(bool Timing = true)
	{
		++m_Revision;
		++m_HistoryRevision;
		m_Dirty |= Timing;
	}

	void Refresh() const
	{
		if(!m_Dirty)
			return;
		m_Window = {};
		for(size_t i = 0; i < m_vEvents.size(); ++i)
			m_Window.Add(m_vEvents[i], i);
		m_Dirty = false;
	}

	// 回滚重演通常只会命中队尾几拍。服务器校正或练习重排打乱时间时仍按原始顺序匹配。
	template<typename F>
	CPredictedEvent *FindSince(int64_t FirstTick, F &&Match)
	{
		auto Begin = m_vEvents.begin();
		if(m_vEvents.size() >= 16)
		{
			Refresh();
			if(m_Window.m_Ordered)
				Begin = std::lower_bound(Begin, m_vEvents.end(), FirstTick, [](const auto &Event, int64_t Tick) { return Event.m_Tick < Tick; });
		}
		const auto It = std::find_if(Begin, m_vEvents.end(), Match);
		return It == m_vEvents.end() ? nullptr : &*It;
	}

	void CopiedFrom(const CPredictedEventQueue &Other)
	{
		++m_Revision;
		++m_HistoryRevision;
		m_Window = Other.m_Window;
		m_Dirty = Other.m_Dirty;
	}

	static int64_t Cutoff(int Tick, int TickSpeed)
	{
		return static_cast<int64_t>(Tick) - 3LL * TickSpeed;
	}

	template<bool Play, typename F>
	void Consume(int Tick, int TickSpeed, F &&Handle)
	{
		Refresh();
		const int64_t Before = Cutoff(Tick, TickSpeed);
		const bool Prune = m_Window.m_OldestHandled < Before;
		if(!Prune && (!Play || m_Window.m_NextDue > Tick))
			return;

		// 一般只走到期的未播后缀。首次到期或确认改变时间后再整理旧历史。
		SWindow Next;
		size_t Write = 0;
		if(!Prune)
		{
			Write = m_Window.m_FirstPending;
			Next.m_OldestHandled = m_Window.m_OldestHandled;
			Next.m_Ordered = m_Window.m_Ordered;
			if(Write)
				Next.m_LastTick = m_vEvents[Write - 1].m_Tick;
		}
		++m_Revision;
		m_Dirty = true;
		for(size_t Read = Write; Read < m_vEvents.size(); ++Read)
		{
			auto &Event = m_vEvents[Read];
			if(Event.m_Handled)
			{
				if(Event.m_Tick < Before)
					continue;
			}
			else if constexpr(Play)
			{
				if(Event.m_Tick <= Tick)
				{
					if(!Handle(std::as_const(Event)))
						continue;
					// 很晚才到的事件也只播一次，下一轮才允许淘汰本次的确认依据。
					Event.m_Handled = true;
				}
			}
			Next.Add(Event, Write);
			if(Write != Read)
				m_vEvents[Write] = Event;
			++Write;
		}
		if(Write != m_vEvents.size())
			++m_HistoryRevision;
		m_vEvents.erase(m_vEvents.begin() + Write, m_vEvents.end());
		m_Window = Next;
		m_Dirty = false;
	}

public:
	CPredictedEventQueue() = default;
	CPredictedEventQueue(std::initializer_list<CPredictedEvent> Events)
	{
		m_vEvents.reserve(Events.size());
		for(const auto &Event : Events)
			Append(Event);
	}
	CPredictedEventQueue(const CPredictedEventQueue &) = delete;
	CPredictedEventQueue &operator=(const CPredictedEventQueue &) = delete;

	const std::vector<CPredictedEvent> &Entries() const { return m_vEvents; }

	void CopyFrom(const CPredictedEventQueue &Other)
	{
		if(this != &Other)
		{
			m_vEvents = Other.m_vEvents;
			CopiedFrom(Other);
		}
	}

	void Swap(CPredictedEventQueue &Other) noexcept
	{
		m_vEvents.swap(Other.m_vEvents);
		std::swap(m_Window, Other.m_Window);
		std::swap(m_Dirty, Other.m_Dirty);
		++m_Revision;
		++Other.m_Revision;
		++m_HistoryRevision;
		++Other.m_HistoryRevision;
	}

	void Clear()
	{
		if(m_vEvents.empty())
			return;
		m_vEvents.clear();
		m_Window = {};
		m_Dirty = false;
		++m_Revision;
		++m_HistoryRevision;
	}

	bool Append(const CPredictedEvent &Event)
	{
		if(!Event.HasValidPosition())
			return false;
		m_vEvents.push_back(Event);
		++m_Revision;
		if(!m_Dirty)
			m_Window.Add(m_vEvents.back(), m_vEvents.size() - 1);
		return true;
	}

	bool HasDue(int Tick) const
	{
		Refresh();
		return m_Window.m_NextDue <= Tick;
	}

	bool CanResume(int Tick, int TickSpeed) const
	{
		Refresh();
		return m_Window.m_NextDue == NEVER && m_Window.m_OldestHandled >= Cutoff(Tick, TickSpeed);
	}

	void Prune(int Tick, int TickSpeed)
	{
		Consume<false>(Tick, TickSpeed, nullptr);
	}

	template<typename F>
	void Process(int Tick, int TickSpeed, F &&Handle)
	{
		Consume<true>(Tick, TickSpeed, std::forward<F>(Handle));
	}

	void DropThrough(int BarrierTick)
	{
		if(std::erase_if(m_vEvents, [BarrierTick](const auto &Event) { return Event.m_Tick <= BarrierTick; }))
			Changed();
	}

	// 暂停时与整个练习世界一起检查，再整体提交。失败不能留下平移了一半的时间轴。
	bool ShiftTicks(int64_t Delta, QmTickShift::EMode Mode)
	{
		if(!Delta || m_vEvents.empty())
			return true;
		for(const auto &Event : m_vEvents)
			if(!QmTickShift::CanShift(Event.m_Tick, Delta))
				return false;
		if(Mode == QmTickShift::EMode::COMMIT)
		{
			for(auto &Event : m_vEvents)
				Event.m_Tick = static_cast<int>(Event.m_Tick + Delta);
			Changed();
		}
		return true;
	}
};

#endif
