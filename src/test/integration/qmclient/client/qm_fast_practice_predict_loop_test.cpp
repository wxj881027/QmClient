#include <generated/protocol.h>

#include <game/client/components/qmclient/practice_branch_state.h>
#include <game/client/components/qmclient/practice_predict_plan.h>

#include <gtest/gtest.h>
#include <test/support/prediction_world.h>

#include <algorithm>
#include <vector>

// 预测循环的恢复路径：快速练习接管预测后，服务器重进、暂停恢复与分身
// 晚接入都要求 tick 计划、参与权重绑和事件平移保持同一份节拍。
// 这里组合三条生产策略的实际输出，防止某一环单独改动后恢复首帧错位。

namespace
{
	// 与 IClient::CONN_MAIN 的值一致。
	constexpr int CONN_MAIN = 0;

	CGameWorld::CPredictedEvent SoundEvent(int Id, int Tick)
	{
		return CGameWorld::CPredictedEvent(NETEVENTTYPE_SOUNDWORLD, vec2(0.0f, 0.0f), Id, Tick, 0);
	}

	int CountEventsBeforeTick(const std::vector<CGameWorld::CPredictedEvent> &vEvents, int Tick)
	{
		return (int)std::count_if(vEvents.begin(), vEvents.end(), [Tick](const CGameWorld::CPredictedEvent &Event) {
			return Event.m_Tick < Tick;
		});
	}
}

TEST(QmFastPracticePredictLoopRecovery, CatchUpPublishesOnlyAtTheFinalTick)
{
	// 本地经过四个 tick，分支世界停在 4800：循环补齐 4801..4804。
	CPracticeClock Clock;
	Clock.Start(4800, 0);
	ASSERT_TRUE(Clock.Advance(4 * time_freq() / 50, 50));
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(4800, Clock.Tick(), 0, true);
	ASSERT_EQ(Plan.m_FirstTick, 4801);
	ASSERT_EQ(Plan.StepCount(), 4);

	const SPracticePublishActions First = QmResolvePracticePublishActions(Plan, 4801);
	EXPECT_FALSE(First.m_CapturePreviousFrame);
	EXPECT_FALSE(First.m_PublishPrevRole);
	EXPECT_FALSE(First.m_PublishPrevOthers);
	EXPECT_FALSE(First.m_PublishPredRole);
	EXPECT_FALSE(First.m_PublishPredOthers);

	const SPracticePublishActions Middle = QmResolvePracticePublishActions(Plan, 4802);
	EXPECT_FALSE(Middle.m_PublishPredRole);
	EXPECT_FALSE(Middle.m_PublishPredOthers);

	// 末帧才发布上一世界与本体核心，其他玩家也在同一 tick 收口。
	const SPracticePublishActions Last = QmResolvePracticePublishActions(Plan, 4804);
	EXPECT_TRUE(Last.m_CapturePreviousFrame);
	EXPECT_TRUE(Last.m_PublishPrevRole);
	EXPECT_TRUE(Last.m_PublishPrevOthers);
	EXPECT_TRUE(Last.m_PublishPredRole);
	EXPECT_TRUE(Last.m_PublishPredOthers);
}

TEST(QmFastPracticePredictLoopRecovery, RejoinHoldsTheFrozenBaseThenCatchesUpAfterRebind)
{
	const int GraceTicks = QmPracticeTransientGraceTicks(66);
	// 重进后的前两帧角色还解析不出：冻结分支世界，不推进 tick。
	EXPECT_EQ(QmResolvePracticeTransientFailure(1, GraceTicks), EQmPracticeTransientFailureAction::HOLD);
	EXPECT_EQ(QmResolvePracticeTransientFailure(2, GraceTicks), EQmPracticeTransientFailureAction::HOLD);

	// 下一次解析成功，本体换到新 id；分身 id 不变，检查点只随本体迁移。
	const int aLocalIds[NUM_DUMMIES] = {9, 3};
	const SQmPracticeRebindDecision Rebind = QmResolvePracticeRebind(aLocalIds, CONN_MAIN, 5, 3, true);
	ASSERT_TRUE(Rebind.m_Changed);
	EXPECT_EQ(Rebind.m_LocalClientId, 9);
	EXPECT_EQ(Rebind.m_DummyClientId, 3);
	EXPECT_TRUE(Rebind.m_MigrateLocalState);
	EXPECT_FALSE(Rebind.m_MigrateDummyState);

	// 冻结期间世界停在 4800；恢复后从 4801 补齐到服务器预测 tick。
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(4800, 4803, 0, true);
	EXPECT_EQ(Plan.m_FirstTick, 4801);
	EXPECT_EQ(Plan.StepCount(), 3);
	EXPECT_TRUE(QmResolvePracticePublishActions(Plan, 4803).m_PublishPredOthers);
}

