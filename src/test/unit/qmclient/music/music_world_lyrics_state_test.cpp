#include <game/client/components/qmclient/music_lyrics/music_world_lyrics.h>

#include <gtest/gtest.h>

using namespace QmMusicLyrics;

namespace
{
	SSourceSnapshot Source(int64_t Start = 1000, std::string_view Text = "first")
	{
		return {42, 1, 100, true, nullptr, Text, "译文", Start};
	}

	SLyricsData TimedLyrics()
	{
		SLyricsData Data;
		Data.m_Timeline.m_HasTiming = true;
		Data.m_Timeline.m_vLines.push_back({1000, 10000, "你好世界",
			{{1000, 2000, "你"}, {3000, 3500, "好"}, {5000, 9000, "世界"}}});
		return Data;
	}

	SSourceSnapshot TimedSource(const SLyricsData &Data, int64_t Position)
	{
		const auto &Line = Data.m_Timeline.m_vLines[0];
		return {42, 1, 100, true, &Data, Line.m_Text, "译文", Line.m_StartMs, Line.m_EndMs, Position};
	}
}

TEST(QmWorldLyrics, MissingPlayerLineUsesOnlyTheCurrentTimedLineWithoutAPreview)
{
	const auto Data = TimedLyrics();
	auto Input = TimedSource(Data, 1300);
	Input.m_Original = {};
	Input.m_Translation = {};
	const auto Result = ResolveWorldLyric(Input);
	EXPECT_EQ(Result.m_Original, Data.m_Timeline.m_vLines.front().m_Text);
	EXPECT_EQ(Result.m_LineStartMs, 1000);
	EXPECT_TRUE(Input.m_Original.empty());
	Input.m_PositionMs = 10000;
	EXPECT_TRUE(ResolveWorldLyric(Input).m_Original.empty());
	Input.m_PositionMs = -1;
	EXPECT_TRUE(ResolveWorldLyric(Input).m_Original.empty());
}

TEST(QmWorldLyrics, PreviewUsesPlayingLineWithOriginalWordTiming)
{
	const auto Data = TimedLyrics();
	const auto Live = TimedSource(Data, 1350);
	const auto [Preview, Example] = WorldLyricPreviewSource(Live, true, 12000, "示例");
	EXPECT_FALSE(Example);
	EXPECT_EQ(Preview.m_pData, &Data);
	EXPECT_EQ(Preview.m_PositionMs, Live.m_PositionMs);
	EXPECT_EQ(Preview.m_Original, Live.m_Original);
	EXPECT_EQ(Preview.m_Translation, Live.m_Translation);
}

TEST(QmWorldLyrics, PreviewFallsBackToAnimatedExampleWithoutChangingTheLiveLine)
{
	const auto Paused = Source();
	const auto [Preview, Example] = WorldLyricPreviewSource(Paused, false, 1000, "示例");
	ASSERT_TRUE(Example);
	EXPECT_EQ(Preview.m_pData, nullptr);
	EXPECT_EQ(Paused.m_Original, "first");
	EXPECT_TRUE(WorldLyricPreviewSource({}, true, 1000, "示例").m_Example);
	EXPECT_TRUE(WorldLyricPreviewSource(Source(0, "  "), true, 1000, "示例").m_Example);
	auto Inactive = Paused;
	Inactive.m_Active = false;
	EXPECT_TRUE(WorldLyricPreviewSource(Inactive, true, 1000, "示例").m_Example);

	CWorldLyricsState State;
	State.Update(true, -1, Preview, static_cast<int>(EDisplayLanguage::BILINGUAL), vec2(0, 0), 1.0);
	ASSERT_EQ(State.Current().m_RowCount, 2);
	EXPECT_EQ(State.Current().m_aRows[1], "示例");
	const float Progress = State.Current().m_LineProgress;
	const auto Next = WorldLyricPreviewSource({}, true, 2000, "示例");
	State.Update(true, -1, Next.m_Source, static_cast<int>(EDisplayLanguage::BILINGUAL), vec2(0, 0), 2.0);
	EXPECT_GT(State.Current().m_LineProgress, Progress);
}

