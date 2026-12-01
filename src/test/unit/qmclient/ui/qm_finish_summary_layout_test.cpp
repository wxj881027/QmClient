#include <game/client/QmUi/QmFinishSummary.h>
#include <game/client/QmUi/QmFinishSummaryMotion.h>

#include <gtest/gtest.h>

TEST(QmFinishSummaryLayout, ExpandedCardStaysCenteredAndInsideViewport)
{
	for(const float Width : {320.0f, 533.3333f, 711.1111f, 1024.0f})
	{
		SCOPED_TRACE(Width);
		const CUIRect Rect = qm_finish_summary::ExpandedRect(Width, 300.0f, 5.0f);
		EXPECT_FLOAT_EQ(Rect.y, 5.0f);
		EXPECT_NEAR(Rect.x + Rect.w * 0.5f, Width * 0.5f, 0.001f);
		EXPECT_LE(Rect.w, Width * 0.375f);
		EXPECT_LE(Rect.h, 90.0f);
		EXPECT_NEAR(Rect.w / Rect.h, 480.0f / 216.0f, 0.001f);
	}
}

TEST(QmFinishSummaryLayout, ShortViewportLimitsExpandedHeight)
{
	const CUIRect Rect = qm_finish_summary::ExpandedRect(533.0f, 100.0f, 10.0f);
	EXPECT_FLOAT_EQ(Rect.h, 30.0f);
	EXPECT_FLOAT_EQ(Rect.y + Rect.h, 40.0f);
}

TEST(QmFinishSummaryLayout, HudEditorScalingKeepsPhysicalCardWithinScreenFractions)
{
	for(const float Scale : {0.5f, 1.0f, 1.5f, 2.0f, 4.0f})
	{
		SCOPED_TRACE(Scale);
		const CUIRect Rect = qm_finish_summary::ExpandedRect(1920.0f, 1080.0f, 10.0f, Scale);
		EXPECT_LE(Rect.w * Scale, 720.0f);
		EXPECT_LE(Rect.h * Scale, 324.0f);
		EXPECT_GT(Rect.w, 0.0f);
		EXPECT_NEAR(Rect.w / Rect.h, 480.0f / 216.0f, 0.001f);
	}
}

TEST(QmFinishSummaryLayout, UltrawideViewportKeepsHeightLimitAndContentAspectRatio)
{
	const CUIRect Rect = qm_finish_summary::ExpandedRect(3440.0f, 1440.0f, 10.0f);
	EXPECT_FLOAT_EQ(Rect.h, 432.0f);
	EXPECT_NEAR(Rect.w, 960.0f, 0.001f);
}

TEST(QmFinishSummaryLayout, OuterShadowFitsInsidePhysicalSizeLimitAfterHudScaling)
{
	for(const float Scale : {0.5f, 1.0f, 2.0f, 4.0f})
	{
		SCOPED_TRACE(Scale);
		const CUIRect Rect = qm_finish_summary::ExpandedRect(1920.0f, 1080.0f, 10.0f, Scale, 5.0f);
		EXPECT_LE(Rect.w * Scale + 10.0f, 720.0f);
		EXPECT_LE(Rect.h * Scale + 10.0f, 324.0f);
	}
}

TEST(QmFinishSummaryLayout, CardNearBottomUsesRemainingHeightWithoutStretching)
{
	const CUIRect Rect = qm_finish_summary::ExpandedRect(533.3333f, 300.0f, 285.0f);
	EXPECT_FLOAT_EQ(Rect.h, 15.0f);
	EXPECT_FLOAT_EQ(Rect.y + Rect.h, 300.0f);
	EXPECT_NEAR(Rect.w / Rect.h, 480.0f / 216.0f, 0.001f);
}

TEST(QmFinishSummaryLayout, CardGrowsFromInsideHostAndDetachesBelowIt)
{
	const CUIRect Host{70, 4, 60, 16};
	const CUIRect Target{20, 28, 160, 72};
	const auto Closed = qm_finish_summary::Layout(Host, Target, 0.0f);
	const auto Bud = qm_finish_summary::Layout(Host, Target, 0.25f);
	const auto Open = qm_finish_summary::Layout(Host, Target, 1.0f);
	EXPECT_FLOAT_EQ(Closed.m_Rect.w, 0.0f);
	EXPECT_FLOAT_EQ(Closed.m_ContentAlpha, 0.0f);
	EXPECT_LT(Bud.m_Rect.y, Host.y + Host.h);
	EXPECT_GT(Bud.m_Rect.y + Bud.m_Rect.h, Host.y + Host.h);
	EXPECT_GT(Bud.m_Connection, 0.0f);
	EXPECT_LT(Bud.m_Rect.w, Target.w);
	EXPECT_FLOAT_EQ(Open.m_Rect.x, Target.x);
	EXPECT_FLOAT_EQ(Open.m_Rect.y, Target.y);
	EXPECT_FLOAT_EQ(Open.m_Rect.h, Target.h);
	EXPECT_FLOAT_EQ(Open.m_Connection, 0.0f);
	EXPECT_FLOAT_EQ(Open.m_ContentAlpha, 1.0f);
}

