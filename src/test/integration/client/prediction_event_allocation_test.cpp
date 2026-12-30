#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/collision.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_world.h>

#include <limits>

namespace
{
	class PredictionEventAllocation : public ::testing::Test
	{
		const int m_OldSound = g_Config.m_SndEnable;
		const int m_OldPrediction = g_Config.m_ClPredictEvents;
		const int m_OldDebug = g_Config.m_DbgPredictEvents;

	protected:
		CPredictionTestWorld m_World;

		void SetUp() override
		{
			g_Config.m_SndEnable = 1;
			g_Config.m_ClPredictEvents = 1;
			g_Config.m_DbgPredictEvents = 0;
			m_World.m_WorldConfig.m_PredictEvents = true;
		}

		void TearDown() override
		{
			g_Config.m_SndEnable = m_OldSound;
			g_Config.m_ClPredictEvents = m_OldPrediction;
			g_Config.m_DbgPredictEvents = m_OldDebug;
		}

		struct SFailureResult
		{
			bool m_Threw = false;
			bool m_Triggered = false;
		};

		template<typename F>
		SFailureResult FailAllocation(F Operation)
		{
			SFailureResult Result;
			{
				CPredictionAllocationFailure Failure;
				try
				{
					Operation();
				}
				catch(...)
				{
					Result.m_Threw = true;
				}
				Result.m_Triggered = Failure.Triggered();
			}
			return Result;
		}

		void ExpectFailureContained(const SFailureResult &Result)
		{
			EXPECT_TRUE(Result.m_Triggered);
			EXPECT_FALSE(Result.m_Threw);
		}
	};
}

TEST_F(PredictionEventAllocation, RawAppendPreservesConfirmedIdentityWithoutPredictionGates)
{
	g_Config.m_ClPredictEvents = 0;
	m_World.m_WorldConfig.m_PredictEvents = false;
	CGameWorld::CPredictedEvent Event(NETEVENTTYPE_HAMMERHIT, vec2(10, 20), 3, 80, 4);
	Event.m_Handled = true;
	Event.m_ServerConfirmed = true;
	ASSERT_TRUE(m_World.TryAppendPredictedEvent(Event));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	const auto &Stored = m_World.m_PredictedEvents.Entries().front();
	EXPECT_EQ(Stored.m_EventId, NETEVENTTYPE_HAMMERHIT);
	EXPECT_EQ(Stored.m_Pos, vec2(10, 20));
	EXPECT_EQ(Stored.m_Id, 3);
	EXPECT_EQ(Stored.m_Tick, 80);
	EXPECT_EQ(Stored.m_ExtraInfo, 4);
	EXPECT_TRUE(Stored.m_Handled);
	EXPECT_TRUE(Stored.m_ServerConfirmed);
}

TEST_F(PredictionEventAllocation, RawAppendFailureCanRetryWithoutPublishingPartialRecord)
{
	const CGameWorld::CPredictedEvent Event(NETEVENTTYPE_EXPLOSION, vec2(10, 20), 3, 80);
	bool Accepted = true;
	const auto Result = FailAllocation([&] { Accepted = m_World.TryAppendPredictedEvent(Event); });
	ExpectFailureContained(Result);
	EXPECT_FALSE(Accepted);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
	ASSERT_TRUE(m_World.TryAppendPredictedEvent(Event));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Id, 3);
}

TEST_F(PredictionEventAllocation, FailedGrowthKeepsExistingRecordsAndStorage)
{
	CGameWorld::CPredictedEvent Old(NETEVENTTYPE_SOUNDWORLD, vec2(10, 20), -1, 80, 7);
	Old.m_Handled = true;
	Old.m_ServerConfirmed = true;
	const auto &Events = m_World.m_PredictedEvents.Entries();
	ASSERT_TRUE(m_World.TryAppendPredictedEvent(Old));
	while(Events.size() < Events.capacity())
		ASSERT_TRUE(m_World.TryAppendPredictedEvent(Old));
	const auto Count = Events.size();
	const auto *pData = Events.data();
	bool Accepted = true;
	const CGameWorld::CPredictedEvent New(NETEVENTTYPE_EXPLOSION, vec2(30, 40), 9, 100);
	const auto Result = FailAllocation([&] { Accepted = m_World.TryAppendPredictedEvent(New); });
	ExpectFailureContained(Result);
	EXPECT_FALSE(Accepted);
	EXPECT_EQ(Events.size(), Count);
	EXPECT_EQ(Events.capacity(), Count);
	EXPECT_EQ(Events.data(), pData);
	for(const auto &Event : Events)
	{
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_SOUNDWORLD);
		EXPECT_EQ(Event.m_Pos, vec2(10, 20));
		EXPECT_EQ(Event.m_Id, -1);
		EXPECT_EQ(Event.m_Tick, 80);
		EXPECT_EQ(Event.m_ExtraInfo, 7);
		EXPECT_TRUE(Event.m_Handled);
		EXPECT_TRUE(Event.m_ServerConfirmed);
	}
}

