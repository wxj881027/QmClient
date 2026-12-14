#include <game/client/components/hud_frozen_tee_state.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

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
