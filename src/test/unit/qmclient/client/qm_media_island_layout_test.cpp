// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/QmIslandSwapSlice.h>
#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/tclient/pet.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

TEST(QmHudMediaIslandLayout, LeftWingKeepsTeamAndFrozenTogetherBeforePromotion)
{
	const auto Team = QmHudMediaIslandPlanLeftWing(false, true, true, true, true, true, true);
	EXPECT_TRUE(Team.m_TeamOnLeft);
	EXPECT_TRUE(Team.m_FrozenOnLeft);
	EXPECT_FALSE(Team.m_RecordingOnLeft);
	EXPECT_FALSE(Team.m_MapProgressOnLeft);
	EXPECT_FALSE(Team.m_SignalSplitLeft);
	const auto Frozen = QmHudMediaIslandPlanLeftWing(false, false, true, true, true, true, true);
	EXPECT_TRUE(Frozen.m_FrozenOnLeft);
	EXPECT_FALSE(Frozen.m_RecordingOnLeft);
	const auto Recording = QmHudMediaIslandPlanLeftWing(false, false, false, true, true, true, true);
	EXPECT_TRUE(Recording.m_RecordingOnLeft);
	EXPECT_FALSE(Recording.m_MapProgressOnLeft);
	const auto Map = QmHudMediaIslandPlanLeftWing(false, false, false, false, true, true, true);
	EXPECT_TRUE(Map.m_MapProgressOnLeft);
	EXPECT_FALSE(Map.m_SignalSplitLeft);
	EXPECT_TRUE(QmHudMediaIslandPlanLeftWing(false, false, false, false, false, true, true).m_SignalSplitLeft);
	EXPECT_FALSE(QmHudMediaIslandPlanLeftWing(false, false, false, false, false, true, false).HasNonMediaLeftContent());
	EXPECT_FALSE(QmHudMediaIslandPlanLeftWing(true, false, true, true, true, true, true).HasNonMediaLeftContent());
}

TEST(QmHudMediaIslandLayout, LogoOnlyFillsAnEmptyLeftWingOfAnExistingHeader)
{
	const float Status = 23.0f;
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(true, false, false, 0, Status, 100, 2), Status);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(false, false, false, 0, Status, 100, 2), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(true, true, true, 34, Status, 100, 2), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(true, false, false, 0, 0, 100, 2), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(true, false, false, 0, Status, 28, 2), 0.0f);

	const float Compact = QmHudMediaIslandLogoWidth(true, false, true, 34, 0, 100, 2);
	ASSERT_GT(Compact, 0.0f);
	const auto Anchor = QmHudMediaIslandAnchorTimer(50, 34, Compact, 2);
	EXPECT_FLOAT_EQ(Anchor.m_TimerX + 17, 50.0f);
	EXPECT_GE(Anchor.m_MainX, 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoWidth(true, false, true, 34, 0, 50, 2), 0.0f);
}

TEST(QmHudMediaIslandLayout, BreathingLogoKeepsTextStillAndDropsItBeforeClipping)
{
	const CUIRect Wide{8, 4, 34, 11};
	const double Quarter = ui_token::island_logo::BREATH_SECONDS * 0.25;
	const auto Large = QmHudMediaIslandLogoLayout(Wide, 18, Quarter, 2);
	const auto Small = QmHudMediaIslandLogoLayout(Wide, 18, 3 * Quarter, 2);
	ASSERT_TRUE(Large.m_ShowLabel);
	ASSERT_TRUE(Small.m_ShowLabel);
	EXPECT_GT(Large.m_Icon.w, Small.m_Icon.w);
	EXPECT_GT(Large.m_Alpha, Small.m_Alpha);
	EXPECT_GE(Large.m_Icon.x, Wide.x);
	EXPECT_LE(Large.m_Icon.x + Large.m_Icon.w, Large.m_LabelX);
	EXPECT_LE(Large.m_LabelX + 18, Wide.x + Wide.w);
	EXPECT_FLOAT_EQ(Large.m_LabelX, Small.m_LabelX);

	const CUIRect Narrow{8, 4, 9, 11};
	const auto Icon = QmHudMediaIslandLogoLayout(Narrow, 18, Quarter, 2);
	EXPECT_FALSE(Icon.m_ShowLabel);
	EXPECT_GT(Icon.m_Alpha, 0.0f);
	EXPECT_NEAR(Icon.m_Icon.Center().x, Narrow.Center().x, 0.001f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandLogoLayout({0, 0, 4, 11}, 18, 0, 2).m_Alpha, 0.0f);
	for(int Level : {0, 1})
	{
		const auto Still = QmHudMediaIslandLogoLayout(Wide, 18, Quarter, Level);
		const auto Later = QmHudMediaIslandLogoLayout(Wide, 18, 3 * Quarter, Level);
		EXPECT_FLOAT_EQ(Still.m_Icon.w, Later.m_Icon.w);
		EXPECT_FLOAT_EQ(Still.m_Alpha, Later.m_Alpha);
	}
}

