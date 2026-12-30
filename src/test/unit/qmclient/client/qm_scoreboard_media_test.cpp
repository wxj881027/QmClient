#include <game/client/components/qmclient/scoreboard_media_controls.h>

#include <gtest/gtest.h>

TEST(QmScoreboardMedia, CardWidthClampsToFooterAndMaximum)
{
	EXPECT_FLOAT_EQ(QmScoreboardMediaCardWidth(300.0f), 300.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaCardWidth(900.0f), QmScoreboardMediaCardMaxWidth);
	EXPECT_FLOAT_EQ(QmScoreboardMediaCardWidth(-10.0f), 0.0f);
}

TEST(QmScoreboardMedia, CardLayoutKeepsEveryChildInsideAcrossWidths)
{
	const CUIRect Card{100.0f, 50.0f, 520.0f, QmScoreboardMediaCardHeight};
	for(const float Width : {220.0f, 300.0f, 420.0f, 520.0f})
	{
		SCOPED_TRACE(Width);
		CUIRect Sized = Card;
		Sized.w = Width;
		const auto Layout = QmScoreboardMediaCardLayout(Sized);
		const auto Inside = [&](const CUIRect &Rect) {
			EXPECT_GE(Rect.x, Sized.x - 0.001f);
			EXPECT_LE(Rect.x + Rect.w, Sized.x + Sized.w + 0.001f);
			EXPECT_GE(Rect.y, Sized.y - 0.001f);
			EXPECT_LE(Rect.y + Rect.h, Sized.y + Sized.h + 0.001f);
		};
		Inside(Layout.m_Cover);
		Inside(Layout.m_Title);
		for(const auto &Button : Layout.m_aTransport)
			Inside(Button);
		Inside(Layout.m_ProgressHit);
		Inside(Layout.m_ProgressTrack);
		if(Layout.m_ShowTime)
			Inside(Layout.m_TimeLabel);
		if(Layout.m_ShowVolume)
		{
			Inside(Layout.m_VolumeHit);
			Inside(Layout.m_VolumeTrack);
			Inside(Layout.m_VolumeLabel);
		}
		// 标题和进度区都在封面右侧，不压到封面。
		EXPECT_GE(Layout.m_Title.x, Layout.m_Cover.x + Layout.m_Cover.w);
		EXPECT_GE(Layout.m_ProgressHit.x, Layout.m_Cover.x + Layout.m_Cover.w);
	}
}

TEST(QmScoreboardMedia, WideCardShowsTimesAndVolume)
{
	const CUIRect Card{0.0f, 0.0f, QmScoreboardMediaCardMaxWidth, QmScoreboardMediaCardHeight};
	const auto Layout = QmScoreboardMediaCardLayout(Card);
	EXPECT_TRUE(Layout.m_ShowTime);
	EXPECT_TRUE(Layout.m_ShowVolume);
	// 时间合并在进度条左侧，音量文字在音量条左侧。
	EXPECT_GT(Layout.m_TimeLabel.w, 0.0f);
	EXPECT_LT(Layout.m_TimeLabel.x + Layout.m_TimeLabel.w, Layout.m_ProgressTrack.x);
	EXPECT_LT(Layout.m_VolumeLabel.x + Layout.m_VolumeLabel.w, Layout.m_VolumeTrack.x);
	EXPECT_GT(Layout.m_aTransport[2].x, Layout.m_aTransport[0].x);
	// 进度区与音量区之间保留独立间隔。
	EXPECT_GE(Layout.m_VolumeHit.x - (Layout.m_ProgressTrack.x + Layout.m_ProgressTrack.w), 15.0f);
}

TEST(QmScoreboardMedia, RightControlsClearPillCorner)
{
	const CUIRect Card{0.0f, 0.0f, QmScoreboardMediaCardMaxWidth, QmScoreboardMediaCardHeight};
	const auto Layout = QmScoreboardMediaCardLayout(Card);
	// 上排最右按钮与右下音量条都要按半圆角收进，不能只留直边的 8px。
	EXPECT_LE(Layout.m_aTransport[2].x + Layout.m_aTransport[2].w, Card.x + Card.w - 15.0f);
	EXPECT_LE(Layout.m_VolumeTrack.x + Layout.m_VolumeTrack.w, Card.x + Card.w - 15.0f);
	EXPECT_LE(Layout.m_aTransport[2].x + Layout.m_aTransport[2].w, Layout.m_VolumeTrack.x + Layout.m_VolumeTrack.w);
}

