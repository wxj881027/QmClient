#include <base/system.h>

#include <game/client/components/chat.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace
{
	int64_t TestTicks(float Seconds) { return (int64_t)(Seconds * time_freq()); }
}

TEST(QmChatPresentation, InputExpandsHistoryIndependentlyOfAmbientChatVisibility)
{
	EXPECT_FALSE(CChat::ShouldShowLargeArea(false, false, 0));
	EXPECT_FALSE(CChat::ShouldShowLargeArea(false, false, 1));
	EXPECT_TRUE(CChat::ShouldShowLargeArea(false, false, 2));
	EXPECT_TRUE(CChat::ShouldShowLargeArea(false, true, 0));
	EXPECT_TRUE(CChat::ShouldShowLargeArea(false, true, 1));
	EXPECT_TRUE(CChat::ShouldShowLargeArea(true, false, 0));
	// HUD 编辑器始终预览展开历史，避免收起态的裁剪线切掉预览最上面一行。
	EXPECT_TRUE(CChat::ShouldShowLargeArea(false, false, 0, true));
}

TEST(QmChatPresentation, InputShowsLiveHistoryWithoutOverridingPlaybackOrExportVisibility)
{
	EXPECT_FALSE(CChat::ShouldRenderHistory(false, false, false, false));
	EXPECT_TRUE(CChat::ShouldRenderHistory(false, true, false, false));
	EXPECT_FALSE(CChat::ShouldRenderHistory(false, true, true, false));
	EXPECT_FALSE(CChat::ShouldRenderHistory(false, true, false, true));
	EXPECT_FALSE(CChat::ShouldRenderHistory(false, true, true, true));
	EXPECT_TRUE(CChat::ShouldRenderHistory(true, false, true, false));
	EXPECT_TRUE(CChat::ShouldRenderHistory(true, false, false, true));
}

TEST(QmChatPresentation, NewLineEntersThenBecomesVisible)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(10.0f);

	CChat::BeginLinePresentation(Presentation, Start, false);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::ENTERING);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_LT(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetY, 0.0f);
	EXPECT_LT(Presentation.m_RenderAlpha, 1.0f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(0.31f), 0.10f, false, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_NEAR(Presentation.m_RenderOffsetX, 0.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderOffsetY, 0.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);
}

TEST(QmChatPresentation, InactiveOldLineKeepsFullOpacity)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(20.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(0.31f), 0.10f, false, false, 0, 0.0f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(5.05f), 0.05f, false, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);
}

TEST(QmChatPresentation, InactiveExpiredLineFadesAndCollapses)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(30.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.1f), 0.20f, false, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::EXITING);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 0.5f, 0.001f);
	EXPECT_NEAR(Presentation.m_LayoutVisibility, 1.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderOffsetX, -12.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderOffsetY, 0.0f, 0.001f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.3f), 0.20f, false, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 0.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_LayoutVisibility, 0.0f, 0.001f);
}

TEST(QmChatPresentation, DisabledExtraAnimationsUseImmediateVisibilityStates)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(35.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(0.01f), 0.01f, false, false, 0, 0.0f, false);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_EntryProgress, 1.0f);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 1.0f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.1f), 0.20f, false, false, 0, 0.0f, false);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 0.0f);
}

TEST(QmChatPresentation, DisabledExtraAnimationsRecallHistoryImmediately)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(38.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(30.0f), 0.10f, true, false, Start + TestTicks(30.0f), 0.2f, false);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 1.0f);
}

TEST(QmChatPresentation, ReenablingExtraAnimationsDoesNotReplaySettledStates)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(39.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(0.01f), 0.01f, false, false, 0, 0.0f, false);
	ASSERT_TRUE(Presentation.m_AnimationsSuppressed);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(0.02f), 0.01f, false, false, 0, 0.0f, true);
	EXPECT_FALSE(Presentation.m_AnimationsSuppressed);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 1.0f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.1f), 0.20f, false, false, 0, 0.0f, false);
	ASSERT_TRUE(Presentation.m_AnimationsSuppressed);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.11f), 0.01f, false, false, 0, 0.0f, true);
	EXPECT_TRUE(Presentation.m_AnimationsSuppressed);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 0.0f);
}

TEST(QmChatPresentation, ReenablingExtraAnimationsDoesNotReplayExpandedHistory)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(39.0f);
	const int64_t OpenTick = Start + TestTicks(30.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, OpenTick, 0.10f, true, false, OpenTick, 0.2f, false);
	ASSERT_TRUE(Presentation.m_AnimationsSuppressed);
	CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(0.01f), 0.01f, true, false, OpenTick, 0.2f, true);
	EXPECT_TRUE(Presentation.m_AnimationsSuppressed);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 1.0f);
}

