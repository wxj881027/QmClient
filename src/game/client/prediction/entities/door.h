/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_DOOR_H
#define GAME_CLIENT_PREDICTION_ENTITIES_DOOR_H

#include <game/client/laser_data.h>
#include <game/client/prediction/entity.h>
#include <game/collision.h>
#include <game/teamscore.h>

#include <cstdint>
#include <optional>

// 与客户端快照的 Inactive 判定保持一致：只有开关层、正编号、编号在范围内
// 且目标队伍关闭时才算关闭；编号越界的机关按开启处理。
inline bool QmPracticeSwitchActive(bool IsSwitchLayer, int Number, int Team, int NumSwitchers, bool SwitchStatus)
{
	if(!IsSwitchLayer || Number <= 0)
		return true;
	if(Number >= NumSwitchers)
		return true;
	return Team >= 0 && Team < NUM_DDRACE_TEAMS && SwitchStatus;
}

// 门的激光端点取碰撞长度，而不是快照里可能被 no-laser tile 截短的可视端点。
// 长度尚未建立时退回快照端点，避免实体初始化间隙画出零长度门。
inline vec2 QmPracticeDoorRenderEnd(vec2 Pos, vec2 SnapshotEnd, vec2 Direction, int Length)
{
	if(Length <= 0 || length(Direction) <= 0.0f)
		return SnapshotEnd;
	return Pos + Direction * (float)Length;
}

// 关门在快照里是收缩到 hub 的激光头，而不是整只消失；练习分支照此折叠。
inline vec2 QmPracticeDoorRenderEnd(vec2 Pos, vec2 SnapshotEnd, vec2 Direction, int Length, bool Active)
{
	if(!Active)
		return Pos;
	return QmPracticeDoorRenderEnd(Pos, SnapshotEnd, Direction, Length);
}

class CDoor : public CEntity
{
	friend class CGameWorld;
	// 仅世界持有有效排序链头时可读。主链变化后先覆盖全部链接再发布新链头。
	CDoor *m_pCollisionNext = nullptr;
	int64_t m_CollisionKey = 0;
	vec2 m_To;
	vec2 m_Direction;
	int m_Length;
	bool m_Active;
	bool m_GeometryDirty = true;
	// 副本从未登记开始。门离开地图时，登记对象按上次实际写入的范围撤销。
	CCollision::CDoorLine m_DoorLine;

	// 回滚只覆盖门自身的状态，排序链接和旧登记始终归目标世界。
	CDoor &operator=(const CDoor &Other) noexcept;
	void PublishCollision(CCollision::CDoorUpdate &Update);
	static int MapSide(vec2 Direction);
	int MapLength(int Side);

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_DOOR;

	struct SCollisionGeometry
	{
		vec2 m_Direction{0.0f, 0.0f};
		int m_Length = 0;
	};
	// 仅准备数值合法的写入几何，不执行逐像素遍历或证明帧预算。
	static std::optional<SCollisionGeometry> CalcCollisionGeometry(vec2 Pos, vec2 To, int Side, int ConfiguredLength, ivec2 MapSize);

	CDoor(CGameWorld *pGameWorld, int Id, const CLaserData *pData);
	// 副本只复制几何，不接管共享 CCollision 上的门碰撞端点：世界树里
	// 同一扇门同时存在于多个 CGameWorld 副本，只有权威世界负责销毁清理。
	CDoor(const CDoor &Other) noexcept;
	~CDoor() override;
	// 只建立渲染几何，不写共享碰撞；影子世界使用。
	void PrepareRenderGeometry();
	// 校验与诊断：只表示渲染几何是否成立，不代表当前开关是否打开。
	bool Active() const { return m_Active; }
	int Length() const { return m_Length; }
	bool Match(const CLaserData &Data) const;
	void Read(const CLaserData *pData);
	// 渲染层数据。几何与分支碰撞端点一致；开关关闭时折叠到 hub，与快照一致。
	CLaserData RenderData(int Team);
};

#endif // GAME_CLIENT_PREDICTION_ENTITIES_DOOR_H
