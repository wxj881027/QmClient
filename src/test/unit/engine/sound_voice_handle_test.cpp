#include <engine/client/sound.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/map_sound_decode_job.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <limits>
#include <memory>
#include <vector>

// 只准备内存 PCM 和混音缓冲；播放、回收、控制和混音均使用生产实现。
class CSoundVoiceTestAccess
{
public:
	static int VoiceCount() { return CSound::NUM_VOICES; }
	static int SampleCount() { return CSound::NUM_SAMPLES; }

	static void BindFileSample(CSound &Sound, IStorage *pStorage, int Id, ISound::ESampleFormat Format, const SHA256_DIGEST &Digest)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		Sound.m_pStorage = pStorage;
		Sound.m_SoundEnabled = pStorage != nullptr;
		Sound.m_aSamples[Id].m_FileFormat = Format;
		Sound.m_aSamples[Id].m_FileDigest = Digest;
	}

	static std::vector<short> Pcm(CSound &Sound, int Id)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		const auto &Sample = Sound.m_aSamples[Id];
		return {Sample.m_pData.get(), Sample.m_pData.get() + Sample.m_NumFrames * Sample.m_Channels};
	}

	static bool PrepareBuffer(CSound &Sound)
	{
		if(Sound.InitPlayback(false, 48000, 4) != 0)
			return false;
		return Sound.PrepareMixBuffers(4);
	}

	static int LoadPcm(CSound &Sound, int Frames = 8, int Channels = 2)
	{
		const std::vector<short> vSamples(static_cast<size_t>(Frames) * Channels, 1024);
		return Sound.LoadRawPcmFromMem(vSamples.data(), Frames, 48000, Channels, true, "test");
	}

	static ISound::CDecodedSample Decoded(CSound &Sound, int Id)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		return Sound.m_aSamples[Id];
	}

	static ISound::CDecodedSample SampleAtRate(CSound &Sound, int Id, int Rate)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		auto Copy = Sound.m_aSamples[Id];
		Copy.m_Rate = Rate;
		return Copy;
	}

	static ISound::CDecodedSample SampleWithBounds(CSound &Sound, int Id, int Frames, int LoopStart)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		auto Copy = Sound.m_aSamples[Id];
		Copy.m_NumFrames = Frames;
		Copy.m_LoopStart = LoopStart;
		return Copy;
	}

	static std::weak_ptr<const short[]> PcmLifetime(CSound &Sound, int Id)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		return Sound.m_aSamples[Id].m_pData;
	}

	static void AdvanceWithoutDevice(CSound &Sound, unsigned Frames)
	{
		Sound.AdvanceSilentPlayback(Frames);
	}

	static void CollectPcm(CSound &Sound)
	{
		Sound.CollectPcm();
	}

	static bool SamePcm(CSound &Sound, int First, int Second)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		return Sound.m_aSamples[First].m_pData == Sound.m_aSamples[Second].m_pData;
	}

	static int CurrentFrame(CSound &Sound, ISound::CVoiceHandle Voice)
	{
		// 秒数接口使用 float，无法区分长音频末端相邻的两帧。
		const CLockScope LockScope(Sound.m_SoundLock);
		return Sound.m_aVoices[Voice.Id()].m_Tick;
	}

	// 固定在混音器已取走播放状态、尚未读完 PCM 的区间，避免靠 sleep 猜测线程相位。
	static bool MixWithPause(CSound &Sound, std::array<short, 8> &aOutput, std::promise<void> &Entered, std::future<void> &Resume)
	{
		const CLockScope MixScope(Sound.m_MixLock);
		const auto Block = Sound.CaptureBlock(4, Sound.m_ListenerPosition.load(std::memory_order_relaxed));
		Entered.set_value();
		if(Resume.wait_for(std::chrono::seconds(2)) != std::future_status::ready)
			return false;
		return Sound.MixBlock(aOutput.data(), Block) != 0;
	}

	static size_t MixAndCountRuns(CSound &Sound, std::array<short, 8> &aOutput)
	{
		const CLockScope MixScope(Sound.m_MixLock);
		return Sound.MixBlock(aOutput.data(), Sound.CaptureBlock(4, Sound.m_ListenerPosition.load(std::memory_order_relaxed)));
	}

	// 两段直接混到最终输出时，临时整数缓冲应保留此前的内容。
	static bool MixLeavesScratchUntouched(CSound &Sound, std::array<short, 8> &aOutput)
	{
		constexpr int Marker = std::numeric_limits<int>::max() / 2;
		{
			const CLockScope MixScope(Sound.m_MixLock);
			if(!Sound.m_pMixBuffer || Sound.m_MaxFrames < aOutput.size() / 2)
				return false;
			std::fill_n(Sound.m_pMixBuffer.get(), aOutput.size(), Marker);
		}
		Sound.Mix(aOutput.data(), 4);
		const CLockScope MixScope(Sound.m_MixLock);
		const int *pScratch = Sound.m_pMixBuffer.get();
		return std::all_of(pScratch, pScratch + aOutput.size(), [](int Sample) { return Sample == Marker; });
	}

	static bool HoldControls(CSound &Sound, std::promise<void> &Entered, std::future<void> &Resume)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		Entered.set_value();
		return Resume.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	}

	static bool ResizeBlock(CSound &Sound, unsigned Frames)
	{
		return Sound.PrepareMixBuffers(Frames);
	}

	static void PrepareTiming(CSound &Sound, int SampleId, ISound::CVoiceHandle Voice, int Frames, int Tick, int LoopStart)
	{
		const CLockScope LockScope(Sound.m_SoundLock);
		// 时间同步只读元数据；这些用例不混音，不申请与逻辑帧数同规模的 PCM。
		Sound.m_aSamples[SampleId].m_NumFrames = Frames;
		Sound.m_aSamples[SampleId].m_Channels = 1;
		Sound.m_aSamples[SampleId].m_LoopStart = LoopStart;
		Sound.m_aVoices[Voice.Id()].m_Tick = Tick;
	}
};

namespace
{
	class SoundVoiceHandle : public ::testing::Test
	{
	protected:
		CSound m_Sound;
		int m_SampleId = -1;
		ISound::CVoiceHandle m_Old;
		ISound::CVoiceHandle m_Replacement;

		void SetUp() override
		{
			ASSERT_TRUE(CSoundVoiceTestAccess::PrepareBuffer(m_Sound));
			m_SampleId = CSoundVoiceTestAccess::LoadPcm(m_Sound);
			ASSERT_GE(m_SampleId, 0);
		}

		void TearDown() override
		{
			m_Sound.StopAll();
			m_Sound.UnloadSample(m_SampleId);
		}

		void FillVoices(int OldFlags = ISound::FLAG_LOOP)
		{
			m_Old = m_Sound.Play(0, m_SampleId, OldFlags, 1.0f);
			ASSERT_TRUE(m_Old.IsValid());
			for(int i = 1; i < CSoundVoiceTestAccess::VoiceCount(); ++i)
				ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 0.0f).IsValid());
			ASSERT_FALSE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
		}

		void PlayReplacement(int Flags = ISound::FLAG_LOOP, vec2 Position = vec2(0.0f, 0.0f))
		{
			m_Replacement = m_Sound.PlayAt(0, m_SampleId, Flags, 1.0f, Position);
			ASSERT_TRUE(m_Replacement.IsValid());
			ASSERT_EQ(m_Replacement.Id(), m_Old.Id());
			EXPECT_FALSE(m_Replacement == m_Old);
		}

		void ReplaceStoppedVoice(int Flags = ISound::FLAG_LOOP, vec2 Position = vec2(0.0f, 0.0f))
		{
			FillVoices();
			m_Sound.StopAll();
			PlayReplacement(Flags, Position);
		}

		std::array<short, 8> Mix()
		{
			std::array<short, 8> aOutput{};
			m_Sound.Mix(aOutput.data(), 4);
			return aOutput;
		}

		void ExpectAudible()
		{
			for(short Sample : Mix())
				EXPECT_GT(Sample, 0);
		}

		void PrepareTiming(int Frames, int Tick, int Flags = ISound::FLAG_LOOP, int LoopStart = 0)
		{
			m_Old = m_Sound.Play(0, m_SampleId, Flags, 1.0f);
			ASSERT_TRUE(m_Old.IsValid());
			CSoundVoiceTestAccess::PrepareTiming(m_Sound, m_SampleId, m_Old, Frames, Tick, LoopStart);
		}
	};

	class SoundMixing : public SoundVoiceHandle
	{
	};

	class SoundStreaming : public SoundVoiceHandle
	{
	protected:
		ISound::CVoiceUpdateCache m_Cache;
	};
}

TEST_F(SoundMixing, RequestBeyondScratchCapacityWritesTheTailAndEndsOnce)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	std::array<short, 22> aOutput;
	aOutput.fill(-1);
	m_Sound.Mix(aOutput.data(), 11);
	ASSERT_GT(aOutput[0], 0);
	for(size_t i = 0; i < 16; ++i)
		EXPECT_EQ(aOutput[i], aOutput[0]);
	for(size_t i = 16; i < aOutput.size(); ++i)
		EXPECT_EQ(aOutput[i], 0);
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
}

