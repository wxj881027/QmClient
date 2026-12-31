#include <engine/shared/packer.h>

#include <generated/protocol.h>

#include <game/client/components/multiview.h>
#include <game/client/components/qmclient/collision_hitbox.h>
#include <game/client/components/qmclient/mobile_spectator_controls.h>
#include <game/client/components/qmclient/spectator_friend_priority.h>
#include <game/client/components/qmclient/spectator_selection.h>
#include <game/client/components/spectator.h>

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <vector>

TEST(SpectatorSelectionInputs, SecureFreeviewIdIsNotAnArrayIndex)
{
	CNetObj_SpectatorInfo Input{};
	Input.m_SpectatorId = SPEC_FREEVIEW;
	CUnpacker Unpacker;
	Unpacker.Reset(&Input, sizeof(Input));
	CNetObjHandler Handler;
	const auto *pSecured = static_cast<const CNetObj_SpectatorInfo *>(Handler.SecureUnpackObj(NETOBJTYPE_SPECTATORINFO, &Unpacker));
	ASSERT_NE(pSecured, nullptr);
	ASSERT_EQ(pSecured->m_SpectatorId, SPEC_FREEVIEW);
	const bool aSelected[] = {true, true};
	EXPECT_TRUE(QmSpectatorSelection::NeedsRetarget(aSelected, pSecured->m_SpectatorId));
}

TEST(SpectatorSelectionInputs, SecureExtremeCharacterPositionsCanBeComparedWithoutIntDistance)
{
	CNetObj_Character Input{};
	Input.m_X = std::numeric_limits<int>::max();
	Input.m_Y = std::numeric_limits<int>::max();
	CUnpacker Unpacker;
	Unpacker.Reset(&Input, sizeof(Input));
	CNetObjHandler Handler;
	const auto *pSecured = static_cast<const CNetObj_Character *>(Handler.SecureUnpackObj(NETOBJTYPE_CHARACTER, &Unpacker));
	ASSERT_NE(pSecured, nullptr);
	QmSpectatorSelection::CClosest Closest(vec2(0.0f, 0.0f));
	Closest.Consider(1, vec2(pSecured->m_X, pSecured->m_Y));
	Closest.Consider(2, vec2(2000000000.0f, 2000000000.0f));
	EXPECT_EQ(Closest.SelectedId(), 2);
}

namespace
{
	class CSpectatorScene : public ::testing::Test
	{
	protected:
		struct SCharacter
		{
			bool m_Active = false;
			CNetObj_Character m_Cur{};
			bool m_HasExtendedData = false;
			bool m_HasExtendedDisplayInfo = false;
			CNetObj_DDNetCharacter m_ExtendedData{};
		};
		struct SSnap
		{
			int m_LocalClientId = -1;
			struct
			{
				bool m_Active = true;
				int m_SpectatorId = SPEC_FREEVIEW;
			} m_SpecInfo;
			SCharacter m_aCharacters[MAX_CLIENTS]{};
			const CNetObj_PlayerInfo *m_apPlayerInfos[MAX_CLIENTS]{};
			const CNetObj_PlayerInfo *m_apPrevPlayerInfos[MAX_CLIENTS]{};
			const CNetObj_PlayerInfo *m_apInfoByDDTeamName[MAX_CLIENTS]{};
		} m_Snap;
		struct SPlayer
		{
			bool m_Active = false;
			bool m_Solo = false;
			bool m_Spec = false;
			int m_FreezeEnd = 0;
			bool m_Friend = false;
			int m_Team = TEAM_RED;
			bool m_DeepFrozen = false;
			bool m_Super = false;
		};
		struct SClients
		{
			std::array<SPlayer, MAX_CLIENTS> m_aPlayers{};
			mutable int m_Reads = 0;
			SPlayer &operator[](int Id) { return m_aPlayers[Id]; }
			const SPlayer &operator[](int Id) const
			{
				++m_Reads;
				return m_aPlayers[Id];
			}
		} m_Clients;
		CNetObj_PlayerInfo m_aInfo[MAX_CLIENTS]{};
		CClientScene m_Scene;
		CTeamsCore m_Teams;
		QmSpectatorSelection::CMultiViewTargets m_Targets;
		qm_spectator_friends::CServerRows m_Rows;
		std::vector<int> m_vRetargets;

