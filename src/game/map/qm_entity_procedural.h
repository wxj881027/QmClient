#ifndef GAME_MAP_QM_ENTITY_PROCEDURAL_H
#define GAME_MAP_QM_ENTITY_PROCEDURAL_H

#include <base/math.h>

#include <game/map/qm_entity_overlay_build_plan.h>

#include <algorithm>
#include <cmath>

enum
{
	QM_ENTITY_NEIGHBOR_LEFT = 1 << 0,
	QM_ENTITY_NEIGHBOR_RIGHT = 1 << 1,
	QM_ENTITY_NEIGHBOR_TOP = 1 << 2,
	QM_ENTITY_NEIGHBOR_BOTTOM = 1 << 3,
};

enum
{
	QM_ENTITY_CORNER_TOP_LEFT = 1 << 0,
	QM_ENTITY_CORNER_TOP_RIGHT = 1 << 1,
	QM_ENTITY_CORNER_BOTTOM_RIGHT = 1 << 2,
	QM_ENTITY_CORNER_BOTTOM_LEFT = 1 << 3,
};

// 程序化网格的低 4 位保存类型编号：1..7 对应实体分类，8/9 对应
// 可钩 / 不可钩墙体。墙体沿用同一套邻域缓存，轮廓与填充不会各算一套。
enum
{
	QM_ENTITY_GRID_NONE = 0,
	QM_ENTITY_GRID_WALL_SOLID = 8,
	QM_ENTITY_GRID_WALL_NOHOOK = 9,
};

inline bool QmEntityGridIsWallType(int Type)
{
	return Type == QM_ENTITY_GRID_WALL_SOLID || Type == QM_ENTITY_GRID_WALL_NOHOOK;
}

inline int QmEntityWallCategory(int Type)
{
	return Type == QM_ENTITY_GRID_WALL_NOHOOK ? 1 : 0;
}

struct SQmEntityMotion
{
	float m_Brightness = 1.0f;
	float m_ScrollX = 0.0f;
	float m_ScrollY = 0.0f;
	float m_Sweep = 0.0f;
};

struct SQmEntityMaterial
{
	bool m_Textured = false;
	float m_Period = 256.0f;
	vec2 m_Phase{};
	vec2 m_Scale{1.0f, 1.0f};
	float m_Rotation = 0.0f;
};

// 七段数字位：a=1,b=2,c=4,d=8,e=16,f=32,g=64。
inline unsigned QmEntitySevenSegmentMask(int Digit)
{
	static constexpr unsigned s_aMasks[10] = {
		0x3Fu, // 0: a b c d e f
		0x06u, // 1: b c
		0x5Bu, // 2: a b d e g
		0x4Fu, // 3: a b c d g
		0x66u, // 4: b c f g
		0x6Du, // 5: a c d f g
		0x7Du, // 6: a c d e f g
		0x07u, // 7: a b c
		0x7Fu, // 8: a b c d e f g
		0x6Fu, // 9: a b c d f g
	};
	return Digit >= 0 && Digit <= 9 ? s_aMasks[Digit] : 0u;
}

// 顶点颜色的低 16 位打包：低 4 位圆角，接着 3 位类别，第 7/8 位方向与翻转，
// 高 7 位在实体类里是亮度百分比，在数字类里是颜色变体。SVertex 没有额外属性，
// 因此用 R/G 两个字节承载，B/A 保持 255。
inline unsigned QmEntityPackCellBits(unsigned RoundedCorners, int Category, bool Horizontal = false, bool Reverse = false, unsigned Variant = 100)
{
	unsigned Packed = RoundedCorners & 0xFu;
	Packed |= ((unsigned)Category & 0x7u) << 4;
	if(Horizontal)
		Packed |= 1u << 7;
	if(Reverse)
		Packed |= 1u << 8;
	Packed |= (Variant & 0x7Fu) << 9;
	return Packed;
}

// 纹理坐标不再逐顶点取模：四边形跨周期边界时，取模会让相邻顶点跳到 0 附近，
// 插值后整格被拉成一整张纹理。材质本身可平铺，交给采样器的 REPEAT 处理即可。
inline vec2 QmEntityMaterialUV(vec2 Position, const SQmEntityMaterial &Material)
{
	vec2 P(Position.x / Material.m_Period, Position.y / Material.m_Period);
	if(Material.m_Rotation != 0.0f)
	{
		const float Cos = std::cos(Material.m_Rotation);
		const float Sin = std::sin(Material.m_Rotation);
		P = vec2(P.x * Cos - P.y * Sin, P.x * Sin + P.y * Cos);
	}
	P.x *= Material.m_Scale.x;
	P.y *= Material.m_Scale.y;
	return P + Material.m_Phase;
}