TEST(QmHudMediaIslandLayout, EqualizationOnlyPadsComparableOccupiedWings)
{
	float Left = 12, Right = 20;
	QmHudMediaIslandEqualizeWingWidths(false, false, true, true, Left, Right);
	EXPECT_FLOAT_EQ(Left, 20);
	EXPECT_FLOAT_EQ(Right, 20);
	Right = 14;
	QmHudMediaIslandEqualizeWingWidths(false, false, true, true, Left, Right);
	EXPECT_FLOAT_EQ(Right, 20);
	Right = 75;
	QmHudMediaIslandEqualizeWingWidths(false, false, true, true, Left, Right);
	EXPECT_FLOAT_EQ(Left, 20);
	Right = 15;
	QmHudMediaIslandEqualizeWingWidths(true, true, true, true, Left, Right);
	EXPECT_FLOAT_EQ(Right, 15);
	QmHudMediaIslandEqualizeWingWidths(false, false, true, false, Left, Right);
	EXPECT_FLOAT_EQ(Right, 15);
}

TEST(QmHudMediaIslandLayout, FrozenSummaryStaysCenteredAfterWingEqualization)
{
	float LeftWidth = 14.0f;
	float RightWidth = 30.0f;
	QmHudMediaIslandEqualizeWingWidths(false, false, true, true, LeftWidth, RightWidth);
	ASSERT_FLOAT_EQ(LeftWidth, 30.0f);

	constexpr float Left = 80.0f;
	const float Divider = Left + LeftWidth + 1.0f;
	constexpr float FrozenWidth = 10.0f;
	const auto Layout = QmHudMediaIslandLeftWingLayout(Left, Divider, FrozenWidth, 2.0f, 0.0f);
	ASSERT_TRUE(Layout.m_ShowDetail);
	EXPECT_FALSE(Layout.m_ShowTeam);
	EXPECT_FLOAT_EQ(Layout.m_DetailX - Left, Divider - (Layout.m_DetailX + FrozenWidth));
}

TEST(QmHudMediaIslandLayout, FrozenSummaryAndTeamStayTogetherAsLeftWingExpandsAndCollapses)
{
	constexpr float Divider = 120.0f;
	constexpr float FrozenWidth = 12.0f;
	constexpr float Gap = 2.0f;
	constexpr float TeamWidth = 16.0f;
	for(const float Left : {86.0f, 72.5f, 40.0f, 86.0f})
	{
		const auto Layout = QmHudMediaIslandLeftWingLayout(Left, Divider, FrozenWidth, Gap, TeamWidth);
		ASSERT_TRUE(Layout.m_ShowDetail);
		ASSERT_TRUE(Layout.m_ShowTeam);
		EXPECT_FLOAT_EQ(Layout.m_TeamX - (Layout.m_DetailX + FrozenWidth), Gap);
		EXPECT_FLOAT_EQ(Layout.m_DetailX - Left, Divider - (Layout.m_TeamX + TeamWidth));
	}
}

TEST(QmHudMediaIslandLayout, TeamAloneDoesNotReserveDetailGap)
{
	const auto Layout = QmHudMediaIslandLeftWingLayout(50.0f, 90.0f, 0.0f, 2.0f, 16.0f);
	EXPECT_FALSE(Layout.m_ShowDetail);
	ASSERT_TRUE(Layout.m_ShowTeam);
	EXPECT_FLOAT_EQ(Layout.m_TeamX, 62.0f);
}

