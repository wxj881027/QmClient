#include <game/client/components/hud_frozen_tee_state.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

TEST(QmHudFrozenTeeState, AllHudPanelsShareOrderedMembersUntilTeamRevisionChanges)
{
	struct SScene
	{
		std::array<uint8_t, 5> m_aPlayers{1, 2, 7, 8, MAX_CLIENTS - 1};
		uint64_t m_Revision = 1;
		uint64_t TeamRevision() const { return m_Revision; }
		const auto &Players() const { return m_aPlayers; }
	} Scene;
	struct STeams
	{
		mutable int m_Reads = 0;
		int m_FirstTeam = TEAM_FLOCK;
		int Team(int Id) const
		{
			++m_Reads;
			if(Id == 1)
				return m_FirstTeam;
			if(Id == MAX_CLIENTS - 1)
				return TEAM_SUPER;
			return Id % 2 ? TEAM_FLOCK : 5;
		}
	} Teams;
	CHudTeamRoster Roster;
	const auto Team = Roster.Members(Scene, Teams, 5);
	ASSERT_EQ(Team.size(), 2u);
	EXPECT_EQ(Team[0], 2);
	EXPECT_EQ(Team[1], 8);
	EXPECT_EQ(Roster.Members(Scene, Teams, TEAM_FLOCK).size(), 2u);
	EXPECT_TRUE(Roster.Members(Scene, Teams, 3).empty());
	EXPECT_TRUE(Roster.Members(Scene, Teams, -1).empty());
	const auto Super = Roster.Members(Scene, Teams, TEAM_SUPER);
	ASSERT_EQ(Super.size(), 1u);
	EXPECT_EQ(Super[0], MAX_CLIENTS - 1);
	EXPECT_EQ(Teams.m_Reads, 5);

	Teams.m_FirstTeam = 5;
	++Scene.m_Revision;
	const auto Changed = Roster.Members(Scene, Teams, 5);
	ASSERT_EQ(Changed.size(), 3u);
	EXPECT_EQ(Changed.front(), 1);
	EXPECT_EQ(Roster.Members(Scene, Teams, TEAM_FLOCK).size(), 1u);
}

TEST(QmHudFrozenTeeState, SummaryUsesCurrentCountsAndMode)
{
	CHudFrozenSummary Summary;
	SHudFrozenTeamInfo Info{true, 9, 2, 1};
	EXPECT_STREQ(Summary.Get(Info, 1), "7/9");
	EXPECT_STREQ(Summary.Get(Info, 2), "2/9");
	Info.m_NumFrozen = 3;
	EXPECT_STREQ(Summary.Get(Info, 2), "3/9");
	EXPECT_STREQ(Summary.Get(Info, 0), "");
	Info.m_Available = false;
	EXPECT_STREQ(Summary.Get(Info, 1), "");
}

TEST(QmHudFrozenTeeState, ConfirmedDeathSuppressesStaleTimedAndDeepFreeze)
{
	SHudFrozenTeeState State;
	EXPECT_TRUE(QmHudTeeIsFrozen(State, 200, false));
	EXPECT_TRUE(QmHudTeeIsFrozen(State, -1, true));

	QmHudMarkTeeDead(State, 100, 105);

	EXPECT_TRUE(State.m_DeathOverride);
	EXPECT_EQ(State.m_DeathBarrierTick, 105);
	EXPECT_FALSE(QmHudTeeIsFrozen(State, 200, false));
	EXPECT_FALSE(QmHudTeeIsFrozen(State, -1, true));
}

TEST(QmHudFrozenTeeState, BufferedPreDeathCharacterCannotRemoveDeathOverride)
{
	SHudFrozenTeeState State;
	QmHudMarkTeeDead(State, 100, 105);

	QmHudObserveTeeCharacterSnapshot(State, true, 104);
	EXPECT_TRUE(State.m_DeathOverride);
	QmHudObserveTeeCharacterSnapshot(State, true, 105);
	EXPECT_TRUE(State.m_DeathOverride);
}

TEST(QmHudFrozenTeeState, NetworkClippingDoesNotPretendTheTeeRespawned)
{
	SHudFrozenTeeState AliveState;
	QmHudObserveTeeCharacterSnapshot(AliveState, false, 200);
	EXPECT_TRUE(QmHudTeeIsFrozen(AliveState, 250, false));

	SHudFrozenTeeState DeadState;
	QmHudMarkTeeDead(DeadState, 100, 105);
	QmHudObserveTeeCharacterSnapshot(DeadState, false, 200);
	EXPECT_TRUE(DeadState.m_DeathOverride);
	EXPECT_FALSE(QmHudTeeIsFrozen(DeadState, 250, false));
}

TEST(QmHudFrozenTeeState, FreshRespawnUsesTheNewFreezeState)
{
	SHudFrozenTeeState State;
	QmHudMarkTeeDead(State, 100, 105);

	QmHudObserveTeeCharacterSnapshot(State, true, 106);

	EXPECT_FALSE(State.m_DeathOverride);
	EXPECT_EQ(State.m_DeathBarrierTick, -1);
	EXPECT_FALSE(QmHudTeeIsFrozen(State, 0, false));
	EXPECT_TRUE(QmHudTeeIsFrozen(State, 200, false));
	EXPECT_TRUE(QmHudTeeIsFrozen(State, -1, true));
}

