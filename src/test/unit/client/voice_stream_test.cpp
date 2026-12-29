#include <game/client/components/qmclient/voice/voice_stream.h>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <future>
#include <thread>

using VoiceUtils::CVoiceCaptureBuffer;
using VoiceUtils::CVoiceJitterBuffer;
using VoiceUtils::CVoicePlaybackQueue;

namespace
{
	struct SCaptureSource
	{
		int m_Bytes = 0;
		int m_Reads = 0;
		int m_FailRead = 0;
		int16_t m_Value = 1;

		int Available() const { return m_Bytes; }
		bool Read(int16_t *pPcm)
		{
			++m_Reads;
			if(m_Reads == m_FailRead || m_Bytes < CVoiceCaptureBuffer::FRAME_BYTES)
				return false;
			m_Bytes -= CVoiceCaptureBuffer::FRAME_BYTES;
			pPcm[0] = m_Value++;
			return true;
		}
		void Clear() { m_Bytes = 0; }
	};

	bool WritePair(CVoicePlaybackQueue &Queue, int16_t Value)
	{
		return Queue.TryWrite(1.0f, 1.0f, [Value](int16_t *pPcm) {
			pPcm[0] = Value;
			pPcm[1] = static_cast<int16_t>(-Value);
			return 2;
		});
	}

	bool PushByte(CVoiceJitterBuffer &Jitter, uint16_t Seq, uint8_t Value)
	{
		return Jitter.Push(Seq, {&Value, 1}, 0.5f, 1.5f);
	}
}

TEST(VoiceCaptureBuffer, NormalCallbackLeavesConversionForWorkerAndRetainsPartialFrame)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Source;
	Source.m_Bytes = Buffer.FRAME_BYTES / 2;
	Buffer.OnInput(Source);
	EXPECT_FALSE(Buffer.Ready());
	Source.m_Bytes += Buffer.FRAME_BYTES;
	Buffer.OnInput(Source);
	EXPECT_TRUE(Buffer.Ready());
	EXPECT_EQ(Source.m_Reads, 0);
	const auto Frames = Buffer.Take(Source, false);
	ASSERT_EQ(Frames.size(), 1u);
	EXPECT_EQ(Frames[0][0], 1);
	EXPECT_EQ(Source.Available(), Buffer.FRAME_BYTES / 2);
	EXPECT_FALSE(Buffer.Ready());
}

TEST(VoiceCaptureBuffer, DelayedWorkerKeepsFirstThreeFramesAndBoundsFurtherBacklog)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Source;
	Source.m_Bytes = Buffer.FRAME_BYTES * 7;
	Buffer.OnInput(Source);
	EXPECT_EQ(Source.Available(), 0);
	EXPECT_TRUE(Buffer.Ready());
	for(int i = 0; i < 12; ++i)
	{
		Source.m_Bytes += Buffer.FRAME_BYTES;
		Buffer.OnInput(Source);
		EXPECT_EQ(Source.Available(), 0);
	}
	EXPECT_EQ(Source.m_Reads, 3);
	const auto Frames = Buffer.Take(Source, false);
	ASSERT_EQ(Frames.size(), 3u);
	EXPECT_EQ(Frames[0][0], 1);
	EXPECT_EQ(Frames[1][0], 2);
	EXPECT_EQ(Frames[2][0], 3);
	EXPECT_FALSE(Buffer.Ready());
}

TEST(VoiceCaptureBuffer, NewBurstCannotOverwriteBatchBeingEncoded)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Source;
	Source.m_Bytes = Buffer.FRAME_BYTES;
	Buffer.OnInput(Source);
	const auto Encoding = Buffer.Take(Source, false);
	ASSERT_EQ(Encoding.size(), 1u);
	Source.m_Bytes = Buffer.FRAME_BYTES * 4;
	Buffer.OnInput(Source);
	EXPECT_EQ(Encoding[0][0], 1);
	const auto Next = Buffer.Take(Source, false);
	ASSERT_EQ(Next.size(), 3u);
	EXPECT_EQ(Next[0][0], 2);
}

TEST(VoiceCaptureBuffer, MeterOnlyDoesNotCarryIdlePartialSamplesIntoNextTransmission)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Source;
	Source.m_Bytes = Buffer.FRAME_BYTES + 2;
	Buffer.OnInput(Source);
	EXPECT_EQ(Buffer.Take(Source, true).size(), 1u);
	EXPECT_EQ(Source.Available(), 0);
	Source.m_Bytes += Buffer.FRAME_BYTES - 2;
	Buffer.OnInput(Source);
	EXPECT_FALSE(Buffer.Ready());
}

