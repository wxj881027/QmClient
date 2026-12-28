#include <game/client/components/hud.h>
#include <game/client/components/hud_editor.h>
#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/infomessages.h>

#include <gtest/gtest.h>

#include <limits>
#include <memory>

TEST(QmHudMiniDebug, MissingLocalClientHidesDebugInfo)
{
	EXPECT_FALSE(QmHudMiniDebugTarget(false, -1, 0).has_value());
}

TEST(QmHudMiniDebug, PlayingUsesLocalClient)
{
	EXPECT_EQ(QmHudMiniDebugTarget(false, 0, SPEC_FREEVIEW), 0);
}

TEST(QmHudMiniDebug, FollowingUsesSpectatedClient)
{
	EXPECT_EQ(QmHudMiniDebugTarget(true, 0, MAX_CLIENTS - 1), MAX_CLIENTS - 1);
}

TEST(QmHudMiniDebug, FreeViewShowsCoordinatesWithoutAClient)
{
	EXPECT_EQ(QmHudMiniDebugTarget(true, -1, SPEC_FREEVIEW), SPEC_FREEVIEW);
}

TEST(QmHudMiniDebug, InvalidFollowTargetHidesDebugInfo)
{
	EXPECT_FALSE(QmHudMiniDebugTarget(true, 0, MAX_CLIENTS).has_value());
}

TEST(QmHudMapProgressTee, FollowsProgressTargetWhenSwitchingPlayersAndReturningToPlay)
{
	EXPECT_EQ(QmHudMapProgressTeeTarget(17, 3, 3), 17);
	EXPECT_EQ(QmHudMapProgressTeeTarget(0, 3, 3), 0);
	EXPECT_EQ(QmHudMapProgressTeeTarget(3, 3, 3), 3);
}

TEST(QmHudMapProgressTee, PreviewPrefersSelectedDummyOverSnapshotLocalPlayer)
{
	EXPECT_EQ(QmHudMapProgressTeeTarget(-1, 8, 3), 8);
}

TEST(QmHudMapProgressTee, MissingLocalSlotFallsBackToValidSnapshotOnly)
{
	EXPECT_EQ(QmHudMapProgressTeeTarget(-1, -1, 3), 3);
	EXPECT_EQ(QmHudMapProgressTeeTarget(MAX_CLIENTS, -1, MAX_CLIENTS), -1);
}

TEST(QmHudBoundaries, PersonalRecordRequiresAnIndexForTheLocalClient)
{
	EXPECT_FALSE(QmHudHasClientTarget(-1));
	EXPECT_FALSE(QmHudHasClientTarget(MAX_CLIENTS));
	EXPECT_TRUE(QmHudHasClientTarget(0));
}

TEST(QmHudBoundaries, SnapshotSpeedKeepsThePreviousSampleUntilTheNextTick)
{
	EXPECT_EQ(QmHudSnapshotSpeed(-4, 9, 0.75f), 4u);
	EXPECT_EQ(QmHudSnapshotSpeed(-4, 9, 1.0f), 9u);
}

TEST(QmHudBoundaries, SnapshotSpeedCanRepresentTheMagnitudeOfAnyVelocity)
{
	const int Lowest = std::numeric_limits<int>::min();
	const int Highest = std::numeric_limits<int>::max();
	EXPECT_EQ(QmHudSnapshotSpeed(Lowest, Highest, 0.0f), static_cast<uint32_t>(static_cast<int64_t>(Highest) + 1));
	EXPECT_EQ(QmHudSnapshotSpeed(Lowest, Highest, 1.0f), static_cast<uint32_t>(Highest));
}

TEST(QmHudBoundaries, NinjaProgressClipsExpiredAndFullBars)
{
	EXPECT_FLOAT_EQ(QmHudNinjaProgress(10, 20, 20), 0.0f);
	EXPECT_FLOAT_EQ(QmHudNinjaProgress(30, 20, 20), 0.5f);
	EXPECT_FLOAT_EQ(QmHudNinjaProgress(50, 20, 20), 1.0f);
	EXPECT_FLOAT_EQ(QmHudNinjaProgress(50, 20, 0), 0.0f);
}

TEST(QmHudBoundaries, NinjaProgressIncludesAnExpirationPastTheLastIntTick)
{
	const int Current = std::numeric_limits<int>::max();
	EXPECT_FLOAT_EQ(QmHudNinjaProgress(static_cast<int64_t>(Current) + 10, Current, 20), 0.5f);
}

