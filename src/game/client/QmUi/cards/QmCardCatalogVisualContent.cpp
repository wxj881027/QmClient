#include "QmCardCatalogInternal.h"

#include <base/lock.h>
#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmChatBubble.h>
#include <game/client/QmUi/QmTextureFade.h>
#include <game/client/QmUi/SettingsBindCache.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_index.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>
#include <game/client/components/qmclient/qmclient_utils.h>
#include <game/client/components/qmclient/translate/translate_backend.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>
#include <game/map/qm_entity_procedural.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using namespace FontIcons;

void CMenus::RenderQmVisualStreamerContent(CUIRect &Content, float LineHeight, float LineSpacing)
{
	SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	Metrics.m_LineHeight = LineHeight;
	Metrics.m_LineSpacing = LineSpacing;
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
		{
			{&g_Config.m_ClStreamerMode, "Hide save codes and QQ message previews", Localize("Hide save codes and QQ message previews")},
			{&g_Config.m_QmStreamerFilterWords, "Filter sensitive words", Localize("Filter sensitive words")},
			{&g_Config.m_QmStreamerHideNames, "Replace non-friend names with ID", Localize("Replace non-friend names with ID")},
			{&g_Config.m_QmStreamerHideSkins, "Replace non-friend skins with default", Localize("Replace non-friend skins with default")},
			{&g_Config.m_QmStreamerScoreboardDefaultFlags, "Use default flags on scoreboard", Localize("Use default flags on scoreboard")},
		},
		Metrics);
	// 组和下面的单词表文件行都改成「行自己声明行距」了：组尾不再补 Space，
	// 单词表首行自己带行前距，这里不需要边界行距。
	RenderQmWordFilterFileContent(Content, true, LineHeight, Metrics.m_BodySize);
}

void CMenus::RenderQmVisualEntityRenderContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	const bool CanCommit = Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly();
	auto RenderSlider = [&](const void *pInputId, int *pValue, const char *pTextId, const char *pTitle, int Min = 0, int Max = 100, const char *pSuffix = "%") {
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_pLabel = pTitle;
		RowOptions.m_LabelFontSize = BodySize;
		RowOptions.m_UseMenuLabel = false;
		qm_settings_row::SettingsControlRow(this, Flow, pTextId, Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Declared.m_Row, pValue, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(pInputId, Declared.m_ControlRect, pValue, Min, Max, pSuffix, PrewarmOnly);
		});
	};
	auto RenderToggle = [&](const void *pId, const char *pTextId, const char *pTitle, int *pValue) {
		DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, -1, pId, pTextId, pTitle, pValue, LineHeight, SLabelProperties{}, CanCommit);
	};

	static CUi::SDropDownState s_QmEntityRenderStyleDropDownState;
	static CScrollRegion s_QmEntityRenderStyleDropDownScrollRegion;
	static CUi::SDropDownState s_QmEntityMotionLevelDropDownState;
	static CScrollRegion s_QmEntityMotionLevelDropDownScrollRegion;
	static CUi::SDropDownState s_QmEntityMapEdgeDropDownState;
	static CScrollRegion s_QmEntityMapEdgeDropDownScrollRegion;
	static int s_QmEntityWallAlphaInputId;
	static int s_ClTextEntitiesSizeInputId;
	static CButtonContainer s_QmEntityWallColorSolidId;
	static CButtonContainer s_QmEntityWallColorNoHookId;
	s_QmEntityRenderStyleDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_QmEntityRenderStyleDropDownScrollRegion;
	s_QmEntityMotionLevelDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_QmEntityMotionLevelDropDownScrollRegion;
	s_QmEntityMapEdgeDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_QmEntityMapEdgeDropDownScrollRegion;

	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_pLabel = Localize("Entity render style");
		RowOptions.m_LabelFontSize = BodySize;
		RowOptions.m_UseMenuLabel = false;
		qm_settings_row::SettingsControlRow(this, Flow, "entity-render-style", Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const char *apStyleNames[] = {
				Localize("Follow entity skin"),
				"A - Solid",
				"B - Enamel",
			};
			const int Style = std::clamp(g_Config.m_QmEntityRenderStyle, 0, (int)std::size(apStyleNames) - 1);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int NewStyle = DoSettingsDropDown(&ControlRect, Style, apStyleNames, (int)std::size(apStyleNames), s_QmEntityRenderStyleDropDownState, {}, &g_Config.m_QmEntityRenderStyle, nullptr, &Declared.m_Row);
			if(CanCommit && NewStyle != Style)
				g_Config.m_QmEntityRenderStyle = NewStyle;
		});
	}
	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_pLabel = Localize("Entity motion");
		RowOptions.m_LabelFontSize = BodySize;
		RowOptions.m_UseMenuLabel = false;
		qm_settings_row::SettingsControlRow(this, Flow, "entity-motion-level", Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const char *apMotionNames[] = {
				Localize("Off"),
				Localize("Standard"),
				Localize("Enhanced"),
			};
			const int Motion = std::clamp(g_Config.m_QmEntityMotionLevel, 0, (int)std::size(apMotionNames) - 1);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int NewMotion = DoSettingsDropDown(&ControlRect, Motion, apMotionNames, (int)std::size(apMotionNames), s_QmEntityMotionLevelDropDownState, {}, &g_Config.m_QmEntityMotionLevel, nullptr, &Declared.m_Row);
			if(CanCommit && NewMotion != Motion)
				g_Config.m_QmEntityMotionLevel = NewMotion;
		});
	}
	static CButtonContainer s_aEntityColorIds[9];
	auto ColorRow = [&](CButtonContainer &Id, const char *pKey, const char *pTitle, unsigned int &Value, unsigned int Default) {
		qm_settings_row::SettingsColorRow(this, Flow, &Id, pKey, Metrics, pTitle, &Value, color_cast<ColorRGBA>(ColorHSLA(Default)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
	};
	RenderToggle(&g_Config.m_QmEntityCustomColors, "entity-custom-colors", Localize("Custom colors"), &g_Config.m_QmEntityCustomColors);
	// 自定义颜色行紧跟父开关，不能落到地图边缘/墙体透明度等无关行之后。
	{
		const auto Reveal = SettingsDependentRows::Reveal("color", this, Flow, g_Config.m_QmEntityCustomColors != 0);
		if(Reveal)
		{
			ColorRow(s_aEntityColorIds[0], "entity-death-color", Localize("Kill"), g_Config.m_QmEntityDeathColor, CConfig::ms_QmEntityDeathColor);
			ColorRow(s_aEntityColorIds[1], "entity-freeze-color", Localize("Freeze"), g_Config.m_QmEntityFreezeColor, CConfig::ms_QmEntityFreezeColor);
			ColorRow(s_aEntityColorIds[2], "entity-unfreeze-color", Localize("Unfreeze"), g_Config.m_QmEntityUnfreezeColor, CConfig::ms_QmEntityUnfreezeColor);
			ColorRow(s_aEntityColorIds[3], "entity-deep-freeze-color", Localize("Deep freeze"), g_Config.m_QmEntityDeepFreezeColor, CConfig::ms_QmEntityDeepFreezeColor);
			ColorRow(s_aEntityColorIds[4], "entity-deep-unfreeze-color", Localize("Deep unfreeze"), g_Config.m_QmEntityDeepUnfreezeColor, CConfig::ms_QmEntityDeepUnfreezeColor);
			ColorRow(s_aEntityColorIds[5], "entity-start-color", Localize("Start"), g_Config.m_QmEntityStartColor, CConfig::ms_QmEntityStartColor);
			ColorRow(s_aEntityColorIds[6], "entity-finish-color", Localize("Finish"), g_Config.m_QmEntityFinishColor, CConfig::ms_QmEntityFinishColor);
			ColorRow(s_aEntityColorIds[7], "entity-tele-color", Localize("Teleporter entrance"), g_Config.m_QmEntityTeleColor, CConfig::ms_QmEntityTeleColor);
			ColorRow(s_aEntityColorIds[8], "entity-tele-exit-color", Localize("Teleporter exit"), g_Config.m_QmEntityTeleExitColor, CConfig::ms_QmEntityTeleExitColor);
			ColorRow(s_QmEntityWallColorSolidId, "entity-wall-color-solid", Localize("Hookable wall fill color"), g_Config.m_QmEntityWallColorSolid, CConfig::ms_QmEntityWallColorSolid);
			ColorRow(s_QmEntityWallColorNoHookId, "entity-wall-color-nohook", Localize("Unhookable wall fill color"), g_Config.m_QmEntityWallColorNoHook, CConfig::ms_QmEntityWallColorNoHook);
		}
	}
	RenderToggle(&g_Config.m_QmEntitySurfaceOutline, "entity-surface-outline", Localize("Show outlines"), &g_Config.m_QmEntitySurfaceOutline);
	// 描边参数紧跟父开关，不能落到自定义颜色块及后续无关行之后。
	{
		const auto Reveal = SettingsDependentRows::Reveal("outline", this, Flow, g_Config.m_QmEntitySurfaceOutline != 0);
		if(Reveal)
		{
			static int s_OutlineWidthInputId;
			RenderSlider(&s_OutlineWidthInputId, &g_Config.m_QmEntitySurfaceOutlineWidth, "m_QmEntitySurfaceOutlineWidth", Localize("Width"), 1, 16, "");
			RenderToggle(&g_Config.m_QmEntityCustomOutlineColors, "entity-outline-colors", Localize("Custom outline colors"), &g_Config.m_QmEntityCustomOutlineColors);
			const auto ColorReveal = SettingsDependentRows::Reveal("outline-color", this, Flow, g_Config.m_QmEntityCustomOutlineColors != 0);
			if(ColorReveal)
			{
				RenderToggle(&g_Config.m_QmEntityUnifiedOutlineColor, "entity-unified-outline-color", Localize("Use one outline color"), &g_Config.m_QmEntityUnifiedOutlineColor);
				CSettingsExclusiveReveal Fallback;
				auto &PaletteGroup = QmSettingsExclusiveGroup("outline-palette", Fallback);
				PaletteGroup.Update(g_Config.m_QmEntityUnifiedOutlineColor ? 0 : 1, 2, GameClient()->UiRuntimeV2()->FrameDt(), g_Config.m_QmUiMotionLevel);
				if(const CSettingsExclusiveBranchScope Branch(Ui(), Flow, PaletteGroup, 0); Branch.Visible())
				{
					static CButtonContainer s_UnifiedOutlineColorId;
					ColorRow(s_UnifiedOutlineColorId, "entity-unified-outline-color-value", Localize("Common outline color"), g_Config.m_QmEntityOutlineColor, CConfig::ms_QmEntityOutlineColor);
				}
				if(const CSettingsExclusiveBranchScope Branch(Ui(), Flow, PaletteGroup, 1); Branch.Visible())
				{
					static CButtonContainer s_aOutlineColorIds[8];
					ColorRow(s_aOutlineColorIds[0], "entity-outline-solid-color", Localize("Hookable tiles"), g_Config.m_QmOutlineColorSolid, CConfig::ms_QmOutlineColorSolid);
					ColorRow(s_aOutlineColorIds[1], "entity-outline-nohook-color", Localize("Unhookable tiles"), g_Config.m_QmOutlineColorNoHook, CConfig::ms_QmOutlineColorNoHook);
					ColorRow(s_aOutlineColorIds[2], "entity-outline-freeze-color", Localize("Freeze"), g_Config.m_QmOutlineColorFreeze, CConfig::ms_QmOutlineColorFreeze);
					ColorRow(s_aOutlineColorIds[3], "entity-outline-deep-freeze-color", Localize("Deep freeze"), g_Config.m_QmOutlineColorDeepFreeze, CConfig::ms_QmOutlineColorDeepFreeze);
					ColorRow(s_aOutlineColorIds[4], "entity-outline-unfreeze-color", Localize("Unfreeze"), g_Config.m_QmOutlineColorUnfreeze, CConfig::ms_QmOutlineColorUnfreeze);
					ColorRow(s_aOutlineColorIds[5], "entity-outline-deep-unfreeze-color", Localize("Deep unfreeze"), g_Config.m_QmOutlineColorDeepUnfreeze, CConfig::ms_QmOutlineColorDeepUnfreeze);
					ColorRow(s_aOutlineColorIds[6], "entity-outline-death-color", Localize("Kill"), g_Config.m_QmOutlineColorKill, CConfig::ms_QmOutlineColorKill);
					ColorRow(s_aOutlineColorIds[7], "entity-outline-tele-color", Localize("Tele"), g_Config.m_QmOutlineColorTele, CConfig::ms_QmOutlineColorTele);
				}
				Flow.SpaceExact(PaletteGroup.SlotPadding());
			}
		}
	}
	RenderToggle(&g_Config.m_QmEntityRoundedCorners, "entity-rounded-corners", Localize("Rounded outer corners"), &g_Config.m_QmEntityRoundedCorners);
	{
		static CUi::SDropDownState s_aEntityEffectDropDowns[QM_ENTITY_EFFECT_TARGET_COUNT];
		static CScrollRegion s_aEntityEffectScrollRegions[QM_ENTITY_EFFECT_TARGET_COUNT];
		static int *apEffects[QM_ENTITY_EFFECT_TARGET_COUNT] = {
			&g_Config.m_QmEntityEffectWallSolid,
			&g_Config.m_QmEntityEffectWallNoHook,
			&g_Config.m_QmEntityEffectDeath,
			&g_Config.m_QmEntityEffectFreeze,
			&g_Config.m_QmEntityEffectDeepFreeze,
			&g_Config.m_QmEntityEffectUnfreeze,
			&g_Config.m_QmEntityEffectDeepUnfreeze,
			&g_Config.m_QmEntityEffectStart,
			&g_Config.m_QmEntityEffectFinish,
			&g_Config.m_QmEntityEffectTeleIn,
			&g_Config.m_QmEntityEffectTeleOut,
		};
		const char *apEffectLabels[] = {
			Localize("Hookable tiles"),
			Localize("Unhookable tiles"),
			Localize("Kill"),
			Localize("Freeze"),
			Localize("Deep freeze"),
			Localize("Unfreeze"),
			Localize("Deep unfreeze"),
			Localize("Start"),
			Localize("Finish"),
			Localize("Teleporter entrance"),
			Localize("Teleporter exit"),
		};
		const char *apEffectNames[] = {Localize("Off"), Localize("Entity edge glow"), Localize("Pulse")};
		for(size_t Index = 0; Index < std::size(apEffects); ++Index)
		{
			auto &DropDown = s_aEntityEffectDropDowns[Index];
			DropDown.m_SelectionPopupContext.m_pScrollRegion = &s_aEntityEffectScrollRegions[Index];
			char aKey[48];
			str_format(aKey, sizeof(aKey), "entity-border-effect-%zu", Index);
			qm_settings_row::SSettingsControlRowOptions RowOptions;
			RowOptions.m_Height = LineHeight;
			RowOptions.m_pLabel = apEffectLabels[Index];
			RowOptions.m_LabelFontSize = BodySize;
			RowOptions.m_UseMenuLabel = false;
			qm_settings_row::SettingsControlRow(this, Flow, aKey, Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
				const int Current = std::clamp(*apEffects[Index], 0, (int)std::size(apEffectNames) - 1);
				CUIRect ControlRect = Declared.m_ControlRect;
				const int Selected = DoSettingsDropDown(&ControlRect, Current, apEffectNames, (int)std::size(apEffectNames), DropDown, {}, apEffects[Index], nullptr, &Declared.m_Row);
				if(CanCommit && Selected != Current)
					*apEffects[Index] = Selected;
			});
		}
	}
	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_pLabel = Localize("Map edge handling");
		RowOptions.m_LabelFontSize = BodySize;
		RowOptions.m_UseMenuLabel = false;
		qm_settings_row::SettingsControlRow(this, Flow, "entity-map-edge", Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const char *apMapEdgeNames[] = {
				Localize("Finite border"),
				Localize("Infinite extension"),
			};
			const int MapEdge = std::clamp(g_Config.m_QmEntityMapEdgeExtend, 0, (int)std::size(apMapEdgeNames) - 1);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int NewMapEdge = DoSettingsDropDown(&ControlRect, MapEdge, apMapEdgeNames, (int)std::size(apMapEdgeNames), s_QmEntityMapEdgeDropDownState, {}, &g_Config.m_QmEntityMapEdgeExtend, nullptr, &Declared.m_Row);
			if(CanCommit && NewMapEdge != MapEdge)
				g_Config.m_QmEntityMapEdgeExtend = NewMapEdge;
		});
	}
	RenderSlider(&s_QmEntityWallAlphaInputId, &g_Config.m_QmEntityWallAlpha, "m_QmEntityWallAlpha", Localize("Wall fill opacity"));

	{
		SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_ClTextEntities != 0;
		Spec.m_pFlipValue = &g_Config.m_ClTextEntities;
		Spec.m_pConfigValue = &g_Config.m_ClTextEntities;
		Spec.m_pOverrideValue = &g_Config.m_ClTextEntities;
		Spec.m_pRowId = "text-entities";
		Spec.m_ProcessInput = CanCommit;
		DoSettingsFlowToggleRow(Flow, SETTINGS_APPEARANCE, APPEARANCE_TAB_ENTITY, -1, &g_Config.m_ClTextEntities, "Show text entities", Localize("Show text entities"), LineHeight, Spec);
	}
	if(const auto TextEntitiesSizeRevealScope = SettingsDependentRows::Reveal("text-entities-size", this, Flow, g_Config.m_ClTextEntities))
	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Size");
		RowOptions.m_pTextId = "ddnet-text-entities-size";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "text-entities-size", Metrics, RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&g_Config.m_ClTextEntitiesSize, &Declared.m_Row, &g_Config.m_ClTextEntitiesSize, &Declared.m_LabelRect);
			const int PreviousSize = g_Config.m_ClTextEntitiesSize;
			RenderQmSettingsSliderWithValueInput(&s_ClTextEntitiesSizeInputId, Declared.m_ControlRect, &g_Config.m_ClTextEntitiesSize, 20, 100, "", PrewarmOnly, CUi::SCROLLBAR_OPTION_DELAYUPDATE);
			if(CanCommit && PreviousSize != g_Config.m_ClTextEntitiesSize)
				GameClient()->m_MapImages.SetTextureScale(g_Config.m_ClTextEntitiesSize);
		});
	}
}

void CMenus::RenderQmVisualEntityPreviewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto Metrics = CurrentSettingsContentMetrics();
	static std::array<CButtonContainer, 2> s_aPreviewModeButtons;
	static int s_PreviewMode = 0;
	static CButtonContainer s_BackgroundColorId;
	qm_settings_row::SettingsColorRow(this, Flow, &s_BackgroundColorId, "entity-preview-background-color", Metrics, Localize("Background color"), &g_Config.m_QmEntityPreviewBackgroundColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmEntityPreviewBackgroundColor)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

	CUIRect ModeRow;
	if(Flow.Control("entity-preview-mode", LineHeight, ModeRow))
	{
		const char *apModes[] = {Localize("Tiles"), Localize("Map")};
		s_PreviewMode = DoSegmentedChoice(s_aPreviewModeButtons.data(), apModes, (int)std::size(apModes), s_PreviewMode, ModeRow, ui_token::radius::BASE, nullptr, BodySize);
	}

	CUIRect Preview;
	if(!Flow.Control("entity-layer-preview-samples", LineHeight * 8.0f, Preview) ||
		!Flow.Drawing() || Ui()->DrawingSuppressed())
		return;

	Graphics()->TextureClear();
	const IGraphics::CQuadItem Backdrop(Preview.x, Preview.y, Preview.w, Preview.h);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(ui_token::map_preview::BACKDROP);
	Graphics()->QuadsDrawTL(&Backdrop, 1);
	Graphics()->SetColor(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityPreviewBackgroundColor)));
	Graphics()->QuadsDrawTL(&Backdrop, 1);
	Graphics()->QuadsEnd();

	struct SSample
	{
		const char *m_pLabel;
		CQmEntityOverlayBuildPlan::ECategory m_Category;
		int m_Type;
		int m_SkinTile;
	};
	const SSample aSamples[] = {
		{Localize("Hookable tiles"), CQmEntityOverlayBuildPlan::FREEZE, QM_ENTITY_GRID_WALL_SOLID, TILE_SOLID},
		{Localize("Unhookable tiles"), CQmEntityOverlayBuildPlan::FREEZE, QM_ENTITY_GRID_WALL_NOHOOK, TILE_NOHOOK},
		{Localize("Kill"), CQmEntityOverlayBuildPlan::DEATH, CQmEntityOverlayBuildPlan::DEATH + 1, TILE_DEATH},
		{Localize("Freeze"), CQmEntityOverlayBuildPlan::FREEZE, CQmEntityOverlayBuildPlan::FREEZE + 1, TILE_FREEZE},
		{Localize("Deep freeze"), CQmEntityOverlayBuildPlan::DEEP_FREEZE, CQmEntityOverlayBuildPlan::DEEP_FREEZE + 1, TILE_DFREEZE},
		{Localize("Unfreeze"), CQmEntityOverlayBuildPlan::UNFREEZE, CQmEntityOverlayBuildPlan::UNFREEZE + 1, TILE_UNFREEZE},
		{Localize("Deep unfreeze"), CQmEntityOverlayBuildPlan::DEEP_UNFREEZE, CQmEntityOverlayBuildPlan::DEEP_UNFREEZE + 1, TILE_DUNFREEZE},
		{Localize("Start"), CQmEntityOverlayBuildPlan::START_LINE, CQmEntityOverlayBuildPlan::START_LINE + 1, TILE_START},
		{Localize("Finish"), CQmEntityOverlayBuildPlan::FINISH, CQmEntityOverlayBuildPlan::FINISH + 1, TILE_FINISH},
		{Localize("Teleporter entrance"), CQmEntityOverlayBuildPlan::FREEZE, QM_ENTITY_SURFACE_TELE_ENTRANCE, TILE_TELEIN},
		{Localize("Teleporter exit"), CQmEntityOverlayBuildPlan::FREEZE, TILE_TELEOUT, TILE_TELEOUT},
	};
	const int Columns = s_PreviewMode == 0 ? 4 : 6;
	const int Rows = ((int)std::size(aSamples) + Columns - 1) / Columns;
	const float Gap = ui_token::spacing::SM;
	const float CellWidth = std::max(0.0f, (Preview.w - Gap * (Columns + 1)) / Columns);
	const float LabelHeight = s_PreviewMode == 0 ? std::min(LineHeight, Preview.h * 0.18f) : 0.0f;
	const float CellHeight = std::max(0.0f, (Preview.h - LabelHeight * Rows - Gap * (Rows + 1)) / Rows);
	const float ShapeScale = s_PreviewMode == 0 ? 0.72f : 0.88f;
	const float ShapeSize = std::max(0.0f, std::min(CellWidth * ShapeScale, CellHeight * ShapeScale));
	const bool Custom = g_Config.m_QmEntityCustomColors != 0;
	const bool Enamel = g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL;
	const float OutlineWidth = g_Config.m_QmEntitySurfaceOutline ? ShapeSize * g_Config.m_QmEntitySurfaceOutlineWidth / 32.0f : 0.0f;
	const float Radius = g_Config.m_QmEntityRoundedCorners ? ShapeSize * 6.0f / 32.0f : 0.0f;
	auto CategoryColor = [&](CQmEntityOverlayBuildPlan::ECategory Category) {
		const int Opacity = Category == CQmEntityOverlayBuildPlan::DEATH         ? g_Config.m_QmEntityOverlayDeathAlpha :
				    Category == CQmEntityOverlayBuildPlan::FREEZE        ? g_Config.m_QmEntityOverlayFreezeAlpha :
				    Category == CQmEntityOverlayBuildPlan::UNFREEZE      ? g_Config.m_QmEntityOverlayUnfreezeAlpha :
				    Category == CQmEntityOverlayBuildPlan::DEEP_FREEZE   ? g_Config.m_QmEntityOverlayDeepFreezeAlpha :
				    Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE ? g_Config.m_QmEntityOverlayDeepUnfreezeAlpha :
											   100;
		ColorRGBA Color = QmEntityProceduralFillColor(g_Config.m_QmEntityRenderStyle, Category, 100, Opacity);
		if(Enamel)
		{
			switch(Category)
			{
			case CQmEntityOverlayBuildPlan::DEATH: Color = ColorRGBA(0xE8626B, false).WithAlpha(Color.a); break;
			case CQmEntityOverlayBuildPlan::FREEZE: Color = ColorRGBA(0x12141A, false).WithAlpha(Color.a); break;
			case CQmEntityOverlayBuildPlan::DEEP_FREEZE: Color = ColorRGBA(0x9AA3B2, false).WithAlpha(Color.a); break;
			case CQmEntityOverlayBuildPlan::UNFREEZE: Color = ColorRGBA(0xFFC9D4, false).WithAlpha(Color.a); break;
			case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: Color = ColorRGBA(0xFFF1BF, false).WithAlpha(Color.a); break;
			default: break;
			}
		}
		if(Custom)
		{
			const unsigned Value = Category == CQmEntityOverlayBuildPlan::DEATH         ? g_Config.m_QmEntityDeathColor :
					       Category == CQmEntityOverlayBuildPlan::FREEZE        ? g_Config.m_QmEntityFreezeColor :
					       Category == CQmEntityOverlayBuildPlan::UNFREEZE      ? g_Config.m_QmEntityUnfreezeColor :
					       Category == CQmEntityOverlayBuildPlan::DEEP_FREEZE   ? g_Config.m_QmEntityDeepFreezeColor :
					       Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE ? g_Config.m_QmEntityDeepUnfreezeColor :
					       Category == CQmEntityOverlayBuildPlan::START_LINE    ? g_Config.m_QmEntityStartColor :
												      g_Config.m_QmEntityFinishColor;
			Color = color_cast<ColorRGBA>(ColorHSLA(Value)).WithAlpha(Color.a);
		}
		return Color;
	};
	auto OutlineColor = [&](const SSample &Sample) {
		const bool Wall = Sample.m_Type == QM_ENTITY_GRID_WALL_SOLID || Sample.m_Type == QM_ENTITY_GRID_WALL_NOHOOK;
		const bool SolidWall = Sample.m_Type == QM_ENTITY_GRID_WALL_SOLID;
		const bool OutlineCustom = g_Config.m_QmEntityCustomOutlineColors != 0;
		const float Alpha = Wall && !OutlineCustom ? g_Config.m_QmEntityWallAlpha * 0.0085f :
				    Wall                   ? g_Config.m_QmEntityWallAlpha * g_Config.m_QmOutlineAlpha * g_Config.m_QmOutlineSolidAlpha * 0.0001f :
				    OutlineCustom          ? g_Config.m_QmOutlineAlpha * 0.01f :
							     0.85f;
		if(!OutlineCustom)
		{
			if(Wall)
				return ColorRGBA(Enamel ? (SolidWall ? 0xB7A6A4 : 0xA9B6C7) : (SolidWall ? 0xB9D2E6 : 0xC9B08E), false).WithAlpha(Alpha);
			static constexpr unsigned aSolidOutline[] = {0xE86A6A, 0x8CCFF7, 0xF0A45E, 0xA99CF0, 0xE8C07A};
			static constexpr unsigned aEnamelOutline[] = {0xFFC9D4, 0x383F4C, 0xFFC9D4, 0xB0BACA, 0xFFF1BF};
			const unsigned *pOutline = Enamel ? aEnamelOutline : aSolidOutline;
			const size_t Category = std::clamp<int>(Sample.m_Category, 0, CQmEntityOverlayBuildPlan::DEEP_UNFREEZE);
			return ColorRGBA(pOutline[Category], false).WithAlpha(Alpha);
		}

		unsigned Value = Wall                                                                              ? (SolidWall ? g_Config.m_QmOutlineColorSolid : g_Config.m_QmOutlineColorNoHook) :
				 Sample.m_Type == TILE_TELEOUT || Sample.m_Type == QM_ENTITY_SURFACE_TELE_ENTRANCE ? g_Config.m_QmOutlineColorTele :
				 Sample.m_Category == CQmEntityOverlayBuildPlan::DEATH                             ? g_Config.m_QmOutlineColorKill :
				 Sample.m_Category == CQmEntityOverlayBuildPlan::DEEP_FREEZE                       ? g_Config.m_QmOutlineColorDeepFreeze :
				 Sample.m_Category == CQmEntityOverlayBuildPlan::UNFREEZE                          ? g_Config.m_QmOutlineColorUnfreeze :
				 Sample.m_Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE                     ? g_Config.m_QmOutlineColorDeepUnfreeze :
														     g_Config.m_QmOutlineColorFreeze;
		if(g_Config.m_QmEntityUnifiedOutlineColor)
			Value = g_Config.m_QmEntityOutlineColor;
		return color_cast<ColorRGBA>(ColorHSLA(Value)).WithAlpha(Alpha);
	};
	const std::array<int, QM_ENTITY_EFFECT_TARGET_COUNT> aEffects = {
		g_Config.m_QmEntityEffectWallSolid,
		g_Config.m_QmEntityEffectWallNoHook,
		g_Config.m_QmEntityEffectDeath,
		g_Config.m_QmEntityEffectFreeze,
		g_Config.m_QmEntityEffectDeepFreeze,
		g_Config.m_QmEntityEffectUnfreeze,
		g_Config.m_QmEntityEffectDeepUnfreeze,
		g_Config.m_QmEntityEffectStart,
		g_Config.m_QmEntityEffectFinish,
		g_Config.m_QmEntityEffectTeleIn,
		g_Config.m_QmEntityEffectTeleOut,
	};

	if(s_PreviewMode == 1)
	{
		constexpr int SceneWidth = 12;
		constexpr int SceneHeight = 7;
		std::array<int, SceneWidth * SceneHeight> aScene{};
		auto SetSceneTile = [&](int X, int Y, int Sample) {
			aScene[(size_t)Y * SceneWidth + X] = aSamples[Sample].m_Type;
		};
		for(int X = 1; X < SceneWidth - 1; ++X)
			SetSceneTile(X, 1, X < 8 ? 0 : 1);
		for(int Y = 2; Y < SceneHeight - 1; ++Y)
		{
			SetSceneTile(1, Y, 0);
			SetSceneTile(SceneWidth - 2, Y, 1);
		}
		for(int X = 1; X < 4; ++X)
			SetSceneTile(X, SceneHeight - 2, 0);
		for(int X = 4; X < SceneWidth - 1; ++X)
			SetSceneTile(X, SceneHeight - 2, 1);
		SetSceneTile(2, 2, 2);
		SetSceneTile(3, 2, 2);
		SetSceneTile(2, 3, 2);
		SetSceneTile(3, 3, 2);
		SetSceneTile(4, 2, 3);
		SetSceneTile(5, 2, 4);
		SetSceneTile(6, 2, 5);
		SetSceneTile(7, 2, 6);
		SetSceneTile(8, 2, 7);
		SetSceneTile(9, 2, 8);
		SetSceneTile(5, 3, 9);
		SetSceneTile(6, 3, 10);

		std::array<unsigned, SceneWidth * SceneHeight> aTopology{};
		QmBuildEntitySurfaceTopology(SceneWidth, SceneHeight, aTopology, [&](int X, int Y) { return aScene[(size_t)Y * SceneWidth + X]; }, g_Config.m_QmEntityMapEdgeExtend != 0);
		const float Cell = std::min(Preview.w / (SceneWidth + 2.0f), Preview.h / (SceneHeight + 2.0f));
		const float SceneLeft = Preview.x + (Preview.w - Cell * SceneWidth) * 0.5f;
		const float SceneTop = Preview.y + (Preview.h - Cell * SceneHeight) * 0.5f;
		const float BorderWidth = std::clamp(OutlineWidth * Cell / std::max(ShapeSize, 1.0f), 1.0f, Cell * 0.2f);
		const CUIRect SceneRect{SceneLeft, SceneTop, Cell * SceneWidth, Cell * SceneHeight};
		Ui()->ClipEnable(&SceneRect);
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		auto DrawSceneRect = [&](float X, float Y, float W, float H, ColorRGBA Color) {
			Graphics()->SetColor(Color);
			const IGraphics::CQuadItem Quad(X, Y, W, H);
			Graphics()->QuadsDrawTL(&Quad, 1);
		};
		for(int Y = 0; Y < SceneHeight; ++Y)
		{
			for(int X = 0; X < SceneWidth; ++X)
			{
				const int Type = aScene[(size_t)Y * SceneWidth + X];
				if(Type == 0)
					continue;
				const auto *const SampleIt = std::find_if(std::begin(aSamples), std::end(aSamples), [&](const SSample &Sample) { return Sample.m_Type == Type; });
				if(SampleIt == std::end(aSamples))
					continue;
				const float Left = SceneLeft + X * Cell;
				const float Top = SceneTop + Y * Cell;
				const bool Wall = QmEntityGridIsWallType(Type);
				const bool Tele = Type == QM_ENTITY_SURFACE_TELE_ENTRANCE || Type == TILE_TELEOUT;
				ColorRGBA Fill = Wall ?
							 (Custom ? color_cast<ColorRGBA>(ColorHSLA(Type == QM_ENTITY_GRID_WALL_SOLID ? g_Config.m_QmEntityWallColorSolid : g_Config.m_QmEntityWallColorNoHook)) :
								   ColorRGBA(Type == QM_ENTITY_GRID_WALL_SOLID ? 0x819FBB : 0x83714D, false))
								 .WithAlpha(QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityWallAlpha)) :
							 (Tele ? (Type == TILE_TELEOUT ? ColorRGBA(0xE7B9C2, false) : ColorRGBA(0x66D5F4, false)).WithAlpha(QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityOverlayTeleAlpha)) :
								 CategoryColor(SampleIt->m_Category));
				if(Wall && Enamel && !Custom)
					Fill = ColorRGBA(Type == QM_ENTITY_GRID_WALL_SOLID ? 0x8E7B7A : 0x7F8C9E, false).WithAlpha(QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityWallAlpha));
				if(Tele)
				{
					const bool Exit = Type == TILE_TELEOUT;
					const ColorRGBA Accent = ColorRGBA(Exit ? 0xE7B9C2 : 0x66D5F4, false).WithAlpha(QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityOverlayTeleAlpha));
					const unsigned FillColor = Exit ? g_Config.m_QmEntityTeleExitColor : g_Config.m_QmEntityTeleColor;
					const unsigned BorderColor = g_Config.m_QmEntityUnifiedOutlineColor ? g_Config.m_QmEntityOutlineColor : g_Config.m_QmOutlineColorTele;
					Fill = QmEntityTelePaint(Accent, Exit, Custom, FillColor, g_Config.m_QmEntityCustomOutlineColors, BorderColor, g_Config.m_QmOutlineAlpha / 100.0f).m_Fill;
				}
				const int Effect = QmEntityEffectForType(Type, aEffects);
				if(Effect == QM_ENTITY_EFFECT_PULSE)
				{
					const float Brightness = QmEntityPulseBrightness(Client()->LocalTime());
					Fill.r = std::clamp(Fill.r * Brightness, 0.0f, 1.0f);
					Fill.g = std::clamp(Fill.g * Brightness, 0.0f, 1.0f);
					Fill.b = std::clamp(Fill.b * Brightness, 0.0f, 1.0f);
				}
				DrawSceneRect(Left, Top, Cell, Cell, Fill);
				if(!Wall && !Tele && (SampleIt->m_Category == CQmEntityOverlayBuildPlan::START_LINE || SampleIt->m_Category == CQmEntityOverlayBuildPlan::FINISH))
				{
					const bool Start = SampleIt->m_Category == CQmEntityOverlayBuildPlan::START_LINE;
					const ColorRGBA Base = Enamel ? QmEntityEnamelMosaicBase(Start, Custom, Fill) : Fill;
					for(int MosaicY = 0; MosaicY < 2; ++MosaicY)
					{
						for(int MosaicX = 0; MosaicX < 2; ++MosaicX)
							DrawSceneRect(Left + MosaicX * Cell * 0.5f, Top + MosaicY * Cell * 0.5f, Cell * 0.5f, Cell * 0.5f,
								QmEntityMosaicCellColor(g_Config.m_QmEntityRenderStyle, Start, Base, MosaicY, MosaicX));
					}
				}
				if(!g_Config.m_QmEntitySurfaceOutline)
					continue;
				ColorRGBA Border = OutlineColor(*SampleIt);
				if(Effect == QM_ENTITY_EFFECT_PULSE)
				{
					const float Brightness = QmEntityPulseBrightness(Client()->LocalTime());
					Border.r = std::clamp(Border.r * Brightness, 0.0f, 1.0f);
					Border.g = std::clamp(Border.g * Brightness, 0.0f, 1.0f);
					Border.b = std::clamp(Border.b * Brightness, 0.0f, 1.0f);
				}
				if(Effect == QM_ENTITY_EFFECT_GLOW)
					Border = Border.WithAlpha(std::min(1.0f, Border.a * 1.5f));
				const unsigned Neighbors = SQmEntityCellTopology{aTopology[(size_t)Y * SceneWidth + X]}.Neighbors();
				if((Neighbors & QM_ENTITY_NEIGHBOR_TOP) == 0)
					DrawSceneRect(Left, Top, Cell, BorderWidth, Border);
				if((Neighbors & QM_ENTITY_NEIGHBOR_RIGHT) == 0)
					DrawSceneRect(Left + Cell - BorderWidth, Top, BorderWidth, Cell, Border);
				if((Neighbors & QM_ENTITY_NEIGHBOR_BOTTOM) == 0)
					DrawSceneRect(Left, Top + Cell - BorderWidth, Cell, BorderWidth, Border);
				if((Neighbors & QM_ENTITY_NEIGHBOR_LEFT) == 0)
					DrawSceneRect(Left, Top, BorderWidth, Cell, Border);
			}
		}
		Graphics()->QuadsEnd();
		Ui()->ClipDisable();
		return;
	}

	for(size_t Index = 0; Index < std::size(aSamples); ++Index)
	{
		const int Column = Index % Columns;
		const int Row = Index / Columns;
		const float Left = Preview.x + Gap + Column * (CellWidth + Gap);
		const float Top = Preview.y + Gap + Row * (CellHeight + LabelHeight + Gap);
		if(LabelHeight > 0.0f)
		{
			CUIRect Label{Left, Top, CellWidth, LabelHeight};
			Ui()->DoLabel(&Label, aSamples[Index].m_pLabel, BodySize * 0.82f, TEXTALIGN_MC);
		}
		const CUIRect Shape{Left + (CellWidth - ShapeSize) * 0.5f, Top + LabelHeight + (CellHeight - ShapeSize) * 0.5f, ShapeSize, ShapeSize};
		if(!QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
		{
			IGraphics::CTextureHandle TileTexture;
			const auto Source = GameClient()->m_MapImages.GetHookPreviewTileSource(aSamples[Index].m_SkinTile, TileTexture);
			if(Source == CMapImages::EHookPreviewTileSource::FULL_ENTITIES_LOADED)
			{
				const auto Entities = GameClient()->m_MapImages.GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
				const float Fade = qm_motion::ResolveTextureAppearFade(Entities, Ui()->MeasurementOnly());
				if(Fade > 0.001f)
				{
					Graphics()->TextureClear();
					Graphics()->TextureSet(Entities);
					Graphics()->SetColor(ui_token::color::NEUTRAL_WHITE.WithMultipliedAlpha(Fade));
					RenderMap()->RenderTile(Shape.x, Shape.y, aSamples[Index].m_SkinTile, ShapeSize, ui_token::color::NEUTRAL_WHITE.WithMultipliedAlpha(Fade));
				}
			}
			else if(Source == CMapImages::EHookPreviewTileSource::SMALL_TEXTURE)
			{
				const float Fade = qm_motion::ResolveTextureAppearFade(TileTexture, Ui()->MeasurementOnly());
				if(Fade > 0.001f)
				{
					Graphics()->TextureClear();
					Graphics()->TextureSet(TileTexture);
					Graphics()->SetColor(ui_token::color::NEUTRAL_WHITE.WithMultipliedAlpha(Fade));
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
					const IGraphics::CQuadItem Tile(Shape.x, Shape.y, ShapeSize, ShapeSize);
					Graphics()->QuadsDrawTL(&Tile, 1);
					Graphics()->QuadsEnd();
				}
			}
			continue;
		}
		ColorRGBA Fill;
		ColorRGBA BorderColor(0.0f, 0.0f, 0.0f, 0.0f);
		if(aSamples[Index].m_Type == QM_ENTITY_GRID_WALL_SOLID || aSamples[Index].m_Type == QM_ENTITY_GRID_WALL_NOHOOK)
		{
			const bool Solid = aSamples[Index].m_Type == QM_ENTITY_GRID_WALL_SOLID;
			const float Alpha = QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityWallAlpha);
			Fill = Custom ? color_cast<ColorRGBA>(ColorHSLA(Solid ? g_Config.m_QmEntityWallColorSolid : g_Config.m_QmEntityWallColorNoHook)) :
					ColorRGBA(Enamel ? (Solid ? 0x8E7B7A : 0x7F8C9E) : (Solid ? 0x819FBB : 0x83714D), false);
			Fill.a = Alpha;
		}
		else if(aSamples[Index].m_Type == QM_ENTITY_SURFACE_TELE_ENTRANCE || aSamples[Index].m_Type == TILE_TELEOUT)
		{
			const bool Exit = aSamples[Index].m_Type == TILE_TELEOUT;
			const float Alpha = QmComposeEntityOverlayAlpha(100, g_Config.m_QmEntityOverlayTeleAlpha);
			const ColorRGBA Accent = ColorRGBA(Exit ? 0xE7B9C2 : 0x66D5F4, false).WithAlpha(Alpha);
			const unsigned FillColor = Exit ? g_Config.m_QmEntityTeleExitColor : g_Config.m_QmEntityTeleColor;
			const bool CustomOutline = g_Config.m_QmEntityCustomOutlineColors != 0;
			const unsigned Outline = g_Config.m_QmEntityUnifiedOutlineColor ? g_Config.m_QmEntityOutlineColor : g_Config.m_QmOutlineColorTele;
			const auto [TeleFill, TeleBorder] = QmEntityTelePaint(Accent, Exit, Custom, FillColor, CustomOutline, Outline, g_Config.m_QmOutlineAlpha / 100.0f);
			Fill = TeleFill;
			BorderColor = TeleBorder;
		}
		else
			Fill = CategoryColor(aSamples[Index].m_Category);
		const int Effect = QmEntityEffectForType(aSamples[Index].m_Type, aEffects);

		if(aSamples[Index].m_Category == CQmEntityOverlayBuildPlan::START_LINE || aSamples[Index].m_Category == CQmEntityOverlayBuildPlan::FINISH)
		{
			Graphics()->TextureClear();
			Graphics()->QuadsBegin();
			const int Cells = QmEntityMosaicCells(g_Config.m_QmEntityRenderStyle);
			const float CellSize = ShapeSize / Cells;
			const bool Start = aSamples[Index].m_Category == CQmEntityOverlayBuildPlan::START_LINE;
			const ColorRGBA MosaicBase = Enamel ? QmEntityEnamelMosaicBase(Start, Custom, Fill) : Fill;
			for(int MosaicRow = 0; MosaicRow < Cells; ++MosaicRow)
			{
				for(int MosaicColumn = 0; MosaicColumn < Cells; ++MosaicColumn)
				{
					const ColorRGBA Mosaic = QmEntityMosaicCellColor(g_Config.m_QmEntityRenderStyle, Start, MosaicBase, MosaicRow, MosaicColumn);
					Graphics()->SetColor(Mosaic);
					const IGraphics::CQuadItem Quad(Shape.x + MosaicColumn * CellSize, Shape.y + MosaicRow * CellSize, CellSize, CellSize);
					Graphics()->QuadsDrawTL(&Quad, 1);
				}
			}
			Graphics()->QuadsEnd();
			if(g_Config.m_QmEntitySurfaceOutline)
			{
				BorderColor = OutlineColor(aSamples[Index]);
				if(Effect == QM_ENTITY_EFFECT_PULSE)
				{
					const float Brightness = QmEntityPulseBrightness(Client()->LocalTime());
					BorderColor.r = std::clamp(BorderColor.r * Brightness, 0.0f, 1.0f);
					BorderColor.g = std::clamp(BorderColor.g * Brightness, 0.0f, 1.0f);
					BorderColor.b = std::clamp(BorderColor.b * Brightness, 0.0f, 1.0f);
				}
				DrawRoundedSurface(Ui(), Shape, ui_token::color::COLOR_TRANSPARENT, BorderColor, Radius, OutlineWidth);
			}
		}
		else
		{
			const bool TeleExit = aSamples[Index].m_Type == TILE_TELEOUT;
			const float ShapeRadius = TeleExit ? ShapeSize * 0.5f : Radius;
			const CUIRect FinalShape = TeleExit ? CUIRect{Shape.x + ShapeSize * 0.125f, Shape.y + ShapeSize * 0.125f, ShapeSize * 0.75f, ShapeSize * 0.75f} : Shape;
			if(!(aSamples[Index].m_Type == QM_ENTITY_SURFACE_TELE_ENTRANCE || aSamples[Index].m_Type == TILE_TELEOUT))
				BorderColor = OutlineColor(aSamples[Index]);
			if(!g_Config.m_QmEntitySurfaceOutline)
				BorderColor = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
			if(Effect == QM_ENTITY_EFFECT_PULSE)
			{
				const float Brightness = QmEntityPulseBrightness(Client()->LocalTime());
				BorderColor.r = std::clamp(BorderColor.r * Brightness, 0.0f, 1.0f);
				BorderColor.g = std::clamp(BorderColor.g * Brightness, 0.0f, 1.0f);
				BorderColor.b = std::clamp(BorderColor.b * Brightness, 0.0f, 1.0f);
			}
			if(Effect == QM_ENTITY_EFFECT_GLOW && OutlineWidth > 0.0f)
			{
				const float Spread = ui_token::glow::INPUT_FOCUS_SPREAD_MIN;
				const CUIRect GlowShape{FinalShape.x - Spread, FinalShape.y - Spread, FinalShape.w + 2.0f * Spread, FinalShape.h + 2.0f * Spread};
				const ColorRGBA GlowColor = BorderColor.WithAlpha(BorderColor.a * ui_token::glow::INPUT_FOCUS_OUTER_ALPHA);
				DrawRoundedSurface(Ui(), GlowShape, ui_token::color::COLOR_TRANSPARENT, GlowColor, ShapeRadius + Spread, OutlineWidth + Spread);
			}
			DrawRoundedSurface(Ui(), FinalShape, Fill, BorderColor, ShapeRadius, OutlineWidth);
		}
	}
}