TEST(QmHudMediaIslandLayout, SpectatorSwitchKeepsFrozenSummaryCenteredUntilTeamFits)
{
	const auto Narrow = QmHudMediaIslandLeftWingLayout(80.0f, 100.0f, 12.0f, 2.0f, 16.0f);
	ASSERT_TRUE(Narrow.m_ShowDetail);
	EXPECT_FALSE(Narrow.m_ShowTeam);
	EXPECT_FLOAT_EQ(Narrow.m_DetailX, 84.0f);

	const auto Expanded = QmHudMediaIslandLeftWingLayout(70.0f, 100.0f, 12.0f, 2.0f, 16.0f);
	ASSERT_TRUE(Expanded.m_ShowDetail);
	ASSERT_TRUE(Expanded.m_ShowTeam);
	EXPECT_FLOAT_EQ(Expanded.m_DetailX, 70.0f);
	EXPECT_FLOAT_EQ(Expanded.m_TeamX + 16.0f, 100.0f);
}

TEST(QmHudMediaIslandLayout, ExpandedRadiusBlendsAndStopsAtExpandedHeight)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandExpandedRadius(5, 8, 10, 9), 5);
	EXPECT_NEAR(QmHudMediaIslandExpandedRadius(5, 8, 10, 10 + QmHudMediaIslandScaled(11)), 6.5f, 0.001f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandExpandedRadius(5, 8, 10, 60), 8);
}

TEST(QmHudMediaIslandLayout, HeaderCornerInsetKeepsCircularCoverConcentricWithExpandedRadius)
{
	constexpr float BaseHeight = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	constexpr float BaseRadius = BaseHeight * 0.5f;
	constexpr float ExpandedRadius = QmHudMediaIslandScaled(10.8f);
	constexpr float CoverSize = QmHudMediaIslandScaled(12.0f);
	constexpr float PaddingX = QmHudMediaIslandScaled(2.0f);

	EXPECT_FLOAT_EQ(QmHudMediaIslandHeaderCornerInset(BaseRadius, BaseRadius, true), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandHeaderCornerInset(BaseRadius, ExpandedRadius, false), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandTargetHeaderCornerInset(BaseRadius, ExpandedRadius, BaseHeight, BaseHeight, true), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandTargetHeaderCornerInset(BaseRadius, ExpandedRadius, BaseHeight, BaseHeight + QmHudMediaIslandScaled(30.0f), false), 0.0f);

	// 完全展开（如投票卡片）：封面圆心落在 (SurfaceRadius, SurfaceRadius)，与外框左上圆角严格同心。
	const float FullInset = QmHudMediaIslandTargetHeaderCornerInset(BaseRadius, ExpandedRadius, BaseHeight, BaseHeight + QmHudMediaIslandScaled(40.0f), true);
	EXPECT_NEAR(FullInset, ExpandedRadius - BaseRadius, 0.001f);
	const float CoverCenterX = PaddingX + FullInset + CoverSize * 0.5f;
	const float CoverCenterY = FullInset + (BaseHeight - CoverSize) * 0.5f + CoverSize * 0.5f;
	EXPECT_NEAR(CoverCenterX, ExpandedRadius, 0.001f);
	EXPECT_NEAR(CoverCenterY, ExpandedRadius, 0.001f);

	// 半展开高度（如仅地图进度条）：目标内收量与稳态圆角满足不动点一致。
	const float MidBaseHeight = BaseHeight + QmHudMediaIslandScaled(12.0f);
	const float MidInset = QmHudMediaIslandTargetHeaderCornerInset(BaseRadius, ExpandedRadius, BaseHeight, MidBaseHeight, true);
	const float SettledRadius = QmHudMediaIslandExpandedRadius(BaseRadius, ExpandedRadius, BaseHeight, MidBaseHeight + MidInset);
	EXPECT_NEAR(MidInset, QmHudMediaIslandHeaderCornerInset(BaseRadius, SettledRadius, true), 0.002f);
}

TEST(QmHudMediaIslandVote, OmitsEmptyAndDefaultPracticeReasons)
{
	for(const char *pReason : {"", " \t\r\n", "No reason given", "未提供理由"})
		EXPECT_FALSE(QmHudIslandVoteHasReason(pReason, "未提供理由"));
	EXPECT_FALSE(QmHudIslandVoteHasReason(nullptr));
	EXPECT_TRUE(QmHudIslandVoteHasReason("practice the last jump", "未提供理由"));
}

