#ifndef GAME_MAP_QM_ENTITY_OVERLAY_BUILD_PLAN_H
#define GAME_MAP_QM_ENTITY_OVERLAY_BUILD_PLAN_H

#include <base/color.h>

#include <game/mapitems.h>

#include <algorithm>
#include <array>

// 实体砖的最终 alpha = 全局叠加比例 × 分类滑杆比例。
// 分类滑杆的 100 表示“原样”，因此必须再乘全局比例，而不是直接覆盖。
inline float QmComposeEntityOverlayAlpha(int OverlayPercent, int CategoryPercent)
{
	return std::clamp(OverlayPercent, 0, 100) / 100.0f * std::clamp(CategoryPercent, 0, 100) / 100.0f;
}

// 在基础实体层遍历时收集类别，只调度地图中实际存在的特殊覆盖层。
class CQmEntityOverlayBuildPlan
{
public:
	enum ECategory
	{
		DEATH,
		FREEZE,
		UNFREEZE,
		DEEP_FREEZE,
		DEEP_UNFREEZE,
		START,
		FINISH,
		NUM_CATEGORIES,
	};

	static ECategory Classify(int Index)
	{
		switch(Index)
		{
		case TILE_DEATH: return DEATH;
		case TILE_FREEZE:
		case TILE_LFREEZE: return FREEZE;
		case TILE_UNFREEZE:
		case TILE_LUNFREEZE: return UNFREEZE;
		case TILE_DFREEZE: return DEEP_FREEZE;
		case TILE_DUNFREEZE: return DEEP_UNFREEZE;
		case TILE_START: return START;
		case TILE_FINISH: return FINISH;
		default: return NUM_CATEGORIES;
		}
	}

	void Record(int Index, bool IncludeDeath = true)
	{
		const ECategory Category = Classify(Index);
		if(Category != NUM_CATEGORIES && (IncludeDeath || Category != DEATH))
			m_aPresent[Category] = true;
	}

	ECategory NextPresent(int Start = 0) const
	{
		for(int Category = Start; Category < NUM_CATEGORIES; ++Category)
		{
			if(m_aPresent[Category])
				return static_cast<ECategory>(Category);
		}
		return NUM_CATEGORIES;
	}

private:
	std::array<bool, NUM_CATEGORIES> m_aPresent{};
};

// 样式 1 使用完整程序化材质与动效；样式 2 仅保留底色和描边，方便低配与
// 竞技场景关闭高频纹理。
inline bool QmEntityRenderStyleUsesProceduralFill(int Style)
{
	return std::clamp(Style, 0, 2) != 0;
}

inline bool QmEntityProceduralFillReplacesCategory(int Style, CQmEntityOverlayBuildPlan::ECategory Category)
{
	if(!QmEntityRenderStyleUsesProceduralFill(Style) || Category >= CQmEntityOverlayBuildPlan::NUM_CATEGORIES)
		return false;
	return true;
}

inline bool QmEntityIsBlockCategory(CQmEntityOverlayBuildPlan::ECategory Category)
{
	return Category == CQmEntityOverlayBuildPlan::DEATH ||
	       Category == CQmEntityOverlayBuildPlan::FREEZE ||
	       Category == CQmEntityOverlayBuildPlan::UNFREEZE ||
	       Category == CQmEntityOverlayBuildPlan::DEEP_FREEZE ||
	       Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE;
}

inline ColorRGBA QmEntityProceduralFillColor(int Style, CQmEntityOverlayBuildPlan::ECategory Category, int OverlayPercent, int CategoryPercent)
{
	if(!QmEntityProceduralFillReplacesCategory(Style, Category))
		return ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);

	ColorRGBA Color;
	float BaseAlpha;
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::DEATH:
		Color = ColorRGBA(0xD64545u);
		BaseAlpha = 0.16f;
		break;
	case CQmEntityOverlayBuildPlan::FREEZE:
		Color = ColorRGBA(0x5AA9E6u);
		BaseAlpha = 0.22f;
		break;
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		Color = ColorRGBA(0xE08A3Cu);
		BaseAlpha = 0.18f;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Color = ColorRGBA(0x6B5BD6u);
		BaseAlpha = 0.26f;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Color = ColorRGBA(0xD89A3Cu);
		BaseAlpha = 0.18f;
		break;
	case CQmEntityOverlayBuildPlan::START:
		Color = ColorRGBA(0x2F9E63u);
		BaseAlpha = 0.20f;
		break;
	case CQmEntityOverlayBuildPlan::FINISH:
		Color = ColorRGBA(0xC9A227u);
		BaseAlpha = 0.22f;
		break;
	default:
		return ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
	}

	Color.a = BaseAlpha * QmComposeEntityOverlayAlpha(OverlayPercent, CategoryPercent);
	return Color;
}

#endif
