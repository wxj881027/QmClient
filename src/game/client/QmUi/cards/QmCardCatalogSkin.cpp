#include "QmCardCatalogInternal.h"
#include "QmCardCatalogSkinMetrics.h"

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsPreview.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

// 皮肤外观卡与皮肤动画卡的构造、测量和预布局输入均由本模块负责。
namespace qm_card_catalog
{
	bool BuildSkinCard(const SQmCardBuildContext &Ctx, const qm_module::EQmModuleId Id, SSettingsCardDefinition &Out)
	{
		using qm_module::EQmModuleId;
		CMenus *pMenus = Ctx.m_pMenus;
		const SSettingsContentMetrics Metrics = Ctx.m_Metrics;
		const float LineHeight = Metrics.m_LineHeight;
		const float BodySize = Metrics.m_BodySize;
		const float LineSpacing = Metrics.m_LineSpacing;
		const float LabelWidth = Ctx.m_LabelWidth;
		const bool ReadOnly = Ctx.m_ReadOnly;

		switch(Id)
		{
		case EQmModuleId::SkinAppearance:
			MakeModuleCard(
				Ctx,
				Id,
				"qm:skin_appearance",
				"Tee appearance",
				"Configure Tee appearance and skins",
				[pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { QmCardRenderHook::RenderQmVisualSkinAppearanceContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); },
				Out);
			UseDeclaredModuleContent(Ctx, Out);
			return true;
		case EQmModuleId::SkinTransition:
			MakeModuleCard(
				Ctx,
				Id,
				"qm:skin_transition",
				"Skin animation",
				Localize("Plays an animation whenever your skin changes, including skins stolen with the hammer."),
				[pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { QmCardRenderHook::RenderQmVisualSkinTransitionContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); },
				Out);
			UseDeclaredModuleContent(Ctx, Out);
			return true;
		default:
			return false;
		}
	}
} // namespace qm_card_catalog