		void SetUp() override
		{
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				m_Teams.Team(Id, 0);
		}
		void Player(int Index, int Id, int Team = TEAM_RED)
		{
			m_aInfo[Id].m_ClientId = Id;
			m_aInfo[Id].m_Team = Team;
			m_Clients[Id].m_Team = Team;
			m_Snap.m_apPlayerInfos[Id] = &m_aInfo[Id];
			m_Snap.m_apInfoByDDTeamName[Index] = &m_aInfo[Id];
		}
		QmSpectatorSelection::CMultiViewTargets::SFrame Update(float Now, int Team = 0, int Dummy = 0)
		{
			return m_Targets.Update(m_Scene, m_Snap, m_Clients, m_Teams, Team, Dummy, vec2(0, 0), Now,
				[this](int Id) { m_vRetargets.push_back(Id); });
		}
		void Rows(uint64_t Visibility = 0, bool Enabled = true, int Dummy = 0)
		{
			m_Rows.Update(m_Scene, Visibility, Dummy, Enabled, m_Snap.m_apInfoByDDTeamName, m_Teams, m_Clients);
		}
	};
}

TEST_F(CSpectatorScene, PredictionFilterKeepsAbsentHookTargetsAndChecksOwnersOutsideTheView)
{
	m_Snap.m_LocalClientId = 0;
	m_Snap.m_SpecInfo.m_Active = false;
	m_Snap.m_aCharacters[0].m_Active = true;
	m_Snap.m_aCharacters[64].m_Active = true;
	CClientIdSet Registered, Missing;
	for(int Id : {0, 63, 64})
		Registered.insert(Id);
	Missing.insert(63);

	// 未发布关系时无法断言任何一名角色一定保留。
	const auto Before = m_Scene.PredictionFilter(Registered, false);
	EXPECT_EQ(Before.m_CheckCharacters, Registered);
	EXPECT_TRUE(Before.m_CheckProjectiles);
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto Team = m_Scene.PredictionFilter(Registered, false);
	EXPECT_EQ(Team.m_CheckCharacters, Missing);
	EXPECT_FALSE(Team.m_CheckProjectiles);

	// 视野内均为队友，仍有可能存在视野外异队玩家发射的弹体。
	m_Teams.Team(MAX_CLIENTS - 1, 2);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	const auto Owner = m_Scene.PredictionFilter(Registered, false);
	EXPECT_EQ(Owner.m_CheckCharacters, Missing);
	EXPECT_TRUE(Owner.m_CheckProjectiles);
	m_Teams.Team(MAX_CLIENTS - 1, 0);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_FALSE(m_Scene.PredictionFilter(Registered, false).m_CheckProjectiles);

	const auto Practice = m_Scene.PredictionFilter(Registered, true);
	EXPECT_EQ(Practice.m_CheckCharacters, Registered);
	EXPECT_TRUE(Practice.m_CheckProjectiles);
	m_Scene.Invalidate();
	EXPECT_EQ(m_Scene.PredictionFilter(Registered, false).m_CheckCharacters, Registered);
}

TEST_F(CSpectatorScene, PredictionFilterFollowsLocalDummyAndSpectatorTeamChanges)
{
	m_Snap.m_LocalClientId = 1;
	m_Snap.m_SpecInfo.m_Active = false;
	m_Teams.Team(1, 3);
	m_Teams.Team(64, 7);
	CClientIdSet Registered;
	for(int Id : {1, 64})
	{
		m_Snap.m_aCharacters[Id].m_Active = true;
		Registered.insert(Id);
	}
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto Main = m_Scene.PredictionFilter(Registered, false);
	EXPECT_FALSE(Main.m_CheckCharacters.contains(1));
	EXPECT_TRUE(Main.m_CheckCharacters.contains(64));
	m_Snap.m_LocalClientId = 64;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto Dummy = m_Scene.PredictionFilter(Registered, false);
	EXPECT_TRUE(Dummy.m_CheckCharacters.contains(1));
	EXPECT_FALSE(Dummy.m_CheckCharacters.contains(64));

	m_Snap.m_SpecInfo.m_Active = true;
	m_Snap.m_SpecInfo.m_SpectatorId = 1;
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(m_Scene.PredictionFilter(Registered, false).m_CheckCharacters, Main.m_CheckCharacters);
	m_Teams.Team(64, 3);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_TRUE(m_Scene.PredictionFilter(Registered, false).m_CheckCharacters.empty());
	m_Clients[1].m_Solo = true;
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(m_Scene.PredictionFilter(Registered, false).m_CheckCharacters, Main.m_CheckCharacters);

	m_Snap.m_SpecInfo.m_SpectatorId = SPEC_FREEVIEW;
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	const auto Free = m_Scene.PredictionFilter(Registered, false);
	EXPECT_TRUE(Free.m_CheckCharacters.empty());
	EXPECT_FALSE(Free.m_CheckProjectiles);
	EXPECT_TRUE(m_Scene.PredictionFilter({}, false).m_CheckCharacters.empty());
}

