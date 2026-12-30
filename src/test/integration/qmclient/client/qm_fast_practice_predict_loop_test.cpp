#include <generated/protocol.h>

#include <game/client/components/qmclient/practice_branch_state.h>
#include <game/client/components/qmclient/practice_predict_plan.h>
#include <game/client/components/qmclient/practice_projectile_impacts.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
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

TEST(QmFastPracticePredictLoopRecovery, RescueKeepsAHeldHammerWithoutAnExtraAttackOrScroll)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_PredictWeapons = true;
	World.TuningList()->m_JetpackStrength = 0.0f;
	CNetObj_Character Snap{};
	Snap.m_HookedPlayer = -1;
	Snap.m_Weapon = WEAPON_HAMMER;
	Snap.m_AttackTick = 10;
	auto *pChar = new CCharacter(&World, 0, &Snap);
	World.InsertEntity(pChar);
	CNetObj_PlayerInput Physical{};
	Physical.m_TargetX = 1;
	Physical.m_Fire = 63;
	Physical.m_NextWeapon = 14;
	Physical.m_PrevWeapon = 2;
	pChar->OnDirectInput(&Physical);
	pChar->RebaseInput(QmBuildPracticeRelocationInput(*pChar->LatestInput()));
	EXPECT_EQ(pChar->LatestInput()->m_NextWeapon, 14);
	EXPECT_EQ(pChar->LatestInput()->m_PrevWeapon, 2);
	World.m_GameTick = 100;
	pChar->OnDirectInput(&Physical);
	EXPECT_EQ(pChar->GetAttackTick(), 10);
	Physical.m_Fire = 0;
	World.m_GameTick++;
	pChar->OnDirectInput(&Physical);
	EXPECT_EQ(pChar->GetAttackTick(), 10);
	Physical.m_Fire = 1;
	World.m_GameTick++;
	pChar->OnDirectInput(&Physical);
	EXPECT_EQ(pChar->GetAttackTick(), World.GameTick());
}

TEST(QmFastPracticePredictLoopRecovery, ServerPauseKeepsLastInputPhysicsInsteadOfFreezing)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_GameTick = 100;
	World.m_WorldConfig.m_PredictWeapons = true;

	CNetObj_Character Snap = {};
	Snap.m_HookState = HOOK_IDLE;
	Snap.m_HookedPlayer = -1;
	Snap.m_Weapon = WEAPON_HAMMER;
	Snap.m_AttackTick = 10;
	auto *pChar = new CCharacter(&World, 0, &Snap);
	World.InsertEntity(pChar);

	CCharacterCore Core = pChar->GetCore();
	Core.m_Pos = vec2(100.0f, 100.0f);
	Core.m_HookState = HOOK_GRABBED;
	Core.m_HookPos = vec2(200.0f, 100.0f);
	Core.SetHookedPlayer(-1);
	pChar->SetCore(Core);
	pChar->m_Pos = Core.m_Pos;

	// /pause 前角色按住钩子；暂停后服务器不再收新输入，但角色仍在世界里用上一份
	// 输入继续物理。分支世界直接 tick、不喂中性输入，钩子才会继续拉着 Tee 走。
	CNetObj_PlayerInput HookInput = {};
	HookInput.m_TargetX = 1;
	HookInput.m_Hook = 1;
	pChar->OnDirectInput(&HookInput);
	pChar->OnPredictedInput(&HookInput);
	const vec2 BeforePos = pChar->Core()->m_Pos;
	const float BeforeVelX = pChar->Core()->m_Vel.x;
	for(int I = 0; I < 3; ++I)
	{
		World.m_GameTick++;
		pChar->Tick();
	}
	EXPECT_FALSE(pChar->IsPredictedDead());
	EXPECT_EQ(pChar->Core()->m_HookState, HOOK_GRABBED);
	EXPECT_GT(pChar->Core()->m_Vel.x, BeforeVelX);
	EXPECT_EQ(pChar->Core()->m_Pos, BeforePos);

	// 暂停期间没有新开火边沿，不会误出锤；恢复后按下开火仍然能挥锤
	// （离开旁观不能把按住的开火或下一次点击吞进冷却）。
	EXPECT_EQ(pChar->GetAttackTick(), 10);
	CNetObj_PlayerInput Press = *pChar->LatestInput();
	Press.m_Fire = QmInputCounterAfterEvent(Press.m_Fire, 1);
	pChar->OnDirectInput(&Press);
	EXPECT_EQ(pChar->GetAttackTick(), World.m_GameTick);
}

