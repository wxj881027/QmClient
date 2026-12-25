#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>
#include <base/types.h>

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/image.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/config_tags.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/warning.h>

#include <game/client/QmUi/QmCardOrderModel.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsFontSelection.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/animstate.h>
#include <game/client/components/binds.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/font_download_storage.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/section_loader.h>
#include <game/client/components/skins.h>
#include <game/client/components/tclient/bindwheel.h>
#include <game/client/components/tclient/trails.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/render.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace qm_tclient_cards;

// 调用点一律传临时 lambda，按值接收就只是一次移动；测量和紧凑渲染各要一份自有副本。
// 改签名要连 menus.h 里的声明一起动，省下的只有那次移动。
void CMenus::ConfigureSettingsCardSection(SSettingsSection &Section, const char *pTitle, const char *pStableCardId, std::function<float(CUIRect &, bool)> LayoutSection, float TopMargin) // NOLINT(performance-unnecessary-value-param)
{
	Section.m_pStableCardId = pStableCardId;
	// 已声明的内容不再绘制旧节标题，卡片头由公共 Deck 管理。
	Section.m_MeasureFn = [LayoutSection](CUIRect &Col) {
		std::vector<SSettingsContentRowDeclaration> vRows;
		{
			CSettingsContentLayoutScope Scope(vRows);
			LayoutSection(Col, false);
		}
		CSettingsContentLayoutCache Cache;
		const float Height = Cache.Resolve(vRows, Col.w, 0, {})->Height();
		Col.y += Height;
		Col.h = std::max(0.0f, Col.h - Height);
		return Height;
	};
	Section.m_RenderCompactFn = [LayoutSection](CUIRect &Col) { return LayoutSection(Col, true); };
	Section.m_RenderFullFn = Section.m_RenderCompactFn;
}
float CMenus::LayoutTClientPetCacheSection(CUIRect &CurrentColumn, bool)
{
	CUIRect Label, Button, PetSkinBox;
	IUiContext TClientPetTextInputCtx;
	TClientPetTextInputCtx.m_pUi = Ui();
	TClientPetTextInputCtx.m_pTooltips = &GameClient()->m_Tooltips;
	TClientPetTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	TClientPetTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	TClientPetTextInputCtx.m_ScopeHash = MakeUiScopeHash("settings_tclient_pet_text_inputs");
	TClientPetTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	const float SavedY = CurrentColumn.y;
	CSettingsContentLayoutFlow Flow(CurrentColumn);
	{
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_QmPetShow != 0;
		Spec.m_pFlipValue = &g_Config.m_QmPetShow;
		Spec.m_pConfigValue = &g_Config.m_QmPetShow;
		Spec.m_pOverrideValue = &g_Config.m_QmPetShow;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, &g_Config.m_QmPetShow, "tclient-show-pet", Localize("Show the pet"), LineSize, Spec);
	}
	qm_settings_row::SettingsScrollbarRow(this, Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, "tclient-pet-size", "tclient-pet-size", Localize("Pet size"), &g_Config.m_QmPetSize, LineSize, 10, 500, &CUi::ms_LinearScrollbarScale, 0, "%");
	qm_settings_row::SettingsScrollbarRow(this, Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-pet-alpha", "tclient-pet-alpha", Localize("Pet alpha"), &g_Config.m_QmPetAlpha, LineSize, 10, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	if(Flow.Control("tclient-pet-skin", LineSize, PetSkinBox))
	{
		SplitSettingsControlRow(PetSkinBox, CurrentSettingsContentMetrics(), &Label, &Button);
		DoSettingsMenuLabel(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, nullptr, &Label, Localize("Pet Skin:"), FontSize, TEXTALIGN_ML);
		static CLineInput s_PetSkin(g_Config.m_QmPetSkin, sizeof(g_Config.m_QmPetSkin));
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_PetSkin, &PetSkinBox, g_Config.m_QmPetSkin, &Label);
		ui_widget::InputField(TClientPetTextInputCtx, &s_PetSkin, Button, nullptr, EditBoxFontSize, nullptr, true);
	}
	return CurrentColumn.y - SavedY;
}
float CMenus::LayoutTClientHudCacheSection(CUIRect &CurrentColumn, bool)
{
	const float SavedY = CurrentColumn.y;
	CSettingsContentLayoutFlow Flow(CurrentColumn);
	{
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_QmMiniDebug != 0;
		Spec.m_pFlipValue = &g_Config.m_QmMiniDebug;
		Spec.m_pConfigValue = &g_Config.m_QmMiniDebug;
		Spec.m_pOverrideValue = &g_Config.m_QmMiniDebug;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, &g_Config.m_QmMiniDebug, "tclient-mini-debug", Localize("Show position and angle (mini debug)"), LineSize, Spec);
	}
	{
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_QmShowCenter != 0;
		Spec.m_pFlipValue = &g_Config.m_QmShowCenter;
		Spec.m_pConfigValue = &g_Config.m_QmShowCenter;
		Spec.m_pOverrideValue = &g_Config.m_QmShowCenter;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, &g_Config.m_QmShowCenter, "tclient-show-center-line", Localize("Show the screen center line"), LineSize, Spec);
	}
	if(const auto ShowCenterLineRevealScope = qm_settings_row::RevealGroup("show-center-line", this, Flow, g_Config.m_QmShowCenter))
	{
		static CButtonContainer s_ShowCenterLineColor;
		// 默认色必须按 HSL 打包解回色块：配置项存的是 HSLA 位模式，直接当 RGBA 用会得到另一种颜色。
		qm_settings_row::SettingsColorRow(this, Flow, &s_ShowCenterLineColor, "tclient-center-line-color", CurrentSettingsContentMetrics(), Localize("Screen center line color"), &g_Config.m_QmShowCenterColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmShowCenterColor, true)), CurrentSettingsContentMetrics().m_ButtonHeight, qm_settings_row::AUTO_SPACING, false, nullptr, true, true);
		qm_settings_row::SettingsScrollbarRow(this, Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-center-line-width", "tclient-center-line-width", Localize("Screen center line width"), &g_Config.m_QmShowCenterWidth, LineSize, 0, 20);
	}
	return CurrentColumn.y - SavedY;
}
SSettingsSection CMenus::BuildTClientPetCacheSection()
{
	SSettingsSection S;
	S.m_pName = "Pet";
	ConfigureSettingsCardSection(S, "Pet", "tclient:pet", [this](CUIRect &Col, bool Render) -> float { return LayoutTClientPetCacheSection(Col, Render); }, MarginBetweenSections);
	S.m_DependencyConfigInts = {&g_Config.m_QmPetShow, &g_Config.m_QmPetSize, &g_Config.m_QmPetAlpha};
	return S;
}
SSettingsSection CMenus::BuildTClientHudCacheSection()
{
	SSettingsSection S;
	S.m_pName = "TClient HUD";
	ConfigureSettingsCardSection(S, "TClient HUD", "tclient:hud", [this](CUIRect &Col, bool Render) -> float { return LayoutTClientHudCacheSection(Col, Render); }, Margin);
	S.m_DependencyConfigInts = {
		&g_Config.m_QmMiniDebug,
		&g_Config.m_QmShowCenter,
		&g_Config.m_QmShowCenterWidth,
	};
	S.m_DependencyConfigCols = {&g_Config.m_QmShowCenterColor};
	return S;
}
