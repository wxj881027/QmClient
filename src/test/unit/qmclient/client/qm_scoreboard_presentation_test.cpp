#include <game/client/QmUi/QmScroll.h>
#include <game/client/components/qmclient/scoreboard_footer.h>
#include <game/client/components/qmclient/scoreboard_layout.h>
#include <game/client/components/qmclient/scoreboard_media_controls.h>
#include <game/client/components/qmclient/scoreboard_scroll.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string_view>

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

TEST(QmScoreboardPresentation, NonScrollingHeaderMovesTheControlsBelowMapAndTimeForTwoAndThreeDigitPlayerCounts)
{
	for(const float CountWidth : {93.0f, 101.0f})
	{
		const auto Header = QmScoreboardResolveHeader({12, 40, 420, 430}, 30, 104, 90, CountWidth, 86, 94, 82);
		EXPECT_GE(Header.m_Title.w, 104.0f);
		EXPECT_LE(Header.m_Title.x + Header.m_Title.w + QmScoreboardTitleGap, Header.m_Score.x);
		EXPECT_FLOAT_EQ(Header.m_Score.w, 90.0f);
		EXPECT_GE(Header.m_Players.y, Header.m_Score.y + Header.m_Score.h);
		EXPECT_FLOAT_EQ(Header.m_Players.w, CountWidth);
		EXPECT_LE(Header.m_Players.x + Header.m_Players.w, Header.m_Scroll.x);
		EXPECT_LE(Header.m_Scroll.x + Header.m_Scroll.w, Header.m_Statistics.x);
		EXPECT_LE(Header.m_Statistics.x + Header.m_Statistics.w, Header.m_Sort.x);
		EXPECT_FLOAT_EQ(Header.m_Sort.y + Header.m_Sort.h, Header.m_Body.y);
		EXPECT_FLOAT_EQ(Header.m_Body.y + Header.m_Body.h, 470.0f);
	}
}

TEST(QmScoreboardPresentation, WideHeaderKeepsOneRowAndDoesNotReserveMissingControls)
{
	const auto Header = QmScoreboardResolveHeader({0, 0, 800, 430}, 30, 100, 90, 0, 0, 94, 82);
	EXPECT_FLOAT_EQ(Header.m_Players.w, 0.0f);
	EXPECT_FLOAT_EQ(Header.m_Scroll.w, 0.0f);
	EXPECT_FLOAT_EQ(Header.m_Sort.y, Header.m_Title.y);
	EXPECT_LE(Header.m_Score.x + Header.m_Score.w, Header.m_Statistics.x);
	EXPECT_FLOAT_EQ(Header.m_Sort.x + Header.m_Sort.w, 800.0f);
	EXPECT_FLOAT_EQ(Header.m_Body.y, 30.0f);
}

TEST(QmScoreboardPresentation, ScrollBestTimeWrapsOnlyWhenTheFullTitleAndControlsNoLongerFit)
{
	const auto Layout = [](float Width, bool ScrollBestTime) {
		return QmScoreboardResolveHeader({12, 40, Width, 415}, 30, 104, 90, 93, 86, 94, 82, ScrollBestTime);
	};
	const auto Wide = Layout(575.0f, true);
	EXPECT_FLOAT_EQ(Wide.m_Title.y, Wide.m_Score.y);
	EXPECT_GE(Wide.m_Title.w, 104.0f);
	EXPECT_LE(Wide.m_Title.x + Wide.m_Title.w + QmScoreboardTitleGap, Wide.m_Score.x);
	EXPECT_LE(Wide.m_Score.x + Wide.m_Score.w, Wide.m_Players.x);
	EXPECT_FLOAT_EQ(Wide.m_Body.y, 70.0f);

	const auto Narrow = Layout(574.5f, true);
	EXPECT_FLOAT_EQ(Narrow.m_Title.x, Narrow.m_Score.x);
	EXPECT_FLOAT_EQ(Narrow.m_Title.y + Narrow.m_Title.h, Narrow.m_Score.y);
	EXPECT_FLOAT_EQ(Narrow.m_Score.w, 90.0f);
	EXPECT_FLOAT_EQ(Narrow.m_Body.y, 100.0f);
	EXPECT_FLOAT_EQ(Layout(574.5f, false).m_Body.y, Wide.m_Body.y);
}