TEST(QmChatPresentation, ShortRecallUsesSlowerBaseTiming)
{
	for(const int Count : {-1, 0, 1, 2, 3, 4})
	{
		SCOPED_TRACE(Count);
		const auto Timing = CChat::ResolveRecallTiming(Count);
		EXPECT_FLOAT_EQ(Timing.m_StaggerSeconds, 0.055f);
		EXPECT_FLOAT_EQ(Timing.m_DurationSeconds, 0.30f);
	}
}

TEST(QmChatPresentation, LongerRecallReducesStaggerDurationAndTotalTime)
{
	auto Previous = CChat::ResolveRecallTiming(4);
	float PreviousTotal = 3 * Previous.m_StaggerSeconds + Previous.m_DurationSeconds;
	for(int Count = 5; Count <= 64; ++Count)
	{
		SCOPED_TRACE(Count);
		const auto Timing = CChat::ResolveRecallTiming(Count);
		const float Total = (Count - 1) * Timing.m_StaggerSeconds + Timing.m_DurationSeconds;
		EXPECT_LT(Timing.m_StaggerSeconds, Previous.m_StaggerSeconds);
		EXPECT_LT(Timing.m_DurationSeconds, Previous.m_DurationSeconds);
		EXPECT_LT(Total, PreviousTotal);
		Previous = Timing;
		PreviousTotal = Total;
	}
	EXPECT_NEAR(Previous.m_StaggerSeconds, 0.005f, 0.0001f);
	EXPECT_NEAR(Previous.m_DurationSeconds, 0.1125f, 0.0001f);
	EXPECT_NEAR(PreviousTotal, 0.4275f, 0.0001f);
}

TEST(QmChatPresentation, MoreHistoryAdvancesTheSameRecallRowFaster)
{
	const int64_t Start = TestTicks(40.0f);
	const int64_t OpenTick = Start + TestTicks(30.0f);
	constexpr int RecallIndex = 14;
	const auto UpdateRow = [&](CChat::SPresentationState &Presentation, int Count, float Elapsed) {
		const auto Timing = CChat::ResolveRecallTiming(Count);
		CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(Elapsed), 0.01f, true, false, OpenTick,
			RecallIndex * Timing.m_StaggerSeconds, true, CChat::SERVER_MSG, Timing.m_DurationSeconds);
	};

	CChat::SPresentationState ShorterHistory;
	CChat::SPresentationState LongerHistory;
	UpdateRow(ShorterHistory, 15, 0.27f);
	UpdateRow(LongerHistory, 30, 0.27f);
	ASSERT_EQ(ShorterHistory.m_State, CChat::EPresentationState::ENTERING);
	ASSERT_EQ(LongerHistory.m_State, CChat::EPresentationState::ENTERING);
	EXPECT_GT(ShorterHistory.m_RenderAlpha, 0.0f);
	EXPECT_GT(LongerHistory.m_RenderAlpha, ShorterHistory.m_RenderAlpha);
	EXPECT_LT(std::abs(LongerHistory.m_RenderOffsetX), std::abs(ShorterHistory.m_RenderOffsetX));

	UpdateRow(LongerHistory, 30, 0.34f);
	EXPECT_EQ(LongerHistory.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_EQ(LongerHistory.m_RenderAlpha, 1.0f);
	EXPECT_EQ(LongerHistory.m_RenderOffsetX, 0.0f);
}

TEST(QmChatPresentation, RecalledRowDiscardsCachedYWhenItFirstOccupiesLayout)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(40.0f);
	const int64_t OpenTick = Start + TestTicks(30.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, OpenTick, 0.01f, false, false, 0, 0.0f);
	ASSERT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	CChat::UpdateLinePresentation(Presentation, Start, OpenTick, 0.01f, true, false, OpenTick, 0.05f);
	ASSERT_FLOAT_EQ(Presentation.m_LayoutVisibility, 0.0f);
	EXPECT_EQ(Presentation.m_RenderAlpha, 0.0f);
	Presentation.m_RenderYInitialized = true;

	CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(0.06f), 0.01f, true, false, OpenTick, 0.05f);
	ASSERT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_FALSE(Presentation.m_RenderYInitialized);

	Presentation.m_RenderYInitialized = true;
	CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(0.07f), 0.01f, true, false, OpenTick, 0.05f);
	EXPECT_TRUE(Presentation.m_RenderYInitialized);
}