TEST(QmHudMediaIslandVote, StandaloneReclaimsHeaderAndCompactReclaimsRows)
{
	const auto Full = QmHudIslandVoteRows(true, false, false, false, false, 10, 0, 26, 9, 0);
	EXPECT_TRUE(Full.m_Standalone);
	EXPECT_LT(Full.m_VoteTopY, 2);
	EXPECT_FLOAT_EQ(Full.m_TargetIslandHeight, 26 + QmHudMediaIslandScaled(3));
	const auto Compact = QmHudIslandVoteRows(true, false, false, false, false, 10, 0, 26, 9, 1);
	EXPECT_FLOAT_EQ(Compact.m_VoteBlockHeight, 9);
	EXPECT_LT(Compact.m_TargetIslandHeight, Full.m_TargetIslandHeight);
	const auto Header = QmHudIslandVoteRows(true, true, false, true, false, 10, 6, 26, 9, 0);
	EXPECT_FALSE(Header.m_Standalone);
	EXPECT_FLOAT_EQ(Header.m_VoteTopY, 16);
	EXPECT_FLOAT_EQ(Header.m_TargetIslandHeight, 42 + QmHudMediaIslandScaled(2));
	EXPECT_FALSE(QmHudIslandVoteRows(true, false, false, false, true, 10, 0, 26, 9, 1).m_Standalone);
}

TEST(QmHudMediaIslandSwap, WallClockInterpolatesSmoothlyAtHighRefreshAndResyncsOnDrift)
{
	qm_island_swap::SSwapWallClock Clock;
	constexpr int64_t Freq = 1000000;
	constexpr int TickSpeed = 50;
	constexpr int64_t EndTick = 1000;

	// 刚进入 10s 窗口（剩余 10.0s -> Elapsed = 0.0s）
	const float Start = Clock.Advance(7, EndTick, 500, 0.0f, TickSpeed, 2000000, Freq);
	EXPECT_NEAR(Start, 0.0f, 0.0001f);

	// 240Hz 连续渲染帧：同一整数 GameTick=500 内，即使网络 IntraGameTick 有轻微抖动，墙钟仍按精确帧间隔单调推进
	float Prev = Start;
	for(int Frame = 1; Frame <= 4; ++Frame)
	{
		const int64_t Now = 2000000 + Frame * (Freq / 240);
		const float JitteredIntra = Frame == 2 ? 0.10f : 0.25f * Frame;
		const float Cur = Clock.Advance(7, EndTick, 500, JitteredIntra, TickSpeed, Now, Freq);
		EXPECT_GT(Cur, Prev);
		EXPECT_NEAR(Cur, static_cast<float>(Frame) / 240.0f, 0.002f);
		Prev = Cur;
	}

	// 服务端发生明显跳变（例如回放快进 1.5s，超过 0.25s 阈值）时自动重锚定
	const float Resynced = Clock.Advance(7, EndTick, 575, 0.0f, TickSpeed, 2020000, Freq);
	EXPECT_NEAR(Resynced, 1.5f, 0.001f);
}

TEST(QmHudMediaIslandSwap, MergedSliceSpansCollapseSettledSidesWithoutPixelGaps)
{
	const CUIRect Header{120.0f, 0.0f, 92.4f, 11.2f};
	const CScreenRect Screen(vec2(0.0f, 0.0f), vec2(533.3333f, 300.0f));
	const auto Spans = qm_island_swap::BuildMergedSliceSpans(Header, Screen, 1920, 1080, QmHudMediaIslandDesignScale, 4.5f, false, 0.0f, 2);

	// 41 条逻辑列在 4.5s 波峰推进时：左侧已落定区与右侧静止区各自合并为 1 段，整帧总裁剪段远少于逻辑列数
	ASSERT_GE(Spans.m_Count, 2);
	EXPECT_LE(Spans.m_Count, 6);
	EXPECT_EQ(Spans.m_aSpans[0].m_DyPx, Spans.m_aSpans[0].m_FullHeightPx);
	EXPECT_EQ(Spans.m_aSpans[Spans.m_Count - 1].m_DyPx, 0);

	for(int i = 0; i < Spans.m_Count; ++i)
	{
		EXPECT_GT(Spans.m_aSpans[i].WidthPx(), 0);
		EXPECT_GT(Spans.m_aSpans[i].HeightPx(), 0);
		if(i > 0)
			EXPECT_EQ(Spans.m_aSpans[i - 1].m_PxX1, Spans.m_aSpans[i].m_PxX0);
	}
}