TEST_F(CSpectatorScene, PlayerSidesReuseOneSelectionAndKeepSpectatingSeparateFromMissingInfo)
{
	for(const int Id : {3, 4, 5, 63, 64})
	{
		m_Clients[Id].m_Active = true;
		m_Snap.m_aCharacters[Id].m_Active = true;
	}
	Player(0, 3);
	Player(1, 4);
	Player(2, 5, TEAM_SPECTATORS);
	Player(3, 64, TEAM_BLUE);
	Player(4, 8);
	m_Clients[3].m_DeepFrozen = true;
	m_Clients[4].m_Spec = true;
	m_Clients[64].m_FreezeEnd = 42;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);

	m_Clients.m_Reads = 0;
	const auto &Playing = m_Scene.PlayingCharacters(m_Clients);
	const int Reads = m_Clients.m_Reads;
	EXPECT_TRUE(Playing.contains(4));
	EXPECT_TRUE(Playing.contains(63));
	EXPECT_FALSE(Playing.contains(5));
	const auto Red = m_Scene.TeamCharacters(TEAM_RED, m_Clients);
	EXPECT_TRUE(Red.m_Members.contains(3));
	EXPECT_TRUE(Red.m_Frozen.contains(3));
	EXPECT_FALSE(Red.m_Members.contains(4));
	EXPECT_FALSE(Red.m_Members.contains(8));
	EXPECT_FALSE(Red.m_Members.contains(63));
	EXPECT_TRUE(m_Scene.TeamCharacters(TEAM_SPECTATORS, m_Clients).m_Members.contains(5));
	m_Scene.BeginFrame();
	EXPECT_TRUE(m_Scene.TeamCharacters(TEAM_BLUE, m_Clients).m_Frozen.contains(64));
	EXPECT_EQ(m_Clients.m_Reads, Reads);

	const auto Revision = m_Scene.TeamRevision();
	m_Clients[64].m_Team = TEAM_SPECTATORS;
	m_Scene.InvalidatePlayerSides();
	EXPECT_NE(m_Scene.TeamRevision(), Revision);
	EXPECT_TRUE(m_Scene.TeamCharacters(TEAM_BLUE, m_Clients).m_Members.empty());
	EXPECT_FALSE(m_Scene.PlayingCharacters(m_Clients).contains(64));
	m_Scene.Invalidate();
	EXPECT_TRUE(m_Scene.TeamCharacters(TEAM_RED, m_Clients).m_Members.empty());
	EXPECT_TRUE(m_Scene.PlayingCharacters(m_Clients).empty());
}

TEST_F(CSpectatorScene, VisibleCentersRespectExactViewEdgesAndCurrentPositionsAcrossSwitches)
{
	for(const int Id : {0, 5, 64})
		m_Snap.m_aCharacters[Id].m_Active = true;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto FirstView = [&] { return m_Scene.OnScreenCharacters(vec2(-10, -20), vec2(20, 40)); };
	m_Scene.PublishPosition(0, vec2(-10, -20), false);
	m_Scene.PublishPosition(5, vec2(20, 40), false);
	m_Scene.PublishPosition(64, vec2(20.01f, 40), false);
	const auto Visible = FirstView();
	EXPECT_TRUE(Visible.contains(0));
	EXPECT_TRUE(Visible.contains(5));
	EXPECT_FALSE(Visible.contains(64));
	const auto Other = m_Scene.OnScreenCharacters(vec2(20, 40), vec2(50, 50));
	EXPECT_FALSE(Other.contains(0));
	EXPECT_TRUE(Other.contains(5));
	EXPECT_TRUE(Other.contains(64));
	EXPECT_EQ(FirstView(), Visible);

	m_Scene.BeginFrame();
	m_Scene.PublishPosition(5, vec2(20, 40.01f), false);
	EXPECT_FALSE(FirstView().contains(5));
	m_Scene.PublishPosition(64, vec2(10, 0), false);
	EXPECT_TRUE(FirstView().contains(64));
	m_Scene.Invalidate();
	EXPECT_TRUE(FirstView().empty());
	m_Snap.m_aCharacters[0].m_Active = false;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	EXPECT_TRUE(FirstView().contains(64));
	EXPECT_FALSE(FirstView().contains(0));
}

