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
			// 弹层底默认值与控件底一致（黑色 32%），仍是独立配置。
			ColorHSLA(0.0f, 0.0f, 0.0f, 1.0f),
			32,
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			30,
			ColorHSLA(0.0f, 0.0f, 1.0f, 100.0f / 255.0f),
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			24,
			0,
			ColorHSLA(0.0f, 0.0f, 1.0f, 1.0f),
			1,
			// 灵动岛默认底色 #050b1380：HSL(0x98, 0x95, 0x0C) = RGB(5, 11, 19)，50% 透明。
			ColorHSLA(0x98 / 255.0f, 0x95 / 255.0f, 0x0C / 255.0f, 1.0f),
			50,
			ColorHSLA(0x98 / 255.0f, 0x95 / 255.0f, 0x0C / 255.0f, 0x80 / 255.0f),
		},
	};

	inline constexpr int PRESET_COUNT = static_cast<int>(sizeof(PRESETS) / sizeof(PRESETS[0]));
	// 自定义不是静态预设表：选中后保留 / 还原用户自己的配色。
	inline constexpr int CUSTOM_INDEX = PRESET_COUNT;
	inline constexpr int OPTION_COUNT = PRESET_COUNT + 1;

	inline constexpr unsigned PackConfigColor(const ColorHSLA &Color, const bool WithAlpha)
	{
		// 配置颜色按 HSLA 字节打包；Darkest=0 保持原始明度。
		return Color.Pack(0.0f, WithAlpha);
	}

	enum class ECustomField : int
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
	inline constexpr int CUSTOM_FIELD_COUNT = static_cast<int>(ECustomField::NUMBER_OF_FIELDS);

	enum class EPresetFieldRule
	{
		// 预设不涉及该字段（快照仍保存 / 恢复，但不参与预设应用与匹配）。
		NONE,
		// 预设值与配置逐值相同才算匹配。
		VALUE,
		// 只有自定义文字模式才比较 / 应用这个颜色，与既有行为一致。
		TEXT_CUSTOM,
	};

	using FConfigFieldGet = unsigned (*)(const CConfig &);
	using FConfigFieldSet = void (*)(CConfig &, unsigned);
	using FPresetFieldValue = unsigned (*)(const SQmUiThemePreset &);

	struct SThemeFieldSpec
	{
		unsigned m_Min;
		unsigned m_Max;
		FConfigFieldGet m_pGet;
		FConfigFieldSet m_pSet;
		FPresetFieldValue m_pPresetValue;
		EPresetFieldRule m_PresetRule;
	};

	// 单一字段表：快照读写、范围校验、预设应用与匹配都由这里派生，
	// 新增主题配置字段时只改这一处，避免多份清单漏项。
	inline constexpr SThemeFieldSpec FIELDS[] = {
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_Surface, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_SurfaceOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiControlColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiControlColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_Control, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiControlOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiControlOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_ControlOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiLayerColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiLayerColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_Layer, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiLayerOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiLayerOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_LayerOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiCardColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiCardColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_Card, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiCardOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiCardOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_CardOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiCardBorderColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiCardBorderColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_CardBorder, true); },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiAccentColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiAccentColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_Accent, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiAccentOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiAccentOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_AccentOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 3u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiTextColorMode; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiTextColorMode = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_TextColorMode; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiTextCustomColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiTextCustomColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_TextCustomColor, false); },
			EPresetFieldRule::TEXT_CUSTOM},
		{1u, 4u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiIconColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiIconColor = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_IconColor; },
			EPresetFieldRule::VALUE},
		{0u, 1u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmUiIconCustomColorEnabled; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiIconCustomColorEnabled = (int)Value; },
			[](const SQmUiThemePreset &) { return 0u; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmUiIconCustomColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmUiIconCustomColor = Value; },
			nullptr,
			EPresetFieldRule::NONE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmHudIslandBgColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmHudIslandBgColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_HudIslandBackground, false); },
			EPresetFieldRule::VALUE},
		{0u, 100u,
			[](const CConfig &Config) { return (unsigned)Config.m_QmHudIslandBgOpacity; },
			[](CConfig &Config, unsigned Value) { Config.m_QmHudIslandBgOpacity = (int)Value; },
			[](const SQmUiThemePreset &Preset) { return (unsigned)Preset.m_HudIslandOpacity; },
			EPresetFieldRule::VALUE},
		{0u, 0xFFFFFFFFu,
			[](const CConfig &Config) { return Config.m_QmHudNotificationsBgColor; },
			[](CConfig &Config, unsigned Value) { Config.m_QmHudNotificationsBgColor = Value; },
			[](const SQmUiThemePreset &Preset) { return PackConfigColor(Preset.m_HudNotificationBackground, true); },
			EPresetFieldRule::VALUE},
	};
	static_assert(static_cast<int>(sizeof(FIELDS) / sizeof(FIELDS[0])) == CUSTOM_FIELD_COUNT);

	inline void CaptureCustomFields(unsigned aValues[CUSTOM_FIELD_COUNT])
	{
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
			aValues[i] = FIELDS[i].m_pGet(g_Config);
	}

	inline bool ValidateCustomFields(const unsigned aValues[CUSTOM_FIELD_COUNT])
	{
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
			if(aValues[i] < FIELDS[i].m_Min || aValues[i] > FIELDS[i].m_Max)
				return false;
		return true;
	}

	// 整份快照校验通过才写入配置；失败时保持当前配置原样。
	inline bool ApplyCustomFields(const unsigned aValues[CUSTOM_FIELD_COUNT])
	{
		if(!ValidateCustomFields(aValues))
			return false;
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
			FIELDS[i].m_pSet(g_Config, aValues[i]);
		return true;
	}

	inline void ApplyPreset(const int Index)
	{
		if(Index < 0 || Index >= PRESET_COUNT)
			return;
		const SQmUiThemePreset &Preset = PRESETS[Index];
		unsigned aValues[CUSTOM_FIELD_COUNT];
		CaptureCustomFields(aValues);
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
		{
			// 预设不涉及的字段（例如自定义图标颜色）保持当前值不动。
			if(FIELDS[i].m_pPresetValue != nullptr)
				aValues[i] = FIELDS[i].m_pPresetValue(Preset);
		}
		ApplyCustomFields(aValues);
	}

	inline bool MatchesPreset(const int Index)
	{
		if(Index < 0 || Index >= PRESET_COUNT)
			return false;
		const SQmUiThemePreset &Preset = PRESETS[Index];
		unsigned aCurrent[CUSTOM_FIELD_COUNT];
		CaptureCustomFields(aCurrent);
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
		{
			const SThemeFieldSpec &Spec = FIELDS[i];
			if(Spec.m_PresetRule == EPresetFieldRule::NONE || Spec.m_pPresetValue == nullptr)
				continue;
			if(Spec.m_PresetRule == EPresetFieldRule::TEXT_CUSTOM && Preset.m_TextColorMode != 3)
				continue;
			if(aCurrent[i] != Spec.m_pPresetValue(Preset))
				return false;
		}
		return true;
	}

	inline void ClearCustomSnapshot()
	{
		g_Config.m_QmUiThemeCustom[0] = '\0';
	}

	inline void SaveCustomSnapshot()
	{
		unsigned aValues[CUSTOM_FIELD_COUNT];
		CaptureCustomFields(aValues);
		char *pDst = g_Config.m_QmUiThemeCustom;
		const int Size = (int)sizeof(g_Config.m_QmUiThemeCustom);
		int Pos = 0;
		bool Ok = true;
		for(int i = 0; i < CUSTOM_FIELD_COUNT && Ok; ++i)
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
		unsigned aValues[CUSTOM_FIELD_COUNT];
		const char *pCursor = g_Config.m_QmUiThemeCustom;
		for(int i = 0; i < CUSTOM_FIELD_COUNT; ++i)
		{
			if(!ParseUnsignedToken(&pCursor, i + 1 < CUSTOM_FIELD_COUNT, &aValues[i]))
				return false;
		}
		return ApplyCustomFields(aValues);
	}

	// 纯查询：只返回下拉当前应显示的选项，不推进任何持久配置。
	inline int Selection()
	{
		if(g_Config.m_QmUiThemePreset == CUSTOM_INDEX)
			return CUSTOM_INDEX;
		return MatchesPreset(0) ? 0 : CUSTOM_INDEX;
	}

	// 显式同步：仅在交互趟调用。配色被手动改过（或旧配置带自定义配色）时
	// 切到自定义并丢弃更早的备份。
	inline int SyncSelection()
	{
		if(g_Config.m_QmUiThemePreset != CUSTOM_INDEX && !MatchesPreset(0))
		{
			g_Config.m_QmUiThemePreset = CUSTOM_INDEX;
			ClearCustomSnapshot();
		}
		return Selection();
	}

	// 用户从下拉选择预设或自定义。
	inline void SelectOption(const int Option)
	{
		if(Option == CUSTOM_INDEX)
		{
			if(g_Config.m_QmUiThemePreset != CUSTOM_INDEX)
			{
				g_Config.m_QmUiThemePreset = CUSTOM_INDEX;
				// 从预设切回自定义时恢复上次保存的自定义配色；没有备份或备份非法则保留当前值。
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
