// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QM_ICON_H
#define GAME_CLIENT_QM_ICON_H

#include "qm_icon_color_policy.h"

#include <base/color.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/QmUi/QmTheme.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

enum class EQmIcon
{
#define QM_ICON_ENTRY(Id, Name, Codepoint) Id,
#define QM_ICON_ALIAS QM_ICON_ENTRY
#include "qm_icon_registry.inc"
#undef QM_ICON_ENTRY
#undef QM_ICON_ALIAS
	COUNT,
};

enum class EQmIconState
{
	NORMAL = 0,
	HOVER,
	ACTIVE,
	DISABLED,
};

inline int NormalizeQmIconWeight(const int Weight)
{
	// 旧双色调和非法配置回退到默认 Bold；Thin 与 Light 共享同一套资源。
	return Weight >= 0 && Weight <= 4 ? Weight : 1;
}

// 与文字渲染器 ActualSize 的 round_truncate 及 GetGlyph 的范围钳制一致。
inline int QmIconRasterPixelSize(float FontSize, float PixelScale)
{
	const float PixelSize = FontSize * PixelScale;
	// NaN 不会被 clamp 夹住；无定义的乘积回退到最小像素档后再转整数。
	return std::isnan(PixelSize) ? 6 : round_truncate(std::clamp(PixelSize, 6.0f, 128.0f));
}

// 字体图标在目标方框中保留一致的内边距。
inline float QmIconFontSize(const CUIRect &Rect)
{
	return std::min(Rect.w, Rect.h) * 0.8f;
}

// 字形墨迹高度（占 em 的比例），fontTools 实测。**同字号并排 ≠ 视觉等大**：
// 方框类只占 0.750，星形占 0.844，同字号摆在一起星形会明显高出一截。
// 并排的动作图标统一走「先定墨迹高，再反算各自字号」（QmIconInkFontSize），
// 盒与格间距仍按盒统一，于是视觉等高、格宽也齐。
// 未列出的图标按方框类 0.75 兜底：Phosphor 常规图标的墨迹集中在 0.72~0.78。
inline float QmIconInkHeightRatio(const EQmIcon Icon)
{
	switch(Icon)
	{
	case EQmIcon::STAR:
		return 0.844f;
	case EQmIcon::SQUARE_PLUS:
	case EQmIcon::SQUARE_MINUS:
	default:
		return 0.750f;
	}
}

// 目标墨迹高 → 该图标的 em 字号（字号 = 墨迹高 / 字形墨迹比）。
inline float QmIconInkFontSize(const EQmIcon Icon, const float InkHeight)
{
	const float Ratio = QmIconInkHeightRatio(Icon);
	return Ratio > 0.0f ? InkHeight / Ratio : InkHeight;
}

// Phosphor cell-signal 家族的字形 bbox 实测 em 占比（upm=1024，fontTools 度量）：
// HIGH 0.56 / MEDIUM 0.41 / LOW 0.25 / NONE 0.09。信号柱家族本体远小于
// USERS(约 0.8) 等常规图标，按同一字号绘制时视觉尺寸逐档塌缩（NONE 只剩
// 一个小点）。
// 用户校准（两档观感最好）：以 LOW 档的补偿倍数 2.0 为基准放大整组，
// 四档字号一致 → 柱线粗细完全一致，视觉高度恢复字形本来的阶梯比例
// （四格最高、逐档变矮，与系统状态栏信号一致）。放大后 HIGH 视觉高度
// 2.0×0.56=1.12 方框占比，超出方框部分被 TEXTALIGN_MC 居中裁出——
// 需要同时把方框加大，由调用方（灵动岛状态区占位）按 HIGH 档实际
// 视觉高度给足空间。
// 非信号家族图标不受补偿影响，返回与 QmIconFontSize 一致的字号。
inline bool QmSignalIconFamily(EQmIcon Icon)
{
	switch(Icon)
	{
	case EQmIcon::CELL_SIGNAL_HIGH:
	case EQmIcon::CELL_SIGNAL_MEDIUM:
	case EQmIcon::CELL_SIGNAL_LOW:
	case EQmIcon::CELL_SIGNAL_NONE: return true;
	default: return false;
	}
}

inline float QmSignalIconAmplification()
{
	// 用户校准：整组 1.5×。四档同字号 → 柱线粗细一致，最高档墨迹高度
	// 1.5×0.5625=0.844 方框字号，四档墨迹全部留在占位方框内
	// （占位方框取灵动岛胶囊 0.7 高，见 hud_media_island_logic.h），
	// 垂直居中天然对称、切换不跳。1.15× 实测在胶囊里偏小（用户反馈）。
	constexpr float Amplification = 1.5f;
	return Amplification;
}

