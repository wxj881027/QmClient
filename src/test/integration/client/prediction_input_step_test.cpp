#include <game/client/prediction/input_step.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_world.h>

namespace
{
	CCharacter *Player(CGameWorld &World, int Id)
	{
		CNetObj_Character Source{};
		Source.m_HookedPlayer = -1;
		Source.m_Weapon = WEAPON_HAMMER;
		Source.m_Health = 10;
		auto *pCharacter = new CCharacter(&World, Id, &Source);
		World.InsertEntity(pCharacter);
		CNetObj_PlayerInput Rest{};
		Rest.m_TargetX = 1;
		pCharacter->SetInput(&Rest);
		return pCharacter;
	}

	TEST(PredictionInputStep, SharedPreInputsResolveEachWorldAndRespectBothLocalSlots)
	{
		CPredictionTestWorld A, B;
		CQmPreInputHistory History;
		CNetMsg_Sv_PreInput Message{};
		Message.m_IntendedTick = 101;
		for(int Id : {3, 7, 65})
		{
			Player(A, Id);
			Player(B, Id);
			Message.m_Owner = Id;
			Message.m_TargetX = Id;
			ASSERT_TRUE(History.Store(Message));
		}
		CPreInputPlayback Play(&History, 7, 3);
		CNetObj_PlayerInput Main{}, Dummy{};
		Main.m_TargetX = 50;
		Dummy.m_TargetX = 60;
		auto Inputs = SPredictionInputs{&Main, &Dummy, true};
		Inputs.Apply(A, 101, *A.GetCharacterById(7), A.GetCharacterById(3), Play);
		EXPECT_EQ(A.GameTick(), 101);
		EXPECT_EQ(A.GetCharacterById(3)->LatestInput()->m_TargetX, 60);
		EXPECT_EQ(A.GetCharacterById(7)->LatestInput()->m_TargetX, 50);
		EXPECT_EQ(A.GetCharacterById(65)->LatestInput()->m_TargetX, 65);
		EXPECT_EQ(B.GetCharacterById(65)->LatestInput()->m_TargetX, 1);
		Play(101, true, B);
		EXPECT_EQ(B.GetCharacterById(65)->LatestInput()->m_TargetX, 65);
		EXPECT_EQ(B.GetCharacterById(3)->LatestInput()->m_TargetX, 1);

		History.ResetClient(65);
		Message.m_TargetX = 99;
		ASSERT_TRUE(History.Store(Message));
		Play(101, true, A);
		EXPECT_EQ(A.GetCharacterById(65)->LatestInput()->m_TargetX, 99);
		History.Reset();
		Play(101, true, B);
		EXPECT_EQ(B.GetCharacterById(65)->LatestInput()->m_TargetX, 65);
	}

	TEST(PredictionInputStep, DirectPhaseRunsBeforeClockAdvancesAndMissingDummyIsSkipped)
	{
		CPredictionTestWorld World;
		auto *pMain = Player(World, 7);
		CNetObj_PlayerInput Main{}, Other{};
		Main.m_TargetY = 7;
		Other.m_TargetX = 30;
		int Calls = 0;
		const auto Observe = [&](int Tick, bool Direct, CGameWorld &Target) {
			EXPECT_EQ(Tick, 101);
			EXPECT_EQ(Direct, Calls == 0);
			EXPECT_EQ(Target.GameTick(), Direct ? 100 : 101);
			EXPECT_EQ(pMain->LatestInput()->m_TargetY, 7);
			++Calls;
		};
		SPredictionInputs{&Main, &Other, true}.Apply(World, 101, *pMain, nullptr, Observe);
		EXPECT_EQ(Calls, 2);
	}

	TEST(PredictionInputStep, FailedFirstPageDoesNotPublishAnyOwnerOrCorruptAnOlderRow)
	{
		CQmPreInputHistory History;
		CNetMsg_Sv_PreInput Message{};
		Message.m_IntendedTick = 199;
		Message.m_Owner = 65;
		ASSERT_TRUE(History.Store(Message));
		const auto Version = History.Revision();
		Message.m_Owner = 2;
		bool Stored, Triggered;
		{
			CPredictionAllocationFailure Failure;
			Stored = History.Store(Message);
			Triggered = Failure.Triggered();
		}
		EXPECT_TRUE(Triggered);
		EXPECT_FALSE(Stored);
		EXPECT_EQ(History.Revision(), Version);
		int Calls = 0;
		History.ForEach(199, [&](int Id, const auto &) {
			EXPECT_EQ(Id, 65);
			++Calls;
		});
		EXPECT_EQ(Calls, 1);
		EXPECT_TRUE(History.Store(Message));
	}
}
