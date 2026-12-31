#include <game/client/components/qmclient/scoreboard_score_format.h>
#include <game/client/gameclient.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <limits>
#include <string>

namespace
{
	using namespace scoreboard_score;

	std::string Format(SValue Value)
	{
		char aScore[32];
		Value.Format(aScore, sizeof(aScore));
		return aScore;
	}

	TEST(QmScoreboardScore, ReusedSlotTracksKindAndBufferLength)
	{
		CScoreText<16> Hud;
		CScoreText<64> Board;
		for(const auto Value : {SValue{}, SValue{EKind::POINTS, 0}, SValue{EKind::POINTS, 65000}, SValue{EKind::RACE7_TIME, 65000},
			    SValue{EKind::LEGACY_TIME, 65000}, SValue{EKind::DDNET_TIME, 65000}, SValue{EKind::RACE7_TIME, std::numeric_limits<int>::max()}, SValue{}})
		{
			char aExpected[16];
			Value.Format(aExpected, sizeof(aExpected));
			EXPECT_STREQ(Hud.Get(Value), aExpected);
			EXPECT_STREQ(Hud.Get(Value), aExpected);
			EXPECT_EQ(Board.Get(Value), Format(Value));
		}
		CDecimalText Points;
		EXPECT_STREQ(Points.Get(0), "0");
		EXPECT_STREQ(Points.Get(std::numeric_limits<int64_t>::min()), "-9223372036854775808");
		EXPECT_STREQ(Points.Get(999), "999");
	}

	TEST(QmScoreboardScore, IdentityPrivacyAndWordListAreIndependentOfScoreUpdates)
	{
		struct SPlayers
		{
			bool m_Hidden = false;
			const char *m_pName = "first";
			mutable int m_Formats = 0;

			bool ShouldHideStreamerIdentity(int) const { return m_Hidden; }
			void FormatStreamerName(int Id, char *pOut, int Size) const
			{
				++m_Formats;
				if(m_Hidden)
					str_format(pOut, Size, "%d", Id);
				else
					str_copy(pOut, m_pName, Size);
			}
			void FormatStreamerClan(int, char *pOut, int Size) const { str_copy(pOut, m_Hidden ? "" : "clan", Size); }
		} Players;
		CPlayerLabel<true> Label;
		Label.Prepare(Players, 7, {1, 0, true});
		Label.Prepare(Players, 7, {1, 0, true});
		EXPECT_EQ(Players.m_Formats, 1);
		EXPECT_STREQ(Label.m_aName, "first");
		Players.m_Hidden = true;
		Label.Prepare(Players, 7, {2, 0, true});
		EXPECT_TRUE(Label.m_Hidden);
		EXPECT_STREQ(Label.m_aName, "7");
		EXPECT_STREQ(Label.m_aClan, "");
		Label.Prepare(Players, 9, {2, 0, true});
		EXPECT_STREQ(Label.m_aName, "9");
		Players.m_Hidden = false;
		Label.Prepare(Players, 9, {3, 0, true});
		EXPECT_FALSE(Label.m_Hidden);
		EXPECT_STREQ(Label.m_aClan, "clan");
		Players.m_pName = "next";
		Label.Prepare(Players, 9, {4, 0, true});
		EXPECT_STREQ(Label.m_aName, "next");
		Players.m_pName = "***";
		Label.Prepare(Players, 9, {4, 1, true});
		EXPECT_STREQ(Label.m_aName, "***");
		Players.m_pName = "filtered";
		Label.Prepare(Players, 9, {4, 2, true});
		EXPECT_STREQ(Label.m_aName, "filtered");
		const int BeforeRetry = Players.m_Formats;
		Label.Prepare(Players, 9, {4, 0, false});
		Label.Prepare(Players, 9, {4, 0, false});
		EXPECT_EQ(Players.m_Formats, BeforeRetry + 2);
		Players.m_pName = "next";
		Label.Prepare(Players, 9, {4, 0, true});
		EXPECT_STREQ(Label.m_aName, "next");
	}

