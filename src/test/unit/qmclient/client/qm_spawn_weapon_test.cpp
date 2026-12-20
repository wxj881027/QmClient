#include <game/client/components/qmclient/spawn_weapon.h>

#include <gtest/gtest.h>

namespace
{
	class QmSpawnWeapon : public ::testing::Test
	{
	protected:
		CQmSpawnWeapon m_Selection;
		CNetObj_PlayerInput m_Input{};
		CNetObj_Character m_Character{};
		CNetObj_DDNetCharacter m_Equipment{};
		int m_Config = WEAPON_HAMMER + 1;

		void SetUp() override
		{
			m_Character.m_Weapon = WEAPON_GUN;
			m_Equipment.m_Flags = CHARACTERFLAG_WEAPON_HAMMER | CHARACTERFLAG_WEAPON_GUN;
		}

		void Snapshot(int Tick, bool Alive = true)
		{
			m_Selection.OnSnapshot(Tick, 50, m_Config, Alive ? &m_Character : nullptr, Alive ? &m_Equipment : nullptr, m_Input);
		}

		int Request(int Tick, bool Gores = false)
		{
			CNetObj_PlayerInput Output = m_Input;
			m_Selection.Apply(Output, m_Config, Tick, Gores);
			return Output.m_WantedWeapon;
		}
	};
}

TEST_F(QmSpawnWeapon, RequestStaysOutOfCopiedInputAndStopsAfterAcknowledgement)
{
	Snapshot(0, false);
	Snapshot(1);
	EXPECT_EQ(Request(1), WEAPON_HAMMER + 1);
	EXPECT_EQ(Request(3), WEAPON_HAMMER + 1);
	EXPECT_EQ(m_Input.m_WantedWeapon, 0);
	m_Character.m_Weapon = WEAPON_HAMMER;
	Snapshot(4);
	EXPECT_EQ(Request(4), 0);
	m_Character.m_Weapon = WEAPON_GUN;
	Snapshot(5);
	EXPECT_EQ(Request(5), 0);
}

TEST_F(QmSpawnWeapon, MissingWeaponAtSpawnNeverSwitchesOnLaterPickup)
{
	m_Config = WEAPON_LASER + 1;
	Snapshot(0);
	m_Equipment.m_Flags |= CHARACTERFLAG_WEAPON_LASER;
	Snapshot(1);
	EXPECT_EQ(Request(1), 0);
}

TEST_F(QmSpawnWeapon, AlreadySelectedWeaponDoesNotOverrideLaterChange)
{
	m_Config = WEAPON_GUN + 1;
	Snapshot(0);
	EXPECT_EQ(Request(0), 0);
	m_Character.m_Weapon = WEAPON_HAMMER;
	Snapshot(1);
	EXPECT_EQ(Request(1), 0);
}

TEST_F(QmSpawnWeapon, SpawnInventoryChoosesOnlyTheRequestedExtraWeapon)
{
	m_Config = WEAPON_GRENADE + 1;
	m_Equipment.m_Flags |= CHARACTERFLAG_WEAPON_SHOTGUN | CHARACTERFLAG_WEAPON_GRENADE;
	Snapshot(0);
	EXPECT_EQ(Request(1), WEAPON_GRENADE + 1);
	m_Equipment.m_Flags &= ~CHARACTERFLAG_WEAPON_GRENADE;
	Snapshot(2);
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, RespawnWaitsForOldCharacterToDisappear)
{
	Snapshot(1);
	m_Selection.OnDeath(2, 50, true);
	Snapshot(3);
	EXPECT_EQ(Request(3), 0);
	Snapshot(4, false);
	Snapshot(6);
	EXPECT_EQ(Request(6), WEAPON_HAMMER + 1);
}

TEST_F(QmSpawnWeapon, DeathMessageAfterRemovalAlsoArmsNextSpawn)
{
	Snapshot(1);
	Snapshot(2, false);
	m_Selection.OnDeath(3, 50, false);
	Snapshot(5);
	EXPECT_EQ(Request(5), WEAPON_HAMMER + 1);
}

TEST_F(QmSpawnWeapon, MissingSnapshotAloneDoesNotRearmSelection)
{
	Snapshot(0);
	Snapshot(1, false);
	Snapshot(2);
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, TakingControlOfAnExistingTeeSkipsSelectionUntilDeath)
{
	m_Selection.Cancel();
	Snapshot(0);
	EXPECT_EQ(Request(1), 0);
	m_Selection.OnDeath(2, 50, true);
	Snapshot(3, false);
	Snapshot(5);
	EXPECT_EQ(Request(5), m_Config);
}

