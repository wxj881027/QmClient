/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#ifndef ENGINE_CLIENT_SMOOTH_TIME_H
#define ENGINE_CLIENT_SMOOTH_TIME_H

#include <cstdint>

class CGraph;

class CSmoothTime
{
public:
	enum EAdjustDirection
	{
		ADJUSTDIRECTION_DOWN = 0,
		ADJUSTDIRECTION_UP,
		NUM_ADJUSTDIRECTIONS,
	};

	enum class EUpdateStatus
	{
		STABLE,
		IGNORED_SPIKE,
		UNSTABLE,
	};

private:
	int64_t m_Snap;
	int64_t m_Current;
	int64_t m_Target;
	bool m_SmoothMargin;
	int64_t m_SnapMargin;
	int64_t m_CurrentMargin;
	int64_t m_TargetMargin;

	int m_SpikeCounter;
	float m_aAdjustSpeed[NUM_ADJUSTDIRECTIONS];

public:
	static constexpr bool IsSpike(int TimeLeft) { return TimeLeft < -50; }

	void Init(int64_t Target, int64_t Now);
	void SetAdjustSpeed(EAdjustDirection Direction, float Value);

	int64_t Get(int64_t Now) const;
	int64_t GetWithoutMargin(int64_t Now) const;
	int64_t AppliedMargin(int64_t Now) const;
	bool SmoothMargin() const { return m_SmoothMargin; }
	EUpdateStatus Update(CGraph *pGraph, int64_t Target, int TimeLeft, EAdjustDirection AdjustDirection, int64_t Now);

	int64_t UpdateMargin(int64_t Margin, int64_t Now, bool Smooth);
};

#endif