void CMenus::RenderQmVisualEntityOverlayContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	auto RenderSlider = [&](const void *pInputId, int *pValue, const char *pTextId, const char *pTitle) {
		// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_pLabel = pTitle;
		RowOptions.m_LabelFontSize = BodySize;
		RowOptions.m_UseMenuLabel = false;
		qm_settings_row::SettingsControlRow(this, Flow, pTextId, CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Declared.m_Row, pValue, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(pInputId, Declared.m_ControlRect, pValue, 0, 100, "%", PrewarmOnly);
		});
	};

	static int s_QmEntityOverlayDeathAlphaInputId;
	static int s_QmEntityOverlayFreezeAlphaInputId;
	static int s_QmEntityOverlayUnfreezeAlphaInputId;
	static int s_QmEntityOverlayDeepFreezeAlphaInputId;
	static int s_QmEntityOverlayDeepUnfreezeAlphaInputId;
	static int s_QmEntityOverlayTeleAlphaInputId;
	static int s_QmEntityOverlayTeleCheckpointAlphaInputId;
	static int s_QmEntityOverlaySwitchAlphaInputId;
	static int s_ClOverlayEntitiesInputId;
	// 显示实体层和原来的叠层不透明度共用配置，合并后只保留一个控件。
	RenderSlider(&s_ClOverlayEntitiesInputId, &g_Config.m_ClOverlayEntities, "m_ClOverlayEntities", Localize("Overlay entities"));
	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:entity_overlay", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	RenderSlider(&s_QmEntityOverlayDeathAlphaInputId, &g_Config.m_QmEntityOverlayDeathAlpha, "m_QmEntityOverlayDeathAlpha", Localize("Death opacity"));
	RenderSlider(&s_QmEntityOverlayFreezeAlphaInputId, &g_Config.m_QmEntityOverlayFreezeAlpha, "m_QmEntityOverlayFreezeAlpha", Localize("Freeze opacity"));
	static CButtonContainer s_QmEntityOverlayFreezeColorId;
	qm_settings_row::SettingsColorRow(this, Flow, &s_QmEntityOverlayFreezeColorId, "entity-freeze-color", CurrentSettingsContentMetrics(), Localize("Freeze tile color"), &g_Config.m_QmEntityOverlayFreezeColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmEntityOverlayFreezeColor)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
	RenderSlider(&s_QmEntityOverlayUnfreezeAlphaInputId, &g_Config.m_QmEntityOverlayUnfreezeAlpha, "m_QmEntityOverlayUnfreezeAlpha", Localize("Unfreeze opacity"));
	RenderSlider(&s_QmEntityOverlayDeepFreezeAlphaInputId, &g_Config.m_QmEntityOverlayDeepFreezeAlpha, "m_QmEntityOverlayDeepFreezeAlpha", Localize("Deep freeze opacity"));
	RenderSlider(&s_QmEntityOverlayDeepUnfreezeAlphaInputId, &g_Config.m_QmEntityOverlayDeepUnfreezeAlpha, "m_QmEntityOverlayDeepUnfreezeAlpha", Localize("Deep unfreeze opacity"));
	RenderSlider(&s_QmEntityOverlayTeleAlphaInputId, &g_Config.m_QmEntityOverlayTeleAlpha, "m_QmEntityOverlayTeleAlpha", Localize("Teleport opacity"));
	RenderSlider(&s_QmEntityOverlayTeleCheckpointAlphaInputId, &g_Config.m_QmEntityOverlayTeleCheckpointAlpha, "m_QmEntityOverlayTeleCheckpointAlpha", Localize("CP opacity"));
	RenderSlider(&s_QmEntityOverlaySwitchAlphaInputId, &g_Config.m_QmEntityOverlaySwitchAlpha, "m_QmEntityOverlaySwitchAlpha", Localize("Switch opacity"));
}