// 保留菜单内容助手，通过 QmCardRenderHook 桥接供分类页与搜索页复用。
void CMenus::RenderQmVisualSkinAppearanceContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	const SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect PreviewTitle;
	if(Flow.Control("tee-drown-preview-title", LineHeight, PreviewTitle, 0.0f))
		RenderQmVisualLabel("tee-drown-preview-title", &PreviewTitle, Localize("Preview"), BodySize);
	CUIRect PreviewBox;
	if(Flow.Control("tee-drown-preview", LineHeight * ui_token::tee_preview::HEIGHT_ROWS, PreviewBox))
	{
		if(Flow.Input() && !Ui()->RenderOnly())
			RenderSettingsTeeDrownPreview(PreviewBox, Metrics, true);
		if(Flow.Drawing() && !Ui()->DrawingSuppressed())
		{
			ui_widget::RenderSettingsPreviewBox(Ui(), PreviewBox, 0.0f, [&](CUi *, const CUIRect &ContentRect) {
				RenderSettingsTeeDrownPreview(ContentRect, Metrics, false);
			});
		}
	}
	CUIRect PreviewMode;
	if(Flow.Control("tee-preview-mode", LineHeight, PreviewMode))
		RenderSettingsTeePreviewMode(PreviewMode, Metrics);
	const auto ToggleRow = [&](const char *pId, const char *pLabel, int *pValue, const char *pTooltip = nullptr, bool RevealFreeze = false) {
		const bool Changed = DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, pValue, pId, pLabel, pValue, LineHeight, SLabelProperties{}, true, BodySize, pTooltip);
		if(Changed && RevealFreeze && *pValue != 0)
			SetSettingsTeeDrownPreviewFrozen(true);
		return Changed;
	};
	ToggleRow("tee-fat-skins", Localize("Fat skins (DDFat)"), &g_Config.m_ClFatSkins);

	enum EPrefixMode
	{
		PREFIX_MODE_NONE = 0,
		PREFIX_MODE_CUSTOM,
		PREFIX_MODE_KITTY,
		PREFIX_MODE_SANTA,
	};
	static int s_PrefixMode = -1;
	static char s_aCustomPrefix[sizeof(g_Config.m_ClSkinPrefix)] = {};
	const auto ResolvePrefixMode = [](const char *pPrefix) {
		if(pPrefix[0] == '\0')
			return (int)PREFIX_MODE_NONE;
		if(str_comp(pPrefix, "kitty") == 0)
			return (int)PREFIX_MODE_KITTY;
		if(str_comp(pPrefix, "santa") == 0)
			return (int)PREFIX_MODE_SANTA;
		return (int)PREFIX_MODE_CUSTOM;
	};
	if(s_PrefixMode < 0)
	{
		s_PrefixMode = ResolvePrefixMode(g_Config.m_ClSkinPrefix);
		if(s_PrefixMode == PREFIX_MODE_CUSTOM)
			str_copy(s_aCustomPrefix, g_Config.m_ClSkinPrefix);
	}
	// 前缀只影响回退 default 与冻结忍者。这里只预热这两只皮肤并刷新忍者渲染信息，
	// 不能走整包 RefreshSkins：那会清空皮肤列表缓存，导致列表与 hero 预览闪烁、掉帧。
	const auto ApplySkinPrefix = [&]() {
		GameClient()->m_Skins.FindOrNullptr("default");
		GameClient()->m_Skins.FindOrNullptr("x_ninja");
		const auto &pNinjaInfo = GameClient()->m_Players.NinjaTeeRenderInfo();
		if(pNinjaInfo)
			GameClient()->RefreshSkin(pNinjaInfo);
	};
	qm_settings_row::SSettingsControlRowOptions PrefixRowOptions;
	PrefixRowOptions.m_Height = Metrics.m_InputHeight;
	PrefixRowOptions.m_Page = SETTINGS_TEE;
	PrefixRowOptions.m_Tab = -1;
	PrefixRowOptions.m_Subtab = -1;
	PrefixRowOptions.m_pTextId = "tee_skin_prefix_label";
	PrefixRowOptions.m_pLabel = Localize("Skin prefix");
	PrefixRowOptions.m_LabelFontSize = BodySize;
	qm_settings_row::SettingsControlRow(this, Flow, "tee-skin-prefix-row", Metrics, PrefixRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
		static char s_PrefixTooltipId;
		Ui()->RegisterPassiveHotItem(&s_PrefixTooltipId, &Declared.m_LabelRect);
		char aPrefixTooltip[512];
		str_format(aPrefixTooltip, sizeof(aPrefixTooltip), "%s\n%s",
			Localize("Skin prefix"),
			Localize("Only affects the fallback default skin and the frozen ninja skin; matching prefixed skins must exist."));
		GameClient()->m_Tooltips.DoToolTip(&s_PrefixTooltipId, &Declared.m_LabelRect, aPrefixTooltip);

		static CButtonContainer s_aPrefixModeButtons[4];
		const char *apModeNames[] = {Localize("Default"), Localize("Custom"), "kitty", "santa"};
		CUIRect Controls = Declared.m_ControlRect;
		const float ModeWidth = std::min(Controls.w, std::max(4.0f * 64.0f, 300.0f * Metrics.m_UiScale));
		Controls.VSplitRight(ModeWidth, nullptr, &Controls);
		const int NewMode = DoSegmentedChoice(s_aPrefixModeButtons, apModeNames, (int)std::size(apModeNames), s_PrefixMode, Controls, ui_token::radius::PILL, nullptr, BodySize);
		if(Flow.Input() && !Ui()->RenderOnly() && NewMode != s_PrefixMode)
		{
			if(s_PrefixMode == PREFIX_MODE_CUSTOM)
				str_copy(s_aCustomPrefix, g_Config.m_ClSkinPrefix);
			s_PrefixMode = NewMode;
			if(NewMode == PREFIX_MODE_NONE)
				g_Config.m_ClSkinPrefix[0] = '\0';
			else if(NewMode == PREFIX_MODE_CUSTOM)
				str_copy(g_Config.m_ClSkinPrefix, s_aCustomPrefix);
			else
				str_copy(g_Config.m_ClSkinPrefix, NewMode == PREFIX_MODE_KITTY ? "kitty" : "santa");
			ApplySkinPrefix();
		}
	});
	if(const auto PrefixCustomRows = SettingsDependentRows::Reveal("skin-prefix-custom", this, Flow, s_PrefixMode == PREFIX_MODE_CUSTOM))
	{
		qm_settings_row::SettingsCustomRow(Flow, "tee-skin-prefix-text", Metrics.m_InputHeight, ui_token::settings::row::SUB.m_Spacing, [&](CUIRect Row) {
			static CLineInput s_SkinPrefixInput(g_Config.m_ClSkinPrefix, sizeof(g_Config.m_ClSkinPrefix));
			ui_widget::SInputFieldOptions InputOptions;
			InputOptions.m_Clearable = true;
			InputOptions.m_FontSize = BodySize;
			if(ui_widget::InputField(SettingsUiContext("settings_tee_skin_prefix_text_input", Metrics.m_UiScale), &s_SkinPrefixInput, Row, InputOptions).m_Changed && Flow.Input() && !Ui()->RenderOnly())
			{
				str_copy(s_aCustomPrefix, g_Config.m_ClSkinPrefix);
				ApplySkinPrefix();
			}
		});
	}
	CUIRect ShowNinja;
	if(Flow.Control("tee-show-ninja", LineHeight, ShowNinja))
	{
		SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_ClShowNinja != 0;
		Spec.m_pFlipValue = &g_Config.m_ClShowNinja;
		Spec.m_pConfigValue = &g_Config.m_ClShowNinja;
		Spec.m_pOverrideValue = &g_Config.m_ClShowNinja;
		Spec.m_ProcessInput = Flow.Input();
		if(DoSettingsFlowToggleRect(ShowNinja, SETTINGS_TEE, -1, -1, &g_Config.m_ClShowNinja, "tee-show-ninja", Localize("Show ninja skin"), Spec) && g_Config.m_ClShowNinja)
			SetSettingsTeeDrownPreviewFrozen(true);
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&g_Config.m_ClShowNinja, &ShowNinja, &g_Config.m_ClShowNinja, &ShowNinja);
	}
	if(const auto NinjaRows = SettingsDependentRows::Reveal("ninja", this, Flow, g_Config.m_ClShowNinja != 0))
	{
		CUIRect Row;
		if(Flow.Control("tee-color-freeze", LineHeight, Row, ui_token::settings::row::SUB.m_Spacing))
		{
			SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmColorFreeze != 0;
			Spec.m_pConfigValue = &g_Config.m_QmColorFreeze;
			Spec.m_pOverrideValue = &g_Config.m_QmColorFreeze;
			Spec.m_FontSize = BodySize;
			Spec.m_ProcessInput = Flow.Input();
			if(DoSettingsFlowToggleRect(Row, SETTINGS_TEE, -1, -1, &g_Config.m_QmColorFreeze, "tee-color-freeze", Localize("Use your own colors on the frozen ninja skin"), Spec) &&
				g_Config.m_ClShowNinja && Flow.Input() && !Ui()->RenderOnly())
			{
				g_Config.m_QmColorFreeze ^= 1;
				if(g_Config.m_QmColorFreeze)
					SetSettingsTeeDrownPreviewFrozen(true);
			}
			char aColorFreezeTooltip[512];
			str_format(aColorFreezeTooltip, sizeof(aColorFreezeTooltip), "%s\n%s",
				Localize("Use your own colors on the frozen ninja skin"),
				Localize("A frozen Tee shows the ninja skin. Enable this to tint it with your own body color instead of plain white."));
			GameClient()->m_Tooltips.DoToolTip(&g_Config.m_QmColorFreeze, &Row, aColorFreezeTooltip);
		}

		if(const auto ColorFreezeRows = SettingsDependentRows::Reveal("color-freeze", this, Flow, g_Config.m_QmColorFreeze != 0))
		{
			qm_settings_row::SettingsScrollbarRow(this, Flow, SETTINGS_TEE, -1, -1, "tee-color-freeze-darken", "tee-color-freeze-darken", Localize("Frozen color darkening"), &g_Config.m_QmColorFreezeDarken, LineHeight, 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%", nullptr, ui_token::settings::row::SUB.m_Spacing);
			if(Flow.Control("tee-color-freeze-feet", LineHeight, Row, ui_token::settings::row::SUB.m_Spacing))
			{
				SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_QmColorFreezeFeet != 0;
				Spec.m_pFlipValue = &g_Config.m_QmColorFreezeFeet;
				Spec.m_pConfigValue = &g_Config.m_QmColorFreezeFeet;
				Spec.m_pOverrideValue = &g_Config.m_QmColorFreezeFeet;
				Spec.m_FontSize = BodySize;
				Spec.m_ProcessInput = Flow.Input();
				DoSettingsFlowToggleRect(Row, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmColorFreezeFeet, "tee-color-freeze-feet", Localize("Use skin color for frozen feet"), Spec);
				GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&g_Config.m_QmColorFreezeFeet, &Row, &g_Config.m_QmColorFreezeFeet, &Row);
			}
		}
	}
	ToggleRow("tee-freeze-katana", Localize("Show katana on frozen players"), &g_Config.m_QmFreezeKatana, nullptr, true);
	// 描边总开关 + 从属参数：总开关同时控制自己/分身与其他玩家两条描边。
	int OutlineMaster = (g_Config.m_QmSkinOutlineLocal || g_Config.m_QmSkinOutlineOthers) ? 1 : 0;
	static int s_OutlineMasterId;
	if(DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &s_OutlineMasterId, "Skin outline", Localize("Skin outline"), &OutlineMaster, LineHeight, SLabelProperties{}, true, BodySize, Localize("Turns the Tee skin outline on or off.")) && Flow.Input() && !Ui()->RenderOnly())
	{
		g_Config.m_QmSkinOutlineLocal = OutlineMaster;
		g_Config.m_QmSkinOutlineOthers = OutlineMaster;
	}
	if(const auto OutlineRows = SettingsDependentRows::Reveal("skin-outline", this, Flow, OutlineMaster != 0))
	{
		const auto SubToggle = [&](const void *pId, const char *pTextId, const char *pText, int *pValue) {
			DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, pId, pTextId, pText, pValue, LineHeight, SLabelProperties{}, true, BodySize, nullptr, ui_token::settings::row::SUB.m_Spacing);
		};
		SubToggle(&g_Config.m_QmSkinOutlineLocal, "qmclient-skin-outline-local", Localize("Skin outline for self and dummy"), &g_Config.m_QmSkinOutlineLocal);
		SubToggle(&g_Config.m_QmSkinOutlineOthers, "qmclient-skin-outline-others", Localize("Skin outline for other players"), &g_Config.m_QmSkinOutlineOthers);
		static CButtonContainer s_OutlineColor;
		qm_settings_row::SettingsColorRow(this, Flow, &s_OutlineColor, "qmclient-skin-outline-color", Metrics, Localize("Skin outline color"), &g_Config.m_QmSkinOutlineColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmSkinOutlineColor)), Metrics.m_ButtonHeight, ui_token::settings::row::SUB.m_Spacing, false, nullptr, false, true);
		const auto OutlineSlider = [&](const char *pId, const char *pText, const void *pSliderId, int *pValue, int Min, int Max, const char *pSuffix) {
			qm_settings_row::SettingsCustomRow(Flow, pId, LineHeight, ui_token::settings::row::SUB.m_Spacing, [&](CUIRect Row) {
				CUIRect Label, Control;
				SplitSettingsControlRow(Row, Metrics, &Label, &Control);
				SLabelProperties Props;
				Props.m_DisallowNewline = true;
				Props.m_StopAtEnd = true;
				Props.m_MinimumFontSize = 6.0f;
				Props.m_MaxWidth = Label.w;
				RenderQmVisualLabel(pId, &Label, pText, BodySize, TEXTALIGN_ML, Props);
				GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pSliderId, &Row, pValue, &Label);
				RenderQmSettingsSliderWithValueInput(pSliderId, Control, pValue, Min, Max, pSuffix, PrewarmOnly);
			});
		};
		static int s_WidthId, s_AlphaId;
		OutlineSlider("qmclient-skin-outline-width", Localize("Skin outline width"), &s_WidthId, &g_Config.m_QmSkinOutlineWidth, 1, 6, "");
		OutlineSlider("qmclient-skin-outline-opacity", Localize("Skin outline opacity"), &s_AlphaId, &g_Config.m_QmSkinOutlineAlpha, 0, 100, "%");
	}

	char aHammerTooltip[256];
	str_format(aHammerTooltip, sizeof(aHammerTooltip), "%s\n%s", Localize("Hammer skin steal"), Localize("Hammering another player copies their corresponding skin"));
	ToggleRow("qmclient-hammer-skin-steal", Localize("Hammer skin steal"), &g_Config.m_QmHammerSwapSkin, aHammerTooltip);
	ToggleRow("tee-white-feet", Localize("Render all custom colored feet as white feet skin"), &g_Config.m_QmWhiteFeet);

	// 冻结相关 HUD 与 Tee 外观共用同一份预览，开关和从属参数放在这里才能立即看到效果。
	if(DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_ClShowFreezeBars, "tee-freeze-bars", Localize("Show freeze bars"), &g_Config.m_ClShowFreezeBars, LineHeight, SLabelProperties{}, true, BodySize,
		   Localize("Shows the unfreeze progress bar while the Tee is frozen.")) &&
		g_Config.m_ClShowFreezeBars != 0 && Flow.Input() && !Ui()->RenderOnly())
		SetSettingsTeeDrownPreviewFrozen(true);
	const auto RenderOpacity = [&](const char *pGroup, const char *pRow, bool Enabled, int &Opacity, const char *pLabel) {
		const auto Rows = SettingsDependentRows::Reveal(pGroup, this, Flow, Enabled);
		if(!Rows)
			return;
		qm_settings_row::SettingsCustomRow(Flow, pRow, LineHeight, ui_token::settings::row::SUB.m_Spacing, [&](CUIRect Row) {
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			SLabelProperties Props;
			Props.m_DisallowNewline = true;
			Props.m_StopAtEnd = true;
			Props.m_MinimumFontSize = 6.0f;
			Props.m_MaxWidth = Label.w;
			RenderQmVisualLabel(pRow, &Label, pLabel, BodySize, TEXTALIGN_ML, Props);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&Opacity, &Row, &Opacity, &Label);
			RenderQmSettingsSliderWithValueInput(&Opacity, Control, &Opacity, 0, 100, "%", PrewarmOnly);
		});
	};
	RenderOpacity("freeze-bars", "tee-freeze-bars-opacity", g_Config.m_ClShowFreezeBars != 0, g_Config.m_ClFreezeBarsAlphaInsideFreeze, Localize("Opacity of freeze bars inside freeze"));

	if(DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_ClFreezeStars, "tee-freeze-stars", Localize("Freeze stars"), &g_Config.m_ClFreezeStars, LineHeight, SLabelProperties{}, true, BodySize) &&
		g_Config.m_ClFreezeStars != 0 && Flow.Input() && !Ui()->RenderOnly())
		SetSettingsTeeDrownPreviewFrozen(true);
	RenderOpacity("freeze-stars", "tee-freeze-stars-opacity", g_Config.m_ClFreezeStars != 0, g_Config.m_QmFreezeStarsAlphaInsideFreeze, Localize("Opacity of freeze stars inside freeze"));
}

