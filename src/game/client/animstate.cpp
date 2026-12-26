/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "animstate.h"

#include <base/math.h>

#include <generated/client_data.h>

#include <cmath>

static void AnimSeqEval(const CAnimSequence *pSeq, float Time, CAnimKeyframe *pFrame)
{
	if(pSeq->m_NumFrames == 0)
	{
		pFrame->m_Time = 0;
		pFrame->m_X = 0;
		pFrame->m_Y = 0;
		pFrame->m_Angle = 0;
	}
	else if(pSeq->m_NumFrames == 1)
	{
		*pFrame = pSeq->m_aFrames[0];
	}
	else
	{
		const CAnimKeyframe *pFrame1 = nullptr;
		const CAnimKeyframe *pFrame2 = nullptr;
		float Blend = 0.0f;

		// TODO: make this smarter.. binary search
		for(int i = 1; i < pSeq->m_NumFrames; i++)
		{
			if(pSeq->m_aFrames[i - 1].m_Time <= Time && pSeq->m_aFrames[i].m_Time >= Time)
			{
				pFrame1 = &pSeq->m_aFrames[i - 1];
				pFrame2 = &pSeq->m_aFrames[i];
				Blend = (Time - pFrame1->m_Time) / (pFrame2->m_Time - pFrame1->m_Time);
				break;
			}
		}

		if(pFrame1 != nullptr && pFrame2 != nullptr)
		{
			pFrame->m_Time = Time;
			pFrame->m_X = mix(pFrame1->m_X, pFrame2->m_X, Blend);
			pFrame->m_Y = mix(pFrame1->m_Y, pFrame2->m_Y, Blend);
			pFrame->m_Angle = mix(pFrame1->m_Angle, pFrame2->m_Angle, Blend);
		}
	}
}

static void AnimAddSequence(CAnimKeyframe &Frame, const CAnimSequence &Sequence, float Time, float Amount)
{
	// 挥锤和忍者攻击只有武器关键帧，空通道沿用当前姿态。
	if(Sequence.m_NumFrames == 0)
		return;

	CAnimKeyframe Added{};
	AnimSeqEval(&Sequence, Time, &Added);
	Frame.m_X += Added.m_X * Amount;
	Frame.m_Y += Added.m_Y * Amount;
	Frame.m_Angle += Added.m_Angle * Amount;
}

void CAnimState::Set(const CAnimation *pAnim, float Time)
{
	AnimSeqEval(&pAnim->m_Body, Time, &m_Body);
	AnimSeqEval(&pAnim->m_BackFoot, Time, &m_BackFoot);
	AnimSeqEval(&pAnim->m_FrontFoot, Time, &m_FrontFoot);
	AnimSeqEval(&pAnim->m_Attach, Time, &m_Attach);
}

void CAnimState::Add(const CAnimation *pAnim, float Time, float Amount)
{
	AnimAddSequence(m_Body, pAnim->m_Body, Time, Amount);
	AnimAddSequence(m_BackFoot, pAnim->m_BackFoot, Time, Amount);
	AnimAddSequence(m_FrontFoot, pAnim->m_FrontFoot, Time, Amount);
	AnimAddSequence(m_Attach, pAnim->m_Attach, Time, Amount);
}

static CAnimState MakeStaticPose(int Animation)
{
	CAnimState State;
	State.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);
	if(Animation != ANIM_BASE)
		State.Add(&g_pData->m_aAnimations[Animation], 0.0f, 1.0f);
	return State;
}

const CAnimState *CAnimState::GetIdle()
{
	static const CAnimState s_Idle = MakeStaticPose(ANIM_IDLE);
	return &s_Idle;
}

void CAnimState::SetPlayerMovement(const SPlayerMotion &Motion)
{
	// 生成的动画数据固定，攻击只叠加到本次绘制的副本上。
	if(Motion.m_InAir)
	{
		static const CAnimState s_InAir = MakeStaticPose(ANIM_INAIR);
		*this = s_InAir;
		return;
	}
	if(Motion.Stationary())
	{
		if(Motion.m_Inactive)
		{
			static const CAnimState s_SitLeft = MakeStaticPose(ANIM_SIT_LEFT);
			static const CAnimState s_SitRight = MakeStaticPose(ANIM_SIT_RIGHT);
			*this = Motion.m_DirectionX < 0.0f ? s_SitLeft : s_SitRight;
		}
		else
			*this = *GetIdle();
		return;
	}

	static const CAnimState s_Base = MakeStaticPose(ANIM_BASE);
	*this = s_Base;
	if(Motion.m_WantOtherDir)
		return;

	const bool Running = Motion.m_VelocityX >= 5000 || Motion.m_VelocityX <= -5000;
	const float Period = Running ? 200.0f : 100.0f;
	float Time = std::fmod(Motion.m_PositionX, Period) / Period;
	if(Time < 0.0f)
		Time += 1.0f;
	const int Animation = Running ? (Motion.m_VelocityX < 0 ? ANIM_RUN_LEFT : ANIM_RUN_RIGHT) : ANIM_WALK;
	Add(&g_pData->m_aAnimations[Animation], Time, 1.0f);
}