void CMenus::RenderQmVisualCollisionHitboxContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);

	const bool Fng = GameClient()->IsFngServer();
	if(Fng)
	{
		char aLabel[128];
		str_format(aLabel, sizeof(aLabel), "%s / %s", Localize("Players"), Localize("Weapons"));
		RenderFngDisabledRow(Flow, "qm-hitbox-players-weapons", aLabel, LineHeight, ui_token::settings::RowGap(LineSpacing));
	}
	int HitboxModeEnabled = g_Config.m_QmHitboxMode || g_Config.m_QmShowCollisionHitbox;
	{
		CUIRect Row;
		// 行距由行自己声明，行后不再补 Space。
		if(Flow.Control("qm-hitbox-enabled", LineHeight, Row))
		{
			SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = HitboxModeEnabled != 0;
			Spec.m_pConfigValue = &g_Config.m_QmHitboxMode;
			Spec.m_pOverrideValue = &g_Config.m_QmHitboxMode;
			Spec.m_ProcessInput = !PrewarmOnly;
			if(DoSettingsFlowToggleRect(Row, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmHitboxMode, "Enable collision hitboxes", Localize("Enable collision hitboxes"), Spec))
			{
				HitboxModeEnabled ^= 1;
				g_Config.m_QmHitboxMode = HitboxModeEnabled;
				g_Config.m_QmShowCollisionHitbox = 0;
			}
		}
	}
	const auto HitboxRows = SettingsDependentRows::Reveal("hitbox", this, Flow, HitboxModeEnabled);
	if(!HitboxRows)
		return;

	if(Fng)
	{
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmHitboxShowMap, "Freeze and death borders", Localize("Freeze and death borders")},
				{&g_Config.m_QmHitboxShowPickups, "Shield pickup range", Localize("Shield pickup range")},
			},
			CurrentSettingsContentMetrics(), !PrewarmOnly);
	}
	else
	{
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmHitboxShowMap, "Freeze and death borders", Localize("Freeze and death borders")},
				{&g_Config.m_QmHitboxShowFreezeProjectiles, "Freeze projectiles and lasers", Localize("Freeze projectiles and lasers")},
				{&g_Config.m_QmHitboxShowTeeCollision, "Tee collision circle", Localize("Tee collision circle")},
				{&g_Config.m_QmHitboxShowTeeFreeze, "Freeze and death check points", Localize("Freeze and death check points")},
				{&g_Config.m_QmHitboxShowPickups, "Shield pickup range", Localize("Shield pickup range")},
				{&g_Config.m_QmHitboxShowHammer, "Hammer and hook range", Localize("Hammer and hook range")},
				{&g_Config.m_QmHitboxShowProjectiles, "Projectiles, explosions and regular lasers", Localize("Projectiles, explosions and regular lasers")},
			},
			CurrentSettingsContentMetrics(), !PrewarmOnly);
	}

	if(!Fng)
	{
		static std::vector<const char *> s_HitboxScopeDropDownNames;
		static CUi::SDropDownState s_HitboxScopeDropDownState;
		static CScrollRegion s_HitboxScopeDropDownScrollRegion;
		s_HitboxScopeDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_HitboxScopeDropDownScrollRegion;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Show hitboxes for");
		RowOptions.m_pTextId = "Show hitboxes for";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-hitbox-scope", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			s_HitboxScopeDropDownNames = {Localize("Self only"), Localize("Self and dummy"), Localize("All players", "Collision hitbox")};
			const int HitboxScope = std::clamp(g_Config.m_QmHitboxPlayerScope, 0, 2);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int HitboxScopeNew = DoSettingsDropDown(&ControlRect, HitboxScope, s_HitboxScopeDropDownNames.data(), s_HitboxScopeDropDownNames.size(), s_HitboxScopeDropDownState, {}, &g_Config.m_QmHitboxPlayerScope, nullptr, &Declared.m_Row);
			if(g_Config.m_QmHitboxPlayerScope != HitboxScopeNew)
				g_Config.m_QmHitboxPlayerScope = HitboxScopeNew;
		});
	}

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:collision_hitbox", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	static CButtonContainer s_FreezeColorId;
	qm_settings_row::SettingsColorRow(this, Flow, &s_FreezeColorId, "s_FreezeColorId", CurrentSettingsContentMetrics(), Localize("Freeze hitbox color"), &g_Config.m_QmHitboxColorFreeze, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmHitboxColorFreeze)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
	static CButtonContainer s_TeeColorId;
	if(!Fng)
		qm_settings_row::SettingsColorRow(this, Flow, &s_TeeColorId, "s_TeeColorId", CurrentSettingsContentMetrics(), Localize("Tee collision color"), &g_Config.m_QmHitboxColorTee, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmHitboxColorTee)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
	static CButtonContainer s_WeaponColorId;
	if(!Fng)
		qm_settings_row::SettingsColorRow(this, Flow, &s_WeaponColorId, "s_WeaponColorId", CurrentSettingsContentMetrics(), Localize("Weapon range color"), &g_Config.m_QmHitboxColorWeapon, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmHitboxColorWeapon)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Hitbox line opacity");
		RowOptions.m_pTextId = "Hitbox line opacity";
		RowOptions.m_LabelFontSize = BodySize;
		static int s_QmHitboxAlphaInputId;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-hitbox-opacity", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_QmHitboxAlphaInputId, &Declared.m_Row, &g_Config.m_QmHitboxAlpha, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(&s_QmHitboxAlphaInputId, Declared.m_ControlRect, &g_Config.m_QmHitboxAlpha, 0, 100, "%", PrewarmOnly);
		});
	}
}