inline float QmSignalIconFontSize(const CUIRect &Rect, EQmIcon Icon)
{
	if(!QmSignalIconFamily(Icon))
		return QmIconFontSize(Rect);
	return QmIconFontSize(Rect) * QmSignalIconAmplification();
}

// HIGH 档在整组统一放大后的实际视觉高度（字号的 bbox 占比），
// 调用方用它决定占位方框边长，避免放大后的字形超出方框被误解。
inline float QmSignalIconMaxVisualSize(float IconSlotSize)
{
	// 最高档（HIGH）字形的墨迹视觉高度 = 统一字号 × bbox 高占比。
	return QmSignalIconAmplification() * 0.5625f * QmIconFontSize(CUIRect{0, 0, IconSlotSize, IconSlotSize});
}

inline ColorRGBA QmUiIconColor(const ColorRGBA &Color, const int ConfiguredColor, const unsigned int CustomColor = 0xFFFFFFFF, const double RainbowTime = 0.0)
{
	ColorRGBA Result;
	switch(ConfiguredColor)
	{
	case 2:
		Result = ui_token::color::TEXT_FORCED_DARK.WithAlpha(Color.a);
		break;
	case 3:
		Result = color_cast<ColorRGBA>(ColorHSLA(CustomColor));
		Result.a = Color.a;
		break;
	case 4:
		Result = color_cast<ColorRGBA>(ColorHSLA(static_cast<float>(std::fmod(std::fmod(RainbowTime, 5.0) + 5.0, 5.0) / 5.0), 0.75f, 0.6f, Color.a));
		break;
	case 1:
	default:
		Result = ColorRGBA(1.0f, 1.0f, 1.0f, Color.a);
		break;
	}
	return Result;
}

// 好友、收藏与禁用覆盖层等保持语义色；作用域退出恢复嵌套前的策略。
class CQmIconSemanticColorScope
{
	inline static thread_local bool s_KeepSemanticColor = false;
	bool m_Previous;

public:
	CQmIconSemanticColorScope(bool KeepSemanticColor = true) : m_Previous(s_KeepSemanticColor) { s_KeepSemanticColor = s_KeepSemanticColor || KeepSemanticColor; }
	~CQmIconSemanticColorScope() { s_KeepSemanticColor = m_Previous; }
	CQmIconSemanticColorScope(const CQmIconSemanticColorScope &) = delete;
	CQmIconSemanticColorScope &operator=(const CQmIconSemanticColorScope &) = delete;
	static bool Active() { return s_KeepSemanticColor; }
};

// 每帧只采样一次时钟，先以 double 缩到五秒周期，再参与 RGB 运算。
class CQmIconFrameColorClock
{
	inline static double s_Time = 0.0;

public:
	static void BeginFrame(double Time) { s_Time = std::isfinite(Time) ? std::fmod(Time, 5.0) : 0.0; }
	static double Time() { return s_Time; }
};

// 好友与收藏共用语义图标识别，缓存与回退绘制保持一致。
inline bool QmUiIconHasSemanticColor(EQmIcon Icon)
{
	return Icon == EQmIcon::HEART || Icon == EQmIcon::STAR;
}

// 连接质量图标颜色模式：档位语义色 / 跟随全局图标色 / 自定义色。
inline constexpr int QM_SIGNAL_COLOR_QUALITY = 1;
inline constexpr int QM_SIGNAL_COLOR_GLOBAL = 2;
inline constexpr int QM_SIGNAL_COLOR_CUSTOM = 3;

inline int QmSignalIconColorMode()
{
	const int Mode = g_Config.m_QmHudIslandSignalColorMode;
	return Mode >= QM_SIGNAL_COLOR_QUALITY && Mode <= QM_SIGNAL_COLOR_CUSTOM ? Mode : QM_SIGNAL_COLOR_QUALITY;
}

