#include "practice_tick_shift.h"

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/prediction/tick_shift.h>

bool QmPractice::ShiftWorldTicks(CGameWorld &World, int64_t Delta, std::span<int> LastAttackTicks, QmTickShift::EMode Mode)
{
	if(Delta == 0)
		return true;

	if(!QmTickShift::TryShiftFields(Delta, Mode, {&World.m_GameTick}) || !World.m_PracticeGuns.ShiftTicks(Delta, Mode))
		return false;
	auto *pWrite = Mode == QmTickShift::EMode::COMMIT ? &World.EditSwitchers() : nullptr;
	for(size_t i = 0; i < World.Switchers().size(); ++i)
	{
		const auto &Row = World.Switchers()[i];
		for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
		{
			int End = Row.m_aEndTick[Team];
			int Last = Row.m_aLastUpdateTick[Team];
			if(!QmTickShift::TryShiftFields(Delta, Mode, {End > 0 ? &End : nullptr, Last > 0 ? &Last : nullptr}))
				return false;
			if(pWrite)
			{
				(*pWrite)[i].m_aEndTick[Team] = End;
				(*pWrite)[i].m_aLastUpdateTick[Team] = Last;
			}
		}
	}
	for(int &Tick : LastAttackTicks)
		if(!QmTickShift::TryShiftFields(Delta, Mode, {Tick >= 0 ? &Tick : nullptr}))
			return false;
	CGameWorld::CEntityIterator CharacterIterator(&World, CGameWorld::ENTTYPE_CHARACTER);
	while(CCharacter *pChar = static_cast<CCharacter *>(CharacterIterator.Next()))
		if(!pChar->ShiftTickBase(Delta, Mode))
			return false;
	CGameWorld::CEntityIterator ProjectileIterator(&World, CGameWorld::ENTTYPE_PROJECTILE);
	while(CProjectile *pProj = static_cast<CProjectile *>(ProjectileIterator.Next()))
		if(!pProj->ShiftStartTick(Delta, Mode))
			return false;
	CGameWorld::CEntityIterator LaserIterator(&World, CGameWorld::ENTTYPE_LASER);
	while(CLaser *pLaser = static_cast<CLaser *>(LaserIterator.Next()))
		if(pLaser->GetEvalTick() != -1 && !pLaser->ShiftEvalTick(Delta, Mode))
			return false;
	CGameWorld::CEntityIterator PlasmaIterator(&World, CGameWorld::ENTTYPE_PLASMA);
	while(CPlasma *pPlasma = static_cast<CPlasma *>(PlasmaIterator.Next()))
		if(!pPlasma->ShiftEvalTick(Delta, Mode))
			return false;
	CGameWorld::CEntityIterator LightIterator(&World, CGameWorld::ENTTYPE_LIGHT);
	while(CEntity *pEnt = LightIterator.Next())
		if(auto *pLight = dynamic_cast<CPracticeLight *>(pEnt); pLight && !pLight->ShiftEvalTick(Delta, Mode))
			return false;
	if(Mode == QmTickShift::EMode::COMMIT)
		World.ShiftMoverPhase(Delta);
	return true;
}

bool QmPractice::TryShiftTicks(CGameWorld &World, int64_t Delta, std::span<int> LastAttackTicks)
{
	if(Delta <= 0)
		return true;
	// 同一主线程内无回调/分配，检查与提交之间各时间字段不被其它 owner 改写。
	return ShiftWorldTicks(World, Delta, LastAttackTicks, QmTickShift::EMode::CHECK) && ShiftWorldTicks(World, Delta, LastAttackTicks, QmTickShift::EMode::COMMIT);
}

bool QmPractice::TrySetWorldTick(CGameWorld &World, int TargetTick)
{
	const int64_t Delta = static_cast<int64_t>(TargetTick) - World.GameTick();
	if(Delta >= 0)
		return TryShiftTicks(World, Delta, {});
	using QmTickShift::EMode;
	return ShiftWorldTicks(World, Delta, {}, EMode::CHECK) && ShiftWorldTicks(World, Delta, {}, EMode::COMMIT);
}
