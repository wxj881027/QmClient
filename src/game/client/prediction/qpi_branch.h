#ifndef GAME_CLIENT_PREDICTION_QPI_BRANCH_H
#define GAME_CLIENT_PREDICTION_QPI_BRANCH_H

#include "input_step.h"
#include "qpi_clock.h"

#include <base/mem.h>

#include <engine/shared/config.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>

// 只回答“本次操作晚一个 tick 生效，物理结果会不会变”。分支从不提供待发送的输入，
// 也不发布声音、击中事件、开关、坐标或相机状态。
class CQpiBranch
{
	std::unique_ptr<CGameWorld> m_pDelayed;
	CNetObj_PlayerInput m_Previous{};
	CNetObj_PlayerInput m_Dummy{};
	int m_SourceTick = -1;
	int m_LocalId = -1;
	int m_DummyId = -1;
	bool m_HasDummy = false;
	bool m_DummyFirst = false;
	bool m_Valid = false;

	// 对照分支可能跨过新的快照。同一条实际轨迹在校正前后才需要完全一致，
	// 不能用晚一拍的钩头或队友位置来判定原轨迹失效。只保存值，不借用角色地址。
	struct SHookAnchor
	{
		vec2 m_Pos;
		vec2 m_Vel;
		vec2 m_HookPos;
		vec2 m_HookDir;
		vec2 m_TeleBase;
		int m_HookState;
		int m_HookTick;
		int m_Target;
		int m_Team;
		int m_TuneZone;
		int m_aHookTuning[6];
		SQpiFreeze m_Freeze;
		CClientIdSet m_Attached;
		bool m_NewHook;
		bool m_Endless;
		bool m_HookHitDisabled;
		bool m_CollisionDisabled;
		bool m_Super;
		bool m_Solo;
		bool m_TeamSolo;
		bool m_Dead;
		bool operator==(const SHookAnchor &) const = default;

		static SHookAnchor Read(const CCharacter &Player, const CTeamsCore &Teams)
		{
			const auto &Core = *Player.Core();
			const auto &Tuning = Core.m_Tuning;
			return {Core.m_Pos, Core.m_Vel, Core.m_HookPos, Core.m_HookDir,
				Core.m_NewHook ? Core.m_HookTeleBase : vec2(0, 0), Core.m_HookState, Core.m_HookTick,
				Core.HookedPlayer(), Teams.Team(Player.GetId()), Player.GetOverriddenTuneZone(),
				{Tuning.m_HookLength.Get(), Tuning.m_HookFireSpeed.Get(), Tuning.m_HookDuration.Get(),
					Tuning.m_HookDragAccel.Get(), Tuning.m_HookDragSpeed.Get(), Tuning.m_PlayerHooking.Get()},
				SQpiFreeze::Predicted(Player), Core.m_AttachedPlayers,
				Core.m_NewHook, Core.m_EndlessHook, Core.m_HookHitDisabled, Core.m_CollisionDisabled,
				Core.m_Super, Core.m_Solo, Teams.GetSolo(Player.GetId()), Player.IsPredictedDead()};
		}
	};

	// 首钩已发出时把刚计算好的延迟世界交给飞行跟踪。后续每个真实输入 tick 至多前进一次。
	// 不猜未来鼠标角度，也不会在甩钩的每个渲染帧一次算完整段轨迹。
	struct SHookFlight
	{
		std::unique_ptr<CGameWorld> m_pWorld;
		int m_FirstTick = -1;
		int m_AnchorTick = -1;
		int m_LocalId = -1;
		int m_DummyId = -1;
		CNetObj_PlayerInput m_Input{};
		CClientIdSet m_Characters;
		SHookAnchor m_Anchor{};
		std::optional<SHookAnchor> m_Target;

		void Stop() { m_FirstTick = -1; }
		bool Active() const { return m_FirstTick >= 0; }
	};
	SHookFlight m_Flight;

