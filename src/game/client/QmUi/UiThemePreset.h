#ifndef GAME_CLIENT_QMUI_UITHEMEPRESET_H
#define GAME_CLIENT_QMUI_UITHEMEPRESET_H

#include <base/color.h>
#include <base/system.h>

#include <engine/shared/config.h>

// 界面主题预设：用少量语义色与透明度组合出一套完整的 QmUI / HUD 外观。
// 预设只写入现有 qm_ui_* / 灵动岛配置，不引入第二套运行时颜色源。
// 下拉里始终有「默认」和「自定义」两项：手动修改任意主题配色会自动切到自定义；
// 切回默认前会保存当前自定义配色到 qm_ui_theme_custom，重新选择自定义时还原，不丢配置。
namespace qm_theme_preset
{
	struct SQmUiThemePreset
	{
		// 设置页的本地化键，预设本身不保存翻译后的显示文本。
		const char *m_pLabel;
		ColorHSLA m_Surface;
		int m_SurfaceOpacity;
		ColorHSLA m_Control;
		int m_ControlOpacity;
		ColorHSLA m_Layer;
		int m_LayerOpacity;
		ColorHSLA m_Card;
		int m_CardOpacity;
		// 卡片描边配置带 alpha，单独保留透明度。
		ColorHSLA m_CardBorder;
		ColorHSLA m_Accent;
		int m_AccentOpacity;
		int m_TextColorMode;
		ColorHSLA m_TextCustomColor;
		int m_IconColor;
		ColorHSLA m_HudIslandBackground;
		int m_HudIslandOpacity;
		// 通知栏底色配置带 alpha。
		ColorHSLA m_HudNotificationBackground;
	};

	inline constexpr SQmUiThemePreset PRESETS[] = {
		{
			"Default",
			ColorHSLA(0.0f, 0.0f, 0.0f, 1.0f),
			32,
			ColorHSLA(0.0f, 0.0f, 0.0f, 1.0f),
			32,
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			32,
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			30,
			ColorHSLA(0.0f, 0.0f, 1.0f, 100.0f / 255.0f),
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			24,
			0,
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			1,
			ColorHSLA(0x98 / 255.0f, 0x95 / 255.0f, 0x0C / 255.0f, 1.0f),
			50,
			ColorHSLA(0x98 / 255.0f, 0x95 / 255.0f, 0x0C / 255.0f, 0x80 / 255.0f),
		},
	};

	inline constexpr int PRESET_COUNT = static_cast<int>(sizeof(PRESETS) / sizeof(PRESETS[0]));
	// 自定义不是静态预设表：选中后保留 / 还原用户自己的配色。
	inline constexpr int CUSTOM_INDEX = PRESET_COUNT;
	inline constexpr int OPTION_COUNT = PRESET_COUNT + 1;

	inline unsigned PackConfigColor(const ColorHSLA &Color, const bool WithAlpha)
	{
		// 配置颜色按 HSLA 字节打包；Darkest=0 保持原始明度。
		return Color.Pack(0.0f, WithAlpha);
	}

	inline void ApplyPreset(const int Index)
	{
		if(Index < 0 || Index >= PRESET_COUNT)
			return;
		const SQmUiThemePreset &Preset = PRESETS[Index];
		g_Config.m_QmUiColor = PackConfigColor(Preset.m_Surface, false);
		g_Config.m_QmUiOpacity = Preset.m_SurfaceOpacity;
		g_Config.m_QmUiControlColor = PackConfigColor(Preset.m_Control, false);
		g_Config.m_QmUiControlOpacity = Preset.m_ControlOpacity;
		g_Config.m_QmUiLayerColor = PackConfigColor(Preset.m_Layer, false);
		g_Config.m_QmUiLayerOpacity = Preset.m_LayerOpacity;
		g_Config.m_QmUiCardColor = PackConfigColor(Preset.m_Card, false);
		g_Config.m_QmUiCardOpacity = Preset.m_CardOpacity;
		g_Config.m_QmUiCardBorderColor = PackConfigColor(Preset.m_CardBorder, true);
		g_Config.m_QmUiAccentColor = PackConfigColor(Preset.m_Accent, false);
		g_Config.m_QmUiAccentOpacity = Preset.m_AccentOpacity;
		g_Config.m_QmUiTextColorMode = Preset.m_TextColorMode;
		g_Config.m_QmUiTextCustomColor = PackConfigColor(Preset.m_TextCustomColor, false);
		g_Config.m_QmUiIconColor = Preset.m_IconColor;
		g_Config.m_QmUiIconCustomColorEnabled = 0;
		g_Config.m_QmHudIslandBgColor = PackConfigColor(Preset.m_HudIslandBackground, false);
		g_Config.m_QmHudIslandBgOpacity = Preset.m_HudIslandOpacity;
		g_Config.m_QmHudNotificationsBgColor = PackConfigColor(Preset.m_HudNotificationBackground, true);
	}