TEST(QmFinishSummaryLayout, ClosingPullsNearEdgeIntoIslandBeforeFarEdge)
{
	const CUIRect Host{70, 4, 60, 16};
	const CUIRect Target{20, 28, 160, 72};
	for(const float Start : {0.5f, 0.82f, 1.0f})
	{
		const auto Current = qm_finish_summary::Layout(Host, Target, Start);
		const auto Reversed = qm_finish_summary::ClosingLayout(Host, Target, Start, Start);
		EXPECT_FLOAT_EQ(Reversed.m_Rect.x, Current.m_Rect.x);
		EXPECT_FLOAT_EQ(Reversed.m_Rect.y, Current.m_Rect.y);
		EXPECT_FLOAT_EQ(Reversed.m_Rect.w, Current.m_Rect.w);
	}
	const auto Half = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, 0.5f);
	const auto Tail = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, 0.2f);
	EXPECT_LT(Half.m_Rect.y, Host.y + Host.h);
	EXPECT_GT(Half.m_Rect.y, Host.y);
	EXPECT_GT(Half.m_Pinch, 0.0f);
	EXPECT_LT(Tail.m_Rect.w, Half.m_Rect.w);
	EXPECT_LT(Tail.m_Rect.h, Half.m_Rect.h);
	const auto End = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, 0.0f);
	EXPECT_FLOAT_EQ(End.m_Rect.h, 0.0f);
	EXPECT_FLOAT_EQ(End.m_Rect.w, 0.0f);
}

TEST(QmFinishSummaryLayout, ClosingBridgesHostAndCardUntilTheTailDisappears)
{
	const CUIRect Host{70, 4, 60, 16};
	for(const float TargetX : {-30.0f, 20.0f, 70.0f})
	{
		SCOPED_TRACE(TargetX);
		const CUIRect Target{TargetX, 28, 160, 72};
		const auto Open = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, 1.0f);
		EXPECT_FLOAT_EQ(Open.m_NeckRect.w, 0.0f);
		for(const float Progress : {0.96f, 0.85f, 0.7f, 0.5f, 0.05f})
		{
			SCOPED_TRACE(Progress);
			const auto Pose = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, Progress);
			const auto &Neck = Pose.m_NeckRect;
			EXPECT_GT(Neck.w, 0.0f);
			EXPECT_GE(Neck.x, Host.x);
			EXPECT_LE(Neck.x + Neck.w, Host.x + Host.w);
			EXPECT_LT(Neck.y, Host.y + Host.h);
			EXPECT_GT(Neck.y + Neck.h, Pose.m_Rect.y);
			const float MidX = Neck.x + Neck.w * 0.5f;
			EXPECT_GT(MidX, Pose.m_Rect.x);
			EXPECT_LT(MidX, Pose.m_Rect.x + Pose.m_Rect.w);
		}
		const auto End = qm_finish_summary::ClosingLayout(Host, Target, 1.0f, 0.0f);
		EXPECT_FLOAT_EQ(End.m_NeckRect.w, 0.0f);
		EXPECT_FLOAT_EQ(End.m_NeckRect.h, 0.0f);
	}
}

TEST(QmFinishSummaryLayout, ShadeFadesInOnlyWhenClosing)
{
	const CUIRect Host{70, 4, 60, 16};
	const CUIRect Target{20, 28, 160, 72};
	for(const float Start : {0.4f, 0.8f, 1.0f})
	{
		SCOPED_TRACE(Start);
		EXPECT_FLOAT_EQ(qm_finish_summary::Layout(Host, Target, Start).m_TopShade, 0.0f);
		EXPECT_FLOAT_EQ(qm_finish_summary::ClosingLayout(Host, Target, Start, Start).m_TopShade, 0.0f);
		const auto Early = qm_finish_summary::ClosingLayout(Host, Target, Start, Start * 0.9f);
		const auto Attached = qm_finish_summary::ClosingLayout(Host, Target, Start, Start * 0.5f);
		EXPECT_GT(Early.m_TopShade, 0.0f);
		EXPECT_LT(Early.m_TopShade, Attached.m_TopShade);
	}
}

