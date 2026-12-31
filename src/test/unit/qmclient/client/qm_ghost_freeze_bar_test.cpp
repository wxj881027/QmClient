#include <game/client/components/qmclient/ghost_freeze_bar.h>

#include <gtest/gtest.h>

#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

namespace
{
	std::vector<SGhostFreezeSpan> CollectSpans(std::initializer_list<std::pair<int, bool>> Frames)
	{
		std::vector<SGhostFreezeSpan> vSpans;
		CGhostFreezeSpanBuilder Builder(vSpans);
		for(const auto &[Tick, Frozen] : Frames)
			Builder.AddFrame(Tick, Frozen);
		return vSpans;
	}
}

// 连续冻结帧是同一个冻结段，播放头落在段内时进度单调递减到 0。
TEST(QmGhostFreezeBar, ConsecutiveFrozenFramesFormOneSpanWithCountdownProgress)
{
	const auto vSpans = CollectSpans({{10, false}, {12, true}, {14, true}, {16, true}, {20, false}});

	ASSERT_EQ(vSpans.size(), 1u);
	EXPECT_EQ(vSpans[0].m_StartTick, 12);
	EXPECT_EQ(vSpans[0].m_EndTick, 16);

	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 12), 1.0f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 14), 0.5f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 16), 0.0f);
}

// 冻结→解冻→再冻结是同一次回放里的两个独立区间，区间外不画条。
TEST(QmGhostFreezeBar, SeparateFreezeRunsProduceIndependentSpans)
{
	const auto vSpans = CollectSpans({{1, true}, {2, true}, {3, false}, {4, false}, {5, true}, {6, true}, {7, true}});

	ASSERT_EQ(vSpans.size(), 2u);
	EXPECT_EQ(vSpans[0].m_StartTick, 1);
	EXPECT_EQ(vSpans[0].m_EndTick, 2);
	EXPECT_EQ(vSpans[1].m_StartTick, 5);
	EXPECT_EQ(vSpans[1].m_EndTick, 7);

	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 3), -1.0f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 6), 0.5f);
}

// 单帧冻结没有可信时长：保留区间但不画条，避免画出一根满格假进度。
TEST(QmGhostFreezeBar, SingleFrameFreezeIsKeptButHasNoDrawableProgress)
{
	const auto vSpans = CollectSpans({{4, false}, {5, true}, {6, false}});

	ASSERT_EQ(vSpans.size(), 1u);
	EXPECT_EQ(vSpans[0].m_StartTick, 5);
	EXPECT_EQ(vSpans[0].m_EndTick, 5);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 5), -1.0f);
}

// 轨迹段之间 tick 不连续（录制断段）：区间按帧位置跨过空档，进度仍按 tick 计算。
TEST(QmGhostFreezeBar, SparseFrameTicksKeepTheRunAsOneSpan)
{
	const auto vSpans = CollectSpans({{100, true}, {130, true}, {160, true}});

	ASSERT_EQ(vSpans.size(), 1u);
	EXPECT_EQ(vSpans[0].m_StartTick, 100);
	EXPECT_EQ(vSpans[0].m_EndTick, 160);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 130), 0.5f);
}

TEST(QmGhostFreezeBar, EmptyPathProducesNoSpans)
{
	std::vector<SGhostFreezeSpan> vSpans{{4, 8}};
	CGhostFreezeSpanBuilder Builder(vSpans);
	EXPECT_TRUE(vSpans.empty());
}

TEST(QmGhostFreezeBar, DuplicateBoundaryUsesTheFirstMatchingSpan)
{
	const auto vSpans = CollectSpans({{5, true}, {8, true}, {8, false}, {8, true}, {12, true}});
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 8), 0.0f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 9), 0.75f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 4), -1.0f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 13), -1.0f);
}

TEST(QmGhostFreezeBar, UnvalidatedTimelineKeepsRecordingOrder)
{
	const auto vSpans = CollectSpans({{20, true}, {30, true}, {31, false}, {10, true}, {14, true}});
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 12, false), 0.5f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 25, false), 0.5f);
}

TEST(QmGhostFreezeBar, CountdownSpanningTheSignedTickRangeKeepsItsMidpoint)
{
	const std::vector<SGhostFreezeSpan> vSpans{{std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}};
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 0), 0.5f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, std::numeric_limits<int>::max()), 0.0f);
}

