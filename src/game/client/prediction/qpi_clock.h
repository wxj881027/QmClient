#ifndef GAME_CLIENT_PREDICTION_QPI_CLOCK_H
#define GAME_CLIENT_PREDICTION_QPI_CLOCK_H

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// 保存与服务器可直接比较的量。位置为地图单位，速度为协议定点数，钩点和冻结状态独立比较。
struct SQpiOutcome
{
	int m_X;
	int m_Y;
	int m_VelX;
	int m_VelY;
	int m_HookState;
	int m_HookedPlayer;
	int m_HookX;
	int m_HookY;
	bool m_Frozen;
	bool m_LiveFrozen;
	bool operator==(const SQpiOutcome &) const = default;

	static SQpiOutcome Read(const CNetObj_CharacterCore &Core, bool Frozen, bool LiveFrozen)
	{
		return {Core.m_X, Core.m_Y, Core.m_VelX, Core.m_VelY, Core.m_HookState, Core.m_HookedPlayer,
			Core.m_HookX, Core.m_HookY, Frozen, LiveFrozen};
	}

	float Difference(const SQpiOutcome &Other, bool CompareFreeze) const
	{
		if(m_HookState != Other.m_HookState || m_HookedPlayer != Other.m_HookedPlayer ||
			(CompareFreeze && (m_Frozen != Other.m_Frozen || m_LiveFrozen != Other.m_LiveFrozen)))
			return 1.0f;

		// 先用宽整数计算协议坐标差，极端坐标相差一个单位时也不能在转浮点时被抹掉。
		const auto Delta = [](int A, int B) { return std::abs(static_cast<float>(static_cast<int64_t>(A) - B)); };
		const float Position = std::max(Delta(m_X, Other.m_X), Delta(m_Y, Other.m_Y)) / 14.0f;
		const float Velocity = std::max(Delta(m_VelX, Other.m_VelX), Delta(m_VelY, Other.m_VelY)) / (8.0f * 256.0f);
		const float Hook = m_HookState > 0 && m_HookedPlayer < 0 ?
					   std::max(Delta(m_HookX, Other.m_HookX), Delta(m_HookY, Other.m_HookY)) / 32.0f :
					   0.0f;
		return std::min(1.0f, std::max({Position, Velocity, Hook}));
	}
};

// 网络发包时钟由引擎维护。此处只选取相邻两条真实物理轨迹的显示时刻，绝不改变输入 tick。
class CQpiClock
{
	struct SEntry
	{
		SQpiOutcome m_Outcome{};
		int m_Tick = -1;
	};
	static constexpr int CAPACITY = 2 * SERVER_TICK_SPEED;
	std::array<SEntry, CAPACITY> m_aHistory{};
	int m_Slot = -1;
	int m_LocalId = -1;
	int m_Snapshot = -1;
	int m_LastTiming = -1;
	int m_Predicted = -1;
	float m_Correction = 0.0f;
	float m_ArrivalRisk = 0.0f;
	float m_Divergence = 0.0f;
	float m_StartLead = 1.0f;
	float m_EndLead = 1.0f;

public:
	void Reset()
	{
		if(m_Slot >= 0)
			*this = {};
	}

	void Bind(int Slot, int LocalId, int Snapshot)
	{
		if(m_Slot != Slot || m_LocalId != LocalId || Snapshot < m_Snapshot || (int64_t)Snapshot - m_Snapshot >= CAPACITY)
		{
			Reset();
			m_Slot = Slot;
			m_LocalId = LocalId;
			m_Snapshot = Snapshot > 0 ? Snapshot - 1 : -1;
		}
	}

	void Record(int Tick, const SQpiOutcome &Outcome)
	{
		if(Tick <= m_Snapshot || (int64_t)Tick - m_Snapshot >= CAPACITY)
			return;
		auto &Entry = m_aHistory[Tick % CAPACITY];
		// 同一 tick 收到更晚的消息后会重预测，不能用校正过的结果覆盖首次预测。
		if(Entry.m_Tick != Tick)
			Entry = {Outcome, Tick};
	}

	bool Confirm(int Tick, const SQpiOutcome &Outcome, bool HasFreeze)
	{
		if(Tick <= m_Snapshot)
			return false;
		m_Snapshot = Tick;
		const auto &Entry = m_aHistory[Tick % CAPACITY];
		if(Entry.m_Tick != Tick)
			return false;
		const float Error = Outcome.Difference(Entry.m_Outcome, HasFreeze);
		m_Correction = std::max(Error, m_Correction * 0.90f);
		return true;
	}

	void ObserveArrival(int Slot, int Tick, int TimeLeftMs)
	{
		if(Slot != m_Slot || Tick <= m_LastTiming)
			return;
		m_LastTiming = Tick;
		// 收到过晚或只剩少量余量时，先收敛不确定的画面外推。网络余量仍由独立的控制器决定。
		const float Risk = std::clamp((4.0f - (float)TimeLeftMs) / 4.0f, 0.0f, 1.0f);
		m_ArrivalRisk = std::max(Risk, m_ArrivalRisk * 0.85f);
	}

	void Publish(int Tick, float Divergence)
	{
		if(Tick < m_Predicted)
			return;
		// 已显示区间的两个端点固定不动，避免在同一 tick 内甩钩重演让画面倒退。
		Divergence = std::clamp(Divergence, 0.0f, 1.0f);
		if(Tick == m_Predicted)
		{
			m_Divergence = std::max(m_Divergence, Divergence);
			return;
		}
		m_StartLead = m_EndLead;
		m_Predicted = Tick;
		m_Divergence = std::max(m_Divergence * 0.75f, Divergence);
		if((int64_t)Tick - m_LastTiming > SERVER_TICK_SPEED)
			m_ArrivalRisk = 0.0f;
		const float Risk = std::max({m_Correction, m_ArrivalRisk * 0.75f, m_Divergence * (0.30f + 0.70f * m_ArrivalRisk)});
		const float Desired = 1.0f - 0.75f * Risk;
		m_EndLead = std::clamp(Desired, m_StartLead - 0.125f, m_StartLead + 0.025f);
	}

	float Lead(float Intra) const
	{
		return m_StartLead + (m_EndLead - m_StartLead) * std::clamp(Intra, 0.0f, 1.0f);
	}
};

#endif
