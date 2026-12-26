#include <game/client/components/qmclient/fng.h>

#include <gtest/gtest.h>

TEST(QmFng, CountsVisibleTeamCharactersAndPrefersExtendedFreezeState)
{
	QmFng::SFrozenCounts Counts;
	Counts.Observe(TEAM_RED, true, true, 180, WEAPON_LASER);
	Counts.Observe(TEAM_RED, true, true, 0, WEAPON_NINJA);
	Counts.Observe(TEAM_RED, false, true, -1, WEAPON_NINJA);
	Counts.Observe(TEAM_BLUE, true, false, 0, WEAPON_NINJA);
	Counts.Observe(TEAM_BLUE, true, false, 0, WEAPON_LASER);
	Counts.Observe(TEAM_BLUE, true, true, -1, WEAPON_LASER);
	Counts.Observe(TEAM_SPECTATORS, true, false, 0, WEAPON_NINJA);
	EXPECT_EQ(Counts.m_aTeams[TEAM_RED].m_Known, 2);
	EXPECT_EQ(Counts.m_aTeams[TEAM_RED].m_Frozen, 1);
	EXPECT_EQ(Counts.m_aTeams[TEAM_BLUE].m_Known, 3);
	EXPECT_EQ(Counts.m_aTeams[TEAM_BLUE].m_Frozen, 2);
}

TEST(QmFng, NoVisibleCharactersOrDisabledHudKeepsOriginalScore)
{
	char aBuf[96];
	QmFng::STeamCount Count;
	Count.Format(aBuf, sizeof(aBuf), -2, "Frozen");
	EXPECT_STREQ(aBuf, "-2");
	Count.m_Known = 7;
	Count.Format(aBuf, sizeof(aBuf), 12, "Frozen");
	EXPECT_STREQ(aBuf, "12   Frozen 0/7");
	Count.Format(aBuf, sizeof(aBuf), 12, nullptr);
	EXPECT_STREQ(aBuf, "12");
}

namespace
{
	using QmFng::ECue;

	class QmFngFeedback : public testing::Test
	{
	protected:
		QmFng::CFeedback m_Feedback;
		CNetObj_PlayerInfo m_Local{};
		CNetObj_PlayerInfo m_Opponent{};
		CNetObj_GameData m_Data{};
		const CNetObj_PlayerInfo *m_apPlayers[2] = {&m_Local, &m_Opponent};

		void SetUp() override
		{
			m_Local.m_ClientId = 0;
			m_Local.m_Team = TEAM_RED;
			m_Opponent.m_ClientId = 1;
			m_Opponent.m_Team = TEAM_BLUE;
			m_Feedback.ObserveRound(m_Local, true, false, &m_Data, m_apPlayers);
		}

		ECue Kill(int Weapon, int Killer, int Victim, int Tick)
		{
			CNetMsg_Sv_KillMsg Msg{};
			Msg.m_Weapon = Weapon;
			Msg.m_Killer = Killer;
			Msg.m_Victim = Victim;
			return m_Feedback.OnKill(Msg, Victim == 0 ? m_Local.m_Team : m_Opponent.m_Team, Tick);
		}
	};

	TEST_F(QmFngFeedback, FreezingAndRescuingDoNotEndOrAdvanceSpree)
	{
		EXPECT_EQ(Kill(WEAPON_LASER, 0, 1, 100), ECue::FREEZE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 101), ECue::SPIKE_1);
		EXPECT_EQ(Kill(WEAPON_LASER, 1, 0, 102), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_HAMMER, 2, 0, 103), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_HAMMER, 0, 2, 104), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_GRENADE, 0, 1, 105), ECue::FREEZE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 106), ECue::SPIKE_2);
	}

	TEST_F(QmFngFeedback, DeduplicatesPerVictimAndKindWithinATick)
	{
		EXPECT_EQ(Kill(WEAPON_LASER, 0, 1, 40), ECue::FREEZE);
		EXPECT_EQ(Kill(WEAPON_LASER, 0, 1, 40), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 40), ECue::SPIKE_1);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 40), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 2, 40), ECue::SPIKE_2);
	}

	TEST_F(QmFngFeedback, LimitsPitchAndResetsAfterDeathOrSuicide)
	{
		for(int Tick = 1; Tick <= 4; ++Tick)
			Kill(WEAPON_NINJA, 0, 1, Tick);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 5), ECue::SPIKE_5);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 6), ECue::SPIKE_5);
		EXPECT_EQ(Kill(WEAPON_NINJA, 1, 0, 7), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 8), ECue::SPIKE_1);
		EXPECT_EQ(Kill(WEAPON_WORLD, 0, 0, 9), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 10), ECue::SPIKE_1);
	}

	TEST_F(QmFngFeedback, FiltersFriendlyAndUnrelatedEventsButAllowsSoloOpponents)
	{
		m_Opponent.m_Team = TEAM_RED;
		EXPECT_EQ(Kill(WEAPON_LASER, 0, 1, 1), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 2), ECue::NONE);
		m_Feedback.ObserveRound(m_Local, false, false, nullptr, m_apPlayers);
		EXPECT_EQ(Kill(WEAPON_NINJA, 2, 1, 3), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, MAX_CLIENTS, 3), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 3), ECue::SPIKE_1);
	}

	TEST_F(QmFngFeedback, PlaysOnceOnVictoryAndResetsForNextRound)
	{
		m_Data.m_TeamscoreRed = 5;
		m_Data.m_TeamscoreBlue = 4;
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 10), ECue::SPIKE_1);
		EXPECT_EQ(m_Feedback.ObserveRound(m_Local, true, true, &m_Data, m_apPlayers), ECue::WIN);
		EXPECT_EQ(m_Feedback.ObserveRound(m_Local, true, true, &m_Data, m_apPlayers), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 11), ECue::NONE);
		EXPECT_EQ(m_Feedback.ObserveRound(m_Local, true, false, &m_Data, m_apPlayers), ECue::NONE);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 12), ECue::SPIKE_1);
		m_Data.m_TeamscoreBlue = 6;
		EXPECT_EQ(m_Feedback.ObserveRound(m_Local, true, true, &m_Data, m_apPlayers), ECue::NONE);
	}

	TEST_F(QmFngFeedback, NoRetroactiveWinOrSpreeOnLocalPlayerChange)
	{
		m_Data.m_TeamscoreBlue = 6;
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 20), ECue::SPIKE_1);
		EXPECT_EQ(m_Feedback.ObserveRound(m_Opponent, true, true, &m_Data, m_apPlayers), ECue::NONE);
		m_Feedback.ObserveRound(m_Local, true, false, &m_Data, m_apPlayers);
		EXPECT_EQ(Kill(WEAPON_NINJA, 0, 1, 21), ECue::SPIKE_1);
	}

	TEST_F(QmFngFeedback, RequiresAnUnambiguousWinner)
	{
		EXPECT_FALSE(QmFng::Won(m_Local, true, nullptr, m_apPlayers));
		EXPECT_FALSE(QmFng::Won(m_Local, true, &m_Data, m_apPlayers));
		EXPECT_FALSE(QmFng::Won(m_Local, false, nullptr, m_apPlayers));
		m_Local.m_Score = 5;
		EXPECT_TRUE(QmFng::Won(m_Local, false, nullptr, m_apPlayers));
		m_Opponent.m_Team = TEAM_SPECTATORS;
		EXPECT_FALSE(QmFng::Won(m_Local, false, nullptr, m_apPlayers));
		EXPECT_FALSE(QmFng::Won(m_Opponent, false, nullptr, m_apPlayers));
	}
}
