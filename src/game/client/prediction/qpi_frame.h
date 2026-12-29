#ifndef GAME_CLIENT_PREDICTION_QPI_FRAME_H
#define GAME_CLIENT_PREDICTION_QPI_FRAME_H

#include "interactions.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/gamecore.h>

#include <array>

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
	CClientIdSet m_Present;
	CClientIdSet m_Linked;

	// 关联解除后只调整显示时刻，位置仍在物理生成的相邻端点上取样。
	// 只从上一拍最终的关系接续，同拍预览换目标不能给被替换的角色留下提前量。
	static constexpr int RELEASE_TICKS = 8;
	int m_PublishedTick = -1;
	CClientIdSet m_Releasing;
	std::array<int, MAX_CLIENTS> m_aLastLinked{};

	void AdvanceLinks(int Tick, int LocalId, bool All)
	{
		if(All || LocalId != m_LocalId || m_PublishedTick < 0 || Tick < m_PublishedTick || Tick - m_PublishedTick > RELEASE_TICKS)
			m_Releasing.clear();
		else
		{
			if(Tick != m_PublishedTick)
				m_Linked.VisitSnapshot([&](int Id) {
					if(Id != LocalId)
					{
						m_aLastLinked[Id] = m_PublishedTick;
						m_Releasing.insert(Id);
					}
				});
			for(int Id : m_Releasing)
				if(!m_Present.contains(Id) || Tick - m_aLastLinked[Id] > RELEASE_TICKS)
					m_Releasing.erase(Id);
		}
		m_PublishedTick = Tick;
	}
	int m_LocalId = -1;
	int m_Tick = -1;

public:
	void Invalidate() { m_Tick = -1; }
	void Reset()
	{
		Invalidate();
		m_RegularTick = -1;
		m_RegularLocalId = -1;
		m_PublishedTick = -1;
		m_Releasing.clear();
	}
	void Forget(int Id)
	{
		m_Linked.erase(Id);
		m_Releasing.erase(Id);
		m_Present.erase(Id);
	}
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
		m_Present.clear();
		return m_Interactions;
	}

	void Track(int Id, int PreviousTarget, int CurrentTarget, int FutureTarget, int PreviousRescuer, int Rescuer)
	{
		m_Present.insert(Id);
		auto &Character = m_aCharacters[Id];
		Character.m_PreviousRescuer = PreviousRescuer;
		Character.m_Rescuer = Rescuer;
		m_Interactions.Link(Id, PreviousRescuer);
		m_Interactions.Link(Id, Rescuer);
		m_Interactions.Link(Id, PreviousTarget);
		m_Interactions.Link(Id, CurrentTarget);
		m_Interactions.Link(Id, FutureTarget);
	}

	template<typename F>
	void Publish(int Tick, int LocalId, bool All, F &&Read)
	{
		// 先收齐物理接触和跨拍挂钩，再决定需要提取哪些角色。后加入的桥接者也能连通整组。
		AdvanceLinks(Tick, LocalId, All);
		m_Linked.clear();
		m_Interactions.VisitGroup(LocalId, [&](int Id) {
			if(m_Present.contains(Id))
				m_Linked.insert(Id);
		});
		if(!All)
		{
			m_Present = m_Linked;
			m_Releasing.VisitSnapshot([&](int Id) { m_Present.insert(Id); });
		}
		m_Present.VisitSnapshot([&](int Id) { Read(Id, m_aCharacters[Id]); });
		m_LocalId = LocalId;
		m_Tick = Tick;
	}

	// 已解除关系的角色不再参与锤醒、碰撞和钩子判断。显示时钟在八拍内单调回归，
	// 不按帧累计，跳帧、同拍重瞄与分身小窗不会改变进度。
	bool Releasing(int Id) const
	{
		return m_Tick >= 0 && m_Releasing.contains(Id) && !m_Linked.contains(Id);
	}
	CClientSceneTime::SPhase ReleasePhase(int Id, float Intra, float Lead) const
	{
		const int Age = m_Tick - m_aLastLinked[Id] - 1;
		const float Factor = 1.0f - (static_cast<float>(Age) + Intra) / RELEASE_TICKS;
		return CClientSceneTime::SPhase::Sample(Intra, Lead * Factor);
	}

	const SCharacter *Find(int Id, bool All) const
	{
		if(m_Tick < 0 || !(All ? m_Present : m_Linked).contains(Id))
			return nullptr;
		return &m_aCharacters[Id];
	}
};

#endif
