#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_QUEUE_ROTATION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_QUEUE_ROTATION_H

#include <chrono>
#include <optional>

class CQmSkinQueueRotation
{
	using TTime = std::chrono::nanoseconds;
	std::optional<TTime> m_LastUpdate;
	TTime m_Elapsed{};
	TTime m_Interval{};
	bool m_NeedsApply = false;

public:
	enum class EAction
	{
		NONE,
		APPLY,
		RANDOM_START,
	};

	void Reset() { *this = {}; }
	void RequestApply() { m_NeedsApply = true; }

	void Selected(TTime Now, int IntervalMs)
	{
		m_LastUpdate = Now;
		m_Elapsed = TTime::zero();
		m_Interval = std::chrono::milliseconds(IntervalMs);
		m_NeedsApply = false;
	}

	// 列表更新只校正当前项。进图、重新启用或空队列恢复后，才重新选择起点。
	EAction Advance(TTime Now, bool Enabled, int IntervalMs, int Count, int &Index, bool RandomStart)
	{
		if(!Enabled || Count <= 0)
		{
			Reset();
			return EAction::NONE;
		}
		if(Index < 0 || Index >= Count)
		{
			Index = 0;
			RequestApply();
		}
		if(!m_LastUpdate)
		{
			Selected(Now, IntervalMs);
			return RandomStart ? EAction::RANDOM_START : EAction::APPLY;
		}
		const auto Interval = std::chrono::milliseconds(IntervalMs);
		if(Interval != m_Interval || Now < *m_LastUpdate)
			m_Elapsed = TTime::zero();
		else if(IntervalMs > 0)
			m_Elapsed += Now - *m_LastUpdate;
		m_Interval = Interval;
		m_LastUpdate = Now;
		if(IntervalMs > 0 && m_Elapsed >= Interval)
		{
			const auto Steps = m_Elapsed / Interval;
			m_Elapsed -= Interval * Steps;
			Index = (Index + static_cast<int>(Steps % Count)) % Count;
			RequestApply();
		}
		if(!m_NeedsApply)
			return EAction::NONE;
		m_NeedsApply = false;
		return EAction::APPLY;
	}
};

#endif
