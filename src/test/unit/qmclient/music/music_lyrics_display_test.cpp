#include <game/client/components/qmclient/music_lyrics/music_lyrics_display.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

using namespace QmMusicLyrics;

namespace
{
	NeteaseLyrics::STimeline MainTimeline(std::initializer_list<int64_t> Starts)
	{
		NeteaseLyrics::STimeline Result;
		Result.m_HasTiming = true;
		for(const int64_t Start : Starts)
			Result.m_vLines.push_back({Start, -1, "main", {}});
		return Result;
	}
}

TEST(QmPlaybackLine, MatchesSourceTimingOnSeeksGapsAndEqualStarts)
{
	SLyricsData Data;
	Data.m_Timeline.m_HasTiming = true;
	Data.m_Timeline.m_vLines = {
		{1000, 1500, "first", {}}, {2000, 2300, "earlier", {}},
		{2000, 3000, "later", {}}, {4000, -1, "last", {}}};
	Data.m_vTranslations = {"one", "two", "three"};
	CPlaybackLine Line;
	for(const bool HoldGaps : {false, true})
	{
		for(const int64_t Position : {-1, 0, 1000, 1111, 1500, 1999, 2000, 2001, 3000, 5000, 2000, 1700, 1499, 5})
		{
			SCOPED_TRACE(Position);
			const auto Reference = HoldGaps ? NeteaseLyrics::SelectLatestStartedLine(Data.m_Timeline, Position) :
							NeteaseLyrics::SelectCurrentLine(Data.m_Timeline, Position);
			Line.Update(Data, Position, HoldGaps);
			const auto Snapshot = Line.Snapshot({7, 4, 0, true, &Data, {}, {}, -1, -1, Position});
			EXPECT_EQ(Snapshot.m_Original, Reference.m_pLine ? Reference.m_pLine->m_Text : "");
			EXPECT_EQ(Snapshot.m_Original, Line.Text(Data));
			EXPECT_EQ(Snapshot.m_Translation, TranslationAt(Data, Reference.m_Index));
			EXPECT_EQ(Snapshot.m_LineStartMs, Reference.m_pLine ? Reference.m_pLine->m_StartMs : -1);
			EXPECT_EQ(Snapshot.m_LineEndMs, Reference.m_pLine ? Reference.m_pLine->m_EndMs : -1);
			EXPECT_EQ(Snapshot.m_PositionMs, Position);
		}
	}
}

TEST(QmPlaybackLine, ReloadAndMissingPositionDoNotExposePreviousText)
{
	SLyricsData Data;
	Data.m_Timeline = MainTimeline({100, 200, 300});
	Data.m_vTranslations = {"first", "second", "third"};
	CPlaybackLine Line;
	Line.Update(Data, 320);
	const auto Hidden = Line.Snapshot({9, 1, 2, true, &Data}, false);
	EXPECT_TRUE(Hidden.m_Original.empty());
	EXPECT_TRUE(Hidden.m_Translation.empty());
	EXPECT_EQ(Hidden.m_LineStartMs, 300);

	Data.m_Timeline = MainTimeline({100, 400});
	Data.m_Timeline.m_vLines[0].m_Text = "reloaded";
	Line.Update(Data, 320);
	EXPECT_EQ(Line.Text(Data), "reloaded");
	Data.m_Timeline.m_vLines[0].m_Text = "replacement";
	Data.m_Timeline.m_vLines[1].m_StartMs = 320;
	Line.Update(Data, 320);
	EXPECT_EQ(Line.Snapshot({9, 2, 2, true, &Data}).m_Translation, "second");
	Data.m_Timeline.m_HasTiming = false;
	Line.Update(Data, 320);
	EXPECT_TRUE(Line.Text(Data).empty());
}

TEST(QmLyricsDisplayHold, SameWordsKeepChangingTimingLanguageAndTranslation)
{
	CLyricDisplayHold Hold;
	SSourceSnapshot Source{7, 2, 3, true, nullptr, "first", "translation", 2000, 3000, 2500};
	EXPECT_EQ(Hold.Resolve(1, Source, 0).m_Rows.m_aRows[0], "first");
	Source.m_PositionMs = 2750;
	const auto Bilingual = Hold.Resolve(1, Source, 2);
	EXPECT_FLOAT_EQ(Bilingual.m_Progress, 0.75f);
	EXPECT_EQ(Bilingual.m_Rows.m_Count, 2);
	EXPECT_EQ(Bilingual.m_Rows.m_aRows[1], "translation");
	Source.m_LineStartMs = 5000;
	Source.m_LineEndMs = 6000;
	Source.m_PositionMs = 5100;
	const auto Repeated = Hold.Resolve(1, Source, 1);
	EXPECT_FLOAT_EQ(Repeated.m_Progress, 0.1f);
	EXPECT_EQ(Repeated.m_Rows.m_aRows[0], "translation");
	Source.m_Translation = "other";
	EXPECT_EQ(Hold.Resolve(1, Source, 1).m_Rows.m_aRows[0], "other");
	Source.m_Active = false;
	Source.m_PositionMs = 4499;
	EXPECT_FALSE(Hold.Resolve(1, Source, 1).m_Active);
}

