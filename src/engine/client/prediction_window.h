#ifndef ENGINE_CLIENT_PREDICTION_WINDOW_H
#define ENGINE_CLIENT_PREDICTION_WINDOW_H

#include <base/time.h>

#include <engine/shared/protocol.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

// 一次采样同时确定游戏和预测时间。保留带符号的真实时间差，显示进度单独受限。
struct SPredictionWindow
{
	static_assert(time_freq() % SERVER_TICK_SPEED == 0);
	static constexpr int64_t TICK = time_freq() / SERVER_TICK_SPEED;

	struct SPoint
	{
		int m_Tick;
		float m_Intra;
	};

	int64_t m_At;
	int64_t m_Game;
	int64_t m_Predicted;

	float LeadMs() const
	{
		return static_cast<float>((m_Predicted - m_Game) * 1000.0) / static_cast<float>(time_freq());
	}

	// 本地角色已经看到的进度不会因微小校时后退。同一轮平滑和解冻也要沿用这个上界。
	SPredictionWindow Presented(int Tick, float Intra) const
	{
		if(Tick <= 0)
			return *this;
		const int64_t Published = static_cast<int64_t>(Tick - 1) * TICK + static_cast<int64_t>(Intra * TICK);
		return {m_At, m_Game, std::max(Published, m_Predicted)};
	}

	float Lag(float Amount, int MaxLagTicks) const
	{
		const int64_t Span = std::clamp<int64_t>(m_Predicted - m_Game, 0, std::max(0, MaxLagTicks) * TICK);
		return (Span / static_cast<float>(TICK)) * (1.0f - std::clamp(Amount, 0.0f, 1.0f));
	}

	// 以当前已发布区间为原点取整，避免把长时间运行的绝对 tick 转为浮点。
	static SPoint Delayed(int Tick, float Intra, float Offset)
	{
		const float Relative = Intra + std::min(Offset, 0.0f);
		const int Before = static_cast<int>(std::min(0.0f, std::floor(Relative)));
		return {Tick + Before, Relative - Before};
	}

	SPoint Sample(float Amount, int MaxLagTicks = std::numeric_limits<int>::max()) const
	{
		// 游戏时间超前时区间退化为预测端点，不把反向区间交给 clamp。
		const int64_t End = std::clamp<int64_t>(m_Predicted, 0, (std::numeric_limits<int>::max() - 1LL) * TICK);
		const int64_t Start = std::clamp(m_Game, std::max<int64_t>(0, End - std::max(0, MaxLagTicks) * TICK), End);
		int64_t At = End;
		if(Amount < 1.0f)
			At = Amount > 0.0f ? Start + static_cast<int64_t>(Amount * static_cast<double>(End - Start)) : Start;
		return {static_cast<int>(At / TICK) + 1, (At % TICK) / static_cast<float>(TICK)};
	}

	int ProjectileTick(int Predicted, int Game, int LimitMs, int Percent) const
	{
		if((LimitMs == 0 && Percent >= 100) || Predicted <= Game)
			return Predicted;
		// 与旧的弹道延迟设置一致，先取整毫秒，再按完整拍数应用比例。
		const int64_t Ms = static_cast<int64_t>(LeadMs());
		const int Lead = static_cast<int>(std::clamp<int64_t>(Ms * SERVER_TICK_SPEED / 1000, 0, std::numeric_limits<int>::max()));
		const int64_t Removed = LimitMs ? LimitMs * SERVER_TICK_SPEED / 1000 : static_cast<int64_t>(std::floor(Lead * (1.0f - Percent / 100.0f)));
		const int Lag = static_cast<int>(std::min<int64_t>(Lead - 1, Removed));
		return Lag <= 0 ? Predicted : std::max(Game + 1, Predicted - Lag);
	}
};

#endif