TEST(VoiceCaptureBuffer, ShortReadPublishesOnlyCompletedFramesAndFlushesTheRemainder)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Source;
	Source.m_Bytes = Buffer.FRAME_BYTES * 3;
	Source.m_FailRead = 2;
	Buffer.OnInput(Source);
	const auto Frames = Buffer.Take(Source, false);
	ASSERT_EQ(Frames.size(), 1u);
	EXPECT_EQ(Frames[0][0], 1);
	EXPECT_EQ(Source.Available(), 0);
}

TEST(VoiceCaptureBuffer, DeviceResetDropsStagedFramesBeforeNextRecording)
{
	CVoiceCaptureBuffer Buffer;
	SCaptureSource Old;
	Old.m_Bytes = Buffer.FRAME_BYTES * 8;
	Buffer.OnInput(Old);
	ASSERT_TRUE(Buffer.Ready());
	Buffer.Reset();
	EXPECT_FALSE(Buffer.Ready());
	SCaptureSource Next;
	Next.m_Value = 99;
	Next.m_Bytes = Buffer.FRAME_BYTES;
	Buffer.OnInput(Next);
	const auto Frames = Buffer.Take(Next, false);
	ASSERT_EQ(Frames.size(), 1u);
	EXPECT_EQ(Frames[0][0], 99);
}

TEST(VoicePlaybackQueue, RejectsFailedAndOversizedDecodesWithoutPublishingSamples)
{
	CVoicePlaybackQueue Queue;
	for(int Count : {-1, 0, VOICE_FRAME_SAMPLES + 1})
	{
		EXPECT_FALSE(Queue.TryWrite(1.0f, 1.0f, [Count](int16_t *pPcm) {
			pPcm[0] = 123;
			return Count;
		}));
	}
	EXPECT_EQ(Queue.Queued(), 0u);
	ASSERT_TRUE(WritePair(Queue, 17));
	std::array<int32_t, 3> aMix = {0, 0, 42};
	Queue.MixInto(aMix, 1);
	EXPECT_EQ(aMix, (std::array<int32_t, 3>{17, -17, 42}));
}

TEST(VoicePlaybackQueue, StereoCallbackResumesPartialFrameAndAppliesEachFramesGains)
{
	CVoicePlaybackQueue Queue;
	ASSERT_TRUE(Queue.TryWrite(0.5f, 1.25f, [](int16_t *pPcm) {
		pPcm[0] = 3;
		pPcm[1] = -5;
		pPcm[2] = 7;
		return 3;
	}));
	ASSERT_TRUE(WritePair(Queue, 10));
	std::array<int32_t, 4> aFirst{};
	Queue.MixInto(aFirst, 2);
	EXPECT_EQ(aFirst, (std::array<int32_t, 4>{1, 3, -2, -6}));
	EXPECT_EQ(Queue.Queued(), 2u);
	std::array<int32_t, 8> aRest{};
	Queue.MixInto(aRest, 2);
	EXPECT_EQ(aRest, (std::array<int32_t, 8>{3, 8, 10, 10, -10, -10, 0, 0}));
	EXPECT_EQ(Queue.Queued(), 0u);
}

TEST(VoicePlaybackQueue, MonoMixTruncatesEachVoiceAndKeepsWideSumUntilOutput)
{
	CVoicePlaybackQueue A;
	CVoicePlaybackQueue B;
	const auto Fill = [](int16_t *pPcm) {
		pPcm[0] = -3;
		pPcm[1] = 30000;
		return 2;
	};
	ASSERT_TRUE(A.TryWrite(0.0f, 1.0f, Fill));
	ASSERT_TRUE(B.TryWrite(1.0f, 2.0f, Fill));
	std::array<int32_t, 2> aMix{};
	A.MixInto(aMix, 1);
	B.MixInto(aMix, 1);
	EXPECT_EQ(aMix, (std::array<int32_t, 2>{-5, 60000}));
}

TEST(VoicePlaybackQueue, FullQueueRetainsPartialFrameAndDoesNotAdvanceDecoder)
{
	CVoicePlaybackQueue Queue;
	for(int16_t i = 1; i <= static_cast<int16_t>(Queue.CAPACITY); ++i)
		ASSERT_TRUE(WritePair(Queue, i));
	std::array<int32_t, 1> aFirst{};
	Queue.MixInto(aFirst, 1);
	int Calls = 0;
	EXPECT_FALSE(Queue.TryWrite(1.0f, 1.0f, [&](int16_t *) { return ++Calls; }));
	EXPECT_EQ(Calls, 0);
	std::array<int32_t, 1> aLast{};
	Queue.MixInto(aLast, 1);
	EXPECT_EQ(aLast[0], -1);
	for(int16_t i = 2; i <= 64; ++i)
	{
		ASSERT_TRUE(WritePair(Queue, static_cast<int16_t>(i + Queue.CAPACITY - 1)));
		std::array<int32_t, 2> aMix{};
		Queue.MixInto(aMix, 1);
		EXPECT_EQ(aMix[0], i);
		EXPECT_EQ(aMix[1], -i);
	}
}