TEST(QmFastPracticePredictLoopRecovery, ServerSpecPauseKeepsGroundHookAndReleasesPlayerHook)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_WorldConfig.m_PredictWeapons = true;
	CNetObj_Character Snap = {};
	Snap.m_HookState = HOOK_IDLE;
	Snap.m_HookedPlayer = -1;
	Snap.m_Weapon = WEAPON_HAMMER;

	auto *pGroundHook = new CCharacter(&World, 0, &Snap);
	World.InsertEntity(pGroundHook);
	CCharacterCore GroundCore = pGroundHook->GetCore();
	GroundCore.m_Pos = vec2(100.0f, 100.0f);
	GroundCore.m_HookState = HOOK_GRABBED;
	GroundCore.m_HookPos = vec2(160.0f, 60.0f);
	GroundCore.m_HookDir = vec2(1.0f, -1.0f);
	GroundCore.m_TriggeredEvents = COREEVENT_AIR_JUMP;
	GroundCore.SetHookedPlayer(-1);
	pGroundHook->SetCore(GroundCore);

	auto *pTarget = new CCharacter(&World, 2, &Snap);
	World.InsertEntity(pTarget);
	Snap.m_X = 256;
	auto *pPlayerHook = new CCharacter(&World, 1, &Snap);
	World.InsertEntity(pPlayerHook);
	CCharacterCore PlayerCore = pPlayerHook->GetCore();
	PlayerCore.m_Pos = vec2(200.0f, 100.0f);
	PlayerCore.m_HookState = HOOK_GRABBED;
	PlayerCore.m_HookPos = vec2(100.0f, 100.0f);
	PlayerCore.SetHookedPlayer(2);
	pPlayerHook->SetCore(PlayerCore);

	// 服务器 CCharacter::Pause(true) 只断开挂在玩家身上的钩子；
	// 挂在墙/地面上的钩子随隐藏角色保留在核心状态里。
	QmApplyPracticeServerSpecPause(pGroundHook, World);
	EXPECT_TRUE(pGroundHook->IsPredictedDead());
	EXPECT_EQ(World.GetAliveCharacterById(0), nullptr);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], nullptr);
	EXPECT_EQ(pGroundHook->Core()->m_HookState, HOOK_GRABBED);
	EXPECT_EQ(pGroundHook->Core()->HookedPlayer(), -1);
	EXPECT_NEAR(pGroundHook->Core()->m_HookPos.x, 160.0f, 0.001f);
	EXPECT_NEAR(pGroundHook->Core()->m_HookPos.y, 60.0f, 0.001f);
	EXPECT_EQ(pGroundHook->Core()->m_TriggeredEvents, 0);

	QmApplyPracticeServerSpecPause(pPlayerHook, World);
	EXPECT_TRUE(pPlayerHook->IsPredictedDead());
	EXPECT_EQ(pPlayerHook->Core()->m_HookState, HOOK_RETRACTED);
	EXPECT_EQ(pPlayerHook->Core()->HookedPlayer(), -1);
	EXPECT_NEAR(pPlayerHook->Core()->m_HookPos.x, 200.0f, 0.001f);
	EXPECT_NEAR(pPlayerHook->Core()->m_HookPos.y, 100.0f, 0.001f);

	// 落地静止判定用的是服务器 CanSpec 口径：站在地面且本 tick 没有位移。
	EXPECT_FALSE(QmPracticeCanServerSpecPause(pGroundHook));
	pGroundHook->SetPredictedDead(false);
	EXPECT_EQ(World.GetAliveCharacterById(0), pGroundHook);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], pGroundHook->Core());
	EXPECT_EQ(pGroundHook->Core()->m_HookState, HOOK_GRABBED);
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

namespace
{
	CProjectile *FirePracticeShot(CGameWorld &World, int Owner, float X, int Type = WEAPON_GUN, bool Explosive = false, float Direction = 1.0f)
	{
		return new CProjectile(&World, Type, Owner, vec2(X, 112), vec2(Direction, 0), 30, false, Explosive, -1);
	}
}

TEST(QmPracticeProjectileImpacts, ReboundReportsTheOldTrajectoryAtEachWall)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(2, 3, TILE_SOLID);
	Map.SetGameTile(5, 3, TILE_SOLID);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_WorldConfig.m_IsSolo = true;
	World.TuningList()->m_GunCurvature = 0.0f;
	World.TuningList()->m_GunSpeed = 4000.0f;
	FirePracticeShot(World, 0, 144)->SetBouncing(1);

	CPracticeProjectileImpacts Impacts;
	for(int Tick = 101; Tick <= 103; ++Tick)
	{
		World.m_GameTick = Tick;
		Impacts.BeginStep(World, 0, -1);
		World.Tick();
		const auto Hits = Impacts.FinishStep(World);
		ASSERT_EQ(Hits.size(), 1u);
		EXPECT_EQ(Hits[0].m_StartTick, Tick - 1);
		EXPECT_FLOAT_EQ(Hits[0].m_StartVel.x, Tick == 102 ? -1.0f : 1.0f);
	}
}