TEST(QmScoreboardPresentation, WrappedBestTimeAndTranslatedControlsStayClearOfTheList)
{
	for(const float Width : {260.5f, 320.0f, 420.0f, 500.25f})
	{
		SCOPED_TRACE(Width);
		const CUIRect Content{12.5f, 40, Width, 415};
		const auto Header = QmScoreboardResolveHeader(Content, 30, 620, 134, 101, 86, 94, 82, true);
		EXPECT_FLOAT_EQ(Header.m_Score.w, 134.0f);
		EXPECT_FLOAT_EQ(Header.m_Title.x, Header.m_Score.x);
		EXPECT_GT(Header.m_Score.y, Header.m_Title.y);
		EXPECT_FLOAT_EQ(Header.m_Players.w, 101.0f);
		EXPECT_FLOAT_EQ(Header.m_Scroll.w, 86.0f);
		EXPECT_FLOAT_EQ(Header.m_Statistics.w, 94.0f);
		EXPECT_FLOAT_EQ(Header.m_Sort.w, 82.0f);
		const CUIRect aSlots[] = {Header.m_Title, Header.m_Score, Header.m_Players, Header.m_Scroll, Header.m_Statistics, Header.m_Sort};
		for(const auto &Slot : aSlots)
		{
			EXPECT_GE(Slot.x, Content.x);
			EXPECT_LE(Slot.x + Slot.w, Content.x + Content.w);
			EXPECT_LE(Slot.y + Slot.h, Header.m_Body.y);
			for(const auto &Other : aSlots)
			{
				if(&Slot != &Other)
					EXPECT_TRUE(Slot.x + Slot.w <= Other.x || Other.x + Other.w <= Slot.x ||
						    Slot.y + Slot.h <= Other.y || Other.y + Other.h <= Slot.y);
			}
		}
		EXPECT_FLOAT_EQ(Header.m_Body.y + Header.m_Body.h, Content.y + Content.h);
	}
}

TEST(QmScoreboardPresentation, ScrollHeaderKeepsPlayerCountBesideMapAndSortBesideTime)
{
	for(const float CountWidth : {93.0f, 101.0f})
	{
		const auto Header = QmScoreboardResolveHeader({12, 40, 420, 415}, 30, 104, 90, CountWidth, 86, 94, 82, true);
		EXPECT_GE(Header.m_Title.w, 104.0f);
		EXPECT_FLOAT_EQ(Header.m_Players.y, Header.m_Title.y);
		EXPECT_GE(Header.m_Players.x, Header.m_Title.x + Header.m_Title.w + QmScoreboardTitleGap);
		EXPECT_FLOAT_EQ(Header.m_Statistics.y, Header.m_Score.y);
		EXPECT_GE(Header.m_Statistics.x, Header.m_Score.x + Header.m_Score.w + QmScoreboardTitleGap);
		EXPECT_FLOAT_EQ(Header.m_Sort.x + Header.m_Sort.w, Header.m_Scroll.x + Header.m_Scroll.w);
		EXPECT_FLOAT_EQ(Header.m_Body.y, Header.m_Score.y + Header.m_Score.h);
	}
}

TEST(QmScoreboardPresentation, HighUiScaleKeepsAFullPlayerRowAboveTheFooter)
{
	for(const float Width : {260.5f, 420.0f})
	{
		SCOPED_TRACE(Width);
		CUIRect Panel{30, 75, Width, QmScoreboardPanelHeight(300, 75, true)};
		const float Bottom = Panel.y + Panel.h;
		auto Header = QmScoreboardResolveHeader(Panel, 30, 620, 134, 101, 86, 94, 82, true);
		QmScoreboardReserveScrollBody(Panel, Header, 22);
		const auto Rows = ScoreboardPlayerRowsRect(Header.m_Body, 22);
		EXPECT_GE(Panel.y, 0.0f);
		EXPECT_FLOAT_EQ(Panel.y, Header.m_Title.y);
		EXPECT_FLOAT_EQ(Panel.y + Panel.h, Bottom);
		EXPECT_GE(Header.m_Title.h, QmScoreboardTitleFontSize);
		EXPECT_GE(Header.m_Score.y, Header.m_Title.y + Header.m_Title.h);
		EXPECT_LE(Header.m_Sort.y + Header.m_Sort.h, Header.m_Body.y + 0.001f);
		EXPECT_GE(Rows.h, SQmScoreboardRowMetrics{}.m_LineHeight);
		EXPECT_LT(Rows.y + Rows.h, Bottom);
	}
}

