#include <game/client/components/qmclient/local_saves_component.h>
#include <game/client/components/qmclient/qmclient.h>
#include <game/client/player_directory.h>

#include <gtest/gtest.h>
#include <test/support/friend_last_seen_test_support.h>

#include <algorithm>
#include <array>
#include <vector>

namespace
{
	class QmExtensionPlayers : public testing::Test
	{
	protected:
		struct SCharacter
		{
			bool m_Active = false;
			bool m_HasExtendedData = false;
			bool m_HasExtendedDisplayInfo = false;
			CNetObj_DDNetCharacter m_ExtendedData{};
		};
		struct SPlayer
		{
			char m_aName[MAX_NAME_LENGTH]{};
			char m_aClan[MAX_CLAN_LENGTH]{};
			bool m_Active = false;
			bool m_Solo = false;
			bool m_Friend = false;
			bool m_Foe = false;
		};
		struct SGame
		{
			CClientScene m_Scene;
			const CClientScene &Scene() const { return m_Scene; }
			std::array<SPlayer, MAX_CLIENTS> m_aClients{};
			struct
			{
				int m_LocalClientId = -1;
				struct
				{
					bool m_Active = false;
					int m_SpectatorId = SPEC_FREEVIEW;
				} m_SpecInfo;
				SCharacter m_aCharacters[MAX_CLIENTS]{};
				const CNetObj_PlayerInfo *m_apPlayerInfos[MAX_CLIENTS]{};
				const CNetObj_PlayerInfo *m_apPrevPlayerInfos[MAX_CLIENTS]{};
				const CNetObj_PlayerInfo *m_apInfoByName[MAX_CLIENTS]{};
			} m_Snap;
		} m_Game;
		CNetObj_PlayerInfo m_aInfo[MAX_CLIENTS]{};
		CPlayerDirectory m_Directory;
		CTeamsCore m_Teams;
		CFriendLastSeenTestFriends m_Friends;
		CTClientRestoreTeams m_Restore;

		void Add(int Id, const char *pName, int Team = TEAM_RED)
		{
			m_Game.m_aClients[Id].m_Active = true;
			str_copy(m_Game.m_aClients[Id].m_aName, pName);
			m_aInfo[Id].m_ClientId = Id;
			m_aInfo[Id].m_Team = Team;
			m_Game.m_Snap.m_apPlayerInfos[Id] = &m_aInfo[Id];
		}

		void Publish()
		{
			auto &Snap = m_Game.m_Snap;
			std::fill_n(Snap.m_apInfoByName, MAX_CLIENTS, nullptr);
			CClientIdSet Present;
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				if(Snap.m_apPlayerInfos[Id])
					Present.insert(Id);
			m_Directory.PublishIdentities(Snap, Present, m_Game.m_aClients, m_Friends, m_Friends, false);
			m_Game.m_Scene.Publish(Snap, m_Game.m_aClients, m_Teams);
			m_Directory.BindNames(Snap);
		}
	};
}

TEST_F(QmExtensionPlayers, DeparturesArePublishedOnceAndFriendsFollowTheCurrentConnection)
{
	class CTestFriends final : public CFriendLastSeenTestFriends
	{
	public:
		mutable int m_Reads = 0;
		bool IsFriend(const char *pName, const char *, bool) const override
		{
			++m_Reads;
			return str_comp(pName, "Alice") == 0;
		}
	} Friends;
	constexpr int Id = MAX_CLIENTS - 1;
	Add(Id, "Alice");
	Add(0, "Bob");
	auto &Snap = m_Game.m_Snap;
	auto &Player = m_Game.m_aClients[Id];
	Snap.m_LocalClientId = 0;
	CClientIdSet Present;
	Present.insert(0);
	Present.insert(Id);
	const auto Update = [&] {
		return m_Directory.PublishIdentities(Snap, Present, m_Game.m_aClients, Friends, m_Friends, false);
	};
	EXPECT_TRUE(Update().empty());
	EXPECT_TRUE(Player.m_Friend);
	EXPECT_EQ(Friends.m_Reads, 2);
	Snap.m_LocalClientId = Id;
	EXPECT_TRUE(Update().empty());
	EXPECT_FALSE(Player.m_Friend);
	EXPECT_EQ(Friends.m_Reads, 2);
	Snap.m_LocalClientId = 0;
	Friends.Set({"Alice"});
	EXPECT_TRUE(Update().empty());
	EXPECT_TRUE(Player.m_Friend);
	EXPECT_EQ(Friends.m_Reads, 4);

	Snap.m_apPlayerInfos[Id] = nullptr;
	Present.erase(Id);
	const auto Left = Update();
	EXPECT_TRUE(Left.contains(Id));
	EXPECT_FALSE(Left.contains(0));
	EXPECT_FALSE(Player.m_Friend);
	EXPECT_TRUE(Update().empty());
	Add(Id, "Changed");
	Present.insert(Id);
	EXPECT_TRUE(Update().empty());
	EXPECT_FALSE(Player.m_Friend);
	EXPECT_EQ(Friends.m_Reads, 5);
	m_Directory.BindNames(Snap);
	EXPECT_EQ(Snap.m_apInfoByName[0], &m_aInfo[0]);
	EXPECT_EQ(Snap.m_apInfoByName[1], &m_aInfo[Id]);
}

