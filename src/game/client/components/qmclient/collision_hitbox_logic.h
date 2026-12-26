// 碰撞体积可视化的显示策略与几何辅助。
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_COLLISION_HITBOX_LOGIC_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_COLLISION_HITBOX_LOGIC_H

#include <base/dbg.h>
#include <base/vmath.h>

#include <engine/shared/config.h>

#include <game/client/components/qmclient/tile_viewport_range.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

struct SQmCollisionHitboxVisibility
{
	bool m_MapBorders;
	bool m_TeeCircle;
	bool m_TeeCheckPoints;
	bool m_ShieldPickups;
	bool m_HammerAndHook;
	bool m_ProjectilesAndLasers;
	bool m_FreezeProjectilesAndLasers;

	bool ShowLaser(bool FreezeLaser) const
	{
		return FreezeLaser ? m_FreezeProjectilesAndLasers : m_ProjectilesAndLasers;
	}
};

inline SQmCollisionHitboxVisibility ResolveQmCollisionHitboxVisibility(const CConfig &Config, bool ReplayView)
{
	const bool Enabled = Config.m_QmHitboxMode != 0;
	const bool Legacy = !Enabled && Config.m_QmShowCollisionHitbox != 0;
	return {
		Legacy || (Enabled && Config.m_QmHitboxShowMap),
		!ReplayView && Enabled && Config.m_QmHitboxShowTeeCollision,
		!ReplayView && (Legacy || (Enabled && Config.m_QmHitboxShowTeeFreeze)),
		Legacy || (Enabled && Config.m_QmHitboxShowPickups),
		!ReplayView && Enabled && Config.m_QmHitboxShowHammer,
		Enabled && Config.m_QmHitboxShowProjectiles,
		Enabled && Config.m_QmHitboxShowFreezeProjectiles,
	};
}

// 值的顺序也是游戏层与前景层重叠时的显示优先级。
enum ECollisionHitboxType : uint8_t
{
	HITBOX_NONE = 0,
	HITBOX_SOLID,
	HITBOX_FREEZE,
	HITBOX_DFREEZE,
	HITBOX_DEATH,
};

// 低四位保存类型，高四位保存外边。按行生成时只需和左、上两格各比较一次。
class CQmHitboxTile
{
	uint8_t m_Data;

public:
	enum
	{
		TOP = 1 << 4,
		BOTTOM = 1 << 5,
		LEFT = 1 << 6,
		RIGHT = 1 << 7,
		ALL_EDGES = TOP | BOTTOM | LEFT | RIGHT,
	};

	explicit CQmHitboxTile(ECollisionHitboxType Type) :
		m_Data(Type)
	{
		if(Type == HITBOX_FREEZE || Type == HITBOX_DFREEZE || Type == HITBOX_DEATH)
			m_Data |= ALL_EDGES;
	}

	ECollisionHitboxType Type() const { return static_cast<ECollisionHitboxType>(m_Data & ~ALL_EDGES); }
	int Edges() const { return m_Data & ALL_EDGES; }

	static void Append(std::vector<CQmHitboxTile> &vTiles, size_t Width, ECollisionHitboxType Type)
	{
		dbg_assert(Width > 0, "Invalid hitbox display width");
		const size_t Index = vTiles.size();
		auto &Tile = vTiles.emplace_back(Type);
		if(!Tile.Edges())
			return;
		if(Index % Width != 0 && vTiles[Index - 1].Type() == Type)
		{
			Tile.m_Data &= ~LEFT;
			vTiles[Index - 1].m_Data &= ~RIGHT;
		}
		if(Index >= Width && vTiles[Index - Width].Type() == Type)
		{
			Tile.m_Data &= ~TOP;
			vTiles[Index - Width].m_Data &= ~BOTTOM;
		}
	}
};

struct SQmHitboxTileRange
{
	ivec2 m_Begin;
	ivec2 m_End;
};

inline std::optional<SQmHitboxTileRange> QmCalcHitboxTileRange(vec2 ScreenMin, vec2 ScreenMax, ivec2 Pixels, ivec2 MapSize)
{
	if(MapSize.x <= 0 || MapSize.y <= 0)
		return std::nullopt;
	const auto Range = QmCalcTileViewportRange(ScreenMin, ScreenMax, Pixels);
	if(!Range)
		return std::nullopt;
	return SQmHitboxTileRange{
		{static_cast<int>(std::clamp(Range->m_StartX, 0.0, static_cast<double>(MapSize.x))), static_cast<int>(std::clamp(Range->m_StartY, 0.0, static_cast<double>(MapSize.y)))},
		{static_cast<int>(std::clamp(Range->m_EndX, 0.0, static_cast<double>(MapSize.x))), static_cast<int>(std::clamp(Range->m_EndY, 0.0, static_cast<double>(MapSize.y)))}};
}

// 分段数只决定单位圆方向；中心、半径和颜色仍由每次绘制决定。
class CQmHitboxCircleDirections
{
public:
	static constexpr int MIN_SEGMENTS = 8;
	static constexpr int MAX_SEGMENTS = 64;

private:
	std::array<std::array<vec2, MAX_SEGMENTS + 1>, MAX_SEGMENTS - MIN_SEGMENTS + 1> m_aaDirections{};
	std::array<bool, MAX_SEGMENTS - MIN_SEGMENTS + 1> m_aPrepared{};

public:
	// 各档位独立按需准备，不因角色和光束使用不同档位而反复失效。
	const vec2 *Get(int Segments)
	{
		dbg_assert(Segments >= MIN_SEGMENTS && Segments <= MAX_SEGMENTS, "unsupported hitbox circle segment count");
		const int Slot = Segments - MIN_SEGMENTS;
		auto &aDirections = m_aaDirections[Slot];
		if(!m_aPrepared[Slot])
		{
			const float Step = 2.0f * pi / Segments;
			for(int i = 0; i <= Segments; ++i)
			{
				// 保留原角度运算顺序及末端浮点值，不吸附到起点。
				const float Angle = Step * i;
				aDirections[i] = vec2(std::cos(Angle), std::sin(Angle));
			}
			m_aPrepared[Slot] = true;
		}
		return aDirections.data();
	}
};

