#ifndef GAME_CLIENT_PREDICTION_QPI_FRAME_H
#define GAME_CLIENT_PREDICTION_QPI_FRAME_H

#include "interactions.h"
#include "pose_history.h"
#include "qpi_motion.h"

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/gamecore.h>

#include <algorithm>
#include <array>
#include <cstdint>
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
		int16_t m_RegularTarget = -1;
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
	// 仅接续上一拍的最终关系，以及同一拍确实显示过的接触。
	static constexpr int RELEASE_TICKS = 8;
	// 互勾和救援时常会短暂分离，给下一次接触保留约四分之一秒。
	static constexpr int REHOOK_TICKS = SERVER_TICK_SPEED / 4;
	CClientIdSet m_PreviousGroup;
	CClientIdSet m_Repeated;
	int m_MutualHook = -1;
	CClientIdSet m_Releasing;
	// 上一拍仍连着的整组共享同一个时刻。只在某个玩家实际断开时写入其独立的释放起点。
	struct SGroupSample
	{
		int m_Tick = -1;
		int m_ReplayTicks = 0;
	};
	SGroupSample m_Published;
	SGroupSample m_Previous;
	CClientIdSet m_PendingRelease;
	std::array<SGroupSample, MAX_CLIENTS> m_aLastLinked{};

	// 仅交互预测模式有两个时间原点。记住最后实际采用常规预测的拍号，
	// 不让重复挂钩期间一帧的干扰标记变化把同一人送回数拍前的快照。
	CClientIdSet m_Returning;
	CClientIdSet m_ShownContacts;
	bool m_TrackShown = false;
	std::array<int, MAX_CLIENTS> m_aLastPredicted{};
	static constexpr float RETURN_RATE = 0.4f;

	// 接近只影响显示时间。不能把靠近当成接触，否则会提前触发交互预测、救援和重挂保持。
	struct SAlignment
	{
		uint8_t m_From = 0;
		uint8_t m_To = 0;
	};
	struct SRescueSwing
	{
		int m_Owner = -1;
		int m_AttackTick = -1;
	};
	SRescueSwing m_Swing;
	CClientIdSet m_Rescuers;
	CClientIdSet m_Closing;
	CClientIdSet m_Pushing;
	CClientIdSet m_Aligning;
	std::array<SAlignment, MAX_CLIENTS> m_aAlignment{};

	void AdvanceApproach(bool NextTick)
	{
		if(m_Closing.empty() && m_Aligning.empty())
			return;
		const auto Previous = m_Aligning;
		m_Aligning |= m_Closing;
		m_Aligning &= m_Present;
		// 已经实际接触过的两人由原有的松钩窗口接手，不能重复延长提前量。
		m_Aligning = m_Aligning.Without(m_Releasing);
		m_Aligning.VisitSnapshot([&](int Id) {
			auto &Part = m_aAlignment[Id];
			// 同拍反打仍重演真实动作。已用于插值的时间区间不能再倒转，真正接触由显示组直接接管。
			if(Previous.contains(Id) && !NextTick)
				return;
			Part.m_From = Previous.contains(Id) ? Part.m_To : 0;
			Part.m_To = static_cast<uint8_t>(std::clamp(Part.m_From + (m_Closing.contains(Id) ? 1 : -1), 0, RELEASE_TICKS));
			if(!Part.m_From && !Part.m_To)
				m_Aligning.erase(Id);
		});
	}

	int ReleaseAge(int Tick, int Id) const
	{
		const auto &Last = m_aLastLinked[Id];
		// 对方的重挂要等下行消息才能重演。只在反复接触后补上分离前仍未确认的拍数。
		return Tick - Last.m_Tick - 1 - (m_Repeated.contains(Id) ? REHOOK_TICKS + Last.m_ReplayTicks : 0);
	}

	void AdvanceDisplayGroup(int Tick, int LocalId, bool All, CClientIdSet Group)
	{
		if(All || LocalId != m_LocalId || m_Published.m_Tick < 0 || Tick < m_Published.m_Tick || Tick - m_Published.m_Tick > RELEASE_TICKS)
		{
			m_Releasing.clear();
			m_Returning.clear();
			m_Aligning.clear();
			m_PendingRelease.clear();
			m_PreviousGroup.clear();
			m_Repeated.clear();
			m_ShownContacts.clear();
		}
		else
		{
			if(Tick != m_Published.m_Tick)
			{
				// 只在换拍时采纳上一拍的最终关系。同拍换目标、又改回原目标不算重挂。
				auto Rejoined = m_DisplayGroup.Without(m_PreviousGroup);
				Rejoined &= m_Releasing;
				m_Repeated |= Rejoined;
				// 迟到的对方输入可能让两次挂钩之间没有空拍。常规世界中双方互勾过也可续接。
				if(m_DisplayGroup.contains(m_MutualHook))
					m_Repeated.insert(m_MutualHook);
				m_PreviousGroup = m_DisplayGroup;
				m_Previous = m_Published;
				m_ShownContacts.clear();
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
			m_Returning &= m_Present;
			m_Repeated &= m_Releasing;
			m_PreviousGroup &= m_Present;
			// 松钩后仍会借惯性相向滑行，迎面推挤也会短暂弹开。只续接原有显示组，
			// 否则接下来的碰撞会突然补回松钩期间撤掉的提前量。
			auto Continuing = m_Pushing;
			Continuing |= m_Closing;
			Continuing &= m_PreviousGroup;
			Group |= Continuing;
			m_PendingRelease &= m_Present;
			m_PendingRelease.Without(Group).VisitSnapshot([&](int Id) { m_aLastLinked[Id] = m_Previous; });
			m_PendingRelease &= Group;
			if(!m_ShownContacts.empty())
			{
				// 起跳等预输入可能在这一拍的两帧之间排除刚显示的碰撞。
				// 按新轨迹纠正位置，但不能让对方一下退回数拍前的快照。
				auto Cancelled = m_ShownContacts.Without(Group);
				Cancelled &= m_Present;
				Cancelled.VisitSnapshot([&](int Id) { m_aLastLinked[Id] = m_Published; });
				m_Releasing |= Cancelled;
				m_ShownContacts &= Group;
			}
		}
		if(!All)
			AdvanceApproach(Tick != m_Published.m_Tick);
		m_DisplayGroup = Group;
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
		m_Published = {};
		m_MutualHook = -1;
		m_Partner = -1;
		m_DisplayGroup.clear();
		m_PreviousGroup.clear();
		m_Repeated.clear();
		m_Linked.clear();
		m_Motion.Reset();
		m_Flight.Reset();
		m_Releasing.clear();
		m_ShownContacts.clear();
		m_TrackShown = false;
		m_Returning.clear();
		m_PendingRelease.clear();
		m_Swing = {};
		m_Rescuers.clear();
		m_Closing.clear();
		m_Pushing.clear();
		m_Aligning.clear();
	}
	void Forget(int Id)
	{
		if(Id == m_Swing.m_Owner || Id == m_LocalId)
			m_Swing = {};
		if(Id == m_LocalId)
		{
			m_Motion.Reset();
			m_HookAimOrigin = -1;
			m_ShownContacts.clear();
		}
		if(Id == m_MutualHook || Id == m_LocalId)
			m_MutualHook = -1;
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
		m_Rescuers.erase(Id);
		m_Closing.erase(Id);
		m_Pushing.erase(Id);
		m_Aligning.erase(Id);
		m_Releasing.erase(Id);
		m_Returning.erase(Id);
		m_ShownContacts.erase(Id);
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
		m_Rescuers.clear();
		m_Closing.clear();
		m_Pushing.clear();
		return m_Interactions;
	}

	void TrackRescuer(int Id) { m_Rescuers.insert(Id); }
	const CClientIdSet &Rescuers() const { return m_Rescuers; }
	bool HasRescuers() const { return !m_Rescuers.empty(); }
	bool CanRescue(int Id) const { return m_Rescuers.contains(Id); }

	// 远端的锤击已经在常规世界解除本地冻结时，不能再等快照才开始挥锤。
	// 只借用动作时间，不覆盖远端攻击记录、武器、音效或粒子。
	void ObserveRescueSwing(int Snapshot, bool Enabled)
	{
		if(!Enabled || m_Tick < 0 || !m_Present.contains(m_LocalId))
		{
			m_Swing = {};
			return;
		}
		const int Owner = m_aCharacters[m_LocalId].m_PreviousRescuer;
		if(Owner != m_LocalId && m_Linked.contains(Owner))
		{
			const auto &Helper = m_aCharacters[Owner];
			if(Helper.m_Weapon == WEAPON_HAMMER && !Helper.m_Dead && Helper.m_AttackTick >= Snapshot && Helper.m_AttackTick < m_Tick)
			{
				m_Swing = {Owner, Helper.m_AttackTick};
				return;
			}
		}
		// 同拍重演否定了救援就撤销。快照已经覆盖命中后，保留同一次动作，等快照动画跑完再退出。
		if(Snapshot <= m_Swing.m_AttackTick || static_cast<int64_t>(Snapshot) - m_Swing.m_AttackTick >= SERVER_TICK_SPEED)
			m_Swing = {};
	}

	bool HasRescueSwing(int Id) const { return m_Swing.m_Owner == Id && Id >= 0; }

	std::optional<float> SwingTicks(int Id, int Snapshot, int AttackTick, int Tick, float Phase) const
	{
		if(m_Tick < 0 || !HasRescueSwing(Id) ||
			(Snapshot > m_Swing.m_AttackTick && AttackTick != m_Swing.m_AttackTick))
			return std::nullopt;
		const float Elapsed = static_cast<float>(static_cast<int64_t>(Tick) - m_Swing.m_AttackTick - 1) + Phase;
		return Elapsed < 0.f ? std::nullopt : std::optional(Elapsed);
	}

	static bool InHookRange(const CCharacterCore &Owner, const CCharacterCore &Target)
	{
		if(Owner.m_Solo || Target.m_Solo || Owner.m_HookHitDisabled || !Owner.m_Tuning.m_PlayerHooking)
			return false;
		const float Reach = Owner.m_Tuning.m_HookLength;
		return Reach > 0.f && length_squared(Target.m_Pos - Owner.m_Pos) <= Reach * Reach;
	}

	// 只看已经进入常规预测的两端，不让准星、未来按键或一次传送带动旁人的时钟。
	void Approach(int Id, const CCharacterCore &Local, vec2 LocalFrom, const CCharacterCore &Other, vec2 OtherFrom)
	{
		const vec2 Gap = Other.m_Pos - Local.m_Pos;
		const vec2 LocalStep = Local.m_Pos - LocalFrom;
		const vec2 OtherStep = Other.m_Pos - OtherFrom;
		constexpr float Size = CCharacterCore::PhysicalSize();
		if(length_squared(LocalStep) >= Size * Size || length_squared(OtherStep) >= Size * Size)
			return;
		const bool Solid = !Local.m_Solo && !Other.m_Solo && !Local.m_CollisionDisabled && !Other.m_CollisionDisabled &&
				   Local.m_Tuning.m_PlayerCollision && Other.m_Tuning.m_PlayerCollision;
		if(Solid && length_squared(Gap) <= 4.f * Size * Size && Gap.x * (float(Local.m_Direction) - float(Other.m_Direction)) > 0.f)
			m_Pushing.insert(Id);
		// 追钩时双方到达相同速度后，距离不再缩短。此时退出对齐会在接钩前凭空拉开一段距离。
		const bool MovingTogether = LocalStep == OtherStep && LocalStep != vec2(0.f, 0.f);
		// 起跳接斜钩时直线距离反而会变大。用两端的真实位移和速度确认上升，松开跳跃键仍有效。
		const bool Rising = (LocalStep.y < 0.f && Local.m_Vel.y < 0.f) || (OtherStep.y < 0.f && Other.m_Vel.y < 0.f);
		if(!MovingTogether && !Rising && dot(Gap, OtherStep - LocalStep) >= 0.f)
			return;
		if(InHookRange(Local, Other) || InHookRange(Other, Local))
			m_Closing.insert(Id);
	}

	void Track(int Id, int PreviousTarget, int CurrentTarget, int FutureTarget, int PreviousRescuer, int Rescuer)
	{
		m_Present.insert(Id);
		auto &Character = m_aCharacters[Id];
		Character.m_RegularTarget = static_cast<int16_t>(CurrentTarget);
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
		CQpiMotion::SFloor Floor = {}, const CQpiFlightMotion::SStep &Flight = {}, int ReplayTicks = 0)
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
		m_Published = {Tick, std::clamp(ReplayTicks, 0, SERVER_TICK_SPEED / 5)};
		// 同拍改挂会重算两端，只有最终结果能进入下一拍。分身已经与主控共用时钟。
		const int TargetId = !All && m_Partner < 0 && m_Present.contains(LocalId) ? m_aCharacters[LocalId].m_RegularTarget : -1;
		m_MutualHook = TargetId != LocalId && Linked.contains(TargetId) && m_aCharacters[TargetId].m_RegularTarget == LocalId ? TargetId : -1;
		if(!All)
		{
			m_Present = m_DisplayGroup;
			m_Present |= m_Releasing;
			m_Present |= m_Aligning;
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

	template<typename F>
	void UpdateReturns(bool Enabled, F &&Interfering, bool TrackApproach = false)
	{
		m_TrackShown = (Enabled || TrackApproach) && m_Tick >= 0;
		if(!m_TrackShown)
			m_ShownContacts.clear();
		if(!Enabled || m_Tick < 0)
		{
			m_Returning.clear();
			return;
		}
		// 未实际显示的瞬时预览不触发交接。同一拍的反复重演也不会延长返回时间。
		m_Returning |= m_Releasing;
		m_Returning.VisitSnapshot([&](int Id) {
			if(m_Releasing.contains(Id) || Interfering(Id))
				m_aLastPredicted[Id] = m_Tick;
			else if((m_Tick - m_aLastPredicted[Id] - 1) * RETURN_RATE >= CPoseHistory::MAX_LAG)
				m_Returning.erase(Id);
		});
	}

	void OnContactShown(int Id)
	{
		if(m_TrackShown && m_Tick >= 0 && Id != m_LocalId && m_Linked.contains(Id))
			m_ShownContacts.insert(Id);
	}

	const CClientIdSet &Returning() const { return m_Returning; }
	bool KeepPrediction(int Id) const { return m_Tick >= 0 && m_Returning.contains(Id) && m_Releasing.contains(Id); }
	void EndReturn(int Id) { m_Returning.erase(Id); }

	std::optional<float> ReturnLag(int Id, float Intra, float Span) const
	{
		if(m_Tick < 0 || !m_Returning.contains(Id) || m_Tick < m_aLastPredicted[Id])
			return std::nullopt;

		// 每经过一拍仍沿原轨迹向前走 0.6 拍，直到快照追上。新接触直接使用当前预测。
		const float Age = std::max(0.f, static_cast<float>(m_Tick - m_aLastPredicted[Id] - 1) + Intra);
		const float Delay = Age * RETURN_RATE;
		if(Delay >= Span || Span > CPoseHistory::MAX_LAG)
			return std::nullopt;
		return Delay;
	}

	// 退出显示组的角色平滑退回常规时刻，未实际接触的分身不触发救援逻辑。
	struct SView
	{
		const SCharacter *m_pCharacter = nullptr;
		bool m_Linked = false;
		int m_ReleaseAge = -1;
		SAlignment m_Alignment{};

		const SCharacter *Linked() const { return m_Linked ? m_pCharacter : nullptr; }
		bool Releasing() const { return m_ReleaseAge >= 0; }

		bool Adjusting() const { return Releasing() || m_Alignment.m_From || m_Alignment.m_To; }

		// 进出都只沿本人的物理轨迹取样。真正受力时立即与主控同拍，保留首拍加速度。
		CClientSceneTime::SPhase Phase(float Intra, float Lead) const
		{
			float Factor = 1.0f;
			if(Releasing())
				Factor -= (static_cast<float>(m_ReleaseAge) + Intra) / RELEASE_TICKS;
			else if(Adjusting())
				Factor = mix(float(m_Alignment.m_From), float(m_Alignment.m_To), Intra) / RELEASE_TICKS;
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
		if(m_Aligning.contains(Id))
			return {&m_aCharacters[Id], false, -1, m_aAlignment[Id]};
		return {};
	}
};

#endif