TEST(QmScoreboardMedia, CurrentTimeWidthChangeOnlyMovesCurrentContainer)
{
	const CUIRect Area{0.0f, 10.0f, 72.0f, 16.0f};
	const auto Narrow = QmScoreboardMediaTimeRects(Area, 18.0f, 26.0f);
	const auto Wide = QmScoreboardMediaTimeRects(Area, 22.0f, 26.0f);
	// 斜杠与总时长所在盒保持不动，且紧贴进度条左侧；当前时间单独成盒向左伸缩。
	EXPECT_FLOAT_EQ(Narrow.m_Rest.x, Wide.m_Rest.x);
	EXPECT_FLOAT_EQ(Narrow.m_Rest.w, Wide.m_Rest.w);
	EXPECT_FLOAT_EQ(Narrow.m_Rest.x + Narrow.m_Rest.w, Area.x + Area.w);
	EXPECT_FLOAT_EQ(Narrow.m_Current.x + Narrow.m_Current.w, Narrow.m_Rest.x);
	EXPECT_FLOAT_EQ(Wide.m_Current.x + Wide.m_Current.w, Wide.m_Rest.x);
	EXPECT_LT(Wide.m_Current.x, Narrow.m_Current.x);
	// 当前时间盒不会越过时间区左缘。
	const auto Overflow = QmScoreboardMediaTimeRects(Area, 80.0f, 26.0f);
	EXPECT_FLOAT_EQ(Overflow.m_Current.x, Area.x);
}

TEST(QmScoreboardMedia, TitleWidthLeavesRoomForLyricOnTheRight)
{
	// 无歌词时标题占自然宽度；有歌词且标题较短时不抢占空间。
	EXPECT_FLOAT_EQ(QmScoreboardMediaTitleWidth(80.0f, 300.0f, false), 80.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaTitleWidth(80.0f, 300.0f, true), 80.0f);
	// 标题过长时为歌词至少保留「间隔 + 最小歌词宽度」。
	EXPECT_FLOAT_EQ(QmScoreboardMediaTitleWidth(400.0f, 300.0f, true),
		300.0f - QmScoreboardMediaMinLyricWidth - QmScoreboardMediaLyricGap);
	// 行宽不足以同时容纳时仍让标题占满，歌词直接不显示。
	EXPECT_FLOAT_EQ(QmScoreboardMediaTitleWidth(10.0f, 50.0f, true), 50.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaTitleWidth(10.0f, 0.0f, true), 0.0f);
}

TEST(QmScoreboardMedia, VolumeMapsLeftToZeroRightToMaximum)
{
	const CUIRect Track{10.0f, 20.0f, 100.0f, 4.0f};
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(10.0f, Track), 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(60.0f, Track), 0.5f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(110.0f, Track), 1.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(-20.0f, Track), 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(200.0f, Track), 1.0f);
}

TEST(QmScoreboardMedia, SeekMapsTrackToDurationAndClampsEnds)
{
	const CUIRect Track{0.0f, 0.0f, 200.0f, 4.0f};
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(0.0f, Track, 180000), 0);
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(100.0f, Track, 180000), 90000);
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(200.0f, Track, 180000), 180000);
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(-50.0f, Track, 180000), 0);
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(500.0f, Track, 180000), 180000);
	EXPECT_EQ(QmScoreboardMediaSeekMsAt(100.0f, Track, 0), 0);
}

TEST(QmScoreboardMedia, WheelStepsOnePercentagePointAndStopsAtEnds)
{
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.5f, 1.0f), 0.51f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.5f, -1.0f), 0.49f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(1.0f, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.0f, -1.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.5f, 0.0f), 0.5f);
}

TEST(QmScoreboardMedia, InterpolatedPositionAdvancesWhilePlayingAndClamps)
{
	constexpr int64_t Frequency = 1000;
	EXPECT_EQ(QmScoreboardMediaInterpolatedPositionMs(1000, 5000, 1.0, true, 5500, Frequency, 60000), 1500);
	EXPECT_EQ(QmScoreboardMediaInterpolatedPositionMs(1000, 5000, 2.0, true, 5500, Frequency, 60000), 2000);
	EXPECT_EQ(QmScoreboardMediaInterpolatedPositionMs(1000, 5000, 1.0, false, 9000, Frequency, 60000), 1000);
	EXPECT_EQ(QmScoreboardMediaInterpolatedPositionMs(59900, 5000, 1.0, true, 6000, Frequency, 60000), 60000);
	EXPECT_EQ(QmScoreboardMediaInterpolatedPositionMs(0, 0, 1.0, true, 9000, Frequency, 60000), 0);
}