TEST(QmFinishSummaryMotion, MovingTeeTiltsAndStoppingLevelsTheCard)
{
	qm_finish_summary::CCardMotion Motion;
	Motion.Update(1, 0.0, true, 1.0f, {}, 2);
	Motion.Update(1, 6.0, true, 1.0f, {10, -5}, 2);
	EXPECT_GT(Motion.TiltX(), 0.0f);
	EXPECT_GT(Motion.TiltY(), 0.0f);
	Motion.Update(1, 7.0, true, 1.0f, {}, 2);
	EXPECT_NEAR(Motion.TiltX(), 0.0f, 0.001f);
	EXPECT_NEAR(Motion.TiltY(), 0.0f, 0.001f);
}

TEST(QmFinishSummaryMotion, HostReversesFromCurrentShapeWhenDismissedDuringGrowth)
{
	qm_finish_summary::CCardMotion Motion;
	Motion.Update(1, 0.0, true, 0.0f, {}, 2);
	Motion.Update(1, 0.1, true, 0.5f, {}, 2);
	const CUIRect Host{70, 4, 60, 16};
	const CUIRect Before = Motion.HostRect(Host);
	EXPECT_LT(Before.w, Host.w);
	Motion.Update(1, 0.1, false, 0.5f, {}, 2);
	EXPECT_FLOAT_EQ(Motion.HostRect(Host).w, Before.w);
	Motion.Update(1, 0.3, false, 0.3f, {}, 2);
	EXPECT_GT(Motion.HostRect(Host).w, Host.w);
}

TEST(QmFinishSummaryMotion, ClosingExpandsEachHostEdgeByTheSameDistance)
{
	const CUIRect Host{20, 8, 140, 16};
	qm_finish_summary::CCardMotion Motion;
	Motion.Update(1, 0.0, true, 1.0f, {}, 2);
	Motion.Update(1, 0.2, false, 0.5f, {}, 2);
	const CUIRect Expanded = Motion.HostRect(Host);
	const float Outset = Host.y - Expanded.y;
	ASSERT_GT(Outset, 0.0f);
	EXPECT_NEAR(Host.x - Expanded.x, Outset, 0.0001f);
	EXPECT_NEAR(Expanded.x + Expanded.w - (Host.x + Host.w), Outset, 0.0001f);
	EXPECT_NEAR(Expanded.y + Expanded.h - (Host.y + Host.h), Outset, 0.0001f);
}

TEST(QmFinishSummaryMotion, DisablingMotionLevelsTheCardImmediately)
{
	qm_finish_summary::CCardMotion Motion;
	Motion.Update(1, 0.0, true, 0.0f, {}, 2);
	Motion.Update(1, 0.1, true, 0.5f, {-8, 6}, 2);
	ASSERT_LT(Motion.TiltX(), 0.0f);
	ASSERT_LT(Motion.TiltY(), 0.0f);
	Motion.Update(1, 6.0, true, 1.0f, {-8, 6}, 0);
	EXPECT_FLOAT_EQ(Motion.TiltX(), 0.0f);
	EXPECT_FLOAT_EQ(Motion.TiltY(), 0.0f);
	const CUIRect Host{70, 4, 60, 16};
	const CUIRect Rect = Motion.HostRect(Host);
	EXPECT_FLOAT_EQ(Rect.x, Host.x);
	EXPECT_FLOAT_EQ(Rect.y, Host.y);
	EXPECT_FLOAT_EQ(Rect.w, Host.w);
	EXPECT_FLOAT_EQ(Rect.h, Host.h);
}

