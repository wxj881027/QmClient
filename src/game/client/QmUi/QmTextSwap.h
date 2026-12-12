#ifndef GAME_CLIENT_QMUI_QMTEXTSWAP_H
#define GAME_CLIENT_QMUI_QMTEXTSWAP_H

#include "UiContext.h"
#include "UiTokens.h"

#include <game/client/ui_rect.h>

#include <cstdint>
#include <string>

namespace ui_widget
{
	struct SInputFieldLayout;
}

// 文本切换过渡（Text Swap Transition）：同一位置的内容从旧文本换到新文本时，
// 旧文本淡出上移、新文本自下方淡入。组件只保存字符串与进度，绘制由调用点给回调
// 或直接读取 SBinding 的进度；因此标签、输入框、富文本预览都能复用同一条轨道。
//
// 关键约定：
// - 只有 ContentId 变化才启动过渡；同一 ID 下编辑文本是原地更新，不会每敲一个字闪一下。
// - 进度走 CUiV2AnimationRuntime 的 ALPHA 轨道，动效等级 0 会直接落位。
// - 测量/只读趟只读进度不推进；一帧多趟出图时两次读到的进度一致。
namespace qm_text_swap
{
	struct SState
	{
		std::string m_PreviousText;
		std::string m_CurrentText;
		uint64_t m_ContentId = 0;
		bool m_Initialized = false;
		bool m_Animating = false;
		bool m_PendingRestart = false;

		// 返回是否启动了一轮新过渡。纯状态机，不依赖 UI 运行时。
		bool Update(uint64_t ContentId, const char *pText);
		void Reset();
	};

	struct SBinding
	{
		const char *m_pFromText = nullptr;
		const char *m_pToText = nullptr;
		// 0 = 完全显示旧文本，1 = 完全显示新文本；未过渡时恒为 1。
		float m_Progress = 1.0f;
		bool m_Active = false;
	};

	// NodeKey 建议用 BuildUiAnimNodeKey 生成，同一控件跨帧保持稳定。
	SBinding Resolve(const IUiContext &Ctx, SState &State, uint64_t NodeKey, uint64_t ContentId, const char *pText,
		const SUiAnimTransition &Transition = ui_token::motion::TEXT_SWAP);

	// 当前动效等级下的位移距离；调用点直接用它给绘制偏移。
	float SlideDistance();
	// 旧文本 / 新文本在 Progress 处的纵向偏移。
	float FromOffsetY(const SBinding &Binding);
	float ToOffsetY(const SBinding &Binding);

	// 输入框换字时叠画旧文本：与输入框共用内容矩形和表面前景色，
	// 透明度走 CUiScopedControlAlphaScale，和从属行显隐同一套退场方式。
	void DrawInputEcho(CUi &Ui, const ui_widget::SInputFieldLayout &Layout, float BodySize,
		const SBinding &Binding, bool InputActive);
} // namespace qm_text_swap

#endif