TEST_F(QmExtensionPlayers, ProfileRevisionsInvalidateOnlyTheDecodedIdentityAndRebindFreshInfo)
{
	constexpr int Id = 3;
	Add(Id, "Zoe");
	Add(6, "Bee");
	CNetObj_ClientInfo Profile{};
	const auto Decode = [&](const char *pName) {
		m_Directory.PublishProfile(Id, Profile, {-1, false, false}, [&] {
			str_copy(m_Game.m_aClients[Id].m_aName, pName);
			return CPlayerDirectory::SProfileFlags{};
		});
		Publish();
	};
	Decode("Zoe");
	EXPECT_EQ(m_Game.m_Snap.m_apInfoByName[1], &m_aInfo[Id]);
	const auto Revision = m_Directory.IdentityRevision();
	CNetObj_PlayerInfo Replacement = m_aInfo[Id];
	m_Game.m_Snap.m_apPlayerInfos[Id] = &Replacement;
	Decode("Zoe");
	EXPECT_EQ(m_Directory.IdentityRevision(), Revision);
	EXPECT_EQ(m_Game.m_Snap.m_apInfoByName[1], &Replacement);

	Profile.m_ColorBody = 123;
	Decode("Zoe");
	EXPECT_EQ(m_Directory.IdentityRevision(), Revision);
	Profile.m_aName[0] = 1;
	Decode("Amy");
	EXPECT_GT(m_Directory.IdentityRevision(), Revision);
	EXPECT_EQ(m_Game.m_Snap.m_apInfoByName[0], &Replacement);
	m_Directory.InvalidateProfile(Id);
	Decode("Zoe");
	EXPECT_EQ(m_Game.m_Snap.m_apInfoByName[1], &Replacement);
}

TEST_F(QmExtensionPlayers, ExactNameUsesLowestMatchingIdIncludingSpectators)
{
	Add(8, "Alice");
	Add(1, "alice");
	Add(6, "Alice", TEAM_SPECTATORS);
	Add(4, "Bob");
	Publish();
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Alice"), 6);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "alice"), 1);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "ALICE"), -1);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Bob"), 4);
}

TEST_F(QmExtensionPlayers, EarlyMessagesUseLiveSlotsBeforeDirectoryBinding)
{
	Add(5, "栖梦");
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "栖梦"), 5);
	m_Game.m_Scene.Publish(m_Game.m_Snap, m_Game.m_aClients, m_Teams);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "栖梦"), 5);
	Publish();
	m_Game.m_Scene.Invalidate();
	m_Game.m_aClients[5].m_Active = false;
	Add(9, "栖梦");
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "栖梦"), 9);
}

TEST_F(QmExtensionPlayers, LiveSlotMissingFromNameOrderRemainsEligible)
{
	Add(4, "Name");
	Add(1, "Name");
	m_Game.m_Snap.m_apPlayerInfos[1] = nullptr;
	Publish();
	ASSERT_EQ(m_Game.Scene().Players().Size(), 1);
	ASSERT_EQ(m_Game.Scene().Active().Size(), 2);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Name"), 1);
}