void CMenus::RenderQmVisualWeaponAnimationContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, float ContentGap, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmWeaponSwitchAnim, "Weapon switch animation", Localize("Weapon switch animation"), &g_Config.m_QmWeaponSwitchAnim, LineHeight, SLabelProperties{}, true, BodySize);
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmWeaponReloadAnim, "Play a flip animation while reloading weapons", Localize("Play a flip animation while reloading weapons"), &g_Config.m_QmWeaponReloadAnim, LineHeight, SLabelProperties{}, true, BodySize);

	// 动画参数从属块紧跟两个父开关；不再提前 return，锤子模式独立于动画开关，始终渲染在最后。
	if(const auto WeaponAnimationRows = SettingsDependentRows::Reveal("weapon-animation", this, Flow, g_Config.m_QmWeaponSwitchAnim || g_Config.m_QmWeaponReloadAnim))
	{
		float SectionReveal = 0.0f;
		if(qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:weapon_animation", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		{
			const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

			auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int Min, int Max, const char *pSuffix = "") {
				qm_settings_row::SSettingsControlRowOptions RowOptions;
				RowOptions.m_Height = LineHeight;
				RowOptions.m_Page = SETTINGS_QMCLIENT;
				RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
				RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
				RowOptions.m_pLabel = Localize(pText);
				RowOptions.m_LabelFontSize = BodySize;
				qm_settings_row::SettingsControlRow(this, Flow, pTextId, CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
					GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Declared.m_Row, pValue, &Declared.m_LabelRect);
					RenderQmSettingsSliderWithValueInput(pInputId, Declared.m_ControlRect, pValue, Min, Max, pSuffix, PrewarmOnly);
				});
			};

			if(const auto WeaponReloadRows = SettingsDependentRows::Reveal("weapon-reload", this, Flow, g_Config.m_QmWeaponReloadAnim))
			{
				static int s_QmWeaponReloadAnimProbabilityInputId;
				RenderValue("qmclient-weapon-reload-animation-probability", "Weapon reload animation probability", &s_QmWeaponReloadAnimProbabilityInputId, &g_Config.m_QmWeaponReloadAnimProbability, 0, 100, "%");
			}

			if(const auto WeaponSwitchRows = SettingsDependentRows::Reveal("weapon-switch", this, Flow, g_Config.m_QmWeaponSwitchAnim))
			{
				{
					static std::vector<const char *> s_WeaponSwitchAnimScopeDropDownNames;
					static CUi::SDropDownState s_WeaponSwitchAnimScopeDropDownState;
					static CScrollRegion s_WeaponSwitchAnimScopeDropDownScrollRegion;
					s_WeaponSwitchAnimScopeDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_WeaponSwitchAnimScopeDropDownScrollRegion;
					qm_settings_row::SSettingsControlRowOptions RowOptions;
					RowOptions.m_Height = LineHeight;
					RowOptions.m_Page = SETTINGS_QMCLIENT;
					RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
					RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
					RowOptions.m_pLabel = Localize("Animation range");
					RowOptions.m_pTextId = "qmclient-weapon-switch-animation-range";
					RowOptions.m_LabelFontSize = BodySize;
					qm_settings_row::SettingsControlRow(this, Flow, "qm-weapon-scope", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
						s_WeaponSwitchAnimScopeDropDownNames = {Localize("Self only"), Localize("Local"), Localize("All players")};
						const int Scope = std::clamp(g_Config.m_QmWeaponSwitchAnimScope, 0, 2);
						CUIRect ControlRect = Declared.m_ControlRect;
						const int NewScope = DoSettingsDropDown(&ControlRect, Scope, s_WeaponSwitchAnimScopeDropDownNames.data(), s_WeaponSwitchAnimScopeDropDownNames.size(), s_WeaponSwitchAnimScopeDropDownState, {}, &g_Config.m_QmWeaponSwitchAnimScope, nullptr, &Declared.m_Row);
						if(g_Config.m_QmWeaponSwitchAnimScope != NewScope)
							g_Config.m_QmWeaponSwitchAnimScope = NewScope;
					});
				}

				static int s_QmWeaponSwitchAnimDurationInputId;
				static int s_QmWeaponSwitchAnimDistanceInputId;
				static int s_QmWeaponSwitchAnimRotationInputId;
				RenderValue("qmclient-weapon-switch-duration", "Weapon switch duration", &s_QmWeaponSwitchAnimDurationInputId, &g_Config.m_QmWeaponSwitchAnimDurationMs, 50, 2000, "ms");
				RenderValue("qmclient-weapon-switch-distance", "Weapon switch distance", &s_QmWeaponSwitchAnimDistanceInputId, &g_Config.m_QmWeaponSwitchAnimDistance, 0, 100);
				RenderValue("qmclient-weapon-switch-rotation", "Weapon switch rotation", &s_QmWeaponSwitchAnimRotationInputId, &g_Config.m_QmWeaponSwitchAnimRotation, 0, 1440, "deg");

				{
					static std::vector<const char *> s_WeaponSwitchAnimEasingDropDownNames;
					static CUi::SDropDownState s_WeaponSwitchAnimEasingDropDownState;
					static CScrollRegion s_WeaponSwitchAnimEasingDropDownScrollRegion;
					s_WeaponSwitchAnimEasingDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_WeaponSwitchAnimEasingDropDownScrollRegion;
					qm_settings_row::SSettingsControlRowOptions RowOptions;
					RowOptions.m_Height = LineHeight;
					RowOptions.m_Page = SETTINGS_QMCLIENT;
					RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
					RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
					RowOptions.m_pLabel = Localize("Weapon switch easing");
					RowOptions.m_pTextId = "qmclient-weapon-switch-easing";
					RowOptions.m_LabelFontSize = BodySize;
					qm_settings_row::SettingsControlRow(this, Flow, "qm-weapon-easing", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
						s_WeaponSwitchAnimEasingDropDownNames = {Localize("Ease out cubic"), Localize("Elastic back"), Localize("Linear"), Localize("Ease in out quad")};
						const int Easing = std::clamp(g_Config.m_QmWeaponSwitchAnimEasing, 0, 3);
						CUIRect ControlRect = Declared.m_ControlRect;
						const int NewEasing = DoSettingsDropDown(&ControlRect, Easing, s_WeaponSwitchAnimEasingDropDownNames.data(), s_WeaponSwitchAnimEasingDropDownNames.size(), s_WeaponSwitchAnimEasingDropDownState, {}, &g_Config.m_QmWeaponSwitchAnimEasing, nullptr, &Declared.m_Row);
						if(g_Config.m_QmWeaponSwitchAnimEasing != NewEasing)
							g_Config.m_QmWeaponSwitchAnimEasing = NewEasing;
					});
				}
			}
		}
	}
	Flow.Space(ContentGap);

	// 锤子旋转模式：锤子像其他武器一样跟随准星旋转。独立于开关动画选项，
	// 不属于上方任何从属块，始终渲染。
	{
		static std::vector<const char *> s_HammerModeDropDownNames;
		static CUi::SDropDownState s_HammerModeDropDownState;
		static CScrollRegion s_HammerModeDropDownScrollRegion;
		s_HammerModeDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_HammerModeDropDownScrollRegion;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Hammer Mode");
		RowOptions.m_pTextId = "qmclient-hammer-mode";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-weapon-hammer-mode", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			s_HammerModeDropDownNames = {Localize("Normal", "Hammer Mode"), Localize("Rotate with cursor", "Hammer Mode"), Localize("Rotate with cursor like gun", "Hammer Mode")};
			const int HammerMode = std::clamp(g_Config.m_QmHammerRotatesWithCursor, 0, 2);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int NewHammerMode = DoSettingsDropDown(&ControlRect, HammerMode, s_HammerModeDropDownNames.data(), s_HammerModeDropDownNames.size(), s_HammerModeDropDownState, {}, &g_Config.m_QmHammerRotatesWithCursor, nullptr, &Declared.m_Row);
			if(g_Config.m_QmHammerRotatesWithCursor != NewHammerMode)
				g_Config.m_QmHammerRotatesWithCursor = NewHammerMode;
		});
	}
}

void CMenus::RenderQmVisualChatBubbleContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmChatBubble, "qmclient-chat-bubble-enable", Localize("Show chat bubbles above players"), &g_Config.m_QmChatBubble, LineHeight, SLabelProperties{}, true, BodySize);
	const auto ChatBubbleRows = SettingsDependentRows::Reveal("chat-bubble", this, Flow, g_Config.m_QmChatBubble);
	if(!ChatBubbleRows)
		return;

	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	{
		static CUi::SDropDownState s_StyleState;
		static CScrollRegion s_StyleScroll;
		s_StyleState.m_SelectionPopupContext.m_pScrollRegion = &s_StyleScroll;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Style");
		RowOptions.m_pTextId = "qm-chat-bubble-style-label";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-chat-bubble-style", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const char *apStyles[] = {Localize("Comic dialogue"), Localize("Candy gradient"), Localize("Cloud bubble"), Localize("Default")};
			CUIRect ControlRect = Declared.m_ControlRect;
			const int Selected = DoSettingsDropDown(&ControlRect, std::clamp(g_Config.m_QmChatBubbleStyle, 0, qm_chat_bubble::STYLE_COUNT - 1), apStyles, std::size(apStyles), s_StyleState, {}, &g_Config.m_QmChatBubbleStyle, nullptr, &Declared.m_Row);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
				g_Config.m_QmChatBubbleStyle = Selected;
		});
	}

	CUIRect PreviewRow;
	if(Flow.Control("qm-chat-bubble-preview", LineHeight * 5.0f, PreviewRow) && Flow.Drawing() && !Ui()->DrawingSuppressed())
	{
		CUIRect PreviewLabel, Preview;
		PreviewRow.HSplitTop(LineHeight, &PreviewLabel, &Preview);
		Ui()->DoLabel(&PreviewLabel, Localize("Preview"), BodySize, TEXTALIGN_ML);
		const auto Style = qm_chat_bubble::StyleFromConfig(g_Config.m_QmChatBubbleStyle);
		const float FontSize = static_cast<float>(g_Config.m_QmChatBubbleFontSize);
		const char *pText = Localize("Let's play together!");
		const unsigned int PreviousFlags = TextRender()->GetRenderFlags();
		const ColorRGBA PreviousColor = TextRender()->GetTextColor();
		const ColorRGBA PreviousOutline = TextRender()->GetTextOutlineColor();
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		CTextCursor Measure;
		Measure.m_FontSize = FontSize;
		Measure.m_LineWidth = std::max(40.0f, std::min(qm_chat_bubble::MAX_TEXT_WIDTH, Preview.w - 40.0f));
		Measure.m_Flags = 0;
		TextRender()->TextEx(&Measure, pText);
		const vec2 TextSize(Measure.m_LongestLineWidth, Measure.Height());
		const auto Natural = qm_chat_bubble::Layout(vec2(0, 0), TextSize, FontSize, 1.0f, Style);
		const float FullHeight = Natural.m_Size.y * (Style == qm_chat_bubble::EStyle::CLOUD ? 1.25f : 1.0f) + Natural.m_TailHeight + 5.0f;
		const float Scale = std::max(0.0f, std::min({1.0f, (Preview.w - 12.0f) / (Natural.m_Size.x + 8.0f), (Preview.h - 8.0f) / FullHeight}));
		const vec2 Anchor(Preview.x + Preview.w * 0.5f, Preview.y + (Preview.h - FullHeight * Scale) * 0.5f + (FullHeight - 4.0f) * Scale);
		const auto Bubble = qm_chat_bubble::Layout(Anchor, TextSize, FontSize, Scale, Style);
		const auto Colors = qm_chat_bubble::Palette(Style, g_Config.m_QmChatBubbleCustomColors != 0,
			color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmChatBubbleBgColor, true)), color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmChatBubbleTextColor, false)), g_Config.m_QmChatBubbleAlpha / 100.0f);
		if(Scale > 0.0f)
		{
			if(Style == qm_chat_bubble::EStyle::CLOUD)
				GameClient()->m_NamePlates.RenderCloudBubble(Bubble, Colors);
			else
				qm_chat_bubble::Render(Graphics(), Bubble, Colors);
			TextRender()->TextColor(Colors.m_Text);
			TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha((g_Config.m_QmChatBubbleCustomColors || Style == qm_chat_bubble::EStyle::DEFAULT) ? Colors.m_Text.a : 0.0f));
			CTextCursor Cursor;
			Cursor.m_FontSize = FontSize * Scale;
			Cursor.m_LineWidth = Measure.m_LineWidth * Scale;
			Cursor.m_Flags = TEXTFLAG_RENDER;
			Cursor.SetPosition(Bubble.m_TextPosition);
			qm_chat_bubble::RenderText(TextRender(), Cursor, pText, Colors.m_Text,
				TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha((g_Config.m_QmChatBubbleCustomColors || Style == qm_chat_bubble::EStyle::DEFAULT) ? Colors.m_Text.a : 0.0f));
		}
		TextRender()->SetRenderFlags(PreviousFlags);
		TextRender()->TextColor(PreviousColor);
		TextRender()->TextOutlineColor(PreviousOutline);
	}

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:chat_bubble", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int Min, int Max, const char *pSuffix = "") {
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize(pText);
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, pTextId, CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Declared.m_Row, pValue, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(pInputId, Declared.m_ControlRect, pValue, Min, Max, pSuffix, PrewarmOnly);
		});
	};
	static int s_QmChatBubbleDurationInputId;
	static int s_QmChatBubbleAlphaInputId;
	static int s_QmChatBubbleFontSizeInputId;
	RenderValue("qmclient-chat-bubble-duration", "Duration", &s_QmChatBubbleDurationInputId, &g_Config.m_QmChatBubbleDuration, 1, 30, "s");
	RenderValue("qmclient-chat-bubble-opacity", "Bubble opacity", &s_QmChatBubbleAlphaInputId, &g_Config.m_QmChatBubbleAlpha, 0, 100, "%");
	RenderValue("qmclient-chat-bubble-font-size", "Font size", &s_QmChatBubbleFontSizeInputId, &g_Config.m_QmChatBubbleFontSize, 8, 32);

	{
		static std::vector<const char *> s_ChatBubbleAnimDropDownNames;
		static CUi::SDropDownState s_ChatBubbleAnimDropDownState;
		static CScrollRegion s_ChatBubbleAnimDropDownScrollRegion;
		s_ChatBubbleAnimDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_ChatBubbleAnimDropDownScrollRegion;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Animation");
		RowOptions.m_pTextId = "qmclient-chat-bubble-animation";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-bubble-animation", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			if(qm_chat_bubble::StyleFromConfig(g_Config.m_QmChatBubbleStyle) == qm_chat_bubble::EStyle::CLOUD)
			{
				CUIRect ControlRect = Declared.m_ControlRect;
				RenderQmVisualLabel("qm-chat-bubble-cloud-motion", &ControlRect, Localize("Gather and disperse"), BodySize);
			}
			else
			{
				s_ChatBubbleAnimDropDownNames = {Localize("Dissolve"), Localize("Shrink"), Localize("Bounce")};
				CUIRect ControlRect = Declared.m_ControlRect;
				const int Animation = DoSettingsDropDown(&ControlRect, g_Config.m_QmChatBubbleAnimation, s_ChatBubbleAnimDropDownNames.data(), s_ChatBubbleAnimDropDownNames.size(), s_ChatBubbleAnimDropDownState, {}, &g_Config.m_QmChatBubbleAnimation, nullptr, &Declared.m_Row);
				if(g_Config.m_QmChatBubbleAnimation != Animation)
					g_Config.m_QmChatBubbleAnimation = Animation;
			}
		});
	}

	// 下面这一行自己声明行距，这里不再补边界行距。
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmChatBubbleCustomColors, "qm-chat-bubble-custom-colors", Localize("Use custom colors"), &g_Config.m_QmChatBubbleCustomColors, LineHeight, SLabelProperties{}, true, BodySize);
	const auto BubbleColorsRows = SettingsDependentRows::Reveal("bubble-colors", this, Flow, g_Config.m_QmChatBubbleCustomColors);
	if(!BubbleColorsRows)
		return;

	static CButtonContainer s_ChatBubbleBgColorId;
	static CButtonContainer s_ChatBubbleTextColorId;
	// 重置默认值直接取配置项自己的出厂值（CConfig::ms_*），不再手抄一份颜色字面量。
	qm_settings_row::SettingsColorRow(this, Flow, &s_ChatBubbleBgColorId, "s_ChatBubbleBgColorId", CurrentSettingsContentMetrics(), Localize("Background color"), &g_Config.m_QmChatBubbleBgColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmChatBubbleBgColor, true)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, true, true);
	qm_settings_row::SettingsColorRow(this, Flow, &s_ChatBubbleTextColorId, "s_ChatBubbleTextColorId", CurrentSettingsContentMetrics(), Localize("Text color"), &g_Config.m_QmChatBubbleTextColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmChatBubbleTextColor)), LineHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);
}

void CMenus::RenderQmVisualFocusModeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float ColumnGap, float LabelWidth)
{
	CSettingsContentLayoutFlow Flow(Content);
	SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	Metrics.m_LineHeight = LineHeight;
	Metrics.m_LineSpacing = LineSpacing;
	const float SmallSize = Metrics.m_SmallSize;
	static CButtonContainer s_ReaderButtonFocusToggle, s_ClearButtonFocusToggle;
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmFocusMode, "qmclient-focus-mode-enable", Localize("Enable Zen mode"), &g_Config.m_QmFocusMode, LineHeight, SLabelProperties{}, true, BodySize);
	CUIRect Row;
	// 细调项直接作为「启用禅模式」的从属行：总开关关闭时整组收起，不再经过「个性调整」折叠。
	if(const auto FocusModeRows = SettingsDependentRows::Reveal("focus-mode", this, Flow, g_Config.m_QmFocusMode != 0))
	{
		// 分区标题也是普通行：行距由它自己声明，行后不再补 Space。
		// 字色走统一的分区标题令牌，并用作用域恢复，避免覆盖外层文本渲染状态。
		const auto RenderSection = [&](const char *pTextId, const char *pLabel, float SpacingBefore) {
			if(Flow.Control(pTextId, SmallSize, Row, SpacingBefore))
			{
				const CUiScopedTextRenderState TextState(*TextRender());
				TextRender()->TextColor(ui_token::settings::SECTION_HEADING_COLOR);
				RenderQmVisualLabel(pTextId, &Row, Localize(pLabel), SmallSize);
			}
		};
		// 首行紧接总开关行：行距仍由这一行自己声明，helper 不再补行尾 Space。
		RenderSection("qmclient-focus-section-interface", "Interface", LineSpacing);
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmFocusModeHideHud, "qmclient-focus-hide-hud", Localize("Hide HUD")},
				{&g_Config.m_QmFocusModeHideMapProgress, "qmclient-focus-hide-map-progress", Localize("Hide map progress")},
				{&g_Config.m_QmFocusModeHideInfoMessages, "qmclient-focus-hide-info-messages", Localize("Hide kill/finish messages")},
				{&g_Config.m_QmFocusModeHideScoreboard, "qmclient-focus-hide-scoreboard", Localize("Hide scoreboard")},
			},
			Metrics);
		RenderSection("qmclient-focus-section-players", "Players", LineSpacing);
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmFocusModeHideNames, "qmclient-focus-hide-names", Localize("Hide names")},
				{&g_Config.m_QmFocusModeHideNameplates, "qmclient-focus-hide-nameplates", Localize("Hide nameplates")},
				{&g_Config.m_QmFocusModeHideDirectionIndicators, "qmclient-focus-hide-direction-indicators", Localize("Hide direction indicators")},
				{&g_Config.m_QmFocusModeHideGuideLines, "qmclient-focus-hide-guide-lines", Localize("Hide guide lines")},
			},
			Metrics);
		RenderSection("qmclient-focus-section-visuals", "Visuals", LineSpacing);
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmFocusModeHideJumpEffects, "qmclient-focus-hide-jump-effects", Localize("Hide jump effects")},
				{&g_Config.m_QmFocusModeHideKillEffects, "qmclient-focus-hide-kill-effects", Localize("Hide death/respawn effects")},
				{&g_Config.m_QmFocusModeHideExplosionEffects, "qmclient-focus-hide-explosion-effects", Localize("Hide explosion effects")},
				{&g_Config.m_QmFocusModeHideFreezeEffects, "qmclient-focus-hide-freeze-effects", Localize("Hide freeze effects")},
				{&g_Config.m_QmFocusModeHideHammerEffects, "qmclient-focus-hide-hammer-effects", Localize("Hide hammer effects")},
				{&g_Config.m_QmFocusModeHideMuzzleEffects, "qmclient-focus-hide-muzzle-effects", Localize("Hide weapon muzzle flashes")},
			},
			Metrics);
		RenderSection("qmclient-focus-section-audio", "Audio", LineSpacing);
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmFocusModeMuteJumpSounds, "qmclient-focus-mute-jump-sounds", Localize("Mute jump sounds")},
				{&g_Config.m_QmFocusModeMuteDeathSounds, "qmclient-focus-mute-death-sounds", Localize("Mute death/respawn sounds")},
				{&g_Config.m_QmFocusModeMuteHammerSounds, "qmclient-focus-mute-hammer-sounds", Localize("Mute hammer sounds")},
			},
			Metrics);
		RenderSection("qmclient-focus-section-chat", "Chat", LineSpacing);
		DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, Content,
			{
				{&g_Config.m_QmFocusModeHideChat, "qmclient-focus-hide-chat", Localize("Hide player messages")},
				{&g_Config.m_QmFocusModeHideSystemInfoMessages, "qmclient-focus-hide-system-info-messages", Localize("Hide join/version prompts")},
				{&g_Config.m_QmFocusModeHideSystemMessages, "qmclient-focus-hide-system-messages", Localize("Hide server prompt notifications")},
				{&g_Config.m_QmFocusModeHideEcho, "qmclient-focus-hide-echo", Localize("Hide Echo messages")},
			},
			Metrics);
	}
	// 按键行始终可见，方便先绑定再开启禅模式；行距由它自己声明，开启/收起两种状态都和上方保持同一档间隔。
	qm_settings_row::SSettingsControlRowOptions RowOptions;
	RowOptions.m_Height = LineHeight;
	RowOptions.m_Page = SETTINGS_QMCLIENT;
	RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
	RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
	RowOptions.m_pLabel = Localize("Zen mode key");
	RowOptions.m_LabelFontSize = BodySize;
	const auto KeyRow = qm_settings_row::SettingsControlRow(this, Flow, "qmclient-focus-mode-key", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
		const CBindSlot FocusBind = QmLookupCommandBind(GameClient()->m_Binds, "toggle qm_focus_mode 0 1");
		const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&s_ReaderButtonFocusToggle, &s_ClearButtonFocusToggle, &Declared.m_ControlRect, FocusBind, false);
		if(Flow.Input() && !Ui()->RenderOnly() && Result.m_Bind != FocusBind)
			GameClient()->m_Binds.Rebind(FocusBind, Result.m_Bind, "toggle qm_focus_mode 0 1");
	});
	if(!KeyRow)
		return;
}

void CMenus::RenderQmVisualSpectatorModeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmCinematicCamera, "qmclient-spectator-smoothing", Localize("Smooth free spectator camera"), &g_Config.m_QmCinematicCamera, LineHeight, SLabelProperties{}, true, BodySize);
	if(const auto CinematicCameraRevealScope = SettingsDependentRows::Reveal("cinematic-camera", this, Flow, g_Config.m_QmCinematicCamera))
	{
		static int s_SmoothnessInputId;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Cinematic smoothness");
		RowOptions.m_pTextId = "qmclient-cinematic-camera-smoothness";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-spectator-smoothness", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_SmoothnessInputId, &Declared.m_Row, &g_Config.m_QmCinematicCameraSmoothness, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(&s_SmoothnessInputId, Declared.m_ControlRect, &g_Config.m_QmCinematicCameraSmoothness, 0, 100, "%", PrewarmOnly);
		});
	}
}

void CMenus::RenderQmVisualCameraViewContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "", unsigned Flags = 0u) {
		// 行距由行自己声明，行后不再补 Space。
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize(pText);
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, pTextId, CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pId, &Declared.m_Row, pValue, &Declared.m_LabelRect);
			RenderQmSettingsSliderWithValueInput(pId, Declared.m_ControlRect, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly, Flags);
		});
	};
	// 各从属行紧跟各自父开关，不能统一堆到「Instant zoom reverse」后面。
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmCameraDrift, "Enable camera drift", Localize("Enable camera drift"), &g_Config.m_QmCameraDrift, LineHeight, SLabelProperties{}, true, BodySize);
	if(const auto DriftRows = SettingsDependentRows::Reveal("drift", this, Flow, g_Config.m_QmCameraDrift))
	{
		static int s_QmCameraDriftAmountInputId;
		static int s_QmCameraDriftSmoothnessInputId;
		RenderValue("qmclient-camera-drift-intensity", "Drift intensity", &s_QmCameraDriftAmountInputId, &g_Config.m_QmCameraDriftAmount, 0, 200);
		RenderValue("qmclient-camera-drift-smoothness", "Drift smoothness", &s_QmCameraDriftSmoothnessInputId, &g_Config.m_QmCameraDriftSmoothness, 0, 100, "%");
		DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmCameraDriftReverse, "Drift direction", Localize("Drift direction"), &g_Config.m_QmCameraDriftReverse, LineHeight, SLabelProperties{}, true, BodySize);
	}
	const bool Fng = GameClient()->IsFngServer();
	if(Fng)
		RenderFngDisabledRow(Flow, "Enable dynamic FOV", Localize("Enable dynamic FOV"), LineHeight, ui_token::settings::RowGap(LineSpacing));
	else
		DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmDynamicFov, "Enable dynamic FOV", Localize("Enable dynamic FOV"), &g_Config.m_QmDynamicFov, LineHeight, SLabelProperties{}, true, BodySize);
	if(const auto DynamicFovRows = SettingsDependentRows::Reveal("dynamic-fov", this, Flow, !Fng && g_Config.m_QmDynamicFov); !Fng && DynamicFovRows)
	{
		static int s_QmDynamicFovAmountInputId;
		static int s_QmDynamicFovSmoothnessInputId;
		RenderValue("qmclient-camera-dynamic-fov-intensity", "Dynamic FOV intensity", &s_QmDynamicFovAmountInputId, &g_Config.m_QmDynamicFovAmount, 0, 200);
		RenderValue("qmclient-camera-dynamic-fov-smoothness", "Dynamic FOV smoothness", &s_QmDynamicFovSmoothnessInputId, &g_Config.m_QmDynamicFovSmoothness, 0, 100, "%");
	}
	DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, &g_Config.m_QmZoomInstantReverse, "Instant zoom reverse", Localize("Instant zoom reverse"), &g_Config.m_QmZoomInstantReverse, LineHeight, SLabelProperties{}, true, BodySize);
	const char *apAspectPresetNames[] = {Localize("Off"), "5:4", "4:3", "3:2", "16:9", "21:9", Localize("Custom")};
	static CUi::SDropDownState s_AspectPresetDropDownState;
	static CScrollRegion s_AspectPresetDropDownScrollRegion;
	s_AspectPresetDropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_AspectPresetDropDownScrollRegion;
	bool AspectChanged = false;
	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_VISUAL;
		RowOptions.m_pLabel = Localize("Aspect ratio preset");
		RowOptions.m_pTextId = "qmclient-camera-aspect-ratio-preset";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qm-camera-aspect-preset", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const int CurrentPreset = std::clamp(g_Config.m_QmAspectPreset, 0, 6);
			CUIRect ControlRect = Declared.m_ControlRect;
			const int NewPreset = DoSettingsDropDown(&ControlRect, CurrentPreset, apAspectPresetNames, (int)std::size(apAspectPresetNames), s_AspectPresetDropDownState, {}, &g_Config.m_QmAspectPreset, &g_Config.m_QmAspectRatio, &Declared.m_Row);
			AspectChanged = NewPreset != CurrentPreset;
			if(AspectChanged)
			{
				g_Config.m_QmAspectPreset = NewPreset;
				switch(NewPreset)
				{
				case 1: g_Config.m_QmAspectRatio = 125; break;
				case 2: g_Config.m_QmAspectRatio = 133; break;
				case 3: g_Config.m_QmAspectRatio = 150; break;
				case 4: g_Config.m_QmAspectRatio = 178; break;
				case 5: g_Config.m_QmAspectRatio = 233; break;
				case 6:
					if(g_Config.m_QmAspectRatio < 100)
						g_Config.m_QmAspectRatio = 178;
					break;
				default: break;
				}
			}
		});
	}
	if(const auto CustomAspectRows = SettingsDependentRows::Reveal("custom-aspect", this, Flow, g_Config.m_QmAspectPreset == 6))
	{
		static int s_QmAspectRatioInputId;
		const int OldAspectRatio = g_Config.m_QmAspectRatio;
		RenderValue("qmclient-camera-custom-aspect-ratio", "Custom aspect ratio", &s_QmAspectRatioInputId, &g_Config.m_QmAspectRatio, 100, 300);
		AspectChanged |= OldAspectRatio != g_Config.m_QmAspectRatio;
	}
	int EffectiveAspectValue = 0;
	switch(g_Config.m_QmAspectPreset)
	{
	case 1: EffectiveAspectValue = 125; break;
	case 2: EffectiveAspectValue = 133; break;
	case 3: EffectiveAspectValue = 150; break;
	case 4: EffectiveAspectValue = 178; break;
	case 5: EffectiveAspectValue = 233; break;
	case 6: EffectiveAspectValue = std::clamp(g_Config.m_QmAspectRatio, 100, 300); break;
	default: break;
	}
	char aAspectInfo[128];
	if(EffectiveAspectValue > 0)
		str_format(aAspectInfo, sizeof(aAspectInfo), "%s %.2f:1", Localize("Current aspect ratio:"), EffectiveAspectValue / 100.0f);
	else
		str_copy(aAspectInfo, Localize("Current aspect ratio: Show default"), sizeof(aAspectInfo));
	qm_settings_row::TextNoteRow(Flow, *Ui(), *TextRender(), "qm-camera-effective-aspect", aAspectInfo, 0.0f, BodySize);
	if(AspectChanged && !PrewarmOnly && Flow.Input() && !Ui()->RenderOnly())
		GameClient()->m_QmAspect.QueueAspectApply();
}
