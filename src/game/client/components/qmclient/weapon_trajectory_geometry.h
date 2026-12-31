#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WEAPON_TRAJECTORY_GEOMETRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WEAPON_TRAJECTORY_GEOMETRY_H

#include "collision_position.h"
#include "solid_quad_batch.h"

#include <engine/graphics.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

// 只约束显示采样的取整数值域，不改变共享碰撞实现或添加遍历预算。
inline bool QmWeaponTrajectoryCanTestBox(vec2 Position)
{
	const vec2 HalfSize = CCharacterCore::PhysicalSizeVec2() * 0.5f;
	return QmCollision::CanRoundPosition(Position - HalfSize) &&
	       QmCollision::CanRoundPosition(Position + HalfSize) &&
	       QmCollision::CanRoundPosition(Position + vec2(HalfSize.x, -HalfSize.y)) &&
	       QmCollision::CanRoundPosition(Position + vec2(-HalfSize.x, HalfSize.y));
}

inline bool QmTryPredictNinjaEndPosition(CCollision &Collision, vec2 Position, vec2 Direction, int MovementTicks, float Speed, vec2 Elasticity, vec2 &OutPosition) noexcept
{
	const float DirectionLength = length(Direction);
	if(!QmCollision::CanRoundPosition(Position) || !std::isfinite(DirectionLength) || DirectionLength < 0.0001f || MovementTicks < 0)
		return false;
	Direction = normalize(Direction);
	try
	{
		for(int i = 0; i < MovementTicks; ++i)
		{
			vec2 Velocity = Direction * Speed;
			const float Distance = length(Velocity);
			const vec2 Reach(std::abs(Velocity.x), std::abs(Velocity.y));
			// MoveBox会取整速度长度并探测盒角；先检查本步移动包络。
			if(!std::isfinite(Distance) || static_cast<double>(Distance) >= std::numeric_limits<int>::max() ||
				!QmWeaponTrajectoryCanTestBox(Position - Reach) || !QmWeaponTrajectoryCanTestBox(Position + Reach))
				return false;
			Collision.MoveBox(&Position, &Velocity, CCharacterCore::PhysicalSizeVec2(), Elasticity);
			if(!QmCollision::CanRoundPosition(Position))
				return false;
			const int MapIndex = Collision.GetMapIndex(Position);
			const int Teleport = Collision.IsTeleport(MapIndex);
			if(Teleport > 0 && !Collision.TeleOuts(Teleport - 1).empty())
				Position = Collision.TeleOuts(Teleport - 1)[0];
			if(!QmCollision::CanRoundPosition(Position))
				return false;
		}
		// 完整模拟后才发布；失败不留下中途位置供幽灵绘制。
		OutPosition = Position;
		return true;
	}
	catch(...)
	{
		// TeleOuts在缺少出口条目时也可能分配，失败不发布中途位置。
		return false;
	}
}

struct SQmWeaponTrajectoryHit
{
	int m_Tile;
	vec2 m_Impact;
	vec2 m_BeforeImpact;
	std::optional<vec2> m_TeleExit;
};

inline SQmWeaponTrajectoryHit QmTraceWeaponTrajectorySegment(CCollision &Collision, vec2 From, vec2 To)
{
	SQmWeaponTrajectoryHit Hit{};
	int TeleNumber = 0;
	Hit.m_Tile = Collision.IntersectLineTeleWeapon(From, To, &Hit.m_Impact, &Hit.m_BeforeImpact, &TeleNumber);
	if(Hit.m_Tile == TILE_TELEINWEAPON && TeleNumber > 0)
	{
		const auto &vExits = Collision.TeleOuts(TeleNumber - 1);
		// 服务端会随机选出口；辅助线固定预览第一个出口，避免每帧跳动。
		if(!vExits.empty())
			Hit.m_TeleExit = vExits.front();
	}
	return Hit;
}