TEST(QmHudMediaIslandSwap, ActiveEndcapSliceTightensVerticalClipToCapsuleChord)
{
	const CUIRect Header{120.0f, 0.0f, 92.4f, 11.2f};
	const CScreenRect Screen(vec2(0.0f, 0.0f), vec2(533.3333f, 300.0f));
	const auto Spans = qm_island_swap::BuildMergedSliceSpans(Header, Screen, 1920, 1080, QmHudMediaIslandDesignScale, 0.15f, false, 0.0f, 2);
	ASSERT_GE(Spans.m_Count, 2);
	// 最左侧端头切片正处于滚动中（0 < DyPx < FullHeightPx），其纵向裁剪高度受半圆端头弦高约束
	EXPECT_GT(Spans.m_aSpans[0].m_DyPx, 0);
	EXPECT_LT(Spans.m_aSpans[0].m_DyPx, Spans.m_aSpans[0].m_FullHeightPx);
	EXPECT_LT(Spans.m_aSpans[0].HeightPx(), Spans.m_aSpans[0].m_FullHeightPx);
}

TEST(QmHudMediaIslandSwap, SliceDensityScalesWithTheSurface)
{
	using qm_island_swap::ComputeSliceCount;
	EXPECT_EQ(ComputeSliceCount(5, 1), 14);
	EXPECT_EQ(ComputeSliceCount(100, 1), 31);
	EXPECT_EQ(ComputeSliceCount(50, 0.5f), 31);
	EXPECT_EQ(ComputeSliceCount(350, 1), 64);
}

TEST(QmHudMediaIslandSwap, RollEntersFromLeftAndClosesFromRight)
{
	using qm_island_swap::ComputeSliceRollProgress;
	EXPECT_NEAR(ComputeSliceRollProgress(0, 20, 0.15f, false, 0, 2), 0.5f, 0.0001f);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(19, 20, 9, false, 0, 2), 0);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(19, 20, 10, false, 0, 2), 1);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(0, 20, 10, true, 0.5f, 2), 1);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(19, 20, 10, true, 0.5f, 2), 0);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(0, 20, 10, true, 1, 2), 0);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(19, 20, 0, false, 0, 0), 1);
	EXPECT_FLOAT_EQ(ComputeSliceRollProgress(0, 20, 10, true, 0, 0), 0);
}

TEST(QmHudMediaIslandSwap, DockPulseWaitsForTheLastSlice)
{
	using qm_island_swap::ComputeDockPulse;
	EXPECT_FLOAT_EQ(ComputeDockPulse(9.2f, false, 2), 0);
	EXPECT_NEAR(ComputeDockPulse(9.53f, false, 2), 0.5f, 0.001f);
	EXPECT_FLOAT_EQ(ComputeDockPulse(10, false, 2), 1);
	EXPECT_FLOAT_EQ(ComputeDockPulse(10, true, 2), 0);
	EXPECT_FLOAT_EQ(ComputeDockPulse(10, false, 0), 0);
}

TEST(QmHudMediaIslandLayout, CompactHeightIsAboutFortyPixelsAt1080p)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesignScale, 0.7f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandScaled(16.0f), 11.2f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandScaled(12.0f), 8.4f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandScaled(5.8f), 4.06f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandScaled(3.0f), 2.1f);
	EXPECT_NEAR(QmHudMediaIslandScaled(16.0f) * 1080.0f / 300.0f, 40.32f, 0.001f);
}

TEST(QmHudMediaIslandLayout, MainCapsuleWithoutTimerRequiresContentOrCountdownSatellite)
{
	EXPECT_FALSE(QmHudMediaIslandShouldReserveMainCapsule(false, false, false, false));
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(true, false, false, false));
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(false, true, false, false));
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(false, false, true, false));
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(true, true, true, false));
}