TEST(QmWorldLyrics, MovingThroughTheMapDoesNotMoveAnExistingAnchor)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(), 0, vec2(800, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
	EXPECT_DOUBLE_EQ(State.Current().m_CreatedAt, 0.0);
	const auto Visual = WorldLyricVisual(State.Current(), 1.0);
	EXPECT_NEAR(Visual.m_Position.x, 100.0f, 4.0f);
	EXPECT_NEAR(Visual.m_Position.y, 200.0f, 3.0f);
	EXPECT_FLOAT_EQ(Visual.m_Alpha, 1.0f);
}

TEST(QmWorldLyrics, NewLineUsesTheNewSceneWhilePreviousLineRisesAndFades)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(2000, "second"), 0, vec2(500, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
	EXPECT_EQ(State.Previous().m_Anchor, vec2(100, 200));
	EXPECT_FLOAT_EQ(WorldLyricVisual(State.Current(), 1.0).m_Alpha, 0.0f);
	const auto Fading = WorldLyricVisual(State.Previous(), 1.6);
	EXPECT_GT(Fading.m_Alpha, 0.0f);
	EXPECT_LT(Fading.m_Alpha, 1.0f);
	EXPECT_LT(Fading.m_Position.y, 190.0f);
	State.Update(true, 1, Source(2000, "second"), 0, vec2(900, 900), 2.3);
	EXPECT_FALSE(State.Previous().m_Active);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
}

TEST(QmWorldLyrics, RepeatedTextAtAnotherTimestampCreatesANewLine)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(5000), 0, vec2(500, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
	EXPECT_EQ(State.Previous().m_LineStartMs, 1000);
	EXPECT_EQ(State.Current().m_LineStartMs, 5000);
}

TEST(QmWorldLyrics, ChangingLanguageOrReceivingTranslationKeepsTheAnchor)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	auto Updated = Source();
	Updated.m_Translation = "新的译文";
	State.Update(true, 1, Updated, 2, vec2(500, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
	EXPECT_EQ(State.Current().m_RowCount, 2);
	EXPECT_EQ(State.Current().m_aRows[0], "first");
	EXPECT_EQ(State.Current().m_aRows[1], "新的译文");
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, UnavailablePlaybackClearsBothLinesAndResumeUsesCurrentScene)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(2000, "second"), 0, vec2(500, 600), 1.0);
	State.Update(false, 1, Source(), 0, vec2(0, 0), 1.5);
	EXPECT_FALSE(State.Current().m_Active);
	EXPECT_FALSE(State.Previous().m_Active);
	State.Update(true, 1, Source(), 0, vec2(700, 800), 2.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(700, 800));
}

TEST(QmWorldLyrics, InstrumentalGapFadesTheLastLineWithoutSpawningEmptyText)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(2000, ""), 0, vec2(500, 600), 1.0);
	EXPECT_FALSE(State.Current().m_Active);
	EXPECT_TRUE(State.Previous().m_Active);
	State.Update(true, 1, Source(2000, ""), 0, vec2(500, 600), 2.3);
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, TimelineBridgesMissingLiveTextWithoutRestartingTheSameLine)
{
	auto Data = TimedLyrics();
	Data.m_vTranslations.emplace_back("译文");
	auto Live = TimedSource(Data, 1500);
	CWorldLyricsState State;
	State.Update(true, 1, Live, 2, vec2(10, 20), 1.0);
	const auto Serial = State.Current().m_Serial;
	Live.m_Original = Live.m_Translation = {};
	Live.m_LineStartMs = Live.m_LineEndMs = -1;
	Live.m_PositionMs = 3500;
	State.Update(true, 1, Live, 2, vec2(40, 50), 3.0);
	ASSERT_TRUE(State.Current().m_Active);
	EXPECT_EQ(State.Current().m_Serial, Serial);
	EXPECT_EQ(State.Current().m_Anchor, vec2(10, 20));
	EXPECT_EQ(State.Current().m_aRows[1], "译文");
	EXPECT_EQ(State.Current().m_aVisibleCharacters[0], 2);
	EXPECT_FALSE(WorldLyricPreviewSource(Live, true, 3500, "示例").m_Example);
}