// 连接质量图标的最终颜色由调用者按网络档位传入（hud.cpp 的
// HudConnectionQualityColor），此处只决定"是否采用"：档位模式保留
// 调用方颜色；全局/自定义模式替换 RGB、沿用调用方 alpha。
// 采用 friend/favorite 同款"配置驱动语义色"模式，独立于全局图标色。
inline ColorRGBA ConfiguredQmSignalIconColor(const ColorRGBA &QualityColor, const ColorRGBA &CallerColor)
{
	switch(QmSignalIconColorMode())
	{
	case QM_SIGNAL_COLOR_CUSTOM:
		return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHudIslandSignalColor)).WithAlpha(QualityColor.a);
	case QM_SIGNAL_COLOR_GLOBAL:
		return QmUiIconColor(QualityColor, qm_icon_settings::CustomColorEnabled(g_Config.m_QmUiIconColor, g_Config.m_QmUiIconCustomColorEnabled) ? 3 : g_Config.m_QmUiIconColor, g_Config.m_QmUiIconCustomColor, CQmIconFrameColorClock::Time());
	default:
		return QualityColor;
	}
}

// 收藏开关的星标必须靠字形本身表达状态：未收藏空心、已收藏实心。全局
// 「实心收藏图标」只是收藏徽标的外观偏好，沿用到开关上会让两态同形、无法辨认，
// 因此开关绘制期间用本作用域显式指定实心态，退出时恢复外层选择。
class CQmFavoriteStarFillScope
{
	inline static thread_local std::optional<bool> s_Filled;
	std::optional<bool> m_Previous;

public:
	explicit CQmFavoriteStarFillScope(bool Filled) :
		m_Previous(s_Filled) { s_Filled = Filled; }
	~CQmFavoriteStarFillScope() { s_Filled = m_Previous; }
	CQmFavoriteStarFillScope(const CQmFavoriteStarFillScope &) = delete;
	CQmFavoriteStarFillScope &operator=(const CQmFavoriteStarFillScope &) = delete;
	static std::optional<bool> Override() { return s_Filled; }
};

// 好友爱心开关的实心态覆盖：与社区收藏星一致，由「当前是否为好友」决定，
// 不受全局「实心好友图标」徽标偏好影响。
class CQmFriendHeartFillScope
{
	inline static thread_local std::optional<bool> s_Filled;
	std::optional<bool> m_Previous;

public:
	explicit CQmFriendHeartFillScope(bool Filled) :
		m_Previous(s_Filled) { s_Filled = Filled; }
	~CQmFriendHeartFillScope() { s_Filled = m_Previous; }
	CQmFriendHeartFillScope(const CQmFriendHeartFillScope &) = delete;
	CQmFriendHeartFillScope &operator=(const CQmFriendHeartFillScope &) = delete;
	static std::optional<bool> Override() { return s_Filled; }
};

// 语义图标实心态：两个开关彼此独立，互不影响；其余图标不受控。
// 实心沿用同一 Phosphor 码位、仅切换到随包 Fill 字面（EFontPreset::ICON_FONT_FILL），
// 字体实测：heart/star 在 Fill 字面为 1 轮廓实心，Regular/Bold/Light 为 2 轮廓空心。
inline bool QmUiIconFilledStyle(EQmIcon Icon)
{
	if(Icon == EQmIcon::STAR)
	{
		// 收藏开关的临时字形覆盖优先于全局徽标偏好。
		if(const std::optional<bool> Override = CQmFavoriteStarFillScope::Override(); Override.has_value())
			return *Override;
		return g_Config.m_QmUiFavoriteIconFilled != 0;
	}
	if(Icon == EQmIcon::HEART)
	{
		// 好友爱心开关的临时字形覆盖优先于全局徽标偏好。
		if(const std::optional<bool> Override = CQmFriendHeartFillScope::Override(); Override.has_value())
			return *Override;
		return g_Config.m_QmUiFriendIconFilled != 0;
	}
	return false;
}

// 字体图标在最终绘制时使用同一颜色策略，保留各自状态 alpha。
inline ColorRGBA ConfiguredQmUiIconColor(const ColorRGBA &Color, EQmIcon Icon = EQmIcon::COUNT)
{
	if(CQmIconSemanticColorScope::Active())
		return Color;
	// 好友与收藏独立着色，沿用调用者的禁用、悬停与动画透明度。
	if(QmUiIconHasSemanticColor(Icon))
	{
		const unsigned SemanticColor = Icon == EQmIcon::HEART ? g_Config.m_QmUiFriendIconColor : g_Config.m_QmUiFavoriteIconColor;
		return color_cast<ColorRGBA>(ColorHSLA(SemanticColor)).WithAlpha(Color.a);
	}
	const int Preset = qm_icon_settings::CustomColorEnabled(g_Config.m_QmUiIconColor, g_Config.m_QmUiIconCustomColorEnabled) ? 3 : g_Config.m_QmUiIconColor;
	if(Preset != 4)
		return QmUiIconColor(Color, Preset, g_Config.m_QmUiIconCustomColor);

	return QmUiIconColor(Color, Preset, g_Config.m_QmUiIconCustomColor, CQmIconFrameColorClock::Time());
}