// 各采样点独立淡出，重叠点照常绘制。
inline void QmDrawWeaponTrajectoryDots(IGraphics &Graphics, std::span<const vec2> Points, ColorRGBA Color, float Alpha, float HalfWidth)
{
	CQmSolidQuadBatch<> Batch;
	const float StartSize = 2.5f + HalfWidth * 1.5f;
	for(size_t i = 0; i < Points.size(); ++i)
	{
		const float T = Points.size() > 1 ? (float)i / (float)(Points.size() - 1) : 0.f;
		const float Fade = 1.f - T;
		if(Fade <= 0.f)
			continue;
		const float Radius = std::max(StartSize * Fade, HalfWidth);
		Color.a = Alpha * Fade;
		Batch.AddCircle<12>(Graphics, Points[i], Radius, IGraphics::NormalizeColor(Color));
	}
	Batch.Flush(Graphics);
}

struct SQmWeaponTrajectoryScratch
{
	// 各镜头可以有不同的投影。位置、方向、武器、动态地图时刻或样式变化时重新准备。
	struct SRequest
	{
		uint64_t m_Frame;
		uint64_t m_TeamRevision;
		int m_ClientId;
		int m_Weapon;
		vec2 m_Position;
		vec2 m_Direction;
		double m_QuadTime;
		bool m_QuadCollision;
		int m_Width;
		ColorRGBA m_Color;
		bool operator==(const SRequest &) const = default;
	};

	std::vector<vec2> m_vPoints;
	std::vector<IGraphics::CLineItem> m_vLineSegments;
	std::vector<IGraphics::TSolidQuad> m_vLineQuadSegments;
	vec2 m_LandingPos = vec2(0, 0);
	bool m_HasValidHit = false;
	std::optional<SRequest> m_Prepared;

	void Reset() noexcept
	{
		m_vPoints.clear();
		m_vLineSegments.clear();
		m_vLineQuadSegments.clear();
		m_LandingPos = vec2(0, 0);
		m_HasValidHit = false;
		m_Prepared.reset();
	}

	template<typename F>
	[[nodiscard]] bool PrepareFrame(const SRequest &Request, F &&Prepare) noexcept
	{
		if(m_Prepared && *m_Prepared == Request)
			return true;
		if(!TryPrepare([&] { return Prepare(m_LandingPos, m_HasValidHit); }))
			return false;
		m_Prepared = Request;
		return true;
	}

	template<typename F>
	[[nodiscard]] bool TryPrepare(F &&Prepare) noexcept
	{
		Reset();
		try
		{
			if(Prepare())
				return true;
		}
		catch(...)
		{
			// 可选轨迹准备失败时撤销前缀，后续玩家或帧可重新准备。
		}
		Reset();
		return false;
	}

	bool ReserveBounces(float BounceNum)
	{
		const float Count = BounceNum + 2.0f;
		if(!std::isfinite(Count) || static_cast<double>(Count) >= static_cast<double>(std::numeric_limits<std::size_t>::max()))
			return false;
		// 负反弹上限仍按原模拟在首撞后停止，不能转成巨大的无符号容量。
		if(Count > 0.0f)
			m_vLineSegments.reserve(static_cast<std::size_t>(Count));
		return true;
	}

	bool PrepareQuads(float HalfWidth, ColorRGBA Color)
	{
		const auto Packed = IGraphics::NormalizeColor(Color);
		m_vLineQuadSegments.clear();
		m_vLineQuadSegments.reserve(m_vLineSegments.size());
		for(const auto &Line : m_vLineSegments)
		{
			const vec2 From(Line.m_X0, Line.m_Y0);
			const vec2 To(Line.m_X1, Line.m_Y1);
			const vec2 Delta = To - From;
			const float Distance = length(Delta);
			if(!std::isfinite(Distance))
				return false;
			if(Distance < 0.0001f)
				continue;
			const vec2 Perp = normalize(vec2(-Delta.y, Delta.x));
			m_vLineQuadSegments.push_back({{{To + Perp * -HalfWidth, Packed}, {To + Perp * HalfWidth, Packed},
				{From + Perp * HalfWidth, Packed}, {From + Perp * -HalfWidth, Packed}}});
		}
		return !m_vLineQuadSegments.empty();
	}
};

#endif
