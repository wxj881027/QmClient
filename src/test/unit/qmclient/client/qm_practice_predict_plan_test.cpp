#include <game/client/components/qmclient/item_render_math.h>
#include <game/client/components/qmclient/practice_predict_plan.h>
#include <game/client/prediction/entities/door.h>
#include <game/client/prediction/entities/dragger.h>

#include <gtest/gtest.h>

#include <limits>

// 预测循环的 tick 范围与发布节拍。主循环按本地时钟推进，
// 视觉循环负责快速输入外推；两条循环共用这里的判定。
TEST(QmPracticePredictPlan, MainLoopCatchesUpEveryMissingTick)
{
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	EXPECT_EQ(Plan.m_FirstTick, 101);
	EXPECT_EQ(Plan.m_FinalTickSelf, 104);
	EXPECT_EQ(Plan.m_FinalTickOthers, 104);
	EXPECT_EQ(Plan.StepCount(), 4);
	EXPECT_FALSE(Plan.Empty());
}

TEST(QmPracticePredictPlan, MainLoopWithNoMissingTicksRunsNothing)
{
	const SPracticePredictTickPlan SameTick = QmBuildPracticePredictTickPlan(100, 100, 0, true);
	EXPECT_TRUE(SameTick.Empty());
	EXPECT_EQ(SameTick.StepCount(), 0);

	// 目标 tick 落后于分支世界时同样不跑：重复推进会把世界推到未来。
	const SPracticePredictTickPlan Behind = QmBuildPracticePredictTickPlan(104, 100, 0, true);
	EXPECT_TRUE(Behind.Empty());
	EXPECT_EQ(Behind.StepCount(), 0);
}

TEST(QmPracticePredictPlan, MainLoopPublishesFinalOnlyAtThePredictedTick)
{
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	for(int Tick = Plan.m_FirstTick; Tick <= Plan.m_FinalTickSelf; Tick++)
	{
		const bool Final = Tick == 104;
		EXPECT_EQ(Plan.PublishesSelfFinal(Tick), Final) << "tick " << Tick;
		EXPECT_EQ(Plan.PublishesOthersFinal(Tick), Final) << "tick " << Tick;
	}
}

TEST(QmPracticePredictPlan, VisualLoopExtendsPastTheRealFinalTick)
{
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(104, 104, 6, true);

	EXPECT_EQ(Plan.m_FirstTick, 105);
	EXPECT_EQ(Plan.m_FinalTickSelf, 110);
	EXPECT_EQ(Plan.m_FinalTickOthers, 110);
	EXPECT_EQ(Plan.StepCount(), 6);
	EXPECT_FALSE(Plan.PublishesSelfFinal(104));
	EXPECT_TRUE(Plan.PublishesSelfFinal(110));
}

TEST(QmPracticePredictPlan, VisualLoopKeepsOtherPlayersAtTheRealFinalTick)
{
	// 关闭快速输入作用于他人时，他人最终 tick 落在循环范围之外。
	// 主循环已经发布过他人核心，外推帧不能再写他人。
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(104, 104, 6, false);

	EXPECT_EQ(Plan.m_FinalTickOthers, 104);
	EXPECT_FALSE(Plan.Covers(Plan.m_FinalTickOthers));
	for(int Tick = Plan.m_FirstTick; Tick <= Plan.m_FinalTickSelf; Tick++)
	{
		EXPECT_FALSE(Plan.PublishesOthersFinal(Tick)) << "tick " << Tick;
		EXPECT_EQ(Plan.PublishesSelfFinal(Tick), Tick == 110) << "tick " << Tick;
	}
}

TEST(QmPracticePredictPlan, CoversMatchesTheExecutedRange)
{
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(104, 104, 6, true);
	EXPECT_FALSE(Plan.Covers(104));
	EXPECT_TRUE(Plan.Covers(105));
	EXPECT_TRUE(Plan.Covers(110));
	EXPECT_FALSE(Plan.Covers(111));

	const SPracticePredictTickPlan Empty = QmBuildPracticePredictTickPlan(104, 100, 0, true);
	EXPECT_FALSE(Empty.Covers(100));
	EXPECT_FALSE(Empty.Covers(105));
}

