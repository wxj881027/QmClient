#include "QmCardCatalog.h"
#include "QmColorGradientEditor.h"

#include <engine/shared/config.h>

#include <game/client/QmUi/QmImeAppearance.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsPreview.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/qm_ime_candidate_popup.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <array>

namespace
{
	struct SImeColorControls
	{
		unsigned *m_pColor;
		unsigned m_DefaultColor;
		char *m_pGradient;
		int m_GradientSize;
		int *m_pType;
		int *m_pAngle;
		int *m_pCenterX;
		int *m_pCenterY;
		int *m_pRange;
		int *m_pReverse;
	};

	class CImePrewarmScope
	{
		CUi *m_pUi;

	public:
		CImePrewarmScope(CUi *pUi, bool Prewarm) : m_pUi(Prewarm && pUi != nullptr && !pUi->RenderOnly() ? pUi : nullptr)
		{
			if(m_pUi != nullptr)
				m_pUi->BeginRenderOnly();
		}
		~CImePrewarmScope()
		{
			if(m_pUi != nullptr)
				m_pUi->EndRenderOnly();
		}
	};
}

void CMenus::RenderQmFunctionImeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const CImePrewarmScope Prewarm(Ui(), PrewarmOnly);
	const bool ReadOnly = Ui()->RenderOnly();
	const auto &Metrics = CurrentSettingsContentMetrics();
	const float RowHeight = std::max(LineHeight, Metrics.m_ButtonHeight);
	// 行距由行自己声明（声明阶段记到上一行末尾），行后不再补 Space：
	// 本卡与渐变色/调色板 helper 共用同一条规则，块与块之间只有一档行距。
	{
		CUIRect ToggleRow;
		if(Flow.Control("Auto manage IME while typing", RowHeight, ToggleRow))
		{
			SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmImeAutoManage != 0;
			Spec.m_pFlipValue = &g_Config.m_QmImeAutoManage;
			Spec.m_pConfigValue = &g_Config.m_QmImeAutoManage;
			Spec.m_pOverrideValue = &g_Config.m_QmImeAutoManage;
			Spec.m_ProcessInput = !ReadOnly;
			DoSettingsFlowToggleRect(ToggleRow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, &g_Config.m_QmImeAutoManage, "Auto manage IME while typing", Localize("Auto manage IME while typing"), Spec);
		}
	}
	{
		CUIRect ToggleRow;
		if(Flow.Control("New IME", RowHeight, ToggleRow))
		{
			SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmNewIme != 0;
			Spec.m_pFlipValue = &g_Config.m_QmNewIme;
			Spec.m_pConfigValue = &g_Config.m_QmNewIme;
			Spec.m_pOverrideValue = &g_Config.m_QmNewIme;
			Spec.m_ProcessInput = !ReadOnly;
			DoSettingsFlowToggleRect(ToggleRow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, &g_Config.m_QmNewIme, "New IME", Localize("New IME"), Spec);
		}
	}
	// IME 外观全部归入「个性调整」折叠区，收起时这些行不声明也不占位。
	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:ime", CurrentSettingsContentMetrics(), &SectionReveal, ReadOnly))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);
	CUIRect Row, Label, Control;
	const auto NextRow = [&](const char *pId) {
		const bool HasRow = Flow.Control(pId, RowHeight, Row);
		if(HasRow)
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		return HasRow;
	};
	const auto DrawLabel = [&](const char *pText) {
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, pText, BodySize, TEXTALIGN_ML, Props);
	};
	const std::array<SImeColorControls, 4> aControls = {{
		{&g_Config.m_QmImeBgColor, DefaultConfig::QmImeBgColor, g_Config.m_QmImeBgGradient, sizeof(g_Config.m_QmImeBgGradient),
			&g_Config.m_QmImeBgGradientType, &g_Config.m_QmImeBgGradientAngle, &g_Config.m_QmImeBgGradientCenterX, &g_Config.m_QmImeBgGradientCenterY, &g_Config.m_QmImeBgGradientRange, &g_Config.m_QmImeBgGradientReverse},
		{&g_Config.m_QmImeTextColor, DefaultConfig::QmImeTextColor, g_Config.m_QmImeTextGradient, sizeof(g_Config.m_QmImeTextGradient),
			&g_Config.m_QmImeTextGradientType, &g_Config.m_QmImeTextGradientAngle, &g_Config.m_QmImeTextGradientCenterX, &g_Config.m_QmImeTextGradientCenterY, &g_Config.m_QmImeTextGradientRange, &g_Config.m_QmImeTextGradientReverse},
		{&g_Config.m_QmImeSelectedTextColor, DefaultConfig::QmImeSelectedTextColor, g_Config.m_QmImeSelectedTextGradient, sizeof(g_Config.m_QmImeSelectedTextGradient),
			&g_Config.m_QmImeSelectedTextGradientType, &g_Config.m_QmImeSelectedTextGradientAngle, &g_Config.m_QmImeSelectedTextGradientCenterX, &g_Config.m_QmImeSelectedTextGradientCenterY, &g_Config.m_QmImeSelectedTextGradientRange, &g_Config.m_QmImeSelectedTextGradientReverse},
		{&g_Config.m_QmImeSelectedColor, DefaultConfig::QmImeSelectedColor, g_Config.m_QmImeSelectedGradient, sizeof(g_Config.m_QmImeSelectedGradient),
			&g_Config.m_QmImeSelectedGradientType, &g_Config.m_QmImeSelectedGradientAngle, &g_Config.m_QmImeSelectedGradientCenterX, &g_Config.m_QmImeSelectedGradientCenterY, &g_Config.m_QmImeSelectedGradientRange, &g_Config.m_QmImeSelectedGradientReverse},
	}};
	if(Flow.Control("ime-appearance-title", RowHeight, Row))
	{
		CUIRect TitleColumn, ResetRect;
		Row.VSplitRight(Row.h, &TitleColumn, &ResetRect);
		Ui()->DoLabel(&TitleColumn, Localize("IME appearance"), BodySize, TEXTALIGN_ML);
		static CButtonContainer s_ResetAll;
		if(Ui()->DoButton_QmIcon(&s_ResetAll, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &ResetRect, BUTTONFLAG_LEFT) && !ReadOnly)
		{
			for(const auto &Entry : aControls)
			{
				*Entry.m_pColor = Entry.m_DefaultColor;
				CMessageGradient::Reset(Entry.m_pGradient, Entry.m_GradientSize);
				*Entry.m_pType = 0;
				*Entry.m_pAngle = 0;
				*Entry.m_pCenterX = *Entry.m_pCenterY = 50;
				*Entry.m_pRange = 100;
				*Entry.m_pReverse = 0;
			}
			g_Config.m_QmImeOpacity = DefaultConfig::QmImeOpacity;
			g_Config.m_QmImeFontSize = DefaultConfig::QmImeFontSize;
			g_Config.m_QmImeBorder = DefaultConfig::QmImeBorder;
			g_Config.m_QmImeBorderColor = DefaultConfig::QmImeBorderColor;
		}
		if(!PrewarmOnly)
			GameClient()->m_Tooltips.DoToolTip(&s_ResetAll, &ResetRect, Localize("Reset IME appearance"));
	}
	CUIRect Preview;
	const bool HasPreview = Flow.Control("ime-preview", RowHeight * 4.0f, Preview);
	if(HasPreview && !PrewarmOnly && Flow.Drawing())
	{
		// 预览底板、裁剪与异常保护由公共预览框统一处理；折叠时预览行变矮，候选栏仍按当前字号绘制。
		ui_widget::RenderSettingsPreviewBox(Ui(), Preview, 0.0f, [&](CUi *, const CUIRect &ContentRect) {
			QmImeRenderStylePreview(GameClient(), ContentRect);
		});
	}

	{
		CUIRect ToggleRow;
		if(Flow.Control("Enable IME border", RowHeight, ToggleRow))
		{
			SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmImeBorder != 0;
			Spec.m_pFlipValue = &g_Config.m_QmImeBorder;
			Spec.m_pConfigValue = &g_Config.m_QmImeBorder;
			Spec.m_pOverrideValue = &g_Config.m_QmImeBorder;
			Spec.m_ProcessInput = !ReadOnly;
			DoSettingsFlowToggleRect(ToggleRow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, &g_Config.m_QmImeBorder, "Enable IME border", Localize("Enable IME border"), Spec);
		}
	}
	if(const auto BorderColorRows = SettingsDependentRows::Reveal("ime-border-color-group", this, Flow, g_Config.m_QmImeBorder != 0))
	{
		CUIRect BorderColorRow;
		if(Flow.Control("ime-border-color", Metrics.m_ButtonHeight, BorderColorRow))
		{
			static CButtonContainer s_BorderColorReset;
			SSettingsContentMetrics BorderColorMetrics = Metrics;
			BorderColorMetrics.m_LineSpacing = 0.0f;
			DoLine_ColorPicker(&s_BorderColorReset, BorderColorMetrics, &BorderColorRow, Localize("Border color"), &g_Config.m_QmImeBorderColor,
				color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmImeBorderColor, true)), false, nullptr, true, false);
		}
	}

	// 目录拥有控件状态，分类页与搜索页打开的是同一组编辑器。
	static int s_Role = 0;
	static CUi::SDropDownState s_RoleDropdown;
	static CScrollRegion s_RoleScroll;
	s_RoleDropdown.m_SelectionPopupContext.m_pScrollRegion = &s_RoleScroll;
	const char *apRoles[] = {Localize("IME background color"), Localize("IME text color"), Localize("IME selected text color"), Localize("IME selection background color")};
	if(NextRow("ime-color-role"))
	{
		DrawLabel(Localize("Edit color"));
		const int NewRole = DoSettingsDropDown(&Control, s_Role, apRoles, std::size(apRoles), s_RoleDropdown);
		if(!ReadOnly)
			s_Role = std::clamp(NewRole, 0, 3);
	}
	const auto &Settings = aControls[s_Role];
	static std::array<CButtonContainer, 4> s_aReset, s_aAdd, s_aRemove;
	static std::array<std::array<unsigned, CMessageGradient::MAX_COLORS>, 4> s_aColors;
	static std::array<int, 4> s_aOpacityIds;
	const bool HasAlpha = s_Role != 0;
	const SQmGradientPaletteBinding Palette{Settings.m_pColor, Settings.m_pGradient, Settings.m_GradientSize, HasAlpha};
	int NumColors = Palette.Load(s_aColors[s_Role].data());
	std::array<unsigned *, CMessageGradient::MAX_COLORS> apColors;
	for(size_t Index = 0; Index < apColors.size(); ++Index)
		apColors[Index] = &s_aColors[s_Role][Index];
	// 颜色名、色标、增删和重置同处一行；单行足以容纳全部控件。
	if(Flow.Control("ime-color-row", Metrics.m_ButtonHeight, Row))
	{
		const float PreferredSide = std::min(Metrics.m_ButtonHeight, Row.h);
		const float DesiredControlsWidth = PreferredSide * (NumColors + 3) + LineSpacing * (NumColors + 3);
		const float LabelReserve = std::clamp(Row.w * 0.35f, 90.0f, 220.0f);
		const float ControlsWidth = std::min(DesiredControlsWidth, std::max(0.0f, Row.w - LabelReserve - LineSpacing));
		CUIRect LabelColumn = Row;
		CUIRect Controls = {};
		if(ControlsWidth > 0.0f)
		{
			Row.VSplitRight(ControlsWidth, &LabelColumn, &Controls);
			LabelColumn.w = std::max(0.0f, LabelColumn.w - LineSpacing);
		}
		SLabelProperties LabelProps;
		LabelProps.m_MaxWidth = LabelColumn.w;
		LabelProps.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&LabelColumn, apRoles[s_Role], BodySize, TEXTALIGN_ML, LabelProps);
		SQmGradientPaletteRowLayout PaletteLayout = ResolveQmGradientPaletteRow(Controls, Metrics.m_ButtonHeight, Metrics.m_LineSpacing, NumColors, true);
		if(Ui()->DoButton_QmIcon(&s_aReset[s_Role], EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &PaletteLayout.m_Reset, BUTTONFLAG_LEFT) && !ReadOnly)
		{
			*Settings.m_pColor = Settings.m_DefaultColor;
			CMessageGradient::Reset(Settings.m_pGradient, Settings.m_GradientSize);
			*Settings.m_pType = 0;
			*Settings.m_pAngle = 0;
			*Settings.m_pCenterX = *Settings.m_pCenterY = 50;
			*Settings.m_pRange = 100;
			*Settings.m_pReverse = 0;
			if(s_Role == 0)
				g_Config.m_QmImeOpacity = DefaultConfig::QmImeOpacity;
			NumColors = Palette.Load(s_aColors[s_Role].data());
			PaletteLayout = ResolveQmGradientPaletteRow(Controls, Metrics.m_ButtonHeight, Metrics.m_LineSpacing, NumColors, true);
		}
		if(!PrewarmOnly)
			GameClient()->m_Tooltips.DoToolTip(&s_aReset[s_Role], &PaletteLayout.m_Reset, Localize("Reset"));
		DoColorGradientPaletteRowInLayout(PaletteLayout, {apColors, NumColors}, &s_aAdd[s_Role], &s_aRemove[s_Role], Metrics, true, !Flow.Input());
		Palette.Store(s_aColors[s_Role].data(), NumColors);
	}

	if(const auto OpacityRows = SettingsDependentRows::Reveal("ime-opacity-group", this, Flow, true))
	{
		if(Flow.Control("ime-opacity", RowHeight, Row))
		{
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			DrawLabel(Localize("Opacity"));
			int Opacity = HasAlpha ? Palette.Opacity() : g_Config.m_QmImeOpacity;
			const int OldOpacity = Opacity;
			RenderQmSettingsSliderWithValueInput(&s_aOpacityIds[s_Role], Control, &Opacity, 0, 100, "%", ReadOnly);
			if(Opacity != OldOpacity && !ReadOnly)
			{
				if(HasAlpha)
					Palette.SetOpacity(Opacity);
				else
					g_Config.m_QmImeOpacity = Opacity;
			}
		}
	}
	static std::array<SQmGradientGeometryState, 4> s_aGeometryStates;
	const SQmGradientGeometryBinding Geometry = {Settings.m_pType, Settings.m_pAngle, Settings.m_pCenterX, Settings.m_pCenterY, Settings.m_pRange, Settings.m_pReverse};
	DoColorGradientGeometry(Content, Geometry, s_aGeometryStates[s_Role], Metrics, LabelWidth);
	if(NextRow("ime-font-size"))
	{
		DrawLabel(Localize("IME font size"));
		RenderQmSettingsSliderWithValueInput(&g_Config.m_QmImeFontSize, Control, &g_Config.m_QmImeFontSize, 75, 200, "%", ReadOnly);
	}
}
