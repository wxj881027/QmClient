#include <game/collision.h>
#include <game/gamecore.h>
#include <game/teamscore.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <vector>

TEST(CharacterCore, FreshCoreHasNoOwnerOrHookedPlayer)
{
	CCharacterCore Core{};

	EXPECT_EQ(Core.m_Id, -1);
	EXPECT_EQ(Core.HookedPlayer(), -1);
}

TEST(CharacterCore, ReadingHookForPlayerZeroUpdatesBacklink)
{
	CWorldCore World;
	CCollision Collision;
	CCharacterCore Core{};
	CCharacterCore Target{};
	Core.Init(&World, &Collision);
	Target.Init(&World, &Collision);
	Core.m_Id = 1;
	Target.m_Id = 0;
	World.m_apCharacters[1] = &Core;
	World.m_apCharacters[0] = &Target;
	CNetObj_CharacterCore Snapshot{};
	Snapshot.m_HookedPlayer = 0;

	Core.Read(&Snapshot);

	EXPECT_EQ(Core.HookedPlayer(), 0);
	EXPECT_EQ(Target.m_AttachedPlayers.count(1), 1u);

	Core.Reset();

	EXPECT_TRUE(Target.m_AttachedPlayers.empty());
}

TEST(CharacterCore, GrabbedHookTickSaturatesAtIntMax)
{
	CCollision Collision;
	CCharacterCore Core{};
	Core.Init(nullptr, &Collision);
	Core.Reset();
	CNetObj_CharacterCore Snapshot{};
	Snapshot.m_HookState = HOOK_GRABBED;
	Snapshot.m_HookedPlayer = -1;
	Snapshot.m_HookTick = std::numeric_limits<int>::max() - 1;
	Core.Read(&Snapshot);

	Core.Tick(false);
	EXPECT_EQ(Core.m_HookTick, std::numeric_limits<int>::max());

	Core.Tick(false);
	EXPECT_EQ(Core.m_HookTick, std::numeric_limits<int>::max());
	EXPECT_EQ(Core.m_HookState, HOOK_GRABBED);
}

TEST(CharacterCore, MoveKeepsVelocityWithInvalidRamp)
{
	CCollision Collision;
	CCharacterCore Core{};
	Core.Init(nullptr, &Collision);
	Core.Reset();
	Core.m_Tuning.m_VelrampRange = 0.0f;
	Core.m_Vel = vec2(20.0f, 0.0f);

	Core.Move();

	EXPECT_FLOAT_EQ(Core.m_Vel.x, 20.0f);
	EXPECT_NEAR(Core.m_Pos.x, 20.0f, 0.00001f);
}

TEST(CharacterCore, ZeroLengthHookLeavesPlayerVelocitiesUnchanged)
{
	CWorldCore World;
	CCollision Collision;
	CTeamsCore Teams;
	CCharacterCore Core{};
	CCharacterCore Target{};
	Core.Init(&World, &Collision, &Teams);
	Target.Init(&World, &Collision, &Teams);
	Core.Reset();
	Target.Reset();
	Core.m_Id = 0;
	Target.m_Id = 1;
	Teams.Team(0, TEAM_FLOCK);
	Teams.Team(1, TEAM_FLOCK);
	World.m_apCharacters[0] = &Core;
	World.m_apCharacters[1] = &Target;
	Target.m_Pos = vec2(0, 64);
	Core.m_HookState = HOOK_GRABBED;
	Core.m_Tuning.m_HookLength = 0.0f;
	Core.SetHookedPlayer(1);

	Core.TickDeferred();

	EXPECT_EQ(Core.m_Vel, vec2(0, 0));
	EXPECT_EQ(Target.m_Vel, vec2(0, 0));
}

namespace
{
	class CCharacterCrowdTest : public testing::Test
	{
	protected:
		CWorldCore m_World;
		CCollision m_Collision;
		CTeamsCore m_Teams;
		CCharacterCore m_Core{};
		CCharacterCore m_First{};
		CCharacterCore m_Last{};

		void AddPlayer(CCharacterCore &Core, int Id)
		{
			Core.Init(&m_World, &m_Collision, &m_Teams);
			Core.Reset();
			Core.m_Id = Id;
			m_Teams.Team(Id, TEAM_FLOCK);
			m_World.m_apCharacters[Id] = &Core;
		}

