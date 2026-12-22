#include <game/client/components/qmclient/demo_clips.h>

#include <gtest/gtest.h>

#include <limits>

using namespace qm_demo_clips;

TEST(QmDemoClips, DraggingBackwardsAddsOneUndoableRangeAndPreservesExistingClips)
{
	CClips Clips;
	Clips.Reset(100, 500, {{7, 120, 150, "intro", true}});
	Clips.Select(7);
	ASSERT_TRUE(Clips.AddRange(600, 210));
	ASSERT_EQ(Clips.Ranges().size(), 2u);
	EXPECT_EQ(Clips.Ranges()[1].m_StartTick, 210);
	EXPECT_EQ(Clips.Ranges()[1].m_EndTick, 500);
	const int Id = Clips.Selected();
	ASSERT_TRUE(Clips.Undo());
	EXPECT_EQ(Clips.Selected(), 7);
	EXPECT_EQ(Clips.Clips().size(), 1u);
	EXPECT_FALSE(Clips.CanUndo());
	ASSERT_TRUE(Clips.Redo());
	EXPECT_EQ(Clips.Selected(), Id);
	ASSERT_TRUE(Clips.Remove(Id));
	EXPECT_EQ(Clips.Find(Id), nullptr);
	EXPECT_EQ(Clips.Ranges().size(), 1u);
}

TEST(QmDemoClips, PointClicksAndOutOfBoundsDragsDoNotCreateDrafts)
{
	CClips Clips;
	Clips.Reset(100, 500);
	EXPECT_FALSE(Clips.AddRange(200, 200));
	EXPECT_FALSE(Clips.AddRange(20, 80));
	EXPECT_FALSE(Clips.AddRange(520, 550));
	EXPECT_FALSE(Clips.CanUndo());
	EXPECT_TRUE(Clips.Clips().empty());
	ASSERT_TRUE(Clips.AddRange(99, 101));
	EXPECT_EQ(Clips.Summary().m_Ticks, 1);
}

TEST(QmDemoClips, SettingTheOutPointCompletesTheVisibleClip)
{
	CClips Clips;
	Clips.Reset(100, 500);
	ASSERT_TRUE(Clips.SetPoint(true, 150));
	const int Id = Clips.Selected();
	EXPECT_EQ(Clips.Summary().m_Incomplete, 1);
	ASSERT_TRUE(Clips.SetPoint(false, 280));
	ASSERT_EQ(Clips.Clips().size(), 1u);
	ASSERT_EQ(Clips.Selected(), Id);
	ASSERT_EQ(Clips.Ranges().size(), 1u);
	EXPECT_EQ(Clips.Ranges()[0].m_StartTick, 150);
	EXPECT_EQ(Clips.Ranges()[0].m_EndTick, 280);
}

TEST(QmDemoClips, UndoAndRedoRestoreClipIdentityOrderAndEnableState)
{
	CClips Clips;
	Clips.Reset(100, 500);
	ASSERT_TRUE(Clips.NewClip(100, true));
	const int Left = Clips.Selected();
	ASSERT_TRUE(Clips.Split(Left, 250));
	const int Right = Clips.Selected();
	ASSERT_TRUE(Clips.Rename(Right, "Finish"));
	ASSERT_TRUE(Clips.Move(Right, -1));
	ASSERT_TRUE(Clips.Toggle(Right));
	ASSERT_EQ(Clips.Ranges().size(), 1u);
	EXPECT_EQ(Clips.Ranges()[0].m_StartTick, 100);

	ASSERT_TRUE(Clips.Undo());
	ASSERT_TRUE(Clips.Undo());
	EXPECT_EQ(Clips.Clips()[1].m_Id, Right);
	EXPECT_EQ(Clips.Clips()[1].m_Name, "Finish");
	ASSERT_TRUE(Clips.Redo());
	EXPECT_EQ(Clips.Clips()[0].m_Id, Right);
	EXPECT_TRUE(Clips.Clips()[0].m_Enabled);
	ASSERT_TRUE(Clips.Redo());
	EXPECT_FALSE(Clips.Clips()[0].m_Enabled);
}

TEST(QmDemoClips, ACommittedTrimClampsAndUndoRestoresThePreviousBoundary)
{
	CClips Clips;
	Clips.Reset(10, 500);
	ASSERT_TRUE(Clips.NewClip(10, true));
	const int Id = Clips.Selected();
	ASSERT_TRUE(Clips.Trim(Id, true, 900));
	EXPECT_EQ(Clips.Find(Id)->m_StartTick, 499);
	EXPECT_FALSE(Clips.Trim(Id, true, 850));
	ASSERT_TRUE(Clips.Undo());
	EXPECT_EQ(Clips.Find(Id)->m_StartTick, 10);
}

