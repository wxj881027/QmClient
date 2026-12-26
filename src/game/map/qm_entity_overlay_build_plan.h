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
		START_LINE,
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
		case TILE_START: return START_LINE;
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

// 即时绘制中每格只归入一个类别。只合并相邻且颜色完全相同的可见类别。
struct SQmEntityTilePass
{
	using CPlan = CQmEntityOverlayBuildPlan;
	enum class ELayer
	{
		SPECIAL,
		SWITCH,
	};

	ColorRGBA m_Color;
	unsigned m_Categories = 0;

	static bool Filter(unsigned char Index, void *pContext)
	{
		const auto &Pass = *static_cast<const SQmEntityTilePass *>(pContext);
		return (Pass.m_Categories & (1u << CPlan::Classify(Index))) != 0;
	}

	template<typename TCategoryAlpha, typename TDraw>
	static void ForEach(ELayer Layer, ColorRGBA BaseColor, int OverlayPercent, TCategoryAlpha CategoryAlpha, TDraw Draw)
	{
		SQmEntityTilePass Pass;
		const bool Switch = Layer == ELayer::SWITCH;
		const int End = Switch ? CPlan::START_LINE : CPlan::NUM_CATEGORIES;
		for(int i = CPlan::DEATH; i < End; ++i)
		{
			// 开关基础层包括普通格和死亡格，起终点只属于游戏层和前景层。
			const bool SwitchBase = Switch && i == CPlan::DEATH;
			const auto Category = static_cast<CPlan::ECategory>(i);
			const ColorRGBA Color = SwitchBase || i >= CPlan::START_LINE ?
							BaseColor :
							ColorRGBA(1, 1, 1, QmComposeEntityOverlayAlpha(OverlayPercent, CategoryAlpha(Category)));
			if(Color.a <= 0.0f)
				continue;
			if(Pass.m_Categories && Pass.m_Color != Color)
			{
				Draw(Pass);
				Pass.m_Categories = 0;
			}
			Pass.m_Color = Color;
			Pass.m_Categories |= 1u << i;
			if(SwitchBase)
				Pass.m_Categories |= 1u << CPlan::NUM_CATEGORIES;
		}
		if(Pass.m_Categories)
			Draw(Pass);
	}
};

enum EQmEntityRenderStyle
{
	QM_ENTITY_STYLE_SKIN,
	QM_ENTITY_STYLE_SOLID,
	QM_ENTITY_STYLE_ENAMEL,
};

inline bool QmEntityRenderStyleUsesProceduralFill(int Style)
{
	return Style > QM_ENTITY_STYLE_SKIN;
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
	case CQmEntityOverlayBuildPlan::START_LINE:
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

// 地图实体图的主色只改色相/饱和度，亮度仍锚定语义色：死亡区不会因为地图
// 作者用了暗绿而看起来安全，冻结区也不会突然比死亡区更亮。
inline ColorRGBA QmMixEntityMapColor(const ColorRGBA &Palette, const ColorRGBA &MapColor, int Percent)
{
	const int Strength = std::clamp(Percent, 0, 100);
	if(Strength == 0 || MapColor.a <= 0.0f)
		return Palette;

	ColorHSLA MapHSLA = color_cast<ColorHSLA>(MapColor);
	MapHSLA.s = std::clamp(MapHSLA.s * 1.15f + 0.10f, 0.22f, 0.88f);
	ColorRGBA Tinted = color_cast<ColorRGBA>(MapHSLA);
	const float PaletteLuma = Palette.r * 0.2126f + Palette.g * 0.7152f + Palette.b * 0.0722f;
	const float MapLuma = Tinted.r * 0.2126f + Tinted.g * 0.7152f + Tinted.b * 0.0722f;
	const float LumaScale = std::clamp(PaletteLuma / std::max(MapLuma, 0.05f), 0.25f, 2.5f);
	Tinted.r = std::clamp(Tinted.r * LumaScale, 0.0f, 1.0f);
	Tinted.g = std::clamp(Tinted.g * LumaScale, 0.0f, 1.0f);
	Tinted.b = std::clamp(Tinted.b * LumaScale, 0.0f, 1.0f);
	const float Amount = Strength / 100.0f;
	ColorRGBA Result(
		Palette.r + (Tinted.r - Palette.r) * Amount,
		Palette.g + (Tinted.g - Palette.g) * Amount,
		Palette.b + (Tinted.b - Palette.b) * Amount,
		Palette.a);
	return Result;
}

enum class EQmEntityCheckpointState
{
	UNKNOWN,
	PASSED,
	NEXT,
	FUTURE,
};

// 只按本地角色当前的检查点编号推导，不依赖地图作者是否把编号连续排布。
inline EQmEntityCheckpointState QmEntityCheckpointState(int Number, int CurrentCheckpoint)
{
	if(Number <= 0 || CurrentCheckpoint <= 0)
		return EQmEntityCheckpointState::UNKNOWN;
	if(Number <= CurrentCheckpoint)
		return EQmEntityCheckpointState::PASSED;
	if(Number == CurrentCheckpoint + 1)
		return EQmEntityCheckpointState::NEXT;
	return EQmEntityCheckpointState::FUTURE;
}

inline ColorRGBA QmEntityCheckpointTint(EQmEntityCheckpointState State, const ColorRGBA &Base, float PassedTransition = 1.0f)
{
	ColorRGBA Result = Base;
	switch(State)
	{
	case EQmEntityCheckpointState::PASSED:
		// 已触发：转绿并降低饱和度，避免和仍可触发的金色抢注意力。
		{
			const float Amount = std::clamp(PassedTransition, 0.0f, 1.0f);
			const ColorRGBA Gold(1.0f, 0.83f, 0.36f, Base.a);
			const ColorRGBA Green(0.42f, 0.82f, 0.58f, Base.a * 0.82f);
			Result = ColorRGBA(
				Gold.r + (Green.r - Gold.r) * Amount,
				Gold.g + (Green.g - Gold.g) * Amount,
				Gold.b + (Green.b - Gold.b) * Amount,
				Gold.a + (Green.a - Gold.a) * Amount);
			break;
		}
	case EQmEntityCheckpointState::NEXT:
		Result = ColorRGBA(1.0f, 0.83f, 0.36f, Base.a);
		break;
	case EQmEntityCheckpointState::FUTURE:
		Result = ColorRGBA(0.95f, 0.78f, 0.42f, Base.a * 0.72f);
		break;
	case EQmEntityCheckpointState::UNKNOWN:
	default:
		break;
	}
	return Result;
}

#endif