TEST_F(SoundMixing, RetiredSampleCannotAcquireAPlaybackSlot)
{
	m_Sound.UnloadSample(m_SampleId);
	EXPECT_FALSE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	EXPECT_FALSE(m_Sound.PlayAt(0, m_SampleId, ISound::FLAG_LOOP, 1.0f, vec2(0, 0)).IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
}

TEST_F(SoundMixing, SilentAndDistantVoicesKeepTimeWithoutReplayingTheirAttack)
{
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	const auto Voice = m_Sound.PlayAt(0, m_SampleId, 0, 1.0f, vec2(1800, 0));
	ASSERT_TRUE(Voice.IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 4.0f / 48000.0f);
	m_Sound.SetListenerPosition(vec2(1800, 0));
	m_Sound.SetVoiceVolume(Voice, 0.0f);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
}

TEST_F(SoundMixing, RectanglePanningTracksTheListenerAcrossBlocks)
{
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	const auto Voice = m_Sound.PlayAt(0, m_SampleId, 0, 1.0f, vec2(100, 20));
	ASSERT_TRUE(Voice.IsValid());
	m_Sound.SetVoiceRectangle(Voice, 200.0f, 100.0f);
	m_Sound.SetVoiceFalloff(Voice, 1.0f);
	m_Sound.SetListenerPosition(vec2(50, 20));
	const auto aRight = Mix();
	ASSERT_GT(aRight[0], 0);
	ASSERT_GT(aRight[1], aRight[0]);
	m_Sound.SetListenerPosition(vec2(150, 20));
	const auto aLeft = Mix();
	EXPECT_EQ(aRight[0], aLeft[1]);
	EXPECT_EQ(aRight[1], aLeft[0]);
}

TEST_F(SoundMixing, PlayAndStopCanCompleteWhileThePreviousMixOwnsTheBuffers)
{
	ASSERT_NO_FATAL_FAILURE(FillVoices());
	std::array<short, 8> aPrevious{};
	std::promise<void> Entered;
	std::promise<void> Resume;
	auto Wait = Resume.get_future();
	auto Mixer = std::async(std::launch::async, [&] { return CSoundVoiceTestAccess::MixWithPause(m_Sound, aPrevious, Entered, Wait); });
	ASSERT_EQ(Entered.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);

	m_Sound.StopVoice(m_Old);
	m_Sound.SetChannel(0, 0.0f, 0.0f);
	const auto Next = m_Sound.PlayAt(0, m_SampleId, 0, 1.0f, vec2(0, 0));
	Resume.set_value();
	ASSERT_TRUE(Mixer.get()) << "playback controls waited for the mixer or changed the captured block";
	ASSERT_TRUE(Next.IsValid());
	EXPECT_EQ(Next.Id(), m_Old.Id());
	for(const short Sample : aPrevious)
		EXPECT_GT(Sample, 0);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Next), 0);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.SetChannel(0, 1.0f, 0.0f);
	ExpectAudible();
}

TEST_F(SoundMixing, MonoAndStereoAccumulateBeforeClippingWithIndependentChannels)
{
	const short aStereo[] = {25856, -25856, 12928, -12928};
	const short aMono[] = {12928, 12928};
	const int Stereo = m_Sound.LoadRawPcmFromMem(aStereo, 2, 48000, 2, true, "stereo");
	const int Mono = m_Sound.LoadRawPcmFromMem(aMono, 2, 48000, 1, true, "mono");
	ASSERT_GE(Stereo, 0);
	ASSERT_GE(Mono, 0);
	for(const bool MonoFirst : {false, true})
	{
		ASSERT_TRUE(m_Sound.Play(0, MonoFirst ? Mono : Stereo, 0, 1.0f).IsValid());
		ASSERT_TRUE(m_Sound.Play(0, MonoFirst ? Stereo : Mono, 0, 1.0f).IsValid());
		std::array<short, 8> aOutput;
		aOutput.fill(-1);
		EXPECT_TRUE(CSoundVoiceTestAccess::MixLeavesScratchUntouched(m_Sound, aOutput));
		EXPECT_EQ(aOutput, (std::array<short, 8>{32767, -12750, 25500, 0, 0, 0, 0, 0}));
	}
	m_Sound.UnloadSample(Stereo);
	m_Sound.UnloadSample(Mono);
}

TEST_F(SoundMixing, MixedChannelPairWritesPannedGainsDirectlyInEitherOrder)
{
	const short aStereo[] = {12928, -12928, 0, 25856, -25856, 12928, 0, -12928};
	const short aMono[] = {12928, -12928, 0, 25856};
	const int Stereo = m_Sound.LoadRawPcmFromMem(aStereo, 4, 48000, 2, true, "stereo");
	const int Mono = m_Sound.LoadRawPcmFromMem(aMono, 4, 48000, 1, true, "mono");
	ASSERT_GE(Stereo, 0);
	ASSERT_GE(Mono, 0);
	m_Sound.SetChannel(1, 1.0f, 1.0f);
	ISound::SVoiceStart Start{};
	Start.m_Circle.m_Radius = 100.0f;
	Start.m_Falloff = 1.0f;
	for(const bool MonoFirst : {false, true})
	{
		if(!MonoFirst)
			ASSERT_TRUE(m_Sound.Play(0, Stereo, 0, 1.0f).IsValid());
		ASSERT_TRUE(m_Sound.PlayAt(1, Mono, 0, 1.0f, vec2(50, 0), &Start).IsValid());
		if(MonoFirst)
			ASSERT_TRUE(m_Sound.Play(0, Stereo, 0, 1.0f).IsValid());
		std::array<short, 8> aOutput{};
		EXPECT_TRUE(CSoundVoiceTestAccess::MixLeavesScratchUntouched(m_Sound, aOutput));
		EXPECT_EQ(aOutput, (std::array<short, 8>{19100, 0, -6350, 12750, -25500, 12750, 12700, 12750}));
	}
	m_Sound.UnloadSample(Stereo);
	m_Sound.UnloadSample(Mono);
}

TEST_F(SoundMixing, ShortMixedPairCancelsPeaksAndPreservesTheLongerVoiceTail)
{
	const short aLong[] = {25856, -25856, -12928, 12928, 0, -12928, 12928, 0};
	const short aMono[] = {12928, 25856};
	const short aStereo[] = {-12928, 12928, 0, -12928};
	const int aSamples[] = {
		m_Sound.LoadRawPcmFromMem(aLong, 4, 48000, 2, true, "long"),
		m_Sound.LoadRawPcmFromMem(aMono, 2, 48000, 1, true, "mono"),
		m_Sound.LoadRawPcmFromMem(aStereo, 2, 48000, 2, true, "stereo")};
	for(int Id : aSamples)
	{
		ASSERT_GE(Id, 0);
		ASSERT_TRUE(m_Sound.Play(0, Id, 0, 1.0f).IsValid());
	}
	EXPECT_EQ(Mix(), (std::array<short, 8>{25500, 0, 12750, 25500, 0, -12750, 12750, 0}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.UnloadSamples(aSamples);
}

TEST_F(SoundMixing, MatchingFirstSegmentsKeepTheSecondVoicesLoopTail)
{
	const short aStereo[] = {12928, -12928, 0, 25856};
	const short aMono[] = {-12928, 12928};
	const int Stereo = m_Sound.LoadRawPcmFromMem(aStereo, 2, 48000, 2, true, "one shot");
	const int Mono = m_Sound.LoadRawPcmFromMem(aMono, 2, 48000, 1, true, "loop");
	ASSERT_GE(Stereo, 0);
	ASSERT_GE(Mono, 0);
	ASSERT_TRUE(m_Sound.Play(0, Stereo, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Mono, ISound::FLAG_LOOP, 1.0f).IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{0, -25500, 12750, 32767, -12750, -12750, 12750, 12750}));
	EXPECT_FALSE(m_Sound.IsPlaying(Stereo));
	EXPECT_TRUE(m_Sound.IsPlaying(Mono));
	m_Sound.UnloadSample(Stereo);
	m_Sound.UnloadSample(Mono);
}

TEST_F(SoundMixing, FullMixerSharesSynchronousStereoReadsWithoutStealingOrNarrowingGains)
{
	const short aPcm[] = {101, -101, -32768, 32767, -101, 101, 0, 0};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 4, 48000, 2, true, "full");
	ASSERT_GE(Sample, 0);
	std::vector<ISound::CVoiceHandle> vVoices;
	for(int i = 0; i < CSoundVoiceTestAccess::VoiceCount(); ++i)
	{
		vVoices.push_back(m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 1.0f));
		ASSERT_TRUE(vVoices.back().IsValid());
	}
	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 1u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{25500, -25500, -32768, 32767, -25500, 25500, 0, 0}));
	EXPECT_FALSE(m_Sound.HasFreeVoice());
	for(size_t i = 0; i < vVoices.size(); i += 2)
		m_Sound.StopVoice(vVoices[i]);
	EXPECT_TRUE(m_Sound.HasFreeVoice());
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 1u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{12750, -12750, -32768, 32767, -12750, 12750, 0, 0}));
	m_Sound.UnloadSample(Sample);
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 0u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{}));
}

TEST_F(SoundMixing, AliasedPcmMixesOnceAndKeepsIndependentGainsAndOwnership)
{
	const short aPcm[] = {12928, -12928, 0, 25856};
	const int First = m_Sound.LoadRawPcmFromMem(aPcm, 4, 48000, 1, true, "first");
	ASSERT_GE(First, 0);
	const int Second = m_Sound.RegisterSample(CSoundVoiceTestAccess::Decoded(m_Sound, First));
	ASSERT_GE(Second, 0);
	ASSERT_NE(First, Second);
	ASSERT_TRUE(m_Sound.Play(0, First, ISound::FLAG_LOOP, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Second, ISound::FLAG_LOOP, 0.5f).IsValid());

	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 1u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{19100, 19100, -19100, -19100, 0, 0, 32767, 32767}));
	m_Sound.UnloadSample(First);
	EXPECT_TRUE(m_Sound.IsPlaying(Second));
	EXPECT_EQ(Mix(), (std::array<short, 8>{6350, 6350, -6350, -6350, 0, 0, 12700, 12700}));
	m_Sound.UnloadSample(Second);
}

TEST_F(SoundMixing, InterleavedOneShotDoesNotSplitMatchingLoopsOrExtendItsOwnTail)
{
	const short aPcm[] = {12928, -12928};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 2, 48000, 1, true, "loop");
	ASSERT_GE(Sample, 0);
	ASSERT_TRUE(m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Sample, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 1.0f).IsValid());
	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 2u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{32767, 32767, -32768, -32768, 25500, 25500, -25500, -25500}));
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 1u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{25500, 25500, -25500, -25500, 25500, 25500, -25500, -25500}));
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundMixing, SharedPcmWithDifferentLoopStartsKeepsBothTails)
{
	const short aPcm[] = {12928, 0, -12928};
	const int First = m_Sound.LoadRawPcmFromMem(aPcm, 3, 48000, 1, true, "intro");
	ASSERT_GE(First, 0);
	const int Second = m_Sound.RegisterSample(CSoundVoiceTestAccess::SampleWithBounds(m_Sound, First, 3, 1));
	ASSERT_GE(Second, 0);
	ASSERT_TRUE(m_Sound.Play(0, First, ISound::FLAG_LOOP, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Second, ISound::FLAG_LOOP, 1.0f).IsValid());
	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 2u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{25500, 25500, 0, 0, -25500, -25500, 12750, 12750}));
	m_Sound.UnloadSample(First);
	m_Sound.UnloadSample(Second);
}