TEST(QmScoreboardPresentation, BestTimeUsesTheDisplayedDigitsAndFractionPrecision)
{
	const auto Measure = [](float Size, std::string_view Text) {
		if(Text == "1234:56:07")
			return 7.0f * Size;
		if(Text == "05:26")
			return 3.0f * Size;
		if(Text == ".88")
			return 1.5f * Size;
		if(Text == ".881")
			return 2.0f * Size;
		ADD_FAILURE() << Text;
		return 0.0f;
	};
	const int LongTime = 1234 * 3600 + 56 * 60 + 7;
	const auto Long = QmScoreboardFitBestTime(LongTime, 881, true, 300, Measure);
	EXPECT_FLOAT_EQ(Long.m_Width, 140.0f);
	const auto Small = QmScoreboardFitBestTime(LongTime, 881, true, 105, Measure);
	EXPECT_FLOAT_EQ(Small.m_FontSize, 15.0f);
	EXPECT_FLOAT_EQ(Small.m_Width, 105.0f);
	EXPECT_NEAR(QmScoreboardFitBestTime(326, 881, false, 300, Measure).m_Width, 78.55f, 0.001f);
	EXPECT_NEAR(QmScoreboardFitBestTime(326, 881, true, 300, Measure).m_Width, 85.55f, 0.001f);
	EXPECT_FLOAT_EQ(QmScoreboardFitBestTime(326, -1, false, 300, Measure).m_Width, 60.0f);
}

TEST(QmScoreboardPresentation, ShortViewportLeavesTravelForTheScrollThumb)
{
	CScrollRegionParams Params;
	Params.m_SliderMinSize = 42.0f;
	Params.m_ScrollbarMargin = 5.0f;
	QmScoreboardFitScrollThumb(Params, 320.0f);
	EXPECT_FLOAT_EQ(Params.m_SliderMinSize, 42.0f);

	QmScoreboardFitScrollThumb(Params, 20.0f);
	const float Thumb = QmResolveScrollThumbSize(20.0f, 700.0f, 10.0f, Params.m_SliderMinSize);
	EXPECT_GT(Thumb, 0.0f);
	EXPECT_LT(Thumb, 10.0f);
}

TEST(QmScoreboardPresentation, MissingBestTimeRestoresTheViewportAndScrollLimit)
{
	const auto Viewport = [](int Seconds) {
		const auto Time = QmScoreboardFitBestTime(Seconds, 0, false, 400, [](float, const char *) { return 90.0f; });
		const auto Header = QmScoreboardResolveHeader({12, 40, 420, 415}, 30, 44, Time.m_Width, 93, 86, 94, 82, true);
		return ScoreboardPlayerRowsRect(Header.m_Body, 22);
	};
	const auto Wrapped = Viewport(3600);
	const float Height = ScoreboardRowsHeight(35, 0, 0, 20, 0, 8, 12);
	const SQmScrollMetrics Scroll{Wrapped.h, Height};
	for(const int Seconds : {FinishTime::UNSET, FinishTime::NOT_FINISHED_MILLIS})
	{
		const auto Single = Viewport(Seconds);
		EXPECT_FLOAT_EQ(Wrapped.y - Single.y, 30.0f);
		EXPECT_FLOAT_EQ(Wrapped.y + Wrapped.h, Single.y + Single.h);
		const SQmScrollMetrics Restored{Single.h, Height};
		EXPECT_FLOAT_EQ(Scroll.MaxOffset() - Restored.MaxOffset(), 30.0f);
		CQmScrollState State;
		State.SetOffset(Scroll.MaxOffset(), Scroll);
		State.Advance(0.0f, Restored);
		EXPECT_FLOAT_EQ(State.Offset(), Restored.MaxOffset());
	}
}

TEST(QmScoreboardPresentation, LongButtonTranslationsWrapBeforeReachingThePlayerRows)
{
	const auto Header = QmScoreboardResolveHeader({0, 0, 320, 400}, 30, 600, 85, 130, 145, 150, 140);
	EXPECT_LE(Header.m_Title.x + Header.m_Title.w, Header.m_Score.x);
	EXPECT_LE(Header.m_Scroll.y + Header.m_Scroll.h, Header.m_Statistics.y);
	EXPECT_LE(Header.m_Sort.x + Header.m_Sort.w, 320.0f);
	EXPECT_LE(Header.m_Sort.y + Header.m_Sort.h, Header.m_Body.y);
}

