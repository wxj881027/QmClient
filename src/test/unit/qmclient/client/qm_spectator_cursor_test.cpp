#include <game/client/components/qmclient/spectator_cursor.h>

#include <gtest/gtest.h>

#include <cmath>

TEST(SpectatorCursor, OnlyTheVisibleRemoteAimSuppliesAWorldTarget)
{
	const vec2 Target(1250, -40);
	SQmSpectatorCursorView View{false, true, false, true};
	EXPECT_FALSE(View.Select(Target));
	View.m_Following = true;
	EXPECT_FALSE(View.Select(Target));
	View.m_LocalCharacter = false;
	ASSERT_TRUE(View.Select(Target));
	EXPECT_EQ(*View.Select(Target), Target);
	EXPECT_FALSE(View.Select(std::nullopt));
	View.m_Following = false;
	EXPECT_FALSE(View.Select(Target));
	View.m_Playback = true;
	View.m_LocalCharacter = true;
	ASSERT_TRUE(View.Select(Target));
	EXPECT_EQ(*View.Select(Target), Target);
	View.m_Enabled = false;
	EXPECT_FALSE(View.Select(Target));
}

TEST(SpectatorCursor, ARepeatedTickCanCorrectAimWithoutDuplicateInterpolationTimes)
{
	CSpectatorCursorTrack Track;
	const vec2 Start(10, 50);
	const vec2 Updated(-90, 25);
	Track.Sample(0, 6, 100, Start, 0);
	Track.Sample(0, 6, 102, vec2(30, 90), 0);
	Track.Sample(0, 6, 102, Updated, 0.5);
	const vec2 Result = Track.Sample(0, 6, 106, Updated, 0.25);
	EXPECT_TRUE(std::isfinite(Result.x) && std::isfinite(Result.y));
	EXPECT_EQ(Result, Updated);
}

TEST(SpectatorCursor, HigherRenderRateCannotChangeTheInterpolationHistory)
{
	CSpectatorCursorTrack Fast;
	CSpectatorCursorTrack Slow;
	for(int Step = 0; Step < 80; ++Step)
	{
		const int Tick = 2000000000 + Step * 2;
		const vec2 Aim(Step * 6, Step * -9);
		const vec2 Once = Slow.Sample(0, 8, Tick, Aim, 1.5);
		for(int Frame = 0; Frame < 75; ++Frame)
			Fast.Sample(0, 8, Tick, Aim, Frame / 50.0);
		EXPECT_EQ(Fast.Sample(0, 8, Tick, Aim, 1.5), Once);
		if(Step >= 3)
		{
			EXPECT_NEAR(Once.x, (Step - 1.375f) * 6, 0.001f);
			EXPECT_NEAR(Once.y, (Step - 1.375f) * -9, 0.001f);
		}
	}
}

TEST(SpectatorCursor, OwnerConnectionRewindAndDisabledViewDiscardOldTargets)
{
	CSpectatorCursorTrack Track;
	Track.Sample(0, 4, 70, vec2(40, 50), 0);
	Track.Sample(0, 4, 72, vec2(20, 90), 0);
	EXPECT_EQ(Track.Sample(0, 7, 74, vec2(-10, 32), 0), vec2(-10, 32));
	EXPECT_EQ(Track.Sample(1, 7, 75, vec2(16, 28), 0), vec2(16, 28));
	EXPECT_EQ(Track.Sample(1, 7, 74, vec2(-3, 88), 0), vec2(-3, 88));
	Track.Clear();
	EXPECT_EQ(Track.Sample(1, 7, 74, vec2(8, 8), 0), vec2(8, 8));
}