	// 晚一拍的钩头可能第一次碰到尚未与主控相连的人。只对照同拍重演前后的真实轨迹，
	// 不把两条分支本来就有的运动差异当成校正。无关玩家的校正不终止追钩。
	class CHookPeers
	{
		struct SBody
		{
			vec2 m_Pos;
			vec2 m_Vel;
			int m_Team;
			bool m_TeamSolo;
			bool m_Solo;
			bool m_Super;
			bool m_Dead;

			bool operator==(const SBody &) const = default;

			static SBody Read(const CCharacter &Actor, const CTeamsCore &Teams)
			{
				const auto &Core = *Actor.Core();
				return {Core.m_Pos, Core.m_Vel, Teams.Team(Actor.GetId()), Teams.GetSolo(Actor.GetId()),
					Core.m_Solo, Core.m_Super, Actor.IsPredictedDead()};
			}
		};
		std::array<SBody, MAX_CLIENTS> m_aBodies{};
		CClientIdSet m_Seen;
		CClientIdSet m_Corrected;

	public:
		void Begin(bool NewFlight)
		{
			m_Seen.clear();
			if(NewFlight)
				m_Corrected.clear();
		}

		void Observe(int Id, const CCharacter &Actor, const CTeamsCore &Teams)
		{
			if(m_Corrected.contains(Id))
				return;
			const auto Body = SBody::Read(Actor, Teams);
			if(!m_Seen.contains(Id))
			{
				m_aBodies[Id] = Body;
				m_Seen.insert(Id);
			}
			else if(m_aBodies[Id] != Body)
				m_Corrected.insert(Id);
		}

		bool Corrected(int Id, CGameWorld &Actual) const
		{
			if(m_Corrected.contains(Id))
				return true;
			if(!m_Seen.contains(Id))
				return false;
			const auto *pPeer = Actual.GetCharacterById(Id);
			return !pPeer || m_aBodies[Id] != SBody::Read(*pPeer, Actual.m_Teams);
		}
	};
	CHookPeers m_HookPeers;

	static bool Equal(const CNetObj_PlayerInput &A, const CNetObj_PlayerInput &B)
	{
		return mem_comp(&A, &B, sizeof(A)) == 0;
	}

	// 位移、速度和冻区必须以同一个世界 tick 比较。抛钩相差一拍，角色正常移动的距离不算误差。
	static float CompareMotion(const CCharacter &Now, const CCharacter &Late)
	{
		if(Now.IsPredictedDead() != Late.IsPredictedDead())
			return 1.0f;
		const auto &A = *Now.Core();
		const auto &B = *Late.Core();
		const vec2 Delta = A.m_Pos - B.m_Pos;
		const vec2 Impulse = A.m_Vel - B.m_Vel;
		const float Position = std::max(std::abs(Delta.x), std::abs(Delta.y)) / 14.0f;
		const float Velocity = std::max(std::abs(Impulse.x), std::abs(Impulse.y)) / 8.0f;
		const float Freeze = SQpiFreeze::Predicted(Now).Difference(SQpiFreeze::Predicted(Late));
		return std::min(1.0f, std::max({Position, Velocity, Freeze}));
	}

	static float CompareHook(const CCharacterCore &A, const CCharacterCore &B, bool SameAge)
	{
		if(A.HookedPlayer() != B.HookedPlayer())
			return 1.0f;
		// 同一拍可能一边刚出钩、一边仍空闲。等钩头飞行时长相等再比较飞行、回收与脱钩状态。
		if(A.m_HookState != B.m_HookState)
			return SameAge || A.m_HookState == HOOK_GRABBED || B.m_HookState == HOOK_GRABBED ? 1.0f : 0.0f;
		if(A.m_HookState == HOOK_GRABBED && A.HookedPlayer() < 0 && A.m_HookPos != B.m_HookPos)
			return std::min(1.0f, distance(A.m_HookPos, B.m_HookPos) / 32.0f);
		return 0.0f;
	}

	static float CompareActor(const CCharacter &Now, const CCharacter &Late)
	{
		return std::max(CompareMotion(Now, Late), CompareHook(*Now.Core(), *Late.Core(), false));
	}

