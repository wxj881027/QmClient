#include <game/client/components/hud.h>
#include <game/client/components/hud_media_island_logic.h>

#include <gtest/gtest.h>

namespace
{
	struct SPlaybackSource
	{
		int m_Reads = 0;
		bool m_Available = true;
		bool m_Playing = true;

		bool GetStateSnapshot(CSystemMediaControls::SState &State)
		{
			++m_Reads;
			State.m_Playing = m_Available && m_Playing;
			return m_Available;
		}
	};
}

TEST(QmHudMediaIslandContent, OnlyTheFrameThatDrewTheIslandReportsItRunning)
{
	SHudMediaIslandFrameCache Cache;
	EXPECT_FALSE(Cache.IslandRendered(0));
	ASSERT_TRUE(Cache.BeginFrame(0));
	EXPECT_FALSE(Cache.IslandRendered(0));
	Cache.MarkIslandRendered();
	EXPECT_TRUE(Cache.IslandRendered(0));
	EXPECT_FALSE(Cache.IslandRendered(1));
	ASSERT_TRUE(Cache.BeginFrame(1));
	EXPECT_FALSE(Cache.IslandRendered(1));
	Cache.MarkIslandRendered();
	Cache.Reset();
	EXPECT_FALSE(Cache.IslandRendered(1));
}

TEST(QmHudMediaIslandContent, DetachedLyricsReadPlaybackOnlyWhenNeededAndNeverEnableMetadata)
{
	SHudMediaIslandFrameCache Cache;
	SPlaybackSource Media;
	ASSERT_TRUE(Cache.BeginFrame(0));
	Cache.ReadMedia(false, Media);
	EXPECT_EQ(Media.m_Reads, 0);
	EXPECT_FALSE(Cache.PlayingForLyrics(false, Media));
	EXPECT_EQ(Media.m_Reads, 0);
	EXPECT_TRUE(Cache.PlayingForLyrics(true, Media));
	EXPECT_FALSE(Cache.BeginFrame(0));
	EXPECT_TRUE(Cache.PlayingForLyrics(true, Media));
	EXPECT_EQ(Media.m_Reads, 1);
	EXPECT_FALSE(Cache.m_HasMediaState);
}

TEST(QmHudMediaIslandContent, MetadataAndLyricsShareEvenAnUnavailableSessionUntilTheNextFrame)
{
	SHudMediaIslandFrameCache Cache;
	SPlaybackSource Media;
	Media.m_Available = false;
	ASSERT_TRUE(Cache.BeginFrame(1));
	Cache.ReadMedia(true, Media);
	Media.m_Available = true;
	EXPECT_FALSE(Cache.PlayingForLyrics(true, Media));
	EXPECT_EQ(Media.m_Reads, 1);
	EXPECT_FALSE(Cache.m_HasMediaState);

	ASSERT_TRUE(Cache.BeginFrame(2));
	Cache.ReadMedia(true, Media);
	EXPECT_TRUE(Cache.m_HasMediaState);
	EXPECT_TRUE(Cache.PlayingForLyrics(true, Media));
	EXPECT_EQ(Media.m_Reads, 2);
	Cache.Reset();
	Media.m_Playing = false;
	ASSERT_TRUE(Cache.BeginFrame(2));
	EXPECT_FALSE(Cache.PlayingForLyrics(true, Media));
	EXPECT_EQ(Media.m_Reads, 3);
}

TEST(QmHudMediaIslandContent, EmbeddedLyricsKeepInterludesAndLeaveNoRowsWhenDisabledOrDetached)
{
	SHudMediaIslandFrameCache Cache;
	struct SLyrics
	{
		bool m_Active;
		int m_RowCount;
	};
	int Reads = 0;
	SLyrics Lyrics{true, 2};
	const auto ReadLyrics = [&]() -> const SLyrics & {
		++Reads;
		return Lyrics;
	};

	ASSERT_TRUE(Cache.BeginFrame(1));
	Cache.ReadInlineLyrics(true, false, ReadLyrics);
	EXPECT_TRUE(Cache.HasInlineLyrics());
	EXPECT_EQ(Cache.m_LyricsRowCount, 2);
	Lyrics.m_RowCount = 0;
	ASSERT_TRUE(Cache.BeginFrame(2));
	Cache.ReadInlineLyrics(true, false, ReadLyrics);
	EXPECT_TRUE(Cache.HasInlineLyrics());
	EXPECT_EQ(Cache.m_LyricsRowCount, 0);
	ASSERT_TRUE(Cache.BeginFrame(3));
	Cache.ReadInlineLyrics(true, true, ReadLyrics);
	EXPECT_FALSE(Cache.HasInlineLyrics());
	ASSERT_TRUE(Cache.BeginFrame(4));
	Cache.ReadInlineLyrics(false, false, ReadLyrics);
	EXPECT_FALSE(Cache.HasInlineLyrics());
	EXPECT_EQ(Reads, 2);
}

TEST(QmHudMediaIslandVisibility, DisabledIslandClearsVisibleAreaAndHudAvoidance)
{
	// 关闭总开关后，即使缓存、换位切片与投票都处于可见状态，也不能显示灵动岛。
	EXPECT_FALSE(QmHudMediaIslandVisible(false, true, true, true));
	EXPECT_FALSE(QmHudMediaIslandVisible(false, true, false, false));
	EXPECT_FALSE(QmHudMediaIslandVisible(false, false, false, false));
	// 开启时任一可见来源都会占用空间。
	EXPECT_TRUE(QmHudMediaIslandVisible(true, true, false, false));
	EXPECT_TRUE(QmHudMediaIslandVisible(true, false, true, false));
	EXPECT_TRUE(QmHudMediaIslandVisible(true, false, false, true));
	EXPECT_FALSE(QmHudMediaIslandVisible(true, false, false, false));

	// 关闭后 HUD 避让区域归零，开启时保留计算出的右边界。
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(false, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(false, 240.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(true, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(true, 240.0f), 240.0f);
}

TEST(QmHudMediaIslandVisibility, InactiveFramesSkipContentAndOnlyHideAnExistingIsland)
{
	using EAction = EHudMediaIslandFrameAction;
	int Reads = 0;
	const auto HasContent = [&] {
		++Reads;
		return true;
	};
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, true, false, HasContent), EAction::IDLE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, true, true, HasContent), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, false, true, HasContent), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, false, HasContent), EAction::IDLE);
	EXPECT_EQ(Reads, 0);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, false, HasContent), EAction::RENDER);
	EXPECT_EQ(Reads, 1);
}

TEST(QmHudMediaIslandVisibility, HidingTheHudKeepsAnExistingIslandUntilItsContentDisappears)
{
	using EAction = EHudMediaIslandFrameAction;
	const auto Visible = [] { return true; };
	const auto Empty = [] { return false; };
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, true, Visible), EAction::IDLE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, true, Visible), EAction::RENDER);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, true, Empty), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, true, Empty), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, false, Empty), EAction::IDLE);
}