TEST_F(SoundMixing, SingleMonoReadAppliesBothGainsAndClearsTheUnwrittenTail)
{
	const short aPcm[] = {12928, -12928};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 2, 48000, 1, true, "panned");
	ASSERT_GE(Sample, 0);
	m_Sound.SetChannel(1, 1.0f, 1.0f);
	ISound::SVoiceStart Start{};
	Start.m_Shape = ISound::SHAPE_CIRCLE;
	Start.m_Circle.m_Radius = 100.0f;
	Start.m_Falloff = 1.0f;
	ASSERT_TRUE(m_Sound.PlayAt(1, Sample, 0, 1.0f, vec2(50, 0), &Start).IsValid());
	std::array<short, 8> aOutput;
	aOutput.fill(123);
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 1u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{6350, 12750, -6350, -12750, 0, 0, 0, 0}));
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundMixing, SharedLoopsDoNotExtendOneShotsOrBorrowAnotherPlayheadsOffset)
{
	const short aPcm[] = {25856, 12928, -12928};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 3, 48000, 1, true, "phase");
	ASSERT_GE(Sample, 0);
	const auto First = m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 0.25f);
	const auto Second = m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 0.25f);
	const auto Once = m_Sound.Play(0, Sample, 0, 0.25f);
	ASSERT_TRUE(First.IsValid() && Second.IsValid() && Once.IsValid());
	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 2u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{18900, 18900, 9450, 9450, -9450, -9450, 12600, 12600}));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, First), 1);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Second), 1);
	const auto Later = m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 0.25f);
	ASSERT_TRUE(Later.IsValid());
	m_Sound.StopVoice(Once);
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 2u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{12600, 12600, -3150, -3150, 9450, 9450, 12600, 12600}));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, First), 2);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Later), 1);
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundMixing, StereoThenMonoPairsAndAnOddTailAccumulateBeforeClipping)
{
	const short aFirst[] = {25856, -25856, 25856, -25856, 0, 0, 12928, -12928};
	const short aSecond[] = {12928, -12928, -12928, 12928, 0, 0, 12928, 12928};
	const short aThird[] = {-12928, 12928, 0, 12928};
	const short aFourth[] = {-12928, 0, 12928, -12928};
	const short aLast[] = {0, 0, 0, 12928};
	const int aSamples[] = {
		m_Sound.LoadRawPcmFromMem(aFirst, 4, 48000, 2, true, "first"),
		m_Sound.LoadRawPcmFromMem(aSecond, 4, 48000, 2, true, "second"),
		m_Sound.LoadRawPcmFromMem(aThird, 4, 48000, 1, true, "third"),
		m_Sound.LoadRawPcmFromMem(aFourth, 4, 48000, 1, true, "fourth"),
		m_Sound.LoadRawPcmFromMem(aLast, 4, 48000, 1, true, "last")};
	for(const int Id : aSamples)
	{
		ASSERT_GE(Id, 0);
		ASSERT_TRUE(m_Sound.Play(0, Id, 0, 1.0f).IsValid());
	}
	// 第一对的左声道超出 PCM 上限，后面的反相采样应将它拉回，不能提前截断。
	EXPECT_EQ(Mix(), (std::array<short, 8>{12750, -32768, 25500, 0, 12750, 12750, 32767, 12750}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.UnloadSamples(aSamples);
}

TEST_F(SoundMixing, ShortFirstVoiceAndLongerSecondVoiceNeverReadThePreviousTail)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	ExpectAudible();
	m_Sound.Stop(m_SampleId);
	const short aShort[] = {12928};
	const short aLong[] = {-12928, 0, 12928, -12928, 0, 25856};
	const int Short = m_Sound.LoadRawPcmFromMem(aShort, 1, 48000, 1, true, "first");
	const int Long = m_Sound.LoadRawPcmFromMem(aLong, 3, 48000, 2, true, "second");
	ASSERT_GE(Short, 0);
	ASSERT_GE(Long, 0);
	ASSERT_TRUE(m_Sound.Play(0, Short, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Long, 0, 1.0f).IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{0, 12750, 12750, -12750, 0, 25500, 0, 0}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.UnloadSample(Short);
	m_Sound.UnloadSample(Long);
}

TEST_F(SoundMixing, ShortLastVoiceLeavesTheEarlierStereoPairPlayingToTheEnd)
{
	const short aFirst[] = {25856, -25856, -12928, 12928, 25856, -25856, 12928, -12928};
	const short aSecond[] = {12928, -12928, 25856, -25856, -12928, 12928, 25856, -25856};
	const short aLast[] = {-12928};
	const int aSamples[] = {
		m_Sound.LoadRawPcmFromMem(aFirst, 4, 48000, 2, true, "first"),
		m_Sound.LoadRawPcmFromMem(aSecond, 4, 48000, 2, true, "second"),
		m_Sound.LoadRawPcmFromMem(aLast, 1, 48000, 1, true, "last")};
	for(const int Id : aSamples)
	{
		ASSERT_GE(Id, 0);
		ASSERT_TRUE(m_Sound.Play(0, Id, 0, 1.0f).IsValid());
	}
	// 起音处的反相单声道可以抵消超幅，最后三帧只有前两个声部。
	EXPECT_EQ(Mix(), (std::array<short, 8>{25500, -32768, 12750, -12750, 12750, -12750, 32767, -32768}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.UnloadSamples(aSamples);
}

TEST_F(SoundMixing, LoopAfterIntroAddsToTheEarlierVoiceAtTheSameFrame)
{
	const short aLong[] = {12928, -12928, 25856, 0, 0, 12928, -12928, 25856};
	const short aShort[] = {12928, -12928};
	const int Long = m_Sound.LoadRawPcmFromMem(aLong, 4, 48000, 2, true, "stereo");
	const int Short = m_Sound.LoadRawPcmFromMem(aShort, 2, 48000, 1, true, "intro");
	ASSERT_GE(Long, 0);
	ASSERT_GE(Short, 0);
	const int Loop = m_Sound.RegisterSample(CSoundVoiceTestAccess::SampleWithBounds(m_Sound, Short, 2, 1));
	m_Sound.UnloadSample(Short);
	ASSERT_GE(Loop, 0);
	ASSERT_TRUE(m_Sound.Play(0, Long, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Loop, ISound::FLAG_LOOP, 1.0f).IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{25500, 0, 12750, -12750, -12750, 0, -25500, 12750}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{-12750, -12750, -12750, -12750, -12750, -12750, -12750, -12750}));
	m_Sound.UnloadSample(Loop);
	m_Sound.UnloadSample(Long);
}

TEST_F(SoundMixing, OutOfRangeChannelGainKeepsTheWholeBlockInOriginalOrder)
{
	const short aPcm[] = {6464, -6464, 0, 0};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 4, 48000, 1, true, "amplified");
	ASSERT_GE(Sample, 0);
	m_Sound.SetChannel(1, 2.0f, 0.0f);
	ASSERT_TRUE(m_Sound.Play(0, Sample, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Sample, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(1, Sample, 0, 1.0f).IsValid());
	std::array<short, 8> aOutput{};
	EXPECT_EQ(CSoundVoiceTestAccess::MixAndCountRuns(m_Sound, aOutput), 3u);
	EXPECT_EQ(aOutput, (std::array<short, 8>{25500, 25500, -25500, -25500, 0, 0, 0, 0}));
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundMixing, IntroAndLoopPlayContinuouslyAcrossDifferentCallbackSizes)
{
	const short aMono[] = {25856, 12928, -12928};
	const int Raw = m_Sound.LoadRawPcmFromMem(aMono, 3, 48000, 1, true, "intro");
	ASSERT_GE(Raw, 0);
	const int Id = m_Sound.RegisterSample(CSoundVoiceTestAccess::SampleWithBounds(m_Sound, Raw, 3, 1));
	m_Sound.UnloadSample(Raw);
	ASSERT_GE(Id, 0);
	const auto First = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(First.IsValid());
	std::array<short, 22> aWhole{};
	m_Sound.Mix(aWhole.data(), 11);
	EXPECT_EQ(aWhole, (std::array<short, 22>{25500, 25500, 12750, 12750, -12750, -12750,
				  12750, 12750, -12750, -12750, 12750, 12750, -12750, -12750,
				  12750, 12750, -12750, -12750, 12750, 12750, -12750, -12750}));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, First), 1);
	m_Sound.StopVoice(First);

	const auto Second = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Second.IsValid());
	std::array<short, 22> aParts{};
	m_Sound.Mix(aParts.data(), 1);
	m_Sound.Mix(aParts.data() + 2, 2);
	m_Sound.Mix(aParts.data() + 6, 3);
	m_Sound.Mix(aParts.data() + 12, 5);
	EXPECT_EQ(aParts, aWhole);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Second), 1);
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, SingleStereoFrameLoopAfterIntroFillsBothChannels)
{
	const short aStereo[] = {25856, -25856, -12928, 12928};
	const int Raw = m_Sound.LoadRawPcmFromMem(aStereo, 2, 48000, 2, true, "stereo");
	ASSERT_GE(Raw, 0);
	const int Id = m_Sound.RegisterSample(CSoundVoiceTestAccess::SampleWithBounds(m_Sound, Raw, 2, 1));
	m_Sound.UnloadSample(Raw);
	ASSERT_GE(Id, 0);
	const auto Voice = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Voice.IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{25500, -25500, -12750, 12750, -12750, 12750, -12750, 12750}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{-12750, 12750, -12750, 12750, -12750, 12750, -12750, 12750}));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Voice), 1);
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, MutedShortLoopKeepsItsPhaseThroughSeveralWraps)
{
	const short aMono[] = {12928, 25856, -12928};
	const int Id = m_Sound.LoadRawPcmFromMem(aMono, 3, 48000, 1, true, "muted");
	ASSERT_GE(Id, 0);
	const auto Voice = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 0.0f);
	ASSERT_TRUE(Voice.IsValid());
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Voice), 2);
	m_Sound.SetVoiceVolume(Voice, 1.0f);
	EXPECT_EQ(Mix(), (std::array<short, 8>{-12750, -12750, 12750, 12750, 25500, 25500, -12750, -12750}));
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, DisconnectedDeviceKeepsLoopPhaseAndEndsOneShotsWithoutReplaying)
{
	const short aMono[] = {12928, 25856, -12928};
	const int Id = m_Sound.LoadRawPcmFromMem(aMono, 3, 48000, 1, true, "disconnected");
	ASSERT_GE(Id, 0);
	const auto Loop = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Loop.IsValid());
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	CSoundVoiceTestAccess::AdvanceWithoutDevice(m_Sound, 11);
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Loop), 2);
	EXPECT_EQ(Mix(), (std::array<short, 8>{-12750, -12750, 12750, 12750, 25500, 25500, -12750, -12750}));

	m_Sound.SetSampleCurrentTime(Id, 1.0f);
	CSoundVoiceTestAccess::AdvanceWithoutDevice(m_Sound, 11);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Loop), 1);
	EXPECT_EQ(Mix(), (std::array<short, 8>{25500, 25500, -12750, -12750, 12750, 12750, 25500, 25500}));
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, InvalidLengthsCannotEnterTheMixerOrReplacePlayingSamples)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	for(const auto &Bad : {CSoundVoiceTestAccess::SampleWithBounds(m_Sound, m_SampleId, 0, 0),
		    CSoundVoiceTestAccess::SampleWithBounds(m_Sound, m_SampleId, -1, 0),
		    CSoundVoiceTestAccess::SampleWithBounds(m_Sound, m_SampleId, 8, -1),
		    CSoundVoiceTestAccess::SampleWithBounds(m_Sound, m_SampleId, 8, 8)})
	{
		EXPECT_EQ(m_Sound.RegisterSample(Bad), -1);
		ISound::SSoundPackSample aPack[] = {{m_SampleId, Bad}};
		m_Sound.SnapshotSoundPack(aPack);
		EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
		EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
		ExpectAudible();
	}
}

