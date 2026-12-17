#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_ROW_REFLOW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_ROW_REFLOW_H

#include <game/client/QmUi/QmSlotReflow.h>

#include <algorithm>
#include <cstdint>

// 服务器列表的行换位：排序、筛选后同一台服务器落到新行号时，
// 从旧位置接续滑到新位置，而不是整列瞬切。
//
// 与卡片网格的差别：服务器列表一次可能换几十行（按延迟/玩家数重排），
// 不能像卡片那样「跳太远直接对齐」，否则真实排序几乎永远看不到动画。
// 这里改用夹取模式：跨多少行都按方向滑，但起点最多离目标 4 行，
// 更远的行从列表裁剪边缘进入，避免整屏乱飞。
//
// 每帧只推进一次（用 UI 帧序号做守卫），后台/测量趟只按最终布局绘制；
// 滚动中（行号没变、只是视口在动）以及切页/关动效时直接对齐。
class CQmBrowserRowReflow
{
public:
	// 位移半径按行数计，行高变化时无需另调参数。
	static constexpr float MAX_OFFSET_ROWS = 4.0f;

	void BeginFrame(uint64_t Frame, float DtSec, float RowStep, bool Enabled, bool Snap)
	{
		// 同一 UI 帧的多趟渲染（测量/背景/交互）只推进一次。
		if(m_Frame == Frame)
			return;
		m_Frame = Frame;
		m_RowStep = std::max(1.0f, RowStep);
		m_Reflow.SetMaxOffsetPixels(MAX_OFFSET_ROWS * m_RowStep);
		m_Reflow.BeginFrame(DtSec, 1, !Enabled || Snap);
		m_Enabled = Enabled;
	}

	// ServerIndex 用 CServerInfo::m_ServerIndex：跨排序稳定，不随可见位置变化。
	vec2 Offset(int ServerIndex, int Slot, bool Interactive)
	{
		if(!m_Enabled || !Interactive || ServerIndex < 0 || Slot < 0)
			return vec2(0.0f, 0.0f);
		return m_Reflow.Track(static_cast<uint64_t>(ServerIndex), Slot, 0.0f, m_RowStep);
	}

	void Reset()
	{
		m_Reflow.Reset();
		m_Frame = UINT64_MAX;
	}

private:
	CQmSlotReflow m_Reflow;
	uint64_t m_Frame = UINT64_MAX;
	float m_RowStep = 1.0f;
	bool m_Enabled = true;
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_ROW_REFLOW_H
