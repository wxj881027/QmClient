/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "plasma.h"

#include "character.h"

#include <game/client/laser_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace
{
	constexpr int LIFETIME = SERVER_TICK_SPEED * 3 / 2;

	// 只用标量路程核对收包间隔。实际移动和速度仍按服务器的向量乘法逐拍推进。
	constexpr auto gs_aTravel = [] {
		std::array<float, LIFETIME + 1> aTravel{};
		float Speed = 1.0f;
		for(int i = 1; i <= LIFETIME; ++i)
		{
			aTravel[i] = aTravel[i - 1] + Speed;
			Speed *= CPlasma::ACCELERATION;
		}
		return aTravel;
	}();

	int LaunchAge(int Tick, int StartTick)
	{
		return StartTick < 0 ? 0 : static_cast<int>(std::clamp<int64_t>(static_cast<int64_t>(Tick) - StartTick, 0, LIFETIME));
	}

	// 服务器暂停时照常发包，但不改发射拍。暂停边界可能只走过丢包间隔中的一部分。
	// 两个坐标各自取整，位移的长度误差最多约 sqrt(2)，另留少量浮点误差。
	constexpr float POSITION_ERROR = 1.5f;
	struct SObservedAge
	{
		int m_Age;
		bool m_Plausible;
	};

	SObservedAge ObservedAge(int Age, int Elapsed, float Travel, bool PauseBoundary, bool AgeUncertain)
	{
		const int End = Age + std::min(Elapsed, LIFETIME - Age);
		auto Error = [&](int Candidate) { return std::abs(gs_aTravel[Candidate] - gs_aTravel[Age] - Travel); };
		if(PauseBoundary)
		{
			if(Travel == 0.0f)
				return {Age, true};
			int Best = Age;
			for(int Candidate = Age + 1; Candidate <= End; ++Candidate)
			{
				if(Error(Candidate) < Error(Best))
					Best = Candidate;
			}
			if(Error(Best) <= POSITION_ERROR)
				return {Best, true};
			return {Age, false};
		}

		if(End - Age == Elapsed && Error(End) <= POSITION_ERROR)
			return {End, true};

		// 首次看见时已经发生过暂停，发射拍只能给出年龄上限。只在连续运行且有位移
		// 证据时反查这段路程对应的速度，不让位置修正反复延长已知寿命。
		if(AgeUncertain && Travel > 0.0f && Elapsed <= End)
		{
			auto IntervalError = [&](int Candidate) { return std::abs(gs_aTravel[Candidate] - gs_aTravel[Candidate - Elapsed] - Travel); };
			int Best = End;
			for(int Candidate = End - 1; Candidate >= Elapsed; --Candidate)
			{
				if(IntervalError(Candidate) < IntervalError(Best))
					Best = Candidate;
			}
			if(IntervalError(Best) <= POSITION_ERROR)
				return {Best, true};
		}
		return {End, false};
	}
}

CPlasma::CPlasma(CGameWorld *pGameWorld, int Id, const CLaserData *pData) :
	CEntity(pGameWorld, ENTITY_TYPE),
	m_Core(0.0f, 0.0f)
{
	m_Id = Id;

	m_Number = pData->m_SwitchNumber;
	m_Layer = m_Number > 0 ? LAYER_SWITCH : LAYER_GAME;
	m_LifeTime = LIFETIME;

	m_Explosive = false;
	m_Freeze = false;

	Read(pData);

	CCharacter *pTarget = GameWorld()->GetCharacterById(m_ForClientId);
	if(!pTarget || pTarget->m_PredictedDead)
	{
		Reset();
		return;
	}
	m_Core = normalize(pTarget->m_Pos - m_Pos);
}

bool CPlasma::Match(const CLaserData &Data) const
{
	// 构造时非法子类型的爆炸和冻结标记均为假，已存在弹体的 Read 仍保留旧值。
	const int Subtype = 0 <= Data.m_Subtype && Data.m_Subtype < NUM_LASERGUNTYPES ? Data.m_Subtype : 0;
	return m_EvalTick == Data.m_StartTick && m_Number == Data.m_SwitchNumber &&
	       m_Explosive == static_cast<bool>(Subtype & 1) && m_Freeze == static_cast<bool>(Subtype & 2) && m_ForClientId == Data.m_Owner;
}

bool CPlasma::MatchesSnapshot(const CLaserData &Data) const
{
	return m_Observation && m_Observation->m_Connection == m_pGameWorld->m_PlasmaSnapshot.m_Connection &&
	       m_Observation->m_Tick <= m_pGameWorld->GameTick() && m_Observation->m_Subtype == Data.m_Subtype && Match(Data);
}