TEST(QmLyricsDisplay, OriginalModeKeepsOriginal)
{
	const auto Rows = DisplayRows("original", "译文", 0);
	ASSERT_EQ(Rows.m_Count, 1);
	EXPECT_EQ(Rows.m_aRows[0], "original");
}

TEST(QmLyricsDisplay, TranslationModeUsesCorrespondingTranslation)
{
	const auto Rows = DisplayRows("original", "译文", 1);
	ASSERT_EQ(Rows.m_Count, 1);
	EXPECT_EQ(Rows.m_aRows[0], "译文");
}

TEST(QmLyricsDisplay, MissingTranslationFallsBackToOriginalInBothModes)
{
	for(int Mode : {1, 2})
	{
		SCOPED_TRACE(Mode);
		const auto Rows = DisplayRows("original", "", Mode);
		ASSERT_EQ(Rows.m_Count, 1);
		EXPECT_EQ(Rows.m_aRows[0], "original");
	}
}

TEST(QmLyricsDisplay, BilingualModePlacesTranslationBelowOriginal)
{
	const auto Rows = DisplayRows("original", "译文", 2);
	ASSERT_EQ(Rows.m_Count, 2);
	EXPECT_EQ(Rows.m_aRows[0], "original");
	EXPECT_EQ(Rows.m_aRows[1], "译文");
}

TEST(QmLyricsDisplay, IdenticalTranslationDoesNotDuplicateTheLine)
{
	EXPECT_EQ(DisplayRows("same", "same", 2).m_Count, 1);
}

TEST(QmLyricsDisplay, MissingOriginalDoesNotDisplayAnUnpairedTranslation)
{
	EXPECT_EQ(DisplayRows("", "old translation", 2).m_Count, 0);
}