	TEST(QmScoreboardScore, FirstClanRowAfterHiddenOrFilteredIdentityUsesCurrentText)
	{
		struct SPlayers
		{
			bool m_Hidden = false;
			const char *m_pClan = "first";
			mutable int m_Names = 0;
			mutable int m_Clans = 0;
			bool ShouldHideStreamerIdentity(int) const { return m_Hidden; }
			void FormatStreamerName(int, char *pOut, int Size) const
			{
				++m_Names;
				str_copy(pOut, m_Hidden ? "7" : "name", Size);
			}
			void FormatStreamerClan(int, char *pOut, int Size) const
			{
				++m_Clans;
				str_copy(pOut, m_pClan, Size);
			}
		} Players;
		CPlayerLabel<true> Label;
		Label.Prepare(Players, 7, {1, 0, true}, false);
		EXPECT_EQ(Players.m_Clans, 0);
		Label.Prepare(Players, 7, {1, 0, true}, true);
		EXPECT_STREQ(Label.m_aClan, "first");
		Label.Prepare(Players, 7, {1, 0, true}, false);
		Label.Prepare(Players, 7, {1, 0, true}, true);
		EXPECT_EQ(Players.m_Clans, 1);
		EXPECT_EQ(Players.m_Names, 1);

		Players.m_Hidden = true;
		Label.Prepare(Players, 7, {2, 0, true});
		EXPECT_STREQ(Label.m_aClan, "");
		EXPECT_EQ(Players.m_Clans, 1);
		Players.m_Hidden = false;
		Label.Prepare(Players, 7, {3, 0, true}, false);
		Players.m_pClan = "***";
		Label.Prepare(Players, 7, {3, 1, true}, false);
		EXPECT_STREQ(Label.m_aClan, "");
		Label.Prepare(Players, 7, {3, 1, true});
		EXPECT_STREQ(Label.m_aClan, "***");
		EXPECT_EQ(Players.m_Clans, 2);
	}

	TEST(QmScoreboardScore, HiddenOrMixedMembersSuppressSharedClanTitleInAnyOrder)
	{
		struct SPlayers
		{
			struct SPlayer
			{
				char m_aClan[MAX_CLAN_LENGTH];
			};
			SPlayer m_aClients[4]{{"春天"}, {"春天"}, {"其他"}, {""}};
			int m_Hidden = -1;
			bool ShouldHideStreamerIdentity(int Id) const { return Id == m_Hidden; }
		} Players;
		CTeamName Name;
		Name.Include(Players, 1);
		EXPECT_EQ(Name.Name(Players), nullptr);
		Name.Include(Players, 0);
		EXPECT_STREQ(Name.Name(Players), "春天");
		Name.Include(Players, 2);
		EXPECT_EQ(Name.Name(Players), nullptr);
		for(int Hidden : {0, 1, 2})
		{
			Name = {};
			Players.m_Hidden = Hidden;
			str_copy(Players.m_aClients[2].m_aClan, "春天");
			for(int Id : {0, 1, 2})
				Name.Include(Players, Id);
			EXPECT_EQ(Name.Name(Players), nullptr);
		}
		Name = {};
		Players.m_Hidden = -1;
		for(int Id : {0, 1, 3})
			Name.Include(Players, Id);
		EXPECT_EQ(Name.Name(Players), nullptr);
	}

	TEST(QmScoreboardScore, LocalizedLabelsRefreshOnLanguageAndDisplayedValuesOnly)
	{
		CLocalizedText<3> Text;
		int Formats = 0;
		const auto Label = [&](uint64_t Revision, const char *pPrefix, int Team, int Size, int Max) {
			return Text.Get(Revision, {Team, Size, Max}, [&](auto &aText) {
				++Formats;
				str_format(aText, sizeof(aText), "%s%d %d/%d", pPrefix, Team, Size, Max);
			});
		};
		EXPECT_STREQ(Label(0, "Team ", 4, 3, 16), "Team 4 3/16");
		EXPECT_STREQ(Label(0, "Team ", 4, 3, 16), "Team 4 3/16");
		EXPECT_EQ(Formats, 1);
		EXPECT_STREQ(Label(1, "队伍", 4, 3, 16), "队伍4 3/16");
		EXPECT_STREQ(Label(1, "队伍", 4, 3, 64), "队伍4 3/64");
		EXPECT_STREQ(Label(1, "队伍", 4, 2, 64), "队伍4 2/64");
		EXPECT_STREQ(Label(1, "队伍", 5, 2, 64), "队伍5 2/64");
		EXPECT_EQ(Formats, 5);
	}

	TEST(QmScoreboardScore, PrefetchRosterUsesVisiblePrefixAndNeverReusesUnpublishedRelations)
	{
		CScoreboardQueryRoster Roster;
		const std::array<int, 4> aPlayers{1, 4, 8, 10};
		int Hidden = 4;
		int Reads = 0;
		const auto Visible = [&](int Id) {
			++Reads;
			return Id != Hidden;
		};
		const auto Warm = Roster.Select(3, true, aPlayers, 2, Visible);
		ASSERT_EQ(Warm.size(), 2u);
		EXPECT_EQ(Warm[0], 1);
		EXPECT_EQ(Warm[1], 8);
		const auto Open = Roster.Select(3, true, aPlayers, MAX_CLIENTS, Visible);
		ASSERT_EQ(Open.size(), 3u);
		EXPECT_EQ(Open[2], 10);
		EXPECT_EQ(Reads, 4);

		Hidden = 1;
		EXPECT_EQ(Roster.Select(4, true, aPlayers, 1, Visible).front(), 4);
		Hidden = 4;
		EXPECT_EQ(Roster.Select(4, false, aPlayers, 1, Visible).front(), 1);
		Hidden = 1;
		EXPECT_EQ(Roster.Select(4, true, aPlayers, 1, Visible).front(), 4);
		Roster.Invalidate();
		EXPECT_TRUE(Roster.Select(4, true, std::array<int, 0>{}, MAX_CLIENTS, Visible).empty());
	}

