#ifndef GAME_CLIENT_QMUI_QMTEXTSWAPSTATE_H
#define GAME_CLIENT_QMUI_QMTEXTSWAPSTATE_H

#include <cstdint>
#include <string>

// 文本切换的纯状态，独立头文件让输入框等控件无需引入 UI 运行时即可持有。
namespace qm_text_swap
{
	struct SState
	{
		std::string m_PreviousText;
		std::string m_CurrentText;
		uint64_t m_ContentId = 0;
		// 过渡启动时的上一内容 ID；同一过渡期间保持不变，供调用方判断换字两端是否都是正文。
		uint64_t m_PreviousContentId = 0;
		bool m_Initialized = false;
		bool m_Animating = false;
		bool m_PendingRestart = false;

		// 返回是否启动了一轮新过渡。纯状态机，不依赖 UI 运行时。
		bool Update(uint64_t ContentId, const char *pText);
		void Reset();
	};
} // namespace qm_text_swap

#endif