TEST_F(SoundMixing, InitialMapSettingsMatchPositionShapeAndOffsetOnTheFirstBlock)
{
	std::vector<short> vPcm(24000);
	std::fill_n(vPcm.begin() + 12000, 4, short{12928});
	const int Id = m_Sound.LoadRawPcmFromMem(vPcm.data(), 24000, 48000, 1, true, "offset");
	ASSERT_GE(Id, 0);
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	m_Sound.SetListenerPosition(vec2(0, 0));
	const auto Reference = m_Sound.PlayAt(0, Id, 0, 0.75f, vec2(75, 0));
	ASSERT_TRUE(Reference.IsValid());
	m_Sound.SetVoiceFalloff(Reference, 0.5f);
	m_Sound.SetVoiceRectangle(Reference, 200.0f, 40.0f);
	m_Sound.SetVoiceTimeOffset(Reference, 0.25f);
	const auto aExpected = Mix();
	ASSERT_GT(aExpected[0], 0);
	ASSERT_GT(aExpected[1], aExpected[0]);
	m_Sound.StopVoice(Reference);

	ISound::SVoiceStart Start;
	Start.m_Falloff = 0.5f;
	Start.m_TimeOffset = 0.25f;
	Start.m_Shape = ISound::SHAPE_RECTANGLE;
	Start.m_Rectangle = {200.0f, 40.0f};
	ASSERT_TRUE(m_Sound.PlayAt(0, Id, 0, 0.75f, vec2(75, 0), &Start).IsValid());
	EXPECT_EQ(Mix(), aExpected);
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, FullMixerReusesScatteredHolesInRotationOrderWithoutStealing)
{
	std::vector<ISound::CVoiceHandle> vHandles;
	for(int i = 0; i < CSoundVoiceTestAccess::VoiceCount(); ++i)
	{
		ASSERT_TRUE(m_Sound.HasFreeVoice());
		const auto Handle = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 0.0f);
		ASSERT_TRUE(Handle.IsValid());
		ASSERT_EQ(Handle.Id(), i);
		vHandles.push_back(Handle);
	}
	EXPECT_FALSE(m_Sound.HasFreeVoice());
	ASSERT_FALSE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	ASSERT_GE(vHandles.size(), 256u);
	for(int Id : {255, 0, 64, 63, 192, 191, 128, 127})
		m_Sound.StopVoice(vHandles[Id]);
	for(int Id : {0, 63, 64, 127, 128, 191, 192, 255})
	{
		ASSERT_TRUE(m_Sound.HasFreeVoice());
		const auto Next = m_Sound.Play(0, m_SampleId, 0, 1.0f);
		ASSERT_EQ(Next.Id(), Id);
		EXPECT_FALSE(Next == vHandles[Id]);
		m_Sound.StopVoice(vHandles[Id]);
	}
	EXPECT_FALSE(m_Sound.HasFreeVoice());
	ExpectAudible();
	ExpectAudible();
	EXPECT_TRUE(m_Sound.HasFreeVoice());
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.StopVoice(vHandles[3]);
	const auto Wrapped = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_EQ(Wrapped.Id(), 0);
	m_Sound.StopVoice(Wrapped);
	EXPECT_EQ(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).Id(), 3);
}

TEST_F(SoundMixing, SampleUsesFirstVoiceForSeekAndLastVoiceForPauseAfterWrapping)
{
	const int Id = CSoundVoiceTestAccess::LoadPcm(m_Sound, 48000, 1);
	ASSERT_GE(Id, 0);
	for(int i = 0; i + 1 < CSoundVoiceTestAccess::VoiceCount(); ++i)
		ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 0.0f).IsValid());
	const auto High = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(High.IsValid());
	m_Sound.Stop(m_SampleId);
	const auto Low = m_Sound.Play(0, Id, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Low.IsValid());
	ASSERT_LT(Low.Id(), High.Id());
	m_Sound.SetVoiceTimeOffset(High, 0.5f);
	m_Sound.SetSampleCurrentTime(Id, 0.25f);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Low), 12000);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, High), 24000);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(Id), 0.25f);
	m_Sound.Pause(Id);
	EXPECT_FALSE(m_Sound.IsPlaying(Id));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(Id), 0.5f);
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundMixing, BatchReportsEndedHandlesWithoutMutingTheirReplacements)
{
	ASSERT_NO_FATAL_FAILURE(FillVoices(0));
	ExpectAudible();
	ExpectAudible();
	ASSERT_NO_FATAL_FAILURE(PlayReplacement(0));
	bool OldFinished = false;
	bool NewFinished = true;
	bool InvalidFinished = false;
	const ISound::SVoiceUpdate aUpdates[] = {
		{m_Replacement, -1.0f, vec2(0, 0), 1.0f, &NewFinished},
		{m_Old, -1.0f, vec2(0, 0), 0.0f, &OldFinished},
		{{}, -1.0f, vec2(0, 0), 0.0f, &InvalidFinished}};
	m_Sound.UpdateVoices(aUpdates);
	EXPECT_TRUE(OldFinished);
	EXPECT_FALSE(NewFinished);
	EXPECT_TRUE(InvalidFinished);
	ExpectAudible();
	ExpectAudible();
	m_Sound.UpdateVoices(aUpdates);
	EXPECT_TRUE(NewFinished);
}

TEST_F(SoundMixing, RetiredPcmSurvivesRepeatedReuseOnlyUntilTheCapturedBlockFinishes)
{
	const short aOld[] = {12928};
	const int Raw = m_Sound.LoadRawPcmFromMem(aOld, 1, 48000, 1, true, "old");
	ASSERT_GE(Raw, 0);
	const auto OldPcm = CSoundVoiceTestAccess::PcmLifetime(m_Sound, Raw);
	ASSERT_TRUE(m_Sound.Play(0, Raw, 0, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Raw, 0, 1.0f).IsValid());
	std::array<short, 8> aPrevious{};
	std::promise<void> Entered;
	std::promise<void> Resume;
	auto Wait = Resume.get_future();
	auto Mixer = std::async(std::launch::async, [&] { return CSoundVoiceTestAccess::MixWithPause(m_Sound, aPrevious, Entered, Wait); });
	ASSERT_EQ(Entered.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);

	// 最后一段 PCM 已交给混音器，即使此时声部已经释放，卸载也要保留这一段。
	EXPECT_FALSE(m_Sound.IsPlaying(Raw));
	m_Sound.UnloadSample(Raw);
	EXPECT_FALSE(OldPcm.expired());
	const int Intermediate = CSoundVoiceTestAccess::LoadPcm(m_Sound, 2, 1);
	EXPECT_EQ(Intermediate, Raw);
	if(Intermediate >= 0)
	{
		const auto UnusedPcm = CSoundVoiceTestAccess::PcmLifetime(m_Sound, Intermediate);
		m_Sound.UnloadSample(Intermediate);
		EXPECT_TRUE(UnusedPcm.expired());
	}
	const short aNew[] = {-12928};
	const int New = m_Sound.LoadRawPcmFromMem(aNew, 1, 48000, 1, true, "replacement");
	EXPECT_EQ(New, Raw);
	if(New >= 0)
		EXPECT_TRUE(m_Sound.Play(0, New, ISound::FLAG_LOOP, 1.0f).IsValid());
	CSoundVoiceTestAccess::CollectPcm(m_Sound);
	ASSERT_FALSE(OldPcm.expired());
	Resume.set_value();
	ASSERT_TRUE(Mixer.get());
	EXPECT_EQ(aPrevious, (std::array<short, 8>{25500, 25500, 0, 0, 0, 0, 0, 0}));
	EXPECT_FALSE(OldPcm.expired());
	CSoundVoiceTestAccess::CollectPcm(m_Sound);
	EXPECT_TRUE(OldPcm.expired());
	for(short Sample : Mix())
		EXPECT_EQ(Sample, -12750);
	m_Sound.UnloadSample(New);
}