TEST_F(QmExtensionPlayers, RepublishedViewUsesCurrentIdentityAfterLocalSwapAndSlotReuse)
{
	Add(2, "Old");
	Add(3, "Main");
	m_Game.m_Snap.m_LocalClientId = 3;
	Publish();
	ASSERT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Old"), 2);
	m_Game.m_Snap.m_LocalClientId = 2;
	m_Game.m_Snap.m_SpecInfo.m_Active = true;
	m_Game.m_Snap.m_SpecInfo.m_SpectatorId = 3;
	Add(2, "New");
	Publish();
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Old"), -1);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "New"), 2);
	EXPECT_EQ(QmClientPlayers::FindActiveByName(m_Game, "Main"), 3);
}

TEST_F(QmExtensionPlayers, DeveloperBatchKeepsFirstMatchingLeaseInSlotOrder)
{
	Add(7, "A");
	Add(3, "B");
	SQmDeveloperPresenceParseResult Result{true, 10, {}};
	const auto AddLease = [&](int Id, const char *pName, int Bucket) {
		Result.m_vPresences.push_back({"dev", "room", Id, pName, false, 1, 20, Bucket});
	};
	AddLease(7, "old", 4);
	AddLease(7, "A", 8);
	AddLease(7, "A", 9);
	AddLease(2, "gone", 10);
	AddLease(3, "B", 12);
	std::vector<int> vStyles;
	QmClientPlayers::VisitParsedDevelopers(Result, m_Game.m_aClients, [&](const auto &Presence) {
		vStyles.push_back(Presence.m_StyleBucket);
	});
	EXPECT_EQ(vStyles, (std::vector<int>{12, 8}));
}

TEST_F(QmExtensionPlayers, RestoreCountsRefreshForTeamMessagesWithoutNextSnapshot)
{
	Add(2, "Main");
	Add(7, "Dummy");
	Add(9, "Other", TEAM_SPECTATORS);
	m_Teams.Team(2, 4);
	m_Teams.Team(7, 4);
	m_Teams.Team(9, 5);
	Publish();
	const auto Counts = [&]() -> const auto & {
		return m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, m_Teams);
	};
	EXPECT_EQ(Counts()[4], 2);
	EXPECT_EQ(Counts()[5], 1);
	m_Teams.Team(9, 4);
	m_Game.m_Scene.RefreshTeams(m_Game.m_Snap, m_Game.m_aClients, m_Teams);
	EXPECT_EQ(Counts()[4], 3);
	EXPECT_EQ(Counts()[5], 0);
	m_Game.m_aClients[9].m_Active = false;
	m_Game.m_Snap.m_apPlayerInfos[9] = nullptr;
	Publish();
	EXPECT_EQ(Counts()[4], 2);
}

TEST_F(QmExtensionPlayers, RepeatedRestoreQueriesReuseCountsUntilTeamsAreRepublished)
{
	struct SObservedTeams
	{
		const CTeamsCore &m_Source;
		mutable int m_Reads = 0;
		int Team(int Id) const
		{
			++m_Reads;
			return m_Source.Team(Id);
		}
	} Observed{m_Teams};
	Add(1, "Main");
	Add(7, "Dummy");
	m_Teams.Team(1, 2);
	m_Teams.Team(7, 2);
	Publish();
	EXPECT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, Observed)[2], 2);
	const int Reads = Observed.m_Reads;
	ASSERT_GT(Reads, 0);
	EXPECT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, Observed)[2], 2);
	EXPECT_EQ(Observed.m_Reads, Reads);
	m_Teams.Team(7, 3);
	m_Game.m_Scene.RefreshTeams(m_Game.m_Snap, m_Game.m_aClients, m_Teams);
	EXPECT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, Observed)[2], 1);
	EXPECT_GT(Observed.m_Reads, Reads);
}

TEST_F(QmExtensionPlayers, UnpublishedTeamChangesCannotReuseLastView)
{
	Add(3, "Player");
	m_Teams.Team(3, 4);
	Publish();
	ASSERT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, m_Teams)[4], 1);
	m_Game.m_Scene.Invalidate();
	m_Teams.Team(3, 5);
	EXPECT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, m_Teams)[4], 0);
	m_Teams.Team(3, 6);
	EXPECT_EQ(m_Restore.Sizes(m_Game.Scene(), m_Game.m_aClients, m_Teams)[6], 1);
}