TEST(QmWorldLyrics, TimelineRecoveryRespectsGapsBlankLinesAndInactiveSources)
{
	auto Data = TimedLyrics();
	Data.m_Timeline.m_vLines.push_back({11000, 12000, " "});
	SSourceSnapshot Source{42, 1, 100, true, &Data};
	CWorldLyricsState State;
	for(int Position : {-1, 999, 10000, 10500, 11000, 12000})
	{
		Source.m_PositionMs = Position;
		State.Update(true, 1, Source, 0, vec2(10, 20), 1.0);
		EXPECT_FALSE(State.HasLines()) << Position;
	}
	Source.m_PositionMs = 1500;
	Source.m_Active = false;
	State.Update(true, 1, Source, 0, vec2(10, 20), 2.0);
	EXPECT_FALSE(State.HasLines());
	Source.m_Active = true;
	State.Update(true, 1, Source, 0, vec2(40, 50), 3.0);
	EXPECT_EQ(State.Current().m_Original, "你好世界");
	EXPECT_EQ(State.Current().m_Anchor, vec2(40, 50));
}

TEST(QmWorldLyrics, BlankTimedLineFadesThePreviousLineInsteadOfBecomingCurrent)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(2000, " \t　"), 0, vec2(500, 600), 1.0);
	EXPECT_FALSE(State.Current().m_Active);
	EXPECT_TRUE(State.Previous().m_Active);
	State.Update(true, 1, Source(3000, "second"), 0, vec2(700, 800), 1.5);
	EXPECT_EQ(State.Previous().m_Original, "first");
}

TEST(QmWorldLyrics, BlankTranslationFallsBackToTimedOriginal)
{
	const SLyricsData Data = TimedLyrics();
	CWorldLyricsState State;
	auto Source = TimedSource(Data, 1000);
	Source.m_Translation = " \t　";
	State.Update(true, 1, Source, static_cast<int>(EDisplayLanguage::TRANSLATION), vec2(100, 200), 0.0);
	ASSERT_EQ(State.Current().m_RowCount, 1);
	EXPECT_EQ(State.Current().m_aRows[0], "你好世界");
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 0);
}

TEST(QmWorldLyrics, SourceIdentityChangesDiscardOldLyrics)
{
	for(int Field = 0; Field < 4; ++Field)
	{
		SCOPED_TRACE(Field);
		CWorldLyricsState State;
		State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
		auto Changed = Source();
		if(Field == 1)
			++Changed.m_SongId;
		else if(Field == 2)
			++Changed.m_Generation;
		else if(Field == 3)
			++Changed.m_ProducerPid;
		State.Update(true, Field == 0 ? 2 : 1, Changed, 0, vec2(500, 600), 1.0);
		EXPECT_FALSE(State.Previous().m_Active);
		EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
	}
}

TEST(QmWorldLyrics, RapidChangesKeepThreeFadesAndReplaceTheOldestOnlyAtCapacity)
{
	CWorldLyricsState State;
	for(int Index = 0; Index < 4; ++Index)
		State.Update(true, 1, Source(1000 + Index * 100), 0, vec2(100, 200), Index * 0.1);
	for(size_t Age = 0; Age < 4; ++Age)
	{
		const auto &Line = State.Lines()[State.SlotByAge(Age)];
		ASSERT_TRUE(Line.m_Active);
		EXPECT_EQ(Line.m_LineStartMs, 1300 - static_cast<int64_t>(Age) * 100);
		if(Age > 0)
			EXPECT_GT(WorldLyricVisual(Line, 0.35).m_Alpha, 0.0f);
	}
	State.Update(true, 1, Source(1400), 0, vec2(100, 200), 0.4);
	EXPECT_EQ(State.Lines()[State.SlotByAge(3)].m_LineStartMs, 1100);
	State.Update(true, 1, Source(1400), 0, vec2(100, 200), 1.55);
	EXPECT_TRUE(State.Lines()[State.SlotByAge(1)].m_Active);
	EXPECT_FALSE(State.Lines()[State.SlotByAge(2)].m_Active);
}

TEST(QmWorldLyrics, ResetDropsAnchorsBeforeEnteringAnotherMap)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Reset();
	EXPECT_FALSE(State.Current().m_Active);
	EXPECT_FALSE(State.Previous().m_Active);
	State.Update(true, 1, Source(), 0, vec2(500, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
}

TEST(QmWorldLyrics, SnapshotTextIsOwnedAndLongUtf8RowsStayBounded)
{
	CWorldLyricsState State;
	std::string Text;
	for(int Index = 0; Index < 600; ++Index)
		Text += "歌";
	State.Update(true, 1, Source(1000, Text), 0, vec2(100, 200), 0.0);
	Text.clear();
	EXPECT_FALSE(State.Current().m_aRows[0].empty());
	EXPECT_LE(State.Current().m_aRows[0].size(), 1023u);
	EXPECT_TRUE(NeteaseLyrics::IsValidUtf8(State.Current().m_aRows[0]));
}

TEST(QmWorldLyrics, ClockRewindRestartsAppearanceWithoutKeepingOldFade)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 5.0);
	State.Update(true, 1, Source(), 0, vec2(500, 600), 2.0);
	EXPECT_FALSE(State.Previous().m_Active);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
	EXPECT_FLOAT_EQ(WorldLyricVisual(State.Current(), 2.0).m_Alpha, 0.0f);
}

