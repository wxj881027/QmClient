#ifndef GAME_CLIENT_PREDICTION_QPI_FRAME_H
#define GAME_CLIENT_PREDICTION_QPI_FRAME_H

#include "interactions.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>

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
		SSceneCharacterEffects m_Effects;
		bool m_Frozen;
		bool m_Dead;
		int m_TuneZone = 0;
		int m_PreviousRescuer = -1;
		int m_Rescuer = -1;

		bool Rescued(bool Ahead) const { return (Ahead ? m_Rescuer : m_PreviousRescuer) >= 0; }
	};

private:
	CCharacterInteractions m_RegularInteractions;
	int m_RegularTick = -1;
	int m_RegularLocalId = -1;
	CCharacterInteractions m_Interactions;
	std::array<SCharacter, MAX_CLIENTS> m_aCharacters{};
	std::bitset<MAX_CLIENTS> m_Present;
	int m_LocalId = -1;
	int m_Tick = -1;

public:
	void Invalidate() { m_Tick = -1; }
	bool Ready(int Tick, int LocalId) const { return Tick >= 0 && m_Tick == Tick && m_LocalId == LocalId; }

	CCharacterInteractions &BeginRegular(int Tick, int LocalId)
	{
		m_RegularTick = Tick;
		m_RegularLocalId = LocalId;
		m_RegularInteractions.Reset();
		return m_RegularInteractions;
	}

	CCharacterInteractions &Begin(int RegularTick = -1, int LocalId = -1)
	{
		Invalidate();
		// 上一端点的锤醒、推挤可能只发生一次。同一拍重瞄时从常规接触关系重新开始，
		// 不能丢掉真实接触，也不能继承刚被替换的预览钩点。
		if(RegularTick >= 0 && RegularTick == m_RegularTick && LocalId == m_RegularLocalId)
			m_Interactions = m_RegularInteractions;
		else
			m_Interactions.Reset();
		m_Present.reset();
		return m_Interactions;
	}

	void Capture(int Id, int PreviousTarget, int CurrentTarget, const SCharacter &Character)
	{
		m_aCharacters[Id] = Character;
		m_Present.set(Id);
		// 救援可能早于常规末拍。仅预览命中时关联两人的运动，解冻外观仍按当前区间选择。
		m_Interactions.Link(Id, Character.m_PreviousRescuer);
		m_Interactions.Link(Id, Character.m_Rescuer);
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