TEST_F(PredictionEventAllocation, InvalidPositionIsRejectedBeforeAllocation)
{
	const CGameWorld::CPredictedEvent Event(NETEVENTTYPE_EXPLOSION, vec2(std::numeric_limits<float>::infinity(), 0), 1, 100);
	bool Accepted = true;
	const auto Result = FailAllocation([&] { Accepted = m_World.TryAppendPredictedEvent(Event); });
	EXPECT_FALSE(Result.m_Threw);
	EXPECT_FALSE(Result.m_Triggered);
	EXPECT_FALSE(Accepted);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
}

TEST_F(PredictionEventAllocation, SoundFailureDoesNotPreventLaterReplayFromEnqueuing)
{
	const auto Result = FailAllocation([&] { m_World.CreatePredictedSound(vec2(10, 20), 7, 3); });
	ExpectFailureContained(Result);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
	m_World.CreatePredictedSound(vec2(10, 20), 7, 3);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_FALSE(m_World.m_PredictedEvents.Entries().front().m_Handled);
}

TEST_F(PredictionEventAllocation, PendingSoundCorrectionDoesNotAllocateOrDuplicate)
{
	m_World.CreatePredictedSound(vec2(10, 20), 7, 3);
	const auto Result = FailAllocation([&] { m_World.CreatePredictedSound(vec2(30, 40), 7, 3); });
	EXPECT_FALSE(Result.m_Triggered);
	EXPECT_FALSE(Result.m_Threw);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Pos, vec2(30, 40));
}

TEST_F(PredictionEventAllocation, PlayedSoundKeepsOriginalPositionOnCorrection)
{
	m_World.CreatePredictedSound(vec2(10, 20), 7, 3);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	m_World.m_PredictedEvents.Process(m_World.m_PredictedEvents.Entries().front().m_Tick, SERVER_TICK_SPEED, [](const auto &) { return true; });
	m_World.CreatePredictedSound(vec2(30, 40), 7, 3);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Pos, vec2(10, 20));
}

TEST_F(PredictionEventAllocation, OrdinaryEventsFollowWorldPredictionGate)
{
	// cl_predict_events 与服务器的 PREDICT_EVENTS 能力由调用方合成进
	// m_WorldConfig.m_PredictEvents（见 CGameClient 的同步点）；世界层只认这一个开关，
	// 这样快速练习的分支世界才能独立打开事件预测。
	g_Config.m_ClPredictEvents = 0;
	m_World.m_WorldConfig.m_PredictEvents = true;
	m_World.CreatePredictedExplosionEvent(vec2(10, 20), 3);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	m_World.m_PredictedEvents.Clear();

	g_Config.m_ClPredictEvents = 1;
	m_World.m_WorldConfig.m_PredictEvents = false;
	m_World.CreatePredictedExplosionEvent(vec2(10, 20), 3);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());

	m_World.m_WorldConfig.m_PredictEvents = true;
	m_World.CreatePredictedExplosionEvent(vec2(10, 20), 3);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
}

