/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_ANIMSTATE_H
#define GAME_CLIENT_ANIMSTATE_H

#include <generated/data_types.h>

class CAnimState
{
	CAnimKeyframe m_Body;
	CAnimKeyframe m_BackFoot;
	CAnimKeyframe m_FrontFoot;
	CAnimKeyframe m_Attach;

public:
	struct SPlayerMotion
	{
		float m_PositionX;
		int m_VelocityX;
		float m_DirectionX;
		bool m_InAir;
		bool m_Inactive;
		bool m_WantOtherDir;

		bool Stationary() const { return m_VelocityX >= -1 && m_VelocityX <= 1; }
		bool Sitting() const { return m_Inactive && !m_InAir && Stationary(); }
	};

	const CAnimKeyframe *GetBody() const { return &m_Body; }
	const CAnimKeyframe *GetBackFoot() const { return &m_BackFoot; }
	const CAnimKeyframe *GetFrontFoot() const { return &m_FrontFoot; }
	const CAnimKeyframe *GetAttach() const { return &m_Attach; }
	void Set(const CAnimation *pAnim, float Time);
	void Add(const CAnimation *pAnim, float Time, float Amount);
	void SetPlayerMovement(const SPlayerMotion &Motion);

	const static CAnimState *GetIdle();
};

#endif
