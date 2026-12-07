#ifndef ENGINE_SHARED_QM_LOADING_FRAME_BUDGET_H
#define ENGINE_SHARED_QM_LOADING_FRAME_BUDGET_H

#include <algorithm>
#include <chrono>

struct SQmLoadingFrameBudget
{
	std::chrono::nanoseconds m_Frame;
	std::chrono::nanoseconds m_Network;
	std::chrono::nanoseconds m_Resources;
};

constexpr SQmLoadingFrameBudget QmLoadingFrameBudget(int DisplayRefreshRate)
{
	const auto Frame = std::chrono::nanoseconds(1000000000) / std::max(60, DisplayRefreshRate);
	// 把至少一半帧时间留给菜单、常规更新与交换缓冲。
	return {Frame, Frame * 3 / 10, Frame / 5};
}

#endif