TEST_F(SoundMixing, PackReplacementDoesNotWaitForTheOldBlockOrReleaseItsPcm)
{
	const short aNew[] = {-12928, -12928};
	const int Other = m_Sound.LoadRawPcmFromMem(aNew, 2, 48000, 1, true, "pack");
	ASSERT_GE(Other, 0);
	ISound::SSoundPackSample aPack[] = {{m_SampleId, CSoundVoiceTestAccess::Decoded(m_Sound, Other)}};
	m_Sound.SnapshotSoundPack(aPack);
	const auto OldPcm = CSoundVoiceTestAccess::PcmLifetime(m_Sound, m_SampleId);
	const auto OldVoice = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(OldVoice.IsValid());

	std::array<short, 8> aPrevious{};
	std::promise<void> Entered;
	std::promise<void> Resume;
	auto Wait = Resume.get_future();
	auto Mixer = std::async(std::launch::async, [&] { return CSoundVoiceTestAccess::MixWithPause(m_Sound, aPrevious, Entered, Wait); });
	ASSERT_EQ(Entered.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
	EXPECT_TRUE(m_Sound.ReplaceSoundPack(aPack));
	aPack[0].m_Sample = {};
	ASSERT_FALSE(OldPcm.expired());
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	m_Sound.StopVoice(OldVoice);
	Resume.set_value();
	ASSERT_TRUE(Mixer.get());
	for(short Sample : aPrevious)
		EXPECT_GT(Sample, 0);
	for(short Sample : Mix())
		EXPECT_EQ(Sample, -12750);
	EXPECT_FALSE(OldPcm.expired());
	m_Sound.Shutdown();
	EXPECT_TRUE(OldPcm.expired());
}

TEST_F(SoundMixing, OrdinaryWorldSoundReusingAMapSlotLosesItsProjection)
{
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	m_Sound.SetListenerPosition(vec2(9000, 0));
	ISound::SVoiceStart Start;
	Start.m_Projection = ISound::SVoiceProjection{vec2(1, 1), vec2(0, 0)};
	m_Old = m_Sound.PlayAt(0, m_SampleId, ISound::FLAG_LOOP, 1.0f, vec2(0, 0), &Start);
	ASSERT_TRUE(m_Old.IsValid());
	for(int i = 1; i < CSoundVoiceTestAccess::VoiceCount(); ++i)
		ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 0.0f).IsValid());
	ExpectAudible();
	m_Sound.StopVoice(m_Old);
	PlayReplacement();
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
}

TEST_F(SoundMixing, ShutdownRetiresAllVoicesAndLateMixGetsSilence)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	ExpectAudible();
	m_Sound.Shutdown();
	std::array<short, 8> aOutput;
	aOutput.fill(123);
	m_Sound.Mix(aOutput.data(), 4);
	EXPECT_EQ(aOutput, (std::array<short, 8>{}));
	EXPECT_FALSE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
}

TEST_F(SoundStreaming, InSyncBatchDoesNotWaitForPlaybackControls)
{
	const auto Voice = m_Sound.PlayAt(0, m_SampleId, ISound::FLAG_LOOP, 0.5f, vec2(2, 5));
	ASSERT_TRUE(Voice.IsValid());
	bool Finished = true;
	ISound::SVoiceUpdate aUpdates[] = {{Voice, 0.0f, vec2(2, 5), 0.5f, &Finished}};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ASSERT_FALSE(Finished);
	ExpectAudible();

	// 时间和音量浮点值发生变化，但仍在容差内且混音音量取整结果相同。
	Finished = true;
	aUpdates[0].m_TimeOffset = 0.001f;
	aUpdates[0].m_Volume = 0.501f;
	std::promise<void> Entered;
	std::promise<void> Resume;
	auto Wait = Resume.get_future();
	auto Controls = std::async(std::launch::async, [&] { return CSoundVoiceTestAccess::HoldControls(m_Sound, Entered, Wait); });
	ASSERT_EQ(Entered.get_future().wait_for(std::chrono::seconds(1)), std::future_status::ready);
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	Resume.set_value();
	EXPECT_TRUE(Controls.get());
	EXPECT_FALSE(Finished);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Voice), 4);
}

TEST_F(SoundStreaming, SyncUsesLatestMixerSilentPlaybackAndSeekPosition)
{
	const int Sample = CSoundVoiceTestAccess::LoadPcm(m_Sound, 48000, 1);
	ASSERT_GE(Sample, 0);
	const auto Voice = m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Voice.IsValid());
	const auto Sync = [&](float Offset) {
		const ISound::SVoiceUpdate aUpdates[] = {{Voice, Offset, vec2(0, 0), 1.0f}};
		m_Sound.UpdateVoices(aUpdates, &m_Cache);
		return CSoundVoiceTestAccess::CurrentFrame(m_Sound, Voice);
	};
	ASSERT_EQ(Sync(0.0f), 0);
	EXPECT_EQ(Sync(0.2f), 0);
	EXPECT_EQ(Sync(0.25f), 12000);
	ExpectAudible();
	EXPECT_EQ(Sync(0.05f), 2400);
	CSoundVoiceTestAccess::AdvanceWithoutDevice(m_Sound, 12000);
	EXPECT_EQ(Sync(0.05f), 2400);
	m_Sound.SetSampleCurrentTime(Sample, 0.5f);
	EXPECT_EQ(Sync(0.05f), 2400);
	m_Sound.SetVoiceTimeOffset(Voice, 0.5f);
	EXPECT_EQ(Sync(0.05f), 2400);
	EXPECT_EQ(Sync(0.75f), 36000);
	EXPECT_EQ(Sync(0.99f), 47520);
	EXPECT_EQ(Sync(1.0f), 47520);
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundStreaming, RepeatedHandleSeeksSeeEarlierChangesWithinAndAcrossBatches)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0));
	const ISound::SVoiceUpdate Reset{m_Old, 0.0f, vec2(0, 0), 1.0f};
	const ISound::SVoiceUpdate Forward{m_Old, 0.5f, vec2(0, 0), 1.0f};
	const ISound::SVoiceUpdate aInitial[] = {Reset};
	m_Sound.UpdateVoices(aInitial, &m_Cache);
	// 两次预检均看到起点，第二次更新仍需基于第一次定位后的游标判断。
	const ISound::SVoiceUpdate aSameBatch[] = {Forward, {m_Old, 0.45f, vec2(0, 0), 1.0f}};
	m_Sound.UpdateVoices(aSameBatch, &m_Cache);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 24000);
	std::array<ISound::SVoiceUpdate, ISound::VOICE_BATCH_SIZE + 1> aAcrossBatches;
	aAcrossBatches.fill(Forward);
	aAcrossBatches.back() = Reset;
	m_Sound.UpdateVoices(aAcrossBatches, &m_Cache);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 0);
}

TEST_F(SoundStreaming, MixedBatchRestoresAnEarlierSeekAndReportsCompletionInSubmissionOrder)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0));
	const auto Other = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Other.IsValid());
	const ISound::SVoiceUpdate Origin{m_Old, 0.0f, vec2(0, 0), 1.0f};
	const ISound::SVoiceUpdate aInitial[] = {Origin, {Other, 0.0f, vec2(0, 0), 1.0f}};
	m_Sound.UpdateVoices(aInitial, &m_Cache);

	bool EndedThenPlaying = true;
	bool PlayingThenEnded = false;
	std::array<ISound::SVoiceUpdate, ISound::VOICE_BATCH_SIZE> aUpdates;
	aUpdates.fill(Origin);
	aUpdates[0] = {{}, -1.0f, vec2(0, 0), 1.0f, &EndedThenPlaying};
	aUpdates[1].m_pFinished = &EndedThenPlaying;
	aUpdates[2].m_TimeOffset = 0.5f;
	// 第三项先定位到中段。后面指向起点的更新在预检时看似没变，仍必须撤销这次定位。
	aUpdates[4].m_pFinished = &PlayingThenEnded;
	aUpdates[aUpdates.size() - 2] = {Other, 0.75f, vec2(0, 0), 1.0f};
	aUpdates.back() = {{}, -1.0f, vec2(0, 0), 1.0f, &PlayingThenEnded};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_FALSE(EndedThenPlaying);
	EXPECT_TRUE(PlayingThenEnded);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 0);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Other), 36000);
}

TEST_F(SoundStreaming, ShorterDeviceBlockRechecksSeekTolerance)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0));
	ASSERT_TRUE(CSoundVoiceTestAccess::ResizeBlock(m_Sound, 16384));
	const ISound::SVoiceUpdate aUpdates[] = {{m_Old, 0.25f, vec2(0, 0), 1.0f}};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 0);
	ASSERT_TRUE(CSoundVoiceTestAccess::ResizeBlock(m_Sound, 4));
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 12000);
}

TEST_F(SoundStreaming, ExternalControlsAndOtherSubmittersCannotLeaveStaleParameters)
{
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	const auto Voice = m_Sound.PlayAt(0, m_SampleId, ISound::FLAG_LOOP, 1.0f, vec2(0, 0));
	ASSERT_TRUE(Voice.IsValid());
	const ISound::SVoiceUpdate aUpdates[] = {{Voice, -1.0f, vec2(0, 0), 1.0f}};
	const ISound::SVoiceUpdate aMuted[] = {{Voice, -1.0f, vec2(0, 0), 0.0f}};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	m_Sound.SetVoiceVolume(Voice, 0.0f);
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ExpectAudible();
	m_Sound.SetVoicePosition(Voice, vec2(5000, 0));
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ExpectAudible();
	ISound::CVoiceUpdateCache Other;
	m_Sound.UpdateVoices(aMuted, &Other);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ExpectAudible();
	m_Sound.UpdateVoices(aMuted);
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ExpectAudible();
	const ISound::SVoiceUpdate aRepeated[] = {aMuted[0], aUpdates[0]};
	m_Sound.UpdateVoices(aRepeated, &m_Cache);
	ExpectAudible();
}

TEST_F(SoundStreaming, EndedMutedVoiceDoesNotSilenceItsReusedSlot)
{
	ASSERT_NO_FATAL_FAILURE(FillVoices(0));
	bool Finished = false;
	const ISound::SVoiceUpdate aUpdates[] = {{m_Old, 0.0f, vec2(0, 0), 0.0f, &Finished}};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_FALSE(Finished);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	ASSERT_NO_FATAL_FAILURE(PlayReplacement(0));
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_TRUE(Finished);
	ExpectAudible();
}

TEST_F(SoundStreaming, PauseAndUnloadEndTrackedVoicesWithoutResettingResumePosition)
{
	auto Voice = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Voice.IsValid());
	bool Finished = true;
	ISound::SVoiceUpdate aUpdates[] = {{Voice, -1.0f, vec2(0, 0), 1.0f, &Finished}};
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	ExpectAudible();
	m_Sound.Pause(m_SampleId);
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_TRUE(Finished);
	Voice = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(Voice.IsValid());
	aUpdates[0].m_Voice = Voice;
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_FALSE(Finished);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Voice), 4);
	m_Sound.UnloadSample(m_SampleId);
	m_Sound.UpdateVoices(aUpdates, &m_Cache);
	EXPECT_TRUE(Finished);
	m_SampleId = CSoundVoiceTestAccess::LoadPcm(m_Sound);
	ASSERT_GE(m_SampleId, 0);
}