		void SetUp() override
		{
			AddPlayer(m_Core, 0);
			AddPlayer(m_First, 1);
			AddPlayer(m_Last, MAX_CLIENTS - 1);
			m_Last.m_Pos = vec2(200, 200);
		}
	};
}

TEST(AttachedPlayers, SnapshotVisitsSparseAndFullWordsInTheSameAscendingOrder)
{
	CClientIdSet Players;
	for(int Id : {MAX_CLIENTS - 1, 64, 63, 0, 1, 63})
		Players.insert(Id);
	std::vector<int> vSeen;
	Players.VisitSnapshot([&](int Id) { vSeen.push_back(Id); });
	EXPECT_EQ(vSeen, (std::vector<int>{0, 1, 63, 64, MAX_CLIENTS - 1}));
	int Next = 0;
	CClientIdSet::All().VisitSnapshot([&](int Id) {
		EXPECT_EQ(Id, Next);
		++Next;
	});
	EXPECT_EQ(Next, MAX_CLIENTS);
}

TEST_F(CCharacterCrowdTest, SparseFlyingHookNotifiesEachCloserContactAndKeepsFirstTie)
{
	CCharacterCore Middle{};
	AddPlayer(Middle, 64);
	m_First.m_Pos = vec2(100, 0);
	Middle.m_Pos = m_Last.m_Pos = vec2(50, 0);
	m_Core.m_HookState = HOOK_FLYING;
	m_Core.m_HookDir = vec2(1, 0);
	m_Core.m_Tuning.m_HookFireSpeed = 128.0f;
	CClientIdSet Players;
	for(int Id : {m_Last.m_Id, Middle.m_Id, m_First.m_Id, m_Core.m_Id})
		Players.insert(Id);
	struct SContacts
	{
		std::vector<int> m_vIds;
		void Record(int Id, bool DisallowReset)
		{
			EXPECT_FALSE(DisallowReset);
			m_vIds.push_back(Id);
		}
	} Contacts;
	m_Core.BindAntiPingInterference<&SContacts::Record>(Contacts);

	m_Core.Tick(false, false, Players);

	EXPECT_EQ(Contacts.m_vIds, (std::vector<int>{1, 64}));
	EXPECT_EQ(m_Core.HookedPlayer(), 64);
	EXPECT_EQ(m_Core.m_HookPos, Middle.m_Pos);
	EXPECT_TRUE(Middle.m_AttachedPlayers.contains(0));
	EXPECT_TRUE(m_First.m_AttachedPlayers.empty());
	EXPECT_TRUE(m_Last.m_AttachedPlayers.empty());
}

TEST_F(CCharacterCrowdTest, FlyingHookKeepsTangentOutsideAndNextFloatInside)
{
	m_Core.m_HookState = HOOK_FLYING;
	m_Core.m_HookDir = vec2(1, 0);
	m_Core.m_Tuning.m_HookFireSpeed = 128.0f;
	m_First.m_Pos = vec2(32, 30);
	m_Last.m_Pos = vec2(64, std::nextafter(30.0f, 0.0f));
	CClientIdSet Players;
	Players.insert(m_First.m_Id);
	Players.insert(m_Last.m_Id);
	m_Core.Tick(false, false, Players);
	EXPECT_EQ(m_Core.HookedPlayer(), m_Last.m_Id);
	EXPECT_TRUE(m_First.m_AttachedPlayers.empty());
}

TEST_F(CCharacterCrowdTest, DeferredSnapshotReadsCurrentPositionsAndSkipsReleasedSlots)
{
	CClientIdSet Players;
	Players.insert(m_First.m_Id);
	Players.insert(m_Last.m_Id);
	m_First.m_Pos = vec2(100, 0);
	m_Core.TickDeferred(Players);
	EXPECT_EQ(m_Core.m_Vel, vec2(0, 0));

	m_First.m_Pos = vec2(20, 0);
	m_World.m_apCharacters[m_First.m_Id] = nullptr;
	m_Last.m_Pos = vec2(0, -20);
	m_Core.TickDeferred(Players);
	EXPECT_EQ(m_Core.m_Vel.x, 0);
	EXPECT_GT(m_Core.m_Vel.y, 0);
}