void CMenus::RenderQmVisualSkinTransitionContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	const SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmSkinChangeTransition, "Skin transition animation", Localize("Skin transition animation"), &g_Config.m_QmSkinChangeTransition,
		LineHeight, SLabelProperties{}, true, BodySize, Localize("Plays an animation whenever your skin changes, including skins stolen with the hammer."));
	const auto TransitionRows = SettingsDependentRows::Reveal("skin-transition", this, Flow, g_Config.m_QmSkinChangeTransition != 0);
	if(!TransitionRows)
		return;
	const auto RenderDropDown = [&](const char *pTextId, const char *pText, int *pValue, int MaxValue, const char **ppNames, int NumNames, CUi::SDropDownState &State, CScrollRegion &ScrollRegion) {
		qm_settings_row::SSettingsControlRowOptions DropDownRowOptions;
		DropDownRowOptions.m_Height = LineHeight;
		DropDownRowOptions.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
		DropDownRowOptions.m_Page = SETTINGS_QMCLIENT;
		DropDownRowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		DropDownRowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		DropDownRowOptions.m_pTextId = pTextId;
		DropDownRowOptions.m_pLabel = pText;
		DropDownRowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, pTextId, Metrics, DropDownRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			State.m_SelectionPopupContext.m_pScrollRegion = &ScrollRegion;
			CUIRect DropDownRect = Declared.m_ControlRect;
			const int NewValue = DoSettingsDropDown(&DropDownRect, std::clamp(*pValue, 0, MaxValue), ppNames, NumNames, State, {}, pValue, nullptr, &Declared.m_Row);
			if(*pValue != NewValue)
				*pValue = NewValue;
		});
	};
	static CUi::SDropDownState s_SkinTransitionTypeDropDownState;
	static CScrollRegion s_SkinTransitionTypeDropDownScrollRegion;
	const char *apSkinTransitionTypeNames[] = {Localize("Afterimage pop"), Localize("Smooth fade"), Localize("Slide left"), Localize("Spin pop"), Localize("Brightness shift"), Localize("Glitch"), Localize("Elastic")};
	RenderDropDown("qmclient-skin-transition-type", Localize("Skin transition type"), &g_Config.m_QmSkinChangeTransitionType, 6, apSkinTransitionTypeNames, std::size(apSkinTransitionTypeNames), s_SkinTransitionTypeDropDownState, s_SkinTransitionTypeDropDownScrollRegion);
	static CUi::SDropDownState s_SkinTransitionScopeDropDownState;
	static CScrollRegion s_SkinTransitionScopeDropDownScrollRegion;
	static std::vector<const char *> s_SkinTransitionScopeDropDownNames;
	s_SkinTransitionScopeDropDownNames = {Localize("Self only"), Localize("Local"), Localize("All players")};
	RenderDropDown("qmclient-skin-transition-range", Localize("Animation range"), &g_Config.m_QmSkinChangeTransitionScope, 2, s_SkinTransitionScopeDropDownNames.data(), (int)s_SkinTransitionScopeDropDownNames.size(), s_SkinTransitionScopeDropDownState, s_SkinTransitionScopeDropDownScrollRegion);

	qm_settings_row::SettingsCustomRow(Flow, "skin-transition-duration", LineHeight, ui_token::settings::row::SUB.m_Spacing, [&](CUIRect Row) {
		CUIRect LabelColumn, ControlColumn;
		SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
		SLabelProperties DurationLabelProps;
		DurationLabelProps.m_DisallowNewline = true;
		DurationLabelProps.m_StopAtEnd = true;
		DurationLabelProps.m_MinimumFontSize = 6.0f;
		RenderQmVisualLabel("qmclient-skin-transition-duration", &LabelColumn, Localize("Skin transition duration"), BodySize, TEXTALIGN_ML, DurationLabelProps);
		static int s_QmSkinChangeTransitionMsInputId;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_QmSkinChangeTransitionMsInputId, &Row, &g_Config.m_QmSkinChangeTransitionMs, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(&s_QmSkinChangeTransitionMsInputId, ControlColumn, &g_Config.m_QmSkinChangeTransitionMs, 0, 2000, "ms", PrewarmOnly);
	});
	static CUi::SDropDownState s_SkinTransitionEasingDropDownState;
	static CScrollRegion s_SkinTransitionEasingDropDownScrollRegion;
	const char *apSkinTransitionEasingNames[] = {Localize("Ease out cubic"), Localize("Elastic back"), Localize("Linear"), Localize("Ease in out quad")};
	RenderDropDown("qmclient-skin-transition-easing", Localize("Skin transition easing"), &g_Config.m_QmSkinChangeTransitionEasing, 3, apSkinTransitionEasingNames, std::size(apSkinTransitionEasingNames), s_SkinTransitionEasingDropDownState, s_SkinTransitionEasingDropDownScrollRegion);

	qm_settings_row::SSettingsControlRowOptions IntensityRowOptions;
	IntensityRowOptions.m_Height = LineHeight;
	IntensityRowOptions.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
	IntensityRowOptions.m_Page = SETTINGS_QMCLIENT;
	IntensityRowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
	IntensityRowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
	IntensityRowOptions.m_pTextId = "qmclient-skin-transition-intensity";
	IntensityRowOptions.m_pLabel = Localize("Skin transition intensity");
	IntensityRowOptions.m_LabelFontSize = BodySize;
	qm_settings_row::SettingsControlRow(this, Flow, "skin-transition-intensity", Metrics, IntensityRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
		static int s_QmSkinChangeTransitionIntensityInputId;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_QmSkinChangeTransitionIntensityInputId, &Declared.m_Row, &g_Config.m_QmSkinChangeTransitionIntensity, &Declared.m_LabelRect);
		RenderQmSettingsSliderWithValueInput(&s_QmSkinChangeTransitionIntensityInputId, Declared.m_ControlRect, &g_Config.m_QmSkinChangeTransitionIntensity, 0, 300, "%", PrewarmOnly);
	});
}
