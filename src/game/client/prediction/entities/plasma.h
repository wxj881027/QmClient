/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_PLASMA_H
#define GAME_CLIENT_PREDICTION_ENTITIES_PLASMA_H

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/laser_data.h>
#include <game/client/prediction/entity.h>
#include <game/client/prediction/tick_shift.h>

#include <optional>

class CPlasma : public CEntity
{
	friend class CGameWorld;
	CPlasma &operator=(const CPlasma &) = default;
	vec2 m_Core;
	bool m_Freeze;
	bool m_Explosive;
	int m_ForClientId;
	int m_EvalTick;
	int m_LifeTime;

	// 保存服务器给出的锚点，不让分支模拟或补拍写回。练习发射的炮弹没有快照历史。
	struct SObservation
	{
		vec2 m_Origin;
		vec2 m_Position;
		vec2 m_Direction;
		int m_Tick;
		int m_Age;
		int m_Connection;
		int m_Subtype;
		bool m_Paused;
		bool m_AgeUncertain;
	};
	std::optional<SObservation> m_Observation;
	bool MatchesSnapshot(const CLaserData &Data) const;
	void ReadSnapshot(const CLaserData &Data, const CLaserData *pPrevious);

	void Impact(CCharacter &Target, EExplosionOrigin Origin);
	void HitCharacter(CCharacter &Target);

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_PLASMA;
	static constexpr float ACCELERATION = 1.1f;
	CPlasma(const CPlasma &) = default;

	// 下一位置与下一次查询线段均准备完整后再提交，失败不改变当前位置和速度。
	static bool TryAdvance(vec2 &Position, vec2 &Velocity)
	{
		const vec2 NextPosition = Position + Velocity;
		const vec2 NextVelocity = Velocity * ACCELERATION;
		if(!QmCollision::CanRoundPosition(Position) || !QmCollision::CanRoundPosition(NextPosition) || !QmCollision::CanRoundPosition(NextPosition + NextVelocity))
			return false;
		Position = NextPosition;
		Velocity = NextVelocity;
		return true;
	}

	CPlasma(CGameWorld *pGameWorld, int Id, const CLaserData *pData);

	bool Match(const CLaserData &Data) const;
	void Read(const CLaserData *pData);
	[[nodiscard]] bool ShiftEvalTick(int64_t TickDelta, QmTickShift::EMode Mode = QmTickShift::EMode::COMMIT)
	{
		return QmTickShift::TryShiftFields(TickDelta, Mode, {&m_EvalTick});
	}
	// 分支机关炮的等离子只存在于预测世界；渲染层沿用服务器等离子同一种
	// LASERTYPE_PLASMA 数据，避免“实际冻结/爆炸，画面没有弹体”。
	CLaserData RenderData();

	void Reset();
	void Tick() override;
};

#endif // GAME_CLIENT_PREDICTION_ENTITIES_PLASMA_H