TEST(QmHudFrozenTeam, ExactCapacityPreservesClientOrderAndFrozenFlags)
{
	SHudFrozenTeamInfo Team;
	Team.AddMember(0, true);
	Team.AddMember(4, false);
	Team.AddMember(MAX_CLIENTS - 1, true);
	EXPECT_EQ(Team.m_NumInTeam, 3);
	EXPECT_EQ(Team.m_NumFrozen, 2);

	std::vector<int> vClients;
	std::vector<bool> vFrozen;
	Team.ForEachVisible(3, [&](int ClientId, bool Frozen, int Slot) {
		EXPECT_EQ(Slot, (int)vClients.size());
		vClients.push_back(ClientId);
		vFrozen.push_back(Frozen);
	});
	EXPECT_EQ(vClients, (std::vector<int>{0, 4, MAX_CLIENTS - 1}));
	EXPECT_EQ(vFrozen, (std::vector<bool>{true, false, true}));
}

TEST(QmHudFrozenTeam, OverflowPrioritizesUnfrozenTeesWithoutChangingSummary)
{
	SHudFrozenTeamInfo Team;
	Team.AddMember(1, true);
	Team.AddMember(3, false);
	Team.AddMember(5, true);
	Team.AddMember(6, false);
	Team.AddMember(9, true);
	auto Visible = [&](int Capacity) {
		std::vector<int> vClients;
		Team.ForEachVisible(Capacity, [&](int ClientId, bool, int) { vClients.push_back(ClientId); });
		return vClients;
	};
	EXPECT_TRUE(Visible(0).empty());
	EXPECT_EQ(Visible(1), (std::vector<int>{3}));
	EXPECT_EQ(Visible(4), (std::vector<int>{3, 6, 1, 5}));
	EXPECT_EQ(Visible(6), (std::vector<int>{1, 3, 5, 6, 9}));
	EXPECT_EQ(Team.m_NumInTeam, 5);
	EXPECT_EQ(Team.m_NumFrozen, 3);
}

TEST(QmHudFrozenTeam, FullFrozenTeamStillFillsTheFirstRow)
{
	SHudFrozenTeamInfo Team;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
		Team.AddMember(ClientId, true);
	std::vector<int> vClients;
	Team.ForEachVisible(3, [&](int ClientId, bool Frozen, int) {
		EXPECT_TRUE(Frozen);
		vClients.push_back(ClientId);
	});
	EXPECT_EQ(vClients, (std::vector<int>{0, 1, 2}));
	EXPECT_EQ(Team.m_NumFrozen, MAX_CLIENTS);
}

TEST(QmHudFrozenTeeLayout, EmptyTeamHasNoEditorOrMessageBounds)
{
	const auto Layout = QmHudFrozenTeeLayout(480.0f, 300.0f, 0, 15.0f, 2, false, 0.0f);
	EXPECT_EQ(Layout.Capacity(), 0);
	EXPECT_FLOAT_EQ(Layout.m_Rect.w, 0.0f);
	EXPECT_FLOAT_EQ(Layout.m_Rect.h, 0.0f);
}

TEST(QmHudFrozenTeeLayout, VisibleRowsAndTeeCentersShareTheIslandBoundary)
{
	const auto Layout = QmHudFrozenTeeLayout(480.0f, 300.0f, 15, 15.0f, 2, false, 380.0f);
	ASSERT_EQ(Layout.Capacity(), 12);
	EXPECT_FLOAT_EQ(Layout.m_Rect.x, 384.0f);
	EXPECT_FLOAT_EQ(Layout.m_Rect.w, 90.0f);
	EXPECT_FLOAT_EQ(Layout.m_Rect.h, 33.0f);
	EXPECT_FLOAT_EQ(Layout.TeePosition(0).x, 391.5f);
	EXPECT_FLOAT_EQ(Layout.TeePosition(6).x, Layout.TeePosition(0).x);
	EXPECT_FLOAT_EQ(Layout.TeePosition(6).y - Layout.TeePosition(0).y, 15.0f);
	EXPECT_LT(Layout.TeePosition(11).y, Layout.m_Rect.h);
}

TEST(QmHudFrozenTeeLayout, ShortTeamOnlyOccupiesItsActualCells)
{
	const auto Layout = QmHudFrozenTeeLayout(480.0f, 300.0f, 2, 15.0f, 6, true, 0.0f);
	EXPECT_FLOAT_EQ(Layout.m_Rect.w, 30.0f);
	EXPECT_FLOAT_EQ(Layout.m_Rect.h, 18.0f);
}

TEST(QmHudFrozenTeeLayout, LargeEditorScaleWrapsWithinTheScreen)
{
	for(const float Width : {225.0f, 400.0f, 533.0f, 700.0f})
	{
		SCOPED_TRACE(Width);
		const auto Layout = QmHudFrozenTeeLayout(Width, 300.0f, 64, 20.0f, 6, false, 0.0f, 4.0f);
		ASSERT_GT(Layout.Capacity(), 0);
		EXPECT_LE(Layout.m_Rect.w * 4.0f, Width);
		EXPECT_LE(Layout.m_Rect.h * 4.0f, 300.0f);
		const auto Last = Layout.TeePosition(Layout.Capacity() - 1);
		EXPECT_LT(Last.x, Layout.m_Rect.x + Layout.m_Rect.w);
		EXPECT_LT(Last.y, Layout.m_Rect.h);
	}
}