TEST(QmWorldLyrics, CreditLinesAreSkippedAndTheNextLyricUsesItsOwnScene)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(1000, "作曲：Tomas"), 2, vec2(100, 200), 0.0);
	EXPECT_FALSE(State.Current().m_Active);
	State.Update(true, 1, Source(2000, "歌词正文"), 2, vec2(500, 600), 1.0);
	EXPECT_EQ(State.Current().m_Anchor, vec2(500, 600));
	EXPECT_EQ(State.Current().m_aRows[0], "歌词正文");
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, AFollowingCreditFadesThePreviousLyricWithoutRenderingCredits)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(2000, "编曲 李四"), 0, vec2(500, 600), 1.0);
	EXPECT_FALSE(State.Current().m_Active);
	EXPECT_EQ(State.Previous().m_Original, "first");
	State.Update(true, 1, Source(2000, "编曲 李四"), 0, vec2(500, 600), 2.3);
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, WordTimingKeepsGapsAndLongNotesInsteadOfFinishingAfterOneAndAHalfSeconds)
{
	const auto Data = TimedLyrics();
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 1000), 0, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 0);
	State.Update(true, 1, TimedSource(Data, 2500), 0, vec2(100, 200), 1.5);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 1);
	State.Update(true, 1, TimedSource(Data, 4500), 0, vec2(100, 200), 3.5);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 2);
	State.Update(true, 1, TimedSource(Data, 6000), 0, vec2(100, 200), 5.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 3);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 2.5f);
	EXPECT_EQ(State.Current().m_Timing.m_WordStart, 2);
	EXPECT_EQ(State.Current().m_Timing.m_WordEnd, 4);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_WordProgress, 0.25f);
	State.Update(true, 1, TimedSource(Data, 9000), 0, vec2(100, 200), 8.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
	EXPECT_EQ(State.Current().m_aRows[0], "你好世界");
}

TEST(QmWorldLyrics, PausedPlaybackKeepsVisibleTextAndAnchor)
{
	const auto Data = TimedLyrics();
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 1500), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, TimedSource(Data, 1500), 0, vec2(800, 900), 20.0);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 0.5f);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 1);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, SeekingWithinTheSameLineUpdatesVisibleCharactersInBothDirections)
{
	const auto Data = TimedLyrics();
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 2500), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, TimedSource(Data, 9000), 0, vec2(500, 600), 0.1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
	State.Update(true, 1, TimedSource(Data, 2500), 0, vec2(500, 600), 0.2);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 1);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
}

TEST(QmWorldLyrics, MissingWordTimingUsesLineProgressAndMissingPlayheadShowsTheWholeLine)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(1000, "没有逐字时间"), 0, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 6);
	auto Data = TimedLyrics();
	State.Update(true, 1, TimedSource(Data, -1), 0, vec2(100, 200), 0.1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
	Data.m_Timeline.m_vLines[0].m_vWords.clear();
	State.Update(true, 1, TimedSource(Data, 4375), 0, vec2(100, 200), 0.2);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 1.5f);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 2);
}

TEST(QmWorldLyrics, LateWordTimingUpdatesTheCurrentLineWithoutRespawningIt)
{
	const auto Data = TimedLyrics();
	CWorldLyricsState State;
	State.Update(true, 1, Source(1000, "你好世界"), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, TimedSource(Data, 2500), 0, vec2(500, 600), 0.1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 1);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
	EXPECT_FALSE(State.Previous().m_Active);
}

TEST(QmWorldLyrics, TranslationWithoutWordTimingStaysFullyVisible)
{
	const auto Data = TimedLyrics();
	CWorldLyricsState State;
	auto Snapshot = TimedSource(Data, 2500);
	// 即使译文恰好是原文前缀，也不能套用原文词时间。
	Snapshot.m_Translation = "你好";
	State.Update(true, 1, Snapshot, 2, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 1), 2);
	State.Update(true, 1, Snapshot, 1, vec2(500, 600), 0.1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 2);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 200));
}

