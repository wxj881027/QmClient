#include <generated/protocol.h>

#include <game/client/components/qmclient/practice_predict_publish.h>
#include <game/collision.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

// 预测状态写回的运行时行为。生产代码把 CGameClient 字段转发给模板，
// 测试用同形状的记录槽位接收写回，世界与角色仍是生产类型。
// 覆盖：快照入口、追赶循环的上一帧/当前帧分界、外推帧不写他人核心、
//       200 tick 位置环索引。

namespace
{
	// 与 CGameClient 写回槽位一一对应的记录结构。
	class CTestPracticePredictSink
	{
	public:
		CGameWorld m_PredictedWorld;
		CPredictionRenderFrame m_PreviousPrediction;
		CCharacterCore m_PredictedChar;
		SPreviousPrediction m_PredictedPrevChar;
		CCharacterCore m_aPredicted[MAX_CLIENTS];
		SPreviousPrediction m_aPrevPredicted[MAX_CLIENTS];
		int m_PredictedTick = 0;

		CGameWorld &PredictedWorld() { return m_PredictedWorld; }
		CPredictionRenderFrame &PreviousPrediction() { return m_PreviousPrediction; }
		CCharacterCore &PredictedChar() { return m_PredictedChar; }
		SPreviousPrediction &PredictedPrevChar() { return m_PredictedPrevChar; }
		CCharacterCore &ClientPredicted(int ClientId) { return m_aPredicted[ClientId]; }
		SPreviousPrediction &ClientPrevPredicted(int ClientId) { return m_aPrevPredicted[ClientId]; }
	};

	// 只提供空碰撞与默认 tuning，足以构造快照角色；本测试不推进世界物理。
	class CPracticePredictPublishRuntime : public ::testing::Test
	{
	protected:
		CCollision m_Collision;
		CTuningParams m_aTuning[NUM_TUNEZONES];
		CGameWorld m_Source;
		CCharacter *m_pLocalChar = nullptr;
		CCharacter *m_pDummyChar = nullptr;

		CCharacter *AddCharacter(int ClientId, vec2 Pos)
		{
			CNetObj_Character Obj = {};
			Obj.m_X = round_to_int(Pos.x);
			Obj.m_Y = round_to_int(Pos.y);
			CCharacter *pChar = new CCharacter(&m_Source, ClientId, &Obj, nullptr);
			// 构造函数只建对象；注册到世界后 GetCharacterById 才能找到。
			m_Source.InsertEntity(pChar);
			return pChar;
		}

		void MoveCharacter(CCharacter *pChar, vec2 Pos)
		{
			CCharacterCore Core = pChar->GetCore();
			Core.m_Pos = Pos;
			pChar->SetCore(Core);
		}

		void SetUp() override
		{
			m_Source.Init(&m_Collision, m_aTuning, nullptr);
			m_Source.m_GameTick = 104;
			m_pLocalChar = AddCharacter(4, vec2(320.0f, 160.0f));
			m_pDummyChar = AddCharacter(7, vec2(640.0f, 320.0f));
		}
	};
}

TEST_F(CPracticePredictPublishRuntime, SnapshotPublishesWorldAndBothCores)
{
	CTestPracticePredictSink Sink;
	QmPublishPracticeWorldSnapshot(Sink, m_Source, 4, 7, Sink.m_PredictedTick);

	EXPECT_EQ(Sink.m_PredictedTick, 104);
	EXPECT_EQ(Sink.m_PredictedWorld.GameTick(), 104);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 104);
	ASSERT_NE(Sink.m_PredictedWorld.GetCharacterById(4), nullptr);
	ASSERT_NE(Sink.m_PredictedWorld.GetCharacterById(7), nullptr);
	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_PredictedPrevChar.m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 640.0f);
}

TEST_F(CPracticePredictPublishRuntime, FailedFrameReservationKeepsOldWorldFrameAndCore)
{
	CGameWorld Candidate;
	size_t Allocations = 0;
	{
		CPredictionAllocationFailure Counter(1024);
		ASSERT_TRUE(Candidate.CopyWorldClean(&m_Source));
		Allocations = Counter.Attempts();
	}
	ASSERT_GT(Allocations, 0u);
	CTestPracticePredictSink Sink;
	Sink.m_PredictedWorld.m_GameTick = 80;
	CGameWorld Previous;
	Previous.m_GameTick = 79;
	ASSERT_TRUE(Previous.CaptureRenderFrame(Sink.m_PreviousPrediction));
	Sink.m_PredictedTick = 80;
	Sink.m_PredictedChar.m_Pos = vec2(32, 16);
	bool Published, Triggered;
	{
		CPredictionAllocationFailure Failure(Allocations);
		Published = QmPublishPracticeWorldSnapshot(Sink, m_Source, 4, 7, Sink.m_PredictedTick);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_FALSE(Published);
	EXPECT_EQ(Sink.m_PredictedTick, 80);
	EXPECT_EQ(Sink.m_PredictedWorld.GameTick(), 80);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 79);
	EXPECT_EQ(Sink.m_PredictedChar.m_Pos, vec2(32, 16));
	EXPECT_TRUE(QmPublishPracticeWorldSnapshot(Sink, m_Source, 4, 7, Sink.m_PredictedTick));
	EXPECT_EQ(Sink.m_PredictedTick, 104);
}

