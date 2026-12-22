#include <qm/hh_bot/trainer.h>

#include <gtest/gtest.h>

namespace
{
using namespace hh_bot;
using EReply = CTrainer::EReply;

class QmHhTrainer : public testing::Test
{
protected:
	CTrainer m_Trainer;
	SFrame m_Frame;
	STee &m_Bot = m_Frame.m_aTees[0];
	STee &m_Player = m_Frame.m_aTees[1];

	void SetUp() override
	{
		m_Frame.m_Tick = 100;
		m_Frame.m_LocalId = 0;
		for(int i = 0; i < 2; ++i)
		{
			STee &Tee = m_Frame.m_aTees[i];
			Tee.m_Playing = Tee.m_HasCharacter = Tee.m_HasExtended = true;
			Tee.m_Char.m_Weapon = WEAPON_HAMMER;
			Tee.m_Char.m_HookedPlayer = -1;
			Tee.m_Ext.m_Jumps = 2;
		}
		m_Player.m_aName[0] = 'A';
		m_Bot.m_Ext.m_FreezeEnd = 250;
		m_Bot.m_Char.m_X = 40;
	}

	CNetObj_PlayerInput Wake(int Side = 1)
	{
		m_Bot.m_Char.m_X = 40 * Side;
		const SFrame Prev = m_Frame;
		m_Frame.m_Tick += 2;
		m_Bot.m_Ext.m_FreezeEnd = 0;
		m_Bot.m_Char.m_VelX = Side * 4 * 256;
		m_Bot.m_Char.m_VelY = -8 * 256;
		m_Player.m_Char.m_AttackTick = m_Frame.m_Tick - 1;
		m_Frame.m_NumHammerHits = 1;
		m_Frame.m_aHammerHits[0] = vec2(26 * Side, 0);
		return m_Trainer.Step(Prev, m_Frame);
	}

	CNetObj_PlayerInput Pull(int Side = 1)
	{
		const SFrame Prev = m_Frame;
		m_Frame.m_NumHammerHits = 0;
		m_Frame.m_Tick += 2;
		m_Bot.m_Char.m_X = 96 * Side;
		m_Bot.m_Char.m_Y = -140;
		m_Bot.m_Char.m_VelX = 0;
		m_Bot.m_Char.m_VelY = 2 * 256;
		m_Player.m_Ext.m_FreezeEnd = 300;
		m_Player.m_Ext.m_Flags = CHARACTERFLAG_IN_FREEZE;
		return m_Trainer.Step(Prev, m_Frame);
	}

	CNetObj_PlayerInput Approach(int X, bool InIce = false)
	{
		const SFrame Prev = m_Frame;
		m_Frame.m_Tick += 2;
		m_Bot.m_Char.m_HookState = HOOK_GRABBED;
		m_Bot.m_Char.m_HookedPlayer = 1;
		m_Player.m_Char.m_X = m_Bot.m_Char.m_X + X;
		m_Player.m_Char.m_Y = m_Bot.m_Char.m_Y - 20;
		m_Player.m_Ext.m_Flags = InIce ? CHARACTERFLAG_IN_FREEZE : 0;
		return m_Trainer.Step(Prev, m_Frame);
	}

	static void ExpectIdle(const CNetObj_PlayerInput &Input)
	{
		EXPECT_EQ(Input.m_Direction, 0);
		EXPECT_EQ(Input.m_Hook, 0);
		EXPECT_EQ(Input.m_Jump, 0);
		EXPECT_EQ(Input.m_Fire & 1, 0);
	}
};

TEST_F(QmHhTrainer, OnlyPlayingTeammatesCanClaim)
{
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, -1, "!hh"), EReply::NONE);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 0, "!hh"), EReply::NONE);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 2, "!hh"), EReply::NONE);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh extra"), EReply::NONE);
	m_Player.m_Team = 1;
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::NONE);
	EXPECT_EQ(m_Trainer.Partner(), -1);
}

TEST_F(QmHhTrainer, ClaimIsExclusiveAndStopReleasesHeldHook)
{
	m_Frame.m_aTees[2].m_Playing = true;
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	ASSERT_EQ(Pull().m_Hook, 1);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::NONE);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 2, "!hh"), EReply::BUSY);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 2, "!stop"), EReply::NONE);
	EXPECT_EQ(Approach(-35).m_Hook, 1);
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 1, "!stop"), EReply::STOPPED);
	ExpectIdle(Approach(30));
	EXPECT_EQ(m_Trainer.OnChat(m_Frame, 2, "!hh"), EReply::CLAIMED);
}

