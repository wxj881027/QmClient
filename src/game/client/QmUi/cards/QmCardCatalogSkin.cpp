#include "QmCardCatalogInternal.h"

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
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

// 皮肤外观卡的构造、测量和预布局输入均由本模块负责。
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
	CUIRect PreviewMode;
	if(Flow.Control("tee-preview-mode", LineHeight, PreviewMode, ui_token::settings::RowGap(LineSpacing)))
		RenderSettingsTeePreviewMode(PreviewMode, Metrics);
	CUIRect ShowNinja;
	if(Flow.Control("tee-show-ninja", LineHeight, ShowNinja, ui_token::settings::RowGap(LineSpacing)) &&
		DoSettingsButton_CheckBox(SETTINGS_TEE, -1, &g_Config.m_ClShowNinja, "tee-show-ninja", Localize("Show ninja skin"), g_Config.m_ClShowNinja, &ShowNinja) && Flow.Input() && !Ui()->RenderOnly())
		g_Config.m_ClShowNinja ^= 1;
	RenderQmVisualCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmSkinOutlineLocal, "Skin outline for self and dummy", Localize("Skin outline for self and dummy"), &g_Config.m_QmSkinOutlineLocal);
	RenderQmVisualCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmSkinOutlineOthers, "Skin outline for other players", Localize("Skin outline for other players"), &g_Config.m_QmSkinOutlineOthers);
	RenderQmVisualCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmHammerSwapSkin, "Hammer skin steal", Localize("Hammer skin steal"), &g_Config.m_QmHammerSwapSkin);
	RenderQmVisualCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmSkinChangeTransition, "Skin transition animation", Localize("Skin transition animation"), &g_Config.m_QmSkinChangeTransition);
	const auto Checkbox = [&](const char *pId, const char *pLabel, int *pValue) {
		RenderQmVisualCheckbox(Content, LineHeight, LineSpacing, pValue, pId, pLabel, pValue);
	};
	Checkbox("tee-color-freeze", Localize("Use colored skins for frozen tees"), &g_Config.m_QmColorFreeze);
	if(const auto Reveal = SettingsDependentRows::Reveal("color-freeze", this, Flow, g_Config.m_QmColorFreeze))
	{
		CUIRect Row;
		if(Flow.Control("tee-color-freeze-darken", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			DoSettingsScrollbarOption(SETTINGS_TEE, -1, "tee-color-freeze-darken", &g_Config.m_QmColorFreezeDarken, &g_Config.m_QmColorFreezeDarken, &Row, Localize("Frozen color darkening"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
		Checkbox("tee-color-freeze-feet", Localize("Use skin color for frozen feet"), &g_Config.m_QmColorFreezeFeet);
	}
	Checkbox("tee-freeze-katana", Localize("Show katana on frozen players"), &g_Config.m_QmFreezeKatana);
	Checkbox("tee-white-feet", Localize("Render all custom colored feet as white feet skin"), &g_Config.m_QmWhiteFeet);
	if(const auto Reveal = SettingsDependentRows::Reveal("white-feet", this, Flow, g_Config.m_QmWhiteFeet))
	{
		CUIRect Row;
		if(Flow.Control("tee-white-feet-skin", Metrics.m_InputHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			Row.VSplitMid(&Row, nullptr);
			static CLineInput s_FeetSkin(g_Config.m_QmWhiteFeetSkin, sizeof(g_Config.m_QmWhiteFeetSkin));
			s_FeetSkin.SetEmptyText("x_ninja");
			ui_widget::InputField(SettingsUiContext("tee_white_feet", Metrics.m_UiScale), &s_FeetSkin, Row, nullptr, BodySize);
		}
	}
	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:skin_appearance", Metrics, &SectionReveal, PrewarmOnly))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	CUIRect OutlineColor;
	if(Flow.Control("skin-outline-color", Metrics.m_ButtonHeight, OutlineColor, ui_token::settings::RowGap(LineSpacing)))
	{
		static CButtonContainer s_OutlineColor;
		DoLine_ColorPicker(&s_OutlineColor, Metrics, &OutlineColor, Localize("Skin outline color"), &g_Config.m_QmSkinOutlineColor, color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmSkinOutlineColor)), false);
	}
	const auto OutlineSlider = [&](const char *pId, const char *pText, const void *pSliderId, int *pValue, int Min, int Max, const char *pSuffix) {
		CUIRect Row, Label, Control;
		if(!Flow.Control(pId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			return;
		SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		RenderQmVisualLabel(pId, &Label, pText, BodySize);
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pSliderId, &Row, pValue, &Label);
		RenderQmSettingsSliderWithValueInput(pSliderId, Control, pValue, Min, Max, pSuffix, PrewarmOnly);
	};
	static int s_WidthId, s_AlphaId;
	OutlineSlider("qmclient-skin-outline-width", Localize("Skin outline width"), &s_WidthId, &g_Config.m_QmSkinOutlineWidth, 1, 6, "");
	OutlineSlider("qmclient-skin-outline-opacity", Localize("Skin outline opacity"), &s_AlphaId, &g_Config.m_QmSkinOutlineAlpha, 0, 100, "%");

	const auto SkinTransitionRows = SettingsDependentRows::Reveal("skin-transition", this, Flow, g_Config.m_QmSkinChangeTransition);
	if(!SkinTransitionRows)
		return;
	CUIRect Row, LabelColumn, ControlColumn;
	auto RenderDropDown = [&](const char *pTextId, const char *pText, int *pValue, int MaxValue, const char **ppNames, int NumNames, CUi::SDropDownState &State, CScrollRegion &ScrollRegion) {
		const bool HasRow = Flow.Control(pTextId, LineHeight, Row);
		Flow.Space(ui_token::settings::RowGap(LineSpacing));
		if(!HasRow)
			return;
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		RenderQmVisualLabel(pTextId, &LabelColumn, pText, BodySize);
		State.m_SelectionPopupContext.m_pScrollRegion = &ScrollRegion;
		const int NewValue = DoSettingsDropDown(&ControlColumn, std::clamp(*pValue, 0, MaxValue), ppNames, NumNames, State, {}, pValue, nullptr, &Row);
		if(*pValue != NewValue)
			*pValue = NewValue;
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

	if(Flow.Control("skin-transition-duration", LineHeight, Row))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		SLabelProperties DurationLabelProps;
		DurationLabelProps.m_DisallowNewline = true;
		DurationLabelProps.m_StopAtEnd = true;
		DurationLabelProps.m_MinimumFontSize = 6.0f;
		RenderQmVisualLabel("qmclient-skin-transition-duration", &LabelColumn, Localize("Skin transition duration"), BodySize, TEXTALIGN_ML, DurationLabelProps);
		static int s_QmSkinChangeTransitionMsInputId;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_QmSkinChangeTransitionMsInputId, &Row, &g_Config.m_QmSkinChangeTransitionMs, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(&s_QmSkinChangeTransitionMsInputId, ControlColumn, &g_Config.m_QmSkinChangeTransitionMs, 0, 2000, "ms", PrewarmOnly);
	}
	Flow.Space(ui_token::settings::RowGap(LineSpacing));

	static CUi::SDropDownState s_SkinTransitionEasingDropDownState;
	static CScrollRegion s_SkinTransitionEasingDropDownScrollRegion;
	const char *apSkinTransitionEasingNames[] = {Localize("Ease out cubic"), Localize("Elastic back"), Localize("Linear"), Localize("Ease in out quad")};
	RenderDropDown("qmclient-skin-transition-easing", Localize("Skin transition easing"), &g_Config.m_QmSkinChangeTransitionEasing, 3, apSkinTransitionEasingNames, std::size(apSkinTransitionEasingNames), s_SkinTransitionEasingDropDownState, s_SkinTransitionEasingDropDownScrollRegion);

	if(Flow.Control("skin-transition-intensity", LineHeight, Row))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		RenderQmVisualLabel("qmclient-skin-transition-intensity", &LabelColumn, Localize("Skin transition intensity"), BodySize);
		static int s_QmSkinChangeTransitionIntensityInputId;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_QmSkinChangeTransitionIntensityInputId, &Row, &g_Config.m_QmSkinChangeTransitionIntensity, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(&s_QmSkinChangeTransitionIntensityInputId, ControlColumn, &g_Config.m_QmSkinChangeTransitionIntensity, 0, 300, "%", PrewarmOnly);
	}
	Flow.Space(ui_token::settings::RowGap(LineSpacing));
}