TEST_F(CPracticePredictPublishRuntime, SnapshotSkipsTheDummyCoreWhenItIsNotAttached)
{
	CTestPracticePredictSink Sink;
	Sink.m_aPredicted[7].m_Pos = vec2(1.0f, 2.0f);
	Sink.m_aPrevPredicted[7].m_Pos = vec2(1.0f, 2.0f);

	QmPublishPracticeWorldSnapshot(Sink, m_Source, 4, -1, Sink.m_PredictedTick);

	// 世界整体复制仍包含分身实体，但分身核心不写回。
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 1.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[7].m_Pos.x, 1.0f);
}

TEST_F(CPracticePredictPublishRuntime, CatchUpPublishesPreviousOnlyAtTheFinalTick)
{
	CTestPracticePredictSink Sink;
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	// 中间 tick 不写上一帧。
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 101, false, 4);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 0);
	EXPECT_EQ(Sink.m_PreviousPrediction.FindPreviousCharacter(4), nullptr);

	// 在末帧步进前保存本体和分身的上一帧核心。
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 104);
	ASSERT_NE(Sink.m_PreviousPrediction.FindPreviousCharacter(4), nullptr);
	ASSERT_NE(Sink.m_PreviousPrediction.FindPreviousCharacter(7), nullptr);
	EXPECT_EQ(Sink.m_PreviousPrediction.FindPreviousCharacter(4)->m_Pos, vec2(320, 160));
	EXPECT_EQ(Sink.m_PreviousPrediction.FindPreviousCharacter(7)->m_Pos, vec2(640, 320));
	EXPECT_FLOAT_EQ(Sink.m_PredictedPrevChar.m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[7].m_Pos.x, 640.0f);
}

TEST_F(CPracticePredictPublishRuntime, StepPublishesPreviousAndCurrentCoresSeparately)
{
	CTestPracticePredictSink Sink;
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4);
	// 模拟这一步移动了本体与分身。
	MoveCharacter(m_pLocalChar, vec2(400.0f, 200.0f));
	MoveCharacter(m_pDummyChar, vec2(700.0f, 300.0f));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 4);

	// 上一帧保持步进前位置，当前帧写入步进后位置。
	EXPECT_FLOAT_EQ(Sink.m_PredictedPrevChar.m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 400.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 400.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 700.0f);
}

TEST_F(CPracticePredictPublishRuntime, CameraAndPreviousRoleRetainThePreStepHookWeaponAndPosition)
{
	CTestPracticePredictSink Sink;
	const auto Plan = QmBuildPracticePredictTickPlan(103, 104, 0, true);
	auto Core = m_pLocalChar->GetCore();
	Core.m_Pos.x = 320.25f;
	Core.SetHookedPlayer(7);
	Core.m_HookState = HOOK_GRABBED;
	Core.m_aWeapons[WEAPON_GRENADE].m_Got = true;
	m_pLocalChar->SetCore(Core);
	ASSERT_TRUE(QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4));

	Core.m_Pos.x = 325.75f;
	Core.SetHookedPlayer(-1);
	Core.m_HookState = HOOK_IDLE;
	Core.m_aWeapons[WEAPON_GRENADE].m_Got = false;
	m_pLocalChar->SetCore(Core);
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 4);

	const auto *pPrevious = Sink.m_PreviousPrediction.FindPreviousCharacter(4);
	ASSERT_NE(pPrevious, nullptr);
	const SPreviousPrediction *apSamples[] = {pPrevious, &Sink.m_PredictedPrevChar, &Sink.m_aPrevPredicted[4]};
	for(const auto *pSample : apSamples)
	{
		EXPECT_FLOAT_EQ(pSample->m_Pos.x, 320.25f);
		EXPECT_EQ(pSample->HookedPlayer(), 7);
		EXPECT_EQ(pSample->m_HookState, HOOK_GRABBED);
		EXPECT_TRUE(pSample->m_aHasWeapon[WEAPON_GRENADE]);
	}
	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 325.75f);
	EXPECT_EQ(Sink.m_aPredicted[4].HookedPlayer(), -1);
	EXPECT_FALSE(Sink.m_aPredicted[4].m_aWeapons[WEAPON_GRENADE].m_Got);
}