TEST(QmHudBoundaries, RaceEffectHoldsForFourSecondsAndFadesForTwo)
{
	EXPECT_FLOAT_EQ(QmHudRaceEffectAlpha(250, 50, 50), 1.0f);
	EXPECT_FLOAT_EQ(QmHudRaceEffectAlpha(300, 50, 50), 0.5f);
	EXPECT_FLOAT_EQ(QmHudRaceEffectAlpha(350, 50, 50), 0.0f);
}

TEST(QmHudBoundaries, RaceEffectStillFadesCloseToTheLastIntTick)
{
	const int Current = std::numeric_limits<int>::max();
	EXPECT_FLOAT_EQ(QmHudRaceEffectAlpha(Current, Current - 250, 50), 0.5f);
}

TEST(QmHudBoundaries, ScoreHudSkipsSpectatorsAndTracksLocalViewAndSnapshotOrder)
{
	CNetObj_PlayerInfo aPlayers[5]{};
	const CNetObj_PlayerInfo *apByScore[MAX_CLIENTS]{};
	for(int i = 0; i < 5; ++i)
	{
		aPlayers[i].m_ClientId = 10 + i;
		aPlayers[i].m_Team = i == 0 || i == 3 ? TEAM_SPECTATORS : TEAM_RED;
		apByScore[i] = &aPlayers[i];
	}
	CHudScoreRows Rows;
	Rows.Prepare(1, apByScore, 14, true);
	EXPECT_EQ(Rows.m_aIds[0], 11);
	EXPECT_EQ(Rows.m_aIds[1], 14);
	EXPECT_EQ(Rows.m_LocalRow, 1);
	EXPECT_STREQ(Rows.m_aaRank[1], "3.");

	Rows.Prepare(1, apByScore, 11, true);
	EXPECT_EQ(Rows.m_aIds[1], 12);
	EXPECT_EQ(Rows.m_LocalRow, 0);
	EXPECT_STREQ(Rows.m_aaRank[1], "2.");
	Rows.Prepare(1, apByScore, 14, false);
	EXPECT_EQ(Rows.m_LocalRow, -1);
	EXPECT_EQ(Rows.m_aIds[1], 12);
	Rows.Prepare(1, apByScore, 14, true);
	EXPECT_EQ(Rows.m_aIds[1], 14);

	apByScore[0] = &aPlayers[4];
	apByScore[1] = nullptr;
	Rows.Prepare(2, apByScore, 14, true);
	EXPECT_EQ(Rows.m_LocalRow, 0);
	EXPECT_EQ(Rows.m_aIds[0], 14);
	EXPECT_EQ(Rows.m_aIds[1], -1);
	EXPECT_STREQ(Rows.m_aaRank[1], "2.");
}

TEST(QmHudBoundaries, ScoreHudRecreatesUnchangedTextAfterAtlasInvalidation)
{
	auto pRevision = std::make_shared<uint64_t>(1);
	STextContainerIndex Index;
	Index.m_Index = 0;
	Index.m_UseCount->BindGlyphAtlas(pRevision);

	EXPECT_FALSE(SScoreInfo::NeedsTextContainer(Index, "42"));
	++*pRevision;
	EXPECT_TRUE(SScoreInfo::NeedsTextContainer(Index, "42"));
}

TEST(QmHudBoundaries, ScoreHudSkipsRecreationForEmptyText)
{
	const STextContainerIndex Index;
	EXPECT_FALSE(SScoreInfo::NeedsTextContainer(Index, ""));
}

TEST(QmHudInfoMessages, ShiftTheWholeFeedBelowTheRenderedTeeList)
{
	const CUIRect Feed{2840.0f, 30.0f, 350.0f, 138.0f};
	for(const CUIRect &List : {CUIRect{313.0f, 0.0f, 216.0f, 15.0f}, CUIRect{370.0f, 16.0f, 150.0f, 54.0f}})
	{
		const vec2 Offset = QmInfoMessages::AvoidFrozenTees(Feed, List);
		EXPECT_FLOAT_EQ(Offset.x, 0.0f);
		EXPECT_GT(Feed.y + Offset.y, (List.y + List.h) * 6.0f);
		EXPECT_LE(Feed.y + Offset.y + Feed.h, 1800.0f);
	}
}