TEST(QmWorldLyrics, TranslationIdenticalToTheOriginalIsStillFullyVisibleInTranslationMode)
{
	const auto Data = TimedLyrics();
	auto Snapshot = TimedSource(Data, 1000);
	Snapshot.m_Translation = Snapshot.m_Original;
	CWorldLyricsState State;
	State.Update(true, 1, Snapshot, 1, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
}

TEST(QmWorldLyrics, ZeroDurationPunctuationAndSpacesKeepTheirCharacterPositions)
{
	auto Data = TimedLyrics();
	Data.m_Timeline.m_vLines[0] = {1000, 6000, "A, B(x)",
		{{1000, 2000, "A"}, {2000, 2000, ", "}, {4000, 6000, "B(x)"}}};
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 2000), 0, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 3);
	State.Update(true, 1, TimedSource(Data, 5000), 0, vec2(100, 200), 0.1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 5);
}

TEST(QmWorldLyrics, IncompleteWordTextFallsBackToTheWholeLine)
{
	auto Data = TimedLyrics();
	Data.m_Timeline.m_vLines[0].m_vWords.erase(Data.m_Timeline.m_vLines[0].m_vWords.begin());
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 1000), 0, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
}

TEST(QmWorldLyrics, TruncatedLongWordKeepsTheFullWordsTiming)
{
	auto Data = TimedLyrics();
	std::string Text;
	for(int Index = 0; Index < 600; ++Index)
		Text += "歌";
	Data.m_Timeline.m_vLines[0] = {1000, 11000, Text, {{1000, 11000, Text}}};
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 3500), 0, vec2(100, 200), 0.0);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 150);
	EXPECT_EQ(State.Current().m_aCharacterCounts[0], 341);
}

TEST(QmWorldLyrics, FadingPreviousLineKeepsItsLastPlaybackProgressWithoutBorrowingData)
{
	auto Data = TimedLyrics();
	CWorldLyricsState State;
	State.Update(true, 1, TimedSource(Data, 2500), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(11000, "next"), 0, vec2(500, 600), 0.1);
	Data = {};
	State.Update(true, 1, Source(11000, "next"), 0, vec2(500, 600), 0.8);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Previous(), 0), 1);
	EXPECT_EQ(WorldLyricVisibleCharacters(State.Current(), 0), 4);
}

TEST(QmWorldLyrics, LineOnlySnapshotWithoutTimelineUsesContinuousProgressWhenBoundsAreKnown)
{
	CWorldLyricsState State;
	auto Snapshot = Source(1000, "abcd");
	Snapshot.m_LineEndMs = 3000;
	Snapshot.m_PositionMs = 1625;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.0);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 1.25f);
	Snapshot.m_PositionMs = 2250;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.1);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 2.5f);
	Snapshot.m_PositionMs = 1250;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.2);
	EXPECT_FLOAT_EQ(State.Current().m_Timing.m_Characters, 0.5f);
}

TEST(QmWorldLyrics, FollowingAbsorbsCameraMovementAndLeavesTheFadingAnchorBehind)
{
	CWorldLyricsState State;
	SWorldLyricSettings Settings;
	Settings.m_Follow = true;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0, Settings);
	State.Update(true, 1, Source(), 0, vec2(200, 300), 0.1, Settings);
	EXPECT_GT(State.Current().m_Anchor.x, 100.0f);
	EXPECT_LT(State.Current().m_Anchor.x, 200.0f);
	State.Update(true, 1, Source(), 0, vec2(200, 300), 1.0, Settings);
	EXPECT_NEAR(State.Current().m_Anchor.x, 200.0f, 1.0f);
	const vec2 Settled = State.Current().m_Anchor;
	State.Update(true, 1, Source(2000, "next"), 0, vec2(500, 600), 1.1, Settings);
	State.Update(true, 1, Source(2000, "next"), 0, vec2(700, 800), 1.2, Settings);
	EXPECT_EQ(State.Previous().m_Anchor, Settled);
}