TEST(QmDemoClips, EditingAfterUndoDiscardsRedoWithoutRecyclingIds)
{
	CClips Clips;
	Clips.Reset(10, 100);
	ASSERT_TRUE(Clips.NewClip(20));
	const int Id = Clips.Selected();
	ASSERT_TRUE(Clips.Duplicate(Id));
	const int Duplicate = Clips.Selected();
	ASSERT_TRUE(Clips.Undo());
	ASSERT_TRUE(Clips.Remove(Id));
	EXPECT_FALSE(Clips.CanRedo());
	ASSERT_TRUE(Clips.NewClip(30));
	EXPECT_GT(Clips.Selected(), Duplicate);
}

TEST(QmDemoClips, CompletingDraftsUsesReplayBoundsAndKeepsSkippedDrafts)
{
	CClips Clips;
	Clips.Reset(100, 400, {{42, 120, -1, {}, true}, {3, -1, 300, {}, true}, {1, -1, 330, {}, false}});
	ASSERT_TRUE(Clips.CompleteDrafts());
	EXPECT_EQ(Clips.Find(42)->m_EndTick, 400);
	EXPECT_EQ(Clips.Find(3)->m_StartTick, 100);
	EXPECT_EQ(Clips.Find(1)->m_StartTick, -1);
	EXPECT_EQ(Clips.Summary().m_Ticks, 480);
	ASSERT_TRUE(Clips.Undo());
	EXPECT_EQ(Clips.Summary().m_Incomplete, 2);
}

TEST(QmDemoClips, MarkersCreateOrderedIntervalsInOneUndoStep)
{
	CClips Clips;
	Clips.Reset(100, 401);
	const int aMarkers[] = {800, 300, 200, 300, 100};
	ASSERT_TRUE(Clips.GenerateFromMarkers(aMarkers));
	const auto vRanges = Clips.Ranges();
	ASSERT_EQ(vRanges.size(), 3u);
	EXPECT_EQ(vRanges[0].m_StartTick, 100);
	EXPECT_EQ(vRanges[0].m_EndTick, 200);
	EXPECT_EQ(vRanges[1].m_StartTick, 200);
	EXPECT_EQ(vRanges[2].m_EndTick, 401);
	ASSERT_TRUE(Clips.Undo());
	EXPECT_TRUE(Clips.Clips().empty());
}

TEST(QmDemoClips, DemoSlicesKeepTheFinalSourceTickAndDoNotRepeatSplitTicks)
{
	const auto vSlices = SliceRanges({{100, 250}, {250, 400}}, 400);
	EXPECT_EQ(vSlices[0].m_EndTick, 249);
	EXPECT_EQ(vSlices[1].m_StartTick, 250);
	EXPECT_EQ(vSlices[1].m_EndTick, 400);
}

TEST(QmDemoClips, DraftRoundTripPreservesUserOrderUnicodeAndOpenPoints)
{
	const std::vector<SClip> vOriginal{
		{29, 110, 290, "镜头 \"终点\"", false},
		{4, -1, 340, "C:\\finish", true},
	};
	std::vector<SClip> vLoaded;
	ASSERT_TRUE(DecodeDraft(EncodeDraft(vOriginal), vLoaded));
	CClips Clips;
	Clips.Reset(100, 500, std::move(vLoaded));

	ASSERT_EQ(Clips.Clips().size(), 2u);
	EXPECT_EQ(Clips.Clips()[0].m_Id, 29);
	EXPECT_EQ(Clips.Clips()[0].m_Name, vOriginal[0].m_Name);
	EXPECT_FALSE(Clips.Clips()[0].m_Enabled);
	EXPECT_EQ(Clips.Clips()[1].m_Name, vOriginal[1].m_Name);
	EXPECT_EQ(Clips.Clips()[1].m_StartTick, -1);
	EXPECT_EQ(Clips.Clips()[1].m_EndTick, 340);
}

TEST(QmDemoClips, DraftLoadingRejectsAContractMismatchAndSkipsCorruptEntries)
{
	std::vector<SClip> vLoaded;
	EXPECT_FALSE(DecodeDraft("{", vLoaded));
	EXPECT_FALSE(DecodeDraft(R"({"version":2,"clips":[]})", vLoaded));
	ASSERT_TRUE(DecodeDraft(R"({"version":1,"clips":[null,{"id":7,"in":200,"out":300,"enabled":true,"name":"Clip"}]})", vLoaded));
	ASSERT_EQ(vLoaded.size(), 1u);
	EXPECT_EQ(vLoaded[0].m_Id, 7);
}

TEST(QmDemoClips, DraftFromAReplacedSourceIgnoresOutOfBoundsAndDuplicateEntries)
{
	CClips Clips;
	Clips.Reset(100, 500, {{1, 100, 800, {}, true}, {2, 200, 300, {}, true}, {2, 300, 450, {}, true}});
	ASSERT_EQ(Clips.Clips().size(), 1u);
	EXPECT_EQ(Clips.Clips()[0].m_StartTick, 200);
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