TEST_F(PredictionEventAllocation, HandledSoundFailureCanRetryWithPredictionGatesDisabled)
{
	g_Config.m_ClPredictEvents = 0;
	m_World.m_WorldConfig.m_PredictEvents = false;
	bool Play = false;
	const auto Result = FailAllocation([&] { Play = m_World.ClaimImmediateSound(vec2(10, 20), 7, 3); });
	ExpectFailureContained(Result);
	EXPECT_TRUE(Play);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
	EXPECT_TRUE(m_World.ClaimImmediateSound(vec2(10, 20), 7, 3));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().front().m_Handled);
	EXPECT_FALSE(m_World.m_PredictedEvents.Entries().front().m_ServerConfirmed);
}

TEST_F(PredictionEventAllocation, HandledSoundDuplicateDoesNotAllocate)
{
	EXPECT_TRUE(m_World.ClaimImmediateSound(vec2(10, 20), 7, 3));
	bool Play = true;
	const auto Result = FailAllocation([&] { Play = m_World.ClaimImmediateSound(vec2(30, 40), 7, 3); });
	EXPECT_FALSE(Play);
	EXPECT_FALSE(Result.m_Triggered);
	EXPECT_FALSE(Result.m_Threw);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Pos, vec2(10, 20));
}

TEST_F(PredictionEventAllocation, DisabledSoundSkipsOrdinaryAndHandledRecords)
{
	g_Config.m_SndEnable = 0;
	bool Record = false;
	const auto Result = FailAllocation([&] {
		m_World.CreatePredictedSound(vec2(10, 20), 7, 3);
		Record = m_World.ClaimImmediateSound(vec2(10, 20), 7, 3);
	});
	EXPECT_TRUE(Record);
	EXPECT_FALSE(Result.m_Triggered);
	EXPECT_FALSE(Result.m_Threw);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
}

TEST_F(PredictionEventAllocation, ReaimReusesHandledMovementSoundsAndPreservesSnapshotConfirmation)
{
	CPredictionTestWorld Regular, Preview;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	const vec2 Position(10, 20);
	ASSERT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_HOOK_ATTACH_GROUND, 3));
	ASSERT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_PLAYER_JUMP, 3));
	ASSERT_TRUE(Preview.ForkFastInput(Regular));
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries()[0].m_ExtraInfo, SOUND_HOOK_ATTACH_GROUND);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries()[1].m_ExtraInfo, SOUND_PLAYER_JUMP);
	EXPECT_TRUE(Preview.m_PredictedEvents.Entries().empty());

	bool Unplayed = true;
	ASSERT_TRUE(Regular.CheckPredictedEventHandled(
		{NETEVENTTYPE_SOUNDWORLD, Position, -1, Regular.GameTick(), SOUND_HOOK_ATTACH_GROUND}, &Unplayed));
	EXPECT_FALSE(Unplayed);
	EXPECT_FALSE(Regular.ClaimImmediateSound(Position, SOUND_HOOK_ATTACH_GROUND, 3));
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().front().m_ServerConfirmed);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Id, 3);
	EXPECT_FALSE(Regular.ClaimImmediateSound(Position, SOUND_PLAYER_JUMP, 3));
	Regular.m_GameTick += 3 * SERVER_TICK_SPEED + 1;
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, ImmediateSoundNeverReenablesARejectedReplay)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	const vec2 Position(10, 20);
	bool Play = false;
	const auto Result = FailAllocation([&] { Play = Regular.ClaimImmediateSound(Position, SOUND_HOOK_NOATTACH, 3); });
	ExpectFailureContained(Result);
	EXPECT_TRUE(Play);
	EXPECT_TRUE(Regular.m_PredictedEvents.Entries().empty());
	EXPECT_FALSE(Regular.CanResumePrediction(m_World, SERVER_TICK_SPEED));
	EXPECT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_HOOK_NOATTACH, 3));
	EXPECT_FALSE(Regular.CanResumePrediction(m_World, SERVER_TICK_SPEED));

	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	ASSERT_TRUE(Regular.CanResumePrediction(m_World, SERVER_TICK_SPEED));
	Regular.CreatePredictedSound(Position, SOUND_GUN_FIRE, 3);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	EXPECT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_PLAYER_JUMP, 3));
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, ClaimingTheLastPendingMovementSoundAllowsResume)
{
	CPredictionTestWorld Regular;
	const vec2 Position(10, 20);
	ASSERT_TRUE(Regular.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, Position, 3, m_World.GameTick(), SOUND_PLAYER_JUMP}));
	ASSERT_TRUE(Regular.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, Position, 4, m_World.GameTick(), SOUND_PLAYER_JUMP}));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	ASSERT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_PLAYER_JUMP, 3));
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	ASSERT_TRUE(Regular.ClaimImmediateSound(Position, SOUND_PLAYER_JUMP, 4));
	EXPECT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries()[0].m_Handled);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries()[1].m_Handled);
}

