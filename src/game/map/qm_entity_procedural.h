#ifndef GAME_MAP_QM_ENTITY_PROCEDURAL_H
#define GAME_MAP_QM_ENTITY_PROCEDURAL_H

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

struct SQmEntityMotion
{
	float m_Brightness = 1.0f;
	float m_ScrollX = 0.0f;
	float m_ScrollY = 0.0f;
	float m_Sweep = 0.0f;
};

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