TEST(QmChatPresentation, RepeatDuringHistoryRecallResumesTheOriginalEntryProgress)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(42.0f);
	const int64_t Open = Start + TestTicks(0.20f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Open, 0.01f, true, false, Open, 0.05f);
	ASSERT_EQ(Presentation.m_RenderAlpha, 0.0f);
	ASSERT_GT(Presentation.m_EntryProgress, 0.8f);
	ASSERT_LT(Presentation.m_EntryProgress, 1.0f);
	const float Progress = Presentation.m_EntryProgress;

	CChat::BeginLinePresentation(Presentation, Open, true);
	EXPECT_EQ(Presentation.m_EntryProgress, Progress);
	EXPECT_GT(Presentation.m_RenderAlpha, 0.9f);
	CChat::UpdateLinePresentation(Presentation, Open, Open + TestTicks(0.04f), 0.01f, true, false, Open, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_EQ(Presentation.m_RenderOffsetX, 0.0f);
	EXPECT_EQ(Presentation.m_RenderAlpha, 1.0f);
}

TEST(QmChatPresentation, InputKeepsOldLineOpaque)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(40.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(5.20f), 0.18f, true, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_NEAR(Presentation.m_LayoutVisibility, 1.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderOffsetX, 0.0f, 0.001f);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);
}

TEST(QmChatPresentation, ClosingInputKeepsOldLineVisible)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(50.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(5.70f), 0.18f, true, false, 0, 0.0f);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(5.72f), 0.02f, false, false, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);
}

TEST(QmChatPresentation, ForceVisibleLineDoesNotAutoDecay)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(60.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);

	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(30.0f), 0.10f, false, true, 0, 0.0f);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);
}

TEST(QmChatPresentation, ResetAndTimeRollbackKeepFiniteFreshState)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(70.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(5.50f), 0.20f, false, false, 0, 0.0f);
	ASSERT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	ASSERT_NEAR(Presentation.m_RenderAlpha, 1.0f, 0.001f);

	CChat::ResetPresentationState(Presentation);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 0.0f);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 0.0f);

	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start - TestTicks(1.0f), -1.0f, false, false, 0, 0.0f);
	EXPECT_TRUE(std::isfinite(Presentation.m_RenderAlpha));
	EXPECT_TRUE(std::isfinite(Presentation.m_RenderOffsetX));
	EXPECT_TRUE(std::isfinite(Presentation.m_RenderOffsetY));
}

TEST(QmChatPresentation, SmoothYApproachesTargetWithoutOvershoot)
{
	float Y = 200.0f;
	for(int i = 0; i < 16; ++i)
	{
		const float NextY = CChat::SmoothPresentationY(Y, 120.0f, 1.0f / 60.0f);
		EXPECT_TRUE(std::isfinite(NextY));
		EXPECT_LE(NextY, Y);
		EXPECT_GE(NextY, 120.0f);
		Y = NextY;
	}

	for(int i = 0; i < 16; ++i)
	{
		const float NextY = CChat::SmoothPresentationY(Y, 180.0f, 1.0f / 30.0f);
		EXPECT_TRUE(std::isfinite(NextY));
		EXPECT_GE(NextY, Y);
		EXPECT_LE(NextY, 180.0f);
		Y = NextY;
	}
}

TEST(QmChatPrefix, SystemAndEchoUseTheSameHideSetting)
{
	EXPECT_STREQ(CChat::MessageNamePrefixForClientId(CChat::SERVER_MSG, false), "*** ");
	EXPECT_STREQ(CChat::MessageNamePrefixForClientId(CChat::CLIENT_MSG, false), "— ");
	EXPECT_STREQ(CChat::MessageNamePrefixForClientId(CChat::SERVER_MSG, true), "");
	EXPECT_STREQ(CChat::MessageNamePrefixForClientId(CChat::CLIENT_MSG, true), "");
	EXPECT_STREQ(CChat::MessageNamePrefixForClientId(CChat::CLIENT_MSG), "");
}

TEST(QmChatPrefix, ExistingSystemAndEchoNamesRecoverAfterRepeatedSettingChanges)
{
	for(int ClientId : {CChat::SERVER_MSG, CChat::CLIENT_MSG})
	{
		SCOPED_TRACE(ClientId);
		char aName[64] = "old prefix";
		const char *pShown = ClientId == CChat::SERVER_MSG ? "*** " : "— ";
		for(bool Hide : {false, true, true, false, false, true, false})
		{
			CChat::RefreshMessageNamePrefix(ClientId, aName, sizeof(aName), Hide);
			EXPECT_STREQ(aName, Hide ? "" : pShown);
		}
	}
}