	// 先比较本人。锤醒和救援有时只影响队友，未达风险上限时按原顺序继续检查。
	struct SComparison
	{
		const CQpiBranch *m_pBranch;
		int m_LocalId;
		float m_Risk;

		bool Complete() const { return !m_pBranch || !m_pBranch->m_Valid || m_Risk >= 1.0f; }

		void Include(int Id, const CCharacter *pActor)
		{
			if(Id == m_LocalId)
				return;
			const auto *pOther = m_pBranch->m_pDelayed->GetCharacterById(Id);
			if(pActor && pOther)
				m_Risk = std::max(m_Risk, CompareActor(*pActor, *pOther));
			else if(pActor || pOther)
				m_Risk = 1.0f;
		}
	};

	SComparison BeginComparison(CGameWorld &Actual, int LocalId) const
	{
		if(!m_Valid || Actual.GameTick() != m_pDelayed->GameTick())
			return {nullptr, LocalId, 0.0f};
		const auto *pMain = Actual.GetCharacterById(LocalId);
		const auto *pOther = m_pDelayed->GetCharacterById(LocalId);
		if(!pMain || !pOther || Actual.CharacterIds() != m_pDelayed->CharacterIds())
			return {nullptr, LocalId, 1.0f};
		return {this, LocalId, CompareActor(*pMain, *pOther)};
	}

public:
	void Invalidate() { m_Valid = false; }

	void Reset()
	{
		m_pDelayed.reset();
		m_Flight = {};
		m_Valid = false;
	}

	// 上一份预览中“保持原键”的对照结果，可以在该拍真正发出时复用。
	// 只允许直接来自当前常规世界的那一拍。对照世界本身和两份输入还要由 Simulate 核对。
	bool CanPromotePreview(const CGameWorld &Preview, const CGameWorld &Regular, int Tick) const
	{
		return m_Valid && m_pDelayed->GameTick() == Tick && m_SourceTick == Regular.GameTick() &&
		       static_cast<int64_t>(Tick) == static_cast<int64_t>(m_SourceTick) + 1 &&
		       Preview.FastInputReuse(Regular, Tick) != CGameWorld::EPredictionReuse::NONE;
	}

	template<typename TPreInputs>
	bool Simulate(CGameWorld &Source, int Tick, int LocalId, int DummyId, const SPredictionInputs &Held, bool SameSource, TPreInputs &&PreInputs)
	{
		if(!Held.m_pMain || (Held.m_DummyFirst && !Held.m_pDummy) || Source.m_Core.m_pPrng || g_Config.m_DbgPredictEvents || g_Config.m_Debug)
			return false;
		// 重瞄或提交首钩时，尚未按下的那条轨迹不会变。常规世界、分身或预输入变动就重建。
		if(SameSource && m_Valid && m_pDelayed->GameTick() == Tick && m_SourceTick == Source.GameTick() &&
			LocalId == m_LocalId && DummyId == m_DummyId && m_pDelayed->MatchesPredictionMap(Source) &&
			m_pDelayed->TuningList() == Source.TuningList() && Equal(*Held.m_pMain, m_Previous) &&
			m_DummyFirst == Held.m_DummyFirst && m_HasDummy == (Held.m_pDummy != nullptr) &&
			(!Held.m_pDummy || Equal(*Held.m_pDummy, m_Dummy)))
			return true;
		m_Valid = false;
		if(!m_pDelayed)
		{
			try
			{
				m_pDelayed = std::make_unique<CGameWorld>();
			}
			catch(const std::bad_alloc &)
			{
				return false;
			}
		}
		if(!m_pDelayed->CopyWorldForSimulation(Source))
			return false;
		auto *pMain = m_pDelayed->GetCharacterById(LocalId);
		auto *pDummy = m_pDelayed->GetCharacterById(DummyId);
		if(!pMain || (Held.m_pDummy && !pDummy))
			return false;
		Held.Apply(*m_pDelayed, Tick, *pMain, pDummy, PreInputs);
		m_pDelayed->Tick();
		m_SourceTick = Source.GameTick();
		m_LocalId = LocalId;
		m_DummyId = DummyId;
		m_Previous = *Held.m_pMain;
		m_HasDummy = Held.m_pDummy != nullptr;
		if(m_HasDummy)
			m_Dummy = *Held.m_pDummy;
		m_DummyFirst = Held.m_DummyFirst;
		m_Valid = true;
		return true;
	}