TEST_F(CSpectatorScene, ShotTargetsFollowOwnerHitRulesAndTeamMessagesWithoutCachingPositions)
{
	for(const int Id : {2, 4, 6, 8, 64})
	{
		m_Clients[Id].m_Active = true;
		m_Snap.m_aCharacters[Id].m_Active = true;
	}
	m_Clients[6].m_Solo = true;
	m_Clients[8].m_Super = true;
	m_Teams.Team(4, 1);
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto Targets = [&](int Owner, bool Others) {
		const auto &Ids = m_Scene.WeaponTargets(Owner, m_Clients, m_Teams, Others);
		return std::vector<int>(Ids.begin(), Ids.end());
	};

	EXPECT_EQ(Targets(2, true), (std::vector<int>{2, 8, 64}));
	m_Clients.m_Reads = 0;
	m_Scene.BeginFrame();
	m_Scene.PublishPosition(2, vec2(50, 10), false);
	EXPECT_EQ(Targets(2, true), (std::vector<int>{2, 8, 64}));
	EXPECT_EQ(m_Clients.m_Reads, 0);
	EXPECT_EQ(Targets(2, false), (std::vector<int>{2}));
	EXPECT_EQ(Targets(4, true), (std::vector<int>{4, 8}));
	EXPECT_EQ(Targets(6, true), (std::vector<int>{8}));
	EXPECT_TRUE(Targets(6, false).empty());
	EXPECT_EQ(Targets(8, true), (std::vector<int>{2, 4, 6, 8, 64}));
	EXPECT_EQ(Targets(2, true), (std::vector<int>{2, 8, 64}));
	m_Teams.Team(64, 1);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(Targets(2, true), (std::vector<int>{2, 8}));
	m_Clients[8].m_Team = TEAM_SPECTATORS;
	m_Scene.InvalidatePlayerSides();
	EXPECT_EQ(Targets(2, true), (std::vector<int>{2}));
	m_Scene.Invalidate();
	EXPECT_TRUE(Targets(2, true).empty());
}

TEST_F(CSpectatorScene, SpatialTargetsKeepEqualDistanceOrderAndDropIneligiblePlayers)
{
	for(int Id = 0; Id < 32; ++Id)
	{
		m_Clients[Id].m_Active = true;
		m_Snap.m_aCharacters[Id].m_Active = true;
	}
	m_Clients[2].m_Solo = true;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	const auto &Targets = m_Scene.WeaponTargets(0, m_Clients, m_Teams, true);
	const auto InRange = [&] {
		std::vector<int> vIds;
		m_Scene.VisitNearbyTargets(Targets, vec2(-10, 0), vec2(10, 0), 28.f, [&](int Id) {
			if(length(m_Scene.Position(Id)) <= 28.f)
				vIds.push_back(Id);
		});
		return vIds;
	};
	for(int Id = 0; Id < 32; ++Id)
		m_Scene.PublishPosition(Id, Id >= 1 && Id <= 3 ? vec2(0, 10) : vec2(1024, 512), false);
	EXPECT_EQ(InRange(), (std::vector<int>{1, 3}));
	m_Scene.PublishPosition(31, vec2(0, -10), false);
	EXPECT_EQ(InRange(), (std::vector<int>{1, 3, 31}));
	m_Scene.BeginFrame();
	m_Scene.PublishPosition(1, vec2(900, 700), false);
	EXPECT_EQ(InRange(), (std::vector<int>{3, 31}));
}

