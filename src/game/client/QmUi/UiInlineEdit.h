#ifndef GAME_CLIENT_QMUI_UIINLINEEDIT_H
#define GAME_CLIENT_QMUI_UIINLINEEDIT_H

#include "UiContext.h"

#include <game/client/lineinput.h>
#include <game/client/ui_rect.h>

// 就地可编辑标题（inline editable label）：
//
// 空闲态就是一段普通文字，没有输入框外框、没有常驻光标；双击进入编辑态，输入框宽度
// 跟着文字长度走（不是铺满整行），Enter / 点外部提交，Esc 取消。
//
// 这是通用组件，不绑定任何页面：文档标题、文件名、收藏夹名、预设名都可以用同一份
// 实现。上一版把「改文件名」写成常驻 InputField，既占掉一整条工具条宽度，又让只读
// 的路径和可编辑的名字看起来完全一样。
namespace ui_widget
{
	struct SInlineEditOptions
	{
		float m_FontSize = 12.0f;
		// 编辑态输入框的最小宽度与相对文字宽度的额外留白。
		float m_MinWidth = 96.0f;
		float m_Padding = 8.0f;
		// 空闲态的可点击区域是否只包住文字（true）还是整行（false）。
		bool m_HitOnlyText = false;
		// 编辑态占比上限：文件名再长也不该盖住右侧动作。
		float m_MaxWidthRatio = 0.6f;
	};

	// 一次就地编辑的完整状态：输入缓冲 + 是否在编辑 + 进入编辑时用来取消的原值。
	// 由调用方长期持有（成员或 static），组件本身不分配任何东西。
	struct SInlineEditState
	{
		CLineInputBuffered<192> m_Input;
		bool m_Editing = false;
		// 本帧刚进入编辑态：需要把光标放到末尾并全选，避免接着上一份残留。
		bool m_JustEntered = false;
		bool m_OpeningPress = false;
		char m_aOriginal[192] = {};
	};

	enum class EInlineEditResult
	{
		NONE = 0,
		// 编辑结束且文本有变化，调用方应当把 pText 的返回值落盘/重命名。
		COMMITTED,
		// Esc 取消，文本已恢复成进入编辑前的值。
		CANCELED,
	};

	// 绘制并处理一次就地编辑。pText 是空闲态显示的文字；编辑态显示 m_Input。
	// 返回值只在编辑结束时非 NONE，提交后的新文本写回 pState->m_Input。
	EInlineEditResult InlineEditableLabel(const IUiContext &Ctx, SInlineEditState *pState, const char *pText, const CUIRect &Row, const SInlineEditOptions &Options);

	// 让某个原地编辑在下一帧开始时进入编辑态（例如「新建文件后直接改名」）。
	void BeginInlineEdit(SInlineEditState *pState, const char *pText);
} // namespace ui_widget

#endif // GAME_CLIENT_QMUI_UIINLINEEDIT_H