TEST(QmHudInfoMessages, ClearedOrMovedTeeListReleasesTheOriginalPosition)
{
	const CUIRect Feed{2840.0f, 30.0f, 350.0f, 92.0f};
	for(const CUIRect &List : {CUIRect{}, CUIRect{25.0f, 0.0f, 200.0f, 30.0f}, CUIRect{420.0f, 70.0f, 100.0f, 30.0f}})
	{
		const vec2 Offset = QmInfoMessages::AvoidFrozenTees(Feed, List);
		EXPECT_FLOAT_EQ(Offset.x, 0.0f);
		EXPECT_FLOAT_EQ(Offset.y, 0.0f);
	}
}

TEST(QmHudInfoMessages, ExistingMonitoringAndPacketLossSpaceIsNotAddedTwice)
{
	const CUIRect Feed{2840.0f, 230.0f, 350.0f, 46.0f};
	EXPECT_FLOAT_EQ(QmInfoMessages::AvoidFrozenTees(Feed, {390.0f, 0.0f, 140.0f, 18.0f}).y, 0.0f);
	const vec2 Offset = QmInfoMessages::AvoidFrozenTees(Feed, {390.0f, 0.0f, 140.0f, 48.0f});
	EXPECT_GT(Feed.y + Offset.y, 288.0f);
	EXPECT_LT(Feed.y + Offset.y, 340.0f);
}

TEST(QmHudInfoMessages, OnlyLongerMessagesReachAListNearTheCenter)
{
	const CUIRect List{320.0f, 0.0f, 90.0f, 18.0f};
	EXPECT_FLOAT_EQ(QmInfoMessages::AvoidFrozenTees({2890.0f, 30.0f, 300.0f, 46.0f}, List).y, 0.0f);
	EXPECT_GT(QmInfoMessages::AvoidFrozenTees({2390.0f, 30.0f, 800.0f, 46.0f}, List).y, 0.0f);
}

TEST(QmHudInfoMessages, TallListLeavesTheFeedVisibleOnItsLeft)
{
	const CUIRect Feed{2800.0f, 30.0f, 390.0f, 230.0f};
	const CUIRect List{300.0f, 0.0f, 220.0f, 270.0f};
	const vec2 Offset = QmInfoMessages::AvoidFrozenTees(Feed, List);
	EXPECT_FLOAT_EQ(Offset.y, 0.0f);
	EXPECT_GE(Feed.x + Offset.x, 0.0f);
	EXPECT_LT(Feed.x + Feed.w + Offset.x, List.x * 6.0f);
}

TEST(QmHudInfoMessages, FullWidthListLeavesSpaceForAllMessagesAtEitherEdge)
{
	for(const float StartY : {30.0f, 130.0f, 330.0f})
	{
		SCOPED_TRACE(StartY);
		const CUIRect Feed{2800.0f, StartY, 390.0f, 230.0f};
		for(const int StoredY : {0, 800, 1600, 3200, 10000})
		{
			SCOPED_TRACE(StoredY);
			const QmHudEditor::SElementState State{true, 10000, StoredY, 380};
			auto Layout = QmHudFrozenTeeLayout(533.0f, 300.0f, 64, 15.0f, 6, false, 0.0f, State.Scale());
			Layout.LimitHeight(QmInfoMessages::MaxFrozenHudHeight(State.AnchorY(300.0f), StartY) / State.Scale());
			ASSERT_GT(Layout.Capacity(), 0);
			const float Width = Layout.m_Rect.w * State.Scale();
			const float Height = Layout.m_Rect.h * State.Scale();
			const float Y = QmHudEditor::RestoreAxisAnchor(StoredY / (float)QmHudEditor::POSITION_SCALE, Height, 0.0f, 300.0f, 0.0f);
			const CUIRect List{533.0f - Width, Y, Width, Height};
			const vec2 Offset = QmInfoMessages::AvoidFrozenTees(Feed, List);
			const float Top = Feed.y + Offset.y;
			EXPECT_GE(Top, StartY);
			EXPECT_LE(Top + Feed.h, 1800.0f);
			EXPECT_TRUE(Top >= (List.y + List.h) * 6.0f || Top + Feed.h <= List.y * 6.0f);
		}
	}
}
