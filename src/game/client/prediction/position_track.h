#ifndef GAME_CLIENT_PREDICTION_POSITION_TRACK_H
#define GAME_CLIENT_PREDICTION_POSITION_TRACK_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cstdint>

// 同一角色的位置与 tick 一同读写。每个样本保留原始 tick，跨过环尾或模拟跳帧时不会拼接两段轨迹。
class CPositionTrack
{
public:
	struct SSample
	{
		vec2 m_Pos;
		int m_Tick;
	};
	struct SMotion
	{
		vec2 m_Direction;
		float m_Distance;
		float m_Variance;
		vec2 m_Min;
		vec2 m_Max;
	};

private:
	static constexpr int CAPACITY = 200;
	std::array<SSample, CAPACITY> m_aSamples{};

	static int Slot(int64_t Tick)
	{
		const int Index = static_cast<int>(Tick % CAPACITY);
		return Index < 0 ? Index + CAPACITY : Index;
	}

public:
	void Reset(vec2 Pos) { m_aSamples.fill({Pos, 0}); }
	void Record(int Tick, vec2 Pos) { m_aSamples[Slot(Tick)] = {Pos, Tick}; }
	const SSample &At(int64_t Tick) const { return m_aSamples[Slot(Tick)]; }

	bool Motion(int Start, int End, SMotion &Out) const
	{
		if(Start <= 0 || End < Start || static_cast<int64_t>(End) - Start >= CAPACITY || At(Start).m_Tick != Start || At(Start - 1).m_Tick != Start - 1)
			return false;

		const int64_t First = std::max<int64_t>(1, 2LL * Start - End);
		vec2 Sum(0, 0);
		float Distance = 0;
		struct SDirection
		{
			float m_X, m_Y;
		};
		SDirection aDirections[CAPACITY];
		int Count = 0;
		const SSample *pPrevious = &At(First - 1);
		for(int64_t Tick = First; Tick <= Start; ++Tick)
		{
			const SSample &Now = At(Tick);
			if(Now.m_Tick == Tick && pPrevious->m_Tick == Tick - 1)
			{
				const vec2 Delta = Now.m_Pos - pPrevious->m_Pos;
				const float Length = length(Delta);
				Sum += Delta;
				Distance += Length;
				// 与 normalize 的零向量和乘倒数规则一致。每个槽至多匹配一次。
				const vec2 Direction = Length == 0.0f ? vec2(0, 0) : Delta * (1.0f / Length);
				aDirections[Count++] = {Direction.x, Direction.y};
			}
			pPrevious = &Now;
		}
		if(Count == 0 || Distance <= 0)
			return false;

		Out.m_Distance = Distance;
		Out.m_Direction = normalize(Sum / Count);
		Out.m_Variance = 0;
		if(length(Out.m_Direction) > 0.0f)
		{
			for(int i = 0; i < Count; ++i)
			{
				const vec2 Diff = vec2(aDirections[i].m_X, aDirections[i].m_Y) - Out.m_Direction;
				Out.m_Variance += dot(Diff, Diff);
			}
			Out.m_Variance /= Count;
		}

		// 前一格已验证存在，按原来的时间顺序求预测区间的边界。
		Out.m_Min = Out.m_Max = At(Start - 1).m_Pos;
		for(int64_t Tick = Start; Tick <= End; ++Tick)
		{
			const auto &Sample = At(Tick);
			if(Sample.m_Tick != Tick)
				continue;
			Out.m_Max.x = std::max(Sample.m_Pos.x, Out.m_Max.x);
			Out.m_Max.y = std::max(Sample.m_Pos.y, Out.m_Max.y);
			Out.m_Min.x = std::min(Sample.m_Pos.x, Out.m_Min.x);
			Out.m_Min.y = std::min(Sample.m_Pos.y, Out.m_Min.y);
		}
		return true;
	}
};

#endif