TEST(QmLyricsDisplay, BlankLinesDoNotCreateTextContainers)
{
	for(const char *pText : {" ", "\t\t", "　", " \t　"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(DisplayRows(pText, "", 0).m_Count, 0);
		EXPECT_EQ(DisplayRows(pText, "translation", 1).m_Count, 0);
		EXPECT_EQ(DisplayRows("normal lyric", pText, 2).m_Count, 1);
	}
}

TEST(QmLyricsDisplay, MissingTranslationIndexReturnsEmpty)
{
	SLyricsData Data;
	Data.m_vTranslations = {"first"};
	EXPECT_TRUE(TranslationAt(Data, -1).empty());
	EXPECT_EQ(TranslationAt(Data, 0), "first");
	EXPECT_TRUE(TranslationAt(Data, 1).empty());
}

TEST(QmLyricsDisplay, IndependentTranslationTrackAlignsByTimestamp)
{
	SLyricsData Data;
	ASSERT_TRUE(NeteaseLyrics::ParseLrc("[00:01.00]one\n[00:03.00]two\n[00:05.00]three", &Data.m_Timeline));
	AlignTranslations(Data.m_Timeline, "[00:03.12]二\n[00:01.00]一\n[00:07.00]不匹配", &Data.m_vTranslations);
	ASSERT_EQ(Data.m_vTranslations.size(), 3u);
	EXPECT_EQ(Data.m_vTranslations[0], "一");
	EXPECT_EQ(Data.m_vTranslations[1], "二");
	EXPECT_TRUE(Data.m_vTranslations[2].empty());
}

TEST(QmLyricsDisplay, InvalidTranslationTrackClearsPreviousTranslations)
{
	SLyricsData Data;
	Data.m_vTranslations = {"old"};
	AlignTranslations(Data.m_Timeline, "invalid", &Data.m_vTranslations);
	EXPECT_TRUE(Data.m_vTranslations.empty());
}

TEST(QmLyricsDisplay, NearestTranslationGroupsPreserveUnsortedMainOrder)
{
	const auto Main = MainTimeline({3120, 900, 2080, 2880, 5000, 1960});
	std::vector<std::string> Translations;
	AlignTranslations(Main, "[00:03.000]three\n[00:01.000]one\n[00:02.000]two", &Translations);
	const std::vector<std::string> Expected{"three", "one", "two", "three", "", "two"};
	EXPECT_EQ(Translations, Expected);
}

TEST(QmLyricsDisplay, EqualDistancesAndDuplicateGroupsKeepTheFirstStableTranslation)
{
	const auto Main = MainTimeline({1100, 1200, 1250, 1050, 1150, 950, 1000});
	std::vector<std::string> Translations;
	AlignTranslations(Main, "[00:01.200]later-first\n[00:01.000]earlier-first\n[00:01.200]later-second\n[00:01.000]earlier-second", &Translations);
	const std::vector<std::string> Expected{"earlier-first", "later-first", "later-first", "earlier-first", "later-first", "earlier-first", "earlier-first"};
	EXPECT_EQ(Translations, Expected);
}

TEST(QmLyricsDisplay, TranslationToleranceIncludesBoth150MillisecondEdges)
{
	const auto Main = MainTimeline({849, 850, 851, 1000, 1149, 1150, 1151});
	std::vector<std::string> Translations;
	AlignTranslations(Main, "[00:01.000]translated", &Translations);
	const std::vector<std::string> Expected{"", "translated", "translated", "translated", "translated", "translated", ""};
	EXPECT_EQ(Translations, Expected);
}

TEST(QmLyricsDisplay, ExtremeMainTimestampsDoNotWrapIntoTheTranslationTolerance)
{
	constexpr int64_t Lowest = std::numeric_limits<int64_t>::min();
	constexpr int64_t Highest = std::numeric_limits<int64_t>::max();
	const auto Main = MainTimeline({Lowest, Lowest + 150, Highest - 151, Highest - 150, Highest - 1, Highest});
	std::vector<std::string> Translations;
	AlignTranslations(Main, "[153722867280912:55.807]maximum", &Translations);
	const std::vector<std::string> Expected{"", "", "", "maximum", "maximum", "maximum"};
	EXPECT_EQ(Translations, Expected);
}

TEST(QmLyricsDisplay, RepeatedAlignmentClearsOldResultsForMissingOrInvalidTracks)
{
	const auto Main = MainTimeline({2000, 1000});
	std::vector<std::string> Translations;
	const char *apUnavailableTracks[] = {"", "invalid", "[ti:metadata only]", "\xff"};
	for(const char *pTrack : apUnavailableTracks)
	{
		SCOPED_TRACE(pTrack);
		AlignTranslations(Main, "[00:01.000]one\n[00:02.000]two", &Translations);
		const std::vector<std::string> Expected{"two", "one"};
		ASSERT_EQ(Translations, Expected);
		AlignTranslations(Main, pTrack, &Translations);
		EXPECT_TRUE(Translations.empty());
	}
}

TEST(QmLyricsDisplay, CreditsDoNotAppearInAnyLanguageMode)
{
	for(const char *pText : {"作曲：Tomas", "作词: 张三", "【編曲】 李四", "Produced by Someone", "混音 / Alice"})
	{
		SCOPED_TRACE(pText);
		for(int Language = 0; Language < 3; ++Language)
			EXPECT_EQ(DisplayRows(pText, "translated credits", Language).m_Count, 0);
	}
}

TEST(QmLyricsDisplay, NormalLyricsWithColonsOrCreditWordsRemainVisible)
{
	for(const char *pText : {"我想为你作词", "录音机里的旧旋律", "Music brings us together", "角色：歌词"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(DisplayRows(pText, "", 0).m_aRows[0], pText);
	}
}

TEST(QmLyricsDisplay, TranslationCreditFallsBackToTheOriginal)
{
	EXPECT_EQ(DisplayRows("normal lyric", "作曲：某某", 1).m_aRows[0], "normal lyric");
	EXPECT_EQ(DisplayRows("normal lyric", "作曲：某某", 2).m_Count, 1);
}

TEST(QmLyricsDisplay, CreditClassifierRespectsStringViewBounds)
{
	const std::string Text = "作曲家在写歌";
	EXPECT_TRUE(IsLyricCredit(std::string_view(Text.data(), std::string_view("作曲").size())));
	EXPECT_FALSE(IsLyricCredit(Text));
	EXPECT_FALSE(IsLyricCredit({}));
}

TEST(QmLyricProgress, TimestampProgressClampsBeforeAndAfterTheLine)
{
	SSourceSnapshot Source{42, 1, 100, true, nullptr, "lyric", "", 1000, 5000, 3000};
	EXPECT_FLOAT_EQ(LyricProgress(Source), 0.5f);
	Source.m_PositionMs = 500;
	EXPECT_FLOAT_EQ(LyricProgress(Source), 0.0f);
	Source.m_PositionMs = 6000;
	EXPECT_FLOAT_EQ(LyricProgress(Source), 1.0f);
}

TEST(QmLyricProgress, PauseAndSeekFollowTheReportedPlaybackPosition)
{
	SSourceSnapshot Source{42, 1, 100, true, nullptr, "lyric", "", 1000, 5000, 4000};
	const float Paused = LyricProgress(Source);
	EXPECT_FLOAT_EQ(LyricProgress(Source), Paused);
	Source.m_PositionMs = 2000;
	EXPECT_FLOAT_EQ(LyricProgress(Source), 0.25f);
	EXPECT_LT(LyricProgress(Source), Paused);
}

TEST(QmLyricProgress, NextTimestampSuppliesAMissingEnd)
{
	SLyricsData Data;
	ASSERT_TRUE(NeteaseLyrics::ParseLrc("[00:01]first\n[00:05]second", &Data.m_Timeline));
	SSourceSnapshot Source{42, 1, 100, true, &Data, "first", "", 1000, -1, 3000};
	EXPECT_FLOAT_EQ(LyricProgress(Source), 0.5f);
	Source.m_LineStartMs = 5000;
	EXPECT_FLOAT_EQ(LyricProgress(Source), -1.0f);
}

TEST(QmLyricProgress, UnknownPositionOrMissingTimingDoesNotInventProgress)
{
	SSourceSnapshot Source{42, 1, 100, true, nullptr, "lyric", "", 1000, 5000, -1};
	EXPECT_FLOAT_EQ(LyricProgress(Source), -1.0f);
	Source.m_PositionMs = 3000;
	Source.m_LineEndMs = -1;
	EXPECT_FLOAT_EQ(LyricProgress(Source), -1.0f);
	Source.m_LineEndMs = 5000;
	Source.m_Active = false;
	EXPECT_FLOAT_EQ(LyricProgress(Source), -1.0f);
}

TEST(QmLyricsDisplayHold, TimedInterludeSkipsBlankMarkersAndCreditsUntilNextLyric)
{
	SLyricsData Data;
	Data.m_Timeline.m_HasTiming = true;
	Data.m_Timeline.m_vLines = {{1000, 3000, "first", {}}, {90000, -1, " ", {}},
		{95000, -1, "Produced by Someone", {}}, {100000, 102000, "next", {}}};
	Data.m_vTranslations = {"translation"};
	CLyricDisplayHold Hold;
	SSourceSnapshot Source{1, 0, 0, false, &Data};
	Source.m_PositionMs = 0;
	EXPECT_FALSE(Hold.Resolve(1, Source, 0).m_Active);
	for(int64_t Position : {3000, 89999, 90000, 95999, 99999})
	{
		Source.m_PositionMs = Position;
		const auto Frame = Hold.Resolve(1, Source, 0);
		ASSERT_TRUE(Frame.m_Active);
		EXPECT_EQ(Frame.m_Rows.m_aRows[0], "first");
		EXPECT_FLOAT_EQ(Frame.m_Progress, 1.0f);
	}
	EXPECT_EQ(Hold.Resolve(1, Source, 1).m_Rows.m_aRows[0], "translation");
	Source = {1, 0, 0, true, &Data, "next", {}, 100000, 102000, 100000};
	const auto Next = Hold.Resolve(1, Source, 0);
	EXPECT_EQ(Next.m_Rows.m_aRows[0], "next");
	EXPECT_FLOAT_EQ(Next.m_Progress, 0.0f);
	Source.m_PositionMs = 0;
	Source.m_Active = false;
	EXPECT_FALSE(Hold.Resolve(1, Source, 0).m_Active);
	Source.m_pData = nullptr;
	Source.m_PositionMs = -1;
	EXPECT_FALSE(Hold.Resolve(1, Source, 0).m_Active);
}

TEST(QmLyricsDisplayHold, LiveInterludeRespectsSongIdentityStopAndSeekTolerance)
{
	CLyricDisplayHold Hold;
	SSourceSnapshot Live{7, 2, 3, true, nullptr, "first", "translation", 2000, 3000, 2500};
	auto Gap = Live;
	Gap.m_Active = false;
	Gap.m_Original = {};
	Hold.Resolve(1, Live, 0);
	Gap.m_PositionMs = 1499;
	EXPECT_FALSE(Hold.Resolve(1, Gap, 0).m_Active);
	Gap.m_PositionMs = 1500;
	EXPECT_EQ(Hold.Resolve(1, Gap, 1).m_Rows.m_aRows[0], "translation");
	for(int Change = 0; Change < 5; ++Change)
	{
		Hold.Resolve(1, Live, 0);
		auto Other = Gap;
		if(Change == 0)
			++Other.m_SongId;
		if(Change == 1)
			++Other.m_Generation;
		if(Change == 2)
			++Other.m_ProducerPid;
		if(Change == 3)
			Other.m_SongId = 0;
		EXPECT_FALSE(Hold.Resolve(Change == 4 ? 2 : 1, Other, 0).m_Active);
		EXPECT_FALSE(Hold.Resolve(1, Gap, 0).m_Active);
	}
}
