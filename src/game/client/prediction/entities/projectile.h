/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_PROJECTILE_H
#define GAME_CLIENT_PREDICTION_ENTITIES_PROJECTILE_H

#include <game/client/prediction/entity.h>
#include <game/client/prediction/tick_shift.h>

#include <cstdint>

class CProjectileData;

class CProjectile : public CEntity
{
	friend class CGameWorld;
	CProjectile &operator=(const CProjectile &) = default;
	friend class CItems;

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_PROJECTILE;
	CProjectile(const CProjectile &) = default;

	CProjectile(
		CGameWorld *pGameWorld,
		int Type,
		int Owner,
		vec2 Pos,
		vec2 Dir,
		int Span,
		bool Freeze,
		bool Explosive,
		int SoundImpact,
		int Layer = 0,
		int Number = 0);

	CProjectileData GetData() const;

	void Tick() override;

	bool Match(const CProjectileData &Data) const;
	void SetBouncing(int Value);

	const vec2 &GetDirection() const { return m_Direction; }
	const int &GetOwner() const { return m_Owner; }
	const int &GetStartTick() const { return m_StartTick; }
	int64_t GetLifeSpan() const { return m_LifeSpan; }
	[[nodiscard]] bool ShiftStartTick(int64_t TickDelta, QmTickShift::EMode Mode = QmTickShift::EMode::COMMIT)
	{
		return QmTickShift::TryShiftFields(TickDelta, Mode, {&m_StartTick});
	}
	CProjectile(CGameWorld *pGameWorld, int Id, const CProjectileData *pProj);

private:
	int64_t CalcLifeSpan();
	vec2 m_Direction;
	int64_t m_LifeSpan;
	int m_Owner;
	int m_Type;
	int m_SoundImpact;
	int m_StartTick;
	bool m_Explosive;
	// 旧协议只能依据弹道猜测发射者，不能用这个猜测决定死亡时销毁子弹。
	bool m_InferredOwner = false;

	// DDRace

	int m_Bouncing;
	bool m_Freeze;
	int m_TuneZone;
	int m_RenderSlot = -1;
};

#endif
