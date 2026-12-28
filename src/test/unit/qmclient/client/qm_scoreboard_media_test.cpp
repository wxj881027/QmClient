#include <game/client/components/qmclient/scoreboard_media_controls.h>

#include <gtest/gtest.h>

TEST(QmScoreboardMedia, RightRailFitsNarrowAndWideScreens)
{
	for(const float Width : {400.0f, 710.0f, 1066.0f})
	{
		const float BoardWidth = QmScoreboardMediaMaxWidth(Width, true);
		const CUIRect Board{(Width - BoardWidth) * 0.5f, 75.0f, BoardWidth, 385.0f};
		const CUIRect Rail = QmScoreboardMediaRail(Board, {0.0f, 0.0f, Width, 600.0f});
		EXPECT_FLOAT_EQ(Rail.x - (Board.x + Board.w), QmScoreboardMediaRailGap);
		EXPECT_LE(Rail.x + Rail.w + QmScoreboardMediaRailScreenMargin, Width + 0.001f);
		EXPECT_GE(Rail.y, Board.y);
		EXPECT_LE(Rail.y + Rail.h, Board.y + Board.h);
	}
}

TEST(QmScoreboardMedia, RailAnchorsToPanelNotItsInsetContent)
{
	// 内容区左右各内缩一档面板圆角；媒体条若挂在内容区右缘会压进面板。
	const CUIRect Panel{300.0f, 75.0f, 860.0f, 385.0f};
	const CUIRect Content{Panel.x + ui_token::radius::CARD, Panel.y, Panel.w - 2.0f * ui_token::radius::CARD, Panel.h};
	const CUIRect Screen{0.0f, 0.0f, 1460.0f, 600.0f};
	EXPECT_LT(QmScoreboardMediaRail(Content, Screen).x, Panel.x + Panel.w);
	EXPECT_GE(QmScoreboardMediaRail(Panel, Screen).x, Panel.x + Panel.w);
}

TEST(QmScoreboardMedia, VolumeTrackMapsTopToMaximumAndClampsDrag)
{
	const CUIRect Track{10.0f, 20.0f, 4.0f, 100.0f};
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(20.0f, Track), 1.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(70.0f, Track), 0.5f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(120.0f, Track), 0.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(-20.0f, Track), 1.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaVolumeAt(200.0f, Track), 0.0f);
}

TEST(QmScoreboardMedia, LargeUiScaleKeepsWholeVolumeControlOnScreen)
{
	const CUIRect Screen{0.0f, 0.0f, 400.0f, 300.0f};
	const CUIRect Board{38.0f, 75.0f, 324.0f, 385.0f};
	const CUIRect Rail = QmScoreboardMediaRail(Board, Screen);
	EXPECT_GE(Rail.y, Screen.y);
	EXPECT_LE(Rail.y + Rail.h, Screen.y + Screen.h);
}

TEST(QmScoreboardMedia, PercentageSitsAboveTrackAndBothEndpointsAreDraggable)
{
	const CUIRect Rail{310.0f, 42.0f, QmScoreboardMediaRailWidth, QmScoreboardMediaRailHeight};
	const auto Layout = QmScoreboardVolumeLayout(Rail);
	EXPECT_GE(Layout.m_Label.y, Layout.m_Area.y);
	EXPECT_LE(Layout.m_Label.y + Layout.m_Label.h, Layout.m_Hit.y);
	EXPECT_LT(Layout.m_Hit.y, Layout.m_Track.y);
	EXPECT_GT(Layout.m_Hit.y + Layout.m_Hit.h, Layout.m_Track.y + Layout.m_Track.h);
	EXPECT_LE(Layout.m_Hit.y + Layout.m_Hit.h, Rail.y + Rail.h);
	for(const float Volume : {0.0f, 0.01f, 0.37f, 0.5f, 0.99f, 1.0f})
	{
		const auto Scale = QmScoreboardVolumeScale(Layout.m_Track, Volume, 1.0f, true);
		const auto &Marker = Scale.m_Marker;
		EXPECT_NEAR(QmScoreboardMediaVolumeAt(Marker.Center().y, Layout.m_Track), Volume, 0.00001f);
		EXPECT_GE(Marker.x, Rail.x);
		EXPECT_LE(Marker.x + Marker.w, Rail.x + Rail.w);
		EXPECT_GE(Marker.y, Layout.m_Hit.y);
		EXPECT_LE(Marker.y + Marker.h, Layout.m_Hit.y + Layout.m_Hit.h);
	}
}

