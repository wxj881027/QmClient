#include "QmPopconfirm.h"

#include "QmPopconfirmGeometry.h"
#include "UiTheme.h"

#include <game/localization.h>

namespace
{
	CUi::EPopupMenuFunctionResult PopconfirmDraw(void *pContext, CUIRect View, bool Active)
	{
		SQmPopconfirmContext *pPopconfirm = static_cast<SQmPopconfirmContext *>(pContext);
		CUi *pUI = pPopconfirm->m_pUI;
		// 确认操作只接受当前帧仍可见的来源。
		if(Active && pPopconfirm->m_SourceFrame != pUI->PopupSourceFrame())
			return CUi::POPUP_CLOSE_CURRENT;

		const auto &Metrics = qm_dialog::POPCONFIRM_METRICS;
		const CUIRect Buttons = qm_dialog::DrawContent(*pUI, View, Metrics, pPopconfirm->m_aMessage, true);
		if(!Active)
			return CUi::POPUP_KEEP_OPEN;

		if(qm_dialog::DrawButton(*pUI, pPopconfirm->m_CancelButton, Buttons, Metrics, pPopconfirm->m_aCancel, 0, 2))
		{
			pPopconfirm->m_Canceled = true;
			return CUi::POPUP_CLOSE_CURRENT;
		}

		if(qm_dialog::DrawButton(*pUI, pPopconfirm->m_ConfirmButton, Buttons, Metrics, pPopconfirm->m_aConfirm, 1, 2, pPopconfirm->m_ToneDanger))
		{
			pPopconfirm->m_Confirmed = true;
			return CUi::POPUP_CLOSE_CURRENT;
		}
		return CUi::POPUP_KEEP_OPEN;
	}
} // namespace

void SQmPopconfirmContext::Reset()
{
	m_Confirmed = false;
	m_Canceled = false;
}

void SQmPopconfirmContext::DefaultButtons()
{
	str_copy(m_aConfirm, Localize("Confirm"));
	str_copy(m_aCancel, Localize("Cancel"));
}

void QmShowPopconfirm(CUi *pUi, SQmPopconfirmContext *pContext, const CUIRect &Anchor, const CUIRect *pBounds)
{
	if(pUi == nullptr || pContext == nullptr || pUi->RenderOnly())
		return;

	const CUIRect &Bounds = pBounds != nullptr ? *pBounds : *pUi->Screen();
	const CUIRect Available = qm_dialog::InsetBounds(Bounds, ui_token::popconfirm::VIEWPORT_MARGIN);
	if(Available.w <= 0.0f || Available.h <= 0.0f)
	{
		pContext->m_Canceled = true;
		pUi->ClosePopupMenu(pContext);
		return;
	}
	const auto Size = qm_dialog::Measure(*pUi->TextRender(), Available, qm_dialog::POPCONFIRM_METRICS,
		pContext->m_aMessage, {pContext->m_aCancel, pContext->m_aConfirm});
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Anchor, Size.m_Width, Size.m_Height, Bounds);

	pContext->m_pUI = pUi;
	pContext->m_SourceFrame = pUi->PopupSourceFrame();

	SPopupMenuProperties Props;
	Props.m_CenterInViewport = false;
	// 与模态确认的分界点：不画遮罩、不锁页面滚动，但必须屏蔽下层指针输入。
	// 气泡里的「取消」是锚在触发按钮旁边的：如果不屏蔽，这一次按下/抬起会同时
	// 落到下层那个按钮上（点删除图标打开气泡时，落点正好还是删除图标），
	// 调用方就会把「取消」看成「又点了一次删除」。屏蔽只走指针通道，
	// 视觉与滚动行为不变。
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = false;
	Props.m_Animate = true;
	Props.m_AutoReposition = false;
	Props.m_ContentInset = Size.m_Inset;
	Props.m_ClipToViewport = true;
	Props.m_Viewport = Bounds;
	// 资源列表仍显示锚点时才会重新提交气泡，离开来源后由弹层栈取消。
	Props.m_RequireSourceRefresh = true;
	Props.m_SourceFrame = pContext->m_SourceFrame;
	Props.m_IgnoreOpeningClick = true;
	// 带按钮的气泡：内部按下直接给按钮，避免第一次点击被外层吞掉。
	Props.m_PressInsideGoesToContent = true;
	const SUiTheme Theme = ResolveConfiguredDropdownListTheme();
	Props.m_BackgroundColor = Theme.m_Surface;
	Props.m_BorderColor = ResolveUiStaticBorder(Theme.m_Border);
	// 关闭路径统一收口：没点确认就当作取消（Esc / 点外部 / 来源消失）。
	Props.m_OnClosed = [pContext]() {
		if(!pContext->m_Confirmed)
			pContext->m_Canceled = true;
	};

	pUi->DoPopupMenu(pContext, Rect.x, Rect.y, Rect.w, Rect.h, pContext, PopconfirmDraw, Props);
}