TEST(QmChatPrefix, RefreshPreservesPlayerAndMergedNames)
{
	for(int ClientId : {0, MAX_CLIENTS - 1})
	{
		SCOPED_TRACE(ClientId);
		char aName[64] = "Alice,Bob";
		CChat::RefreshMessageNamePrefix(ClientId, aName, sizeof(aName), true);
		EXPECT_STREQ(aName, "Alice,Bob");
		CChat::RefreshMessageNamePrefix(ClientId, aName, sizeof(aName), false);
		EXPECT_STREQ(aName, "Alice,Bob");
	}
}

TEST(QmChatPrefix, MergedNamesUseUtf8CharacterOffsetsAndExcludeSeparatorsFromColors)
{
	struct SAuthor
	{
		const char *m_aName;
		ColorRGBA m_NameColor;
	};
	const std::array<SAuthor, 3> aAuthors = {{{"栖梦", {1, 0, 0}}, {"Tee", {0, 1, 0}}, {"鸭🦆", {0, 0, 1}}}};
	char aChat[64];
	char aConsole[64];
	CChat::FormatMergedAuthorNames(aChat, aAuthors);
	std::vector<std::string> vNames;
	CChat::FormatMergedAuthorNames(aConsole, aAuthors, [&](int Start, int Length, ColorRGBA Color) {
		ASSERT_LT(vNames.size(), aAuthors.size());
		EXPECT_EQ(Color, aAuthors[vNames.size()].m_NameColor);
		const size_t Begin = str_utf8_offset_chars_to_bytes(aConsole, Start);
		const size_t End = str_utf8_offset_chars_to_bytes(aConsole, Start + Length);
		vNames.emplace_back(aConsole + Begin, End - Begin);
	});
	EXPECT_STREQ(aChat, "栖梦,Tee,鸭🦆");
	EXPECT_STREQ(aConsole, aChat);
	EXPECT_EQ(vNames, (std::vector<std::string>{"栖梦", "Tee", "鸭🦆"}));
}

TEST(QmChatPrefix, TruncatedMergedNameKeepsCompleteCharactersAndEmptyListClearsThePrefix)
{
	struct SAuthor
	{
		const char *m_aName;
	};
	char aPrefix[8] = "old";
	const std::array<SAuthor, 2> aAuthors = {{{"A"}, {"栖梦"}}};
	CChat::FormatMergedAuthorNames(aPrefix, aAuthors);
	EXPECT_STREQ(aPrefix, "A,栖");
	CChat::FormatMergedAuthorNames(aPrefix, std::array<SAuthor, 0>{});
	EXPECT_STREQ(aPrefix, "");
}

TEST(QmChatPresentation, ClientEchoExpiresRegardlessOfForceVisibilityAndAnimationSetting)
{
	for(bool ForceVisible : {false, true})
	{
		SCOPED_TRACE(ForceVisible);
		for(bool ExtraAnimations : {false, true})
		{
			SCOPED_TRACE(ExtraAnimations);
			CChat::SPresentationState Presentation;
			const int64_t Start = TestTicks(60.0f);
			CChat::BeginLinePresentation(Presentation, Start, false);
			CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(30.0f), 0.10f, false, ForceVisible, 0, 0.0f, ExtraAnimations, CChat::CLIENT_MSG);
			EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
			EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 0.0f);
			EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 0.0f);
		}
	}
}

TEST(QmChatPresentation, ForcedClientEchoUsesNormalExitAnimation)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(60.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(14.1f), 0.10f, false, true, 0, 0.0f, true, CChat::CLIENT_MSG);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::EXITING);
	EXPECT_NEAR(Presentation.m_RenderAlpha, 0.5f, 0.001f);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 1.0f);
}

TEST(QmChatPresentation, ExpiredClientEchoReturnsInHistoryAndHidesWhenHistoryCloses)
{
	CChat::SPresentationState Presentation;
	const int64_t Start = TestTicks(60.0f);
	const int64_t OpenTick = Start + TestTicks(31.0f);
	CChat::BeginLinePresentation(Presentation, Start, false);
	CChat::UpdateLinePresentation(Presentation, Start, Start + TestTicks(30.0f), 0.10f, false, true, 0, 0.0f, true, CChat::CLIENT_MSG);
	ASSERT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);

	CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(0.31f), 0.10f, true, true, OpenTick, 0.0f, true, CChat::CLIENT_MSG);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::VISIBLE);
	EXPECT_FLOAT_EQ(Presentation.m_RenderAlpha, 1.0f);

	CChat::UpdateLinePresentation(Presentation, Start, OpenTick + TestTicks(0.32f), 0.01f, false, true, 0, 0.0f, true, CChat::CLIENT_MSG);
	EXPECT_EQ(Presentation.m_State, CChat::EPresentationState::COLLAPSED);
	EXPECT_FLOAT_EQ(Presentation.m_LayoutVisibility, 0.0f);
}