TEST_F(SoundStreaming, OverlappingFieldsKeepIndependentGainsAndTrackTheListener)
{
	// 这些样本经过主音量换算恰为整数，先单独混音再逐项相加可直接对照同时播放。
	const short aPcm[] = {12928, 12928, 12928, 12928};
	const int Sample = m_Sound.LoadRawPcmFromMem(aPcm, 4, 48000, 1, true, "fields");
	ASSERT_GE(Sample, 0);
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	const auto Play = [&](int Index) {
		ISound::SVoiceStart Start;
		Start.m_Falloff = Index == 2 ? 1.0f : 0.25f;
		Start.m_Circle.m_Radius = Index == 3 ? 10.0f : 100.0f;
		if(Index >= 4)
		{
			Start.m_Shape = ISound::SHAPE_RECTANGLE;
			Start.m_Rectangle = {200.0f, Index == 6 ? 10.0f : 60.0f};
		}
		const int Flags = Index == 1 || Index == 5 ? ISound::FLAG_NO_PANNING : 0;
		return m_Sound.PlayAt(0, Sample, Flags, (Index + 1) * 0.03f, vec2(50, 20), &Start);
	};
	for(const vec2 Listener : {vec2(0, 0), vec2(110, 35)})
	{
		m_Sound.SetListenerPosition(Listener);
		std::array<int, 8> aExpected{};
		for(int Index = 0; Index < 7; ++Index)
		{
			ASSERT_TRUE(Play(Index).IsValid());
			const auto aSingle = Mix();
			for(size_t i = 0; i < aSingle.size(); ++i)
				aExpected[i] += aSingle[i];
		}
		ASSERT_NE(aExpected[0], aExpected[1]);
		for(int Index = 0; Index < 7; ++Index)
			ASSERT_TRUE(Play(Index).IsValid());
		const auto aCombined = Mix();
		for(size_t i = 0; i < aCombined.size(); ++i)
			EXPECT_EQ(aCombined[i], aExpected[i]);
	}
	m_Sound.UnloadSample(Sample);
}

TEST_F(SoundVoiceHandle, PausePreservesResumePositionAndRejectsOldHandle)
{
	FillVoices();
	ExpectAudible();
	m_Sound.Pause(m_SampleId);
	PlayReplacement();
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 4.0f / 48000.0f);
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, StopRejectsOldHandleAfterSlotReuse)
{
	FillVoices();
	m_Sound.Stop(m_SampleId);
	PlayReplacement();
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, StopAllRejectsOldHandleAfterSlotReuse)
{
	ReplaceStoppedVoice();
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, UnloadAndReloadDoNotReviveOldHandle)
{
	FillVoices();
	m_Sound.UnloadSample(m_SampleId);
	m_SampleId = CSoundVoiceTestAccess::LoadPcm(m_Sound);
	ASSERT_GE(m_SampleId, 0);
	PlayReplacement();
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, NaturalEndRejectsOldHandleAfterSlotReuse)
{
	FillVoices(0);
	ExpectAudible();
	ExpectAudible();
	PlayReplacement();
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, StopVoiceRejectsOldHandleAfterSlotReuse)
{
	FillVoices();
	m_Sound.StopVoice(m_Old);
	PlayReplacement();
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, OldVolumeCannotMuteReplacement)
{
	ReplaceStoppedVoice();
	m_Sound.SetVoiceVolume(m_Old, 0.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, OldPositionCannotMoveReplacementOutOfRange)
{
	ReplaceStoppedVoice();
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	m_Sound.SetVoicePosition(m_Old, vec2(5000.0f, 0.0f));
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, OldFalloffCannotChangeReplacement)
{
	ReplaceStoppedVoice(ISound::FLAG_LOOP, vec2(750.0f, 0.0f));
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	const auto aBefore = Mix();
	ASSERT_GT(aBefore[0], 0);
	m_Sound.SetVoiceFalloff(m_Old, 1.0f);
	EXPECT_EQ(Mix(), aBefore);
}

TEST_F(SoundVoiceHandle, OldCircleCannotMuteReplacement)
{
	ReplaceStoppedVoice();
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	m_Sound.SetVoiceCircle(m_Old, 0.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, OldRectangleCannotMuteReplacement)
{
	ReplaceStoppedVoice();
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	m_Sound.SetVoiceRectangle(m_Old, 0.0f, 0.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, OldTimeOffsetCannotSeekReplacement)
{
	ReplaceStoppedVoice(0);
	ExpectAudible();
	m_Sound.SetVoiceTimeOffset(m_Old, 1.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 4.0f / 48000.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, CurrentHandleStillChangesItsOwnVolume)
{
	ReplaceStoppedVoice();
	m_Sound.SetVoiceVolume(m_Replacement, 0.0f);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	m_Sound.SetVoiceVolume(m_Replacement, 1.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, CurrentHandleStillStopsItsOwnPlayback)
{
	ReplaceStoppedVoice();
	m_Sound.StopVoice(m_Replacement);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
}

TEST_F(SoundVoiceHandle, RepeatedStopWithOldHandleKeepsReplacementPlaying)
{
	ReplaceStoppedVoice();
	m_Sound.StopVoice(m_Old);
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, GlobalStopThenOwnerCleanupKeepsLoopResumePosition)
{
	FillVoices();
	ExpectAudible();
	m_Sound.StopAll();
	m_Sound.StopVoice(m_Old);
	PlayReplacement();
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 4.0f / 48000.0f);
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, SingleStereoFrameIsMixedBeforePlaybackEnds)
{
	m_Sound.UnloadSample(m_SampleId);
	m_SampleId = CSoundVoiceTestAccess::LoadPcm(m_Sound, 1, 2);
	ASSERT_GE(m_SampleId, 0);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	const auto aOutput = Mix();
	EXPECT_GT(aOutput[0], 0);
	EXPECT_EQ(aOutput[0], aOutput[1]);
	for(size_t i = 2; i < aOutput.size(); ++i)
		EXPECT_EQ(aOutput[i], 0);
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
}

TEST_F(SoundVoiceHandle, SingleMonoFrameIsMixedToBothChannels)
{
	m_Sound.UnloadSample(m_SampleId);
	m_SampleId = CSoundVoiceTestAccess::LoadPcm(m_Sound, 1, 1);
	ASSERT_GE(m_SampleId, 0);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	const auto aOutput = Mix();
	EXPECT_GT(aOutput[0], 0);
	EXPECT_EQ(aOutput[0], aOutput[1]);
	for(size_t i = 2; i < aOutput.size(); ++i)
		EXPECT_EQ(aOutput[i], 0);
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
}

TEST_F(SoundVoiceHandle, SeekingToEndEndsPlaybackWithoutMixingSampleData)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, 0, 1.0f).IsValid());
	m_Sound.SetSampleCurrentTime(m_SampleId, 1.0f);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
}

TEST_F(SoundVoiceHandle, LoopingSeekToEndResumesOnTheFollowingMix)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	m_Sound.SetSampleCurrentTime(m_SampleId, 1.0f);
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, LongPreviewSeekEndsAtTheExactFrame)
{
	constexpr int NumFrames = (1 << 24) + 3;
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(NumFrames, 0, ISound::FLAG_PREVIEW));
	m_Sound.SetSampleCurrentTime(m_SampleId, 1.0f);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), NumFrames);
}

TEST_F(SoundVoiceHandle, PausedLongPreviewResumesAtTheExactEnd)
{
	constexpr int NumFrames = (1 << 24) + 1;
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(NumFrames, 0, ISound::FLAG_PREVIEW));
	m_Sound.Pause(m_SampleId);
	m_Sound.SetSampleCurrentTime(m_SampleId, 1.0f);

	const auto Resumed = m_Sound.Play(0, m_SampleId, ISound::FLAG_PREVIEW, 1.0f);
	ASSERT_TRUE(Resumed.IsValid());
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, Resumed), NumFrames);
}

TEST_F(SoundVoiceHandle, PreviewSeekClampsFiniteFractionsToTheSample)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_PREVIEW, 1.0f).IsValid());
	m_Sound.SetSampleCurrentTime(m_SampleId, -0.5f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 0.0f);
	m_Sound.SetSampleCurrentTime(m_SampleId, 1.5f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), m_Sound.GetSampleTotalTime(m_SampleId));
}

TEST_F(SoundVoiceHandle, NonFinitePreviewSeekPreservesTheCurrentPosition)
{
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_PREVIEW, 1.0f).IsValid());
	m_Sound.SetSampleCurrentTime(m_SampleId, 0.5f);
	const float Before = m_Sound.GetSampleCurrentTime(m_SampleId);
	m_Sound.SetSampleCurrentTime(m_SampleId, std::numeric_limits<float>::quiet_NaN());
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), Before);
	m_Sound.SetSampleCurrentTime(m_SampleId, std::numeric_limits<float>::infinity());
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), Before);
}

TEST_F(SoundVoiceHandle, TimeOffsetWithinThresholdKeepsTheCurrentTick)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 10000));
	m_Sound.SetVoiceTimeOffset(m_Old, 0.25f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 10000.0f / 48000.0f);
}

TEST_F(SoundVoiceHandle, TimeOffsetExactlyAtThresholdKeepsTheCurrentTick)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(96000, 26400));
	m_Sound.SetVoiceTimeOffset(m_Old, 0.75f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 26400.0f / 48000.0f);
}

TEST_F(SoundVoiceHandle, TimeOffsetBeyondThresholdMovesToTheRequestedTick)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(96000, 1000));
	m_Sound.SetVoiceTimeOffset(m_Old, 1.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 1.0f);
}

TEST_F(SoundVoiceHandle, LoopingTimeOffsetNearWrapKeepsTheCurrentTick)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 47000));
	m_Sound.SetVoiceTimeOffset(m_Old, 0.015625f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 47000.0f / 48000.0f);
}

TEST_F(SoundVoiceHandle, NonLoopingTimeOffsetNearWrapMovesToTheRequestedTick)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 47000, 0));
	m_Sound.SetVoiceTimeOffset(m_Old, 0.015625f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 0.015625f);
}

