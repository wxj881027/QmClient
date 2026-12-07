#ifndef GAME_CLIENT_QMUI_SETTINGSROWSPRING_H
#define GAME_CLIENT_QMUI_SETTINGSROWSPRING_H

#include "QmAnimationBackend.h"
#include "QmListEntryAnimation.h"
#include "UiTokens.h"

class CSettingsRowReveal
{
public:
	// Visible = 本帧这一行该不该出现。返回本帧是否仍要声明/绘制：
	// 消失动画播完之前继续占位，否则会先塌掉高度、再看到内容凭空消失。
	bool Update(const bool Visible, const float DeltaTime, const int MotionLevel, bool Advance = true, uint64_t Frame = UINT64_MAX)
	{
		const float Target = Visible ? 1.0f : 0.0f;
		if(Advance && Frame != UINT64_MAX)
		{
			Advance = m_LastInputFrame != Frame;
			m_LastInputFrame = Frame;
		}
		if(!m_Initialized || MotionLevel <= 0)
		{
			m_Initialized = true;
			m_Visible = Visible;
			m_Progress = Target;
			m_Velocity = 0.0f;
			return m_Visible;
		}

		if(Visible)
			m_Visible = true;
		if(!m_Visible || (Visible && m_Progress == 1.0f && m_Velocity == 0.0f) || !Advance)
			return m_Visible;

		SUiSpringConfig Spring = Visible ? ui_token::motion::ROW_REVEAL_OPEN_SPRING : ui_token::motion::ROW_REVEAL_CLOSE_SPRING;
		if(MotionLevel == 1)
		{
			Spring = ui_token::motion::ROW_REVEAL_REDUCED_SPRING;
		}
		QmSpringAdvance(m_Progress, m_Velocity, Target, Spring, DeltaTime);
		if(!Visible && m_Progress <= 0.003f && std::abs(m_Velocity) <= 0.02f)
		{
			m_Progress = 0.0f;
			m_Velocity = 0.0f;
			m_Visible = false;
		}
		else if(Visible && std::abs(m_Progress - Target) <= Spring.m_RestEpsilon && std::abs(m_Velocity) <= Spring.m_RestVelocity)
		{
			m_Progress = 1.0f;
			m_Velocity = 0.0f;
		}
		return m_Visible;
	}

	SQmListEntryVisual Visual(int) const
	{
		// 块显隐不叠上浮位移：高度本身在长/缩，再位移会看着发跳。
		return {std::clamp(m_Progress, 0.0f, 1.0f), 0.0f};
	}

private:
	uint64_t m_LastInputFrame = UINT64_MAX;
	bool m_Initialized = false;
	bool m_Visible = false;
	float m_Progress = 0.0f;
	float m_Velocity = 0.0f;
};

#endif
