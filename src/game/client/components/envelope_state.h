#ifndef GAME_CLIENT_COMPONENTS_ENVELOPE_STATE_H
#define GAME_CLIENT_COMPONENTS_ENVELOPE_STATE_H

#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/map/render_interfaces.h>
#include <game/map/render_map.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace EnvelopeStateTime
{
	inline std::optional<std::chrono::nanoseconds> OnlineSampleTime(int RoundStartTick, int CurrentTick, int PrevTick, double IntraTick, bool Predicted, int TimeOffsetMillis)
	{
		using namespace std::chrono;
		using CLimits = std::numeric_limits<nanoseconds::rep>;
		constexpr auto NanosPerTick = nanoseconds(seconds(1)) / static_cast<int64_t>(SERVER_TICK_SPEED);
		const int64_t FirstTick = Predicted ? static_cast<int64_t>(CurrentTick) - 1 : PrevTick;
		const double TickRatio = (static_cast<int64_t>(CurrentTick) - FirstTick) * IntraTick;
		const double FractionalCount = (TickRatio * NanosPerTick).count();
		// 以右开区间同时排除 NaN、无穷和不能转换成整数纳秒的值。
		constexpr double MinCount = static_cast<double>(CLimits::min());
		if(!(FractionalCount >= MinCount && FractionalCount < -MinCount))
			return std::nullopt;

		const auto FractionalNanos = static_cast<nanoseconds::rep>(FractionalCount);
		const auto WholeNanos = ((FirstTick - RoundStartTick) * NanosPerTick + milliseconds(TimeOffsetMillis)).count();
		if((FractionalNanos > 0 && WholeNanos > CLimits::max() - FractionalNanos) ||
			(FractionalNanos < 0 && WholeNanos < CLimits::min() - FractionalNanos))
			return std::nullopt;
		return nanoseconds(WholeNanos + FractionalNanos);
	}

	// 快速输入只外推预测角色。旁观和 demo 仍在两份实际快照之间插值。
	inline double MovingQuadSeconds(int RoundStartTick, int CurrentTick, int PrevTick, double IntraTick, bool Predicted, int FastInputMillis)
	{
		const auto Time = OnlineSampleTime(RoundStartTick, CurrentTick, PrevTick, IntraTick, Predicted, Predicted ? FastInputMillis : 0);
		return Time ? std::chrono::duration<double>(*Time).count() : 0.0;
	}

	inline double GhostQuadSeconds(int RoundStartTick, int Tick, double IntraTick)
	{
		// 影子的播放头指向本帧起点，预测 tick 则指向终点。
		return (static_cast<double>(Tick) - RoundStartTick + IntraTick) / static_cast<double>(SERVER_TICK_SPEED);
	}
} // namespace EnvelopeStateTime

class CEnvelopeState : public CComponent, public IEnvelopeEval
{
public:
	CEnvelopeState() = default;
	CEnvelopeState(IMap *pMap, bool OnlineOnly);
	void EnvelopeEval(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels) const override;

	// 离线包络按调用时的本机时钟取样，不能给整次渲染分配公共时刻。
	std::optional<std::chrono::nanoseconds> OnlineSampleTime(int TimeOffsetMillis = 0) const;
	int Sizeof() const override { return sizeof(*this); }

private:
	struct SEnvelope
	{
		int m_Start = 0;
		int m_Count = 0;
		int m_Channels = -1;
		int m_EvaluatedChannels = 0;
		std::chrono::nanoseconds m_Time{};
		ColorRGBA m_Value{};
	};
	mutable std::vector<SEnvelope> m_vEnvelopes;
	int m_EnvelopeStart = 0;
	void EvalAtTime(int EnvelopeIndex, ColorRGBA &Result, size_t Channels,
		std::chrono::nanoseconds Time) const;
	std::shared_ptr<CMapBasedEnvelopePointAccess> m_pEnvelopePoints;
	IMap *m_pMap = nullptr;
	bool m_OnlineOnly = false;
};

#endif