TEST_F(PredictionEventAllocation, HandledHammerPressResumesWithoutReplayingAndTheNextPressStillPlays)
{
	CPredictionTestWorld Regular;
	const auto Swing = [&](int Fire) {
		Regular.CreatePredictedSound(vec2(10, 20), SOUND_HAMMER_FIRE, 3, Fire);
		Regular.CreatePredictedHammerHitEvent(vec2(26, 20), 3, 4, Fire);
	};
	int Sounds = 0;
	int Hits = 0;
	const auto Play = [&](int Fire) {
		Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [&](const auto &Event) {
			EXPECT_EQ(Event.m_Id, 3);
			EXPECT_EQ(Event.m_HammerFire, Fire);
			if(Event.m_EventId == NETEVENTTYPE_SOUNDWORLD)
			{
				EXPECT_EQ(Event.m_ExtraInfo, SOUND_HAMMER_FIRE);
				++Sounds;
			}
			else
			{
				EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_HAMMERHIT);
				EXPECT_EQ(Event.m_ExtraInfo, 4);
				++Hits;
			}
			return true;
		});
	};

	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Swing(7);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	Play(7);
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_EQ(Sounds, 1);
	EXPECT_EQ(Hits, 1);

	// 同一份输入完整重演后，挥锤和命中都应保留原来的播放记录。
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Swing(7);
	Play(7);
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	EXPECT_EQ(Sounds, 1);
	EXPECT_EQ(Hits, 1);

	Regular.m_GameTick += SERVER_TICK_SPEED / 2;
	Swing(9);
	Play(9);
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	EXPECT_EQ(Sounds, 2);
	EXPECT_EQ(Hits, 2);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().size(), 4u);
}

TEST_F(PredictionEventAllocation, PlayerHookResumesOnlyAfterPlaybackAndKeepsItsOwnerOnReplay)
{
	CPredictionTestWorld Regular;
	int Played = 0;
	const auto Play = [&](const auto &Event) {
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_SOUNDWORLD);
		EXPECT_EQ(Event.m_ExtraInfo, SOUND_HOOK_ATTACH_PLAYER);
		EXPECT_EQ(Event.m_Id, 3);
		++Played;
		return true;
	};
	for(int Replay = 0; Replay < 2; ++Replay)
	{
		SCOPED_TRACE(Replay);
		ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
		++Regular.m_GameTick;
		Regular.CreatePredictedSound(vec2(10, 20), SOUND_HOOK_ATTACH_PLAYER, 3);
		if(Replay == 0)
			EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
		Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, Play);
		ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
		EXPECT_EQ(Played, 1);
		ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
		EXPECT_TRUE(m_World.m_PredictedEvents.Entries().front().m_Handled);
		EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Id, 3);
	}
}

