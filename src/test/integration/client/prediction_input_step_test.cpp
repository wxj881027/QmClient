#include <engine/client/input_ring.h>

#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/prediction/input_step.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_world.h>

#include <optional>
#include <span>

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

	TEST(PredictionInputStep, SwappingAfterCopiedInputKeepsTheShortHookAndJumpForTheNextAvailableTick)
	{
		for(bool Wrap : {false, true})
		{
			CInputRing<4, 3> Ring;
			int Packets = 0;
			const auto Send = [&](int, int, std::span<const int>) { return std::optional<int64_t>{1000 + ++Packets}; };
			const auto Publish = [&](int Tick, const CNetObj_PlayerInput &Input) {
				int *pData = Ring.WriteBuffer();
				pData[0] = Input.m_Hook;
				pData[1] = Input.m_Jump;
				pData[2] = Input.m_TargetX;
				pData[3] = Input.m_TargetY;
				Ring.Send(Tick, {1000, 8}, 95, 4, Send);
			};
			CNetObj_PlayerInput Raw{}, Main{};
			Main.m_Direction = 1;
			Main.m_TargetX = 80;
			const SDummyInputRoute Copy{true, false, 0, 0, 0};
			(void)Copy.Apply(Raw, Main, Main, {});
			if(Wrap)
			{
				Publish(98, Raw);
				Publish(99, Raw);
			}
			Publish(100, Raw);
			const int Before = Packets;
			CQpiInput Input;
			Input.Hook(true, -32, 65);
			Input.Hook(false, 0, 0);
			Input.Jump(true);
			Input.Jump(false);
			const auto Take = [&](int Tick) {
				if(Ring.ReuseSubmitted(Tick, 95, Send))
					return;
				auto Packet = Raw;
				if(Input.Commit(Tick, true, true, Packet))
					Publish(Tick, Packet);
			};
			Take(100);
			EXPECT_EQ(Packets, Before);
			EXPECT_EQ(Input.Preview(Raw, true).m_Hook, 1);
			Take(101);
			Take(102);
			EXPECT_EQ(Packets, Before + 2);
			const int *apInputs[3]{};
			Ring.Range(100, apInputs);
			for(const auto *pInput : apInputs)
				ASSERT_NE(pInput, nullptr);
			EXPECT_EQ(apInputs[0][0], 0);
			EXPECT_EQ(apInputs[0][1], 0);
			EXPECT_EQ(apInputs[1][0], 1);
			EXPECT_EQ(apInputs[1][1], 1);
			EXPECT_EQ(apInputs[1][2], -32);
			EXPECT_EQ(apInputs[1][3], 65);
			EXPECT_EQ(apInputs[2][0], 0);
			EXPECT_EQ(apInputs[2][1], 0);
		}
	}

	TEST(PredictionInputStep, MainCanFireNowWhileIndependentDummyTapWaitsForItsOwnSlot)
	{
		CInputRing<2, 4> Main, Dummy;
		const auto Send = [](int, int, std::span<const int>) { return std::optional<int64_t>{1000}; };
		Dummy.WriteBuffer()[0] = 0;
		Dummy.Send(100, {1000, 8}, 95, 1, Send);
		ASSERT_FALSE(Main.ReuseSubmitted(100, 95, Send));
		CQpiDummyActions Actions;
		CQmDummyButtons Buttons;
		const SDummyInputRoute Off{false, false, 0, 0, 0};
		const SDummyInputRoute Down{false, true, 1, 1, 1};
		Actions.Record(Off, Down, 0, 0);
		Actions.Record(Down, Off, 0, 0);
		CNetObj_PlayerInput Active{}, Other{};
		Active.m_Fire = 1;
		Active.m_TargetX = 35;
		Actions.Prepare(100, Off, {1, Active, Active, {}});
		Main.WriteBuffer()[0] = Active.m_Fire;
		Main.WriteBuffer()[1] = Active.m_TargetX;
		Main.Send(100, {1000, 8}, 95, 2, Send);
		ASSERT_NE(Main.Latest(100), nullptr);
		EXPECT_EQ(Main.Latest(100)[0], 1);
		EXPECT_EQ(Main.Latest(100)[1], 35);
		EXPECT_TRUE(Dummy.ReuseSubmitted(100, 95, Send));
		EXPECT_TRUE(Actions.Pending());
		EXPECT_FALSE(Buttons.Held());
		Actions.Prepare(101, Off, {1, Active, Active, Active});
		ASSERT_FALSE(Dummy.ReuseSubmitted(101, 95, Send));
		Actions.Sample(101, 1, Off, Active, Active, Other, Buttons);
		EXPECT_EQ(Other.m_Fire, 1);
		EXPECT_EQ(Other.m_Hook, 1);
		EXPECT_EQ(Other.m_Jump, 1);
		EXPECT_TRUE(Buttons.TakeSend());
		Actions.Prepare(102, Off, {1, Active, Active, Active});
		Actions.Sample(102, 1, Off, Active, Active, Other, Buttons);
		EXPECT_EQ(Other.m_Fire, 2);
		EXPECT_EQ(Other.m_Hook, 0);
		EXPECT_EQ(Other.m_Jump, 0);
		EXPECT_TRUE(Buttons.TakeSend());
		EXPECT_FALSE(Actions.Pending());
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
