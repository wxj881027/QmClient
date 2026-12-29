#include <game/client/components/hud.h>
#include <game/client/components/hud_editor.h>
#include <game/client/components/hud_frozen_tee_state.h>
#include <game/client/components/infomessages.h>

#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <string>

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

TEST(QmHudView, LocalDeathFreeViewAndReplayDoNotBorrowACharacter)
{
	const auto Playing = qm_hud::SView::Resolve(3, true, false, false, SPEC_FREEVIEW, false);
	EXPECT_TRUE(Playing.m_Local);
	EXPECT_EQ(Playing.m_Id, 3);
	EXPECT_FALSE(qm_hud::SView::Resolve(3, false, false, false, 7, false).HasCharacter());
	EXPECT_FALSE(qm_hud::SView::Resolve(3, true, true, false, 7, false).HasCharacter());

	const auto Following = qm_hud::SView::Resolve(3, true, true, true, 7, false);
	EXPECT_TRUE(Following.m_Spectating);
	EXPECT_FALSE(Following.m_Local);
	EXPECT_EQ(Following.m_Id, 7);
	EXPECT_FALSE(qm_hud::SView::Resolve(3, true, false, true, SPEC_FREEVIEW, false).HasCharacter());
	EXPECT_FALSE(qm_hud::SView::Resolve(3, true, false, true, MAX_CLIENTS, false).HasCharacter());
	const auto Replay = qm_hud::SView::Resolve(3, true, false, true, 7, true);
	EXPECT_TRUE(Replay.m_Spectating);
	EXPECT_FALSE(Replay.HasCharacter());
}

TEST(QmHudView, SecondaryReadoutFollowsTheOtherLocalConnection)
{
	EXPECT_EQ(qm_hud::OtherLocalId(false, 7, 3, 7, false), 7);
	EXPECT_EQ(qm_hud::OtherLocalId(false, 3, 3, 7, true), 3);
	EXPECT_EQ(qm_hud::OtherLocalId(true, 3, 3, 7, true), 7);
	EXPECT_EQ(qm_hud::OtherLocalId(true, 7, 3, 7, false), 3);
	EXPECT_EQ(qm_hud::OtherLocalId(true, 9, 3, 7, false), 7);
	EXPECT_EQ(qm_hud::OtherLocalId(true, 9, 3, 7, true), 3);
	EXPECT_EQ(qm_hud::OtherLocalId(false, 3, 3, -1, false), -1);
}

TEST(QmHudReadout, InterpolatedVelocityAndSnapshotFeedbackUseSeparateClocks)
{
	CNetObj_Character Previous{};
	CNetObj_Character Current{};
	Previous.m_VelX = 256;
	Current.m_VelX = -768;
	Previous.m_VelY = 256;
	Current.m_VelY = 512;
	CTuningParams Tuning;
	Tuning.m_VelrampStart = 1000.0f;
	qm_hud::CSpeedFeedback Feedback;
	Feedback.OnSnapshot(Previous, Current, 0.0f, false);
	EXPECT_EQ(Feedback.Change(0), qm_hud::ESpeedChange::INCREASE);
	EXPECT_EQ(Feedback.Change(1), qm_hud::ESpeedChange::INCREASE);

	const vec2 Half = qm_hud::Speed(Previous, Current, 0.5f, 32, Tuning);
	EXPECT_FLOAT_EQ(Half.x, -1.0f);
	EXPECT_FLOAT_EQ(Half.y, 1.5f);
	Feedback.OnSnapshot(Previous, Current, 1.0f, true);
	EXPECT_EQ(Feedback.Change(1), qm_hud::ESpeedChange::NONE);
	Feedback.OnSnapshot(Previous, Current, 0.99f, false);
	EXPECT_EQ(Feedback.Change(0), qm_hud::ESpeedChange::DECREASE);
	EXPECT_EQ(Feedback.Change(1), qm_hud::ESpeedChange::INCREASE);
	Feedback.OnSnapshot(Previous, Current, 0.0f, false);
	EXPECT_EQ(Feedback.Change(0), qm_hud::ESpeedChange::DECREASE);
	Previous.m_VelX = -1;
	Feedback.OnSnapshot(Previous, Current, 0.0f, false);
	EXPECT_EQ(Feedback.Change(0), qm_hud::ESpeedChange::NONE);
}

TEST(QmHudReadout, VelocityDeadZonesAreInclusiveAndRampOnlyChangesHorizontalSpeed)
{
	CNetObj_Character Character{};
	Character.m_VelX = -1;
	Character.m_VelY = 128;
	CTuningParams Tuning;
	EXPECT_EQ(qm_hud::Speed(Character, Character, 0.0f, 32, Tuning), vec2(0, 0));
	Character.m_VelX = 2;
	Character.m_VelY = -129;
	EXPECT_EQ(qm_hud::Speed(Character, Character, 0.0f, 32, Tuning), vec2(2 / 256.0f, -129 / 256.0f));

	Character.m_VelX = 3 * 256;
	Character.m_VelY = 4 * 256;
	Tuning.m_VelrampStart = 80.0f;
	Tuning.m_VelrampRange = 80.0f;
	Tuning.m_VelrampCurvature = 2.0f;
	EXPECT_EQ(qm_hud::Speed(Character, Character, 0.0f, 32, Tuning), vec2(1.5f, 4.0f));
}