// 字体图标共用实际背景保护策略。
inline ColorRGBA ConfiguredQmUiIconContrastColor(const ColorRGBA &Primary)
{
	if(CUiScopedSurfaceText::HasKnownSurface())
		return QmUiIconSurfaceProtection(Primary, CUiScopedSurfaceText::CurrentSurface());
	// 地图像素未知时保留弱保护，不能把默认深色背板当作真实背景。
	// 彩虹固定深色保护，不随本体亮度越界而黑白闪变。
	const bool Rainbow = !CQmIconSemanticColorScope::Active() && g_Config.m_QmUiIconColor == 4 && !qm_icon_settings::CustomColorEnabled(g_Config.m_QmUiIconColor, g_Config.m_QmUiIconCustomColorEnabled);
	const ColorRGBA Protection = Rainbow ? ColorRGBA(0, 0, 0, Primary.a) : QmUiIconContrastColor(Primary);
	return Protection.WithMultipliedAlpha(0.35f);
}

struct SQmIconStyle
{
	ColorRGBA m_Normal{qm_theme::ICON.m_Normal};
	ColorRGBA m_Hover{qm_theme::ICON.m_Hover};
	ColorRGBA m_Active{qm_theme::ICON.m_Active};
	ColorRGBA m_Disabled{qm_theme::ICON.m_Disabled};

	ColorRGBA Color(EQmIconState State) const
	{
		switch(State)
		{
		case EQmIconState::HOVER: return m_Hover;
		case EQmIconState::ACTIVE: return m_Active;
		case EQmIconState::DISABLED: return m_Disabled;
		default: return m_Normal;
		}
	}
};

// 字体图标提交计数仅用于已启用的性能诊断，普通路径不计时不分配。
class CQmIconDrawDiagnostics
{
	inline static uint64_t s_Draws = 0;

public:
	static void Record(int Count = 1)
	{
		if(Count > 0 && g_Config.m_QmPerfEnabled)
			s_Draws += Count;
	}
	static uint64_t Take() { return std::exchange(s_Draws, 0); }
};

class CQmIconRegistry
{
public:
	static const char *IconName(EQmIcon Icon)
	{
		switch(Icon)
		{
#define QM_ICON_ENTRY(Id, Name, Codepoint) \
	case EQmIcon::Id: return Name;
#define QM_ICON_ALIAS QM_ICON_ENTRY
#include "qm_icon_registry.inc"
#undef QM_ICON_ENTRY
#undef QM_ICON_ALIAS
		default: return "";
		}
	}

	// 仅接受一个完整字形，正文与混合文本不进入图标绘制路径。
	static EQmIcon IconFromGlyph(const char *pText, int Length = -1)
	{
		if(pText == nullptr || Length == 0)
			return EQmIcon::COUNT;
		char aGlyph[5];
		if(Length >= 0)
		{
			if(Length > 4)
				return EQmIcon::COUNT;
			mem_copy(aGlyph, pText, Length);
			aGlyph[Length] = '\0';
			pText = aGlyph;
		}
		if(!pText[0])
			return EQmIcon::COUNT;
		const char *pEnd = pText;
		const int Codepoint = str_utf8_decode(&pEnd);
		if((Length < 0 && *pEnd != '\0') || (Length >= 0 && pEnd - pText != Length))
			return EQmIcon::COUNT;
		switch(Codepoint)
		{
#define QM_ICON_ENTRY(Id, Name, Codepoint) \
	case Codepoint: return EQmIcon::Id;
#define QM_ICON_ALIAS(Id, Name, Codepoint)
#include "qm_icon_registry.inc"
#undef QM_ICON_ENTRY
#undef QM_ICON_ALIAS
		default: return EQmIcon::COUNT;
		}
	}

	static int Codepoint(EQmIcon Icon)
	{
		switch(Icon)
		{
#define QM_ICON_ENTRY(Id, Name, Codepoint) \
	case EQmIcon::Id: return Codepoint;
#define QM_ICON_ALIAS QM_ICON_ENTRY
#include "qm_icon_registry.inc"
#undef QM_ICON_ENTRY
#undef QM_ICON_ALIAS
		default: return 0;
		}
	}
};

#endif
