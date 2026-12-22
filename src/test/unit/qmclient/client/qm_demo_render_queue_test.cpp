#include <game/client/components/qmclient/demo_render_queue.h>

#include <gtest/gtest.h>

using namespace qm_demo_export;

namespace
{
	SOptions Options()
	{
		SOptions Config;
		Config.m_Prefix = "finish";
		Config.m_Container = "mp4";
		Config.m_VideoDirectory = "videos";
		Config.m_DemoDirectory = "demos";
		return Config;
	}

	EPathState Missing(const std::string &, EType)
	{
		return EPathState::MISSING;
	}
}

TEST(QmDemoExportPlan, PlayerCutsUseSourceOrderWithoutMixingInUnaddedMarkers)
{
	qm_demo_clips::CCutSelection Cuts;
	Cuts.Reset(100, 500);
	Cuts.SetPoint(true, 320);
	ASSERT_TRUE(Cuts.Add());
	Cuts.SetPoint(false, 200);
	ASSERT_TRUE(Cuts.Add());
	Cuts.SetPoint(true, 250);

	auto Config = Options();
	Config.m_Type = EType::DEMO;
	const auto Plan = qm_demo_export::Plan({{"run.demo", "Run", Cuts.Last(), Cuts.ExportClips()}}, Config, Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	ASSERT_EQ(Plan.m_vTargets.size(), 1u);
	const auto &vRanges = Plan.m_vTargets.front().m_vRanges;
	ASSERT_EQ(vRanges.size(), 2u);
	EXPECT_EQ(vRanges[0].m_StartTick, 100);
	EXPECT_EQ(vRanges[0].m_EndTick, 200);
	EXPECT_EQ(vRanges[1].m_StartTick, 320);
	EXPECT_EQ(vRanges[1].m_EndTick, 500);
}

TEST(QmDemoExportPlan, BrowserBatchExportsEachWholeReplayToItsOwnFile)
{
	const auto Plan = qm_demo_export::Plan({{"one.demo", "One", -1, {}}, {"two.demo", "Two", -1, {}}}, Options(), Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	ASSERT_EQ(Plan.m_vTargets.size(), 2u);
	EXPECT_EQ(Plan.m_vTargets[0].m_Source, 0u);
	EXPECT_EQ(Plan.m_vTargets[1].m_Source, 1u);
	EXPECT_EQ(Plan.m_vTargets[0].m_Path, "videos/finish_01.mp4");
	EXPECT_EQ(Plan.m_vTargets[1].m_Path, "videos/finish_02.mp4");
	EXPECT_TRUE(Plan.m_vTargets[0].m_vRanges.empty());
	EXPECT_TRUE(Plan.m_vTargets[1].m_vRanges.empty());
}

TEST(QmDemoExportPlan, MergeUsesTheEnabledClipsInListOrder)
{
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", 600,
						       {{3, 410, 480, {}, true}, {2, 300, 390, {}, false}, {1, 110, 120, {}, true}}}},
		Options(), Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	ASSERT_EQ(Plan.m_vTargets.size(), 1u);
	const auto &Target = Plan.m_vTargets[0];
	EXPECT_EQ(Target.m_Path, "videos/finish.mp4");
	ASSERT_EQ(Target.m_vRanges.size(), 2u);
	EXPECT_EQ(Target.m_vRanges[0].m_StartTick, 410);
	EXPECT_EQ(Target.m_vRanges[1].m_StartTick, 110);
}

TEST(QmDemoExportPlan, OnlineReplayWithoutClipsExportsOnlyTheViewedRange)
{
	auto Config = Options();
	Config.m_Type = EType::DEMO;
	const SSource Source{"source.demo", "Run", 350, {}, SDemoSliceSegment{120, 350}};
	const auto Plan = qm_demo_export::Plan({Source}, Config, Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	ASSERT_EQ(Plan.m_vTargets.size(), 1u);
	const auto &Target = Plan.m_vTargets.front();
	EXPECT_EQ(Target.m_Type, EType::DEMO);
	ASSERT_EQ(Target.m_vRanges.size(), 1u);
	EXPECT_EQ(Target.m_vRanges.front().m_StartTick, 120);
	EXPECT_EQ(Target.m_vRanges.front().m_EndTick, 350);
}

TEST(QmDemoExportPlan, SeparateVideoHasOneOutputPerClipAndCanSaveMatchingDemos)
{
	auto Config = Options();
	Config.m_Separate = true;
	Config.m_SaveDemo = true;
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", 800, {{1, 100, 200, {}, true}, {2, 350, 450, {}, true}}}}, Config, Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	ASSERT_EQ(Plan.m_vTargets.size(), 4u);
	EXPECT_EQ(Plan.m_vTargets[0].m_Path, "videos/finish_01.mp4");
	EXPECT_EQ(Plan.m_vTargets[1].m_Path, "videos/finish_02.mp4");
	EXPECT_EQ(Plan.m_vTargets[2].m_Path, "demos/finish_01.demo");
	EXPECT_EQ(Plan.m_vTargets[3].m_Path, "demos/finish_02.demo");
	ASSERT_EQ(Plan.m_vTargets[1].m_vRanges.size(), 1u);
	EXPECT_EQ(Plan.m_vTargets[1].m_vRanges[0].m_StartTick, 350);
}

TEST(QmDemoExportPlan, AVisibleDraftCannotSilentlyDisappearFromAnExport)
{
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", 600, {{1, 100, 200, {}, true}, {2, 300, -1, {}, true}}}}, Options(), Missing);
	EXPECT_EQ(Plan.m_Error, EPlanError::INCOMPLETE);
	EXPECT_TRUE(Plan.m_vTargets.empty());
}

TEST(QmDemoExportPlan, SkippingAllClipsDoesNotFallBackToTheWholeReplay)
{
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", 600, {{1, 100, 200, {}, false}}}}, Options(), Missing);
	EXPECT_EQ(Plan.m_Error, EPlanError::EMPTY_SELECTION);
}

TEST(QmDemoExportPlan, AutoNumberingSkipsProtectedAndExistingPathsBeforeRendering)
{
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", -1, {}}}, Options(), [](const std::string &Path, EType) {
		if(Path == "videos/finish.mp4")
			return EPathState::BLOCKED;
		return Path == "videos/finish_2.mp4" ? EPathState::FILE : EPathState::MISSING;
	});
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	EXPECT_EQ(Plan.m_vTargets[0].m_Path, "videos/finish_3.mp4");
	EXPECT_FALSE(Plan.m_vTargets[0].m_Replace);
}

