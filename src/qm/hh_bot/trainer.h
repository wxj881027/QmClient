#ifndef QM_HH_BOT_TRAINER_H
#define QM_HH_BOT_TRAINER_H

#include <game/gamecore.h>

#include <array>
#include <string_view>

namespace hh_bot
{
struct STee
{
	bool m_Playing = false;
	bool m_HasCharacter = false;
	bool m_HasExtended = false;
	std::array<char, MAX_NAME_LENGTH> m_aName{};
	int m_Team = TEAM_FLOCK;
	CNetObj_Character m_Char{};
	CNetObj_DDNetCharacter m_Ext{};

	vec2 Pos() const { return vec2(m_Char.m_X, m_Char.m_Y); }
	vec2 Vel() const { return vec2(m_Char.m_VelX, m_Char.m_VelY) / 256.0f; }
	bool Available() const;
};

struct SFrame
{
	int m_Tick = -1;
	int m_LocalId = -1;
	STee m_aTees[MAX_CLIENTS];
	vec2 m_aHammerHits[MAX_CLIENTS]{};
	int m_NumHammerHits = 0;
};

class CTrainer
{
public:
	enum class EReply
	{
		NONE,
		CLAIMED,
		BUSY,
		STOPPED,
	};

	EReply OnChat(const SFrame &Frame, int Sender, std::string_view Text);
	CNetObj_PlayerInput Step(const SFrame &Prev, const SFrame &Frame);
	CNetObj_PlayerInput StopActions();
	int Partner() const { return m_Partner; }

private:
	enum class EPhase
	{
		WAIT,
		RISE,
		PULL,
	};

	int m_Partner = -1;
	std::array<char, MAX_NAME_LENGTH> m_aPartnerName{};
	EPhase m_Phase = EPhase::WAIT;
	int m_StartTick = 0;
	int m_Forward = 1;
	float m_BrakeX = 0.0f;
	int m_Fire = 0;

	bool WokenByPartner(const SFrame &Prev, const SFrame &Frame) const;
	CNetObj_PlayerInput Idle();
};
}

#endif
