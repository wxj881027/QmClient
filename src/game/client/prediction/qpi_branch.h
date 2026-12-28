#ifndef GAME_CLIENT_PREDICTION_QPI_BRANCH_H
#define GAME_CLIENT_PREDICTION_QPI_BRANCH_H

#include "input_step.h"
#include "qpi_clock.h"

#include <base/mem.h>

#include <engine/shared/config.h>

#include <algorithm>
#include <memory>

// 只回答“本次操作晚一个 tick 生效，物理结果会不会变”。分支从不提供待发送的输入，
// 也不发布声音、击中事件、开关、坐标或相机状态。
class CQpiBranch
{
	std::unique_ptr<CGameWorld> m_pDelayed;
	CNetObj_PlayerInput m_Previous{};
	CNetObj_PlayerInput m_Dummy{};
	bool m_HasDummy = false;
	bool m_DummyFirst = false;
	bool m_Valid = false;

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
		SQpiOutcome m_Anchor{};
		bool m_ComparePull = false;

		void Stop() { m_FirstTick = -1; }
		bool Active() const { return m_FirstTick >= 0; }
	};
	SHookFlight m_Flight;

	static SQpiOutcome Outcome(const CCharacter &Player)
	{
		CNetObj_CharacterCore Net{};
		const auto &Core = *Player.Core();
		Core.Write(&Net);
		return SQpiOutcome::Read(Net, Core.m_DeepFrozen || Player.m_FreezeTime > 0, Core.m_LiveFrozen);
	}

	static bool Equal(const CNetObj_PlayerInput &A, const CNetObj_PlayerInput &B)
	{
		return mem_comp(&A, &B, sizeof(A)) == 0;
	}

	static float CompareActor(const CCharacter &Now, const CCharacter &Late)
	{
		const auto &A = *Now.Core();
		const auto &B = *Late.Core();
		if(Now.m_PredictedDead != Late.m_PredictedDead || A.m_IsInFreeze != B.m_IsInFreeze ||
			(Now.m_FreezeTime > 0) != (Late.m_FreezeTime > 0) || A.m_DeepFrozen != B.m_DeepFrozen ||
			A.m_LiveFrozen != B.m_LiveFrozen || A.HookedPlayer() != B.HookedPlayer())
			return 1.0f;

		if(A.m_HookState == HOOK_GRABBED || B.m_HookState == HOOK_GRABBED)
		{
			if(A.m_HookState != B.m_HookState)
				return 1.0f;
			if(A.HookedPlayer() < 0 && A.m_HookPos != B.m_HookPos)
				return std::min(1.0f, distance(A.m_HookPos, B.m_HookPos) / 32.0f);
		}
		// 普通出钩与空闲自然有相位差。只以实际接触、受力、位移或地形结果衡量风险。
		const vec2 Delta = A.m_Pos - B.m_Pos;
		const vec2 Impulse = A.m_Vel - B.m_Vel;
		return std::min(1.0f, std::max(std::max(std::abs(Delta.x), std::abs(Delta.y)) / 14.0f,
					      std::max(std::abs(Impulse.x), std::abs(Impulse.y)) / 8.0f));
	}