TEST(QmFinishSummaryIslandMorph, ClearsToBlackThenExpandsWidthThenHeightDownward)
{
	const CUIRect Host{160.0f, 4.0f, 80.0f, 11.2f};
	const CUIRect Target{120.0f, 4.0f, 160.0f, 72.0f};
	qm_finish_summary::CIslandMorph Morph;

	const auto Start = Morph.Update(1, 10.0, true, Host, 5.6f, Target, 2);
	EXPECT_TRUE(Start.m_Active);
	EXPECT_FLOAT_EQ(Start.m_Rect.w, Host.w);
	EXPECT_FLOAT_EQ(Start.m_Rect.h, Host.h);
	EXPECT_FLOAT_EQ(Start.m_BlackMix, 0.0f);
	EXPECT_FLOAT_EQ(Start.m_IslandContentAlpha, 1.0f);
	EXPECT_FALSE(Start.m_WidthExpandStarted);
	EXPECT_FALSE(Start.m_HeightReached);

	// 0.24s 时内容完全清空并渐变到纯黑，宽度刚开始扩展，高度未动
	const auto Cleared = Morph.Update(1, 10.24, true, Host, 5.6f, Target, 2);
	EXPECT_FLOAT_EQ(Cleared.m_BlackMix, 1.0f);
	EXPECT_FLOAT_EQ(Cleared.m_IslandContentAlpha, 0.0f);
	EXPECT_TRUE(Cleared.m_WidthExpandStarted);
	EXPECT_FALSE(Cleared.m_HeightReached);
	EXPECT_FLOAT_EQ(Cleared.m_Rect.h, Host.h);

	// 0.41s 处于扩宽阶段：宽度大于初始岛宽，高度仍保持初始岛高
	const auto MidWidth = Morph.Update(1, 10.41, true, Host, 5.6f, Target, 2);
	EXPECT_GT(MidWidth.m_Rect.w, Host.w);
	EXPECT_LT(MidWidth.m_Rect.w, Target.w);
	EXPECT_FLOAT_EQ(MidWidth.m_Rect.h, Host.h);

	// 0.77s 处于向下扩高阶段：宽度已达目标，顶边不变，高度向下增长
	const auto MidHeight = Morph.Update(1, 10.77, true, Host, 5.6f, Target, 2);
	EXPECT_FLOAT_EQ(MidHeight.m_Rect.w, Target.w);
	EXPECT_FLOAT_EQ(MidHeight.m_Rect.y, Target.y);
	EXPECT_GT(MidHeight.m_Rect.h, Host.h);
	EXPECT_LT(MidHeight.m_Rect.h, Target.h);
	EXPECT_FALSE(MidHeight.m_HeightReached);

	// 0.96s 后到达结算卡最终高度；单帧时长按 0.25s 截断，补一帧推进到终点。
	Morph.Update(1, 11.2, true, Host, 5.6f, Target, 2);
	const auto Done = Morph.Update(1, 11.3, true, Host, 5.6f, Target, 2);
	EXPECT_TRUE(Done.m_HeightReached);
	EXPECT_FLOAT_EQ(Done.m_Rect.x, Target.x);
	EXPECT_FLOAT_EQ(Done.m_Rect.y, Target.y);
	EXPECT_FLOAT_EQ(Done.m_Rect.w, Target.w);
	EXPECT_FLOAT_EQ(Done.m_Rect.h, Target.h);
}

TEST(QmFinishSummaryIslandMorph, ClosingReversesAndReducedMotionSnapsImmediately)
{
	const CUIRect Host{160.0f, 4.0f, 80.0f, 11.2f};
	const CUIRect Target{120.0f, 4.0f, 160.0f, 72.0f};
	qm_finish_summary::CIslandMorph Morph;
	Morph.Update(1, 0.0, true, Host, 5.6f, Target, 2);
	Morph.Update(1, 0.5, true, Host, 5.6f, Target, 2);
	Morph.Update(1, 1.0, true, Host, 5.6f, Target, 2);

	// 关闭先淡内容再缩高再缩宽并恢复主岛元素
	const auto CloseStart = Morph.Update(1, 1.0, false, Host, 5.6f, Target, 2);
	EXPECT_TRUE(CloseStart.m_Closing);
	const auto CloseMid = Morph.Update(1, 1.35, false, Host, 5.6f, Target, 2);
	EXPECT_TRUE(CloseMid.m_Active);
	EXPECT_FLOAT_EQ(CloseMid.m_CardContentAlpha, 0.0f);
	EXPECT_LT(CloseMid.m_Rect.h, Target.h);
	// 单帧时长按 0.25s 截断，补一帧让收回动画跨过 CLOSE_DURATION。
	Morph.Update(1, 1.75, false, Host, 5.6f, Target, 2);
	const auto CloseEnd = Morph.Update(1, 1.85, false, Host, 5.6f, Target, 2);
	EXPECT_FALSE(CloseEnd.m_Active);
	EXPECT_FLOAT_EQ(CloseEnd.m_IslandContentAlpha, 1.0f);

	// 动效等级 0 直接落位最终态
	const auto Snap = Morph.Update(2, 2.0, true, Host, 5.6f, Target, 0);
	EXPECT_TRUE(Snap.m_Active);
	EXPECT_TRUE(Snap.m_HeightReached);
	EXPECT_FLOAT_EQ(Snap.m_Rect.w, Target.w);
	EXPECT_FLOAT_EQ(Snap.m_Rect.h, Target.h);
	EXPECT_FLOAT_EQ(Snap.m_BlackMix, 1.0f);
	EXPECT_FLOAT_EQ(Snap.m_IslandContentAlpha, 0.0f);
}