TEST_F(SoundVoiceHandle, TimeOffsetAfterFirstPassWrapsInsideTheLoopSection)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0, ISound::FLAG_LOOP, 12000));
	m_Sound.SetVoiceTimeOffset(m_Old, 1.5f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 0.75f);
}

TEST_F(SoundVoiceHandle, LargeMonoFrameCountsSynchronizeWithoutSignedIntermediateOverflow)
{
	struct SCase
	{
		int m_Current;
		float m_Offset;
		int m_Expected;
	};
	for(const SCase &Case : {SCase{1500000000, 32768.0f, 1572864000}, SCase{1572864000, 31250.0f, 1500000000}})
	{
		SCOPED_TRACE(Case.m_Current);
		ASSERT_NO_FATAL_FAILURE(PrepareTiming(1800000000, Case.m_Current));
		m_Sound.SetVoiceTimeOffset(m_Old, Case.m_Offset);
		EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), Case.m_Expected / 48000.0f);
		m_Sound.StopVoice(m_Old);
	}
}

TEST_F(SoundVoiceHandle, NonLoopingTimeOffsetAfterTheSampleClampsToTheEnd)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0, 0));
	m_Sound.SetVoiceTimeOffset(m_Old, 2.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 1.0f);
}

TEST_F(SoundVoiceHandle, VoiceBatchKeepsLoopAndThresholdRules)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTiming(48000, 0, ISound::FLAG_LOOP, 12000));
	const ISound::SVoiceUpdate aUpdates[] = {{m_Old, 1.25f, vec2(0, 0), 1.0f}};
	m_Sound.UpdateVoices(aUpdates);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 24000);
	const ISound::SVoiceUpdate aClose[] = {{m_Old, 0.51f, vec2(0, 0), 1.0f}};
	m_Sound.UpdateVoices(aClose);
	EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 24000);
	for(const auto Offset : {-1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::max(), std::numeric_limits<float>::quiet_NaN()})
	{
		const ISound::SVoiceUpdate aKeepPosition[] = {{m_Old, Offset, vec2(0, 0), 1.0f}};
		m_Sound.UpdateVoices(aKeepPosition);
		EXPECT_EQ(CSoundVoiceTestAccess::CurrentFrame(m_Sound, m_Old), 24000);
	}
}

TEST_F(SoundVoiceHandle, VoiceBatchRejectsStaleHandlesAndKeepsOrderAcrossLockSlices)
{
	ReplaceStoppedVoice();
	m_Sound.SetChannel(0, 1.0f, 1.0f);
	std::array<ISound::SVoiceUpdate, ISound::VOICE_BATCH_SIZE + 1> aUpdates{};
	aUpdates[0] = {m_Old, 0.0f, vec2(5000, 0), 0.0f};
	m_Sound.UpdateVoices(aUpdates);
	ExpectAudible();
	aUpdates[0] = {m_Replacement, 0.0f, vec2(5000, 0), 1.0f};
	m_Sound.UpdateVoices(aUpdates);
	for(short Sample : Mix())
		EXPECT_EQ(Sample, 0);
	aUpdates.back() = {m_Replacement, 0.0f, vec2(0, 0), 1.0f};
	m_Sound.UpdateVoices(aUpdates);
	ExpectAudible();
	aUpdates.back().m_Volume = 0.0f;
	m_Sound.UpdateVoices(aUpdates);
	for(short Sample : Mix())
		EXPECT_EQ(Sample, 0);
}

TEST_F(SoundVoiceHandle, SharedPcmKeepsSeparatePausePositionsAndSurvivesSlotUnload)
{
	EXPECT_EQ(m_Sound.RegisterSample({}), -1);
	EXPECT_EQ(m_Sound.RegisterSample(CSoundVoiceTestAccess::SampleAtRate(m_Sound, m_SampleId, 44100)), -1);
	auto Decoded = CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId);
	const int Second = m_Sound.RegisterSample(Decoded);
	Decoded = {};
	ASSERT_GE(Second, 0);
	ASSERT_NE(Second, m_SampleId);
	EXPECT_TRUE(CSoundVoiceTestAccess::SamePcm(m_Sound, m_SampleId, Second));
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	ExpectAudible();
	m_Sound.Pause(m_SampleId);
	ASSERT_TRUE(m_Sound.Play(0, Second, ISound::FLAG_LOOP, 1.0f).IsValid());
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(Second), 0.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 4.0f / 48000.0f);
	m_Sound.UnloadSample(m_SampleId);
	m_SampleId = Second;
	ExpectAudible();
}

TEST_F(SoundVoiceHandle, UnloadBatchStopsOnlyOwnedVoicesAndReturnsSlotsOnce)
{
	const auto Decoded = CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId);
	const int First = m_Sound.RegisterSample(Decoded);
	const int Second = m_Sound.RegisterSample(Decoded);
	ASSERT_GE(First, 0);
	ASSERT_GE(Second, 0);
	ASSERT_NE(First, Second);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, First, ISound::FLAG_LOOP, 1.0f).IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Second, ISound::FLAG_LOOP, 1.0f).IsValid());
	std::array<int, 65> aRetire;
	aRetire.fill(-1);
	aRetire.front() = First;
	aRetire[1] = First;
	aRetire.back() = Second;
	m_Sound.UnloadSamples(aRetire);
	EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
	ExpectAudible();
	const int Reused = m_Sound.RegisterSample(Decoded);
	const int ReusedAgain = m_Sound.RegisterSample(Decoded);
	ASSERT_EQ(Reused, Second);
	ASSERT_EQ(ReusedAgain, First);
	EXPECT_FALSE(m_Sound.IsPlaying(Reused));
	EXPECT_FALSE(m_Sound.IsPlaying(ReusedAgain));
	const int Third = m_Sound.RegisterSample(Decoded);
	ASSERT_GE(Third, 0);
	EXPECT_NE(Third, First);
	EXPECT_NE(Third, Second);
	const int aRest[] = {Reused, ReusedAgain, Third};
	m_Sound.UnloadSamples(aRest);
}

namespace
{
	// 只替换 Opus 编码边界，地图读取、请求队列、混音器注册和独立槽位使用生产实现。
	class CMapSoundCodec final : public CSound
	{
		CSound &m_Mixer;
		CDecodedSample m_Sample;

	public:
		mutable int m_Decodes = 0;
		int m_Registrations = 0;
		std::weak_ptr<IJob> m_CancelDuringDecode;

		CMapSoundCodec(CSound &Mixer, int SampleId) :
			m_Mixer(Mixer), m_Sample(CSoundVoiceTestAccess::Decoded(Mixer, SampleId)) {}
		CDecodedSample PrepareOpusSample(const void *pData, unsigned Size, const char *, const IJob *) const override
		{
			if(Size != 4 || !pData || static_cast<const unsigned char *>(pData)[0] != 42)
				return {};
			++m_Decodes;
			if(auto pJob = m_CancelDuringDecode.lock())
				pJob->Abort();
			return m_Sample;
		}
		int RegisterSample(const CDecodedSample &Sample) override
		{
			++m_Registrations;
			return m_Mixer.RegisterSample(Sample);
		}
	};
}

TEST_F(SoundVoiceHandle, MapSoundJobDecodesEachBlockOrPathOnceAndPublishesSeparateSlots)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder("mapres", IStorage::TYPE_SAVE));
	const uint8_t aData[] = {42, 1, 2, 3};
	auto File = pStorage->OpenFile("mapres/source.opus", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_EQ(io_write(File, aData, sizeof(aData)), sizeof(aData));
	ASSERT_EQ(io_close(File), 0);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "samples.map"));
	const int Version = 1;
	Writer.AddItem(0, 0, sizeof(Version), &Version);
	const int Data = Writer.AddData(sizeof(aData), aData);
	const int Name = Writer.AddDataString("source");
	const int OtherName = Writer.AddDataString("source");
	ASSERT_TRUE(Writer.Finish());

	CMapSoundCodec Codec(m_Sound, m_SampleId);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	std::vector<CQmMapSoundDecodeJob::SInput> vInputs = {
		{0, Name, Data, false}, {1, OtherName, Data, false}, {2, Name, -1, true}, {3, OtherName, -1, true}};
	auto pJob = std::make_shared<CQmMapSoundDecodeJob>(&Codec, pStorage.get(), "samples.map", std::move(vInputs), true);
	std::array<int, 4> aIds{-1, -1, -1, -1};
	EXPECT_FALSE(pJob->Publish(aIds));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(Codec.m_Decodes, 2);
	EXPECT_EQ(Codec.m_Registrations, 0);
	ASSERT_TRUE(pJob->Publish(aIds));
	EXPECT_FALSE(pJob->Publish(aIds));
	EXPECT_EQ(Codec.m_Registrations, 4);
	pJob.reset();
	for(size_t i = 0; i < aIds.size(); ++i)
	{
		ASSERT_GE(aIds[i], 0);
		for(size_t j = 0; j < i; ++j)
			EXPECT_NE(aIds[i], aIds[j]);
		EXPECT_TRUE(CSoundVoiceTestAccess::SamePcm(m_Sound, m_SampleId, aIds[i]));
		m_Sound.UnloadSample(aIds[i]);
	}
}

TEST_F(SoundVoiceHandle, StoppedPoolLeavesRejectedJobCancelledAndDecodesFreshInlineCopy)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "inline.map"));
	const int Version = 1;
	Writer.AddItem(0, 0, sizeof(Version), &Version);
	const uint8_t aData[] = {42, 1, 2, 3};
	const int Data = Writer.AddData(sizeof(aData), aData);
	ASSERT_TRUE(Writer.Finish());
	CMapSoundCodec Codec(m_Sound, m_SampleId);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Pool.Shutdown();
	std::vector<CQmMapSoundDecodeJob::SInput> vInputs = {{0, -1, Data, false}};
	auto pRejected = std::make_shared<CQmMapSoundDecodeJob>(&Codec, pStorage.get(), "inline.map", std::move(vInputs), true);
	ASSERT_FALSE(Pool.TryAdd(pRejected));
	ASSERT_TRUE(pRejected->Finished());
	ASSERT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	ASSERT_EQ(Codec.m_Decodes, 0);

	auto pRetry = pRejected->DecodeRejectedInline();
	ASSERT_NE(pRetry, pRejected);
	EXPECT_TRUE(pRetry->Ready());
	EXPECT_TRUE(pRetry->Successful());
	EXPECT_EQ(Codec.m_Decodes, 1);
	std::array<int, 1> aIds{-1};
	EXPECT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(pRejected->Publish(aIds));
	ASSERT_TRUE(pRetry->Publish(aIds));
	ASSERT_GE(aIds[0], 0);
	EXPECT_EQ(Codec.m_Registrations, 1);
	ASSERT_TRUE(m_Sound.Play(0, aIds[0], ISound::FLAG_LOOP, 1.0f).IsValid());
	ExpectAudible();
	m_Sound.UnloadSamples(aIds);
}