TEST_F(PredictionEventAllocation, FilteredSwingRequiresReplayButKeepsTheHitPlayedOnTheSameTick)
{
	CPredictionTestWorld Regular;
	const auto Swing = [&] {
		Regular.CreatePredictedSound(vec2(10, 20), SOUND_HAMMER_FIRE, 3, 7);
		Regular.CreatePredictedHammerHitEvent(vec2(26, 20), 3, 4, 7);
	};
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Swing();
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &Event) {
		return Event.m_EventId != NETEVENTTYPE_SOUNDWORLD;
	});
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Regular.m_PredictedEvents.Entries().front().m_EventId, NETEVENTTYPE_HAMMERHIT);
	EXPECT_TRUE(Regular.m_PredictedEvents.Entries().front().m_Handled);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));

	// 重新允许声音时，完整重演只补上之前被过滤的挥锤声。
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Swing();
	int Played = 0;
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [&](const auto &Event) {
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_SOUNDWORLD);
		EXPECT_EQ(Event.m_ExtraInfo, SOUND_HAMMER_FIRE);
		++Played;
		return true;
	});
	EXPECT_EQ(Played, 1);
	EXPECT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, EarlierAnonymousHookConfirmationSuppressesPlaybackButRequiresReplay)
{
	CPredictionTestWorld Regular;
	const vec2 Pos(10, 20);
	CGameWorld::CPredictedEvent Server(NETEVENTTYPE_SOUNDWORLD, Pos, -1, m_World.GameTick() + 1, SOUND_HOOK_ATTACH_PLAYER);
	Server.m_Handled = true;
	Server.m_ServerConfirmed = true;
	ASSERT_TRUE(Regular.TryAppendPredictedEvent(Server));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Regular.CreatePredictedSound(Pos, SOUND_HOOK_ATTACH_PLAYER, 3);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) {
		ADD_FAILURE() << "Already played by the snapshot";
		return true;
	});
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Regular.m_PredictedEvents.Entries().front().m_Id, 3);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, DeletingHandledHookHistoryCannotBeMaskedByAnotherPlayedHook)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Regular.CreatePredictedSound(vec2(10, 20), SOUND_HOOK_ATTACH_PLAYER, 3);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	Regular.m_PredictedEvents.DropThrough(Regular.GameTick());
	ASSERT_TRUE(Regular.m_PredictedEvents.Entries().empty());
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	++Regular.m_GameTick;
	Regular.CreatePredictedSound(vec2(10, 20), SOUND_HOOK_ATTACH_PLAYER, 4);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, SnapshotCorrectionInvalidatesAnAlreadyPlayedHammerHit)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Regular.CreatePredictedHammerHitEvent(vec2(26, 20), 3, 4, 7);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));

	bool Unplayed = true;
	const vec2 Corrected(28, 20);
	ASSERT_TRUE(Regular.CheckPredictedHammerHitHandled(
		{NETEVENTTYPE_HAMMERHIT, Corrected, 3, Regular.GameTick(), 4}, &Unplayed));
	EXPECT_FALSE(Unplayed);
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Regular.m_PredictedEvents.Entries().front().m_Pos, Corrected);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, HammerCorrectionOnReplayDoesNotReopenPlaybackOrAllowResume)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	const vec2 Pos(26, 20);
	Regular.CreatePredictedHammerHitEvent(Pos, 3, 4, 7);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	ASSERT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));

	// 分别修正位置和时间，两个分支都仍然对应同一次按下。
	for(int Delta : {0, 1})
	{
		SCOPED_TRACE(Delta);
		ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
		Regular.m_GameTick += 1 + Delta;
		Regular.CreatePredictedHammerHitEvent(Delta == 0 ? vec2(28, 20) : Pos, 3, 4, 7);
		ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
		const auto &Hit = Regular.m_PredictedEvents.Entries().front();
		EXPECT_TRUE(Hit.m_Handled);
		EXPECT_EQ(Hit.m_Pos, Pos);
		EXPECT_EQ(Hit.m_Tick, m_World.GameTick() + 1);
		EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	}
}

TEST_F(PredictionEventAllocation, HammerWithoutPressCounterStillRequiresReplayAfterPlayback)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Regular.CreatePredictedHammerHitEvent(vec2(26, 20), 3, 4);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_TRUE(Regular.m_PredictedEvents.Entries().front().m_Handled);
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, FailedContactAllocationRequiresReplayEvenAfterAnotherContactPlays)
{
	CPredictionTestWorld Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	const vec2 Pos(26, 20);
	const auto Result = FailAllocation([&] { Regular.CreatePredictedHammerHitEvent(Pos, 3, 4, 7); });
	ExpectFailureContained(Result);
	ASSERT_TRUE(Regular.m_PredictedEvents.Entries().empty());
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
	Regular.CreatePredictedSound(Pos, SOUND_HOOK_ATTACH_PLAYER, 3);
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [](const auto &) { return true; });
	EXPECT_FALSE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));

	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(m_World));
	++Regular.m_GameTick;
	Regular.CreatePredictedHammerHitEvent(Pos, 3, 4, 7);
	int Played = 0;
	Regular.m_PredictedEvents.Process(Regular.GameTick(), SERVER_TICK_SPEED, [&](const auto &Event) {
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_HAMMERHIT);
		++Played;
		return true;
	});
	EXPECT_EQ(Played, 1);
	EXPECT_TRUE(Regular.TryResumePrediction(m_World, SERVER_TICK_SPEED));
}