TEST(QmHudReadout, RoundedValuesReuseTextUntilTheFontOrGlyphAtlasChanges)
{
	struct SText
	{
		std::shared_ptr<uint64_t> m_pAtlas = std::make_shared<uint64_t>(1);
		std::string m_Text;
		int m_Created = 0;
		int m_Reused = 0;
		bool m_Fail = false;

		void Layout(CTextCursor *pCursor, const char *pText)
		{
			if(m_Fail)
				return;
			m_Text = pText;
			pCursor->m_GlyphCount = static_cast<int>(m_Text.size());
			pCursor->m_LongestLineWidth = pCursor->m_GlyphCount * pCursor->m_FontSize;
		}

		void RecreateTextContainer(STextContainerIndex &Index, CTextCursor *pCursor, const char *pText)
		{
			Index.m_Index = ++m_Created;
			Index.m_UseCount->BindGlyphAtlas(m_pAtlas);
			Layout(pCursor, pText);
		}
		void RecreateTextContainerSoft(STextContainerIndex &, CTextCursor *pCursor, const char *pText)
		{
			++m_Reused;
			Layout(pCursor, pText);
		}
		void DeleteTextContainer(STextContainerIndex &Index) { Index.Reset(); }
	} Text;

	qm_hud::SMovementValue Label;
	ASSERT_TRUE(Label.Update(Text, 6.0f, 1.234f));
	EXPECT_EQ(Text.m_Text, "1.23");
	EXPECT_FLOAT_EQ(Label.m_Width, 24.0f);
	ASSERT_TRUE(Label.Update(Text, 6.0f, 1.231f));
	EXPECT_EQ(Text.m_Created, 1);
	EXPECT_EQ(Text.m_Reused, 0);

	ASSERT_TRUE(Label.Update(Text, 6.0f, -10.125f));
	EXPECT_EQ(Text.m_Text, "-10.13");
	EXPECT_FLOAT_EQ(Label.m_Width, 36.0f);
	EXPECT_EQ(Text.m_Reused, 1);
	ASSERT_TRUE(Label.Update(Text, 8.0f, -10.125f));
	EXPECT_EQ(Text.m_Created, 2);
	EXPECT_FLOAT_EQ(Label.m_Width, 48.0f);
	++*Text.m_pAtlas;
	ASSERT_TRUE(Label.Update(Text, 8.0f, -10.125f));
	EXPECT_EQ(Text.m_Created, 3);

	Text.m_Fail = true;
	EXPECT_FALSE(Label.Update(Text, 8.0f, 0.0f));
	EXPECT_FALSE(Label.m_Text.Valid());
	Text.m_Fail = false;
	ASSERT_TRUE(Label.Update(Text, 8.0f, 0.0f));
	EXPECT_EQ(Text.m_Created, 4);
	EXPECT_EQ(Text.m_Text, "0.00");
}

TEST(QmHudReadout, RankUsesItsOwnFractionalClockWhileServerTimerPreservesWarnings)
{
	const auto Rank = qm_hud::STimerSample::Rank(9.875f);
	EXPECT_EQ(Rank.m_Centiseconds, 988);
	EXPECT_FALSE(Rank.m_Blink);
	EXPECT_FALSE(Rank.m_Critical);

	CNetObj_GameInfo Game{};
	Game.m_TimeLimit = 2;
	Game.m_RoundStartTick = 100;
	const auto Minute = qm_hud::STimerSample::Game(Game, 3100, 50);
	EXPECT_EQ(Minute.m_Centiseconds, 6000);
	EXPECT_TRUE(Minute.m_Critical);
	EXPECT_FALSE(Minute.m_Blink);
	EXPECT_FALSE(qm_hud::STimerSample::Game(Game, 5599, 50).m_Blink);
	const auto Ten = qm_hud::STimerSample::Game(Game, 5600, 50);
	EXPECT_EQ(Ten.m_Centiseconds, 1000);
	EXPECT_TRUE(Ten.m_Blink);
	Game.m_GameStateFlags = GAMESTATEFLAG_GAMEOVER;
	EXPECT_EQ(qm_hud::STimerSample::Game(Game, 5601, 50).m_Centiseconds, 0);
	Game.m_TimeLimit = 0;
	Game.m_GameStateFlags = GAMESTATEFLAG_RACETIME;
	Game.m_WarmupTimer = -5500;
	EXPECT_EQ(qm_hud::STimerSample::Game(Game, 5649, 50).m_Centiseconds, 200);
}

TEST(QmHudLayout, PlayerStateStartsAfterOnlyTheEnabledMeterRows)
{
	EXPECT_FLOAT_EQ(qm_hud::SBarLayout::From(true, true, true).WeaponsY(), 53.0f);
	EXPECT_FLOAT_EQ(qm_hud::SBarLayout::From(true, true, false).WeaponsY(), 41.0f);
	EXPECT_FLOAT_EQ(qm_hud::SBarLayout::From(true, false, true).WeaponsY(), 29.0f);
	EXPECT_FLOAT_EQ(qm_hud::SBarLayout::From(false, true, true).WeaponsY(), 17.0f);
}

TEST(QmHudLayout, StatusIconsKeepOrderAndSkipEmptyRows)
{
	qm_hud::CStatusRows Rows(41.0f);
	Rows.Add(false, {}, 8);
	Rows.NextRow();
	Rows.Add(true, {}, 3);
	Rows.Add(false, {}, 1);
	Rows.Add(true, {}, 0);
	Rows.NextRow();
	Rows.Add(true, {}, 5);
	const auto Layers = Rows.Layers();
	ASSERT_EQ(Layers.size(), 3u);
	EXPECT_EQ(Layers[0].m_QuadOffset, 3);
	EXPECT_EQ(Layers[1].m_QuadOffset, 0);
	EXPECT_EQ(Layers[2].m_QuadOffset, 5);
	EXPECT_EQ(Layers[0].m_Position, vec2(11, 47));
	EXPECT_EQ(Layers[1].m_Position, vec2(23, 47));
	EXPECT_EQ(Layers[2].m_Position, vec2(11, 59));
	for(const auto &Layer : Layers)
		EXPECT_TRUE(Layer.m_InheritStyle);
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