	inline bool MatchesPreset(const int Index)
	{
		if(Index < 0 || Index >= PRESET_COUNT)
			return false;
		const SQmUiThemePreset &Preset = PRESETS[Index];
		return g_Config.m_QmUiColor == PackConfigColor(Preset.m_Surface, false) &&
		       g_Config.m_QmUiOpacity == Preset.m_SurfaceOpacity &&
		       g_Config.m_QmUiControlColor == PackConfigColor(Preset.m_Control, false) &&
		       g_Config.m_QmUiControlOpacity == Preset.m_ControlOpacity &&
		       g_Config.m_QmUiLayerColor == PackConfigColor(Preset.m_Layer, false) &&
		       g_Config.m_QmUiLayerOpacity == Preset.m_LayerOpacity &&
		       g_Config.m_QmUiCardColor == PackConfigColor(Preset.m_Card, false) &&
		       g_Config.m_QmUiCardOpacity == Preset.m_CardOpacity &&
		       g_Config.m_QmUiCardBorderColor == PackConfigColor(Preset.m_CardBorder, true) &&
		       g_Config.m_QmUiAccentColor == PackConfigColor(Preset.m_Accent, false) &&
		       g_Config.m_QmUiAccentOpacity == Preset.m_AccentOpacity &&
		       g_Config.m_QmUiTextColorMode == Preset.m_TextColorMode &&
		       (Preset.m_TextColorMode != 3 || g_Config.m_QmUiTextCustomColor == PackConfigColor(Preset.m_TextCustomColor, false)) &&
		       g_Config.m_QmUiIconColor == Preset.m_IconColor &&
		       g_Config.m_QmUiIconCustomColorEnabled == 0 &&
		       g_Config.m_QmHudIslandBgColor == PackConfigColor(Preset.m_HudIslandBackground, false) &&
		       g_Config.m_QmHudIslandBgOpacity == Preset.m_HudIslandOpacity &&
		       g_Config.m_QmHudNotificationsBgColor == PackConfigColor(Preset.m_HudNotificationBackground, true);
	}

	enum class ECustomField
	{
		SURFACE,
		SURFACE_OPACITY,
		CONTROL,
		CONTROL_OPACITY,
		LAYER,
		LAYER_OPACITY,
		CARD,
		CARD_OPACITY,
		CARD_BORDER,
		ACCENT,
		ACCENT_OPACITY,
		TEXT_MODE,
		TEXT_CUSTOM,
		ICON_COLOR,
		ICON_CUSTOM_ENABLED,
		ICON_CUSTOM_COLOR,
		HUD_ISLAND_BACKGROUND,
		HUD_ISLAND_OPACITY,
		HUD_NOTIFICATION_BACKGROUND,
		NUMBER_OF_FIELDS,
	};