TEST_F(PredictionEventAllocation, ExplosionFailureDoesNotEscape)
{
	const auto Result = FailAllocation([&] { m_World.CreatePredictedExplosionEvent(vec2(10, 20), 700, 5); });
	ExpectFailureContained(Result);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
	m_World.CreatePredictedExplosionEvent(vec2(10, 20), 700, 5);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_EventId, NETEVENTTYPE_EXPLOSION);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_VisualOwner, 5);
}

TEST_F(PredictionEventAllocation, HammerFailureDoesNotBlockCorrectedReplay)
{
	const auto Result = FailAllocation([&] { m_World.CreatePredictedHammerHitEvent(vec2(10, 20), 3, 4); });
	ExpectFailureContained(Result);
	m_World.CreatePredictedHammerHitEvent(vec2(30, 40), 3, 4);
	m_World.CreatePredictedHammerHitEvent(vec2(50, 60), 3, 4);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_Pos, vec2(50, 60));
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_ExtraInfo, 4);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries().front().m_VisualOwner, 3);
}

TEST_F(PredictionEventAllocation, DamageIndicatorBatchContinuesAfterOneAllocationFailure)
{
	const auto Result = FailAllocation([&] { m_World.CreatePredictedDamageIndEvent(vec2(10, 20), 0.0f, 3, 700, 5); });
	ExpectFailureContained(Result);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	m_World.CreatePredictedDamageIndEvent(vec2(10, 20), 0.0f, 3, 700, 5);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 3u);
	for(const auto &Event : m_World.m_PredictedEvents.Entries())
	{
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_DAMAGEIND);
		EXPECT_EQ(Event.m_VisualOwner, 5);
	}
}

TEST_F(PredictionEventAllocation, PickupSoundFailureKeepsGrantedWeaponAndFinishesTick)
{
	CCollision Collision;
	m_World.Init(&Collision, m_World.TuningList(), nullptr);
	m_World.m_WorldConfig.m_IsDDRace = true;
	m_World.m_WorldConfig.m_PredictDDRace = true;
	CNetObj_Character Input{};
	Input.m_HookedPlayer = -1;
	Input.m_Weapon = WEAPON_GUN;
	auto *pCharacter = new CCharacter(&m_World, 0, &Input);
	m_World.InsertEntity(pCharacter);
	pCharacter->SetWeaponGot(WEAPON_SHOTGUN, false);
	CPickupData Data{};
	Data.m_Type = POWERUP_WEAPON;
	Data.m_Subtype = WEAPON_SHOTGUN;
	CPickup Pickup(&m_World, 1, &Data);
	const auto Result = FailAllocation([&] { Pickup.Tick(); });
	ExpectFailureContained(Result);
	EXPECT_TRUE(pCharacter->GetWeaponGot(WEAPON_SHOTGUN));
	EXPECT_EQ(pCharacter->GetWeaponAmmo(WEAPON_SHOTGUN), -1);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
	// 同一物品不会因为声音登记失败而重复授予，也不会补造一次拾取。
	Pickup.Tick();
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries().empty());
}

TEST_F(PredictionEventAllocation, EarlierSnapshotClaimsOnlyOneActorsImmediateSound)
{
	const vec2 Position(10, 20);
	CGameWorld::CPredictedEvent Server(NETEVENTTYPE_SOUNDWORLD, Position, -1, m_World.GameTick(), 7);
	Server.m_Handled = true;
	Server.m_ServerConfirmed = true;
	ASSERT_TRUE(m_World.TryAppendPredictedEvent(Server));
	EXPECT_FALSE(m_World.ClaimImmediateSound(Position, 7, 3));
	EXPECT_FALSE(m_World.ClaimImmediateSound(Position, 7, 3));
	EXPECT_TRUE(m_World.ClaimImmediateSound(Position, 7, 4));
	EXPECT_TRUE(m_World.ClaimImmediateSound(Position, 8, 3));
	m_World.m_GameTick += 2;
	EXPECT_TRUE(m_World.ClaimImmediateSound(Position, 7, 3));
}