TEST_F(CPracticePredictPublishRuntime, EachPhaseReadsItsOwnRegisteredCharacters)
{
	CTestPracticePredictSink Sink;
	const auto Plan = QmBuildPracticePredictTickPlan(103, 104, 0, true);
	const int Last = MAX_CLIENTS - 1;
	auto *pLeaving = AddCharacter(Last, vec2(800, 400));
	Sink.m_aPredicted[Last].m_Pos = vec2(1, 1);
	Sink.m_aPrevPredicted[64].m_Pos = vec2(2, 2);
	ASSERT_TRUE(QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4));
	pLeaving->Destroy();
	AddCharacter(64, vec2(480, 40));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 4);

	EXPECT_EQ(Sink.m_aPrevPredicted[Last].m_Pos, vec2(800, 400));
	EXPECT_EQ(Sink.m_aPredicted[Last].m_Pos, vec2(1, 1));
	EXPECT_EQ(Sink.m_aPrevPredicted[64].m_Pos, vec2(2, 2));
	EXPECT_EQ(Sink.m_aPredicted[64].m_Pos, vec2(480, 40));
}

TEST_F(CPracticePredictPublishRuntime, VisualExtrapolationStopsOtherCoresAtTheRealFinalTick)
{
	CTestPracticePredictSink Sink;
	// 主循环先跑到真实末帧 104，发布本体与分身。
	const SPracticePredictTickPlan MainPlan = QmBuildPracticePredictTickPlan(100, 104, 0, true);
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, MainPlan, 104, false, 4);
	MoveCharacter(m_pLocalChar, vec2(400.0f, 200.0f));
	MoveCharacter(m_pDummyChar, vec2(700.0f, 300.0f));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, MainPlan, 104, 4);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 400.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 700.0f);

	// 视觉循环接管后关闭他人外推：外推帧只更新本体。
	const SPracticePredictTickPlan VisualPlan = QmBuildPracticePredictTickPlan(104, 104, 6, false);
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, VisualPlan, 110, true, 4);
	MoveCharacter(m_pLocalChar, vec2(420.0f, 210.0f));
	MoveCharacter(m_pDummyChar, vec2(900.0f, 500.0f));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, VisualPlan, 110, 4);

	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 420.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 700.0f);
}

TEST_F(CPracticePredictPublishRuntime, RepeatedPublishAtTheFinalTickKeepsTheSameState)
{
	CTestPracticePredictSink Sink;
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4);
	MoveCharacter(m_pLocalChar, vec2(400.0f, 200.0f));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 4);
	const CCharacterCore FirstPredicted = Sink.m_aPredicted[4];
	const int FirstTick = Sink.m_PredictedTick;

	// 重复调用是纯赋值：状态与预测 tick 都不累计、不抖动。
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 4);
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 4);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, FirstPredicted.m_Pos.x);
	EXPECT_EQ(Sink.m_PredictedTick, FirstTick);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 104);
}

TEST_F(CPracticePredictPublishRuntime, CopyToPredictedOnlyHappensAtTheFinalTick)
{
	CTestPracticePredictSink Sink;
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	// 中间 tick 即使请求复制当前世界也不执行，视觉循环只在末帧接管预测世界。
	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 101, true, 4);
	EXPECT_EQ(Sink.m_PredictedWorld.GameTick(), 0);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 0);

	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, true, 4);
	EXPECT_EQ(Sink.m_PredictedWorld.GameTick(), 104);
	EXPECT_EQ(Sink.m_PreviousPrediction.GameTick(), 104);
}

TEST_F(CPracticePredictPublishRuntime, SnapshotWithoutLocalCharacterStillPublishesWorld)
{
	// 重进后的第一帧本地角色可能尚未解析出来；世界快照照常发布，
	// 本体核心保持旧值，不能把空指针写成零位置。
	CTestPracticePredictSink Sink;
	Sink.m_PredictedChar.m_Pos = vec2(11.0f, 22.0f);
	Sink.m_PredictedPrevChar.m_Pos = vec2(33.0f, 44.0f);

	QmPublishPracticeWorldSnapshot(Sink, m_Source, 99, 7, Sink.m_PredictedTick);

	EXPECT_EQ(Sink.m_PredictedTick, 104);
	EXPECT_EQ(Sink.m_PredictedWorld.GameTick(), 104);
	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 11.0f);
	EXPECT_FLOAT_EQ(Sink.m_PredictedPrevChar.m_Pos.x, 33.0f);
	// 分身角色仍在世界里，核心正常写回。
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 640.0f);
}