TEST(QmHudMediaIslandLayout, CountdownUsesTimerWithoutReservingEmptyMainCapsule)
{
	EXPECT_FALSE(QmHudMediaIslandShouldReserveMainCapsule(false, false, true, true));
	EXPECT_FALSE(QmHudMediaIslandShouldReserveMainCapsule(false, false, false, true));
}

TEST(QmHudMediaIslandLayout, CountdownKeepsMediaAndTeamContentBesideTimer)
{
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(true, false, true, true));
	EXPECT_TRUE(QmHudMediaIslandShouldReserveMainCapsule(false, true, true, true));
}

TEST(QmHudMediaIslandLayout, MainSectionExpansionKeepsRaceTimerCentered)
{
	for(const float ScreenWidth : {400.0f, 533.3333f, 700.0f})
	{
		SCOPED_TRACE(ScreenWidth);
		for(const float MainWidth : {0.0f, 11.2f, 35.0f, 80.0f, 140.0f})
		{
			SCOPED_TRACE(MainWidth);
			const float Gap = MainWidth > 0.0f ? QmHudMediaIslandScaled(3.0f) : 0.0f;
			const SHudMediaIslandTimerAnchor Anchor = QmHudMediaIslandAnchorTimer(ScreenWidth * 0.5f, 42.0f, MainWidth, Gap);
			EXPECT_NEAR(Anchor.m_TimerX + 21.0f, ScreenWidth * 0.5f, 0.0001f);
			EXPECT_NEAR(Anchor.m_MainX + MainWidth + Gap, Anchor.m_TimerX, 0.0001f);
		}
	}
}

TEST(QmHudMediaIslandLayout, IncomingSwapWidthKeepsTimerTextOnTheSameCenter)
{
	constexpr float CenterX = 266.5f;
	constexpr float TextWidth = 30.0f;
	for(const float TimerWidth : {42.0f, 80.0f, 160.0f, 42.0f})
	{
		SCOPED_TRACE(TimerWidth);
		const SHudMediaIslandTimerAnchor Anchor = QmHudMediaIslandAnchorTimer(CenterX, TimerWidth, 60.0f, 2.1f);
		const float TextX = Anchor.m_TimerX + (TimerWidth - TextWidth) * 0.5f;
		EXPECT_NEAR(TextX, CenterX - TextWidth * 0.5f, 0.0001f);
	}
}

TEST(QmHudMediaIslandLayout, InfoStackMirrorsRowsAroundHorizontalMidlineWithCompactGap)
{
	constexpr float IslandY = 1.0f;
	constexpr float IslandHeight = QmHudMediaIslandScaled(16.0f);
	constexpr float TextHeight = QmHudMediaIslandScaled(4.4f);
	constexpr float TextGap = QmHudMediaIslandScaled(0.8f);
	const SHudMediaIslandInfoStackLayout Layout = QmHudMediaIslandMirroredInfoStack(IslandY, IslandHeight, TextHeight, TextGap);
	const float MidY = IslandY + IslandHeight * 0.5f;

	EXPECT_FLOAT_EQ(MidY - Layout.m_TopCenterY, Layout.m_BottomCenterY - MidY);
	EXPECT_FLOAT_EQ(Layout.m_BottomCenterY - Layout.m_TopCenterY, QmHudMediaIslandScaled(5.2f));
	EXPECT_NEAR(
		(Layout.m_BottomCenterY - TextHeight * 0.5f) - (Layout.m_TopCenterY + TextHeight * 0.5f),
		TextGap,
		0.0001f);
}

TEST(QmHudMediaIslandLayout, ActiveLyricsKeepAFixedViewportWithAnExistingTopRow)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(true, true, false, 0.0f, 72.0f, 300.0f, 10.0f), 92.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(true, true, false, 0.0f, 500.0f, 300.0f, 10.0f), 300.0f);
}

TEST(QmHudMediaIslandLayout, LyricsOnlyUsesFixedTitleAreaWidth)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(true, false, false, 0.0f, 72.0f, 300.0f, 10.0f), 92.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(true, false, false, 0.0f, 500.0f, 100.0f, 10.0f), 100.0f);
}

