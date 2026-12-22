#include <game/client/components/qmclient/demo_timeline.h>
#include <game/client/components/qmclient/demo_ui.h>

#include <gtest/gtest.h>

#include <limits>

using namespace qm_demo_clips;

TEST(QmDemoTimeline, WheelZoomPreservesTheTickUnderTheCursor)
{
	CTimeline Timeline;
	Timeline.Reset(100, 2000);
	const int Before = Timeline.TickAt(0.25);
	Timeline.Zoom(0.25, true);
	EXPECT_EQ(Timeline.TickAt(0.25), Before);
	EXPECT_LT(Timeline.Length(), 1900);
}

TEST(QmDemoTimeline, FocusAndPanKeepTheWindowInsideAReplay)
{
	CTimeline Timeline;
	const int End = std::numeric_limits<int>::max();
	Timeline.Reset(0, End);
	Timeline.Focus(End - 90, End);
	EXPECT_EQ(Timeline.TickAt(1.0), End);
	Timeline.Pan(-2.0f);
	EXPECT_EQ(Timeline.TickAt(-1.0), 0);
	Timeline.Pan(3.0f);
	EXPECT_EQ(Timeline.TickAt(2.0), End);
	Timeline.Fit();
	EXPECT_EQ(Timeline.Left(), 0.0);
	EXPECT_EQ(Timeline.Right(), End);
	EXPECT_GT(Timeline.RulerStep(1), 0);
}

TEST(QmDemoTimeline, ZoomStopsAtATickScaleAndSupportsSingleTickSources)
{
	CTimeline Timeline;
	Timeline.Reset(100, 2000);
	for(int i = 0; i < 50; ++i)
		Timeline.Zoom(0.5, true);
	EXPECT_EQ(Timeline.RulerStep(8), 1);
	EXPECT_GE(Timeline.Length(), 1.0);

	Timeline.Reset(10, 10);
	Timeline.Zoom(0.7, false);
	EXPECT_EQ(Timeline.TickAt(0.7), 10);
	EXPECT_EQ(Timeline.PanFraction(), 0.0f);
}

TEST(QmDemoTimeline, SnapUsesTheNearestMarkerOrAdjacentEdge)
{
	CTimeline Timeline;
	Timeline.Reset(100, 400);
	const int aMarkers[] = {103, 200, 275, 600};
	const SClip aClips[] = {{1, 150, 220, {}, true}, {2, 187, 210, {}, true}};
	EXPECT_EQ(Timeline.Snap(209, 10.0, aMarkers, aClips), 210);
	EXPECT_EQ(Timeline.Snap(209, 10.0, aMarkers, aClips, 2), 200);
	EXPECT_EQ(Timeline.Snap(250, 10.0, aMarkers, aClips), 250);
	EXPECT_EQ(Timeline.Snap(501, 10.0, aMarkers, aClips), 400);
}

TEST(QmDemoTimeline, DockFitsNarrowAndShortScreensAndKeepsPreviewSpace)
{
	for(const CUIRect Screen : {CUIRect{5.0f, 7.0f, 10.0f, 8.0f}, {5.0f, 7.0f, 210.0f, 100.0f}, {5.0f, 7.0f, 800.0f, 100.0f}})
	{
		const auto Layout = DockLayout(Screen, 8.0f, 320.0f, 720.0f);
		EXPECT_GE(Layout.m_Dock.w, 0.0f);
		EXPECT_GE(Layout.m_Dock.h, 0.0f);
		EXPECT_GE(Layout.m_Dock.x, Screen.x);
		EXPECT_GE(Layout.m_Dock.y, Screen.y + Screen.h * 0.20f);
		EXPECT_LE(Layout.m_Dock.x + Layout.m_Dock.w, Screen.x + Screen.w);
		EXPECT_LE(Layout.m_Dock.y + Layout.m_Dock.h, Screen.y + Screen.h);
		EXPECT_EQ(Layout.m_SideBySide, Screen.w >= 736.0f);
	}
}

TEST(QmDemoTimeline, WorkbenchFitsTheEntireImageOutsideEveryToolPanel)
{
	struct SCase
	{
		CUIRect m_Screen;
		bool m_Columns;
	};
	const SCase aCases[] = {
		{{0, 0, 1066, 600}, true},
		{{8, 12, 800, 600}, true},
		{{0, 0, 1440, 540}, true},
		{{0, 0, 360, 640}, false},
		{{1, 2, 540, 240}, false},
	};
	for(const auto &[Screen, Columns] : aCases)
	{
		for(bool Camera : {false, true})
		{
			const auto Layout = qm_demo_ui::WorkbenchLayout(Screen, Screen.w / Screen.h, true, Camera);
			const auto &Image = Layout.m_Image;
			EXPECT_GT(Image.w, 0.0f);
			EXPECT_GT(Image.h, 0.0f);
			EXPECT_NEAR(Image.w / Image.h, Screen.w / Screen.h, 0.001f);
			EXPECT_GE(Image.x, Layout.m_Inspector.x + Layout.m_Inspector.w);
			EXPECT_GE(Image.y, Layout.m_Header.y + Layout.m_Header.h);
			EXPECT_LE(Image.x + Image.w, Screen.x + Screen.w);
			EXPECT_LE(Image.y + Image.h, Layout.m_Transport.y);
			EXPECT_LE(Layout.m_Transport.y + Layout.m_Transport.h, Layout.m_Dock.y);
			EXPECT_LE(Layout.m_Inspector.y + Layout.m_Inspector.h, Layout.m_Dock.y);
			EXPECT_LE(Layout.m_Dock.y + Layout.m_Dock.h, Screen.y + Screen.h);
			EXPECT_EQ(Layout.m_Columns, Columns);
			EXPECT_EQ(Layout.m_Inspector.w > 0.0f, Columns);
		}
	}
}

TEST(QmDemoTimeline, UnsupportedCaptureKeepsControlsAwayFromThePlayerAtScreenCenter)
{
	const auto Layout = qm_demo_ui::WorkbenchLayout({0, 0, 1066, 600}, 16.0f / 9.0f, false, true);
	EXPECT_FALSE(Layout.m_Columns);
	EXPECT_FLOAT_EQ(Layout.m_Image.w, 0.0f);
	EXPECT_GT(Layout.m_Transport.y, 300.0f);
	EXPECT_GT(Layout.m_Dock.y, 300.0f);
	EXPECT_LT(Layout.m_Header.y + Layout.m_Header.h, 300.0f);
}

TEST(QmDemoTimeline, PanningAndZoomUseImageCoordinatesInsteadOfLetterboxBars)
{
	const auto Image = qm_demo_ui::FitPreview({40, 20, 600, 200}, 2.0f);
	EXPECT_FLOAT_EQ(Image.x, 140.0f);
	EXPECT_FLOAT_EQ(Image.w, 400.0f);
	const vec2 Center(100, 200);
	const vec2 World(800, 400);
	EXPECT_EQ(qm_demo_ui::PreviewCenter(Center, World, Image, {340, 120}, {350, 105}, 1.0f), vec2(80, 230));
	EXPECT_EQ(qm_demo_ui::PreviewCenter(Center, World, Image, {440, 70}, {440, 70}, 0.5f), vec2(200, 150));
	EXPECT_EQ(qm_demo_ui::PreviewCenter(Center, World, {}, {0, 0}, {100, 100}, 0.5f), Center);
}