public:
	void Invalidate() { m_Valid = false; }

	void Reset()
	{
		m_pDelayed.reset();
		m_Flight = {};
		m_Valid = false;
	}

	static bool HasEdge(const CNetObj_PlayerInput &Now, const CNetObj_PlayerInput &Previous)
	{
		return Now.m_Hook != Previous.m_Hook || Now.m_Jump != Previous.m_Jump ||
		       Now.m_Direction != Previous.m_Direction || Now.m_Fire != Previous.m_Fire ||
		       Now.m_WantedWeapon != Previous.m_WantedWeapon || Now.m_NextWeapon != Previous.m_NextWeapon ||
		       Now.m_PrevWeapon != Previous.m_PrevWeapon;
	}

	template<typename TPreInputs>
	bool Simulate(CGameWorld &Source, int Tick, int LocalId, int DummyId, const SPredictionInputs &Held, bool SameSource, TPreInputs &&PreInputs)
	{
		if(!Held.m_pMain || (Held.m_DummyFirst && !Held.m_pDummy) || Source.m_Core.m_pPrng || g_Config.m_DbgPredictEvents || g_Config.m_Debug)
			return false;
		// 同一首钩换角度时，尚未按下的那条轨迹不会变。常规世界、分身或预输入变动就重建。
		if(SameSource && m_Valid && m_pDelayed->GameTick() == Tick && Equal(*Held.m_pMain, m_Previous) &&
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
		m_Previous = *Held.m_pMain;
		m_HasDummy = Held.m_pDummy != nullptr;
		if(m_HasDummy)
			m_Dummy = *Held.m_pDummy;
		m_DummyFirst = Held.m_DummyFirst;
		m_Valid = true;
		return true;
	}

	bool TrackingHook() const { return m_Flight.Active(); }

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
		if(Late.GameTick() != Source.GameTick() || Late.Collision() != Source.Collision() || Late.m_WorldConfig != Config ||
			!pNow || !pLate || (Held.m_pDummy && !pDummy) || (Held.m_DummyFirst && !Held.m_pDummy) ||
			pNow->m_PredictedDead || Outcome(*pNow) != Flight.m_Anchor)
			return 0.0f;

		pLate->m_CanMoveInFreeze = pNow->m_CanMoveInFreeze;
		Held.Apply(Late, Tick, *pLate, pDummy, PreInputs);
		Late.Tick();
		pLate = Late.GetCharacterById(LocalId);
		if(!pLate || pNow->Core()->m_HookState != pLate->Core()->m_HookState)
			return 1.0f;
		const float Risk = CompareActor(*pNow, *pLate);
		const auto State = pNow->Core()->m_HookState;
		if(State == HOOK_FLYING || (State == HOOK_GRABBED && !Flight.m_ComparePull && Risk < 1.0f))
		{
			Flight.m_ComparePull = State == HOOK_GRABBED;
			Flight.m_FirstTick = Start;
		}
		return Risk;
	}

	void ObserveHook(CGameWorld &Actual, int LocalId, int DummyId, const CNetObj_PlayerInput *pInput, bool Compared)
	{
		auto &Flight = m_Flight;
		const int Tick = Actual.GameTick();
		const auto *pMain = Actual.GetCharacterById(LocalId);
		if(!pInput || !pInput->m_Hook || !pMain || pMain->m_PredictedDead ||
			(pMain->Core()->m_HookState != HOOK_FLYING && pMain->Core()->m_HookState != HOOK_GRABBED))
		{
			Flight.Stop();
			return;
		}
		if(Compared && m_Valid && !m_Previous.m_Hook && m_pDelayed->GameTick() == Tick)
		{
			Flight.m_pWorld.swap(m_pDelayed);
			m_Valid = false;
			Flight.m_FirstTick = Tick;
			Flight.m_LocalId = LocalId;
			Flight.m_DummyId = DummyId;
			Flight.m_ComparePull = false;
		}
		else if(!Flight.Active() || Tick <= Flight.m_AnchorTick)
			return;
		if(Flight.m_pWorld->GameTick() != Tick)
		{
			Flight.Stop();
			return;
		}
		Flight.m_AnchorTick = Tick;
		Flight.m_Anchor = Outcome(*pMain);
		Flight.m_Input = *pInput;
	}

	float Difference(CGameWorld &Actual, int LocalId) const
	{
		if(!m_Valid || Actual.GameTick() != m_pDelayed->GameTick())
			return 0.0f;
		const auto *pMain = Actual.GetCharacterById(LocalId);
		const auto *pOther = m_pDelayed->GetCharacterById(LocalId);
		if(!pMain || !pOther)
			return 1.0f;
		float Risk = CompareActor(*pMain, *pOther);
		// 锤醒、救援时可能只有对方的冻结或速度改变。两个世界共用同一份出发状态和远端输入。
		for(const int Id : Actual.CharacterIds())
		{
			if(Risk >= 1.0f)
				break;
			if(Id == LocalId)
				continue;
			const auto *pA = Actual.GetCharacterById(Id);
			const auto *pB = m_pDelayed->GetCharacterById(Id);
			if(pA && pB)
				Risk = std::max(Risk, CompareActor(*pA, *pB));
			else if(pA || pB)
				return 1.0f;
		}
		return Risk;
	}
};

#endif
