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
#include <game/client/QmUi/SettingsPersonalization.h>
#include <game/client/QmUi/SettingsPreview.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/QmUi/cards/QmColorGradientEditor.h>
#include <game/client/QmUi/cards/QmTeeTrailPreview.h>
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
#include <game/map/qm_outline_gradient_render.h>
#include <game/map/qm_outline_palette.h>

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

float CMenus::LayoutTClientVisualEffectsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	const auto &ContentMetrics = Ctx.m_Metrics;
	const float RadioHeight = ResolveSettingsRadioRowLayout(Content, 3, ContentMetrics).m_Height;
	if(Flow.Control("tiny-tee-mode", RadioHeight, Row, RowSpacing))
	{
		int Value = g_Config.m_QmTinyTees ? (g_Config.m_QmTinyTeesOthers ? 2 : 1) : 0;
		if(DoSettingsLine_RadioMenu(SETTINGS_TEE, TEE_TAB_EFFECTS, TEE_TAB_EFFECTS, Row, "tclient-smaller-tees-label", Localize("Smaller tees"), s_vTinyTeeModeButtons, {"tclient-smaller-tees-none", "tclient-smaller-tees-self", "tclient-smaller-tees-all"}, {Localize("None"), Localize("Self"), Localize("All")}, {0, 1, 2}, Value, ContentMetrics, nullptr, &g_Config.m_QmTinyTees, &g_Config.m_QmTinyTeesOthers))
		{
			if(Flow.Input() && !Ui()->RenderOnly())
			{
				g_Config.m_QmTinyTees = Value > 0 ? 1 : 0;
				g_Config.m_QmTinyTeesOthers = Value > 1 ? 1 : 0;
			}
		}
	}
	// 开关驱动的参数行：高度按进度长出来、下面的行跟着让位，开/关都不再硬跳。
	if(const auto TinyTeeSizeRows = SettingsDependentRows::Reveal("tiny-tee-size", this, Flow, g_Config.m_QmTinyTees > 0))
	{
		if(Flow.Control("tiny-tee-size", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, TEE_TAB_EFFECTS, TEE_TAB_EFFECTS, "tclient-tiny-tee-size", &g_Config.m_QmTinyTeeSize, &g_Config.m_QmTinyTeeSize, &Row, Localize("Tiny Tee Size"), 85, 115);
		}
	}
	if(Flow.Control("fake-ctf-flags", RadioHeight, Row, RowSpacing))
	{
		static std::vector<CButtonContainer> s_vButtonContainers = {{}, {}, {}};
		int Value = g_Config.m_QmFakeCtfFlags;
		if(DoSettingsLine_RadioMenu(SETTINGS_TEE, TEE_TAB_EFFECTS, TEE_TAB_EFFECTS, Row, "tclient-fake-ctf-flags-label", Localize("Fake CTF flags"), s_vButtonContainers, {"tclient-fake-ctf-flags-none", "tclient-fake-ctf-flags-red", "tclient-fake-ctf-flags-blue"}, {Localize("None"), Localize("Red"), Localize("Blue")}, {0, 1, 2}, Value, ContentMetrics, nullptr, &g_Config.m_QmFakeCtfFlags))
		{
			if(Flow.Input() && !Ui()->RenderOnly())
				g_Config.m_QmFakeCtfFlags = Value;
		}
	}
	// Q 弹 Tee 开关放在基础项最后一行：平时只占一个开关，打开后直接展开三项细调，不再经过“个性调整”折叠。
	if(Flow.Control("jelly-toggle", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, TEE_TAB_EFFECTS, &g_Config.m_QmJellyTee, "tclient-enable-jelly-tee", Localize("Enable Jelly Tee"), &g_Config.m_QmJellyTee, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	if(const auto JellyRows = SettingsDependentRows::Reveal("jelly-detail", this, Flow, g_Config.m_QmJellyTee != 0))
	{
		if(Flow.Control("jelly-others", LineSize, Row, ui_token::settings::row::SUB.m_Spacing))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, TEE_TAB_EFFECTS, &g_Config.m_QmJellyTeeOthers, "tclient-jelly-others", Localize("Jelly others"), &g_Config.m_QmJellyTeeOthers, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("jelly-strength", LineSize, Row, ui_token::settings::row::SUB.m_Spacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, TEE_TAB_EFFECTS, TEE_TAB_EFFECTS, "tclient-jelly-strength", &g_Config.m_QmJellyTeeStrength, &g_Config.m_QmJellyTeeStrength, &Row, Localize("Jelly strength"), 0, 1000);
		}
		if(Flow.Control("jelly-duration", LineSize, Row, ui_token::settings::row::SUB.m_Spacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, TEE_TAB_EFFECTS, TEE_TAB_EFFECTS, "tclient-jelly-duration", &g_Config.m_QmJellyTeeDuration, &g_Config.m_QmJellyTeeDuration, &Row, Localize("Jelly duration"), 1, 500);
		}
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientPlayerIndicatorCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	if(Flow.Control("enabled", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmPlayerIndicator, "tclient-player-indicator-enabled", Localize("Show any enabled Indicators"), &g_Config.m_QmPlayerIndicator, &Row, LineSize);
	}
	if(Flow.Control("hide-visible", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmIndicatorHideVisible, "tclient-indicator-hide-visible", Localize("Hide indicator for tees on your screen"), &g_Config.m_QmIndicatorHideVisible, &Row, LineSize);
	}
	if(Flow.Control("freeze-only", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmPlayerIndicatorFreeze, "tclient-player-indicator-freeze-only", Localize("Show only freeze Players"), &g_Config.m_QmPlayerIndicatorFreeze, &Row, LineSize);
	}
	if(Flow.Control("team-only", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmIndicatorTeamOnly, "tclient-indicator-team-only", Localize("Only show after joining a team"), &g_Config.m_QmIndicatorTeamOnly, &Row, LineSize);
	}
	if(Flow.Control("tees", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmIndicatorTees, "tclient-indicator-tees", Localize("Render tiny tees instead of circles"), &g_Config.m_QmIndicatorTees, &Row, LineSize);
	}
	if(Flow.Control("warlist", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmWarListIndicator, "tclient-warlist-indicator", Localize("Use warlist groups for indicator"), &g_Config.m_QmWarListIndicator, &Row, LineSize);
	}
	float SectionReveal = 0.0f;
	if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "tclient:player-indicator", Ctx.m_Metrics, &SectionReveal, Ctx.m_ReadOnly))
	{
		const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
		if(Flow.Control("radius", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-indicator-radius", &g_Config.m_QmIndicatorRadius, &g_Config.m_QmIndicatorRadius, &Row, Localize("Indicator size"), 1, 16);
		}
		if(Flow.Control("opacity", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-indicator-opacity", &g_Config.m_QmIndicatorOpacity, &g_Config.m_QmIndicatorOpacity, &Row, Localize("Indicator opacity"), 0, 100);
		}
		if(Flow.Control("variable-distance", LineSize, Row, RowSpacing))
		{
			DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmIndicatorVariableDistance, "tclient-indicator-variable-distance", Localize("Change indicator offset based on distance to other tees"), &g_Config.m_QmIndicatorVariableDistance, &Row, LineSize);
		}
		// 固定偏移与跟随距离共用同一个 offset 行：行 id、控件和取值范围都不变，只有文案随模式切换。
		// 不能按 if/else 各声明一份——交叉过渡时同一个行 id 会出现两行、在同一位置叠起来；
		// 跟随距离多出来的两个参数行走条件行展开，收起时整块不声明。
		const bool IndicatorVariableDistance = g_Config.m_QmIndicatorVariableDistance != 0;
		if(Flow.Control("offset", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-indicator-offset", &g_Config.m_QmIndicatorOffset, &g_Config.m_QmIndicatorOffset, &Row, IndicatorVariableDistance ? Localize("Indicator min offset") : Localize("Indicator offset"), 16, 200);
		}
		if(const auto IndicatorVariableDistanceRows = SettingsDependentRows::Reveal("indicator-variable-distance", this, Flow, IndicatorVariableDistance))
		{
			if(Flow.Control("max-offset", LineSize, Row, RowSpacing))
			{
				DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-indicator-offset-max", &g_Config.m_QmIndicatorOffsetMax, &g_Config.m_QmIndicatorOffsetMax, &Row, Localize("Indicator max offset"), 16, 200);
			}
			if(Flow.Control("max-distance", LineSize, Row, RowSpacing))
			{
				DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-indicator-max-distance", &g_Config.m_QmIndicatorMaxDistance, &g_Config.m_QmIndicatorMaxDistance, &Row, Localize("Indicator max distance"), 500, 7000);
			}
		}
		if(const auto WarListIndicatorRows = SettingsDependentRows::Reveal("warlist-indicator", this, Flow, g_Config.m_QmWarListIndicator))
		{
			if(Flow.Control("warlist-colors", LineSize, Row, RowSpacing))
			{
				DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmWarListIndicatorColors, "tclient-warlist-indicator-colors", Localize("Use warlist colors instead of regular colors"), &g_Config.m_QmWarListIndicatorColors, &Row, LineSize);
			}
			if(Flow.Control("warlist-all", LineSize, Row, RowSpacing))
			{
				DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmWarListIndicatorAll, "tclient-warlist-indicator-all", Localize("Show all warlist groups"), &g_Config.m_QmWarListIndicatorAll, &Row, LineSize);
			}
			const auto &WarList = GameClient()->m_WarList;
			if(const auto *pEnemy = PlacePlayerIndicatorWarGroupRow(Flow, Row, WarList, WARLIST_BUILTIN_GROUP_ENEMY, "warlist-enemy", LineSize, RowSpacing))
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Show %s group"), pEnemy->m_aWarName);
				DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmWarListIndicatorEnemy, "tclient-warlist-indicator-enemy", aBuf, &g_Config.m_QmWarListIndicatorEnemy, &Row, LineSize);
			}
			if(const auto *pTeam = PlacePlayerIndicatorWarGroupRow(Flow, Row, WarList, WARLIST_BUILTIN_GROUP_TEAM, "warlist-team", LineSize, RowSpacing))
			{
				char aBuf[128];
				str_format(aBuf, sizeof(aBuf), Localize("Show %s group"), pTeam->m_aWarName);
				DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmWarListIndicatorTeam, "tclient-warlist-indicator-team", aBuf, &g_Config.m_QmWarListIndicatorTeam, &Row, LineSize);
			}
		}
		if(!g_Config.m_QmWarListIndicatorColors || !g_Config.m_QmWarListIndicator)
		{
			if(Flow.Control("alive-color", LineSize, Row, RowSpacing))
			{
				static CButtonContainer s_IndicatorAliveColorId;
				DoLine_ColorPicker(&s_IndicatorAliveColorId, CurrentSettingsContentMetrics(), &Row, Localize("Indicator alive color"), &g_Config.m_QmIndicatorAlive, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmIndicatorAlive)), false);
			}
			if(Flow.Control("freeze-color", LineSize, Row, RowSpacing))
			{
				static CButtonContainer s_IndicatorDeadColorId;
				DoLine_ColorPicker(&s_IndicatorDeadColorId, CurrentSettingsContentMetrics(), &Row, Localize("Indicator in freeze color"), &g_Config.m_QmIndicatorFreeze, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmIndicatorFreeze)), false);
			}
			if(Flow.Control("saved-color", LineSize, Row, RowSpacing))
			{
				static CButtonContainer s_IndicatorSavedColorId;
				DoLine_ColorPicker(&s_IndicatorSavedColorId, CurrentSettingsContentMetrics(), &Row, Localize("Indicator safe color"), &g_Config.m_QmIndicatorSaved, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmIndicatorSaved)), false);
			}
		}
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientTeeStatusBarCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	if(Flow.Control("show-frozen-hud", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmShowFrozenHud, "tclient-show-frozen-hud", Localize("Show tee status bar"), &g_Config.m_QmShowFrozenHud, &Row, LineSize);
	}
	if(Flow.Control("frozen-hud-skins", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmShowFrozenHudSkins, "tclient-frozen-hud-skins", Localize("Use custom skins instead of the ninja tee"), &g_Config.m_QmShowFrozenHudSkins, &Row, LineSize);
	}
	if(Flow.Control("frozen-hud-team-only", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmFrozenHudTeamOnly, "tclient-frozen-hud-team-only", Localize("Only show after joining a team"), &g_Config.m_QmFrozenHudTeamOnly, &Row, LineSize);
	}
	if(Flow.Control("show-frozen-text", LineSize, Row, RowSpacing))
	{
		if(DoTClientSettingsButton_CheckBox(&g_Config.m_QmShowFrozenText, "tclient-show-frozen-text", Localize("Show the number of tees still alive"), g_Config.m_QmShowFrozenText >= 1, &Row))
		{
			if(Flow.Input() && !Ui()->RenderOnly())
				g_Config.m_QmShowFrozenText = g_Config.m_QmShowFrozenText >= 1 ? 0 : 1;
		}
	}
	if(const auto ShowFrozenCountRows = SettingsDependentRows::Reveal("show-frozen-count", this, Flow, g_Config.m_QmShowFrozenText))
	{
		if(Flow.Control("show-frozen-count", LineSize, Row, RowSpacing))
		{
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_CountFrozenText, &Row, &g_Config.m_QmShowFrozenText);
			if(DoTClientSettingsButton_CheckBox(&s_CountFrozenText, "tclient-show-frozen-count-text", Localize("Show the number of frozen tees"), g_Config.m_QmShowFrozenText == 2, &Row))
			{
				if(Flow.Input() && !Ui()->RenderOnly())
					g_Config.m_QmShowFrozenText = g_Config.m_QmShowFrozenText != 2 ? 2 : 1;
			}
		}
	}
	if(Flow.Control("frozen-max-rows", LineSize, Row, RowSpacing))
	{
		DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-frozen-max-rows", &g_Config.m_QmFrozenMaxRows, &g_Config.m_QmFrozenMaxRows, &Row, Localize("Maximum rows"), 1, 6);
	}
	if(Flow.Control("frozen-hud-tee-size", LineSize, Row, RowSpacing))
	{
		DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-frozen-hud-tee-size", &g_Config.m_QmFrozenHudTeeSize, &g_Config.m_QmFrozenHudTeeSize, &Row, Localize("Tee size"), 8, 27);
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientTileOutlinesCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	const SSettingsContentMetrics Metrics = Ctx.m_Metrics;
	const float RowHeight = Metrics.m_LineHeight;
	const float RowGapPx = Metrics.m_LineSpacing;
	const float BodySize = Metrics.m_BodySize;
	CUIRect Row;
	if(Flow.Control("outline-enabled", RowHeight, Row, ui_token::settings::RowGap(RowGapPx)))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, &g_Config.m_QmOutline, "tclient-outline-enabled", Localize("Show all enabled outlines"), &g_Config.m_QmOutline, &Row, RowHeight, 0.0f, BodySize);
	}
	if(Flow.Control("outline-entities", RowHeight, Row, ui_token::settings::RowGap(RowGapPx)))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, &g_Config.m_QmOutlineEntities, "tclient-outline-entities", Localize("Only show outlines in the entities layer"), &g_Config.m_QmOutlineEntities, &Row, RowHeight, 0.0f, BodySize);
	}
	// 全局透明度作用于所有类型，属于主行，不能和某个类型的具体参数混在一起。
	if(Flow.Control("outline-opacity", RowHeight, Row, ui_token::settings::RowGap(RowGapPx)))
	{
		DoSettingsScrollbarOption(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, "tclient-outline-opacity", &g_Config.m_QmOutlineAlpha, &g_Config.m_QmOutlineAlpha, &Row, Localize("Outline opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	}
	if(Flow.Control("outline-solid-opacity", RowHeight, Row, ui_token::settings::RowGap(RowGapPx)))
	{
		DoSettingsScrollbarOption(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, "tclient-outline-solid-opacity", &g_Config.m_QmOutlineSolidAlpha, &g_Config.m_QmOutlineSolidAlpha, &Row, Localize("Solid tile outline opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	}
	// 开启类型后用整行调色板。关闭时仍可从主行查看和修改首色。
	static CButtonContainer s_aOutlineResetButtons[(int)qm_outline::EType::COUNT];
	static CButtonContainer s_aOutlineAddButtons[(int)qm_outline::EType::COUNT];
	static CButtonContainer s_aOutlineRemoveButtons[(int)qm_outline::EType::COUNT];
	const auto OutlineType = [&](qm_outline::EType Type, const char *pId, const char *pName, int &Enabled, int &Width, unsigned ColorDefault) {
		const auto Palette = qm_outline::PaletteConfig(Type);
		const int Index = (int)Type;
		const int NumColors = Palette.Count();
		const bool CanEdit = Flow.Input() && !Ctx.m_ReadOnly;
		CUiScopedPointerInputSuppression SuppressPointer(Ui(), !CanEdit);
		CUIRect TypeRow;
		if(Flow.Control(pId, Metrics.m_ButtonHeight, TypeRow, ui_token::settings::row::PRIMARY.m_Spacing))
		{
			// 色块与重置按钮复用颜色行组件几何：两者都是行高正方形，和其他颜色行同一套 Token。
			const SSettingsColorRowLayout TypeLayout = ResolveSettingsColorRowLayout(TypeRow, Metrics, false, false);
			const int Checked = Enabled != 0;
			CUIRect Label = TypeLayout.m_LabelRect;
			if(Checked)
				Label.w = TypeLayout.m_ColorButtonRect.x + TypeLayout.m_ColorButtonRect.w - Label.x;
			if(DoSettingsButton_CheckBox(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, &Enabled, pId, pName, Checked, &Label) && CanEdit)
				Enabled ^= 1;
			if(!Checked)
				DoButton_ColorPicker(&TypeLayout.m_ColorButtonRect, Palette.m_apColors[0], false);
			if(Ui()->DoButton_QmIcon(&s_aOutlineResetButtons[Index], EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &TypeLayout.m_ResetButtonRect, IGraphics::CORNER_ALL) && CanEdit)
			{
				for(auto *pColor : Palette.m_apColors)
				{
					if(m_ColorPickerPopupContext.m_pHslaColor == pColor)
						Ui()->ClosePopupMenu(&m_ColorPickerPopupContext);
					*pColor = ColorDefault;
				}
				Palette.m_Count = 1;
			}
			GameClient()->m_Tooltips.DoToolTip(&s_aOutlineResetButtons[Index], &TypeLayout.m_ResetButtonRect, Localize("Reset"));
		}
		const auto RevealRows = SettingsDependentRows::Reveal(pId, this, Flow, Enabled != 0);
		if(!RevealRows)
			return;
		// 参数行缩进一级，标签带类型前缀：一屏里出现多组「宽度」时仍能对上号。
		const std::string WidthId = std::string(pId) + "-width";
		char aWidthLabel[128];
		str_format(aWidthLabel, sizeof(aWidthLabel), "%s · %s", pName, Localize("Width", "Outlines"));
		if(Flow.Control(WidthId.c_str(), RowHeight, TypeRow, ui_token::settings::row::SUB.m_Spacing))
		{
			TypeRow.h = RowHeight;
			DoSettingsScrollbarOption(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, WidthId.c_str(), &Width, &Width, &TypeRow, aWidthLabel, 1, 16);
		}
		char aPaletteId[64];
		str_format(aPaletteId, sizeof(aPaletteId), "%s-palette", pId);
		if(Flow.Control(aPaletteId, Metrics.m_ButtonHeight, TypeRow, ui_token::settings::row::SUB.m_Spacing))
		{
			DoColorGradientPaletteRow(TypeRow, {Palette.m_apColors, Palette.m_Count}, &s_aOutlineAddButtons[Index],
				&s_aOutlineRemoveButtons[Index], Metrics, false, !CanEdit || !Enabled);
		}
		char aPreviewId[64];
		str_format(aPreviewId, sizeof(aPreviewId), "%s-gradient-preview", pId);
		if(NumColors > 1 && Flow.Control(aPreviewId, RowHeight, TypeRow, ui_token::settings::row::SUB.m_Spacing))
		{
			if(const auto *pGradient = qm_outline::Gradient(Type))
			{
				CUIRect Label, Preview;
				TypeRow.VSplitMid(&Label, &Preview);
				DoSettingsLabel(SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, aPreviewId, &Label, Localize("Gradient"), BodySize, TEXTALIGN_ML);
				if(Preview.w > 0.0f)
				{
					Preview.HMargin(Preview.h * ui_token::tclient::visual::GRADIENT_PREVIEW_VERTICAL_MARGIN_RATIO, &Preview);
					Graphics()->TextureClear();
					Graphics()->QuadsBegin();
					qm_outline::DrawGradientRect(Graphics(), {pGradient, Preview.x, Preview.x + Preview.w}, {Preview.x, Preview.y, Preview.w, Preview.h}, RevealRows.Progress());
					Graphics()->QuadsEnd();
				}
			}
		}
	};
	// 每个图块种类一行、各自开关/宽度/颜色：可钩与不可钩墙体分开，冻结与深度冻结、
	// 解冻与深度解冻也分开，不用再靠“某类型 · 深度颜色”这种隐藏子项。
	// 类型开关是这张卡的主功能，必须直接可见，不能再收进“个性调整”折叠行。
	OutlineType(qm_outline::EType::SOLID, "solid", Localize("Hookable tiles"), g_Config.m_QmOutlineSolid, g_Config.m_QmOutlineWidthSolid, DefaultConfig::QmOutlineColorSolid);
	OutlineType(qm_outline::EType::NOHOOK, "nohook", Localize("Unhookable tiles"), g_Config.m_QmOutlineNoHook, g_Config.m_QmOutlineWidthNoHook, DefaultConfig::QmOutlineColorNoHook);
	OutlineType(qm_outline::EType::FREEZE, "freeze", Localize("Freeze"), g_Config.m_QmOutlineFreeze, g_Config.m_QmOutlineWidthFreeze, DefaultConfig::QmOutlineColorFreeze);
	OutlineType(qm_outline::EType::DEEP_FREEZE, "deep-freeze", Localize("Deep freeze"), g_Config.m_QmOutlineDeepFreeze, g_Config.m_QmOutlineWidthDeepFreeze, DefaultConfig::QmOutlineColorDeepFreeze);
	OutlineType(qm_outline::EType::UNFREEZE, "unfreeze", Localize("Unfreeze"), g_Config.m_QmOutlineUnfreeze, g_Config.m_QmOutlineWidthUnfreeze, DefaultConfig::QmOutlineColorUnfreeze);
	OutlineType(qm_outline::EType::DEEP_UNFREEZE, "deep-unfreeze", Localize("Deep unfreeze"), g_Config.m_QmOutlineDeepUnfreeze, g_Config.m_QmOutlineWidthDeepUnfreeze, DefaultConfig::QmOutlineColorDeepUnfreeze);
	OutlineType(qm_outline::EType::KILL, "kill", Localize("Kill"), g_Config.m_QmOutlineKill, g_Config.m_QmOutlineWidthKill, DefaultConfig::QmOutlineColorKill);
	OutlineType(qm_outline::EType::TELE, "tele", Localize("Tele"), g_Config.m_QmOutlineTele, g_Config.m_QmOutlineWidthTele, DefaultConfig::QmOutlineColorTele);
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientGhostToolsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	const bool Fng = GameClient()->IsFngServer();
	if(Fng)
		RenderFngDisabledRow(Flow, "show-others-ghosts", Localize("Show unpredicted ghosts for other players"), LineSize, RowSpacing);
	else if(Flow.Control("show-others-ghosts", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmShowOthersGhosts, "tclient-show-others-ghosts", Localize("Show unpredicted ghosts for other players"), &g_Config.m_QmShowOthersGhosts, &Row, LineSize);
	}
	if(!Fng && Flow.Control("swap-ghosts", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmSwapGhosts, "tclient-swap-ghosts", Localize("Swap ghosts with regular players"), &g_Config.m_QmSwapGhosts, &Row, LineSize);
	}
	if(!Fng && Flow.Control("hide-frozen-ghosts", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmHideFrozenGhosts, "tclient-hide-frozen-ghosts", Localize("Hide ghosts of frozen players"), &g_Config.m_QmHideFrozenGhosts, &Row, LineSize);
	}
	if(Flow.Control("ghost-replay-feedback", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmGhostViewFeedback, "tclient-ghost-replay-feedback", Localize("Replay ghost sounds and effects"), &g_Config.m_QmGhostViewFeedback, &Row, LineSize);
	}
	if(!Fng && Flow.Control("render-ghost-as-circle", LineSize, Row, RowSpacing))
	{
		DoTClientSettingsButton_CheckBoxAutoVMarginAndSet(&g_Config.m_QmRenderGhostAsCircle, "tclient-render-ghost-as-circle", Localize("Render ghosts as circles"), &g_Config.m_QmRenderGhostAsCircle, &Row, LineSize);
	}
	if(!Fng && Flow.Control("toggle-ghost-key", LineSize, Row, RowSpacing))
	{
		static CButtonContainer s_ReaderButtonGhost, s_ClearButtonGhost;
		DoLine_KeyReader(Row, s_ReaderButtonGhost, s_ClearButtonGhost, Localize("Toggle ghost key"), "toggle qm_show_others_ghosts 0 1");
	}
	if(!Fng && Flow.Control("predicted-ghost-opacity", LineSize, Row, RowSpacing))
	{
		DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-predicted-ghost-opacity", &g_Config.m_QmPredGhostsAlpha, &g_Config.m_QmPredGhostsAlpha, &Row, Localize("Predicted ghost opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	}
	if(!Fng && Flow.Control("unpredicted-ghost-opacity", LineSize, Row, RowSpacing))
	{
		DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-unpredicted-ghost-opacity", &g_Config.m_QmUnpredGhostsAlpha, &g_Config.m_QmUnpredGhostsAlpha, &Row, Localize("Unpredicted ghost opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientRainbowCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	// 总开关放在卡片最上方，子组件行按显隐进度跟随展开。
	if(Flow.Control("rainbow-enabled", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmRainbowEnabled, "tclient-rainbow-enabled", Localize("Enable rainbow"), &g_Config.m_QmRainbowEnabled, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	if(const auto RainbowComponentRows = SettingsDependentRows::Reveal("rainbow-components", this, Flow, g_Config.m_QmRainbowEnabled != 0))
	{
		if(Flow.Control("rainbow-tees", LineSize, Row, ui_token::settings::RowGap(RowSpacing)))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmRainbowTees, "tclient-rainbow-tees", Localize("Rainbow Tees"), &g_Config.m_QmRainbowTees, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("rainbow-weapons", LineSize, Row, ui_token::settings::RowGap(RowSpacing)))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmRainbowWeapon, "tclient-rainbow-weapons", Localize("Rainbow weapons"), &g_Config.m_QmRainbowWeapon, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("rainbow-hook", LineSize, Row, ui_token::settings::RowGap(RowSpacing)))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmRainbowHook, "tclient-rainbow-hook", Localize("Rainbow hook"), &g_Config.m_QmRainbowHook, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
	}
	if(Flow.Control("old-team-colors", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmOldTeamColors, "tclient-old-team-colors", Localize("Legacy team colors"), &g_Config.m_QmOldTeamColors, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	if(Flow.Control("rainbow-others", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmRainbowOthers, "tclient-rainbow-others", Localize("Rainbow others"), &g_Config.m_QmRainbowOthers, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	float SectionReveal = 0.0f;
	if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "tclient:rainbow", Ctx.m_Metrics, &SectionReveal, Ctx.m_ReadOnly))
	{
		const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
		if(Flow.Control("rainbow-mode", LineSize, Row, RowSpacing))
		{
			const char *apNames[] = {Localize("Rainbow"), Localize("Pulse"), Localize("Black"), Localize("Random")};
			static CUi::SDropDownState s_RainbowDropDownState;
			static CScrollRegion s_RainbowDropDownScrollRegion;
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Ctx.m_Metrics, &Label, &Control);
			DoSettingsMenuLabel(SETTINGS_TEE, -1, -1, "tclient-rainbow-mode-label", &Label, Localize("Rainbow mode"), Ctx.m_Metrics.m_BodySize, TEXTALIGN_ML);
			s_RainbowDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_RainbowDropDownScrollRegion;
			const int Old = g_Config.m_QmRainbowMode - 1;
			const int New = DoSettingsDropDown(&Control, Old, apNames, std::size(apNames), s_RainbowDropDownState, {}, &g_Config.m_QmRainbowMode);
			if(Flow.Input() && !Ui()->RenderOnly() && Old != New)
				g_Config.m_QmRainbowMode = New + 1;
		}
		if(Flow.Control("rainbow-speed", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, -1, -1, "tclient-rainbow-speed", &g_Config.m_QmRainbowSpeed, &g_Config.m_QmRainbowSpeed, &Row, Localize("Rainbow speed"), 0, 5000, &CUi::ms_LogarithmicScrollbarScale, 0, "%");
		}
		if(Flow.Control("Cycle custom Tee hue", LineSize, Row, ui_token::settings::RowGap(RowSpacing)))
		{
			if(DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, TEE_TAB_EFFECTS, &g_Config.m_QmCycleTeeHue, "Cycle custom Tee hue", Localize("Cycle custom Tee hue"), &g_Config.m_QmCycleTeeHue, &Row, LineSize, 0.0f, Ctx.m_Metrics.m_BodySize) && g_Config.m_QmCycleTeeHue != 0)
				SetSettingsTeeDrownPreviewFrozen(false);
			char aHueTooltip[512];
			str_format(aHueTooltip, sizeof(aHueTooltip), "%s\n%s", Localize("Only affects custom Tee colors."), Localize("When TClient rainbow Tee is enabled, this feature has no effect."));
			GameClient()->m_Tooltips.DoToolTip(&g_Config.m_QmCycleTeeHue, &Row, aHueTooltip);
		}
		if(const auto HueRows = SettingsDependentRows::Reveal("custom-tee-hue", this, Flow, g_Config.m_QmCycleTeeHue))
		{
			if(Flow.Control("Also apply to dummy", LineSize, Row, ui_token::settings::SubRowGap(RowSpacing)))
				DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, TEE_TAB_EFFECTS, &g_Config.m_QmCycleTeeHueDummy, "Also apply to dummy", Localize("Also apply to dummy"), &g_Config.m_QmCycleTeeHueDummy, &Row, LineSize, 0.0f, Ctx.m_Metrics.m_BodySize);
			if(Flow.Control("qmclient-cycle-tee-hue-speed", LineSize, Row, ui_token::settings::SubRowGap(RowSpacing)))
			{
				CUIRect Label, Control;
				SplitSettingsControlRow(Row, Ctx.m_Metrics, &Label, &Control);
				DoSettingsLabel(SETTINGS_TEE, TEE_TAB_EFFECTS, "qmclient-cycle-tee-hue-speed", &Label, Localize("Hue speed"), Ctx.m_Metrics.m_BodySize, TEXTALIGN_ML);
				static int s_HueSpeedId;
				GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_HueSpeedId, &Row, &g_Config.m_QmCycleTeeHueSpeed, &Label);
				RenderQmSettingsSliderWithValueInput(&s_HueSpeedId, Control, &g_Config.m_QmCycleTeeHueSpeed, 0, 360, "°/s", Ui()->RenderOnly());
			}
		}
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientTeeTrailsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	if(Flow.Control("tee-trail-enabled", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmTeeTrail, "tclient-tee-trail-enabled", Localize("Enable tee trails"), &g_Config.m_QmTeeTrail, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	if(Flow.Control("tee-trail-others", LineSize, Row, RowSpacing))
	{
		DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmTeeTrailOthers, "tclient-tee-trail-others", Localize("Show other tees' trails"), &g_Config.m_QmTeeTrailOthers, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
	}
	float SectionReveal = 0.0f;
	if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "tclient:tee-trails", Ctx.m_Metrics, &SectionReveal, Ctx.m_ReadOnly))
	{
		const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
		// 拖尾预览放在展开区第一行，高度按约四行正文推导并夹在可用范围内。
		const float PreviewHeight = std::clamp(
			Ctx.m_Metrics.m_LineHeight * ui_token::tclient::visual::TEE_TRAIL_PREVIEW_HEIGHT_ROWS +
				Ctx.m_Metrics.m_LineSpacing * ui_token::tclient::visual::TEE_TRAIL_PREVIEW_GAP_ROWS,
			ui_token::tclient::visual::TEE_TRAIL_PREVIEW_MIN_HEIGHT,
			ui_token::tclient::visual::TEE_TRAIL_PREVIEW_MAX_HEIGHT);
		CUIRect PreviewRect;
		if(Flow.Control("tee-trail-preview", PreviewHeight, PreviewRect, ui_token::settings::RowGap(RowSpacing)))
		{
			if(Render && Flow.Drawing())
			{
				ui_widget::RenderSettingsPreviewBox(Ui(), PreviewRect, ui_token::spacing::SM * Ctx.m_Metrics.m_UiScale,
					[&](CUi *, const CUIRect &ContentRect) {
						qm_card_catalog::RenderTeeTrailPreview(GameClient(), Ui(), ContentRect, Ctx.m_Metrics);
					});
			}
		}
		if(Flow.Control("tee-trail-fade", LineSize, Row, RowSpacing))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmTeeTrailFade, "tclient-tee-trail-fade", Localize("Fade trail alpha"), &g_Config.m_QmTeeTrailFade, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("tee-trail-taper", LineSize, Row, RowSpacing))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmTeeTrailTaper, "tclient-tee-trail-taper", Localize("Taper trail width"), &g_Config.m_QmTeeTrailTaper, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("tee-trail-style-colors", LineSize, Row, RowSpacing))
		{
			DoSettingsButton_CheckBoxAutoVMarginAndSet(SETTINGS_TEE, -1, &g_Config.m_QmTeeTrailStyleColors, "tclient-tee-trail-style-colors", Localize("Use style colors"), &g_Config.m_QmTeeTrailStyleColors, &Row, LineSize, 0.0f, CurrentSettingsContentMetrics().m_BodySize);
		}
		if(Flow.Control("color-mode", LineSize, Row, RowSpacing))
		{
			const char *apNames[] = {Localize("Solid"), Localize("Tee"), Localize("Rainbow"), Localize("Speed")};
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Ctx.m_Metrics, &Label, &Control);
			DoSettingsMenuLabel(SETTINGS_TEE, -1, -1, "tclient-tee-trail-color-mode-label", &Label, Localize("Trail color mode"), Ctx.m_Metrics.m_BodySize, TEXTALIGN_ML);
			s_TrailDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_TrailDropDownScrollRegion;
			const int Old = g_Config.m_QmTeeTrailColorMode - 1;
			const int New = DoSettingsDropDown(&Control, Old, apNames, std::size(apNames), s_TrailDropDownState, {}, &g_Config.m_QmTeeTrailColorMode, nullptr, &Row);
			if(Flow.Input() && !Ui()->RenderOnly() && New != Old)
				g_Config.m_QmTeeTrailColorMode = New + 1;
		}
		// 纯色颜色行由「color-mode」控制，紧跟其后，不能排在 trail-style 行下面。
		if(const auto TeeTrailSolidColorRows = SettingsDependentRows::Reveal("tee-trail-solid-color", this, Flow, g_Config.m_QmTeeTrailColorMode == CTrails::COLORMODE_SOLID))
		{
			if(Flow.Control("solid-color", LineSize, Row, RowSpacing))
			{
				static CButtonContainer s_TeeTrailColor;
				DoLine_ColorPicker(&s_TeeTrailColor, CurrentSettingsContentMetrics(), &Row, Localize("Tee trail color"), &g_Config.m_QmTeeTrailColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmTeeTrailColor)), false);
			}
		}
		if(Flow.Control("trail-style", LineSize, Row, RowSpacing))
		{
			const char *apNames[] = {
				Localize("Original"),
				Localize("Manga: Ink Slash"),
				Localize("Magic: Spirit Script"),
				Localize("Pixel: Layer Shift"),
				Localize("Aurora: Polar Veil"),
				Localize("Ink: Paper Bloom"),
				Localize("Ignis: Ember Spirit"),
				Localize("Stardust: Constellation"),
				Localize("Black Flash: Void Rift"),
			};
			// 下拉框按艺术样式顺序显示；4、5 是旧配置编号，不进入列表，保存值仍写样式编号。
			const int aStyleIds[] = {
				qm_tee_trail::STYLE_ORIGINAL,
				qm_tee_trail::STYLE_MANGA,
				qm_tee_trail::STYLE_MAGIC,
				qm_tee_trail::STYLE_PIXEL,
				qm_tee_trail::STYLE_AURORA,
				qm_tee_trail::STYLE_INK,
				qm_tee_trail::STYLE_IGNIS,
				qm_tee_trail::STYLE_STARDUST,
				qm_tee_trail::STYLE_BLACKFLASH,
			};
			static_assert(std::size(apNames) == std::size(aStyleIds), "trail style names must match ids");
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Ctx.m_Metrics, &Label, &Control);
			DoSettingsMenuLabel(SETTINGS_TEE, -1, -1, "tclient-tee-trail-style-label", &Label, Localize("Trail style"), Ctx.m_Metrics.m_BodySize, TEXTALIGN_ML);
			s_TrailStyleDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_TrailStyleDropDownScrollRegion;
			const int Current = qm_tee_trail::ResolveStyle(g_Config.m_QmTeeTrailStyle);
			int Old = 0;
			for(size_t i = 0; i < std::size(aStyleIds); ++i)
				if(aStyleIds[i] == Current)
					Old = int(i);
			const int New = DoSettingsDropDown(&Control, Old, apNames, std::size(apNames), s_TrailStyleDropDownState, {}, &g_Config.m_QmTeeTrailStyle, nullptr, &Row);
			if(Flow.Input() && !Ui()->RenderOnly() && New != Old && New >= 0 && New < int(std::size(aStyleIds)))
				g_Config.m_QmTeeTrailStyle = aStyleIds[New];
		}
		if(Flow.Control("tee-trail-width", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, -1, -1, "tclient-tee-trail-width", &g_Config.m_QmTeeTrailWidth, &g_Config.m_QmTeeTrailWidth, &Row, Localize("Trail width"), 0, 20);
		}
		if(Flow.Control("tee-trail-length", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, -1, -1, "tclient-tee-trail-length", &g_Config.m_QmTeeTrailLength, &g_Config.m_QmTeeTrailLength, &Row, Localize("Trail length"), 0, 200);
		}
		if(Flow.Control("tee-trail-alpha", LineSize, Row, RowSpacing))
		{
			DoSettingsScrollbarOption(SETTINGS_TEE, -1, -1, "tclient-tee-trail-alpha", &g_Config.m_QmTeeTrailAlpha, &g_Config.m_QmTeeTrailAlpha, &Row, Localize("Trail alpha"), 0, 100);
		}
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientBackgroundDrawCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	if(Flow.Control("draw-key", LineSize, Row, RowSpacing))
	{
		static CButtonContainer s_ReaderButtonDraw, s_ClearButtonDraw;
		DoLine_KeyReader(Row, s_ReaderButtonDraw, s_ClearButtonDraw, Localize("Draw where mouse is"), "+bg_draw");
	}
	if(Flow.Control("color", LineSize, Row, RowSpacing))
	{
		static CButtonContainer s_BgDrawColor;
		DoLine_ColorPicker(&s_BgDrawColor, CurrentSettingsContentMetrics(), &Row, Localize("Color"), &g_Config.m_QmBgDrawColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmBgDrawColor)), false);
	}
	if(Flow.Control("fade-time", LineSize, Row, RowSpacing))
	{
		if(g_Config.m_QmBgDrawFadeTime == 0)
			DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-bg-draw-fade-time", &g_Config.m_QmBgDrawFadeTime, &g_Config.m_QmBgDrawFadeTime, &Row, Localize("Stroke fade time"), 0, 600, &CUi::ms_LinearScrollbarScale, 0, Localize(" seconds (never)"));
		else
			DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-bg-draw-fade-time", &g_Config.m_QmBgDrawFadeTime, &g_Config.m_QmBgDrawFadeTime, &Row, Localize("Stroke fade time"), 0, 600, &CUi::ms_LinearScrollbarScale, 0, Localize(" seconds"));
	}
	if(Flow.Control("width", LineSize, Row, RowSpacing))
	{
		DoSettingsScrollbarOption(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "tclient-bg-draw-width", &g_Config.m_QmBgDrawWidth, &g_Config.m_QmBgDrawWidth, &Row, Localize("Width"), 1, 50);
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

namespace qm_tclient_cards
{
	CUi::SDropDownState s_TrailDropDownState;
	CScrollRegion s_TrailDropDownScrollRegion;
	CUi::SDropDownState s_TrailStyleDropDownState;
	CScrollRegion s_TrailStyleDropDownScrollRegion;
} // namespace qm_tclient_cards