inline SQmEntityMaterial QmEntityMaterialForCategory(bool Textured, CQmEntityOverlayBuildPlan::ECategory Category, const SQmEntityMotion &Motion)
{
	constexpr float Pi = 3.14159265358979323846f;
	SQmEntityMaterial Material;
	Material.m_Textured = Textured;
	Material.m_Phase = vec2((int)Category * 0.173f + Motion.m_ScrollX, (int)Category * 0.117f + Motion.m_ScrollY);
	Material.m_Phase.x -= std::floor(Material.m_Phase.x);
	Material.m_Phase.y -= std::floor(Material.m_Phase.y);
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		// 横向波纹：纵向采样更快，和冻结的无方向颗粒拉开。
		Material.m_Scale = vec2(0.45f, 2.4f);
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Material.m_Scale = vec2(1.7f, 1.7f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Material.m_Scale = vec2(0.55f, 3.0f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	case CQmEntityOverlayBuildPlan::DEATH:
		Material.m_Scale = vec2(1.2f, 1.2f);
		Material.m_Rotation = Pi * 0.25f;
		break;
	default:
		break;
	}
	return Material;
}

inline float QmEntityMotionScale(int MotionLevel)
{
	switch(std::clamp(MotionLevel, 0, 2))
	{
	case 0: return 0.0f;
	case 2: return 1.6f;
	default: return 1.0f;
	}
}

// 单格四角只在区域外角收弧。只有一格宽的端头保持方头，避免把可通行宽度画窄。
inline unsigned QmEntityRoundedCornerMask(unsigned CardinalMask)
{
	const int CardinalCount = ((CardinalMask & QM_ENTITY_NEIGHBOR_LEFT) != 0) +
				  ((CardinalMask & QM_ENTITY_NEIGHBOR_RIGHT) != 0) +
				  ((CardinalMask & QM_ENTITY_NEIGHBOR_TOP) != 0) +
				  ((CardinalMask & QM_ENTITY_NEIGHBOR_BOTTOM) != 0);
	if(CardinalCount == 0)
		return QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT | QM_ENTITY_CORNER_BOTTOM_LEFT;
	if(CardinalCount == 1)
		return 0;

	unsigned Corners = 0;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_TOP)) == 0)
		Corners |= QM_ENTITY_CORNER_TOP_LEFT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_TOP)) == 0)
		Corners |= QM_ENTITY_CORNER_TOP_RIGHT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_BOTTOM)) == 0)
		Corners |= QM_ENTITY_CORNER_BOTTOM_RIGHT;
	if((CardinalMask & (QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_BOTTOM)) == 0)
		Corners |= QM_ENTITY_CORNER_BOTTOM_LEFT;
	return Corners;
}

// 2x2 四格中恰好一格为空时，格点处是区域的凹角；返回空格所在象限。
// 少于或多于一个空格都不是单侧补料能处理的拓扑。
template<typename F>
unsigned QmEntityConcaveEmptyQuadrant(int CornerX, int CornerY, F &&GetBlock)
{
	const bool NW = GetBlock(CornerX - 1, CornerY - 1) != 0;
	const bool NE = GetBlock(CornerX, CornerY - 1) != 0;
	const bool SW = GetBlock(CornerX - 1, CornerY) != 0;
	const bool SE = GetBlock(CornerX, CornerY) != 0;
	if((int)NW + (int)NE + (int)SW + (int)SE != 3)
		return 0;
	if(!NW)
		return QM_ENTITY_CORNER_TOP_LEFT;
	if(!NE)
		return QM_ENTITY_CORNER_TOP_RIGHT;
	if(!SE)
		return QM_ENTITY_CORNER_BOTTOM_RIGHT;
	return QM_ENTITY_CORNER_BOTTOM_LEFT;
}

inline SQmEntityMotion QmResolveEntityMotion(int Style, int MotionLevel, CQmEntityOverlayBuildPlan::ECategory Category, float TimeSeconds, float DistanceToLocalTiles)
{
	SQmEntityMotion Motion;
	if(Style != 1 || MotionLevel == 0)
		return Motion;

	const float Amount = QmEntityMotionScale(MotionLevel);
	const float TwoPi = 2.0f * 3.14159265358979323846f;
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::FREEZE:
		Motion.m_Brightness = 1.0f + 0.10f * Amount * std::sin(TwoPi * TimeSeconds / 3.2f);
		Motion.m_ScrollX = TimeSeconds * 0.018f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.009f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Motion.m_Brightness = 1.0f + 0.08f * Amount * std::sin(TwoPi * TimeSeconds / 2.6f + 1.3f);
		// 晶格频率按普通冻结的 1.8 倍推进。
		Motion.m_ScrollX = TimeSeconds * 0.032f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.016f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		Motion.m_Brightness = 1.0f + 0.06f * Amount * std::sin(TwoPi * TimeSeconds / 4.0f + 0.7f);
		Motion.m_ScrollY = -TimeSeconds * 0.035f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Motion.m_Brightness = 1.0f + 0.05f * Amount * std::sin(TwoPi * TimeSeconds / 3.4f + 2.1f);
		Motion.m_ScrollY = -TimeSeconds * 0.045f * Amount;
		break;
	case CQmEntityOverlayBuildPlan::DEATH:
	{
		const float Proximity = std::clamp(1.0f - DistanceToLocalTiles / 3.0f, 0.0f, 1.0f);
		const float Period = 3.0f + (1.4f - 3.0f) * Proximity;
		Motion.m_Brightness = 1.0f + 0.18f * Amount * Proximity * std::sin(TwoPi * TimeSeconds / Period);
		Motion.m_ScrollX = TimeSeconds * 0.012f * Amount;
		Motion.m_ScrollY = TimeSeconds * 0.021f * Amount;
		break;
	}
	case CQmEntityOverlayBuildPlan::START:
		Motion.m_Sweep = std::fmod(TimeSeconds / 0.8f, 1.0f);
		break;
	case CQmEntityOverlayBuildPlan::FINISH:
		Motion.m_Sweep = std::fmod(TimeSeconds / 2.2f, 1.0f);
		break;
	default:
		break;
	}
	return Motion;
}

// Death 只让边缘随距离呼吸，底色保持不变（4.4 逐类定义）。
inline float QmEntityFillBrightness(CQmEntityOverlayBuildPlan::ECategory Category, const SQmEntityMotion &Motion)
{
	return Category == CQmEntityOverlayBuildPlan::DEATH ? 1.0f : Motion.m_Brightness;
}

#endif
