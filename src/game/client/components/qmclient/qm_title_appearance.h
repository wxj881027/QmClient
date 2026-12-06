#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_APPEARANCE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_APPEARANCE_H

#include <base/color.h>
#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cmath>

inline constexpr int QM_TITLE_MAX_CODEPOINTS = 8;
inline constexpr int QM_TITLE_TEXT_SIZE = 4 * QM_TITLE_MAX_CODEPOINTS + 1;

enum class EQmTitleBadgeStyle
{
	MOON,
	SUN,
	EARTH,
	MORNING_STAR,
	BLACK_HOLE,
};

enum class EQmTitleBackdropShape
{
	PILL,
	AURA,
	HORIZON,
};

enum class EQmTitleTextColorMode
{
	FOLLOW_GRADIENT,
	FOLLOW_SOLID,
	CLASSIC,
	CUSTOM,
};

struct SQmTitleBadgeTheme
{
	const char *m_pId;
	unsigned m_Color;
	double m_Period;
	float m_DarkBias;
	float m_HueShift;
};

inline constexpr std::array<SQmTitleBadgeTheme, 5> QM_TITLE_BADGE_THEMES = {{
	{"moon", 0xa879e8, 6.0, 0.00f, 0.045f},
	{"sun", 0xe5a032, 12.0, 0.01f, -0.040f},
	{"earth", 0x3fa0e8, 8.0, -0.01f, -0.050f},
	{"morning_star", 0xe8c86e, 4.0, 0.00f, 0.030f},
	{"black_hole", 0xe8722a, 6.0, -0.06f, -0.035f},
}};
inline constexpr std::array<const char *, 3> QM_TITLE_BACKDROP_IDS = {"pill", "aura", "horizon"};
inline constexpr std::array<const char *, 4> QM_TITLE_TEXT_COLOR_IDS = {"follow_gradient", "follow_solid", "classic", "custom"};

inline const SQmTitleBadgeTheme &QmTitleBadgeTheme(EQmTitleBadgeStyle Style)
{
	return QM_TITLE_BADGE_THEMES[static_cast<int>(Style)];
}

struct SQmTitleAppearance
{
	EQmTitleBadgeStyle m_Style = EQmTitleBadgeStyle::MOON;
	unsigned m_Color = QM_TITLE_BADGE_THEMES[0].m_Color;
	int m_Opacity = 100;
	int m_TextStyle = 0;
	bool m_BackdropEnabled = true;
	EQmTitleBackdropShape m_BackdropShape = EQmTitleBackdropShape::PILL;
	bool m_ShowLogo = true;
	EQmTitleTextColorMode m_TextColorMode = EQmTitleTextColorMode::FOLLOW_GRADIENT;
	unsigned m_TextColor = 0xffffff;
	bool m_TextBrackets = true;
	bool m_TextShimmer = true;

	bool operator==(const SQmTitleAppearance &Other) const = default;
};

inline const char *QmTitleBadgeStyleId(EQmTitleBadgeStyle Style) { return QmTitleBadgeTheme(Style).m_pId; }
inline unsigned QmTitleBadgeDefaultColor(EQmTitleBadgeStyle Style) { return QmTitleBadgeTheme(Style).m_Color; }

inline SQmTitleAppearance QmLegacyTitleAppearance(SQmTitleAppearance Appearance)
{
	if(Appearance.m_TextStyle > 0)
	{
		Appearance.m_BackdropEnabled = false;
		Appearance.m_TextColorMode = EQmTitleTextColorMode::CLASSIC;
	}
	return Appearance;
}

inline bool QmTitleNeedsExtendedAppearance(const SQmTitleAppearance &Appearance)
{
	const auto Legacy = QmLegacyTitleAppearance({Appearance.m_Style, Appearance.m_Color, Appearance.m_Opacity, Appearance.m_TextStyle});
	return Appearance != Legacy;
}

inline unsigned QmTitleThemeConfigColor(EQmTitleBadgeStyle Style)
{
	return color_cast<ColorHSLA>(ColorRGBA(QmTitleBadgeDefaultColor(Style))).Pack(false);
}

inline unsigned QmTitleThemeConfigAfterStyleChange(EQmTitleBadgeStyle Old, EQmTitleBadgeStyle New, unsigned ConfigColor)
{
	return ConfigColor == QmTitleThemeConfigColor(Old) ? QmTitleThemeConfigColor(New) : ConfigColor;
}

inline unsigned QmTitleThemeRgb(EQmTitleBadgeStyle Style, unsigned ConfigColor)
{
	return ConfigColor == QmTitleThemeConfigColor(Style) ? QmTitleBadgeDefaultColor(Style) :
							       color_cast<ColorRGBA>(ColorHSLA(ConfigColor)).Pack(false);
}

inline constexpr float QM_TITLE_BADGE_HEIGHT = 24.0f;
inline constexpr float QM_TITLE_BADGE_LABEL_FONT_SIZE = 16.0f;
inline constexpr float QM_TITLE_BADGE_STAGE_WIDTH = 27.5f;