// 显式标记把“明确未冻结”和旧文件的“无标记”区分开：新文件里的真实忍者帧
// 不再被当成冻结，旧文件仍保留历史判定。
TEST(QmGhostFreezeBar, ExplicitMarkerSeparatesGenuineNinjaFromFreeze)
{
	const int NotFrozen = QmEncodeGhostFreezeMarker(0);
	const int Frozen = QmEncodeGhostFreezeMarker(37);

	EXPECT_EQ(QmDecodeGhostFreezeMarker(NotFrozen), 0);
	EXPECT_EQ(QmDecodeGhostFreezeMarker(Frozen), 37);
	EXPECT_EQ(QmDecodeGhostFreezeMarker(0), -1);
	EXPECT_EQ(QmDecodeGhostFreezeMarker(12345), -1);

	EXPECT_FALSE(QmGhostFrameFrozen(NotFrozen, true));
	EXPECT_TRUE(QmGhostFrameFrozen(Frozen, false));
	EXPECT_TRUE(QmGhostFrameFrozen(0, true));
	EXPECT_FALSE(QmGhostFrameFrozen(0, false));
}

// 剩余 tick 截到 16 位，防止超长冻结污染标记位；0xFFFF 保留给深度冻结。
TEST(QmGhostFreezeBar, MarkerClampsRemainingTicksTo16Bits)
{
	EXPECT_EQ(QmDecodeGhostFreezeMarker(QmEncodeGhostFreezeMarker(70000)), QM_GHOST_FREEZE_DEEP - 1);
	EXPECT_EQ(QmDecodeGhostFreezeMarker(QmEncodeGhostFreezeMarker(-5)), 0);
	EXPECT_EQ(QmDecodeGhostFreezeMarker(QmEncodeGhostFreezeMarker(QM_GHOST_FREEZE_DEEP)), QM_GHOST_FREEZE_DEEP);
}

// 冻结结束 tick 的三种状态：深度冻结无结束时间、正常倒计时、已过期不算冻结。
TEST(QmGhostFreezeBar, FreezeEndConvertsToRemainingTicks)
{
	EXPECT_EQ(QmGhostFreezeTicksFromEnd(0, 100), 0);
	EXPECT_EQ(QmGhostFreezeTicksFromEnd(-1, 100), QM_GHOST_FREEZE_DEEP);
	EXPECT_EQ(QmGhostFreezeTicksFromEnd(137, 100), 37);
	EXPECT_EQ(QmGhostFreezeTicksFromEnd(100, 100), 0);
	EXPECT_EQ(QmGhostFreezeTicksFromEnd(90, 100), 0);
}

// 深度冻结没有倒计时，回放不能画进度条；普通冻结仍按剩余比例显示。
TEST(QmGhostFreezeBar, DeepFreezeSpanProducesNoProgressBar)
{
	std::vector<SGhostFreezeSpan> vSpans;
	CGhostFreezeSpanBuilder Deep(vSpans);
	Deep.AddFrame(10, false);
	Deep.AddFrame(12, true, true);
	Deep.AddFrame(14, true, true);
	Deep.AddFrame(16, false);
	ASSERT_EQ(vSpans.size(), 1u);
	EXPECT_TRUE(vSpans[0].m_Deep);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 12), -1.0f);

	CGhostFreezeSpanBuilder Normal(vSpans);
	Normal.AddFrame(10, false);
	Normal.AddFrame(12, true);
	Normal.AddFrame(14, true);
	Normal.AddFrame(16, false);
	ASSERT_EQ(vSpans.size(), 1u);
	EXPECT_FALSE(vSpans[0].m_Deep);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 12), 1.0f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 13), 0.5f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 14), 0.0f);
}

TEST(QmGhostFreezeBar, DeepFrameInOrdinarySpanSuppressesCountdownUntilThaw)
{
	std::vector<SGhostFreezeSpan> vSpans;
	CGhostFreezeSpanBuilder Builder(vSpans);
	Builder.AddFrame(9, true);
	Builder.AddFrame(10, true, true);
	Builder.AddFrame(11, true);
	Builder.AddFrame(12, false);
	Builder.AddFrame(13, true);
	Builder.AddFrame(15, true);
	ASSERT_EQ(vSpans.size(), 2u);
	EXPECT_TRUE(vSpans[0].m_Deep);
	EXPECT_FALSE(vSpans[1].m_Deep);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 9), -1.f);
	EXPECT_FLOAT_EQ(QmGhostFreezeProgress(vSpans, 14), 0.5f);
}