TEST(QmHudMediaIslandLayout, UtilityBottomContentStillControlsRequestedWidth)
{
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(true, true, true, 45.0f, 72.0f, 300.0f, 10.0f), 92.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandDesiredBottomWidth(false, false, true, 45.0f, 72.0f, 300.0f, 10.0f), 65.0f);
}

TEST(QmHudMediaIslandLayout, FirstIncomingSwapReplacesCheckpointAndLyricsRemainLast)
{
	const SHudMediaIslandSwapRows Rows = QmHudMediaIslandSwapRows(3, true, true);
	EXPECT_EQ(Rows.m_InlineSwapCount, 1);
	EXPECT_EQ(Rows.m_BottomSwapCount, 2);
	EXPECT_EQ(Rows.m_BottomLineCount, 3);
	EXPECT_EQ(Rows.m_LyricsLineIndex, 2);
}

TEST(QmHudMediaIslandLayout, SwapsUseBottomRowsWhenRaceTimerIsUnavailable)
{
	const SHudMediaIslandSwapRows Rows = QmHudMediaIslandSwapRows(3, false, true);
	EXPECT_EQ(Rows.m_InlineSwapCount, 0);
	EXPECT_EQ(Rows.m_BottomSwapCount, 3);
	EXPECT_EQ(Rows.m_BottomLineCount, 4);
	EXPECT_EQ(Rows.m_LyricsLineIndex, 3);
}

TEST(QmHudMediaIslandTimerLayout, SecondaryLinePreservesTenPercentTopMargin)
{
	const SHudMediaIslandTimerRowLayout Layout = QmHudMediaIslandTimerRows(1.0f, 16.0f, true);

	EXPECT_FLOAT_EQ(Layout.m_RaceY, 2.6f);
	EXPECT_FLOAT_EQ(Layout.m_RaceH, 9.6f);
	EXPECT_FLOAT_EQ(Layout.m_CheckpointY, 12.2f);
	EXPECT_FLOAT_EQ(Layout.m_CheckpointH, 4.8f);
}

TEST(QmHudMediaIslandTimerLayout, RaceKeepsTheSameSlotWhenSecondaryLineIsHidden)
{
	for(const float Scale : {QmHudMediaIslandDesignScale, 1.0f, 1.5f})
	{
		SCOPED_TRACE(Scale);
		const float BoxY = 1.0f;
		const float BoxH = 16.0f * Scale;
		const SHudMediaIslandTimerRowLayout WithSecondaryLine = QmHudMediaIslandTimerRows(BoxY, BoxH, true);
		const SHudMediaIslandTimerRowLayout WithoutSecondaryLine = QmHudMediaIslandTimerRows(BoxY, BoxH, false);

		EXPECT_FLOAT_EQ(WithoutSecondaryLine.m_RaceY, WithSecondaryLine.m_RaceY);
		EXPECT_FLOAT_EQ(WithoutSecondaryLine.m_RaceH, WithSecondaryLine.m_RaceH);
		EXPECT_FLOAT_EQ(WithoutSecondaryLine.m_CheckpointH, 0.0f);
	}
}

TEST(QmHudMediaIslandLayout, InfoStackMirrorsRowsAroundTopAnchoredHorizontalMidlineWithCompactGap)
{
	constexpr float IslandY = 0.0f;
	constexpr float IslandHeight = QmHudMediaIslandScaled(16.0f);
	constexpr float TextHeight = QmHudMediaIslandScaled(4.4f);
	constexpr float TextGap = QmHudMediaIslandScaled(0.8f);
	const SHudMediaIslandInfoStackLayout Layout = QmHudMediaIslandMirroredInfoStack(IslandY, IslandHeight, TextHeight, TextGap);
	const float MidY = IslandY + IslandHeight * 0.5f;

	EXPECT_FLOAT_EQ(MidY - Layout.m_TopCenterY, Layout.m_BottomCenterY - MidY);
	EXPECT_FLOAT_EQ(Layout.m_BottomCenterY - Layout.m_TopCenterY, QmHudMediaIslandScaled(5.2f));
	EXPECT_NEAR(
		(Layout.m_BottomCenterY - TextHeight * 0.5f) - (Layout.m_TopCenterY + TextHeight * 0.5f),
		TextGap,
		0.0001f);
}