	TEST(QmScoreboardScore, DetectsFngFlagsAndModNames)
	{
		CGameInfo Info{};
		EXPECT_TRUE(Info.ScoreboardMode(false, "DDFightNet FNG").m_Fng);
		EXPECT_TRUE(Info.ScoreboardMode(false, "solofng2++").m_Fng);
		EXPECT_FALSE(Info.ScoreboardMode(false, "DDRace").m_Fng);
		Info.m_PredictFNG = true;
		EXPECT_TRUE(Info.ScoreboardMode(false, "DM").m_Fng);
		Info.m_PredictFNG = false;
		Info.m_EntitiesFNG = true;
		EXPECT_TRUE(Info.ScoreboardMode(false, "DM").m_Fng);
	}

	TEST(QmScoreboardScore, ProtocolFngIdentitySurvivesWithoutPredictionEntitiesOrName)
	{
		CGameInfo Info{};
		Info.m_Fng = true;
		EXPECT_TRUE(Info.ScoreboardMode(false, "Custom").m_Fng);
	}

	TEST(QmScoreboardScore, MixedFngSnapshotPreservesFinishBesideUnsetPlayer)
	{
		const SMode Mode{false, true, true};
		const bool UseFinishFields = Mode.UseFinishFields(true, false);
		const auto Finisher = Mode.Resolve(104, UseFinishFields, 59, 123);
		const auto Scorer = Mode.Resolve(120, UseFinishFields, FinishTime::UNSET, 0);
		EXPECT_EQ(Finisher.m_Kind, EKind::DDNET_TIME);
		EXPECT_EQ(Finisher.m_Value, 59123);
		EXPECT_EQ(Format(Finisher), "00:59");
		EXPECT_EQ(Scorer.m_Kind, EKind::POINTS);
		EXPECT_EQ(Format(Scorer), "120");
		EXPECT_TRUE(Finisher.Precedes(Scorer));
		EXPECT_EQ(Mode.Column(Finisher.IsTime(), Scorer.m_Kind == EKind::POINTS), EColumn::TIME_AND_SCORE);
	}

	TEST(QmScoreboardScore, MixedColumnKeepsEachTeamTitleScore)
	{
		CNetObj_GameData GameData{};
		GameData.m_TeamscoreRed = 17;
		GameData.m_TeamscoreBlue = 23;
		const auto Red = ResolveTitleScore(EColumn::TIME_AND_SCORE, true, &GameData, TEAM_RED);
		const auto Blue = ResolveTitleScore(EColumn::TIME_AND_SCORE, true, &GameData, TEAM_BLUE);
		EXPECT_EQ(Red.m_Source, ETitleSource::TEAM_SCORE);
		EXPECT_EQ(Red.m_TeamScore, 17);
		EXPECT_EQ(Blue.m_Source, ETitleSource::TEAM_SCORE);
		EXPECT_EQ(Blue.m_TeamScore, 23);
		EXPECT_EQ(ResolveTitleScore(EColumn::TIME_AND_SCORE, false, &GameData, TEAM_GAME).m_Source, ETitleSource::MAP_BEST);
	}

	TEST(QmScoreboardScore, LegacyDdraceTime)
	{
		const SMode Mode{false, true, false};
		EXPECT_EQ(Format(Mode.Resolve(-59, false, -1, 0)), "00:59");
		EXPECT_EQ(Format(Mode.Resolve(0, false, -1, 0)), "00:00");
		EXPECT_EQ(Format(Mode.Resolve(std::numeric_limits<int>::min(), false, -1, 0)), "596523:14:08");
		EXPECT_EQ(Format(Mode.Resolve(-9999, false, -1, 0)), "");
		EXPECT_EQ(Mode.Column(false, false), EColumn::TIME);
	}

	TEST(QmScoreboardScore, DdraceFinishFieldTakesPrecedence)
	{
		const SMode Mode{false, true, false};
		const auto Time = Mode.Resolve(-9999, true, 60, 901);
		EXPECT_EQ(Time.m_Kind, EKind::DDNET_TIME);
		EXPECT_EQ(Time.m_Value, 60901);
		EXPECT_EQ(Format(Time), "01:00");
		EXPECT_TRUE(Mode.Resolve(-60, true, 60, 900).Precedes(Time));
		EXPECT_EQ(Format(Mode.Resolve(-59, true, -1, 0)), "");
		EXPECT_EQ(Format(Mode.Resolve(-9999, true, 0, 0)), "00:00");
	}