inline float QmNameplateTitleHeight(float NameFontSize, int ScalePercent)
{
	return std::max(0.0f, NameFontSize) * 0.8f * std::clamp(ScalePercent, 50, 200) / 100.0f;
}

inline float QmTitleBadgeLabelFontSize(float Height)
{
	return std::max(0.0f, Height) * QM_TITLE_BADGE_LABEL_FONT_SIZE / QM_TITLE_BADGE_HEIGHT;
}

inline float QmTitleBadgeLeftPad(bool ShowLogo) { return ShowLogo ? 26.5f : 10.5f; }

inline vec2 QmTitleBadgeSize(float LabelWidth, float LabelFontSize, bool ShowLogo = true)
{
	const float Scale = std::max(0.0f, LabelFontSize) / QM_TITLE_BADGE_LABEL_FONT_SIZE;
	return vec2(std::max(66.0f * Scale, LabelWidth + (QmTitleBadgeLeftPad(ShowLogo) + QM_TITLE_BADGE_STAGE_WIDTH) * Scale), QM_TITLE_BADGE_HEIGHT * Scale);
}

inline float QmTitleOpacity(const SQmTitleAppearance &Appearance, float Alpha)
{
	return std::clamp(Alpha, 0.0f, 1.0f) * std::clamp(Appearance.m_Opacity, 0, 100) / 100.0f;
}

struct SQmTitleBadgePalette
{
	ColorRGBA m_BgDeep;
	ColorRGBA m_BgGlow;
	ColorRGBA m_NebulaDeep;
	ColorRGBA m_Border;
	ColorRGBA m_BorderBright;
	ColorRGBA m_Accent;
	ColorRGBA m_CoreBright;
	ColorRGBA m_TextOnBgStart;
	ColorRGBA m_TextOnBgEnd;
	ColorRGBA m_TextNoBgStart;
	ColorRGBA m_TextNoBgEnd;
};

inline SQmTitleBadgePalette QmTitleBadgePalette(const SQmTitleAppearance &Appearance, float Alpha = 1.0f)
{
	const auto &Theme = QmTitleBadgeTheme(Appearance.m_Style);
	const ColorHSLA Tint = color_cast<ColorHSLA>(ColorRGBA(Appearance.m_Color & 0xffffff));
	const bool Achromatic = Tint.s < 0.06f;
	const float Delta = Tint.l - 0.52f;
	const float Opacity = QmTitleOpacity(Appearance, Alpha);
	const float BgS = Achromatic ? 0.03f : std::clamp(Tint.s * 0.54f, 0.14f, 0.52f);
	const float BgL = std::clamp(0.115f + Theme.m_DarkBias + Delta * 0.06f, 0.045f, 0.18f);
	const float GlowLift = Appearance.m_Style == EQmTitleBadgeStyle::BLACK_HOLE ? 0.055f : 0.075f;
	const auto Shade = [&](float HueShift, float Saturation, float Lightness) {
		const float Hue = Tint.h + Theme.m_HueShift * HueShift;
		return color_cast<ColorRGBA>(ColorHSLA(Hue - std::floor(Hue), Saturation, Lightness, Opacity));
	};
	return {
		Shade(0.0f, BgS, BgL),
		Shade(1.0f, std::clamp(BgS * 1.18f, 0.04f, 0.64f), std::clamp(BgL + GlowLift, 0.08f, 0.26f)),
		Shade(0.0f, Achromatic ? 0.04f : std::clamp(Tint.s * 0.78f, 0.24f, 0.76f), std::clamp(0.16f + Theme.m_DarkBias * 0.55f + Delta * 0.05f, 0.08f, 0.23f)),
		Shade(0.0f, Achromatic ? 0.05f : std::clamp(Tint.s * 0.72f, 0.20f, 0.74f), std::clamp(0.46f + Delta * 0.14f, 0.34f, 0.62f)),
		Shade(0.5f, Achromatic ? 0.05f : std::clamp(Tint.s * 0.88f, 0.24f, 0.88f), std::clamp(0.74f + Delta * 0.10f, 0.64f, 0.88f)),
		Shade(0.0f, Achromatic ? 0.04f : std::clamp(Tint.s * 0.94f, 0.28f, 0.94f), std::clamp(0.65f + Delta * 0.12f, 0.56f, 0.80f)),
		Shade(0.35f, Achromatic ? 0.02f : std::clamp(Tint.s * 0.55f, 0.10f, 0.60f), 0.92f),
		Shade(0.0f, Achromatic ? 0.02f : std::clamp(Tint.s * 0.36f, 0.08f, 0.42f), 0.95f),
		Shade(1.0f, Achromatic ? 0.04f : std::clamp(Tint.s * 0.78f, 0.22f, 0.82f), 0.79f),
		Shade(0.0f, Achromatic ? 0.04f : std::clamp(Tint.s * 0.72f, 0.16f, 0.78f), std::clamp(0.88f + Delta * 0.06f, 0.80f, 0.95f)),
		Shade(1.0f, Achromatic ? 0.05f : std::clamp(Tint.s * 0.96f, 0.32f, 0.96f), std::clamp(0.66f + Delta * 0.10f, 0.56f, 0.78f)),
	};
}

#endif