TEST(QmScoreboardMedia, TicksLightFromBottomAndRiseAroundOneMarker)
{
	const CUIRect Track{0.0f, 8.0f, QmScoreboardMediaRailWidth, 88.0f};
	const auto Scale = QmScoreboardVolumeScale(Track, 0.5f, 0.0f, true);
	const auto &Ticks = Scale.m_aTicks;
	const auto Middle = Ticks.size() / 2;
	EXPECT_GT(Ticks.front().m_Rect.y, Ticks.back().m_Rect.y);
	EXPECT_GT(Ticks.front().m_Alpha, Ticks.back().m_Alpha);
	EXPECT_FLOAT_EQ(Ticks[Middle].m_Alpha, 0.0f);
	EXPECT_GT(Ticks[Middle - 1].m_Rect.w, Ticks.front().m_Rect.w);
	EXPECT_FLOAT_EQ(Ticks[Middle - 1].m_Rect.w, Ticks[Middle + 1].m_Rect.w);
	EXPECT_GT(Scale.m_Marker.w, Ticks[Middle - 1].m_Rect.w);
}

TEST(QmScoreboardMedia, HoverAndDragExtendTicksWithoutMovingTheVolume)
{
	const CUIRect Track{0.0f, 8.0f, QmScoreboardMediaRailWidth, 88.0f};
	const auto Scale = QmScoreboardVolumeScale(Track, 0.5f, 0.0f, true);
	const auto Hover = QmScoreboardVolumeScale(Track, 0.5f, ui_token::scoreboard_volume::HOVER_LIFT, true);
	const auto Drag = QmScoreboardVolumeScale(Track, 0.5f, 1.0f, true);
	const auto Neighbor = Scale.m_aTicks.size() / 2 + 1;
	EXPECT_GT(Hover.m_Marker.w, Scale.m_Marker.w);
	EXPECT_GT(Drag.m_Marker.w, Hover.m_Marker.w);
	EXPECT_GT(Drag.m_aTicks[Neighbor].m_Rect.w, Scale.m_aTicks[Neighbor].m_Rect.w);
	EXPECT_FLOAT_EQ(Hover.m_Marker.Center().y, Scale.m_Marker.Center().y);
	EXPECT_FLOAT_EQ(Drag.m_Marker.Center().y, Scale.m_Marker.Center().y);
}

TEST(QmScoreboardMedia, UnavailableVolumeShowsNeutralTicksWithoutMarker)
{
	const auto Scale = QmScoreboardVolumeScale({0.0f, 0.0f, QmScoreboardMediaRailWidth, 88.0f}, 0.75f, 1.0f, false);
	EXPECT_FLOAT_EQ(Scale.m_Marker.w, 0.0f);
	for(const auto &Tick : Scale.m_aTicks)
	{
		EXPECT_GT(Tick.m_Alpha, 0.0f);
		EXPECT_FLOAT_EQ(Tick.m_Alpha, Scale.m_aTicks.front().m_Alpha);
		EXPECT_FLOAT_EQ(Tick.m_Rect.w, Scale.m_aTicks.front().m_Rect.w);
	}
}

TEST(QmScoreboardMedia, WheelStepsOnePercentagePointAndStopsAtEnds)
{
	const float Up = QmScoreboardMediaWheelVolume(0.50f, 120.0f);
	EXPECT_FLOAT_EQ(Up, 0.51f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.50f, 360.0f), Up);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(Up, -120.0f), 0.50f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.50f, 0.0f), 0.50f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.995f, 120.0f), 1.0f);
	EXPECT_FLOAT_EQ(QmScoreboardMediaWheelVolume(0.005f, -120.0f), 0.0f);
}
