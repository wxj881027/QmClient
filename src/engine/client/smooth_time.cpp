/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "smooth_time.h"

#include "graph.h"

#include <base/time.h>

#include <algorithm>
#include <cstdlib>

void CSmoothTime::Init(int64_t Target, int64_t Now)
{
	m_Snap = Now;
	m_Current = Target;
	m_Target = Target;
	m_SmoothMargin = false;
	m_SpikeCounter = 0;
	m_aAdjustSpeed[ADJUSTDIRECTION_DOWN] = 0.3f;
	m_aAdjustSpeed[ADJUSTDIRECTION_UP] = 0.3f;

	// TClient
	m_SnapMargin = m_Snap;
	m_CurrentMargin = 0;
	m_TargetMargin = 0;
}

void CSmoothTime::SetAdjustSpeed(EAdjustDirection Direction, float Value)
{
	m_aAdjustSpeed[Direction] = Value;
}

int64_t CSmoothTime::Get(int64_t Now) const
{
	return GetWithoutMargin(Now) + AppliedMargin(Now);
}

int64_t CSmoothTime::AppliedMargin(int64_t Now) const
{
	const int64_t Diff = m_TargetMargin - m_CurrentMargin;
	if(!Diff || Now <= m_SnapMargin)
		return m_CurrentMargin;
	const int64_t Elapsed = Now - m_SnapMargin;
	const float Progress = std::min(Elapsed / static_cast<float>(time_freq()), 1.0f);
	const int64_t Limit = std::max(static_cast<int64_t>(Progress * std::abs(Diff)), 1 + Elapsed / 100);
	return m_CurrentMargin + std::clamp(Diff, -Limit, Limit);
}

int64_t CSmoothTime::GetWithoutMargin(int64_t Now) const
{
	const int64_t Elapsed = Now - m_Snap;
	const int64_t Delta = m_Target - m_Current;
	const int64_t Current = m_Current + Elapsed;
	if(!Delta || !Elapsed)
		return Current;
	const float Speed = m_aAdjustSpeed[Delta > 0 ? ADJUSTDIRECTION_UP : ADJUSTDIRECTION_DOWN];
	const float Progress = std::min(Elapsed / static_cast<float>(time_freq()) * Speed, 1.0f);
	return Current + static_cast<int64_t>(Delta * Progress);
}

CSmoothTime::EUpdateStatus CSmoothTime::Update(CGraph *pGraph, int64_t Target, int TimeLeft, EAdjustDirection AdjustDirection, int64_t Now)
{
	bool UpdateTimer = true;
	EUpdateStatus UpdateStatus = EUpdateStatus::STABLE;
	float NextSpeed = m_aAdjustSpeed[AdjustDirection];

	if(TimeLeft < 0)
	{
		const bool Spike = IsSpike(TimeLeft);
		if(Spike)
		{
			m_SpikeCounter += 5;
			if(m_SpikeCounter > 50)
				m_SpikeCounter = 50;
		}

		if(Spike && m_SpikeCounter < 15)
		{
			// ignore this ping spike
			UpdateTimer = false;
			UpdateStatus = EUpdateStatus::IGNORED_SPIKE;
			pGraph->Add(TimeLeft, ColorRGBA(1.0f, 1.0f, 0.0f, 0.75f));
		}
		else
		{
			UpdateStatus = EUpdateStatus::UNSTABLE;
			pGraph->Add(TimeLeft, ColorRGBA(1.0f, 0.0f, 0.0f, 0.75f));
			if(NextSpeed < 30.0f)
				NextSpeed *= 2.0f;
		}
	}
	else
	{
		if(m_SpikeCounter)
			m_SpikeCounter--;

		pGraph->Add(TimeLeft, ColorRGBA(0.0f, 1.0f, 0.0f, 0.75f));

		NextSpeed *= 0.95f;
		if(NextSpeed < 2.0f)
			NextSpeed = 2.0f;
	}

	if(UpdateTimer)
	{
		// 先按旧速度走到本次回包时刻。新速度只作用于接下来的时间，避免同一时刻读出两个进度。
		m_Current = GetWithoutMargin(Now);
		m_aAdjustSpeed[AdjustDirection] = NextSpeed;
		m_Snap = Now;
		m_Target = m_SmoothMargin ? Target - AppliedMargin(Now) : Target;
	}

	return UpdateStatus;
}

int64_t CSmoothTime::UpdateMargin(int64_t Margin, int64_t Now, bool Smooth)
{
	// 同一帧既收到快照又更新配置时，第二次取样不能继续推进。切到平滑模式时从实际边距开始。
	if(!Smooth && !m_SmoothMargin && Margin == m_CurrentMargin)
		return Margin;
	m_CurrentMargin = Smooth ? AppliedMargin(Now) : Margin;
	m_SmoothMargin = Smooth;
	m_SnapMargin = Now;
	m_TargetMargin = Margin;
	return m_CurrentMargin;
}
