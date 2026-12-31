#include <engine/client/video_frame_time.h>

#include <gtest/gtest.h>

#include <cstdint>

namespace
{
	// 模拟 NextAudioFrameTimeline 逐帧推进，观察跨帧累计后的时间轴总量。
	void AdvanceFrames(int64_t &Samples, uint64_t &Remainder, int SampleRate, int FPS, int Frames)
	{
		for(int Frame = 0; Frame < Frames; ++Frame)
			AdvanceVideoTimeline(Samples, Remainder, SampleRate, FPS);
	}
}

TEST(VideoAudioTimeline, IntegerFrameRateAddsExactSamples)
{
	int64_t Samples = 0;
	uint64_t Remainder = 0;
	AdvanceFrames(Samples, Remainder, 48000, 60, 60);
	EXPECT_EQ(Samples, 48000);
	EXPECT_EQ(Remainder, 0u);
}

// 48 kHz/144 FPS 每帧 333.33 样本；整帧截断会让一小时录像的音频少 3.6 秒。
TEST(VideoAudioTimeline, FractionalFrameRateKeepsLongRecordingInSync)
{
	int64_t Samples = 0;
	uint64_t Remainder = 0;
	AdvanceFrames(Samples, Remainder, 48000, 144, 144 * 3600);
	EXPECT_EQ(Samples, 48000 * 3600);
	EXPECT_EQ(Remainder, 0u);
}

// 逐秒观察 59 FPS 的余数，验证余数跨帧保留且每满一秒恰好归零。
TEST(VideoAudioTimeline, RemainderCarriesAcrossSecondsAtOddFrameRate)
{
	int64_t Samples = 0;
	uint64_t Remainder = 0;
	for(int Second = 0; Second < 3600; ++Second)
	{
		AdvanceFrames(Samples, Remainder, 48000, 59, 59);
		EXPECT_EQ(Remainder, 0u);
	}
	EXPECT_EQ(Samples, 48000 * 3600);
}

TEST(VideoAudioTimeline, InvalidFrameRateDoesNotMutateState)
{
	int64_t Samples = 17;
	uint64_t Remainder = 5;
	AdvanceVideoTimeline(Samples, Remainder, 48000, 0);
	EXPECT_EQ(Samples, 17);
	EXPECT_EQ(Remainder, 5u);
	AdvanceVideoTimeline(Samples, Remainder, 0, 60);
	EXPECT_EQ(Samples, 17);
	EXPECT_EQ(Remainder, 5u);
}

TEST(VideoAudioTimeline, VideoTimeAndAudioSamplesReachTheSameFrameWithoutDrift)
{
	constexpr int64_t Second = 1000000000;
	constexpr int64_t Start = 43200 * Second;
	int64_t Time = Start;
	int64_t Audio = 0;
	uint64_t TimeRemainder = 0;
	uint64_t SampleRemainder = 0;
	constexpr int Fps = 144;
	constexpr int Rate = 44100;
	for(int Frame = 1; Frame <= Fps * 11; ++Frame)
	{
		AdvanceVideoTimeline(Time, TimeRemainder, Second, Fps);
		AdvanceVideoTimeline(Audio, SampleRemainder, Rate, Fps);
		ASSERT_EQ(Time - Start, Frame * Second / Fps);
		ASSERT_EQ(Audio, Frame * Rate / Fps);
	}
	EXPECT_EQ(TimeRemainder + SampleRemainder, 0u);
}