TEST_F(SoundVoiceHandle, AbortedMapSoundJobNeverRegistersPartialSamples)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "cancel.map"));
	const int Version = 1;
	Writer.AddItem(0, 0, sizeof(Version), &Version);
	const uint8_t aData[] = {42, 1, 2, 3};
	const int First = Writer.AddData(sizeof(aData), aData);
	const int Second = Writer.AddData(sizeof(aData), aData);
	ASSERT_TRUE(Writer.Finish());
	CMapSoundCodec Codec(m_Sound, m_SampleId);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	std::vector<CQmMapSoundDecodeJob::SInput> vInputs = {{0, -1, First, false}, {1, -1, Second, false}};
	auto pJob = std::make_shared<CQmMapSoundDecodeJob>(&Codec, pStorage.get(), "cancel.map", std::move(vInputs), false);
	Codec.m_CancelDuringDecode = pJob;
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	ASSERT_EQ(pJob->State(), IJob::STATE_ABORTED);
	std::array<int, 2> aIds{-1, -1};
	EXPECT_FALSE(pJob->Publish(aIds));
	EXPECT_EQ(Codec.m_Decodes, 1);
	EXPECT_EQ(Codec.m_Registrations, 0);
	EXPECT_EQ(aIds[0], -1);
	EXPECT_EQ(aIds[1], -1);
}

TEST_F(SoundVoiceHandle, SoundPackCommitExchangesPcmResetsPlaybackAndFillsMissingSlot)
{
	const int Other = CSoundVoiceTestAccess::LoadPcm(m_Sound, 16);
	ASSERT_GE(Other, 0);
	m_Old = m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f);
	ASSERT_TRUE(m_Old.IsValid());
	ASSERT_TRUE(m_Sound.Play(0, Other, ISound::FLAG_LOOP, 1.0f).IsValid());
	ExpectAudible();
	ISound::SSoundPackSample aPack[] = {
		{m_SampleId, CSoundVoiceTestAccess::Decoded(m_Sound, Other)},
		{-1, CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId)}};
	m_Sound.SnapshotSoundPack(aPack);
	ASSERT_TRUE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_EQ(aPack[0].m_Id, m_SampleId);
	ASSERT_GE(aPack[1].m_Id, 0);
	EXPECT_NE(aPack[1].m_Id, Other);
	EXPECT_NE(aPack[1].m_Id, m_SampleId);
	EXPECT_TRUE(CSoundVoiceTestAccess::SamePcm(m_Sound, m_SampleId, Other));
	EXPECT_FLOAT_EQ(aPack[0].m_Sample.TotalTime(), 8.0f / 48000.0f);
	EXPECT_FALSE(aPack[1].m_Sample.IsLoaded());
	EXPECT_FLOAT_EQ(m_Sound.GetSampleTotalTime(aPack[1].m_Id), 8.0f / 48000.0f);
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_FALSE(m_Sound.IsPlaying(Other));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(m_SampleId), 0.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleCurrentTime(Other), 4.0f / 48000.0f);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	m_Sound.StopVoice(m_Old);
	ExpectAudible();
	m_Sound.UnloadSample(aPack[1].m_Id);
	m_Sound.UnloadSample(Other);
}

TEST_F(SoundVoiceHandle, InvalidSoundPackCannotPartiallyReplaceOrStopCurrentPlayback)
{
	const int Other = CSoundVoiceTestAccess::LoadPcm(m_Sound, 16);
	ASSERT_GE(Other, 0);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	ISound::SSoundPackSample aPack[] = {
		{m_SampleId, CSoundVoiceTestAccess::Decoded(m_Sound, Other)},
		{-1, CSoundVoiceTestAccess::SampleAtRate(m_Sound, m_SampleId, 44100)}};
	m_Sound.SnapshotSoundPack(aPack);
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_EQ(aPack[1].m_Id, -1);
	EXPECT_FLOAT_EQ(aPack[0].m_Sample.TotalTime(), 16.0f / 48000.0f);
	aPack[1].m_Sample = {};
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	aPack[1] = {m_SampleId, CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId)};
	m_Sound.SnapshotSoundPack(aPack);
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	aPack[1].m_Id = CSoundVoiceTestAccess::SampleCount();
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleTotalTime(m_SampleId), 8.0f / 48000.0f);
	EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
	ExpectAudible();
	m_Sound.UnloadSample(Other);
}

TEST_F(SoundVoiceHandle, FullMixerCanReplaceExistingSoundPackButCannotPartiallyAddSamples)
{
	const auto Original = CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId);
	const int Other = CSoundVoiceTestAccess::LoadPcm(m_Sound, 12);
	ASSERT_GE(Other, 0);
	std::vector<int> vUsed{Other};
	for(int i = 2; i < CSoundVoiceTestAccess::SampleCount(); ++i)
	{
		const int Id = m_Sound.RegisterSample(Original);
		ASSERT_GE(Id, 0);
		vUsed.push_back(Id);
	}
	ASSERT_EQ(m_Sound.RegisterSample(Original), -1);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	ISound::SSoundPackSample aPack[] = {
		{m_SampleId, CSoundVoiceTestAccess::Decoded(m_Sound, Other)},
		{-1, Original}};
	m_Sound.SnapshotSoundPack(aPack);
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleTotalTime(m_SampleId), 8.0f / 48000.0f);
	aPack[1].m_Id = Other;
	m_Sound.SnapshotSoundPack(aPack);
	ASSERT_TRUE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_FALSE(m_Sound.IsPlaying(m_SampleId));
	EXPECT_FLOAT_EQ(m_Sound.GetSampleTotalTime(m_SampleId), 12.0f / 48000.0f);
	EXPECT_FLOAT_EQ(m_Sound.GetSampleTotalTime(Other), 8.0f / 48000.0f);
	EXPECT_EQ(m_Sound.RegisterSample(Original), -1);
	m_Sound.UnloadSamples(vUsed);
}

TEST_F(SoundVoiceHandle, RawStereoConversionCopiesSelectedPairsBeforeCallerReleasesSource)
{
	std::array<short, 12> aSource{1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6};
	const int Id = m_Sound.LoadRawPcmFromMem(aSource.data(), 6, 72000, 2, true, "raw");
	ASSERT_GE(Id, 0);
	aSource.fill(0);
	EXPECT_EQ(CSoundVoiceTestAccess::Pcm(m_Sound, Id), (std::vector<short>{1, -1, 2, -2, 4, -4, 5, -5}));
	m_Sound.UnloadSample(Id);
}

TEST_F(SoundVoiceHandle, SoundPackReuseRequiresExactFileContentsFormatAndMixRate)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	const auto Store = [&](const std::vector<unsigned char> &vData) {
		auto File = pStorage->OpenFile("sample.wv", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(!File)
			return false;
		const bool Written = io_write(File, vData.data(), static_cast<unsigned>(vData.size())) == vData.size();
		return io_close(File) == 0 && Written;
	};
	// 只构造上一轮解码的来源和 PCM。故意使用无法独立解码的文件，便于区分复用与重新解码。
	std::vector<unsigned char> vData(256 * 1024 + 7, 0);
	ASSERT_TRUE(Store(vData));
	const auto Format = ISound::ESampleFormat::WAVPACK;
	CSoundVoiceTestAccess::BindFileSample(m_Sound, pStorage.get(), m_SampleId, Format, sha256(vData.data(), vData.size()));
	ISound::SSoundPackSample aPack[] = {{m_SampleId, {}}, {-1, {}}};
	m_Sound.SnapshotSoundPack(aPack);
	ASSERT_TRUE(aPack[0].m_Sample.IsLoaded());
	EXPECT_FALSE(aPack[1].m_Sample.IsLoaded());
	const auto Load = [&](ISound::ESampleFormat Codec, const ISound::CDecodedSample &Previous) {
		return m_Sound.PrepareSampleFile("sample.wv", IStorage::TYPE_SAVE, Codec, nullptr, &Previous);
	};
	const auto Cached = Load(Format, aPack[0].m_Sample);
	const int Alias = m_Sound.RegisterSample(Cached);
	ASSERT_GE(Alias, 0);
	EXPECT_TRUE(CSoundVoiceTestAccess::SamePcm(m_Sound, m_SampleId, Alias));
	m_Sound.UnloadSample(Alias);
	EXPECT_FALSE(Load(ISound::ESampleFormat::OPUS, aPack[0].m_Sample).IsLoaded());
	EXPECT_FALSE(Load(Format, CSoundVoiceTestAccess::SampleAtRate(m_Sound, m_SampleId, 44100)).IsLoaded());
	vData.back() = 1;
	ASSERT_TRUE(Store(vData));
	EXPECT_FALSE(Load(Format, aPack[0].m_Sample).IsLoaded());
	CSoundVoiceTestAccess::BindFileSample(m_Sound, nullptr, m_SampleId, ISound::ESampleFormat::NONE, {});
}

TEST_F(SoundVoiceHandle, DelayedSoundPackCannotReplaceAReissuedIdEvenWithTheSamePcm)
{
	const auto Same = CSoundVoiceTestAccess::Decoded(m_Sound, m_SampleId);
	ISound::SSoundPackSample aPack[] = {{m_SampleId, Same}};
	m_Sound.SnapshotSoundPack(aPack);
	m_Sound.UnloadSample(m_SampleId);
	ASSERT_EQ(m_Sound.RegisterSample(Same), m_SampleId);
	ASSERT_TRUE(m_Sound.Play(0, m_SampleId, ISound::FLAG_LOOP, 1.0f).IsValid());
	EXPECT_FALSE(m_Sound.ReplaceSoundPack(aPack));
	EXPECT_TRUE(m_Sound.IsPlaying(m_SampleId));
	ExpectAudible();
}
