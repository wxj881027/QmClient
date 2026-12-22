#include <game/client/components/qmclient/demo_clips.h>

#include <gtest/gtest.h>

#include <limits>

using namespace qm_demo_clips;

TEST(QmDemoCuts, ASingleMarkerUsesTheOtherReplayBoundary)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	EXPECT_FALSE(Cuts.Pending());
	EXPECT_TRUE(Cuts.ExportClips().empty());
	EXPECT_FALSE(Cuts.Add());

	Cuts.SetPoint(true, 175);
	ASSERT_TRUE(Cuts.Pending());
	EXPECT_EQ(Cuts.Pending()->m_StartTick, 175);
	EXPECT_EQ(Cuts.Pending()->m_EndTick, 500);
	Cuts.SetPoint(true, -1);
	Cuts.SetPoint(false, 325);
	const auto vClips = Cuts.ExportClips();
	ASSERT_EQ(vClips.size(), 1u);
	EXPECT_EQ(vClips[0].m_StartTick, 100);
	EXPECT_EQ(vClips[0].m_EndTick, 325);
	EXPECT_TRUE(Cuts.Added().empty());
}

TEST(QmDemoCuts, MovingPastTheOtherPointResetsItAndEqualTicksStayInvalid)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 200);
	Cuts.SetPoint(false, 200);
	EXPECT_FALSE(Cuts.Pending());
	EXPECT_FALSE(Cuts.Add());
	Cuts.SetPoint(true, 300);
	EXPECT_EQ(Cuts.End(), -1);
	Cuts.SetPoint(false, 150);
	EXPECT_EQ(Cuts.Begin(), -1);
	Cuts.SetPoint(true, 110);
	Cuts.SetPoint(false, -1);
	EXPECT_EQ(Cuts.Begin(), 110);
	EXPECT_EQ(Cuts.End(), -1);
}

TEST(QmDemoCuts, OnlineMarkersCannotEscapeTheAvailableSourceRange)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 50);
	Cuts.SetPoint(false, 550);
	ASSERT_TRUE(Cuts.Add());
	ASSERT_EQ(Cuts.Added().size(), 1u);
	EXPECT_EQ(Cuts.Added()[0].m_StartTick, 100);
	EXPECT_EQ(Cuts.Added()[0].m_EndTick, 500);
	Cuts.SetPoint(true, 501);
	EXPECT_FALSE(Cuts.Pending());
	Cuts.Reset(500, 500);
	Cuts.SetPoint(true, 500);
	EXPECT_FALSE(Cuts.Pending());
}

TEST(QmDemoCuts, AddingClearsMarkersAndRejectsDuplicatesWithoutLosingTheSelection)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 240);
	ASSERT_TRUE(Cuts.Add());
	EXPECT_FALSE(Cuts.HasMarker());
	Cuts.SetPoint(true, 240);
	Cuts.SetPoint(false, 500);
	EXPECT_FALSE(Cuts.Add());
	EXPECT_EQ(Cuts.Added().size(), 1u);
	EXPECT_EQ(Cuts.Begin(), 240);
	EXPECT_EQ(Cuts.End(), 500);
}

TEST(QmDemoCuts, ClearPrioritizesCurrentMarkersAndRightClickClearsOnlyAddedCuts)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 160);
	ASSERT_TRUE(Cuts.Add());
	Cuts.SetPoint(false, 130);
	Cuts.Clear(false);
	EXPECT_FALSE(Cuts.HasMarker());
	EXPECT_EQ(Cuts.Added().size(), 1u);
	Cuts.Clear(false);
	EXPECT_TRUE(Cuts.Added().empty());

	Cuts.SetPoint(true, 190);
	ASSERT_TRUE(Cuts.Add());
	Cuts.SetPoint(false, 350);
	Cuts.Clear(true);
	EXPECT_TRUE(Cuts.Added().empty());
	EXPECT_EQ(Cuts.End(), 350);
}

TEST(QmDemoCuts, RemovingOneCutKeepsTheOthersAndChangingReplayClearsBothSelections)
{
	CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 320);
	ASSERT_TRUE(Cuts.Add());
	Cuts.SetPoint(false, 220);
	ASSERT_TRUE(Cuts.Add());
	Cuts.Remove(0);
	ASSERT_EQ(Cuts.Added().size(), 1u);
	EXPECT_EQ(Cuts.Added().front().m_StartTick, 320);
	Cuts.SetPoint(true, 150);
	Cuts.Reset(50, 200);
	EXPECT_TRUE(Cuts.ExportClips().empty());
	EXPECT_FALSE(Cuts.HasMarker());
}

TEST(QmDemoClips, DemoSlicesKeepTheFinalSourceTickAndDoNotRepeatSplitTicks)
{
	const auto vSlices = SliceRanges({{100, 250}, {250, 400}}, 400);
	EXPECT_EQ(vSlices[0].m_EndTick, 249);
	EXPECT_EQ(vSlices[1].m_StartTick, 250);
	EXPECT_EQ(vSlices[1].m_EndTick, 400);
}

TEST(QmDemoClipPreview, ContinuesInExportOrderAndStopsAtTheLastBoundary)
{
	CPreview Preview;
	ASSERT_EQ(Preview.Start({{300, 400}, {150, 200}}), 300);
	EXPECT_EQ(Preview.Advance(399).m_Tick, -1);
	const auto Second = Preview.Advance(412);
	EXPECT_EQ(Second.m_Tick, 150);
	EXPECT_FALSE(Second.m_Stop);
	const auto End = Preview.Advance(210);
	EXPECT_EQ(End.m_Tick, 200);
	EXPECT_TRUE(End.m_Stop);
	EXPECT_TRUE(Preview.Finished());
	EXPECT_FALSE(Preview.Active());
}

TEST(QmDemoClipPreview, InvalidRestartClearsThePreviousPreview)
{
	CPreview Preview;
	ASSERT_EQ(Preview.Start({{100, 120}}), 100);
	EXPECT_EQ(Preview.Start({{400, 200}}), -1);
	EXPECT_FALSE(Preview.Active());
	EXPECT_FALSE(Preview.Finished());
}

TEST(QmDemoClips, TimeCodesRetainSubsecondTicksAndLongDurations)
{
	EXPECT_EQ(ToCentiseconds(1, 50), 2);
	EXPECT_EQ(ToCentiseconds(51, 50), 102);
	EXPECT_EQ(ToCentiseconds(std::numeric_limits<int>::max(), 50), 4294967294LL);
}