TEST(QmPracticeProjectileImpacts, OneSurvivorCanCoverMultipleOldShotsAcrossTheFirstMismatch)
{
	CPredictionTestWorld Before;
	FirePracticeShot(Before, 0, 100.005f);
	FirePracticeShot(Before, 0, 100.025f);
	FirePracticeShot(Before, 0, 100.0f, WEAPON_GUN, false, 1.015f);
	FirePracticeShot(Before, 0, 100.0f, WEAPON_GUN, false, 1.005f);
	FirePracticeShot(Before, 0, 100.0f);
	CPredictionTestWorld After;
	FirePracticeShot(After, 0, 100.0f);
	CPracticeProjectileImpacts Impacts;
	Impacts.BeginStep(Before, 0, -1);
	const auto Hits = Impacts.FinishStep(After);
	ASSERT_EQ(Hits.size(), 2u);
	EXPECT_FLOAT_EQ(Hits[0].m_StartVel.x, 1.015f);
	EXPECT_FLOAT_EQ(Hits[1].m_StartPos.x, 100.025f);
}

TEST(QmPracticeProjectileImpacts, ReorderedBurstKeepsEveryMissingShotInTheOriginalOrder)
{
	CPredictionTestWorld Before;
	CPredictionTestWorld After;
	for(int Tick = 100; Tick < 140; ++Tick)
	{
		Before.m_GameTick = Tick;
		FirePracticeShot(Before, Tick % 2, 120.0f);
	}
	FirePracticeShot(Before, 1, 120.0f);
	for(int Tick = 139; Tick >= 100; --Tick)
	{
		if(Tick == 139 || Tick == 124 || Tick == 102)
			continue;
		After.m_GameTick = Tick;
		FirePracticeShot(After, Tick % 2, 120.0f);
	}
	// 新出现的另一名参与者的枪弹不能吞掉同 tick 本体的命中。
	After.m_GameTick = 124;
	FirePracticeShot(After, 1, 120.0f);
	CPracticeProjectileImpacts Impacts;
	Impacts.BeginStep(Before, 0, 1);
	const auto Hits = Impacts.FinishStep(After);
	ASSERT_EQ(Hits.size(), 4u);
	EXPECT_EQ(Hits[0].m_StartTick, 139);
	EXPECT_EQ(Hits[1].m_StartTick, 139);
	EXPECT_EQ(Hits[2].m_StartTick, 124);
	EXPECT_EQ(Hits[3].m_StartTick, 102);
}

TEST(QmPracticeProjectileImpacts, ExcludesOtherOwnersAndOnlyDefersExplosionsToDDRace)
{
	CPredictionTestWorld World;
	FirePracticeShot(World, 2, 10.0f);
	FirePracticeShot(World, 0, 20.0f, WEAPON_GRENADE);
	FirePracticeShot(World, 1, 30.0f, WEAPON_GUN, true);
	FirePracticeShot(World, 1, 40.0f, WEAPON_SHOTGUN);
	FirePracticeShot(World, -1, 50.0f);
	FirePracticeShot(World, 0, 60.0f);
	CPredictionTestWorld Empty;
	CPracticeProjectileImpacts Impacts;
	World.m_WorldConfig.m_IsDDRace = true;
	Impacts.BeginStep(World, 0, 1);
	const auto Race = Impacts.FinishStep(Empty);
	ASSERT_EQ(Race.size(), 2u);
	EXPECT_FLOAT_EQ(Race[0].m_StartPos.x, 60);
	EXPECT_FLOAT_EQ(Race[1].m_StartPos.x, 40);

	World.m_WorldConfig.m_IsDDRace = false;
	Impacts.BeginStep(World, 0, 1);
	const auto Both = Impacts.FinishStep(Empty);
	ASSERT_EQ(Both.size(), 4u);
	EXPECT_TRUE(Both[2].m_Explosive);
	EXPECT_EQ(Both[3].m_Type, WEAPON_GRENADE);
	Impacts.BeginStep(World, 0, -1);
	const auto Solo = Impacts.FinishStep(Empty);
	ASSERT_EQ(Solo.size(), 2u);
	EXPECT_FLOAT_EQ(Solo[0].m_StartPos.x, 60);
	EXPECT_FLOAT_EQ(Solo[1].m_StartPos.x, 20);
}

TEST(QmPracticeProjectileImpacts, StableAndReorderedShotsReuseTheCapturedStorage)
{
	CPredictionTestWorld Before;
	CPredictionTestWorld After;
	for(int i = 0; i < 16; ++i)
	{
		FirePracticeShot(Before, 0, static_cast<float>(i));
		FirePracticeShot(After, 0, static_cast<float>(15 - i));
	}
	CPracticeProjectileImpacts Impacts;
	Impacts.BeginStep(Before, 0, -1);
	ASSERT_TRUE(Impacts.FinishStep(After).empty());

	size_t Attempts;
	bool Stable, Reordered;
	{
		CPredictionAllocationFailure Counter(1024);
		Impacts.BeginStep(Before, 0, -1);
		Stable = Impacts.FinishStep(Before).empty();
		Impacts.BeginStep(Before, 0, -1);
		Reordered = Impacts.FinishStep(After).empty();
		Attempts = Counter.Attempts();
	}
	EXPECT_TRUE(Stable);
	EXPECT_TRUE(Reordered);
	EXPECT_EQ(Attempts, 0u);
}