TEST_F(CSpectatorScene, HitboxScopesOnlyReadLocalPlayersAndRetainOffscreenHooksForTheFullView)
{
	for(const int Id : {1, 3, 5, 7})
	{
		m_Clients[Id].m_Active = true;
		m_Snap.m_aCharacters[Id].m_Active = true;
		m_Scene.PublishPosition(Id, vec2(10, 10), false);
	}
	m_Clients[1].m_Team = TEAM_SPECTATORS;
	SQmCollisionHitboxVisibility Visibility{};
	Visibility.m_TeeCircle = true;
	const CScreenRect Screen(0.f, 0.f, 50.f, 50.f);
	std::vector<int> vIds;
	const auto Collect = [&](int Scope, int Owner, int Other) {
		CQmHitboxView View(Screen, Visibility, 1.f, Scope, Owner, Other);
		vIds.clear();
		View.CollectPlayers(m_Scene, m_Snap, m_Clients, [&](int Id) {
			vIds.push_back(Id);
			return 1.f;
		});
		return View;
	};
	Collect(2, 7, 3);
	EXPECT_EQ(vIds, (std::vector<int>{3, 5, 7}));
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	Collect(0, 7, 3);
	EXPECT_EQ(vIds, (std::vector<int>{7}));
	Collect(0, 3, 7);
	EXPECT_EQ(vIds, (std::vector<int>{3}));
	Collect(1, 7, 3);
	EXPECT_EQ(vIds, (std::vector<int>{3, 7}));
	Collect(1, 7, 7);
	EXPECT_EQ(vIds, (std::vector<int>{7}));
	Collect(1, -1, 3);
	EXPECT_EQ(vIds, (std::vector<int>{3}));
	m_Scene.PublishPosition(5, vec2(500, 10), false);
	Collect(2, 7, 3);
	EXPECT_EQ(vIds, (std::vector<int>{3, 7}));
	Visibility.m_HammerAndHook = true;
	CCharacterCore Core{};
	m_Scene.PrepareCharacter(5, CClientScene::ESource::SNAPSHOT, false, CClientScene::SCharacter{}, Core, Core,
		[](auto &Frame) { Frame.m_Cur.m_HookState = HOOK_FLYING; });
	m_Clients.m_Reads = 0;
	const auto Full = Collect(2, 7, 3);
	EXPECT_EQ(m_Clients.m_Reads, 0);
	EXPECT_EQ(vIds, (std::vector<int>{3, 5, 7}));
	EXPECT_TRUE(Full.m_Hooks.contains(5));
	EXPECT_FALSE(Full.m_Tees.contains(5));
	EXPECT_FALSE(Full.m_Hammers.contains(5));
}

TEST_F(CSpectatorScene, UsesCurrentScenePositionsAndSpecFallbackWithoutActivePlayerInfo)
{
	m_Snap.m_aCharacters[7].m_Active = true;
	m_Snap.m_aCharacters[7].m_Cur.m_VelX = 3 * 256;
	m_Snap.m_aCharacters[7].m_Cur.m_VelY = 4 * 256;
	m_Clients[7].m_Spec = true;
	m_Scene.SetSpectator(7, vec2(999, 999), false);
	m_Clients[0].m_Spec = true;
	m_Scene.SetSpectator(0, vec2(-10, 8), false);
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(7, vec2(4, 20), false);
	ASSERT_TRUE(m_Scene.Active().Empty());
	ASSERT_TRUE(m_Scene.SpectatorCharacters().Empty());
	m_Clients.m_Reads = 0;
	const auto First = Update(1.0f);
	const int InitialReads = m_Clients.m_Reads;
	EXPECT_EQ(First.m_Count, 2);
	EXPECT_EQ(First.m_Min, vec2(-10, 8));
	EXPECT_EQ(First.m_Max, vec2(4, 20));
	EXPECT_FLOAT_EQ(First.m_SumVel, 7.8125f);

	m_Scene.BeginFrame();
	m_Scene.PublishPosition(7, vec2(-30, 3), false);
	m_Scene.SetSpectator(0, vec2(12, 7), false);
	m_Clients.m_Reads = 0;
	const auto Next = Update(1.1f);
	EXPECT_LT(m_Clients.m_Reads, InitialReads);
	EXPECT_EQ(Next.m_Count, 2);
	EXPECT_EQ(Next.m_Min, vec2(-30, 3));
	EXPECT_EQ(Next.m_Max, vec2(12, 7));
	EXPECT_FLOAT_EQ(Next.m_SumVel, First.m_SumVel);
}

TEST_F(CSpectatorScene, ExplicitInactiveIdDoesNotFallBackToTeamUntilDeselected)
{
	constexpr int Last = MAX_CLIENTS - 1;
	m_Snap.m_aCharacters[4].m_Active = true;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Targets.Set(SPEC_FREEVIEW, true);
	m_Targets.Set(MAX_CLIENTS, true);
	EXPECT_FALSE(m_Targets.Any());
	m_Targets.Set(Last, true);
	EXPECT_EQ(Update(1).m_Count, 0);
	EXPECT_TRUE(m_Targets.Single());
	EXPECT_EQ(m_Targets.First(), Last);
	m_Targets.Set(4, true);
	EXPECT_FALSE(m_Targets.Single());
	EXPECT_EQ(m_Targets.First(), 4);
	EXPECT_EQ(Update(1).m_Count, 1);
	m_Targets.ClearViews();
	EXPECT_EQ(m_Targets.First(), SPEC_FREEVIEW);
	EXPECT_EQ(Update(1).m_Count, 1);
}