	TEST(QmScoreboardScore, PointsIgnoreFinishFieldsAndPutMissingLast)
	{
		for(bool Fng : {false, true})
		{
			const SMode Mode{false, false, Fng};
			for(bool HasFinishTimes : {false, true})
			{
				SCOPED_TRACE(::testing::Message() << "Fng=" << Fng << ", HasFinishTimes=" << HasFinishTimes);
				std::array<int, 7> aScores = {-9, -9999, 61, -10500, 0, 104, 100001};
				auto Resolve = [&](int Score) { return Mode.Resolve(Score, HasFinishTimes, -1, 0); };
				std::stable_sort(aScores.begin(), aScores.end(), [&](int A, int B) { return Resolve(A).Precedes(Resolve(B)); });
				EXPECT_EQ(aScores, (std::array<int, 7>{100001, 104, 61, 0, -9, -10500, -9999}));
				for(int Score : aScores)
					EXPECT_EQ(Format(Resolve(Score)), Score == -9999 ? "" : std::to_string(Score));
				EXPECT_EQ(Format(Mode.Resolve(-9, HasFinishTimes, 60, 123)), "-9");
			}
			EXPECT_EQ(Mode.Column(false, true), EColumn::SCORE);
		}
	}

	TEST(QmScoreboardScore, MixedFngOrdersFinishersThenPointsThenMissing)
	{
		const SMode Mode{false, true, true};
		const auto First = Mode.Resolve(-9999, true, 0, 0);
		const auto Second = Mode.Resolve(104, true, 59, 123);
		const auto High = Mode.Resolve(94, true, -1, 0);
		const auto Low = Mode.Resolve(59, true, -1, 0);
		const auto Negative = Mode.Resolve(-9, true, -1, 0);
		const auto Missing = Mode.Resolve(-9999, true, -1, 0);
		EXPECT_EQ(Format(First), "00:00");
		EXPECT_EQ(Format(Second), "00:59");
		EXPECT_EQ(Format(High), "94");
		EXPECT_EQ(Format(Low), "59");
		EXPECT_EQ(Format(Negative), "-9");
		EXPECT_EQ(Format(Missing), "");
		EXPECT_TRUE(First.Precedes(Second));
		EXPECT_TRUE(Second.Precedes(High));
		EXPECT_TRUE(High.Precedes(Low));
		EXPECT_TRUE(Low.Precedes(Negative));
		EXPECT_TRUE(Negative.Precedes(Missing));
		EXPECT_FALSE(High.Precedes(High));
		EXPECT_FALSE(Missing.Precedes(High));
		EXPECT_EQ(Mode.Column(false, true), EColumn::SCORE);
		EXPECT_EQ(Mode.Column(true, false), EColumn::TIME);
		EXPECT_EQ(Mode.Column(true, true), EColumn::TIME_AND_SCORE);
	}

	TEST(QmScoreboardScore, LegacyMixedFngRetainsNegativeRaceSeconds)
	{
		const SMode Mode{false, true, true};
		EXPECT_EQ(Format(Mode.Resolve(59, false, -1, 0)), "59");
		EXPECT_EQ(Format(Mode.Resolve(0, false, -1, 0)), "0");
		EXPECT_EQ(Format(Mode.Resolve(-59, false, -1, 0)), "00:59");
		EXPECT_EQ(Format(Mode.Resolve(-59, true, FinishTime::UNSET, 0)), "00:59");
		EXPECT_EQ(Format(Mode.Resolve(-9999, false, -1, 0)), "");
	}

	TEST(QmScoreboardScore, RankPreferenceOnlyAppliesOutsideFngMatches)
	{
		EXPECT_FALSE((SMode{false, false, true}.AllowsRankSort()));
		EXPECT_FALSE((SMode{false, true, true}.AllowsRankSort()));
		EXPECT_FALSE((SMode{true, true, true}.AllowsRankSort()));
		EXPECT_TRUE((SMode{true, true, false}.AllowsRankSort()));
		EXPECT_TRUE((SMode{false, true, false}.AllowsRankSort()));
	}

	TEST(QmScoreboardScore, Race7AlwaysUsesSnapshotMilliseconds)
	{
		const SMode Mode{true, false, true};
		const auto Finish = Mode.Resolve(61234, true, -1, 0);
		const auto Missing = Mode.Resolve(-1, true, 100, 10);
		EXPECT_EQ(Format(Finish), "01:01.23");
		EXPECT_EQ(Format(Missing), "");
		EXPECT_TRUE(Mode.Resolve(61233, false, -1, 0).Precedes(Finish));
		EXPECT_TRUE(Finish.Precedes(Missing));
		EXPECT_EQ(Mode.Column(false, false), EColumn::TIME);
	}
}
