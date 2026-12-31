#ifndef GAME_CLIENT_PREDICTION_QPI_FRAME_H
#define GAME_CLIENT_PREDICTION_QPI_FRAME_H

#include "interactions.h"
#include "qpi_motion.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/gamecore.h>

#include <array>
#include <optional>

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
	// 实际接触用于救援与移动判断。显示组还包含另一条本地预测连接，不能把同钟当成碰撞。
	CClientIdSet m_Linked;
	CClientIdSet m_DisplayGroup;
	int m_Partner = -1;
	std::optional<vec2> m_HammerAim;
	int m_HookAimOrigin = -1;
	CQpiMotion m_Motion;
	CQpiFlightMotion m_Flight;
	int m_MotionTuneZone = -1;

	// 关联解除后只调整显示时刻，位置仍在物理生成的相邻端点上取样。
	// 只从上一拍最终的关系接续，同拍预览换目标不能给被替换的角色留下提前量。
	static constexpr int RELEASE_TICKS = 8;
	// 互勾和救援时常会短暂分离。只为反复接触的玩家保留约四分之一秒的共同采样时间。
	static constexpr int REHOOK_TICKS = SERVER_TICK_SPEED / 4;
	CClientIdSet m_PreviousGroup;
	CClientIdSet m_Repeated;
	int m_PublishedTick = -1;
	CClientIdSet m_Releasing;
	// 上一拍仍连着的整组共享同一个时刻。只在某个玩家实际断开时写入其独立的释放起点。
	int m_PreviousGroupTick = -1;
	CClientIdSet m_PendingRelease;
	std::array<int, MAX_CLIENTS> m_aLastLinked{};

	int ReleaseAge(int Tick, int Id) const
	{
		return Tick - m_aLastLinked[Id] - 1 - (m_Repeated.contains(Id) ? REHOOK_TICKS : 0);
	}

	void AdvanceDisplayGroup(int Tick, int LocalId, bool All, const CClientIdSet &Group)
	{
		if(All || LocalId != m_LocalId || m_PublishedTick < 0 || Tick < m_PublishedTick || Tick - m_PublishedTick > RELEASE_TICKS)
		{
			m_Releasing.clear();
			m_PendingRelease.clear();
			m_PreviousGroup.clear();
			m_Repeated.clear();
		}
		else
		{
			if(Tick != m_PublishedTick)
			{
				// 只在换拍时采纳上一拍的最终关系。同拍换目标、又改回原目标不算重挂。
				auto Rejoined = m_DisplayGroup.Without(m_PreviousGroup);
				Rejoined &= m_Releasing;
				m_Repeated |= Rejoined;
				m_PreviousGroup = m_DisplayGroup;
				m_PreviousGroupTick = m_PublishedTick;
				m_PendingRelease = m_DisplayGroup;
				m_PendingRelease.erase(LocalId);
				// 只有更早断开的玩家需要逐个检查过期。新一组的年龄相同且仍在窗口内。
				m_Releasing.Without(m_PendingRelease).VisitSnapshot([&](int Id) {
					if(ReleaseAge(Tick, Id) >= RELEASE_TICKS)
						m_Releasing.erase(Id);
				});
				m_Releasing |= m_PendingRelease;
			}
			// 同拍重瞄可能先松钩又连上。只接续上拍最终的关系，角色缺失后不允许沿用旧编号。
			m_Releasing &= m_Present;
			m_Repeated &= m_Releasing;
			m_PreviousGroup &= m_Present;
			m_PendingRelease &= m_Present;
			m_PendingRelease.Without(Group).VisitSnapshot([&](int Id) { m_aLastLinked[Id] = m_PreviousGroupTick; });
			m_PendingRelease &= Group;
		}
		m_DisplayGroup = Group;
		m_PublishedTick = Tick;
	}
	int m_LocalId = -1;
	int m_Tick = -1;