TEST_F(QmHhTrainer, UnclaimedWakeDoesNotStartATurn)
{
	ExpectIdle(Wake());
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	ExpectIdle(Pull());
}

TEST_F(QmHhTrainer, NaturalThawWithSimultaneousSwingDoesNotStartATurn)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	m_Bot.m_Ext.m_FreezeEnd = m_Frame.m_Tick + 2;
	ExpectIdle(Wake());
	ExpectIdle(Pull());
}

TEST_F(QmHhTrainer, OtherPlayersHammerCannotStartATurn)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	m_Frame.m_aTees[2] = m_Player;
	m_Frame.m_aTees[2].m_Char.m_AttackTick = 101;
	m_Player.m_Char.m_Weapon = WEAPON_GUN;
	ExpectIdle(Wake());
	ExpectIdle(Pull());
}

TEST_F(QmHhTrainer, HoldsHookUntilPlayerClearsIceAndEntersReachThenFiresOnce)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	EXPECT_EQ(Wake().m_Direction, 1);
	const auto Hook = Pull();
	ASSERT_EQ(Hook.m_Hook, 1);
	EXPECT_LT(Hook.m_TargetX, 0);
	EXPECT_GT(Hook.m_TargetY, 0);
	EXPECT_EQ(Approach(30, true).m_Fire, 0);
	EXPECT_EQ(Approach(70).m_Fire, 0);
	const auto Hit = Approach(30);
	EXPECT_EQ(Hit.m_Hook, 0);
	EXPECT_GT(Hit.m_TargetX, 0);
	EXPECT_EQ(Hit.m_WantedWeapon, WEAPON_HAMMER + 1);
	EXPECT_EQ(Hit.m_Fire, 1);
	EXPECT_EQ(Approach(30).m_Fire, 2);
	EXPECT_EQ(Approach(30).m_Fire, 2);
}

TEST_F(QmHhTrainer, MirrorsThePartnerFirstHitToTheLeft)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	EXPECT_EQ(Wake(-1).m_Direction, -1);
	EXPECT_GT(Pull(-1).m_TargetX, 0);
	EXPECT_EQ(Approach(32).m_Fire, 0);
	const auto Hit = Approach(-32);
	EXPECT_LT(Hit.m_TargetX, 0);
	EXPECT_EQ(Hit.m_Fire, 1);
}

TEST_F(QmHhTrainer, LowWakeUsesRemainingAirJumpBeforeHooking)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	const SFrame Prev = m_Frame;
	m_Frame.m_Tick += 2;
	m_Bot.m_Char.m_VelY = 0;
	m_Bot.m_Char.m_Y = -75;
	m_Player.m_Ext.m_FreezeEnd = 250;
	const auto Input = m_Trainer.Step(Prev, m_Frame);
	EXPECT_EQ(Input.m_Jump, 1);
	EXPECT_EQ(Input.m_Hook, 0);
}

TEST_F(QmHhTrainer, DoubleFreezeWaitsForManualResetAndFreshWakeWithoutReclaim)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	ASSERT_EQ(Pull().m_Hook, 1);
	m_Bot.m_Ext.m_FreezeEnd = 250;
	ExpectIdle(Pull());
	m_Player.m_Ext.m_FreezeEnd = 0;
	m_Player.m_Ext.m_Flags = 0;
	m_Bot.m_Char.m_Y = 0;
	EXPECT_EQ(m_Trainer.Partner(), 1);
	EXPECT_EQ(Wake().m_Direction, 1);
	EXPECT_EQ(Pull().m_Hook, 1);
}

TEST_F(QmHhTrainer, SlotReuseEndsClaim)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	m_Player.m_aName[0] = 'B';
	ExpectIdle(Pull());
	EXPECT_EQ(m_Trainer.Partner(), -1);
}

TEST_F(QmHhTrainer, BystanderOnHookLineCancelsTurn)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	auto &Other = m_Frame.m_aTees[2];
	Other = m_Player;
	Other.m_Char.m_X = 48;
	Other.m_Char.m_Y = -70;
	ExpectIdle(Pull());
	Other = {};
	ExpectIdle(Pull());
}

TEST_F(QmHhTrainer, MissingSnapshotStopsPullAndRequiresANewWake)
{
	ASSERT_EQ(m_Trainer.OnChat(m_Frame, 1, "!hh"), EReply::CLAIMED);
	Wake();
	ASSERT_EQ(Pull().m_Hook, 1);
	const SFrame Prev = m_Frame;
	m_Frame.m_Tick += SERVER_TICK_SPEED;
	ExpectIdle(m_Trainer.Step(Prev, m_Frame));
	ExpectIdle(Approach(24));
}
}