TEST(QmPracticePredictPlan, PublishActionsOnlyFireInsideThePlannedTicks)
{
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	const SPracticePublishActions BeforeRange = QmResolvePracticePublishActions(Plan, 100);
	EXPECT_FALSE(BeforeRange.m_CapturePreviousFrame);
	EXPECT_FALSE(BeforeRange.m_PublishPrevRole);
	EXPECT_FALSE(BeforeRange.m_PublishPrevOthers);
	EXPECT_FALSE(BeforeRange.m_PublishPredRole);
	EXPECT_FALSE(BeforeRange.m_PublishPredOthers);

	const SPracticePublishActions AfterRange = QmResolvePracticePublishActions(Plan, 105);
	EXPECT_FALSE(AfterRange.m_CapturePreviousFrame);
	EXPECT_FALSE(AfterRange.m_PublishPredRole);
	EXPECT_FALSE(AfterRange.m_PublishPredOthers);
}

TEST(QmPracticePredictPlan, NewPredictedTickConsumesEachAdvancedTickOnce)
{
	int LastConsumedTick = 104;

	EXPECT_TRUE(QmPracticeConsumeNewPredictedTick(105, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 105);
	// 同一 tick 在分身/本体两个槽位回放时不能重复触发音效。
	EXPECT_FALSE(QmPracticeConsumeNewPredictedTick(105, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 105);

	EXPECT_TRUE(QmPracticeConsumeNewPredictedTick(106, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 106);
}

TEST(QmPracticePredictPlan, NewPredictedTickStartsAtZeroAndRejectsRegression)
{
	// 进入对局后的首批预测 tick 从 0 开始，初始哨兵为 -1。
	int LastConsumedTick = -1;
	EXPECT_TRUE(QmPracticeConsumeNewPredictedTick(0, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 0);
	EXPECT_FALSE(QmPracticeConsumeNewPredictedTick(0, LastConsumedTick));

	// 乱序或回退的 tick 不消费，也不改记录。
	EXPECT_FALSE(QmPracticeConsumeNewPredictedTick(-1, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 0);
	EXPECT_TRUE(QmPracticeConsumeNewPredictedTick(1, LastConsumedTick));
	EXPECT_FALSE(QmPracticeConsumeNewPredictedTick(0, LastConsumedTick));
	EXPECT_EQ(LastConsumedTick, 1);
}

// 分支时钟只允许前进。切换 cl_dummy 后分身连接的预测 tick 仍是 0，
// 若直接对齐，下一帧会从 0 一路补算到当前时间。
TEST(QmPracticeClock, AdvancesWithoutNetworkTicksAndKeepsFraction)
{
	CPracticeClock Clock;
	const int64_t Start = 10 * time_freq();
	Clock.Start(4800, Start);
	EXPECT_FALSE(Clock.Advance(Start + time_freq() / 100, 50));
	EXPECT_EQ(Clock.Tick(), 4800);
	EXPECT_FLOAT_EQ(Clock.IntraTick(), 0.5f);

	EXPECT_TRUE(Clock.Advance(Start + time_freq() / 4, 50));
	EXPECT_EQ(Clock.Tick(), 4812);
	EXPECT_FLOAT_EQ(Clock.IntraTick(), 0.5f);
	EXPECT_FALSE(Clock.Advance(Start + time_freq() / 4, 50));
	EXPECT_TRUE(Clock.Advance(Start + time_freq(), 50));
	EXPECT_EQ(Clock.Tick(), 4850);
	EXPECT_FLOAT_EQ(Clock.IntraTick(), 0.0f);
}

TEST(QmPracticeClock, ReentryDropsPreviousTimeAndIgnoresOlderSamples)
{
	CPracticeClock Clock;
	Clock.Start(10000, 0);
	ASSERT_TRUE(Clock.Advance(time_freq() / 4, 50));
	Clock.Start(230, 5 * time_freq());
	EXPECT_FALSE(Clock.Advance(4 * time_freq(), 50));
	EXPECT_EQ(Clock.Tick(), 230);
	EXPECT_FLOAT_EQ(Clock.IntraTick(), 0.0f);
	EXPECT_TRUE(Clock.Advance(5 * time_freq() + time_freq() / 50, 50));
	EXPECT_EQ(Clock.Tick(), 231);
}

TEST(QmPracticeClock, LongLocalSuspensionDoesNotCreateSimulationBacklog)
{
	CPracticeClock Clock;
	Clock.Start(800, 0);
	EXPECT_FALSE(Clock.Advance(60 * time_freq(), 50));
	EXPECT_EQ(Clock.Tick(), 800);
	EXPECT_TRUE(Clock.Advance(60 * time_freq() + time_freq() / 50, 50));
	EXPECT_EQ(Clock.Tick(), 801);
}

TEST(QmPracticeClock, OverflowPreservesThePreviousWholeAndFractionalSample)
{
	CPracticeClock Clock;
	Clock.Start(std::numeric_limits<int>::max() - 1, 0);
	EXPECT_FALSE(Clock.Advance(time_freq() / 100, 50));
	const float Intra = Clock.IntraTick();
	EXPECT_FALSE(Clock.Advance(time_freq(), 50));
	EXPECT_EQ(Clock.Tick(), std::numeric_limits<int>::max() - 1);
	EXPECT_EQ(Clock.IntraTick(), Intra);
	EXPECT_TRUE(Clock.Advance((time_freq() + 49) / 50, 50));
	EXPECT_EQ(Clock.Tick(), std::numeric_limits<int>::max());
}

TEST(QmPracticeClock, LargeTimeDiscontinuityKeepsThePhaseAndCanResume)
{
	CPracticeClock Clock;
	Clock.Start(100, std::numeric_limits<int64_t>::min());
	const auto Now = std::numeric_limits<int64_t>::max() - time_freq();
	EXPECT_FALSE(Clock.Advance(Now, 50));
	EXPECT_EQ(Clock.Tick(), 100);
	EXPECT_TRUE(Clock.Advance(Now + time_freq(), 50));
	EXPECT_EQ(Clock.Tick(), 150);
}

TEST(QmPracticePredictPlan, LastRepresentableTickIsExecutedOnceWithoutWrappingThePreview)
{
	constexpr int Last = std::numeric_limits<int>::max();
	const auto Plan = QmBuildPracticePredictTickPlan(Last - 1, Last, 0, true);
	EXPECT_EQ(Plan.StepCount(), 1);
	EXPECT_TRUE(Plan.Covers(Last));
	EXPECT_TRUE(QmBuildPracticePredictTickPlan(Last, Last, 0, true).Empty());
	const auto Preview = QmBuildPracticePredictTickPlan(Last - 1, Last - 1, 3, true);
	EXPECT_TRUE(Preview.Empty());
	EXPECT_EQ(Preview.m_FinalTickSelf, Last - 1);
	const auto Gap = QmBuildPracticePredictTickPlan(std::numeric_limits<int>::min(), Last, 0, true);
	EXPECT_EQ(Gap.StepCount(), 4294967295LL);
	EXPECT_TRUE(QmPracticeCatchUpNeedsShift(Gap.StepCount(), 50));
}

TEST(QmPracticePredictPlan, ClockTargetKeepsBranchTickWhenPredTickUninitialized)
{
	EXPECT_EQ(QmPracticeClockTarget(0, 60000), 60000);
	EXPECT_EQ(QmPracticeClockTarget(60010, 60000), 60010);
	EXPECT_EQ(QmPracticeClockTarget(60000, 60000), 60000);
	EXPECT_EQ(QmPracticeClockTarget(-1, 0), 0);
}

// 两秒以内的缺口逐 tick 补算；更大缺口必须走平移，避免主线程被数万 tick 卡死。
TEST(QmPracticePredictPlan, CatchUpShiftOnlyForGapsBeyondTwoSeconds)
{
	EXPECT_FALSE(QmPracticeCatchUpNeedsShift(1, 50));
	EXPECT_FALSE(QmPracticeCatchUpNeedsShift(100, 50));
	EXPECT_TRUE(QmPracticeCatchUpNeedsShift(101, 50));
	EXPECT_TRUE(QmPracticeCatchUpNeedsShift(60000, 50));
}

TEST(QmPracticeMechanismRender, DoorEndpointUsesCollisionLengthAndFallsBackToSnapshot)
{
	const vec2 Pos(32.0f, 64.0f);
	const vec2 Direction(0.0f, 1.0f);
	const vec2 End = QmPracticeDoorRenderEnd(Pos, vec2(0.0f, 0.0f), Direction, 96);
	EXPECT_FLOAT_EQ(End.x, 32.0f);
	EXPECT_FLOAT_EQ(End.y, 160.0f);

	const vec2 SnapshotEnd(12.0f, 34.0f);
	const vec2 Fallback = QmPracticeDoorRenderEnd(Pos, SnapshotEnd, Direction, 0);
	EXPECT_FLOAT_EQ(Fallback.x, SnapshotEnd.x);
	EXPECT_FLOAT_EQ(Fallback.y, SnapshotEnd.y);

	// 关门折叠到 hub：端点回到门的固定端，而不是留下整条挡路激光。
	const vec2 Closed = QmPracticeDoorRenderEnd(Pos, SnapshotEnd, Direction, 96, false);
	EXPECT_FLOAT_EQ(Closed.x, Pos.x);
	EXPECT_FLOAT_EQ(Closed.y, Pos.y);
	const vec2 Open = QmPracticeDoorRenderEnd(Pos, SnapshotEnd, Direction, 96, true);
	EXPECT_FLOAT_EQ(Open.y, 160.0f);
}

TEST(QmPracticeMechanismRender, DraggerSubtypeMatchesServerSnapEncoding)
{
	EXPECT_EQ(QmPracticeDraggerSubtype(1.0f, false), 0);
	EXPECT_EQ(QmPracticeDraggerSubtype(1.0f, true), 1);
	EXPECT_EQ(QmPracticeDraggerSubtype(3.0f, false), 4);
	EXPECT_EQ(QmPracticeDraggerSubtype(3.0f, true), 5);
	// 越界强度按服务端 Snap 的 clamp 收口到三档。
	EXPECT_EQ(QmPracticeDraggerSubtype(0.0f, false), 0);
	EXPECT_EQ(QmPracticeDraggerSubtype(8.0f, false), 4);
}

TEST(QmPracticeMechanismRender, SwitchActiveRequiresKnownTeamAndOpenSwitch)
{
	EXPECT_TRUE(QmPracticeSwitchActive(false, 0, -1, 0, false));
	EXPECT_TRUE(QmPracticeSwitchActive(true, 0, -1, 0, false));
	EXPECT_FALSE(QmPracticeSwitchActive(true, 3, 2, 4, false));
	EXPECT_FALSE(QmPracticeSwitchActive(true, 3, -1, 4, true));
	// 快照里编号越界不参与 Inactive 判定，按开启处理，避免整只机关消失。
	EXPECT_TRUE(QmPracticeSwitchActive(true, 4, 2, 4, true));
	EXPECT_TRUE(QmPracticeSwitchActive(true, 3, 2, 4, true));
}

TEST(QmPracticeMechanismRender, PracticeOwnsMechanismsWithoutSuppressingShadowOrSpectatorShots)
{
	const auto Practice = SItemViewSources::Resolve(false, false, true, false);
	EXPECT_FALSE(Practice.m_Snapshot);
	EXPECT_TRUE(Practice.m_Shadow);
	EXPECT_EQ(Practice.m_Shots, EItemWorld::PRACTICE);
	EXPECT_EQ(Practice.m_Pickups, EItemWorld::PRACTICE);
	const auto Playing = SItemViewSources::Resolve(false, false, true, true);
	EXPECT_FALSE(Playing.m_Snapshot);
	EXPECT_EQ(Playing.m_Shots, EItemWorld::PREDICTED);
	EXPECT_EQ(Playing.m_Pickups, EItemWorld::PRACTICE);
}

TEST(QmPracticeMechanismRender, MiniViewKeepsServerSnapshotWhileMainViewCanShowRecording)
{
	const auto Main = SItemViewSources::Resolve(false, true, true, true);
	EXPECT_TRUE(Main.m_Recorded);
	EXPECT_FALSE(Main.m_Snapshot);
	const auto Mini = SItemViewSources::Resolve(true, true, true, true);
	EXPECT_FALSE(Mini.m_Recorded);
	EXPECT_TRUE(Mini.m_Snapshot);
	EXPECT_FALSE(Mini.m_Shadow);
	EXPECT_EQ(Mini.m_Shots, EItemWorld::NONE);
	EXPECT_EQ(Mini.m_Pickups, EItemWorld::NONE);
}