	inline void CaptureCustomFields(unsigned aValues[static_cast<int>(ECustomField::NUMBER_OF_FIELDS)])
	{
		aValues[static_cast<int>(ECustomField::SURFACE)] = g_Config.m_QmUiColor;
		aValues[static_cast<int>(ECustomField::SURFACE_OPACITY)] = (unsigned)g_Config.m_QmUiOpacity;
		aValues[static_cast<int>(ECustomField::CONTROL)] = g_Config.m_QmUiControlColor;
		aValues[static_cast<int>(ECustomField::CONTROL_OPACITY)] = (unsigned)g_Config.m_QmUiControlOpacity;
		aValues[static_cast<int>(ECustomField::LAYER)] = g_Config.m_QmUiLayerColor;
		aValues[static_cast<int>(ECustomField::LAYER_OPACITY)] = (unsigned)g_Config.m_QmUiLayerOpacity;
		aValues[static_cast<int>(ECustomField::CARD)] = g_Config.m_QmUiCardColor;
		aValues[static_cast<int>(ECustomField::CARD_OPACITY)] = (unsigned)g_Config.m_QmUiCardOpacity;
		aValues[static_cast<int>(ECustomField::CARD_BORDER)] = g_Config.m_QmUiCardBorderColor;
		aValues[static_cast<int>(ECustomField::ACCENT)] = g_Config.m_QmUiAccentColor;
		aValues[static_cast<int>(ECustomField::ACCENT_OPACITY)] = (unsigned)g_Config.m_QmUiAccentOpacity;
		aValues[static_cast<int>(ECustomField::TEXT_MODE)] = (unsigned)g_Config.m_QmUiTextColorMode;
		aValues[static_cast<int>(ECustomField::TEXT_CUSTOM)] = g_Config.m_QmUiTextCustomColor;
		aValues[static_cast<int>(ECustomField::ICON_COLOR)] = (unsigned)g_Config.m_QmUiIconColor;
		aValues[static_cast<int>(ECustomField::ICON_CUSTOM_ENABLED)] = (unsigned)g_Config.m_QmUiIconCustomColorEnabled;
		aValues[static_cast<int>(ECustomField::ICON_CUSTOM_COLOR)] = g_Config.m_QmUiIconCustomColor;
		aValues[static_cast<int>(ECustomField::HUD_ISLAND_BACKGROUND)] = g_Config.m_QmHudIslandBgColor;
		aValues[static_cast<int>(ECustomField::HUD_ISLAND_OPACITY)] = (unsigned)g_Config.m_QmHudIslandBgOpacity;
		aValues[static_cast<int>(ECustomField::HUD_NOTIFICATION_BACKGROUND)] = g_Config.m_QmHudNotificationsBgColor;
	}

	inline void ApplyCustomFields(const unsigned aValues[static_cast<int>(ECustomField::NUMBER_OF_FIELDS)])
	{
		g_Config.m_QmUiColor = aValues[static_cast<int>(ECustomField::SURFACE)];
		g_Config.m_QmUiOpacity = (int)aValues[static_cast<int>(ECustomField::SURFACE_OPACITY)];
		g_Config.m_QmUiControlColor = aValues[static_cast<int>(ECustomField::CONTROL)];
		g_Config.m_QmUiControlOpacity = (int)aValues[static_cast<int>(ECustomField::CONTROL_OPACITY)];
		g_Config.m_QmUiLayerColor = aValues[static_cast<int>(ECustomField::LAYER)];
		g_Config.m_QmUiLayerOpacity = (int)aValues[static_cast<int>(ECustomField::LAYER_OPACITY)];
		g_Config.m_QmUiCardColor = aValues[static_cast<int>(ECustomField::CARD)];
		g_Config.m_QmUiCardOpacity = (int)aValues[static_cast<int>(ECustomField::CARD_OPACITY)];
		g_Config.m_QmUiCardBorderColor = aValues[static_cast<int>(ECustomField::CARD_BORDER)];
		g_Config.m_QmUiAccentColor = aValues[static_cast<int>(ECustomField::ACCENT)];
		g_Config.m_QmUiAccentOpacity = (int)aValues[static_cast<int>(ECustomField::ACCENT_OPACITY)];
		g_Config.m_QmUiTextColorMode = (int)aValues[static_cast<int>(ECustomField::TEXT_MODE)];
		g_Config.m_QmUiTextCustomColor = aValues[static_cast<int>(ECustomField::TEXT_CUSTOM)];
		g_Config.m_QmUiIconColor = (int)aValues[static_cast<int>(ECustomField::ICON_COLOR)];
		g_Config.m_QmUiIconCustomColorEnabled = (int)aValues[static_cast<int>(ECustomField::ICON_CUSTOM_ENABLED)];
		g_Config.m_QmUiIconCustomColor = aValues[static_cast<int>(ECustomField::ICON_CUSTOM_COLOR)];
		g_Config.m_QmHudIslandBgColor = aValues[static_cast<int>(ECustomField::HUD_ISLAND_BACKGROUND)];
		g_Config.m_QmHudIslandBgOpacity = (int)aValues[static_cast<int>(ECustomField::HUD_ISLAND_OPACITY)];
		g_Config.m_QmHudNotificationsBgColor = aValues[static_cast<int>(ECustomField::HUD_NOTIFICATION_BACKGROUND)];
	}