public:
	void Invalidate()
	{
		m_Tick = -1;
		m_HookAimOrigin = -1;
	}
	void OnSnapshot()
	{
		// 收到快照之后先提交输入，再重建预测。旧姿势不可展示，但上一拍已知的钩子瞄准需求仍适用于紧接着的提交。
		m_Tick = -1;
		m_RegularTick = -1;
		m_RegularLocalId = -1;
	}
	void Reset()
	{
		OnSnapshot();
		m_HookAimOrigin = -1;
		m_PublishedTick = -1;
		m_Partner = -1;
		m_DisplayGroup.clear();
		m_PreviousGroup.clear();
		m_Repeated.clear();
		m_Linked.clear();
		m_Motion.Reset();
		m_Flight.Reset();
		m_Releasing.clear();
		m_PendingRelease.clear();
	}
	void Forget(int Id)
	{
		if(Id == m_LocalId)
		{
			m_Motion.Reset();
			m_HookAimOrigin = -1;
		}
		if(Id == m_Partner || Id == m_LocalId)
			m_Flight.Reset();
		m_Interactions.ForgetActionAim(Id);
		m_Linked.erase(Id);
		m_DisplayGroup.erase(Id);
		m_PreviousGroup.erase(Id);
		m_Repeated.erase(Id);
		if(m_Partner == Id)
			m_Partner = -1;
		m_PendingRelease.erase(Id);
		m_Releasing.erase(Id);
		m_Present.erase(Id);
	}
	bool Ready(int Tick, int LocalId) const { return Tick >= 0 && m_Tick == Tick && m_LocalId == LocalId; }

	// 即使分身不在当前显示组，它的瞄准仍可能决定下一次救援能否命中。
	bool UsedHeldAim(int Tick, int LocalId, int Id, const CNetObj_PlayerInput &Sample) const
	{
		return (Sample.m_Hook || (Sample.m_Fire & 1)) && Ready(Tick, LocalId) && m_Interactions.UsedActionAim(Id);
	}

	// 解冻首钩与钩子传送会在按住期间重新读取目标。只为该拍补发真正变化的方向，
	// 不重复同拍，不把单纯的武器重瞄变成额外的直接开火输入。
	bool NeedsHookAim(int Tick, int LocalId, const CNetObj_PlayerInput &Sent, const CNetObj_PlayerInput &Output) const
	{
		return Tick > 0 && m_HookAimOrigin == Tick - 1 && LocalId >= 0 && LocalId == m_LocalId &&
		       Sent.m_Hook && Output.m_Hook && !(Output.m_PlayerFlags & PLAYERFLAG_SPEC_CAM) &&
		       !(Output.m_Fire & 1) && Sent.m_Fire == Output.m_Fire &&
		       (Sent.m_TargetX != Output.m_TargetX || Sent.m_TargetY != Output.m_TargetY);
	}

	CCharacterInteractions &BeginRegular(int Tick, int LocalId)
	{
		m_RegularTick = Tick;
		m_RegularLocalId = LocalId;
		m_RegularInteractions.Reset();
		return m_RegularInteractions;
	}

	// 整数化后两人可能重合。预览和已提交的自动锤都用 OnDirectInput 的零向量规则。
	static vec2 HammerTarget(const CNetObj_PlayerInput &Input)
	{
		return Input.m_TargetX || Input.m_TargetY ? vec2(Input.m_TargetX, Input.m_TargetY) : vec2(0, -1);
	}

	// 挥锤按直接输入执行，角度不能从量化后的角色朝向反推。主控仍使用实时鼠标。
	std::optional<vec2> HammerAim(int Id, const CNetObj_Character &Displayed) const
	{
		if(!m_HammerAim || m_Tick < 0 || Id != m_Partner || !m_Present.contains(Id) ||
			Displayed.m_Weapon != WEAPON_HAMMER || Displayed.m_AttackTick != m_Tick ||
			m_aCharacters[Id].m_Weapon != WEAPON_HAMMER || m_aCharacters[Id].m_AttackTick != m_Tick)
			return std::nullopt;
		return m_HammerAim;
	}

	CCharacterInteractions &Begin(int RegularTick = -1, int LocalId = -1, int PredictedPartner = -1, const CNetObj_PlayerInput *pHammer = nullptr)
	{
		Invalidate();
		m_Partner = PredictedPartner;
		m_HammerAim.reset();
		if(pHammer && PredictedPartner >= 0 && (pHammer->m_Fire & 1) && pHammer->m_WantedWeapon == WEAPON_HAMMER + 1 && !(pHammer->m_PlayerFlags & PLAYERFLAG_SPEC_CAM))
			m_HammerAim = HammerTarget(*pHammer);
		// 上一端点的锤醒、推挤可能只发生一次。同一拍重瞄时从常规接触关系重新开始，
		// 不能丢掉真实接触，也不能继承刚被替换的预览钩点。
		const bool ReuseRegular = RegularTick >= 0 && RegularTick == m_RegularTick && LocalId == m_RegularLocalId;
		m_Interactions.Reset(ReuseRegular ? &m_RegularInteractions : nullptr);
		m_Present.clear();
		return m_Interactions;
	}

	void Track(int Id, int PreviousTarget, int CurrentTarget, int FutureTarget, int PreviousRescuer, int Rescuer)
	{
		m_Present.insert(Id);
		auto &Character = m_aCharacters[Id];
		Character.m_PreviousRescuer = PreviousRescuer;
		Character.m_Rescuer = Rescuer;
		// 同一条钩绳可横跨三个端点，救援也能延续到下一拍。按最早出现的顺序各登记一次。
		if(PreviousRescuer >= 0)
			m_Interactions.Link(Id, PreviousRescuer);
		if(Rescuer >= 0 && Rescuer != PreviousRescuer)
			m_Interactions.Link(Id, Rescuer);
		if(PreviousTarget >= 0)
			m_Interactions.Link(Id, PreviousTarget);
		if(CurrentTarget >= 0 && CurrentTarget != PreviousTarget)
			m_Interactions.Link(Id, CurrentTarget);
		if(FutureTarget >= 0 && FutureTarget != CurrentTarget && FutureTarget != PreviousTarget)
			m_Interactions.Link(Id, FutureTarget);
	}

	template<typename F>
	void Publish(int Tick, int LocalId, bool All, F &&Read, const CCharacterCore *pStart = nullptr, int TuneZone = -1,
		CQpiMotion::SFloor Floor = {}, const CQpiFlightMotion::SStep &Flight = {})
	{
		// 先收齐物理接触和跨拍挂钩，再决定需要提取哪些角色。后加入的桥接者也能连通整组。
		CClientIdSet Linked;
		m_Interactions.VisitGroup(LocalId, [&](int Id) { Linked.insert(Id); });
		Linked &= m_Present;
		m_Linked = Linked;
		// 双人飞行在出锤、松钩和重新抓住之间会短暂分离。分身的输入一直在本地模拟，
		// 这段时间仍沿用主控的插值区间，避免下一次接触时一下跳过接近一整拍的位移。
		auto Group = Linked;
		if(!All && m_Present.contains(m_Partner) && !Linked.contains(m_Partner))
		{
			m_Interactions.VisitGroup(m_Partner, [&](int Id) { Group.insert(Id); });
			Group &= m_Present;
		}
		AdvanceDisplayGroup(Tick, LocalId, All, Group);
		if(!All)
		{
			m_Present = m_DisplayGroup;
			m_Present |= m_Releasing;
		}
		m_Present.VisitSnapshot([&](int Id) { Read(Id, m_aCharacters[Id]); });
		m_LocalId = LocalId;
		m_Tick = Tick;
		m_HookAimOrigin = m_Present.contains(LocalId) && m_Interactions.UsedHookAim(LocalId) ? Tick : -1;
		if(m_Present.contains(m_Partner) && m_Present.contains(LocalId))
			m_Flight.Publish(Tick, LocalId, m_Partner, Linked.contains(m_Partner), Flight);
		else
			m_Flight.Reset();

		// 只在生成新端点时检查一次。与其他玩家发生互动时整组使用同一条物理时间线。
		Linked.erase(LocalId);
		if(!pStart || !Linked.empty() || !m_Present.contains(LocalId))
		{
			m_Motion.Reset();
			return;
		}
		const auto &Target = m_aCharacters[LocalId];
		if(pStart->m_IsInFreeze || pStart->m_DeepFrozen || pStart->m_LiveFrozen || pStart->m_FreezeEnd != 0 ||
			pStart->MoveRestrictions() || pStart->m_ActiveWeapon == WEAPON_NINJA || Target.m_TuneZone != TuneZone ||
			Target.m_Weapon == WEAPON_NINJA || Target.m_Dead || Target.m_Frozen || Target.m_Effects.m_IsInFreeze ||
			Target.m_Effects.m_LiveFrozen || Target.m_Effects.m_FreezeEnd != 0)
		{
			m_Motion.Reset();
			return;
		}
		if(m_MotionTuneZone != TuneZone)
		{
			m_Motion.Reset();
			m_MotionTuneZone = TuneZone;
		}
		CNetObj_CharacterCore From{};
		pStart->Write(&From);
		m_Motion.Publish(Tick, LocalId, From, Target.m_Core, Floor);
	}

	CQpiFlightMotion::SSample FlightSample(int Id, CClientSceneTime::SPhase Phase, vec2 Position, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To)
	{
		return m_Flight.Sample(Id, Phase.m_Ahead, Phase.m_Intra, Position, From, To);
	}

	float LocalX(float Intra, float Raw, float EndLead = 1.0f) { return m_Motion.Sample(Intra, Raw, EndLead); }
	float RegularX(float Intra, float Raw, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To, float StartLead)
	{
		return m_Motion.SampleRegular(Intra, Raw, From, To, StartLead);
	}

	// 退出显示组的角色平滑退回常规时刻，未实际接触的分身不触发救援逻辑。
	struct SView
	{
		const SCharacter *m_pCharacter = nullptr;
		bool m_Linked = false;
		int m_ReleaseAge = -1;

		const SCharacter *Linked() const { return m_Linked ? m_pCharacter : nullptr; }
		bool Releasing() const { return m_ReleaseAge >= 0; }

		// 已解除关系的角色不再参与锤醒或碰撞判定，显示时钟在八拍内单调回归。
		CClientSceneTime::SPhase Phase(float Intra, float Lead) const
		{
			const float Factor = Releasing() ? 1.0f - (static_cast<float>(m_ReleaseAge) + Intra) / RELEASE_TICKS : 1.0f;
			return CClientSceneTime::SPhase::Sample(Intra, Lead * Factor);
		}
	};

	SView Select(int Id, bool All) const
	{
		if(m_Tick < 0 || !m_Present.contains(Id))
			return {};
		if(All || m_DisplayGroup.contains(Id))
			return {&m_aCharacters[Id], m_Linked.contains(Id), -1};
		if(m_Releasing.contains(Id))
			return {&m_aCharacters[Id], false, ReleaseAge(m_Tick, Id)};
		return {};
	}
};

#endif
