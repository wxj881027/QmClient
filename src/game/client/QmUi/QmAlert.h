#ifndef GAME_CLIENT_QMUI_QMALERT_H
#define GAME_CLIENT_QMUI_QMALERT_H

#include "UiContext.h"

#include <game/client/ui.h>

// 新版 QmUI 的通知弹窗：单按钮、无确认语义。
// 需要用户决策（确认/取消）时用 QmPopconfirm 或 CUi::ShowPopupConfirm，不要复用 Alert。
struct SQmAlertContext : public SPopupMenuId
{
	IUiContext m_Ctx;
	char m_aTitle[128] = "";
	char m_aMessage[512] = "";
	char m_aOk[64] = "";
	CButtonContainer m_OkButton;
	CButtonContainer m_CloseButton;
};

// 以当前界面上下文居中打开；Alert 之外的弹层保持打开。
void QmShowAlert(const IUiContext &Ctx, SQmAlertContext *pContext, const char *pTitle, const char *pMessage, float Width = 430.0f, float Height = 210.0f);

#endif