TEST(QmFastPracticePredictLoopRecovery, PauseResumeShiftLeavesNoBacklogBeforeTheFirstTick)
{
	// 服务器暂停恢复后分支时钟整体前移 6 tick，事件队列随世界一起平移。
	CPredictedEventQueue vEvents = {SoundEvent(1, 4801), SoundEvent(2, 4805)};
	ASSERT_TRUE(vEvents.ShiftTicks(6, QmTickShift::EMode::COMMIT));

	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(4806, 4808, 0, true);
	ASSERT_EQ(Plan.m_FirstTick, 4807);

	// 恢复后的第一帧之前没有积压事件，不会集中播放暂停期间的音效。
	EXPECT_EQ(CountEventsBeforeTick(vEvents.Entries(), Plan.m_FirstTick), 0);
	EXPECT_EQ(vEvents.Entries()[0].m_Tick, 4807);
	EXPECT_EQ(vEvents.Entries()[1].m_Tick, 4811);
}

TEST(QmFastPracticePredictLoopRecovery, SpectatingDoesNotSwingEitherHammerAndTheNextPressStillWorks)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_PredictWeapons = true;
	World.TuningList()->m_JetpackStrength = 0.0f;
	for(int Id : {0, 1})
	{
		CNetObj_Character Snap = {};
		Snap.m_X = Id * 256;
		Snap.m_HookedPlayer = -1;
		Snap.m_Weapon = WEAPON_HAMMER;
		Snap.m_AttackTick = 10;
		auto *pChar = new CCharacter(&World, Id, &Snap);
		World.InsertEntity(pChar);

		// 本体已经松手，分身仍在按住。首份输入建立各自的计数历史。
		CNetObj_PlayerInput Input = {};
		Input.m_TargetX = 1;
		Input.m_Fire = Id == 0 ? 6 : 13;
		pChar->OnDirectInput(&Input);
	}

	for(int Tick = 100; Tick <= 102; ++Tick)
	{
		World.m_GameTick = Tick;
		for(int Id : {0, 1})
		{
			SCOPED_TRACE(Id);
			CCharacter *pChar = World.GetCharacterById(Id);
			ASSERT_NE(pChar, nullptr);
			const auto Input = QmBuildPracticeSpectatorInput(*pChar->LatestInput());
			pChar->OnDirectInput(&Input);
			EXPECT_EQ(pChar->GetAttackTick(), 10);
			EXPECT_EQ(pChar->LatestInput()->m_Fire, Id == 0 ? 6 : 14);
		}
	}

	World.m_GameTick++;
	for(int Id : {0, 1})
	{
		CCharacter *pChar = World.GetCharacterById(Id);
		ASSERT_NE(pChar, nullptr);
		CNetObj_PlayerInput Press = *pChar->LatestInput();
		Press.m_Fire = QmInputCounterAfterEvent(Press.m_Fire, 1);
		pChar->OnDirectInput(&Press);
		EXPECT_EQ(pChar->GetAttackTick(), World.GameTick());
	}
}

TEST(QmFastPracticePredictLoopRecovery, LateDummyAttachLeavesTheOtherCoreToTheMainLoop)
{
	// 分身晚接入：旧 id 7（重连中），新 id 3，检查点需要迁移到新 id。
	const int aLocalIds[NUM_DUMMIES] = {9, 3};
	const SQmPracticeRebindDecision Rebind = QmResolvePracticeRebind(aLocalIds, CONN_MAIN, 9, 7, true);
	ASSERT_EQ(Rebind.m_DummyClientId, 3);
	EXPECT_TRUE(Rebind.m_MigrateDummyState);

	// 关闭快速输入作用于他人：他人最终 tick 落在视觉循环范围之外，
	// 主循环已在真实末帧发布过他人核心，外推帧不再写他人。
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(104, 104, 6, false);
	EXPECT_EQ(Plan.m_FinalTickOthers, 104);
	EXPECT_FALSE(Plan.Covers(Plan.m_FinalTickOthers));

	for(int Tick = Plan.m_FirstTick; Tick <= Plan.m_FinalTickSelf; Tick++)
	{
		const SPracticePublishActions Actions = QmResolvePracticePublishActions(Plan, Tick);
		EXPECT_FALSE(Actions.m_PublishPrevOthers) << "tick " << Tick;
		EXPECT_FALSE(Actions.m_PublishPredOthers) << "tick " << Tick;
	}
}

TEST(QmFastPracticePredictLoopRecovery, VisualOthersExtensionPublishesEveryoneAtTheVisualFinalTick)
{
	// 打开快速输入作用于他人时，其他玩家与本体都在视觉末帧收口。
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(104, 104, 6, true);
	EXPECT_EQ(Plan.m_FinalTickOthers, 110);

	for(int Tick = Plan.m_FirstTick; Tick <= Plan.m_FinalTickSelf; Tick++)
	{
		const SPracticePublishActions Actions = QmResolvePracticePublishActions(Plan, Tick);
		const bool Final = Tick == 110;
		EXPECT_EQ(Actions.m_PublishPrevOthers, Final) << "tick " << Tick;
		EXPECT_EQ(Actions.m_PublishPredOthers, Final) << "tick " << Tick;
		EXPECT_EQ(Actions.m_PublishPredRole, Final) << "tick " << Tick;
	}
}
