#include <game/client/components/qmclient/scoreboard_layout.h>
#include <game/client/components/qmclient/scoreboard_media_controls.h>

#include <gtest/gtest.h>

#include <algorithm>

TEST(QmScoreboardPresentation, SoundInfoStaysHiddenWhenWindowIsTooNarrow)
{
	const CUIRect Screen{0.0f, 0.0f, 133.33334f, 400.0f};
	const CUIRect Anchor{5.0f, 270.0f, 28.0f, 28.0f};
	const CUIRect Info = ScoreboardSoundInfoRect(Screen, Anchor, 170.0f, 35.0f, 0.0f);
	EXPECT_FLOAT_EQ(0.0f, Info.w);
	EXPECT_FLOAT_EQ(0.0f, Info.h);
}

TEST(QmScoreboardPresentation, SoundInfoOpensLeftWhenRightSideHasNoRoom)
{
	const CUIRect Screen{0.0f, 0.0f, 400.0f, 300.0f};
	const CUIRect Anchor{340.0f, 270.0f, 28.0f, 28.0f};
	const CUIRect Info = ScoreboardSoundInfoRect(Screen, Anchor, 170.0f, 35.0f, 0.0f);
	EXPECT_FLOAT_EQ(162.0f, Info.x);
	EXPECT_FLOAT_EQ(260.0f, Info.y);
	EXPECT_FLOAT_EQ(170.0f, Info.w);
	EXPECT_FLOAT_EQ(35.0f, Info.h);
}

TEST(QmScoreboardPresentation, HeaderButtonsKeepEqualHeightsAndUnshrunkLabelSpace)
{
	for(float TextWidth : {20.0f, 40.3f, 60.7f, 130.0f})
	{
		SCOPED_TRACE(TextWidth);
		const CUIRect Slot{0.0f, 20.0f, QmScoreboardHeaderButtonWidth(TextWidth), 40.0f};
		const auto Button = QmScoreboardHeaderButtonRect(Slot);
		const auto Label = ui_token::dropdown::EntryLabelRect(Button, 0.0f, QmScoreboardHeaderFontSize);
		EXPECT_GE(Label.w, TextWidth);
		EXPECT_FLOAT_EQ(Button.h, QmScoreboardHeaderButtonHeight);
		EXPECT_FLOAT_EQ(Button.y + Button.h * 0.5f, Slot.y + Slot.h * 0.5f);
	}
}

TEST(QmScoreboardPresentation, AdjacentTeamsOnlyRoundOuterEnds)
{
	const CUIRect Band{0.0f, 0.0f, 200.0f, 60.0f};
	const auto First = ResolveRoundedSurfacePlan(Band, QmScoreboardTeamBandSurface(TEAM_FLOCK, 50, 16.0f), true);
	const auto Middle = ResolveRoundedSurfacePlan(Band, QmScoreboardTeamBandSurface(1, 100, 16.0f), true);
	const auto Last = ResolveRoundedSurfacePlan(Band, QmScoreboardTeamBandSurface(50, TEAM_FLOCK, 16.0f), true);
	EXPECT_EQ(First.m_CornerRadii, vec4(8.0f, 8.0f, 0.0f, 0.0f));
	EXPECT_EQ(Middle.m_CornerRadii, vec4(0.0f, 0.0f, 0.0f, 0.0f));
	EXPECT_EQ(Last.m_CornerRadii, vec4(0.0f, 0.0f, 8.0f, 8.0f));
}

TEST(QmScoreboardPresentation, BottomPaddingIsReservedOnlyWhenColumnEndsWithATeam)
{
	const float Padding = QmScoreboardTeamBottomPadding(100);
	EXPECT_GT(Padding, 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardTeamBottomPadding(TEAM_FLOCK), 0.0f);
	const auto Metrics = QmScoreboardRowMetrics(400.0f - Padding, 32, 3, 1, false);
	const float Height = ScoreboardRowsHeight(32, 3, 1, Metrics.m_LineHeight, Metrics.m_Spacing,
		Metrics.m_FontSize / 1.5f, minimum(SCOREBOARD_TEAM_MODE_ICON_SIZE, Metrics.m_FontSize));
	EXPECT_LE(Height + Padding, 400.001f);
}

