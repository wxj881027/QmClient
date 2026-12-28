#ifndef GAME_CLIENT_PREDICTION_QPI_FRAME_H
#define GAME_CLIENT_PREDICTION_QPI_FRAME_H

#include "interactions.h"

#include <generated/protocol.h>

#include <array>
#include <bitset>

// 常规预测保留原来两帧。只额外保存下一个 tick 的紧凑渲染字段，切换插值区间无需再做物理模拟。
class CQpiFrame
{
public:
	struct SCharacter
	{
		CNetObj_CharacterCore m_Core;
		int m_AttackTick;
		int m_Weapon;
		bool m_Dead;
	};

	struct SPhase
	{
		float m_Intra;
		bool m_Ahead;

		static SPhase Sample(float Intra, float Lead)
		{
			const float Shifted = Intra + Lead;
			return Shifted >= 1.0f ? SPhase{Shifted - 1.0f, true} : SPhase{Shifted, false};
		}
	};

private:
	CCharacterInteractions m_Interactions;
	std::array<SCharacter, MAX_CLIENTS> m_aCharacters{};
	std::bitset<MAX_CLIENTS> m_Present;
	int m_LocalId = -1;
	int m_Tick = -1;

public:
	void Invalidate() { m_Tick = -1; }
	bool Ready(int Tick, int LocalId) const { return Tick >= 0 && m_Tick == Tick && m_LocalId == LocalId; }

	CCharacterInteractions &Begin()
	{
		Invalidate();
		m_Interactions.Reset();
		m_Present.reset();
		return m_Interactions;
	}

	void Capture(int Id, int PreviousTarget, int CurrentTarget, const SCharacter &Character)
	{
		m_aCharacters[Id] = Character;
		m_Present.set(Id);
		m_Interactions.Link(Id, PreviousTarget);
		m_Interactions.Link(Id, CurrentTarget);
		m_Interactions.Link(Id, Character.m_Core.m_HookedPlayer);
	}

	void Publish(int Tick, int LocalId)
	{
		m_LocalId = LocalId;
		m_Tick = Tick;
	}

	const SCharacter *Find(int Id, bool All) const
	{
		if(m_Tick < 0 || Id < 0 || Id >= MAX_CLIENTS || !m_Present[Id] || (!All && !m_Interactions.Linked(m_LocalId, Id)))
			return nullptr;
		return &m_aCharacters[Id];
	}
};

#endif