	inline void ClearCustomSnapshot()
	{
		g_Config.m_QmUiThemeCustom[0] = '\0';
	}

	inline void SaveCustomSnapshot()
	{
		unsigned aValues[static_cast<int>(ECustomField::NUMBER_OF_FIELDS)];
		CaptureCustomFields(aValues);
		char *pDst = g_Config.m_QmUiThemeCustom;
		const int Size = (int)sizeof(g_Config.m_QmUiThemeCustom);
		int Pos = 0;
		bool Ok = true;
		for(int i = 0; i < (int)ECustomField::NUMBER_OF_FIELDS && Ok; ++i)
		{
			if(i > 0)
			{
				if(Pos + 1 >= Size)
					Ok = false;
				else
					pDst[Pos++] = ';';
			}
			// 无符号十进制逐个写入，避免依赖 printf 变参数量。
			char aDigits[12];
			int Digits = 0;
			unsigned Value = aValues[i];
			do
			{
				aDigits[Digits++] = (char)('0' + Value % 10);
				Value /= 10;
			} while(Value != 0 && Digits < (int)sizeof(aDigits));
			if(Pos + Digits + 1 > Size)
			{
				Ok = false;
				break;
			}
			for(int d = Digits - 1; d >= 0; --d)
				pDst[Pos++] = aDigits[d];
		}
		if(Ok)
			pDst[Pos] = '\0';
		else
			pDst[0] = '\0';
	}

	inline bool ParseUnsignedToken(const char **ppCursor, const bool ExpectSeparator, unsigned *pOut)
	{
		const char *p = *ppCursor;
		if(*p < '0' || *p > '9')
			return false;
		uint64_t Value = 0;
		while(*p >= '0' && *p <= '9')
		{
			Value = Value * 10 + (uint64_t)(*p - '0');
			if(Value > 0xFFFFFFFFull)
				return false;
			++p;
		}
		if(ExpectSeparator)
		{
			if(*p != ';')
				return false;
			++p;
		}
		else if(*p != '\0')
			return false;
		*ppCursor = p;
		*pOut = (unsigned)Value;
		return true;
	}

	inline bool LoadCustomSnapshot()
	{
		if(g_Config.m_QmUiThemeCustom[0] == '\0')
			return false;
		unsigned aValues[static_cast<int>(ECustomField::NUMBER_OF_FIELDS)];
		const char *pCursor = g_Config.m_QmUiThemeCustom;
		for(int i = 0; i < (int)ECustomField::NUMBER_OF_FIELDS; ++i)
		{
			if(!ParseUnsignedToken(&pCursor, i + 1 < (int)ECustomField::NUMBER_OF_FIELDS, &aValues[i]))
				return false;
		}
		ApplyCustomFields(aValues);
		return true;
	}

	// 下拉当前选中项：值被手动改过（或旧配置带自定义配色）时自动切到自定义。
	inline int Selection()
	{
		if(g_Config.m_QmUiThemePreset == CUSTOM_INDEX)
			return CUSTOM_INDEX;
		if(!MatchesPreset(0))
		{
			g_Config.m_QmUiThemePreset = CUSTOM_INDEX;
			// 当前值已经成为新的自定义配色，不再保留更早的备份。
			ClearCustomSnapshot();
			return CUSTOM_INDEX;
		}
		return 0;
	}

	// 用户从下拉选择预设或自定义。
	inline void SelectOption(const int Option)
	{
		if(Option == CUSTOM_INDEX)
		{
			if(g_Config.m_QmUiThemePreset != CUSTOM_INDEX)
			{
				g_Config.m_QmUiThemePreset = CUSTOM_INDEX;
				// 从预设切回自定义时恢复上次保存的自定义配色；没有备份则保留当前值。
				LoadCustomSnapshot();
			}
			return;
		}
		if(Option < 0 || Option >= PRESET_COUNT)
			return;
		if(g_Config.m_QmUiThemePreset == CUSTOM_INDEX)
			SaveCustomSnapshot();
		ApplyPreset(Option);
		g_Config.m_QmUiThemePreset = Option;
	}
} // namespace qm_theme_preset

#endif
