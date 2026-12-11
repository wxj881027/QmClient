#include <game/client/components/qmclient/demo_timeline.h>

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
