#include "QmChoiceDialog.h"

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
	CUi::EPopupMenuFunctionResult DrawChoiceDialog(void *pContext, CUIRect View, bool Active)
	{
		auto *pDialog = static_cast<SQmChoiceDialogContext *>(pContext);
		IUiContext Ctx = pDialog->m_Ctx;
		if(Ctx.m_pUi == nullptr || Ctx.m_pMenus == nullptr || Ctx.m_pTextRender == nullptr)
			return CUi::POPUP_CLOSE_CURRENT;

		const SSettingsContentMetrics Metrics = Ctx.m_pMenus->QmCurrentSettingsContentMetrics();
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(Ctx.m_pTextRender, Theme.m_Surface);
		static ui_widget::SSecondaryPanelLabel s_Title;
		ui_widget::CSecondaryPanel Panel(Ctx, View, Active,
			ui_widget::ResolveSecondaryPanelMetrics(Ctx.m_pUi->Screen()->w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale), {});
		if(Panel.Header(s_Title, pDialog->m_CloseButton, pDialog->m_aTitle))
			return CUi::POPUP_CLOSE_CURRENT;

		CUIRect Content = Panel.ContentRect();
		CUIRect Body, ButtonRow;
		Content.HSplitBottom(Metrics.m_ButtonHeight, &Body, &ButtonRow);
		Body.HSplitBottom(Metrics.m_LineSpacing, &Body, nullptr);
		if(Body.w <= 0.0f || Body.h <= 0.0f)
			return CUi::POPUP_KEEP_OPEN;

		// 先画问题说明，再画「从 / 到」两行结构化路径；不把路径塞进同一段
		// 多行字符串里，避免换行和翻译产生的首尾空格改变布局。
		const float MessageHeight = Ctx.m_pTextRender->TextBoundingBox(Metrics.m_BodySize, pDialog->m_aMessage, -1, Body.w, Metrics.m_LineSpacing).m_H;
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(Body.x, Body.y));
		Cursor.m_FontSize = Metrics.m_BodySize;
		Cursor.m_LineWidth = Body.w;
		Cursor.m_LineSpacing = Metrics.m_LineSpacing;
		Ctx.m_pTextRender->TextEx(&Cursor, pDialog->m_aMessage);
		Body.y += MessageHeight + Metrics.m_LineSpacing;
		Body.h = std::max(0.0f, ButtonRow.y - Metrics.m_LineSpacing - Body.y);

		const auto DrawPathRow = [&](const char *pLabel, const char *pValue, CUIRect &Row) {
			CUIRect LabelRect, ValueRect;
			const float LabelWidth = std::min(Row.w * 0.26f, Row.w);
			Row.VSplitLeft(LabelWidth, &LabelRect, &ValueRect);
			LabelRect.w = std::max(0.0f, LabelRect.w - Metrics.m_LineSpacing * 0.5f);
			ValueRect.w = std::max(0.0f, ValueRect.w);

			SLabelProperties LabelProps;
			LabelProps.m_MaxWidth = LabelRect.w;
			LabelProps.m_DisallowNewline = true;
			LabelProps.m_EllipsisAtEnd = true;
			Ctx.m_pTextRender->TextColor(ui_token::color::TEXT_SECONDARY);
			Ctx.m_pUi->DoLabel(&LabelRect, pLabel, Metrics.m_BodySize, TEXTALIGN_ML, LabelProps);

			SLabelProperties ValueProps;
			ValueProps.m_MaxWidth = ValueRect.w;
			ValueProps.m_DisallowNewline = true;
			ValueProps.m_EllipsisAtEnd = true;
			Ctx.m_pTextRender->TextColor(ui_token::color::TEXT_PRIMARY);
			Ctx.m_pUi->DoLabel(&ValueRect, pValue, Metrics.m_BodySize, TEXTALIGN_ML, ValueProps);
			Ctx.m_pTextRender->TextColor(Ctx.m_pTextRender->DefaultTextColor());
		};

		CUIRect DetailRow, TargetRow;
		Body.HSplitTop(Metrics.m_LineHeight, &DetailRow, &Body);
		Body.HSplitTop(Metrics.m_LineSpacing, nullptr, &Body);
		Body.HSplitTop(Metrics.m_LineHeight, &TargetRow, &Body);
		DrawPathRow(pDialog->m_aDetailLabel, pDialog->m_aDetail, DetailRow);
		DrawPathRow(pDialog->m_aTargetLabel, pDialog->m_aTarget, TargetRow);

		CUIRect CancelRect, SecondaryRect, PrimaryRect;
		// 三个动作同权：等宽三等分，不再让「取消」独占一半而把两个真实动作挤在右侧。
		const float ButtonGap = Metrics.m_LineSpacing;
		const float ButtonWidth = std::max(0.0f, (ButtonRow.w - 2.0f * ButtonGap) / 3.0f);
		CUIRect Rest;
		ButtonRow.VSplitLeft(ButtonWidth, &CancelRect, &Rest);
		Rest.VSplitLeft(ButtonGap, nullptr, &Rest);
		Rest.VSplitLeft(ButtonWidth, &SecondaryRect, &Rest);
		Rest.VSplitLeft(ButtonGap, nullptr, &Rest);
		PrimaryRect = Rest;
		if(ui_widget::SecondaryButton(Ctx, &pDialog->m_CancelButton, pDialog->m_aCancel, CancelRect, !Active) ||
			(Active && Ctx.m_pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
		{
			pDialog->m_Result = SQmChoiceDialogContext::EResult::CANCELED;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		if(ui_widget::SecondaryButton(Ctx, &pDialog->m_SecondaryButton, pDialog->m_aSecondary, SecondaryRect, !Active))
		{
			pDialog->m_Result = SQmChoiceDialogContext::EResult::SECONDARY;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		if(ui_widget::PrimaryButton(Ctx, &pDialog->m_PrimaryButton, pDialog->m_aPrimary, PrimaryRect, !Active))
		{
			pDialog->m_Result = SQmChoiceDialogContext::EResult::PRIMARY;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		return CUi::POPUP_KEEP_OPEN;
	}
} // namespace

void QmShowChoiceDialog(const IUiContext &Ctx, SQmChoiceDialogContext *pContext,
	const char *pTitle, const char *pMessage,
	const char *pDetailLabel, const char *pDetail,
	const char *pTargetLabel, const char *pTarget,
	const char *pCancel, const char *pSecondary, const char *pPrimary,
	float Width, float Height)
{
	if(Ctx.m_pUi == nullptr || pContext == nullptr)
		return;
	pContext->m_Ctx = Ctx;
	str_copy(pContext->m_aTitle, pTitle != nullptr ? pTitle : "", sizeof(pContext->m_aTitle));
	str_copy(pContext->m_aMessage, pMessage != nullptr ? pMessage : "", sizeof(pContext->m_aMessage));
	str_copy(pContext->m_aDetailLabel, pDetailLabel != nullptr ? pDetailLabel : "", sizeof(pContext->m_aDetailLabel));
	str_copy(pContext->m_aDetail, pDetail != nullptr ? pDetail : "", sizeof(pContext->m_aDetail));
	str_copy(pContext->m_aTargetLabel, pTargetLabel != nullptr ? pTargetLabel : "", sizeof(pContext->m_aTargetLabel));
	str_copy(pContext->m_aTarget, pTarget != nullptr ? pTarget : "", sizeof(pContext->m_aTarget));
	str_copy(pContext->m_aCancel, pCancel != nullptr ? pCancel : "", sizeof(pContext->m_aCancel));
	str_copy(pContext->m_aSecondary, pSecondary != nullptr ? pSecondary : "", sizeof(pContext->m_aSecondary));
	str_copy(pContext->m_aPrimary, pPrimary != nullptr ? pPrimary : "", sizeof(pContext->m_aPrimary));
	pContext->m_Result = SQmChoiceDialogContext::EResult::UNSET;

	const CUIRect Screen = *Ctx.m_pUi->Screen();
	const float DialogWidth = std::max(0.0f, std::min(Width, Screen.w - 20.0f));
	float DialogHeight = Height;
	if(DialogHeight <= 0.0f && Ctx.m_pMenus != nullptr && Ctx.m_pTextRender != nullptr)
	{
		// 与 DrawChoiceDialog 的消费顺序保持一致：
		// 内容区 = 说明 + 行距 + 两行路径 + 行距 + 按钮行。
		const SSettingsContentMetrics Metrics = Ctx.m_pMenus->QmCurrentSettingsContentMetrics();
		const auto PanelMetrics = ui_widget::ResolveSecondaryPanelMetrics(Screen.w, ESettingsSecondaryPanelKind::LIBRARY, Metrics.m_UiScale);
		// DoPopupMenu 会把回调的 View 四边再内缩 POPUP_BORDER + POPUP_MARGIN；
		// 自动高度必须把这层内缩算进去，否则内容区会短掉一整行（按钮压住路径行）。
		const float ContentInset = CUi::PopupMenuContentInset();
		const float ContentWidth = std::max(0.0f, DialogWidth - ContentInset - 2.0f * PanelMetrics.m_Margin);
		const float MessageHeight = Ctx.m_pTextRender->TextBoundingBox(Metrics.m_BodySize, pContext->m_aMessage, -1, ContentWidth, Metrics.m_LineSpacing).m_H;
		DialogHeight = ContentInset + 2.0f * PanelMetrics.m_Margin + PanelMetrics.m_TitleHeight + 2.0f * PanelMetrics.m_Spacing + PanelMetrics.m_DividerHeight +
			       MessageHeight + 3.0f * Metrics.m_LineSpacing + 2.0f * Metrics.m_LineHeight + Metrics.m_ButtonHeight + 2.0f;
	}
	if(DialogHeight <= 0.0f)
		DialogHeight = 330.0f;
	DialogHeight = std::max(0.0f, std::min(DialogHeight, Screen.h - 20.0f));
	Ctx.m_pUi->DoPopupMenu(pContext,
		Screen.x + (Screen.w - DialogWidth) * 0.5f,
		Screen.y + (Screen.h - DialogHeight) * 0.5f,
		DialogWidth, DialogHeight, pContext, DrawChoiceDialog, ui_widget::SecondaryPanelProperties());
}