TEST_F(PredictionEventAllocation, ConfirmedImmediateSoundCannotSuppressTheOtherLocalActor)
{
	const vec2 Position(10, 20);
	const vec2 Nearby(26, 20);
	ASSERT_TRUE(m_World.ClaimImmediateSound(Position, SOUND_HOOK_ATTACH_GROUND, 3));
	bool Unplayed = true;
	ASSERT_TRUE(m_World.CheckPredictedEventHandled(
		{NETEVENTTYPE_SOUNDWORLD, Position, -1, m_World.GameTick(), SOUND_HOOK_ATTACH_GROUND}, &Unplayed));
	EXPECT_FALSE(Unplayed);

	// 先切换到另一名角色，再重演原角色，确认记录不能转移归属。
	EXPECT_TRUE(m_World.ClaimImmediateSound(Nearby, SOUND_HOOK_ATTACH_GROUND, 4));
	EXPECT_FALSE(m_World.ClaimImmediateSound(Position, SOUND_HOOK_ATTACH_GROUND, 3));
	EXPECT_FALSE(m_World.ClaimImmediateSound(Nearby, SOUND_HOOK_ATTACH_GROUND, 4));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries()[0].m_Id, 3);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries()[1].m_Id, 4);
}

TEST_F(PredictionEventAllocation, EarlierSnapshotClaimsOnlyOneActorsQueuedSound)
{
	const vec2 Position(10, 20);
	CGameWorld::CPredictedEvent Server(NETEVENTTYPE_SOUNDWORLD, Position, -1, m_World.GameTick(), SOUND_GUN_FIRE);
	Server.m_Handled = true;
	Server.m_ServerConfirmed = true;
	ASSERT_TRUE(m_World.TryAppendPredictedEvent(Server));
	const auto Result = FailAllocation([&] { m_World.CreatePredictedSound(Position, SOUND_GUN_FIRE, 3); });
	EXPECT_FALSE(Result.m_Triggered);
	EXPECT_FALSE(Result.m_Threw);

	// 主角色重复预测不得重播，分身在同一位置独立开火仍要收到反馈。
	m_World.CreatePredictedSound(Position, SOUND_GUN_FIRE, 3);
	m_World.CreatePredictedSound(Position, SOUND_GUN_FIRE, 4);
	m_World.CreatePredictedSound(Position, SOUND_GUN_FIRE, 4);
	int Played = 0;
	const auto Play = [&](const auto &Event) {
		++Played;
		EXPECT_EQ(Event.m_Id, 4);
		EXPECT_EQ(Event.m_ExtraInfo, SOUND_GUN_FIRE);
		return true;
	};
	m_World.m_PredictedEvents.Process(m_World.GameTick(), SERVER_TICK_SPEED, Play);
	m_World.m_PredictedEvents.Process(m_World.GameTick(), SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, 1);
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_EQ(m_World.m_PredictedEvents.Entries()[0].m_Id, 3);
	EXPECT_TRUE(m_World.m_PredictedEvents.Entries()[0].m_ServerConfirmed);
}

TEST_F(PredictionEventAllocation, UnplayedSoundMovesToTheCorrectedPositionAndOnlyPlaysOnce)
{
	m_World.CreatePredictedSound(vec2(10, 20), 7, 3);
	const vec2 Position(40, 50);
	ASSERT_TRUE(m_World.ClaimImmediateSound(Position, 7, 3));
	ASSERT_EQ(m_World.m_PredictedEvents.Entries().size(), 1u);
	const auto &Event = m_World.m_PredictedEvents.Entries().front();
	EXPECT_TRUE(Event.m_Handled);
	EXPECT_EQ(Event.m_Pos, Position);
	EXPECT_FALSE(m_World.ClaimImmediateSound(Position, 7, 3));
	bool Unplayed = false;
	EXPECT_TRUE(m_World.CheckPredictedEventHandled({NETEVENTTYPE_SOUNDWORLD, Position, -1, m_World.GameTick(), 7}, &Unplayed));
	EXPECT_FALSE(Unplayed);
}