TEST(QmWorldLyrics, ManualOffsetsRepositionTheCurrentLineWithoutRestartingOrFollowingTheCamera)
{
	CWorldLyricsState State;
	SWorldLyricSettings Settings;
	Settings.m_Offset = vec2(0, -140);
	Settings.m_Zoom = 2.0f;
	State.Update(true, 1, Source(), 0, vec2(100, 500), 1.0, Settings);
	EXPECT_EQ(State.Current().m_Anchor, vec2(100, 220));
	const auto Serial = State.Current().m_Serial;
	Settings.m_Offset = vec2(-80, 45);
	State.Update(true, 1, Source(), 0, vec2(100, 500), 1.1, Settings);
	EXPECT_EQ(State.Current().m_Anchor, vec2(-60, 590));
	EXPECT_EQ(State.Current().m_Serial, Serial);
	Settings.m_Zoom = 1.0f;
	State.Update(true, 1, Source(), 0, vec2(400, 300), 1.2, Settings);
	EXPECT_EQ(State.Current().m_Anchor, vec2(-60, 590));
}

TEST(QmWorldLyrics, PlayerClearanceUsesWrappedHeightAndKeepsTheSameSideDuringDrift)
{
	CWorldLyricStack Stack;
	const CWorldLyricStack::TBounds Initial{{{{100, 200}, {320, 80}, 3}, {{100, 212}, {180, 40}, 2}, {{360, 200}, {80, 40}, 1}}};
	auto Bounds = Initial;
	Stack.Update(Bounds, 1.0, {{100, 200}, 48});
	EXPECT_FLOAT_EQ(Bounds[0].m_Center.y + 40, 152.0f);
	EXPECT_FLOAT_EQ(Bounds[1].m_Center.y - 20, 248.0f);
	EXPECT_EQ(Bounds[2].m_Center, Initial[2].m_Center);
	Bounds = Initial;
	Stack.Update(Bounds, 1.05, {{100, 198}, 48});
	EXPECT_LE(Bounds[0].m_Center.y + 40, 150.0f);
	Bounds = Initial;
	Stack.Update(Bounds, 1.1, {{100, 200}, 0});
	EXPECT_EQ(Bounds[0].m_Center, Initial[0].m_Center);
}

TEST(QmWorldLyrics, FadingLinesStackAboveEachOtherAfterAvoidingTheSamePlayer)
{
	CWorldLyricStack Stack;
	const CWorldLyricStack::TBounds Initial{{{{100, 200}, {240, 40}, 2}, {{100, 200}, {200, 40}, 1}}};
	auto Bounds = Initial;
	Stack.Update(Bounds, 1.0, {{100, 200}, 48});
	Bounds = Initial;
	Stack.Update(Bounds, 1.8, {{100, 200}, 48});
	EXPECT_LE(Bounds[0].m_Center.y + 20, 152.0f);
	EXPECT_LT(Bounds[1].m_Center.y + 20, Bounds[0].m_Center.y - 20);
}

TEST(QmWorldLyrics, MovingPastTheEdgeReleasesTheMapPosition)
{
	CWorldLyricStack Stack;
	const CWorldLyricStack::TBounds Initial{{{{100, 200}, {240, 40}, 1}}};
	auto Bounds = Initial;
	Stack.Update(Bounds, 1.0, {{230, 200}, 32});
	EXPECT_LT(Bounds[0].m_Center.y + 20, 200.0f);
	Bounds = Initial;
	Stack.Update(Bounds, 1.1, {{260, 200}, 32});
	EXPECT_EQ(Bounds[0].m_Center, Initial[0].m_Center);
}

TEST(QmWorldLyrics, NearbySpawnsAlternateTheirHorizontalOffset)
{
	CWorldLyricsState State;
	State.Update(true, 1, Source(), 0, vec2(100, 200), 0.0);
	State.Update(true, 1, Source(1100), 0, vec2(100, 200), 0.1);
	EXPECT_GT(State.Current().m_Stagger, 0.0f);
	State.Update(true, 1, Source(1200), 0, vec2(100, 200), 0.2);
	EXPECT_LT(State.Current().m_Stagger, 0.0f);
}

TEST(QmWorldLyrics, OverlappingWrappedLinesEaseApartUsingTheirMeasuredHeight)
{
	CWorldLyricStack Stack;
	const CWorldLyricStack::TBounds Bounds{{{{100, 200}, {320, 80}, 3}, {{104, 200}, {300, 90}, 2}, {{650, 200}, {100, 20}, 1}}};
	auto First = Bounds;
	Stack.Update(First, 1.0);
	auto Early = Bounds;
	Stack.Update(Early, 1.05);
	EXPECT_LT(Early[1].m_Center.y, 200.0f);
	EXPECT_GT(Early[1].m_Center.y, 115.0f);
	auto Settled = Bounds;
	Stack.Update(Settled, 1.7);
	EXPECT_LT(Settled[1].m_Center.y + 45.0f, Settled[0].m_Center.y - 40.0f);
	EXPECT_EQ(Settled[2].m_Center, Bounds[2].m_Center);
}

