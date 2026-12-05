#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/message_gradient.h>
#include <game/client/components/qmclient/chat_gradient.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

bool CMenus::DoMessageGradientLine(CChat &Chat, CUIRect *pView, int Tab, const char *pLabelTextId, const char *pLabel, unsigned *pBaseColor, char *pGradient, int GradientSize, ColorRGBA DefaultColor, CButtonContainer *pResetButton, CButtonContainer *pAddButton, CButtonContainer *pRemoveButton, unsigned *pColorValues, EQmChatGradientRole Role, bool CheckBoxSpacing, int *pCheckBoxValue, float LineHeight, float LineSpacing, float BodySize, float ButtonHeight)
{
	const float ResolvedButtonHeight = ButtonHeight > 0.0f ? ButtonHeight : LineHeight;
	SSettingsContentMetrics Metrics;
	Metrics.m_UiScale = std::clamp(LineHeight / ui_token::settings::ROW_HEIGHT, 0.5f, 1.5f);
	Metrics.m_LineHeight = LineHeight;
	Metrics.m_ButtonHeight = ResolvedButtonHeight;
	Metrics.m_BodySize = BodySize;
	Metrics.m_LineSpacing = LineSpacing;

	CSettingsContentLayoutFlow Flow(*pView);
	CUIRect TopRow;
	// 行距由本行自己声明（声明阶段记到上一行末尾）：行后不再补 Space，
	// 下面的调色板行同样自带行距，相邻两块之间不会再叠成双倍间距。
	const bool HasTopRow = Flow.Control(pLabelTextId, ResolvedButtonHeight, TopRow, ui_token::settings::RowGap(LineSpacing));
	bool Changed = false;
	if(HasTopRow)
	{
		const SSettingsColorRowLayout TopLayout = ResolveSettingsColorRowLayout(TopRow, Metrics, CheckBoxSpacing && pCheckBoxValue == nullptr);
		CUIRect Label = TopLayout.m_LabelRect;
		Label.w = TopLayout.m_ColorButtonRect.x + TopLayout.m_ColorButtonRect.w - Label.x;

		if(pCheckBoxValue != nullptr)
		{
			SLabelProperties LabelProps;
			if(DoSettingsButton_CheckBox(SETTINGS_APPEARANCE, Tab, Tab, pCheckBoxValue, pLabelTextId, pLabel, *pCheckBoxValue, &Label, LabelProps, true, BodySize) && !Ui()->RenderOnly())
			{
				*pCheckBoxValue ^= 1;
				Changed = true;
			}
		}
		if(pCheckBoxValue == nullptr)
			DoSettingsMenuLabel(SETTINGS_APPEARANCE, Tab, Tab, pLabelTextId, &Label, pLabel, BodySize, TEXTALIGN_ML);

		GameClient()->m_Tooltips.DoToolTip(pResetButton, &TopLayout.m_ResetButtonRect, Localize("Reset"));
		if(Ui()->DoButton_QmIcon(pResetButton, EQmIcon::ARROW_ROTATE_RIGHT, FontIcons::FONT_ICON_ARROW_ROTATE_RIGHT, 0, &TopLayout.m_ResetButtonRect, BUTTONFLAG_LEFT) && !Ui()->RenderOnly())
		{
			*pBaseColor = color_cast<ColorHSLA>(DefaultColor).Pack(false);
			CMessageGradient::Reset(pGradient, GradientSize);
			Changed = true;
		}
	}
	CUIRect Preview{};
	Changed |= DoColorGradientPalette(pView, pBaseColor, pGradient, GradientSize, pAddButton, pRemoveButton, pColorValues, Metrics, CheckBoxSpacing, false, &Preview);
	if(Preview.w > 0.0f && Flow.Drawing() && !Ui()->DrawingSuppressed())
	{
		const auto Gradient = QmChatGradientStyle(g_Config, Role, color_cast<ColorRGBA>(ColorHSLA(*pBaseColor)));
		if(Gradient.m_NumColors > 1)
		{
			Ui()->FlushQuadBatch();
			SRoundedSurfaceParams Params;
			Params.m_PixelSize = Ui()->PixelSize();
			DrawRoundedGradientSurface(Graphics(), Preview, Gradient, Ui()->ControlAlphaScale(), ColorRGBA(), Params);
		}
	}
	if(Changed)
	{
		Chat.RebuildChat();
		ConfigManager()->Save();
	}
	return Changed;
}