TEST(VoicePlaybackQueue, LocalMonitorOverflowDropsOnlyOldestRemainingSamples)
{
	CVoicePlaybackQueue Queue;
	for(int16_t i = 1; i <= static_cast<int16_t>(Queue.CAPACITY); ++i)
		ASSERT_TRUE(WritePair(Queue, i));
	std::array<int32_t, 1> aFirst{};
	Queue.MixInto(aFirst, 1);
	Queue.DropOldestIfFullExclusive();
	Queue.DropOldestIfFullExclusive();
	ASSERT_TRUE(WritePair(Queue, 100));
	std::array<int32_t, 2 * CVoicePlaybackQueue::CAPACITY> aMix{};
	Queue.MixInto(aMix, 1);
	EXPECT_EQ(aMix.front(), 2);
	EXPECT_EQ(aMix.back(), -100);
	EXPECT_EQ(Queue.Queued(), 0u);
}

TEST(VoicePlaybackQueue, ResetDiscardsBothPartialAndPendingFrames)
{
	CVoicePlaybackQueue Queue;
	ASSERT_TRUE(WritePair(Queue, 10));
	ASSERT_TRUE(WritePair(Queue, 20));
	std::array<int32_t, 1> aFirst{};
	Queue.MixInto(aFirst, 1);
	Queue.ClearExclusive();
	ASSERT_TRUE(WritePair(Queue, 30));
	std::array<int32_t, 4> aMix{};
	Queue.MixInto(aMix, 1);
	EXPECT_EQ(aMix, (std::array<int32_t, 4>{30, -30, 0, 0}));
}

TEST(VoicePlaybackQueue, CallbackConsumesPublishedFrameWhileNextDecodeIsIncomplete)
{
	using namespace std::chrono_literals;
	CVoicePlaybackQueue Queue;
	ASSERT_TRUE(WritePair(Queue, 9));
	std::promise<void> Started;
	std::promise<void> Resume;
	auto Ready = Started.get_future();
	auto Proceed = Resume.get_future();
	bool Published = false;
	std::thread Writer([&] {
		Published = Queue.TryWrite(1.0f, 1.0f, [&](int16_t *pPcm) {
			pPcm[0] = 12;
			Started.set_value();
			if(Proceed.wait_for(3s) != std::future_status::ready)
				return 0;
			pPcm[1] = 15;
			return 2;
		});
	});
	EXPECT_EQ(Ready.wait_for(2s), std::future_status::ready);
	std::array<int32_t, 4> aMix{};
	Queue.MixInto(aMix, 1);
	Resume.set_value();
	Writer.join();
	EXPECT_TRUE(Published);
	EXPECT_EQ(aMix, (std::array<int32_t, 4>{9, -9, 0, 0}));
	std::array<int32_t, 2> aNext{};
	Queue.MixInto(aNext, 1);
	EXPECT_EQ(aNext, (std::array<int32_t, 2>{12, 15}));
}

TEST(VoiceJitterBuffer, StartsInSequenceAcrossWrapAndRejectsDuplicateAndPlayedPackets)
{
	CVoiceJitterBuffer Jitter;
	ASSERT_TRUE(PushByte(Jitter, 0, 2));
	EXPECT_FALSE(Jitter.Ready(2));
	EXPECT_EQ(Jitter.Current(), nullptr);
	Jitter.Advance();
	EXPECT_EQ(Jitter.Queued(), 1);
	ASSERT_TRUE(PushByte(Jitter, 65535, 1));
	EXPECT_FALSE(PushByte(Jitter, 65535, 99));
	ASSERT_TRUE(Jitter.Ready(2));
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_aData[0], 1);
	EXPECT_FLOAT_EQ(Jitter.Current()->m_LeftGain, 0.5f);
	EXPECT_FLOAT_EQ(Jitter.Current()->m_RightGain, 1.5f);
	Jitter.Advance();
	EXPECT_FALSE(PushByte(Jitter, 65535, 3));
	ASSERT_TRUE(Jitter.Ready(2));
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_aData[0], 2);
	Jitter.Advance();
	EXPECT_FALSE(Jitter.Ready(2));
}

