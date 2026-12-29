/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "smooth_time.h"

#include "graph.h"

#include <base/math.h>
#include <base/system.h>

#include <engine/shared/config.h>

void CSmoothTime::Init(int64_t Target)
{
	m_Snap = time_get();
	m_Current = Target;
	m_Target = Target;
	m_Margin = 0;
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
	return g_Config.m_QmSmoothPredictionMargin ? GetMargin(Now) : m_Margin;
}

int64_t CSmoothTime::GetWithoutMargin(int64_t Now) const
{
	int64_t c = m_Current + (Now - m_Snap);
	int64_t t = m_Target + (Now - m_Snap);

	// it's faster to adjust upward instead of downward
	// we might need to adjust these abit

	float AdjustSpeed = m_aAdjustSpeed[ADJUSTDIRECTION_DOWN];
	if(t > c)
		AdjustSpeed = m_aAdjustSpeed[ADJUSTDIRECTION_UP];

	float a = ((Now - m_Snap) / (float)time_freq()) * AdjustSpeed;
	if(a > 1.0f)
		a = 1.0f;

	return c + (int64_t)((t - c) * a);
}

void CSmoothTime::UpdateInt(int64_t Target)
{
	if(g_Config.m_QmSmoothPredictionMargin)
	{
		int64_t Now = time_get();
		m_Current = GetWithoutMargin(Now);
		m_Snap = Now;
		m_Target = Target - GetMargin(Now);
		return;
	}
	int64_t Now = time_get();
	m_Current = GetWithoutMargin(Now);
	m_Snap = Now;
	m_Target = Target;
}

CSmoothTime::EUpdateStatus CSmoothTime::Update(CGraph *pGraph, int64_t Target, int TimeLeft, EAdjustDirection AdjustDirection)
{
	bool UpdateTimer = true;
	EUpdateStatus UpdateStatus = EUpdateStatus::STABLE;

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
			if(m_aAdjustSpeed[AdjustDirection] < 30.0f)
				m_aAdjustSpeed[AdjustDirection] *= 2.0f;
		}
	}
	else
	{
		if(m_SpikeCounter)
			m_SpikeCounter--;

		pGraph->Add(TimeLeft, ColorRGBA(0.0f, 1.0f, 0.0f, 0.75f));

		m_aAdjustSpeed[AdjustDirection] *= 0.95f;
		if(m_aAdjustSpeed[AdjustDirection] < 2.0f)
			m_aAdjustSpeed[AdjustDirection] = 2.0f;
	}

	if(UpdateTimer)
		UpdateInt(Target);

	return UpdateStatus;
}

void CSmoothTime::UpdateMargin(int64_t Margin)
{
	if(g_Config.m_QmSmoothPredictionMargin)
	{
		int64_t Now = time_get();
		m_CurrentMargin = GetMargin(Now);
		m_SnapMargin = Now;
		m_TargetMargin = Margin;
		return;
	}
	m_Margin = Margin;
}

int64_t CSmoothTime::GetMargin(int64_t Now) const
{
	int64_t TimePassed = Now - m_SnapMargin;
	int64_t Diff = m_TargetMargin - m_CurrentMargin;

	float a = std::clamp(TimePassed / (float)time_freq(), -1.f, 1.f);
	int64_t Lim = std::max((int64_t)(a * std::abs(Diff)), 1 + TimePassed / 100);
	return m_CurrentMargin + (int64_t)std::clamp(Diff, -Lim, Lim);
}