TEST(QmScoreboardPresentation, SelectedTeamRowKeepsTrailingPingClearOfTheCapsule)
{
	// 默认密度行高 30、右侧延迟内边距 10：胶囊不能按圆角半径整体内收，
	// 否则延迟数字会落到胶囊右端半圆弧之外。
	const CUIRect Row{10.0f, 20.0f, 240.0f, 30.0f};
	const auto Highlight = QmScoreboardSelectedRowRect(Row, true);
	const float RightInset = Row.x + Row.w - (Highlight.x + Highlight.w);
	EXPECT_GT(RightInset, 0.0f);
	EXPECT_LT(RightInset, QmScoreboardRowInsetX);
	EXPECT_GE(QmScoreboardRowInsetX - RightInset, ui_token::dropdown::ENTRY_INSET_X_MIN);
	EXPECT_FLOAT_EQ(Highlight.y, Row.y);
	EXPECT_FLOAT_EQ(Highlight.h, Row.h);
	EXPECT_FLOAT_EQ(QmScoreboardSelectedRowRect(Row, false).w, Row.w);
	EXPECT_GE(QmScoreboardSelectedRowRect({Row.x, Row.y, 5.0f, Row.h}, true).w, 0.0f);
}

TEST(QmScoreboardPresentation, NameAndClanWidthsNeverDecreaseAsSpaceGrows)
{
	constexpr float MiddleGap = 5.0f;
	for(const float ClanHeaderWidth : {22.0f, 120.0f})
	{
		SCOPED_TRACE(ClanHeaderWidth);
		SQmScoreboardMiddleColumns Previous{};
		for(int QuarterPixels = 0; QuarterPixels <= 320 * 4; ++QuarterPixels)
		{
			const float AvailableMiddle = QuarterPixels * 0.25f;
			SCOPED_TRACE(AvailableMiddle);
			const auto Columns = QmScoreboardResolveMiddleColumns(AvailableMiddle, 12.0f, ClanHeaderWidth, true, MiddleGap);
			EXPECT_GE(Columns.m_NameLength, Previous.m_NameLength);
			EXPECT_GE(Columns.m_ClanLength, Previous.m_ClanLength);
			EXPECT_LE(Columns.m_NameLength + Columns.m_ClanLength + std::min(MiddleGap, AvailableMiddle), AvailableMiddle + 0.0001f);
			EXPECT_GE(Columns.m_ClanOffsetDelta, Columns.m_NameLength);
			EXPECT_LE(Columns.m_ClanOffsetDelta + Columns.m_ClanLength, AvailableMiddle + 0.0001f);
			Previous = Columns;
		}
	}
}

TEST(QmScoreboardPresentation, TwoColumnsWithStatisticsAndBadgeLeaveRoomForFourClanCharacters)
{
	constexpr float FontSize = 12.0f;
	// 模拟双列扣除统计列、Qm 徽章和其他固定列后的剩余宽度。
	for(const float AvailableMiddle : {128.0f, 145.0f, 160.0f})
	{
		SCOPED_TRACE(AvailableMiddle);
		const auto Columns = QmScoreboardResolveMiddleColumns(AvailableMiddle, FontSize, 22.0f, true);
		EXPECT_GE(Columns.m_ClanLength, 4.0f * FontSize);
		EXPECT_GE(Columns.m_NameLength, 5.5f * FontSize);
	}
}

TEST(QmScoreboardPresentation, HiddenClanLeavesAllAvailableSpaceForName)
{
	const auto Columns = QmScoreboardResolveMiddleColumns(128.0f, 12.0f, 120.0f, false);
	EXPECT_FLOAT_EQ(Columns.m_NameLength, 128.0f);
	EXPECT_FLOAT_EQ(Columns.m_ClanLength, 0.0f);
}

TEST(QmScoreboardPresentation, MiddleColumnsCanCollapseToZero)
{
	for(const float AvailableMiddle : {-1.0f, 0.0f, 2.0f, 5.0f})
	{
		SCOPED_TRACE(AvailableMiddle);
		const auto Columns = QmScoreboardResolveMiddleColumns(AvailableMiddle, 12.0f, 120.0f, true);
		EXPECT_FLOAT_EQ(Columns.m_NameLength, 0.0f);
		EXPECT_FLOAT_EQ(Columns.m_ClanLength, 0.0f);
		EXPECT_GE(Columns.m_ClanOffsetDelta, 0.0f);
		EXPECT_LE(Columns.m_ClanOffsetDelta, std::max(0.0f, AvailableMiddle));
	}
}

