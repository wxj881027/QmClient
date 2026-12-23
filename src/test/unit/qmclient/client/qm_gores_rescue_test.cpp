#include <game/client/components/qmclient/gores_rescue.h>

#include <gtest/gtest.h>

using qm_gores_rescue::CRescue;
using qm_gores_rescue::NearestTeammate;
using qm_gores_rescue::SPlayer;

TEST(QmGoresRescue, SelectsNearestPlayingUnfrozenTeammateByStraightLineDistance)
{
	std::array<SPlayer, MAX_CLIENTS> aPlayers{};
	aPlayers[0] = {3, {10, 20}, true, true, true};
	aPlayers[1] = {3, {10, 20}, true, true, false};
	aPlayers[2] = {4, {11, 20}, true, false, false};
	aPlayers[3] = {3, {10, 21}, true, false, true};
	aPlayers[4] = {3, {10, 22}, false, false, false};
	aPlayers[5] = {3, {16, 20}, true, false, false};
	aPlayers[6] = {3, {13, 24}, true, false, false};
	EXPECT_EQ(NearestTeammate(aPlayers[0], [&](int Id) { return aPlayers[Id]; }), 6);
}

TEST(QmGoresRescue, TeamZeroNeverFallsBackToAnotherTeam)
{
	const SPlayer Local{0, {0, 0}, true, true, true};
	std::array<SPlayer, MAX_CLIENTS> aPlayers{};
	const auto PlayerAt = [&](int Id) { return aPlayers[Id]; };
	aPlayers[1] = {1, {1, 0}, true, false, false};
	EXPECT_EQ(NearestTeammate(Local, PlayerAt), -1);
	aPlayers[2] = {0, {50, 0}, true, false, false};
	EXPECT_EQ(NearestTeammate(Local, PlayerAt), 2);
}

TEST(QmGoresRescue, ChecksForHelpOnceAfterThreeContinuousSeconds)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	int Attempts = 0;
	const auto Send = [&] { ++Attempts; return true; };
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 0, Send));
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 3 * Second - 1, Send));
	EXPECT_EQ(Attempts, 0);
	EXPECT_TRUE(Rescue.Observe(0, 5, true, true, 3 * Second, Send));
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 60 * Second, Send));
	EXPECT_EQ(Attempts, 1);
}

TEST(QmGoresRescue, EarlyThawCancelsThePendingRequest)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	const auto Send = [] { return true; };
	Rescue.Observe(0, 5, true, true, 0, Send);
	EXPECT_FALSE(Rescue.Observe(0, 5, false, true, 2 * Second, Send));
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 3 * Second, Send));
	EXPECT_TRUE(Rescue.Observe(0, 5, true, true, 6 * Second, Send));
}

TEST(QmGoresRescue, NoTargetOrRejectedWhisperIsNotRetriedAndDoesNotConsumeCooldown)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	int Attempts = 0;
	const auto Send = [&] { return ++Attempts > 1; };
	Rescue.Observe(0, 5, true, true, 0, Send);
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 3 * Second, Send));
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 4 * Second, Send));
	EXPECT_EQ(Attempts, 1);
	Rescue.Observe(0, 5, false, true, 5 * Second, Send);
	Rescue.Observe(0, 5, true, true, 6 * Second, Send);
	EXPECT_TRUE(Rescue.Observe(0, 5, true, true, 9 * Second, Send));
}

TEST(QmGoresRescue, ThirtySecondCooldownIsSharedAndDoesNotQueueOldFalls)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	const auto Send = [] { return true; };
	Rescue.Observe(0, 5, true, true, 0, Send);
	ASSERT_TRUE(Rescue.Observe(0, 5, true, true, 3 * Second, Send));
	Rescue.Observe(1, 7, true, true, 4 * Second, Send);
	EXPECT_FALSE(Rescue.Observe(1, 7, true, true, 7 * Second, Send));
	Rescue.Observe(1, 7, false, true, 8 * Second, Send);
	Rescue.Observe(1, 7, true, true, 30 * Second, Send);
	EXPECT_TRUE(Rescue.Observe(1, 7, true, true, 33 * Second, Send));
}

TEST(QmGoresRescue, SwitchingAccountsDoesNotSendForAnIdleTee)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	const auto Send = [] { return true; };
	Rescue.Observe(0, 5, true, true, 0, Send);
	Rescue.Observe(1, 7, true, false, 0, Send);
	EXPECT_FALSE(Rescue.Observe(0, 5, true, false, 3 * Second, Send));
	EXPECT_FALSE(Rescue.Observe(1, 7, true, true, 3 * Second, Send));
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 4 * Second, Send));
}

TEST(QmGoresRescue, SuspensionRestartsTheDelayButKeepsCompletedFalls)
{
	CRescue Rescue;
	const int64_t Second = time_freq();
	const auto Send = [] { return true; };
	Rescue.Observe(0, 5, true, true, 0, Send);
	Rescue.Suspend();
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 10 * Second, Send));
	ASSERT_TRUE(Rescue.Observe(0, 5, true, true, 13 * Second, Send));
	Rescue.Suspend();
	Rescue.Observe(0, 5, true, true, 50 * Second, Send);
	EXPECT_FALSE(Rescue.Observe(0, 5, true, true, 53 * Second, Send));
	Rescue.ResetSession();
	Rescue.Observe(0, 5, true, true, 54 * Second, Send);
	EXPECT_TRUE(Rescue.Observe(0, 5, true, true, 57 * Second, Send));
}