TEST_F(CSpectatorScene, HiddenClientsRetargetInOrderAndRecoverEvenWhenDeselected)
{
	m_Snap.m_SpecInfo.m_SpectatorId = 3;
	for(int Id : {6, 3})
	{
		m_Targets.Set(Id, true);
		m_Snap.m_aCharacters[Id].m_Active = true;
		m_Clients[Id].m_FreezeEnd = 100;
	}
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(3, vec2(1200, 0), false);
	m_Scene.PublishPosition(6, vec2(1400, 0), false);
	EXPECT_EQ(Update(1).m_Count, 2);
	EXPECT_EQ(Update(4).m_Count, 2);
	EXPECT_EQ(m_vRetargets, (std::vector<int>{6}));
	EXPECT_EQ(Update(5).m_Count, 0);
	EXPECT_EQ(m_Targets.First(), SPEC_FREEVIEW);

	m_Targets.Set(6, false);
	m_Clients[6].m_FreezeEnd = 0;
	EXPECT_EQ(Update(7).m_Count, 0);
	m_Clients[6].m_FreezeEnd = 200;
	m_Targets.Set(6, true);
	EXPECT_EQ(Update(7.1f).m_Count, 1);
	EXPECT_EQ(m_Targets.First(), 6);
	m_Targets.Reset(3);
	m_Targets.Set(3, true);
	EXPECT_EQ(m_Targets.First(), 3);
	m_Targets.Reset();
	EXPECT_FALSE(m_Targets.Any());
	EXPECT_EQ(Update(8).m_Count, 2);
}

TEST_F(CSpectatorScene, SynchronousDemoSeekWhileRetargetingContinuesAfterCurrentId)
{
	m_Snap.m_SpecInfo.m_SpectatorId = 3;
	m_Snap.m_aCharacters[3].m_Active = true;
	m_Snap.m_aCharacters[6].m_Active = true;
	m_Clients[3].m_FreezeEnd = 100;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(3, vec2(1200, 0), false);
	m_Scene.PublishPosition(6, vec2(-10, 0), false);
	for(int Id : {3, 6, 8})
		m_Targets.Set(Id, true);
	ASSERT_EQ(Update(1).m_Count, 2);
	const auto Frame = m_Targets.Update(m_Scene, m_Snap, m_Clients, m_Teams, 0, 0, vec2(0, 0), 4, [&](int Target) {
		m_vRetargets.push_back(Target);
		m_Snap.m_aCharacters[3].m_Cur.m_VelX = 256;
		m_Snap.m_aCharacters[6].m_Active = false;
		m_Snap.m_aCharacters[8].m_Active = true;
		m_Snap.m_aCharacters[8].m_Cur.m_VelX = 512;
		m_Scene.Publish(m_Snap, m_Clients, m_Teams);
		m_Scene.PublishPosition(3, vec2(13, 0), false);
		m_Scene.PublishPosition(8, vec2(4, 0), false);
	});
	EXPECT_EQ(m_vRetargets, (std::vector<int>{6}));
	EXPECT_EQ(Frame.m_Count, 2);
	EXPECT_EQ(Frame.m_Min, vec2(4, 0));
	EXPECT_EQ(Frame.m_Max, vec2(1200, 0));
	EXPECT_FLOAT_EQ(Frame.m_SumVel, 4.6875f);
}

TEST_F(CSpectatorScene, TeamMessageDummySwitchAndSameTickSnapshotRefreshCandidates)
{
	m_Snap.m_aCharacters[4].m_Active = true;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(Update(1).m_Count, 1);
	m_Teams.Team(4, 2);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(Update(1).m_Count, 0);
	EXPECT_EQ(Update(1, 2).m_Count, 1);
	m_Teams.Team(4, 0);
	EXPECT_EQ(Update(1, 2, 1).m_Count, 0);
	m_Teams.Team(4, 2);
	m_Snap.m_aCharacters[4].m_Cur.m_VelX = 256;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	EXPECT_FLOAT_EQ(Update(1, 2, 1).m_SumVel, 1.5625f);
	m_Scene.Invalidate();
	EXPECT_EQ(Update(1, 2, 1).m_Count, 1);
	m_Snap.m_aCharacters[4].m_Active = false;
	EXPECT_EQ(Update(1, 2, 1).m_Count, 0);
}