TEST(QmScoreboardPresentation, ClanWidthCapCanAccommodateAWiderHeader)
{
	const auto DefaultHeader = QmScoreboardResolveMiddleColumns(320.0f, 12.0f, 22.0f, true);
	const auto WideHeader = QmScoreboardResolveMiddleColumns(320.0f, 12.0f, 120.0f, true);
	EXPECT_FLOAT_EQ(DefaultHeader.m_ClanLength, 90.0f);
	EXPECT_FLOAT_EQ(WideHeader.m_ClanLength, 120.0f);
}

TEST(QmScoreboardPresentation, TimeColumnUsesWholeHoursWidthWhenItIsWider)
{
	EXPECT_FLOAT_EQ(QmScoreboardTimeColumnWidth(64.0f, 40.0f, 15.0f, false), 64.0f);
	EXPECT_FLOAT_EQ(QmScoreboardTimeColumnWidth(64.0f, 40.0f, 20.0f, true), 64.0f);
}

TEST(QmScoreboardPresentation, TimeColumnFitsShortTimesWithEitherFractionPrecision)
{
	// 小数点在 18px 的三字形或 24px 的四字形中都占 6px，RenderTime 将它向左靠拢 2.1px。
	EXPECT_FLOAT_EQ(QmScoreboardTimeColumnWidth(60.0f, 46.0f, 18.0f, false), 61.9f);
	EXPECT_FLOAT_EQ(QmScoreboardTimeColumnWidth(60.0f, 46.0f, 24.0f, true), 67.9f);
}

TEST(QmScoreboardPresentation, PlaytimeAndAxiomCanShowStatisticsWithDdnetPointsDisabled)
{
	EXPECT_EQ(QmScoreboardResolveStatsColumn(false, false, false), EQmScoreboardStatsColumn::NONE);
	EXPECT_EQ(QmScoreboardResolveStatsColumn(false, false, true), EQmScoreboardStatsColumn::POINTS);
	EXPECT_EQ(QmScoreboardResolveStatsColumn(false, true, false), EQmScoreboardStatsColumn::AXIOM);
	EXPECT_EQ(QmScoreboardResolveStatsColumn(false, true, true), EQmScoreboardStatsColumn::AXIOM);
	EXPECT_EQ(QmScoreboardResolveStatsColumn(true, true, false), EQmScoreboardStatsColumn::PLAYTIME);
}

TEST(QmScoreboardPresentation, PanelReservesBadgeAndStatisticsWidthForEachColumn)
{
	constexpr float BrandWidth = 24.0f;
	constexpr float StatsExtraWidth = 58.0f;
	EXPECT_FLOAT_EQ(QmScoreboardPanelBaseWidth(1, BrandWidth, 0.0f), 474.0f);
	EXPECT_FLOAT_EQ(QmScoreboardPanelBaseWidth(2, BrandWidth, 0.0f), 898.0f);
	EXPECT_FLOAT_EQ(QmScoreboardPanelBaseWidth(1, BrandWidth, StatsExtraWidth), 532.0f);
	EXPECT_FLOAT_EQ(QmScoreboardPanelBaseWidth(2, BrandWidth, StatsExtraWidth), 1014.0f);
	EXPECT_FLOAT_EQ(QmScoreboardPanelBaseWidth(3, BrandWidth, StatsExtraWidth), 1096.0f);
}

TEST(QmScoreboardPresentation, ExpandedPanelCanBeClampedToLeaveRoomForMedia)
{
	const CUIRect Screen{0.0f, 0.0f, 1024.0f, 600.0f};
	const float BaseWidth = QmScoreboardPanelBaseWidth(2, 24.0f, 58.0f);
	const float Width = std::min(BaseWidth, QmScoreboardMediaMaxWidth(Screen.w, true));
	ASSERT_LT(Width, BaseWidth);
	const CUIRect Panel{(Screen.w - Width) * 0.5f, 75.0f, Width, 385.0f};
	const CUIRect Rail = QmScoreboardMediaRail(Panel, Screen);
	EXPECT_GE(Rail.x - (Panel.x + Panel.w), QmScoreboardMediaRailGap);
	EXPECT_LE(Rail.x + Rail.w + QmScoreboardMediaRailScreenMargin, Screen.w);
}
