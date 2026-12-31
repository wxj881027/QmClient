#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_GHOST_FREEZE_BAR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_GHOST_FREEZE_BAR_H

#include <algorithm>
#include <cstdint>
#include <vector>

// 查看模式虚影的冻结进度条策略。
//
// 幽灵文件没有冻结起止字段。CGhostCharacter::m_VelY 在所有转换/录制路径里都被
// 清零且不参与回放插值，因此用作显式冻结标记：高 16 位固定为 0x514D（"QM"），
// 低 16 位是剩余冻结 tick（0 = 明确未冻结）。旧版文件没有标记位，仍回退到
// “武器为 WEAPON_NINJA 即冻结”的历史判定；该回退无法区分旧文件里的真实忍者帧，
// 但新文件不会再落入这条路径。播放开始时按连续冻结帧还原成相对 tick 区间，
// 播放头落在区间内就画一根与实机相同语义的冻结条（剩余比例 = 剩余 tick /
// 总冻结 tick）。这里只放纯计算，渲染由 CFreezeBars::RenderBarAt 负责。

inline constexpr int QM_GHOST_FREEZE_MARKER_MASK = 0xFFFF0000;
inline constexpr int QM_GHOST_FREEZE_MARKER = 0x514D0000;
// 低 16 位：0 = 未冻结，0xFFFE 以下 = 倒计时剩余 tick，0xFFFF = 深度冻结（无进度条）。
inline constexpr int QM_GHOST_FREEZE_DEEP = 0xFFFF;

// FreezeTicks <= 0 表示明确未冻结；深度冻结用独立哨兵值，普通倒计时截到 0xFFFE。
inline int QmEncodeGhostFreezeMarker(int FreezeTicks)
{
	if(FreezeTicks <= 0)
		return QM_GHOST_FREEZE_MARKER;
	if(FreezeTicks == QM_GHOST_FREEZE_DEEP)
		return QM_GHOST_FREEZE_MARKER | QM_GHOST_FREEZE_DEEP;
	return QM_GHOST_FREEZE_MARKER | std::min(FreezeTicks, QM_GHOST_FREEZE_DEEP - 1);
}

// -1 = 旧文件帧（无显式标记），0 = 明确未冻结，>0 = 冻结（0xFFFF 为深度冻结）。
inline int QmDecodeGhostFreezeMarker(int VelY)
{
	if((VelY & QM_GHOST_FREEZE_MARKER_MASK) != QM_GHOST_FREEZE_MARKER)
		return -1;
	return VelY & 0xFFFF;
}

// 由 DDNetCharacter 的冻结结束 tick 换算标记值：< 0 表示深度冻结（没有结束
// tick），0 表示未冻结；只有结束 tick 晚于当前 tick 才计入剩余时长。
inline int QmGhostFreezeTicksFromEnd(int FreezeEnd, int Tick)
{
	if(FreezeEnd < 0)
		return QM_GHOST_FREEZE_DEEP;
	if(FreezeEnd > Tick)
		return std::min(FreezeEnd - Tick, QM_GHOST_FREEZE_DEEP - 1);
	return 0;
}

// 冻结判定：显式标记优先，旧文件才回退到武器标记，避免真实忍者帧被误判。
inline bool QmGhostFrameFrozen(int VelY, bool LegacyNinjaMarker)
{
	const int FreezeTicks = QmDecodeGhostFreezeMarker(VelY);
	if(FreezeTicks >= 0)
		return FreezeTicks > 0;
	return LegacyNinjaMarker;
}

inline bool QmGhostFrameDeepFrozen(int VelY)
{
	return QmDecodeGhostFreezeMarker(VelY) == QM_GHOST_FREEZE_DEEP;
}

struct SGhostFreezeSpan
{
	int m_StartTick = 0;
	int m_EndTick = 0;
	// 深度冻结没有解冻截止时间，与实机一致只显示冰冻着色/星星，不画倒计时条。
	bool m_Deep = false;
};

// 直接合并连续冻结帧，省去整条轨迹的临时 tick 和冻结标记数组。
class CGhostFreezeSpanBuilder
{
	std::vector<SGhostFreezeSpan> &m_vSpans;
	bool m_InSpan = false;

public:
	explicit CGhostFreezeSpanBuilder(std::vector<SGhostFreezeSpan> &vSpans) :
		m_vSpans(vSpans)
	{
		m_vSpans.clear();
	}

	void AddFrame(int RelativeTick, bool Frozen, bool Deep = false)
	{
		if(Frozen && !m_InSpan)
			m_vSpans.push_back({RelativeTick, RelativeTick, Deep});
		else if(Frozen)
		{
			m_vSpans.back().m_EndTick = RelativeTick;
			m_vSpans.back().m_Deep |= Deep;
		}
		m_InSpan = Frozen;
	}
};

// 播放头在冻结区间内返回剩余比例（1 → 0）；不在冻结段、深度冻结或区间没有可信时长
// （单帧冻结）时返回 -1，调用方据此跳过绘制。
inline float QmGhostFreezeProgress(const std::vector<SGhostFreezeSpan> &vSpans, const int Tick, bool TimelineValidated = true)
{
	// 多段在同一 tick 交界时，仍以最早命中的段为准。
	const auto It = TimelineValidated ?
				std::lower_bound(vSpans.begin(), vSpans.end(), Tick, [](const SGhostFreezeSpan &Span, int Target) { return Span.m_EndTick < Target; }) :
				std::find_if(vSpans.begin(), vSpans.end(), [Tick](const SGhostFreezeSpan &Span) { return Span.m_StartTick <= Tick && Tick <= Span.m_EndTick; });
	if(It == vSpans.end() || It->m_Deep || Tick < It->m_StartTick || It->m_EndTick <= It->m_StartTick)
		return -1.0f;
	const float Progress = static_cast<float>(static_cast<int64_t>(It->m_EndTick) - Tick) /
			       static_cast<float>(static_cast<int64_t>(It->m_EndTick) - It->m_StartTick);
	return std::clamp(Progress, 0.0f, 1.0f);
}

#endif