	bool TrackingHook() const { return m_Flight.Active(); }

	// 由常规世界原有的角色发布循环填充。已进入牵引或回收阶段后不再采集候选。
	CHookPeers *HookPeers(int Tick)
	{
		if(!TrackingHook() || Tick != m_Flight.m_AnchorTick)
			return nullptr;
		const auto *pLate = m_Flight.m_pWorld->GetCharacterById(m_Flight.m_LocalId);
		if(!pLate)
			return nullptr;
		const int State = pLate->Core()->m_HookState;
		return State == HOOK_IDLE || State == HOOK_FLYING ? &m_HookPeers : nullptr;
	}

	void ConfirmThrough(int Tick)
	{
		// 服务器已处理过出钩那拍，后续沿确认结果继续预测。只有晚一拍的假设失去意义。
		if(m_Flight.Active() && m_Flight.m_FirstTick <= Tick)
			m_Flight.Stop();
	}

	// 上一拍的真实输入在本拍才交给延迟世界。此时常规世界尚未推进，两边的钩头正好飞了相同拍数。
	// 这样不会把正常的一拍飞行距离误当作钩点偏差。
	template<typename TPreInputs>
	float AdvanceHook(CGameWorld &Source, int Tick, int LocalId, int DummyId, const SPredictionInputs &Held, TPreInputs &&PreInputs)
	{
		auto &Flight = m_Flight;
		if(!Flight.Active() || Tick <= Flight.m_AnchorTick || Tick <= Flight.m_pWorld->GameTick())
			return 0.0f;
		const int Start = Flight.m_FirstTick;
		Flight.Stop();
		if(!Held.m_pMain || !Held.m_pMain->m_Hook || !Equal(*Held.m_pMain, Flight.m_Input) ||
			LocalId != Flight.m_LocalId || DummyId != Flight.m_DummyId || Source.m_Core.m_pPrng ||
			g_Config.m_Debug || g_Config.m_DbgPredictEvents || static_cast<int64_t>(Tick) - Start > SERVER_TICK_SPEED ||
			static_cast<int64_t>(Tick) - Flight.m_AnchorTick != 1 || Source.GameTick() != Flight.m_AnchorTick)
			return 0.0f;

		auto &Late = *Flight.m_pWorld;
		auto Config = Source.m_WorldConfig;
		Config.m_PredictEvents = false;
		const auto *pNow = Source.GetCharacterById(LocalId);
		auto *pLate = Late.GetCharacterById(LocalId);
		auto *pDummy = Late.GetCharacterById(DummyId);
		if(Late.GameTick() != Source.GameTick() || !Late.MatchesPredictionMap(Source) || Late.m_WorldConfig != Config ||
			Late.TuningList() != Source.TuningList() || Late.m_LocalClientId != Source.m_LocalClientId ||
			!pNow || !pLate || (Held.m_pDummy && !pDummy) || (Held.m_DummyFirst && !Held.m_pDummy) ||
			Source.CharacterIds() != Flight.m_Characters || SHookAnchor::Read(*pNow, Source.m_Teams) != Flight.m_Anchor)
			return 0.0f;

		float Risk = CompareMotion(*pNow, *pLate);
		const int Target = pNow->Core()->HookedPlayer();
		if(Target >= 0)
		{
			const auto *pTarget = Source.GetCharacterById(Target);
			if(m_HookPeers.Corrected(Target, Source) ||
				(pTarget && (!Flight.m_Target || SHookAnchor::Read(*pTarget, Source.m_Teams) != *Flight.m_Target)))
				return 0.0f;
			const auto *pDelayedTarget = Late.GetCharacterById(Target);
			if(pTarget && pDelayedTarget)
				Risk = std::max(Risk, CompareMotion(*pTarget, *pDelayedTarget));
			else if(pTarget || pDelayedTarget)
				Risk = 1.0f;
		}
		pLate->m_CanMoveInFreeze = pNow->m_CanMoveInFreeze;
		Held.Apply(Late, Tick, *pLate, pDummy, PreInputs);
		Late.Tick();
		pLate = Late.GetCharacterById(LocalId);
		if(!pLate)
			return 1.0f;
		// 实际主控可能仍在飞行。旧世界刚抓住的人若已被校正，不能把这次误命中算作晚发一拍的代价。
		const int LateTarget = pLate->Core()->HookedPlayer();
		if(LateTarget >= 0 && LateTarget != Target && m_HookPeers.Corrected(LateTarget, Source))
			return Risk;
		Risk = std::max(Risk, CompareHook(*pNow->Core(), *pLate->Core(), true));
		const auto State = pNow->Core()->m_HookState;
		// 接触后的连续牵引也可能在后一拍才碰到冻区。保留尚未确认且仍有区分度的分支。
		if(State == pLate->Core()->m_HookState && (State == HOOK_FLYING || (State == HOOK_GRABBED && Risk < 1.0f)))
			Flight.m_FirstTick = Start;
		return Risk;
	}