TEST(QmWorldLyrics, FourGradientPresetsGiveDistinctEndpointsAndInvalidValuesUseIceBlue)
{
	const auto Ice = WorldLyricPalette(0);
	EXPECT_EQ(Ice.m_Top, world_lyrics::TEXT);
	EXPECT_EQ(Ice.m_Bottom, Ice.m_Top);
	EXPECT_EQ(WorldLyricPalette(-1), Ice);
	EXPECT_EQ(WorldLyricPalette(5), Ice);
	for(int Preset = 1; Preset <= 4; ++Preset)
	{
		const auto Gradient = WorldLyricPalette(Preset);
		EXPECT_NE(Gradient.m_Top, Gradient.m_Bottom);
		EXPECT_EQ(WorldLyricPaletteColor(Gradient, -0.5f), Gradient.m_Top);
		EXPECT_EQ(WorldLyricPaletteColor(Gradient, 1.5f), Gradient.m_Bottom);
		for(int Prior = 0; Prior < Preset; ++Prior)
			EXPECT_NE(Gradient, WorldLyricPalette(Prior));
	}
	const auto Orange = WorldLyricPalette(1);
	const auto Mid = WorldLyricPaletteColor(Orange, 0.5f);
	EXPECT_GT(Mid.r, Mid.g);
	EXPECT_GT(Mid.g, Mid.b);
	EXPECT_GT(Mid.g, Orange.m_Bottom.g);
	EXPECT_LT(Mid.g, Orange.m_Top.g);
}

TEST(QmWorldLyrics, PaletteChangesCrossFadeBothGradientStopsFromTheCurrentColor)
{
	CWorldLyricsState State;
	const auto Snapshot = Source();
	SWorldLyricSettings Settings;
	Settings.m_Palette = WorldLyricPalette(1);
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.0, Settings);
	EXPECT_EQ(State.Palette(0.0), WorldLyricPalette(0));
	EXPECT_LT(State.Palette(0.3).m_Bottom.b, world_lyrics::TEXT.b);
	EXPECT_GT(State.Palette(0.3).m_Bottom.b, Settings.m_Palette.m_Bottom.b);
	const auto Mid = State.Palette(0.3);
	Settings.m_Palette = WorldLyricPalette(3);
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.3, Settings);
	EXPECT_EQ(State.Palette(0.3), Mid);
	EXPECT_FLOAT_EQ(State.Palette(1.0).m_Top.b, Settings.m_Palette.m_Top.b);
	EXPECT_FLOAT_EQ(State.Palette(1.0).m_Bottom.g, Settings.m_Palette.m_Bottom.g);
	EXPECT_FLOAT_EQ(State.Palette(1.0).m_Glow.r, Settings.m_Palette.m_Glow.r);
}

TEST(QmWorldLyrics, FirstLyricShowsSongHeadingUsingFieldFallbackAndDoesNotRestartOnEachLine)
{
	CWorldLyricsState State;
	SLyricsData Data;
	Data.m_Song.m_Title = "月光";
	auto Snapshot = Source(1000, "");
	Snapshot.m_pData = &Data;
	SWorldLyricSettings Settings;
	Settings.m_Effects = true;
	Settings.m_Title = "fallback";
	Settings.m_Artist = "歌手";
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 0.0, Settings);
	EXPECT_TRUE(State.Title().empty());
	Snapshot.m_Original = "first";
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 1.0, Settings);
	EXPECT_EQ(State.Title(), "月光 · 歌手");
	EXPECT_GT(State.TitleAlpha(2.0), State.TitleAlpha(3.8));
	Snapshot.m_LineStartMs += 500;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 3.8, Settings);
	EXPECT_FLOAT_EQ(State.TitleAlpha(4.0), 0.0f);
	++Snapshot.m_SongId;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 4.1, Settings);
	EXPECT_GT(State.TitleAlpha(4.5), 0.0f);
	Settings.m_Effects = false;
	State.Update(true, 1, Snapshot, 0, vec2(100, 200), 4.6, Settings);
	EXPECT_TRUE(State.Title().empty());
}
