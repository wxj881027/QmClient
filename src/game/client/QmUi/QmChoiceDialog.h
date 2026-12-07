#ifndef GAME_CLIENT_QMUI_QMCHOICEDIALOG_H
#define GAME_CLIENT_QMUI_QMCHOICEDIALOG_H

#include "UiContext.h"

#include <game/client/ui.h>

// 新版 QmUI 的三选一对话框：用于「取消 / 次要动作 / 主动作」这种不能靠
// 二选一是非题表达的决策。和 Alert 一样走 SecondaryPanel，不沿用旧确认弹窗。
struct SQmChoiceDialogContext : public SPopupMenuId
{
	enum class EResult
	{
		UNSET = 0,
		CANCELED,
		SECONDARY,
		PRIMARY,
	};

	IUiContext m_Ctx;
	char m_aTitle[128] = "";
	char m_aMessage[512] = "";
	char m_aDetailLabel[64] = "";
	char m_aDetail[512] = "";
	char m_aTargetLabel[64] = "";
	char m_aTarget[512] = "";
	char m_aCancel[64] = "";
	char m_aSecondary[64] = "";
	char m_aPrimary[64] = "";
	EResult m_Result = EResult::UNSET;
	CButtonContainer m_CloseButton;
	CButtonContainer m_CancelButton;
	CButtonContainer m_SecondaryButton;
	CButtonContainer m_PrimaryButton;
};

// 以当前界面上下文居中打开。调用方在弹层关闭后读取 m_Result；
// 点外部或 Esc 关闭不会写结果，按 CANCELED 处理。
void QmShowChoiceDialog(const IUiContext &Ctx, SQmChoiceDialogContext *pContext,
	const char *pTitle, const char *pMessage,
	const char *pDetailLabel, const char *pDetail,
	const char *pTargetLabel, const char *pTarget,
	const char *pCancel, const char *pSecondary, const char *pPrimary,
	// Height <= 0 时按内容（说明 + 两行路径 + 按钮）自动取高，避免固定高度在
	// 高 DPI 下把简单确认框撑到接近整屏。
	float Width = 560.0f, float Height = 0.0f);

#endif // GAME_CLIENT_QMUI_QMCHOICEDIALOG_H