	void ObserveHook(CGameWorld &Actual, int LocalId, int DummyId, const CNetObj_PlayerInput *pInput, bool Compared)
	{
		auto &Flight = m_Flight;
		const int Tick = Actual.GameTick();
		const auto *pMain = Actual.GetAliveCharacterById(LocalId);
		if(!pInput || !pInput->m_Hook || !pMain ||
			(pMain->Core()->m_HookState != HOOK_FLYING && pMain->Core()->m_HookState != HOOK_GRABBED))
		{
			Flight.Stop();
			return;
		}
		const bool NewFlight = Compared && m_Valid && !m_Previous.m_Hook && m_pDelayed->GameTick() == Tick;
		if(NewFlight)
		{
			Flight.m_pWorld.swap(m_pDelayed);
			m_Valid = false;
			Flight.m_FirstTick = Tick;
			Flight.m_LocalId = LocalId;
			Flight.m_DummyId = DummyId;
		}
		else if(!Flight.Active() || Tick <= Flight.m_AnchorTick)
			return;
		if(Flight.m_pWorld->GameTick() != Tick)
		{
			Flight.Stop();
			return;
		}
		m_HookPeers.Begin(NewFlight);
		Flight.m_AnchorTick = Tick;
		Flight.m_Characters = Actual.CharacterIds();
		Flight.m_Anchor = SHookAnchor::Read(*pMain, Actual.m_Teams);
		if(const auto *pTarget = Actual.GetCharacterById(Flight.m_Anchor.m_Target))
			Flight.m_Target = SHookAnchor::Read(*pTarget, Actual.m_Teams);
		else
			Flight.m_Target.reset();
		Flight.m_Input = *pInput;
	}

	float Difference(CGameWorld &Actual, int LocalId) const
	{
		auto Comparison = BeginComparison(Actual, LocalId);
		for(const int Id : Actual.CharacterIds())
		{
			if(Comparison.Complete())
				break;
			Comparison.Include(Id, Actual.GetCharacterById(Id));
		}
		return Comparison.m_Risk;
	}

	// 预览的比较和画面发布之间没有时钟或事件回调。即使对照失效或风险已经达到上限，
	// 也只停止比较，仍然按序向画面提供实际世界的每一名角色。
	template<typename F>
	float DifferenceAndVisit(CGameWorld &Actual, int LocalId, const F &Visit) const
	{
		auto Comparison = BeginComparison(Actual, LocalId);
		Actual.VisitCharacters([&](int Id, const CCharacter &Actor) {
			if(!Comparison.Complete())
				Comparison.Include(Id, &Actor);
			Visit(Id, Actor);
		});
		return Comparison.m_Risk;
	}
};

#endif