inline int QmHitboxCircleSegments(float RadiusPixels)
{
	if(!(RadiusPixels > 0.0f))
		return CQmHitboxCircleDirections::MIN_SEGMENTS;
	// 用弦高上界 r * (pi / n)^2 / 2 选段数。
	constexpr float MaxChordErrorPixels = 0.25f;
	const float Segments = pi * std::sqrt(RadiusPixels / (2.0f * MaxChordErrorPixels));
	return static_cast<int>(std::ceil(std::clamp(Segments, static_cast<float>(CQmHitboxCircleDirections::MIN_SEGMENTS), static_cast<float>(CQmHitboxCircleDirections::MAX_SEGMENTS))));
}

struct SCollisionHitboxLine
{
	vec2 m_From;
	vec2 m_To;
};

constexpr int COLLISION_HITBOX_CAPSULE_MAX_ARC_SEGMENTS = 64;
constexpr int COLLISION_HITBOX_CAPSULE_MAX_LINES = 2 + COLLISION_HITBOX_CAPSULE_MAX_ARC_SEGMENTS * 2;

// 输出胶囊轮廓及边端点的外法线，直边与半圆共用接缝坐标。
// 零长度线段退化为圆；非正半径、非有限输入和长度溢出不输出线段。
template<typename TEmitEdge>
inline void BuildHitboxCapsuleEdges(vec2 From, vec2 To, float Radius, int ArcSegments, TEmitEdge &&EmitEdge)
{
	if(Radius <= 0.0f || !std::isfinite(Radius) || !std::isfinite(From.x) || !std::isfinite(From.y) || !std::isfinite(To.x) || !std::isfinite(To.y))
		return;

	ArcSegments = std::clamp(ArcSegments, 2, COLLISION_HITBOX_CAPSULE_MAX_ARC_SEGMENTS);
	// Subtracting two finite float coordinates can still overflow. Reject the
	// resulting vector before length/normalization rather than drawing garbage.
	const vec2 Delta = To - From;
	if(!std::isfinite(Delta.x) || !std::isfinite(Delta.y))
		return;
	const float SegmentLength = length(Delta);
	if(!std::isfinite(SegmentLength))
		return;
	if(SegmentLength <= 1e-6f)
	{
		const int CircleSegments = ArcSegments * 2;
		const vec2 First(1.0f, 0.0f);
		vec2 Previous = First;
		for(int Index = 1; Index < CircleSegments; ++Index)
		{
			const float Angle = 2.0f * pi * Index / CircleSegments;
			const vec2 Current(std::cos(Angle), std::sin(Angle));
			EmitEdge(From + Previous * Radius, From + Current * Radius, Previous, Current);
			Previous = Current;
		}
		EmitEdge(From + Previous * Radius, From + First * Radius, Previous, First);
		return;
	}

	const vec2 Direction = Delta / SegmentLength;
	const vec2 Normal(-Direction.y, Direction.x);
	EmitEdge(From + Normal * Radius, To + Normal * Radius, Normal, Normal);
	EmitEdge(To - Normal * Radius, From - Normal * Radius, -Normal, -Normal);

	const float DirectionAngle = std::atan2(Direction.y, Direction.x);
	const auto AppendArc = [&EmitEdge, ArcSegments, Radius](vec2 Center, float StartAngle, vec2 StartNormal) {
		vec2 Previous = StartNormal;
		for(int Index = 1; Index < ArcSegments; ++Index)
		{
			const float Angle = StartAngle - pi * Index / ArcSegments;
			const vec2 Current(std::cos(Angle), std::sin(Angle));
			EmitEdge(Center + Previous * Radius, Center + Current * Radius, Previous, Current);
			Previous = Current;
		}
		EmitEdge(Center + Previous * Radius, Center - StartNormal * Radius, Previous, -StartNormal);
	};

	// 终点半圆向线段前进方向鼓出，起点半圆向反方向鼓出。
	AppendArc(To, DirectionAngle + pi / 2.0f, Normal);
	AppendArc(From, DirectionAngle - pi / 2.0f, -Normal);
}

template<typename TEmitLine>
inline void BuildHitboxCapsuleOutline(vec2 From, vec2 To, float Radius, int ArcSegments, TEmitLine &&EmitLine)
{
	BuildHitboxCapsuleEdges(From, To, Radius, ArcSegments, [&](vec2 LineFrom, vec2 LineTo, vec2, vec2) {
		EmitLine(LineFrom, LineTo);
	});
}

// 仅需要中心线的调用方可按值取得轮廓。
inline std::vector<SCollisionHitboxLine> BuildHitboxCapsuleOutline(vec2 From, vec2 To, float Radius, int ArcSegments = 16)
{
	std::vector<SCollisionHitboxLine> vLines;
	BuildHitboxCapsuleOutline(From, To, Radius, ArcSegments, [&](vec2 LineFrom, vec2 LineTo) {
		if(vLines.empty())
			vLines.reserve(2 + 2 * std::clamp(ArcSegments, 2, COLLISION_HITBOX_CAPSULE_MAX_ARC_SEGMENTS));
		vLines.push_back({LineFrom, LineTo});
	});
	return vLines;
}

#endif