TEST_F(CCharacterCrowdTest, DeferredPushKeepsStrictRadiusAndInterferenceOrder)
{
	struct SContacts
	{
		std::vector<int> m_vIds;
		void Record(int Id, bool DisallowReset)
		{
			EXPECT_TRUE(DisallowReset);
			m_vIds.push_back(Id);
		}
	} Contacts;
	const auto &vContacts = Contacts.m_vIds;
	m_Core.BindAntiPingInterference<&SContacts::Record>(Contacts);
	m_First.m_Pos = vec2(35, 0);
	m_Last.m_Pos = vec2(0, -35);
	m_Core.TickDeferred();
	EXPECT_TRUE(vContacts.empty());
	EXPECT_EQ(m_Core.m_Vel, vec2(0, 0));

	const float Inside = std::nextafter(35.0f, 0.0f);
	m_First.m_Pos.x = Inside;
	m_Last.m_Pos.y = -Inside;
	m_Core.TickDeferred();
	EXPECT_EQ(vContacts, (std::vector<int>{1, MAX_CLIENTS - 1}));
	EXPECT_LT(m_Core.m_Vel.x, 0.0f);
	EXPECT_GT(m_Core.m_Vel.y, 0.0f);
}

TEST_F(CCharacterCrowdTest, DetachedCoreCanRejoinAWorldWithoutNotifyingItsFormerOwner)
{
	struct SObserver
	{
		int m_Contacts = 0;
		void Count(int, bool) { ++m_Contacts; }
	} Observer;
	m_First.m_Pos = vec2(20, 0);
	m_Core.BindAntiPingInterference<&SObserver::Count>(Observer);
	CCharacterCore Render = m_Core.DetachedCopy();
	EXPECT_EQ(Render.Collision(), nullptr);
	Render.SetCoreWorld(&m_World, &m_Collision, &m_Teams);
	Render.TickDeferred();
	EXPECT_LT(Render.m_Vel.x, 0.0f);
	EXPECT_EQ(Observer.m_Contacts, 0);
	m_Core.TickDeferred();
	EXPECT_EQ(Observer.m_Contacts, 1);
}

TEST(AttachedPlayers, KeepsAscendingCrossWordOrderWhileRemovingCurrentPlayer)
{
	CClientIdSet Players;
	for(int Id : {MAX_CLIENTS - 1, 64, 0, 63, 64})
		Players.insert(Id);
	const auto Original = Players;
	std::vector<int> vSeen;
	for(auto It = Players.begin(); It != Players.end();)
	{
		vSeen.push_back(*It);
		if(*It == 63 || *It == 64)
			It = Players.erase(It);
		else
			++It;
	}
	EXPECT_EQ(vSeen, (std::vector<int>{0, 63, 64, MAX_CLIENTS - 1}));
	EXPECT_TRUE(Original.contains(63));
	EXPECT_TRUE(Original.contains(64));
	EXPECT_FALSE(Players.contains(63));
	EXPECT_FALSE(Players.contains(64));
	EXPECT_TRUE(Players.contains(MAX_CLIENTS - 1));
	Players.clear();
	EXPECT_TRUE(Players.empty());
}

TEST_F(CCharacterCrowdTest, DeferredHookPullsDistantTargetWithCollisionDisabled)
{
	m_First.m_Pos = vec2(20, 0);
	m_Core.m_CollisionDisabled = true;
	m_Core.m_Tuning.m_HookLength = 256.0f;
	m_Last.m_Pos = vec2(0, 128);
	m_Core.m_HookState = HOOK_GRABBED;
	m_Core.SetHookedPlayer(m_Last.m_Id);

	m_Core.TickDeferred();

	EXPECT_EQ(m_Core.m_Vel, vec2(0, 0.375f));
	EXPECT_EQ(m_Last.m_Vel, vec2(0, -2.25f));
	EXPECT_EQ(m_First.m_Vel, vec2(0, 0));
}