TEST_F(CPracticePredictPublishRuntime, SnapshotSkipsAMissingDummyCharacter)
{
	CTestPracticePredictSink Sink;
	Sink.m_aPredicted[9].m_Pos = vec2(1.0f, 2.0f);
	Sink.m_aPrevPredicted[9].m_Pos = vec2(1.0f, 2.0f);

	// 分身连接已建立但角色实体不在世界（晚接入的空窗期）。
	QmPublishPracticeWorldSnapshot(Sink, m_Source, 4, 9, Sink.m_PredictedTick);

	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[9].m_Pos.x, 1.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[9].m_Pos.x, 1.0f);
}

TEST_F(CPracticePredictPublishRuntime, MissingLocalCharacterSkipsRoleCoresButPublishesOthers)
{
	CTestPracticePredictSink Sink;
	Sink.m_PredictedPrevChar.m_Pos = vec2(11.0f, 22.0f);
	Sink.m_PredictedChar.m_Pos = vec2(33.0f, 44.0f);
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	QmPublishPracticePredictionBeforeStep(Sink, m_Source, Plan, 104, false, 99);
	MoveCharacter(m_pLocalChar, vec2(400.0f, 200.0f));
	MoveCharacter(m_pDummyChar, vec2(700.0f, 300.0f));
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 104, 99);

	// 本体核心不写；其他玩家核心每个 tick 都按世界实际角色发布。
	EXPECT_FLOAT_EQ(Sink.m_PredictedPrevChar.m_Pos.x, 11.0f);
	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 33.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPrevPredicted[4].m_Pos.x, 320.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 400.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[7].m_Pos.x, 700.0f);
}

TEST_F(CPracticePredictPublishRuntime, IntermediateStepDoesNotPublishCurrentCores)
{
	CTestPracticePredictSink Sink;
	Sink.m_PredictedChar.m_Pos = vec2(11.0f, 22.0f);
	Sink.m_aPredicted[4].m_Pos = vec2(33.0f, 44.0f);
	const SPracticePredictTickPlan Plan = QmBuildPracticePredictTickPlan(100, 104, 0, true);

	// 追赶循环的中间 tick 只推进世界；当前帧核心留到末帧统一发布。
	QmPublishPracticePredictionAfterStep(Sink, m_Source, Plan, 101, 4);

	EXPECT_FLOAT_EQ(Sink.m_PredictedChar.m_Pos.x, 11.0f);
	EXPECT_FLOAT_EQ(Sink.m_aPredicted[4].m_Pos.x, 33.0f);
}

TEST_F(CPracticePredictPublishRuntime, PositionsRingUsesTheTickModuloSlot)
{
	CPracticePositionHistory Local;
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 0);
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 199);
	ASSERT_NE(Local.Find(0), nullptr);
	ASSERT_NE(Local.Find(199), nullptr);
	EXPECT_FLOAT_EQ(Local.Find(0)->x, 320.0f);
	EXPECT_FLOAT_EQ(Local.Find(199)->x, 320.0f);

	// 305 与 105 共用同一个环槽。新样本覆盖后不能再按旧 tick 读出来。
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 105);
	ASSERT_NE(Local.Find(105), nullptr);
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 305);
	EXPECT_EQ(Local.Find(105), nullptr);
	ASSERT_NE(Local.Find(305), nullptr);
	EXPECT_FLOAT_EQ(Local.Find(305)->x, 320.0f);
	EXPECT_EQ(Local.Find(1), nullptr);
}

TEST_F(CPracticePredictPublishRuntime, PracticeInterpolationUsesLocalClockAndSeparateTeePositions)
{
	CPracticeClock Clock;
	Clock.Start(304, 0);
	ASSERT_TRUE(Clock.Advance(3 * time_freq() / 100, 50));
	CPracticePositionHistory Local;
	CPracticePositionHistory Dummy;
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 304);
	QmPublishPracticePredictedPosition(Dummy, m_Source, 7, 304);
	MoveCharacter(m_pLocalChar, vec2(340.0f, 0.0f));
	QmPublishPracticePredictedPosition(Local, m_Source, 4, 305);
	QmPublishPracticePredictedPosition(Dummy, m_Source, 7, 305);

	const vec2 Fallback(-1.0f, -1.0f);
	EXPECT_FLOAT_EQ(Local.Interpolate(Clock.Tick(), Clock.IntraTick(), Fallback).x, 330.0f);
	EXPECT_FLOAT_EQ(Dummy.Interpolate(Clock.Tick(), Clock.IntraTick(), Fallback).x, 640.0f);
	EXPECT_FLOAT_EQ(Local.Interpolate(306, Clock.IntraTick(), Fallback).x, -1.0f);
}