TEST(QmDemoExportPlan, DuplicateCustomNamesGetDistinctDestinations)
{
	auto Config = Options();
	Config.m_Separate = true;
	Config.m_UseClipNames = true;
	Config.m_Type = EType::DEMO;
	const auto Plan = qm_demo_export::Plan({{"source.demo", "Run", 400, {{1, 100, 200, "start", true}, {2, 200, 300, "start", true}}}}, Config, Missing);
	ASSERT_EQ(Plan.m_Error, EPlanError::NONE);
	EXPECT_EQ(Plan.m_vTargets[0].m_Path, "demos/finish_start.demo");
	EXPECT_EQ(Plan.m_vTargets[1].m_Path, "demos/finish_start_2.demo");
}

TEST(QmDemoRenderQueue, BlocksUnresolvedConflictsAndPreservesChosenSkips)
{
	auto Config = Options();
	Config.m_Conflict = EConflict::ASK;
	auto Plan = qm_demo_export::Plan({{"a.demo", "A", -1, {}}, {"b.demo", "B", -1, {}}}, Config, [](const std::string &, EType) { return EPathState::FILE; });
	CDemoRenderQueue Queue;
	EXPECT_FALSE(Queue.Start(Plan.m_vTargets));
	ASSERT_EQ(Plan.m_vTargets.size(), 2u);
	Plan.m_vTargets[0].m_Ask = false;
	Plan.m_vTargets[0].m_Replace = true;
	Plan.m_vTargets[1].m_Ask = false;
	Plan.m_vTargets[1].m_Skip = true;
	ASSERT_TRUE(Queue.Start(std::move(Plan.m_vTargets)));
	EXPECT_EQ(Queue.Total(), 2u);
	ASSERT_EQ(Queue.Results().size(), 1u);
	EXPECT_EQ(Queue.Results()[0].m_Result, EResult::SKIPPED);
	ASSERT_EQ(Queue.Next().size(), 1u);
	EXPECT_TRUE(Queue.Next()[0].m_Replace);
}

TEST(QmDemoRenderQueue, SerialGroupsAcceptOnlyMatchingResultsAndCancelRemainingFiles)
{
	auto Config = Options();
	Config.m_Separate = true;
	Config.m_SaveDemo = true;
	auto Plan = qm_demo_export::Plan({{"a.demo", "A", 400, {{1, 100, 200, {}, true}, {2, 200, 350, {}, true}}}}, Config, Missing);
	CDemoRenderQueue Queue;
	ASSERT_TRUE(Queue.Start(std::move(Plan.m_vTargets)));
	ASSERT_EQ(Queue.Next().size(), 2u);
	EXPECT_FALSE(Queue.Complete({{"other", EResult::SAVED, {}}, {"other2", EResult::SAVED, {}}}));
	EXPECT_FALSE(Queue.Start({{EType::VIDEO, 0, "x", "videos/x.mp4", {}}}));
	ASSERT_TRUE(Queue.Complete({{"videos/finish_01.mp4", EResult::SAVED, {}}, {"videos/finish_02.mp4", EResult::FAILED, "error"}}));
	ASSERT_EQ(Queue.Next().size(), 1u);
	EXPECT_EQ(Queue.Next().front().m_Type, EType::DEMO);
	Queue.Cancel();
	ASSERT_TRUE(Queue.Done());
	ASSERT_EQ(Queue.Results().size(), 4u);
	EXPECT_EQ(Queue.Results().back().m_Result, EResult::CANCELED);
	ASSERT_TRUE(Queue.Start({{EType::VIDEO, 0, "x", "videos/x.mp4", {}}}));
	EXPECT_TRUE(Queue.Results().empty());
}