TEST_F(CCharacterCrowdTest, DeferredPushRespectsTeamsAndSolo)
{
	m_First.m_Pos = vec2(10, 0);
	m_Last.m_Pos = vec2(0, 10);
	m_Teams.Team(m_First.m_Id, TEAM_FLOCK + 1);
	m_Last.m_Solo = true;

	m_Core.TickDeferred();

	EXPECT_EQ(m_Core.m_Vel, vec2(0, 0));
}

TEST_F(CCharacterCrowdTest, MoveKeepsTangentAndNearestInsideSampleDistinct)
{
	m_First.m_Pos = vec2(3, 28);
	m_Core.m_Vel = vec2(7, 0);
	m_Core.Move();
	EXPECT_EQ(m_Core.m_Pos, vec2(7, 0));

	m_Core.m_Pos = vec2(0, 0);
	m_First.m_Pos.y = std::nextafter(28.0f, 0.0f);
	m_Core.Move();
	EXPECT_FLOAT_EQ(m_Core.m_Pos.x, 2.0f);
}

TEST_F(CCharacterCrowdTest, MoveChecksFinalSampleInEveryDirection)
{
	for(const vec2 Direction : {vec2(1, 0), vec2(-1, 0), vec2(0, 1), vec2(0, -1)})
	{
		SCOPED_TRACE(testing::Message() << Direction.x << ", " << Direction.y);
		const vec2 Start(80000, -80000);
		m_Core.m_Pos = Start;
		m_Core.m_Vel = Direction * 7.0f;
		m_First.m_Pos = Start + Direction * 34.0f;

		m_Core.Move();

		EXPECT_EQ(m_Core.m_Pos, Start + Direction * 6.0f);
	}
}

TEST_F(CCharacterCrowdTest, MoveStopsAtFirstContactAlongFastSweep)
{
	m_First.m_Pos = vec2(0, 58);
	m_Last.m_Pos = vec2(0, 32);
	m_Core.m_Vel = vec2(0, 63);

	m_Core.Move();

	EXPECT_FLOAT_EQ(m_Core.m_Pos.y, 4.0f);
}

TEST_F(CCharacterCrowdTest, MoveUsesFirstSlotWhenEscapingOverlappingPlayers)
{
	m_Core.m_Vel = vec2(7, 0);
	m_First.m_Pos = vec2(-10, 0);
	m_Last.m_Pos = vec2(10, 0);
	m_Core.Move();
	EXPECT_EQ(m_Core.m_Pos, vec2(7, 0));

	m_Core.m_Pos = vec2(0, 0);
	m_First.m_Pos = vec2(10, 0);
	m_Last.m_Pos = vec2(-10, 0);
	m_Core.Move();
	EXPECT_EQ(m_Core.m_Pos, vec2(0, 0));
}

TEST_F(CCharacterCrowdTest, LongMoveUsesTheLastSampleFromThePreviousBlock)
{
	CClientIdSet Players;
	Players.insert(m_First.m_Id);
	Players.insert(m_Last.m_Id);
	for(float Sign : {1.0f, -1.0f})
	{
		m_Core.m_Pos = vec2(0, 0);
		m_Core.m_Vel = vec2(0, Sign * 127);
		m_First.m_Pos = vec2(0, Sign * 118);
		m_Last.m_Pos = vec2(0, Sign * 91);
		m_Core.Move(Players);
		EXPECT_FLOAT_EQ(m_Core.m_Pos.y, Sign * 63);
	}
}

TEST_F(CCharacterCrowdTest, LongSweepKeepsTangencyAndInitialOverlap)
{
	CClientIdSet Players;
	Players.insert(m_Last.m_Id);
	Players.insert(m_First.m_Id);
	m_First.m_Pos = vec2(28, 64);
	m_Last.m_Pos = vec2(std::nextafter(28.0f, 0.0f), 64);
	m_Core.m_Vel = vec2(0, 127);
	m_Core.Move(Players);
	EXPECT_FLOAT_EQ(m_Core.m_Pos.y, 63);

	m_Core.m_Pos = vec2(0, 0);
	m_First.m_Pos = vec2(0, -10);
	m_Last.m_Pos = vec2(0, 10);
	m_Core.Move(Players);
	EXPECT_FLOAT_EQ(m_Core.m_Pos.y, 127);
}
