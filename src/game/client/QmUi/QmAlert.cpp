#include "QmAlert.h"

#include "SecondaryPanel.h"
#include "UiButtons.h"
#include "UiSurfaceText.h"
#include "UiTokens.h"

#include <base/str.h>

#include <game/client/components/menus.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	CUi::EPopupMenuFunctionResult DrawAlert(void *pContext, CUIRect View, bool Active)
	{
		auto *pAlert = static_cast<SQmAlertContext *>(pContext);
		IUiContext Ctx = pAlert->m_Ctx;
		if(Ctx.m_pUi == nullptr || Ctx.m_pMenus == nullptr || Ctx.m_pTextRender == nullptr)
			return CUi::POPUP_CLOSE_CURRENT;

		const SSettingsContentMetrics Metrics = Ctx.m_pMenus->QmCurrentSettingsContentMetrics();
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(Ctx.m_pTextRender, Theme.m_Surface);
		static ui_widget::SSecondaryPanelLabel s_Title;
		ui_widget::CSecondaryPanel Panel(Ctx, View, Active,
			ui_widget::ResolveSecondaryPanelMetrics(Ctx.m_pUi->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
		if(Panel.Header(s_Title, pAlert->m_CloseButton, pAlert->m_aTitle))
			return CUi::POPUP_CLOSE_CURRENT;

		CUIRect Content = Panel.ContentRect();
		CUIRect Body, ButtonRow;
		Content.HSplitBottom(Metrics.m_ButtonHeight, &Body, &ButtonRow);
		Body.HSplitBottom(Metrics.m_LineSpacing, &Body, nullptr);

		if(Body.w > 0.0f && Body.h > 0.0f)
		{
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(Body.x, Body.y));
			Cursor.m_FontSize = Metrics.m_BodySize;
			Cursor.m_LineWidth = Body.w;
			Cursor.m_LineSpacing = Metrics.m_LineSpacing;
			pAlert->m_Ctx.m_pTextRender->TextEx(&Cursor, pAlert->m_aMessage);
		}

		if(ui_widget::PrimaryButton(Ctx, &pAlert->m_OkButton, pAlert->m_aOk, ButtonRow, !Active) ||
			(Active && Ctx.m_pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
			return CUi::POPUP_CLOSE_CURRENT;
		return CUi::POPUP_KEEP_OPEN;
	}
} // namespace

void QmShowAlert(const IUiContext &Ctx, SQmAlertContext *pContext, const char *pTitle, const char *pMessage, float Width, float Height)
{
	if(Ctx.m_pUi == nullptr || pContext == nullptr)
		return;
	pContext->m_Ctx = Ctx;
	str_copy(pContext->m_aTitle, pTitle != nullptr ? pTitle : "", sizeof(pContext->m_aTitle));
	str_copy(pContext->m_aMessage, pMessage != nullptr ? pMessage : "", sizeof(pContext->m_aMessage));
	str_copy(pContext->m_aOk, Localize("OK"), sizeof(pContext->m_aOk));

	const CUIRect Screen = *Ctx.m_pUi->Screen();
	const float AlertWidth = std::max(0.0f, std::min(Width, Screen.w - 20.0f));
	const float AlertHeight = std::max(0.0f, std::min(Height, Screen.h - 20.0f));
	pContext->m_Ctx.m_pUi->DoPopupMenu(pContext,
		Screen.x + (Screen.w - AlertWidth) * 0.5f,
		Screen.y + (Screen.h - AlertHeight) * 0.5f,
		AlertWidth, AlertHeight, pContext, DrawAlert, ui_widget::SecondaryPanelProperties());
}
