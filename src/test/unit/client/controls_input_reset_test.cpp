#include <game/client/components/controls.h>

#include <gtest/gtest.h>

TEST(ControlsInputReset, ReleasesHeldHookInPreviousAndCurrentInputOnComponentReset)
{
	CNetObj_PlayerInput LastInput = {};
	LastInput.m_Direction = -1;
	LastInput.m_TargetX = 128;
	LastInput.m_Jump = 1;
	LastInput.m_Fire = 5;
	LastInput.m_Hook = 1;
	CNetObj_PlayerInput Input = LastInput;

	CControls::ResetHeldInput(LastInput, Input, CControls::EHookReset::RELEASE_HELD);

	EXPECT_EQ(LastInput.m_Hook, 0);
	EXPECT_EQ(Input.m_Hook, 0);
	EXPECT_EQ(Input.m_Direction, 0);
	EXPECT_EQ(Input.m_Jump, 0);
	EXPECT_EQ(Input.m_Fire, 6);
	EXPECT_EQ(Input.m_TargetX, 128);
}

TEST(ControlsInputReset, PreservesHeldHookDuringTemporaryReset)
{
	CNetObj_PlayerInput LastInput = {};
	LastInput.m_Jump = 1;
	LastInput.m_Fire = 6;
	LastInput.m_Hook = 1;
	CNetObj_PlayerInput Input = {};

	CControls::ResetHeldInput(LastInput, Input, CControls::EHookReset::KEEP_HELD);

	EXPECT_EQ(LastInput.m_Hook, 1);
	EXPECT_EQ(Input.m_Hook, 1);
	EXPECT_EQ(Input.m_Jump, 0);
	EXPECT_EQ(Input.m_Fire, 6);
}

TEST(ControlsInputReset, RebasesPressedCountersOnConnectionReset)
{
	CNetObj_PlayerInput LastInput = {};
	LastInput.m_Fire = 2;
	LastInput.m_NextWeapon = 3;
	LastInput.m_PrevWeapon = 5;
	LastInput.m_TargetX = 128;
	CNetObj_PlayerInput Input = LastInput;

	CControls::ResetHeldInput(LastInput, Input, CControls::EHookReset::RELEASE_HELD, true);

	EXPECT_EQ(LastInput.m_Fire, 0);
	EXPECT_EQ(LastInput.m_NextWeapon, 0);
	EXPECT_EQ(LastInput.m_PrevWeapon, 0);
	EXPECT_EQ(Input.m_Fire, 0);
	EXPECT_EQ(Input.m_NextWeapon, 0);
	EXPECT_EQ(Input.m_PrevWeapon, 0);
	EXPECT_EQ(Input.m_TargetX, 128);
}

TEST(ControlsInputReset, OverlayKeepsOnlyHooksThatWereSentAndRemainHeld)
{
	for(int Sent : {0, 1})
		for(int Held : {0, 1})
		{
			CNetObj_PlayerInput Last{}, Current{};
			Last.m_Hook = Sent;
			Last.m_TargetX = 72;
			Current.m_Hook = Held;
			CControls::ResetHeldInput(Last, Current, CControls::EHookReset::KEEP_IF_STILL_HELD);
			EXPECT_EQ(Current.m_Hook, Sent && Held);
			EXPECT_EQ(Last.m_Hook, Current.m_Hook);
			EXPECT_EQ(Current.m_TargetX, 72);
		}
}

TEST(ControlsInputReset, OverlayCannotRestorePressedWeaponCountersAfterTheRelease)
{
	CNetObj_PlayerInput Last{};
	Last.m_NextWeapon = 63;
	Last.m_PrevWeapon = 5;
	auto Current = Last;
	Current.m_NextWeapon = 0;
	Current.m_PrevWeapon = 6;
	for(int Frame = 0; Frame < 2; ++Frame)
	{
		CControls::ResetHeldInput(Last, Current, CControls::EHookReset::KEEP_IF_STILL_HELD);
		EXPECT_EQ(Last.m_NextWeapon, 0);
		EXPECT_EQ(Current.m_NextWeapon, 0);
		EXPECT_EQ(Last.m_PrevWeapon, 6);
		EXPECT_EQ(Current.m_PrevWeapon, 6);
	}
	EXPECT_EQ(QmInputCounterAfterEvent(Current.m_NextWeapon, 1), 1);
	EXPECT_EQ(QmInputCounterAfterEvent(Current.m_PrevWeapon, 1), 7);
}
