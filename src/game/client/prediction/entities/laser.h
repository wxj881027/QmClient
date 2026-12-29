/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_LASER_H
#define GAME_CLIENT_PREDICTION_ENTITIES_LASER_H

#include <game/client/prediction/entity.h>
#include <game/client/prediction/tick_shift.h>

class CLaserData;

class CLaser : public CEntity
{
	friend class CGameWorld;
	CLaser &operator=(const CLaser &) = default;

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_LASER;
	CLaser(const CLaser &) = default;

	CLaser(CGameWorld *pGameWorld, vec2 Pos, vec2 Direction, float StartEnergy, int Owner, int Type);

	void Tick() override;

	const vec2 &GetFrom() const { return m_From; }
	const int &GetOwner() const { return m_Owner; }
	const int &GetEvalTick() const { return m_EvalTick; }
	[[nodiscard]] bool ShiftEvalTick(int64_t TickDelta, QmTickShift::EMode Mode = QmTickShift::EMode::COMMIT)
	{
		return QmTickShift::TryShiftFields(TickDelta, Mode, {&m_EvalTick});
	}
	CLaser(CGameWorld *pGameWorld, int Id, const CLaserData *pLaser);
	bool Match(const CLaserData &Data) const;
	CLaserData GetData() const;

protected:
	bool HitCharacter(vec2 From, vec2 To);
	void DoBounce();
	void Discard();

private:
	vec2 m_From;
	vec2 m_Dir;
	float m_Energy;
	int m_Bounces;
	int m_EvalTick;
	int m_Owner;
	bool m_ZeroEnergyBounceInLastTick;

	// DDRace

	vec2 m_PrevPos;
	int m_Type;
	int m_TuneZone;
	int m_RenderSlot = -1;
};

#endif