TEST(QmScoreboardPresentation, PlayerCountCentersTheIconAndMeasuredLabelAsOneGroup)
{
	for(const float Width : {31.25f, 66.7f, 136.0f})
	{
		const float NaturalWidth = QmScoreboardPlayerCountWidth(Width);
		for(const float SlotWidth : {NaturalWidth, NaturalWidth + 25.0f, NaturalWidth - 15.0f, 16.0f})
		{
			const CUIRect Slot{37.0f, 19.0f, SlotWidth, 40.0f};
			const CUIRect Panel = QmScoreboardHeaderButtonRect(Slot);
			const auto Layout = QmScoreboardPlayerCountLayout(Panel, Width);
			const auto &Icon = Layout.m_Icon;
			const auto &Label = Layout.m_Text;
			EXPECT_NEAR(Icon.x - Panel.x, Panel.x + Panel.w - (Label.x + Label.w), 0.001f);
			EXPECT_FLOAT_EQ(Icon.w, Icon.h);
			EXPECT_FLOAT_EQ(Icon.y + Icon.h * 0.5f, Label.y + Label.h * 0.5f);
			EXPECT_LE(Icon.x + Icon.w, Label.x);
			EXPECT_GE(Icon.x, Panel.x);
			EXPECT_LE(Label.x + Label.w, Panel.x + Panel.w + 0.001f);
			if(SlotWidth >= NaturalWidth)
				EXPECT_FLOAT_EQ(Label.w, Width);
		}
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

TEST(QmScoreboardPresentation, ScrolledTeamBandsKeepPartialRowsAndAntialiasedEdges)
{
	const CUIRect Viewport{50.0f, 120.0f, 400.0f, 320.0f};
	for(float PixelSize : {0.5f, 1.0f, 2.0f})
	{
		SCOPED_TRACE(PixelSize);
		EXPECT_FALSE(QmScoreboardTeamBandVisible(Viewport, 20.0f, 100.0f, PixelSize));
		EXPECT_FALSE(QmScoreboardTeamBandVisible(Viewport, 460.0f, 500.0f, PixelSize));
		EXPECT_TRUE(QmScoreboardTeamBandVisible(Viewport, 20.0f, 120.0f - PixelSize, PixelSize));
		EXPECT_TRUE(QmScoreboardTeamBandVisible(Viewport, 440.0f + PixelSize, 500.0f, PixelSize));
		EXPECT_TRUE(QmScoreboardTeamBandVisible(Viewport, 20.0f, 130.0f, PixelSize));
		EXPECT_TRUE(QmScoreboardTeamBandVisible(Viewport, 430.0f, 500.0f, PixelSize));
		EXPECT_TRUE(QmScoreboardTeamBandVisible(Viewport, 20.0f, 500.0f, PixelSize));
	}
}

TEST(QmScoreboardPresentation, BottomPaddingIsReservedOnlyWhenColumnEndsWithATeam)
{
	const float Padding = QmScoreboardTeamBottomPadding(100);
	EXPECT_GT(Padding, 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardTeamBottomPadding(TEAM_FLOCK), 0.0f);
	const auto Metrics = QmScoreboardRowMetrics(400.0f - Padding, 32, 3, 1, false);
	const float Height = ScoreboardRowsHeight(32, 3, 1, Metrics.m_LineHeight, Metrics.m_Spacing,
		Metrics.m_FontSize / 1.5f, std::min(SCOREBOARD_TEAM_MODE_ICON_SIZE, Metrics.m_FontSize));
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

TEST(QmScoreboardPresentation, ExpandedPanelNoLongerReservesSideRoomForMedia)
{
	const CUIRect Screen{0.0f, 0.0f, 1024.0f, 600.0f};
	const float BaseWidth = QmScoreboardPanelBaseWidth(2, 24.0f, 58.0f);
	const float Width = std::min(BaseWidth, QmScoreboardMaxPanelWidth(Screen.w, false));
	EXPECT_FLOAT_EQ(Width, BaseWidth);
	EXPECT_FLOAT_EQ(QmScoreboardMaxPanelWidth(Screen.w, false), Screen.w - 10.0f);
}

TEST(QmScoreboardPresentation, SoundMuteBarAnchorsAndClipsAtPanelEdgeNotInsetContent)
{
	// 内容区左右各内缩一档面板圆角；静音列若挂在内容区左缘，按钮和裁剪线都会落进面板。
	const CUIRect Screen{0.0f, 0.0f, 1066.67f, 600.0f};
	const CUIRect Panel{267.0f, 75.0f, 532.0f, 415.0f};
	const CUIRect Content{Panel.x + ui_token::radius::CARD, Panel.y, Panel.w - 2.0f * ui_token::radius::CARD, Panel.h};

	const auto InsetLayout = QmScoreboardResolveSoundMuteBarLayout(Content, Screen, 9);
	EXPECT_GT(InsetLayout.m_ColumnX + QmScoreboardSoundMuteButtonSize, Panel.x);
	EXPECT_GT(InsetLayout.m_ClipRect.x + InsetLayout.m_ClipRect.w, Panel.x);

	const auto PanelLayout = QmScoreboardResolveSoundMuteBarLayout(Panel, Screen, 9);
	ASSERT_TRUE(PanelLayout.m_HasSpace);
	EXPECT_FLOAT_EQ(PanelLayout.m_ClipRect.x, Screen.x);
	EXPECT_FLOAT_EQ(PanelLayout.m_ClipRect.x + PanelLayout.m_ClipRect.w, Panel.x);
	EXPECT_FLOAT_EQ(Panel.x - (PanelLayout.m_ColumnX + QmScoreboardSoundMuteButtonSize), QmScoreboardSoundMutePanelGap);
	EXPECT_GE(PanelLayout.m_ColumnX, Screen.x + QmScoreboardSoundMuteScreenMargin);
}

TEST(QmScoreboardPresentation, SoundMuteBarFitsWithoutClippingAcrossDesktopViewports)
{
	const float BaseWideWidth = QmScoreboardPanelBaseWidth(2, 24.0f, 58.0f);
	for(const float ScreenWidth : {400.0f, 800.0f, 960.0f, 1066.67f, 1422.22f})
	{
		SCOPED_TRACE(ScreenWidth);
		const CUIRect Screen{0.0f, 0.0f, ScreenWidth, 600.0f};
		const float MaxWidth = QmScoreboardMaxPanelWidth(Screen.w, true);
		const float Width = std::min(BaseWideWidth, MaxWidth);
		const CUIRect Panel{(Screen.w - Width) * 0.5f, 75.0f, Width, 415.0f};
		const auto Layout = QmScoreboardResolveSoundMuteBarLayout(Panel, Screen, 9);
		ASSERT_TRUE(Layout.m_HasSpace);
		EXPECT_GE(Layout.m_ColumnX, Screen.x + QmScoreboardSoundMuteScreenMargin - 0.001f);
		EXPECT_FLOAT_EQ(Panel.x - (Layout.m_ColumnX + QmScoreboardSoundMuteButtonSize), QmScoreboardSoundMutePanelGap);
		EXPECT_FLOAT_EQ(Layout.m_ClipRect.x + Layout.m_ClipRect.w, Panel.x);
	}
}

TEST(QmScoreboardPresentation, SoundMuteBarDisablesSpaceWhenPanelReachesScreenLeft)
{
	const CUIRect Screen{20.0f, 0.0f, 400.0f, 600.0f};
	for(const float PanelX : {20.0f, 10.0f})
	{
		SCOPED_TRACE(PanelX);
		const CUIRect Panel{PanelX, 75.0f, 380.0f, 415.0f};
		const auto Layout = QmScoreboardResolveSoundMuteBarLayout(Panel, Screen, 9);
		EXPECT_FALSE(Layout.m_HasSpace);
		EXPECT_FLOAT_EQ(Layout.m_ClipRect.w, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_ColumnX, Screen.x);
		EXPECT_FLOAT_EQ(Layout.m_ActivationLeft, Screen.x);
	}
}

TEST(QmScoreboardPresentation, SoundMuteBarHonorsNonZeroScreenOrigin)
{
	const CUIRect Screen{20.0f, 10.0f, 600.0f, 500.0f};
	const CUIRect TightPanel{40.0f, 75.0f, 560.0f, 380.0f};
	const auto Tight = QmScoreboardResolveSoundMuteBarLayout(TightPanel, Screen, 9);
	ASSERT_TRUE(Tight.m_HasSpace);
	EXPECT_FLOAT_EQ(Tight.m_ClipRect.x, Screen.x);
	EXPECT_FLOAT_EQ(Tight.m_ClipRect.w, 20.0f);
	EXPECT_FLOAT_EQ(Tight.m_ColumnX, Screen.x);
	EXPECT_FLOAT_EQ(Tight.m_ActivationLeft, Screen.x);

	const CUIRect RoomyPanel{120.0f, 75.0f, 400.0f, 380.0f};
	const auto Roomy = QmScoreboardResolveSoundMuteBarLayout(RoomyPanel, Screen, 9);
	ASSERT_TRUE(Roomy.m_HasSpace);
	EXPECT_FLOAT_EQ(Roomy.m_ClipRect.x, Screen.x);
	EXPECT_FLOAT_EQ(Roomy.m_ClipRect.w, 100.0f);
	EXPECT_FLOAT_EQ(Roomy.m_ColumnX, RoomyPanel.x - QmScoreboardSoundMuteButtonSize - QmScoreboardSoundMutePanelGap);
	EXPECT_FLOAT_EQ(Roomy.m_ActivationLeft, RoomyPanel.x - QmScoreboardSoundMuteActivationWidth);
}

TEST(QmScoreboardPresentation, FractionalColumnsStayInsideEachViewportAndKeepTheTeamGap)
{
	const CUIRect Panel{21.125f, 48.25f, 845.5f, 360.5f};
	const auto [Red, Blue] = QmScoreboardColumns<2>(Panel, 7.5f);
	EXPECT_FLOAT_EQ(Red.x, Panel.x);
	EXPECT_FLOAT_EQ(Red.w, 419.0f);
	EXPECT_FLOAT_EQ(Blue.w, Red.w);
	EXPECT_FLOAT_EQ(Blue.x, Red.x + Red.w + 7.5f);
	EXPECT_FLOAT_EQ(Blue.x + Blue.w, Panel.x + Panel.w);

	const auto aColumns = QmScoreboardColumns<3>(Panel);
	EXPECT_FLOAT_EQ(aColumns[0].w, aColumns[2].w);
	EXPECT_FLOAT_EQ(aColumns[1].x, aColumns[0].x + aColumns[0].w);
	EXPECT_FLOAT_EQ(aColumns[2].x, aColumns[1].x + aColumns[1].w);
	EXPECT_FLOAT_EQ(aColumns[2].x + aColumns[2].w, Panel.x + Panel.w);
	EXPECT_FLOAT_EQ(aColumns[2].h, Panel.h);
	const auto aSmall = QmScoreboardColumns<2>({10, 20, 6, 0}, 7.5f);
	EXPECT_FLOAT_EQ(aSmall[1].w, 0.0f);
	EXPECT_FLOAT_EQ(aSmall[1].x, 17.5f);
}

TEST(QmScoreboardPresentation, TeamControlsPreserveTranslatedButtonWidthsWhenTitleRunsOutOfSpace)
{
	const CUIRect Header{120.5f, 41.5f, 190.0f, 30.0f};
	const auto Online = QmScoreboardTeamControls(Header, 80.0f, 130.0f);
	EXPECT_FLOAT_EQ(Online.m_Title.w, 0.0f);
	EXPECT_FLOAT_EQ(Online.m_Players.x, Header.x);
	EXPECT_FLOAT_EQ(Online.m_Players.w, 80.0f);
	EXPECT_FLOAT_EQ(Online.m_Sort.x, Header.x + 80.0f);
	EXPECT_FLOAT_EQ(Online.m_Sort.w, 130.0f);
	const auto Demo = QmScoreboardTeamControls(Header, 0.0f, 130.0f);
	EXPECT_FLOAT_EQ(Demo.m_Title.w, 60.0f);
	EXPECT_FLOAT_EQ(Demo.m_Sort.x, Header.x + 60.0f);
	const auto Blue = QmScoreboardTeamTitle(Demo.m_Title, 84.0f, true);
	EXPECT_FLOAT_EQ(Blue.m_Title.w, 0.0f);
	EXPECT_FLOAT_EQ(Blue.m_Score.x, Header.x);
	EXPECT_FLOAT_EQ(Blue.m_Title.x, Header.x + 89.0f);
	const auto Red = QmScoreboardTeamTitle(Header, 84.0f, false);
	EXPECT_FLOAT_EQ(Red.m_Title.w, 101.0f);
	EXPECT_FLOAT_EQ(Red.m_Score.x + Red.m_Score.w, Header.x + Header.w);
}

TEST(QmScoreboardPresentation, ScrollAndColumnEdgesShareRowExtentsWithContiguousTeamBands)
{
	CScoreboardPlayerRowPlan Plan;
	Plan.Begin();
	Plan.Add(1, TEAM_FLOCK, false, false, 0);
	Plan.Add(2, 4, false, false, 0);
	Plan.Add(3, 4, false, true, CHARACTERFLAG_PRACTICE_MODE);
	Plan.Add(4, 5, false, true, 0);
	Plan.Finish({}, [](int) { return false; });

	CScoreboardColumnLayout Layout;
	CScoreboardColumnLayout::SSettings Settings{12.5f, 20.0f, 0.0f, 8.0f, 12.0f, 5.0f};
	ASSERT_TRUE(Layout.Prepare(Plan, TEAM_GAME, 0, 4, Settings));
	ASSERT_EQ(Layout.Bands().size(), 2u);
	EXPECT_FLOAT_EQ(Layout.Row(1).m_Y, 32.5f);
	EXPECT_FLOAT_EQ(Layout.Row(2).m_Height, 32.0f);
	EXPECT_FLOAT_EQ(Layout.Row(3).m_Y, 84.5f);
	EXPECT_FLOAT_EQ(Layout.Row(3).m_Height, 33.0f);
	EXPECT_FLOAT_EQ(Layout.Bands()[0].m_Y, Layout.Row(1).m_Y);
	EXPECT_FLOAT_EQ(Layout.Bands()[0].m_Height, 52.0f);
	EXPECT_EQ(Layout.Bands()[0].m_Next, 5);
	EXPECT_EQ(Layout.Bands()[1].m_Previous, 4);
	EXPECT_FLOAT_EQ(Layout.Bands()[1].m_Height, Layout.Row(3).m_Height);
	EXPECT_FALSE(Layout.Prepare(Plan, TEAM_GAME, 0, 4, Settings));

	Settings.m_Y = -25.25f;
	ASSERT_TRUE(Layout.Prepare(Plan, TEAM_GAME, 0, 4, Settings));
	EXPECT_FLOAT_EQ(Layout.Bands()[0].m_Y, -5.25f);
	EXPECT_FLOAT_EQ(Layout.Row(2).m_Y, 14.75f);
	ASSERT_TRUE(Layout.Prepare(Plan, TEAM_GAME, 2, 3, Settings));
	ASSERT_EQ(Layout.Bands().size(), 1u);
	EXPECT_FLOAT_EQ(Layout.Row(2).m_Y, -25.25f);
	EXPECT_FLOAT_EQ(Layout.Bands()[0].m_Height, 37.0f);
	EXPECT_EQ(Layout.Bands()[0].m_Previous, TEAM_FLOCK);
	EXPECT_EQ(Layout.Bands()[0].m_Next, TEAM_FLOCK);
}

TEST(QmScoreboardPresentation, DifferentTeamPlansWithSameRevisionNeverShareBands)
{
	CScoreboardPlayerRowPlan Red, Blue;
	Red.Begin();
	Red.Add(1, 3, false, false, 0);
	Red.Finish({}, [](int) { return false; });
	Blue.Begin();
	Blue.Add(2, 8, false, false, 0);
	Blue.Finish({}, [](int) { return false; });
	ASSERT_EQ(Red.LayoutRevision(), Blue.LayoutRevision());
	CScoreboardColumnLayout Layout;
	CScoreboardColumnLayout::SSettings Settings{50.0f, 20.0f, 0.0f, 8.0f, 12.0f, 0.0f};
	Layout.Prepare(Red, TEAM_RED, 0, 1, Settings);
	ASSERT_EQ(Layout.Bands().size(), 1u);
	EXPECT_EQ(Layout.Bands()[0].m_Team, 3);
	ASSERT_TRUE(Layout.Prepare(Blue, TEAM_BLUE, 0, 1, Settings));
	ASSERT_EQ(Layout.Bands().size(), 1u);
	EXPECT_EQ(Layout.Bands()[0].m_Team, 8);
	Settings.m_LineHeight = 16.0f;
	ASSERT_TRUE(Layout.Prepare(Blue, TEAM_BLUE, 0, 1, Settings));
	EXPECT_FLOAT_EQ(Layout.Row(0).m_Height, 24.0f);
	ASSERT_TRUE(Layout.Prepare(Blue, TEAM_BLUE, 0, 0, Settings));
	EXPECT_TRUE(Layout.Bands().empty());
}