TEST_F(QmSpawnWeapon, ManualSelectionDuringRespawnWinsEvenForSameWeapon)
{
	m_Selection.OnDeath(0, 50, false);
	m_Selection.Cancel();
	m_Input.m_WantedWeapon = m_Config;
	Snapshot(1);
	EXPECT_EQ(Request(1), m_Config);
	m_Input.m_WantedWeapon = 0;
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, CancellationWithNoDirectWeaponPreservesScroll)
{
	Snapshot(1);
	m_Input.m_PrevWeapon = 1;
	m_Selection.Cancel();
	EXPECT_EQ(Request(2), 0);
	EXPECT_EQ(m_Input.m_PrevWeapon, 1);
}

TEST_F(QmSpawnWeapon, FireCancelsWithoutRetryOnRelease)
{
	Snapshot(0);
	m_Input.m_Fire = 1;
	EXPECT_EQ(Request(1), 0);
	m_Input.m_Fire = 2;
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, CompetingRequestIsPreserved)
{
	Snapshot(0);
	m_Input.m_WantedWeapon = WEAPON_SHOTGUN + 1;
	EXPECT_EQ(Request(1), WEAPON_SHOTGUN + 1);
	m_Input.m_WantedWeapon = 0;
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, GoresCanTakeOverWithoutFightingHammerRequest)
{
	Snapshot(1);
	EXPECT_EQ(Request(1, true), 0);
	EXPECT_EQ(Request(2), 0);
}

TEST_F(QmSpawnWeapon, DisablingDoesNotLeaveAutomaticInputBehind)
{
	Snapshot(1);
	EXPECT_EQ(Request(1), m_Config);
	m_Config = 0;
	EXPECT_EQ(Request(2), 0);
	m_Config = WEAPON_HAMMER + 1;
	Snapshot(3);
	EXPECT_EQ(Request(3), 0);
}

TEST_F(QmSpawnWeapon, DisabledOrInvalidConfigPreservesExistingSelection)
{
	m_Input.m_WantedWeapon = WEAPON_LASER + 1;
	for(int Config : {-1, 0, WEAPON_NINJA + 1})
	{
		m_Config = Config;
		m_Selection.OnDeath(0, 50, false);
		Snapshot(1);
		EXPECT_EQ(Request(1), WEAPON_LASER + 1);
	}
}

TEST_F(QmSpawnWeapon, OldDirectSelectionCannotUndoDefaultAfterRespawn)
{
	m_Input.m_WantedWeapon = WEAPON_GUN + 1;
	Snapshot(1);
	EXPECT_EQ(Request(1), WEAPON_HAMMER + 1);
	m_Character.m_Weapon = WEAPON_HAMMER;
	Snapshot(3);
	EXPECT_EQ(Request(3), 0);
}

TEST_F(QmSpawnWeapon, OldServerAllowsOnlyBasicWeapons)
{
	m_Selection.OnSnapshot(1, 50, m_Config, &m_Character, nullptr, m_Input);
	EXPECT_EQ(Request(1), WEAPON_HAMMER + 1);
	m_Selection.OnDeath(2, 50, false);
	m_Config = WEAPON_GRENADE + 1;
	m_Selection.OnSnapshot(3, 50, m_Config, &m_Character, nullptr, m_Input);
	EXPECT_EQ(Request(3), 0);
}

TEST_F(QmSpawnWeapon, ExtendedEquipmentOverridesBasicWeaponAssumption)
{
	m_Equipment.m_Flags = CHARACTERFLAG_WEAPON_GUN;
	Snapshot(0);
	EXPECT_EQ(Request(1), 0);
}

TEST_F(QmSpawnWeapon, NinjaPreventsQueuedSwitchOnExpiration)
{
	m_Equipment.m_Flags |= CHARACTERFLAG_WEAPON_NINJA;
	Snapshot(0);
	m_Equipment.m_Flags &= ~CHARACTERFLAG_WEAPON_NINJA;
	Snapshot(1);
	EXPECT_EQ(Request(1), 0);
}

TEST_F(QmSpawnWeapon, UnacknowledgedRequestExpiresWithinQuarterSecond)
{
	Snapshot(100);
	EXPECT_EQ(Request(102), m_Config);
	EXPECT_EQ(Request(113), 0);
	Snapshot(115);
	EXPECT_EQ(Request(115), 0);
}
