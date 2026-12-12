#include "QmColorGradientEditor.h"

#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/chat_gradient.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <array>

bool CMenus::DoMessageGradientLine(CUIRect *pView, int Tab, const char *pLabelTextId, const char *pLabel, unsigned *pBaseColor, char *pGradient, int GradientSize, ColorRGBA DefaultColor, CButtonContainer *pResetButton, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, unsigned *pColorValues, EQmChatGradientRole Role, float LineHeight, float LineSpacing, float BodySize, float ButtonHeight)
{
	const float ResolvedButtonHeight = ButtonHeight > 0.0f ? ButtonHeight : LineHeight;
	SSettingsContentMetrics Metrics;
	Metrics.m_UiScale = std::clamp(LineHeight / ui_token::settings::ROW_HEIGHT, 0.5f, 1.5f);
	Metrics.m_LineHeight = LineHeight;
	Metrics.m_ButtonHeight = ResolvedButtonHeight;
	Metrics.m_BodySize = BodySize;
	Metrics.m_LineSpacing = LineSpacing;

	CSettingsContentLayoutFlow Flow(*pView);
	CUIRect Row;
	// 标签、色标、重置和增删同处一行：颜色行不是复选框的从属项，不能再为
	// 复选框缩进预留空白，也不该把一个配置拆成上下两行。
	const bool HasRow = Flow.Control(pLabelTextId, ResolvedButtonHeight, Row, ui_token::settings::RowGap(LineSpacing));
	const SQmGradientPaletteBinding Binding{pBaseColor, pGradient, GradientSize, false};
	int NumColors = Binding.Load(pColorValues);
	std::array<unsigned *, CMessageGradient::MAX_COLORS> apColors;
	for(size_t Index = 0; Index < apColors.size(); ++Index)
		apColors[Index] = &pColorValues[Index];

	bool Changed = false;
	if(HasRow)
	{
		const float PreferredSide = std::min(ResolvedButtonHeight, Row.h);
		const float DesiredControlsWidth = PreferredSide * (NumColors + 3) + LineSpacing * (NumColors + 3);
		const float LabelReserve = std::clamp(Row.w * 0.35f, 90.0f, 220.0f);
		const float ControlsWidth = std::min(DesiredControlsWidth, std::max(0.0f, Row.w - LabelReserve - LineSpacing));
		CUIRect Label = Row;
		CUIRect Controls = {};
		if(ControlsWidth > 0.0f)
		{
			Row.VSplitRight(ControlsWidth, &Label, &Controls);
			Label.w = std::max(0.0f, Label.w - LineSpacing);
		}

		if(Label.w > 0.0f)
		{
			SLabelProperties LabelProps;
			LabelProps.m_MaxWidth = Label.w;
			LabelProps.m_EllipsisAtEnd = true;
			DoSettingsMenuLabel(SETTINGS_APPEARANCE, Tab, Tab, pLabelTextId, &Label, pLabel, BodySize, TEXTALIGN_ML, LabelProps);
		}

		SQmGradientPaletteRowLayout RowLayout = ResolveQmGradientPaletteRow(Controls, Metrics.m_ButtonHeight, Metrics.m_LineSpacing, NumColors, true);
		GameClient()->m_Tooltips.DoToolTip(pResetButton, &RowLayout.m_Reset, Localize("Reset"));
		if(Ui()->DoButton_QmIcon(pResetButton, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &RowLayout.m_Reset, BUTTONFLAG_LEFT) && Flow.Input() && !Ui()->RenderOnly())
		{
			*pBaseColor = color_cast<ColorHSLA>(DefaultColor).Pack(false);
			CMessageGradient::Reset(pGradient, GradientSize);
			QmChatGradientBinding(g_Config, Role).Reset();
			NumColors = Binding.Load(pColorValues);
			RowLayout = ResolveQmGradientPaletteRow(Controls, Metrics.m_ButtonHeight, Metrics.m_LineSpacing, NumColors, true);
			Changed = true;
		}
		Changed |= DoColorGradientPaletteRowInLayout(RowLayout, {apColors, NumColors}, pAddButton, pRemoveButton, Metrics, true, !Flow.Input());
		Binding.Store(pColorValues, NumColors);
	}
	return Changed;
}

void CMenus::RenderQmChatGradientSettings(CUIRect &Content, const SSettingsContentMetrics &Metrics)
{
	const float Height = std::max(Metrics.m_LineHeight, Metrics.m_ButtonHeight);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row, Label, Control;
	// 每个可见行都在自己这一处声明行距，行后不再补 Space：
	// 上一段的调色板行和下面的渐变几何行都是同一套规则，块与块之间只有一档行距。
	if(Flow.Control("appearance-chat-gradient-title", Height, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
		Ui()->DoLabel(&Row, Localize("Gradient settings"), Metrics.m_BodySize, TEXTALIGN_ML);
	const bool HasRole = Flow.Control("appearance-chat-gradient-role", Height, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing));
	float LabelWidth = ResolveSettingsCardLabelWidth(Content.w, Metrics);
	if(HasRole)
	{
		SplitSettingsControlRow(Row, Metrics, &Label, &Control, ESettingsControlWidth::LONG_CHOICE);
		LabelWidth = Control.x - Row.x;
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, Localize("Edit color"), Metrics.m_BodySize, TEXTALIGN_ML, Props);
	}
	static int s_Role = 5;
	static CUi::SDropDownState s_RoleDropdown;
	static CScrollRegion s_RoleScroll;
	static std::array<SQmGradientGeometryState, 6> s_aStates;
	s_RoleDropdown.m_SelectionPopupContext.m_pScrollRegion = &s_RoleScroll;
	if(HasRole)
	{
		const char *apRoles[] = {Localize("System message"), Localize("Client message"), Localize("Highlighted message"),
			Localize("Team message"), Localize("Friend message"), Localize("Normal message")};
		const int Selected = DoSettingsDropDown(&Control, s_Role, apRoles, std::size(apRoles), s_RoleDropdown);
		if(Flow.Input() && !Ui()->RenderOnly())
			s_Role = std::clamp(Selected, 0, 5);
	}
	const auto Binding = QmChatGradientBinding(g_Config, static_cast<EQmChatGradientRole>(s_Role));
	DoColorGradientGeometry(Content, Binding, s_aStates[s_Role], Metrics, LabelWidth);
}