void CPlasma::ReadSnapshot(const CLaserData &Data, const CLaserData *pPrevious)
{
	const int Tick = GameWorld()->GameTick();
	const auto &Snapshot = GameWorld()->m_PlasmaSnapshot;
	Read(&Data);
	if(!m_Observation)
	{
		// 途中进视野或补拍阶段预测销毁时，优先使用同一连接上同一发炮弹的上一份快照。
		const bool HasPrevious = pPrevious && Snapshot.m_PreviousTick >= 0 && Snapshot.m_PreviousTick >= m_EvalTick &&
					 Snapshot.m_PreviousTick < Tick && pPrevious->m_Type == LASERTYPE_PLASMA && pPrevious->m_Predict &&
					 pPrevious->m_Subtype == Data.m_Subtype && pPrevious->HasValidPositions() && Match(*pPrevious);
		const int FirstTick = HasPrevious ? Snapshot.m_PreviousTick : Tick;
		const vec2 Position = HasPrevious ? pPrevious->m_From : m_Pos;
		m_Observation = SObservation{Position, Position, m_Core, FirstTick, LaunchAge(FirstTick, m_EvalTick),
			Snapshot.m_Connection, Data.m_Subtype, Snapshot.m_Paused, FirstTick > m_EvalTick};
	}

	auto &Last = *m_Observation;
	const vec2 PreviousDirection = Last.m_Direction;
	if(Tick > Last.m_Tick)
	{
		const int Elapsed = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(Tick) - Last.m_Tick, LIFETIME + 1));
		const bool PauseBoundary = Last.m_Paused || Snapshot.m_Paused;
		const auto Observed = ObservedAge(Last.m_Age, Elapsed, distance(m_Pos, Last.m_Position), PauseBoundary, Last.m_AgeUncertain);
		Last.m_Age = Observed.m_Age;
		if(!Observed.m_Plausible)
			Last.m_Origin = m_Pos;
		else
		{
			if(!PauseBoundary)
				Last.m_AgeUncertain = false;
			if(const float Span = distance(m_Pos, Last.m_Origin); Span > POSITION_ERROR)
				Last.m_Direction = (m_Pos - Last.m_Origin) * (1.0f / Span);
		}
	}
	else if(m_Pos != Last.m_Position)
	{
		// 同拍修正没有飞行时间，只更新位置。不能从两次修正之间的跳变推断方向。
		Last.m_Origin = m_Pos;
	}
	Last.m_Position = m_Pos;
	Last.m_Tick = Tick;
	Last.m_Paused = Snapshot.m_Paused;
	// 已按相同方向补到这一拍时直接沿用速度。回退或修正方向时按原顺序重新做向量乘法。
	int Simulated = LIFETIME - m_LifeTime;
	if(Simulated > Last.m_Age || Last.m_Direction != PreviousDirection)
	{
		m_Core = Last.m_Direction;
		Simulated = 0;
	}
	for(int i = Simulated; i < Last.m_Age; ++i)
		m_Core *= ACCELERATION;
	m_LifeTime = LIFETIME - Last.m_Age;
}

void CPlasma::Read(const CLaserData *pData)
{
	m_Pos = pData->m_From;
	m_EvalTick = pData->m_StartTick;
	m_ForClientId = pData->m_Owner;

	if(0 <= pData->m_Subtype && pData->m_Subtype < NUM_LASERGUNTYPES)
	{
		m_Explosive = (pData->m_Subtype & 1);
		m_Freeze = (pData->m_Subtype & 2);
	}
}

CLaserData CPlasma::RenderData()
{
	CLaserData Data = {};
	Data.m_From = m_Pos;
	Data.m_To = m_Pos;
	Data.m_StartTick = m_EvalTick;
	Data.m_ExtraInfo = true;
	Data.m_Owner = m_ForClientId;
	Data.m_Type = LASERTYPE_PLASMA;
	Data.m_SwitchNumber = m_Number;
	Data.m_Subtype = (m_Explosive ? 1 : 0) | (m_Freeze ? 2 : 0);
	Data.m_Predict = false;
	Data.m_TuneZone = GameWorld()->m_WorldConfig.m_UseTuneZones ? Collision()->TuneZoneAt(m_Pos) : 0;
	return Data;
}

void CPlasma::Reset()
{
	MarkForDestroy();
}

void CPlasma::Tick()
{
	// 跨暂停或连接切换时，单靠补拍间隔无法判断哪几拍真正移动。由到达的实测位置恢复。
	const auto &Snapshot = GameWorld()->m_PlasmaSnapshot;
	if(m_Observation && (m_Observation->m_Paused || Snapshot.m_Paused ||
				    (Snapshot.m_Connection >= 0 && m_Observation->m_Connection != Snapshot.m_Connection)))
		return;

	// A plasma bullet has only a limited lifetime
	if(m_LifeTime == 0)
	{
		Reset();
		return;
	}
	CCharacter *pTarget = GameWorld()->GetCharacterById(m_ForClientId);
	// Without a target, a plasma bullet has no reason to live
	if(!pTarget || pTarget->m_PredictedDead)
	{
		Reset();
		return;
	}
	m_LifeTime--;
	if(!TryAdvance(m_Pos, m_Core))
	{
		Reset();
		return;
	}
	HitCharacter(*pTarget);
	// 命中玩家后仍检查同一线段上的挡板，服务端会分别施加两次冲量。
	if(Collision()->IntersectNoLaser(m_Pos, m_Pos + m_Core, nullptr, nullptr))
		Impact(*pTarget, EExplosionOrigin::PRACTICE_WALL);
}

void CPlasma::Impact(CCharacter &Target, EExplosionOrigin Origin)
{
	if(m_Explosive)
	{
		// 实战沿用原有的快照确认方式。练习中每一发炮弹有独立编号，角色编号仍用于队伍和透明度。
		GameWorld()->CreateExplosion(m_Pos, m_ForClientId, WEAPON_GRENADE, true, Target.Team(), CClientMask().set(),
			m_Observation ? m_ForClientId : GetId(), m_Observation ? EExplosionOrigin::DEFAULT : Origin);
	}
	Reset();
}

void CPlasma::HitCharacter(CCharacter &Target)
{
	vec2 IntersectPos;
	CCharacter *pHitPlayer = GameWorld()->IntersectCharacter(
		m_Pos, m_Pos + m_Core, 0.0f, IntersectPos, nullptr, m_ForClientId);
	if(!pHitPlayer || pHitPlayer->Team() == pHitPlayer->TeamsCore()->TeamSuper())
		return;

	m_Freeze ? pHitPlayer->Freeze() : pHitPlayer->Unfreeze();
	Impact(Target, EExplosionOrigin::PRACTICE_CHARACTER);
}