TEST(VoiceJitterBuffer, MissingFrameKeepsFollowingPacketForFecAndNormalDecode)
{
	CVoiceJitterBuffer Jitter;
	ASSERT_TRUE(PushByte(Jitter, 40, 1));
	ASSERT_TRUE(PushByte(Jitter, 42, 3));
	ASSERT_TRUE(Jitter.Ready(2));
	Jitter.Advance();
	ASSERT_TRUE(Jitter.Ready(2));
	EXPECT_EQ(Jitter.Current(), nullptr);
	ASSERT_NE(Jitter.Following(), nullptr);
	EXPECT_EQ(Jitter.Following()->m_aData[0], 3);
	Jitter.Advance();
	EXPECT_EQ(Jitter.Queued(), 1);
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_aData[0], 3);
}

TEST(VoiceJitterBuffer, BurstOverwritingExpectedPacketResumesAtEarliestSurvivingSequence)
{
	CVoiceJitterBuffer Jitter;
	ASSERT_TRUE(PushByte(Jitter, 10, 10));
	ASSERT_TRUE(PushByte(Jitter, 11, 11));
	ASSERT_TRUE(Jitter.Ready(2));
	for(uint16_t Seq = 12; Seq <= 45; ++Seq)
		ASSERT_TRUE(PushByte(Jitter, Seq, static_cast<uint8_t>(Seq)));
	EXPECT_EQ(Jitter.Queued(), Jitter.CAPACITY);
	EXPECT_FALSE(PushByte(Jitter, 10, 99));
	for(uint16_t Seq = 14; Seq <= 45; ++Seq)
	{
		ASSERT_TRUE(Jitter.Ready(2));
		ASSERT_NE(Jitter.Current(), nullptr);
		EXPECT_EQ(Jitter.Current()->m_aData[0], Seq);
		Jitter.Advance();
	}
	EXPECT_EQ(Jitter.Queued(), 0);
}

TEST(VoiceJitterBuffer, PreservesShortLossConcealmentAndSkipsGapsOutsideTheWindow)
{
	CVoiceJitterBuffer Jitter;
	ASSERT_TRUE(PushByte(Jitter, 1, 1));
	ASSERT_TRUE(PushByte(Jitter, 4, 4));
	ASSERT_TRUE(Jitter.Ready(2));
	Jitter.Advance();
	ASSERT_TRUE(Jitter.Ready(2));
	EXPECT_EQ(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Following(), nullptr);
	Jitter.Advance();
	Jitter.Advance();
	ASSERT_NE(Jitter.Current(), nullptr);
	Jitter.Advance();
	ASSERT_TRUE(PushByte(Jitter, 120, 120));
	ASSERT_TRUE(Jitter.Ready(2));
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_aData[0], 120);
}

TEST(VoiceJitterBuffer, ResetAcceptsNewSessionWithEarlierSequenceAndWaitsForStartup)
{
	CVoiceJitterBuffer Jitter;
	ASSERT_TRUE(PushByte(Jitter, 200, 20));
	ASSERT_TRUE(PushByte(Jitter, 201, 21));
	ASSERT_TRUE(Jitter.Ready(2));
	Jitter.Clear();
	EXPECT_EQ(Jitter.Queued(), 0);
	ASSERT_TRUE(PushByte(Jitter, 1, 5));
	EXPECT_FALSE(Jitter.Ready(2));
	ASSERT_TRUE(PushByte(Jitter, 2, 6));
	ASSERT_TRUE(Jitter.Ready(2));
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_aData[0], 5);
}

TEST(VoiceJitterBuffer, InvalidLengthsCannotReplaceAnExistingPacket)
{
	CVoiceJitterBuffer Jitter;
	std::array<uint8_t, VOICE_MAX_PAYLOAD + 1> aBytes{};
	aBytes[VOICE_MAX_PAYLOAD - 1] = 88;
	ASSERT_TRUE(Jitter.Push(3, {aBytes.data(), VOICE_MAX_PAYLOAD}, 1.0f, 1.0f));
	EXPECT_FALSE(Jitter.Push(35, {}, 1.0f, 1.0f));
	EXPECT_FALSE(Jitter.Push(35, aBytes, 1.0f, 1.0f));
	ASSERT_TRUE(Jitter.Ready(1));
	ASSERT_NE(Jitter.Current(), nullptr);
	EXPECT_EQ(Jitter.Current()->m_Size, VOICE_MAX_PAYLOAD);
	EXPECT_EQ(Jitter.Current()->m_aData.back(), 88);
}