TEST_F(CSpectatorScene, RowsKeepTeamNameOrderAndReactToFriendAndTeamChangesBetweenSnapshots)
{
	Player(0, 9);
	Player(1, 5, TEAM_SPECTATORS);
	Player(3, 7);
	Player(4, 2);
	m_Clients[7].m_Friend = true;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	Rows();
	ASSERT_EQ(m_Rows.Count(), 3);
	EXPECT_EQ(m_Rows.FriendCount(), 1);
	EXPECT_EQ(m_Rows[0].m_Id, 7);
	EXPECT_EQ(m_Rows[1].m_Id, 9);
	EXPECT_EQ(m_Rows[2].m_Id, 2);
	m_Clients.m_Reads = 0;
	m_Scene.BeginFrame();
	Rows();
	EXPECT_EQ(m_Clients.m_Reads, 0);

	m_Clients[2].m_Friend = true;
	Rows(1);
	EXPECT_EQ(m_Rows.FriendCount(), 2);
	EXPECT_EQ(m_Rows[1].m_Id, 2);
	Rows(1, false);
	EXPECT_EQ(m_Rows.FriendCount(), 0);
	EXPECT_EQ(m_Rows[0].m_Id, 9);
	EXPECT_TRUE(m_Rows[2].m_Friend);
	m_Teams.Team(9, 17);
	m_Scene.RefreshTeams(m_Snap, m_Clients, m_Teams);
	Rows(1, false);
	EXPECT_EQ(m_Rows[0].m_DDTeam, 17);
	m_Clients[9].m_Friend = true;
	Rows(1, false, 1);
	EXPECT_TRUE(m_Rows[0].m_Friend);
	m_Snap.m_apInfoByDDTeamName[0] = nullptr;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	Rows(1, false, 1);
	ASSERT_EQ(m_Rows.Count(), 2);
	EXPECT_EQ(m_Rows[0].m_Id, 7);

	m_Scene.Invalidate();
	m_Snap.m_apInfoByDDTeamName[3] = nullptr;
	Rows(1, false, 1);
	EXPECT_EQ(m_Rows.Count(), 1);
	m_Snap.m_apInfoByDDTeamName[4] = nullptr;
	Rows(1, false, 1);
	EXPECT_EQ(m_Rows.Count(), 0);
}

TEST_F(CSpectatorScene, MixedTeamsDiscardProvisionalMainTargetAndKeepTheOriginalViewCount)
{
	for(int Id : {1, 3, 5})
	{
		Player(Id, Id);
		m_Snap.m_aCharacters[Id].m_Active = true;
	}
	m_Teams.Team(1, 4);
	m_Teams.Team(3, 2);
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(1, vec2(0, 0), false);
	m_Scene.PublishPosition(3, vec2(1, 0), false);
	m_Scene.PublishPosition(5, vec2(20, 0), false);
	const auto Select = [&] {
		return QmSpectatorSelection::SelectInitialView(m_Targets, m_Scene, m_Snap, m_Clients, m_Teams, 0, vec2(0, 0), vec2(100, 100));
	};
	const auto Mixed = Select();
	EXPECT_EQ(Mixed.m_Team, 0);
	EXPECT_EQ(Mixed.m_Target, 5);
	EXPECT_FALSE(m_Targets.Contains(1));
	EXPECT_TRUE(m_Targets.Contains(3));
	EXPECT_TRUE(m_Targets.Contains(5));

	// 初始化按入画人数判断单人保护，混队清空后只留下一人仍按两人处理。
	m_Snap.m_aCharacters[3].m_Cur.m_X = 100;
	const auto Pair = Select();
	EXPECT_FALSE(Pair.m_OnlyOnePlayer);
	EXPECT_EQ(Pair.m_Target, 5);
	EXPECT_FALSE(m_Targets.Contains(3));
	m_Snap.m_aCharacters[5].m_Cur.m_Y = -100;
	const auto Only = Select();
	EXPECT_TRUE(Only.m_OnlyOnePlayer);
	EXPECT_EQ(Only.m_Team, 4);
	EXPECT_EQ(Only.m_Target, 1);
	EXPECT_FALSE(m_Targets.Contains(5));
	m_Snap.m_aCharacters[1].m_Cur.m_Y = 100;
	const auto Empty = Select();
	EXPECT_FALSE(m_Targets.Any());
	EXPECT_EQ(Empty.m_Team, 0);
	EXPECT_EQ(Empty.m_Target, SPEC_FREEVIEW);
	EXPECT_FALSE(Empty.m_OnlyOnePlayer);
}

TEST_F(CSpectatorScene, ExplicitTeamKeepsUnspawnedMembersAndUsesSpecPositionWithoutDisplayFlag)
{
	for(int Id : {3, 7, 8})
		m_Teams.Team(Id, 2);
	Player(0, 7, TEAM_SPECTATORS);
	Player(1, 8);
	m_Snap.m_aCharacters[7].m_Active = true;
	m_Clients[8].m_Spec = true;
	m_Scene.SetSpectator(8, vec2(850, 100), false);
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(7, vec2(0, 0), false);
	ASSERT_TRUE(m_Scene.SpectatorCharacters().Empty());
	const auto View = QmSpectatorSelection::SelectInitialView(m_Targets, m_Scene, m_Snap, m_Clients, m_Teams, 2, vec2(0, 0), vec2(10, 10));
	EXPECT_EQ(View.m_Team, 2);
	EXPECT_EQ(View.m_Target, 8);
	EXPECT_TRUE(m_Targets.Contains(3));
	EXPECT_TRUE(m_Targets.Contains(7));
	EXPECT_TRUE(m_Targets.Contains(8));
	EXPECT_FALSE(m_Targets.Contains(0));
}

TEST_F(CSpectatorScene, InitialDistanceUsesSnapshotOriginAndRenderPositionsWithStableTies)
{
	m_Snap.m_SpecInfo.m_SpectatorId = 9;
	m_Snap.m_aCharacters[9].m_Active = true;
	m_Snap.m_aCharacters[9].m_Cur.m_X = 100;
	for(int Id : {7, 4, 2})
	{
		Player(7 - Id, Id);
		m_Snap.m_aCharacters[Id].m_Active = true;
	}
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(9, vec2(0, 0), false);
	m_Scene.PublishPosition(7, vec2(5, 0), false);
	m_Scene.PublishPosition(4, vec2(99, 0), false);
	m_Scene.PublishPosition(2, vec2(101, 0), false);
	const auto Select = [&] {
		return QmSpectatorSelection::SelectInitialView(m_Targets, m_Scene, m_Snap, m_Clients, m_Teams, 0, vec2(0, 0), vec2(50, 50));
	};
	EXPECT_EQ(Select().m_Target, 2);
	EXPECT_FALSE(m_Targets.Contains(9));
	m_Snap.m_SpecInfo.m_SpectatorId = SPEC_FREEVIEW;
	EXPECT_EQ(Select().m_Target, 7);
	m_Snap.m_SpecInfo.m_SpectatorId = MAX_CLIENTS;
	EXPECT_EQ(Select().m_Target, 7);
}

TEST_F(CSpectatorScene, MobileNearestTracksRenderFramesAndSnapshotChanges)
{
	Player(0, 7);
	Player(1, 3);
	m_Clients[7].m_Active = true;
	m_Clients[3].m_Active = true;
	const auto Nearest = [&] {
		return qm_mobile_spectator::QmNearestTeeClientId(m_Scene, m_Snap.m_apPlayerInfos, m_Clients, vec2(0, 0), [](int) { return false; });
	};
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	m_Scene.PublishPosition(3, vec2(20, 0), false);
	m_Scene.PublishPosition(7, vec2(10, 0), false);
	EXPECT_EQ(Nearest(), 7);
	m_Scene.BeginFrame();
	m_Scene.PublishPosition(3, vec2(-10, 0), false);
	m_Scene.PublishPosition(7, vec2(10, 0), false);
	EXPECT_EQ(Nearest(), 3);
	m_Snap.m_apPlayerInfos[3] = nullptr;
	m_Scene.Publish(m_Snap, m_Clients, m_Teams);
	EXPECT_EQ(Nearest(), 7);
}

TEST_F(CSpectatorScene, PlayerSteppingWrapsInServerOrderAcrossEmptySlotsAndSpectators)
{
	using QmSpectatorSelection::NextPlayer;
	const auto &Order = m_Snap.m_apInfoByDDTeamName;
	Player(0, 8, TEAM_SPECTATORS);
	EXPECT_EQ(NextPlayer(Order, SPEC_FREEVIEW, false), SPEC_FREEVIEW);
	Player(1, 5);
	EXPECT_EQ(NextPlayer(Order, 5, true), 5);
	Player(4, 3, TEAM_SPECTATORS);
	Player(MAX_CLIENTS - 1, 2);
	EXPECT_EQ(NextPlayer(Order, 3, true), 5);
	EXPECT_EQ(NextPlayer(Order, 3, false), 2);
	EXPECT_EQ(NextPlayer(Order, 2, false), 5);
	EXPECT_EQ(NextPlayer(Order, 5, true), 2);
	EXPECT_EQ(NextPlayer(Order, SPEC_FREEVIEW, false), 5);
	EXPECT_EQ(NextPlayer(Order, SPEC_FREEVIEW, true), 2);
	EXPECT_EQ(NextPlayer(Order, 4, false), 5);
	EXPECT_EQ(NextPlayer(Order, 4, true), 2);
}
