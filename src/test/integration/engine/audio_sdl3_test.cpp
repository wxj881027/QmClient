// 使用真实 SDL 音频转换流，验证应用混音入口，不访问硬件或用户配置。
#include <base/time.h>

#include <engine/client/audio_sdl3.h>
#include <engine/client/sound.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
	class Sdl3AudioStream : public ::testing::Test
	{
	protected:
		std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> m_pStream{nullptr, SDL_DestroyAudioStream};
		void SetUp() override
		{
			SDL_AudioSpec Spec{};
			Spec.format = SDL_AUDIO_S16;
			Spec.channels = 2;
			Spec.freq = 48000;
			m_pStream.reset(SDL_CreateAudioStream(&Spec, &Spec));
			ASSERT_NE(m_pStream, nullptr) << SDL_GetError();
		}
	};
}

TEST_F(Sdl3AudioStream, LargeDeviceRequestUsesBoundedChunksAndPreservesSamples)
{
	std::array<int16_t, 8> aBuffer{};
	std::vector<int> vChunkFrames;
	int Sample = 0;
	ASSERT_TRUE(FillSdlAudioStream(m_pStream.get(), 40, 2, aBuffer.data(), 4, [&](int16_t *pBuffer, int Frames) {
		vChunkFrames.push_back(Frames);
		for(int i = 0; i < Frames * 2; ++i)
			pBuffer[i] = ++Sample;
	}));
	EXPECT_EQ(vChunkFrames, (std::vector<int>{4, 4, 2}));
	ASSERT_EQ(SDL_GetAudioStreamAvailable(m_pStream.get()), 40);
	std::array<int16_t, 20> aOutput{};
	ASSERT_EQ(SDL_GetAudioStreamData(m_pStream.get(), aOutput.data(), sizeof(aOutput)), sizeof(aOutput));
	for(size_t i = 0; i < aOutput.size(); ++i)
		EXPECT_EQ(aOutput[i], i + 1);
}

TEST_F(Sdl3AudioStream, PartialFrameRequestSuppliesACompleteInterleavedFrame)
{
	std::array<int16_t, 2> aBuffer{};
	int Calls = 0;
	ASSERT_TRUE(FillSdlAudioStream(m_pStream.get(), 1, 2, aBuffer.data(), 1, [&](int16_t *pBuffer, int Frames) {
		++Calls;
		EXPECT_EQ(Frames, 1);
		pBuffer[0] = 123;
		pBuffer[1] = -123;
	}));
	EXPECT_EQ(Calls, 1);
	std::array<int16_t, 2> aOutput{};
	ASSERT_EQ(SDL_GetAudioStreamData(m_pStream.get(), aOutput.data(), sizeof(aOutput)), sizeof(aOutput));
	EXPECT_EQ(aOutput, (std::array<int16_t, 2>{123, -123}));
}

TEST_F(Sdl3AudioStream, EmptyRequestsDoNotMixOrAppendData)
{
	std::array<int16_t, 2> aBuffer{};
	for(int Bytes : {0, -1})
		EXPECT_TRUE(FillSdlAudioStream(m_pStream.get(), Bytes, 2, aBuffer.data(), 1, [](int16_t *, int) { FAIL() << "empty request mixed audio"; }));
	EXPECT_EQ(SDL_GetAudioStreamAvailable(m_pStream.get()), 0);
}

TEST_F(Sdl3AudioStream, InvalidBufferAndChannelLimitsFailWithoutCallingMixer)
{
	std::array<int16_t, 2> aBuffer{};
	const auto NeverMix = [](int16_t *, int) { FAIL() << "invalid buffer mixed audio"; };
	EXPECT_FALSE(FillSdlAudioStream(m_pStream.get(), 4, 2, aBuffer.data(), 0, NeverMix));
	EXPECT_FALSE(FillSdlAudioStream(m_pStream.get(), 4, 0, aBuffer.data(), 1, NeverMix));
	EXPECT_FALSE(FillSdlAudioStream(m_pStream.get(), 4, 3, aBuffer.data(), 1, NeverMix));
	EXPECT_FALSE(FillSdlAudioStream(m_pStream.get(), 4, 2, aBuffer.data(), INT_MAX, NeverMix));
	EXPECT_FALSE(FillSdlAudioStream(m_pStream.get(), 4, 2, nullptr, 1, NeverMix));
	EXPECT_FALSE(FillSdlAudioStream(nullptr, 4, 2, aBuffer.data(), 1, NeverMix));
	EXPECT_EQ(SDL_GetAudioStreamAvailable(m_pStream.get()), 0);
}

TEST_F(Sdl3AudioStream, SwitchingBetweenStereoAndHandsFreePreservesPlayback)
{
	std::array<int16_t, 256> aChunk{};
	for(int Rate : {48000, 8000, 16000, 48000})
	{
		const int Channels = Rate == 48000 ? 2 : 1;
		const SDL_AudioSpec Device{SDL_AUDIO_S16, Channels, Rate};
		ASSERT_TRUE(SDL_SetAudioStreamFormat(m_pStream.get(), nullptr, &Device)) << SDL_GetError();
		// 始终按游戏的 48 kHz 双声道送入 20 ms，输出跟随设备格式。
		ASSERT_TRUE(FillSdlPlaybackAudioStream(m_pStream.get(), 960 * 2 * sizeof(int16_t), 2, aChunk.data(), aChunk.size() / 2,
			[](int16_t *pBuffer, int Frames) {
				std::fill_n(pBuffer, Frames * 2, int16_t{2048});
			}));
		ASSERT_TRUE(SDL_FlushAudioStream(m_pStream.get()));
		std::vector<int16_t> vOutput(Rate / 50 * Channels);
		const int Bytes = static_cast<int>(vOutput.size() * sizeof(int16_t));
		ASSERT_EQ(SDL_GetAudioStreamData(m_pStream.get(), vOutput.data(), Bytes), Bytes) << Rate;
		EXPECT_NEAR(vOutput[vOutput.size() / 2], 2048, 4) << Rate;
		EXPECT_EQ(SDL_GetAudioStreamAvailable(m_pStream.get()), 0);
	}
}

TEST(Sdl3VoiceAudioStream, TwentyMillisecondMonoFrameKeepsDurationAcrossDeviceResampling)
{
	SDL_AudioSpec Application{SDL_AUDIO_S16, 1, 48000};
	SDL_AudioSpec Device{SDL_AUDIO_S16, 1, 24000};
	std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> pStream(SDL_CreateAudioStream(&Application, &Device), SDL_DestroyAudioStream);
	ASSERT_NE(pStream, nullptr) << SDL_GetError();
	std::array<int16_t, 960> aFrame{};
	ASSERT_TRUE(FillSdlAudioStream(pStream.get(), sizeof(aFrame), 1, aFrame.data(), aFrame.size(), [](int16_t *pBuffer, int Frames) {
		std::fill_n(pBuffer, Frames, 1000);
	}));
	ASSERT_TRUE(SDL_FlushAudioStream(pStream.get()));
	ASSERT_EQ(SDL_GetAudioStreamAvailable(pStream.get()), 480 * sizeof(int16_t));
	std::array<int16_t, 480> aDeviceFrame{};
	ASSERT_EQ(SDL_GetAudioStreamData(pStream.get(), aDeviceFrame.data(), sizeof(aDeviceFrame)), sizeof(aDeviceFrame));
	EXPECT_NEAR(aDeviceFrame[240], 1000, 2);
	EXPECT_EQ(SDL_GetAudioStreamAvailable(pStream.get()), 0);
}

TEST(Sdl3SoundShutdown, WithoutInitKeepsAnotherAudioOwner)
{
	bool HasDummyDriver = false;
	for(int Index = 0; Index < SDL_GetNumAudioDrivers(); ++Index)
		HasDummyDriver |= std::string_view(SDL_GetAudioDriver(Index)) == "dummy";
	if(!HasDummyDriver)
		GTEST_SKIP() << "SDL dummy audio driver unavailable";

	ASSERT_EQ(SDL_WasInit(SDL_INIT_AUDIO), 0u);
	const char *pOriginalDriver = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
	const auto OriginalDriver = pOriginalDriver != nullptr ? std::make_optional<std::string>(pOriginalDriver) : std::nullopt;
	ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
	const bool Initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
	SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
	const char *pRestoredDriver = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
	if(OriginalDriver && (pRestoredDriver == nullptr || *OriginalDriver != pRestoredDriver))
		SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, OriginalDriver->c_str(), SDL_HINT_OVERRIDE);
	ASSERT_TRUE(Initialized) << SDL_GetError();

	CSound Sound;
	Sound.Shutdown();
	EXPECT_NE(SDL_WasInit(SDL_INIT_AUDIO), 0u);
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

// 省去窗口和存储接口，使用生产混音器、事件监听、时钟检查和 SDL dummy 音频线程。
class CSoundDeviceTestAccess : public ::testing::Test
{
public:
	static bool PrepareMixer(CSound &Sound)
	{
		return Sound.InitPlayback(false, 48000, 4) == 0 && Sound.PrepareMixBuffers(4);
	}

	static void SetMasterVolume(CSound &Sound, int Volume)
	{
		Sound.m_SoundVolume.store(Volume, std::memory_order_relaxed);
	}

protected:
	CSound m_Sound;
	std::atomic<bool> m_HeardSample{false};
	std::optional<std::string> m_OriginalDriver;
	bool m_ChangedDriver = false;

	void SetUp() override
	{
		bool HasDummy = false;
		for(int i = 0; i < SDL_GetNumAudioDrivers(); ++i)
			HasDummy |= std::string_view(SDL_GetAudioDriver(i)) == "dummy";
		if(!HasDummy)
			GTEST_SKIP() << "SDL dummy audio driver unavailable";
		ASSERT_EQ(SDL_WasInit(SDL_INIT_AUDIO), 0u);
		if(const char *pOld = SDL_GetHint(SDL_HINT_AUDIO_DRIVER))
			m_OriginalDriver = pOld;
		ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
		m_ChangedDriver = true;
	}

	void TearDown() override
	{
		m_Sound.Shutdown();
		if(m_ChangedDriver)
		{
			SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
			const char *pRestored = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
			if(m_OriginalDriver && (!pRestored || *m_OriginalDriver != pRestored))
				SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, m_OriginalDriver->c_str(), SDL_HINT_OVERRIDE);
		}
	}

	int Start(bool Enabled = true) { return m_Sound.InitPlayback(Enabled, 48000, 512); }
	void Update(int Seconds) { m_Sound.UpdateDevice(time_get_impl() + Seconds * time_freq()); }
	SDL_AudioDeviceID Device() const { return m_Sound.m_pDevice ? SDL_GetAudioStreamDevice(m_Sound.m_pDevice) : 0; }

	void CheckSampleOutput()
	{
		std::array<short, 2048> aPcm;
		aPcm.fill(4096);
		const int Sample = m_Sound.LoadRawPcmFromMem(aPcm.data(), aPcm.size(), 48000, 1, false, "dummy");
		ASSERT_GE(Sample, 0);
		m_Sound.Play(0, Sample, ISound::FLAG_LOOP, 1.0f);
		ASSERT_TRUE(SDL_SetAudioPostmixCallback(Device(), PostMix, this)) << SDL_GetError();
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while(!m_HeardSample.load() && std::chrono::steady_clock::now() < Deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		EXPECT_TRUE(m_HeardSample.load());
	}

	static void SDLCALL PostMix(void *pUser, const SDL_AudioSpec *, float *pBuffer, int Bytes)
	{
		if(std::any_of(pBuffer, pBuffer + Bytes / sizeof(float), [](float Sample) { return Sample > 0.01f; }))
			static_cast<CSoundDeviceTestAccess *>(pUser)->m_HeardSample.store(true);
	}
};

namespace
{
	// 用真实转换流划分回调，在块间移动相机，不创建声卡线程或依赖调度时机。
	class ProjectedSound : public Sdl3AudioStream
	{
	protected:
		CSound m_Sound;
		int m_Sample = -1;
		int m_Puts = 0;

		void SetUp() override
		{
			ASSERT_NO_FATAL_FAILURE(Sdl3AudioStream::SetUp());
			ASSERT_TRUE(CSoundDeviceTestAccess::PrepareMixer(m_Sound));
			m_Sound.SetChannel(0, 1.0f, 1.0f);
			const std::array<short, 4> aPcm{4096, 4096, 4096, 4096};
			m_Sample = m_Sound.LoadRawPcmFromMem(aPcm.data(), aPcm.size(), 48000, 1, true, "projection");
			ASSERT_GE(m_Sample, 0);
		}
		void TearDown() override
		{
			m_pStream.reset();
			m_Sound.Shutdown();
		}
		std::array<short, 8> Mix()
		{
			std::array<short, 8> aOutput{};
			m_Sound.Mix(aOutput.data(), 4);
			return aOutput;
		}

		static void SDLCALL MoveListener(void *pUser, SDL_AudioStream *, int, int)
		{
			auto &Test = *static_cast<ProjectedSound *>(pUser);
			if(++Test.m_Puts == 1)
				Test.m_Sound.SetListenerPosition(vec2(200.5f, 39.5f));
		}
	};
}

TEST_F(ProjectedSound, DeviceRequestHoldsTheSameListenerAcrossChunksThenUsesTheNewView)
{
	m_Sound.SetListenerPosition(vec2(0.5f, 39.5f));
	ISound::SVoiceStart Start;
	Start.m_Projection = ISound::SVoiceProjection{vec2(0.5f, 1.0f), vec2(7, -2)};
	Start.m_Circle.m_Radius = 100.0f;
	Start.m_Falloff = 1.0f;
	ASSERT_TRUE(m_Sound.PlayAt(0, m_Sample, ISound::FLAG_LOOP, 1.0f, vec2(57.25f, -2), &Start).IsValid());
	ASSERT_TRUE(SDL_SetAudioStreamPutCallback(m_pStream.get(), MoveListener, static_cast<ProjectedSound *>(this))) << SDL_GetError();
	std::array<short, 16> aFirst{};
	m_Sound.FillAudioStream(m_pStream.get(), sizeof(aFirst));
	ASSERT_EQ(m_Puts, 2);
	ASSERT_EQ(SDL_GetAudioStreamData(m_pStream.get(), aFirst.data(), sizeof(aFirst)), sizeof(aFirst));
	ASSERT_GT(aFirst[0], 0);
	ASSERT_LT(aFirst[0], aFirst[1]);
	for(size_t i = 2; i < aFirst.size(); ++i)
		EXPECT_EQ(aFirst[i], aFirst[i % 2]);

	std::array<short, 8> aNext{};
	m_Sound.FillAudioStream(m_pStream.get(), sizeof(aNext));
	ASSERT_EQ(SDL_GetAudioStreamData(m_pStream.get(), aNext.data(), sizeof(aNext)), sizeof(aNext));
	EXPECT_EQ(aNext[0], aFirst[1]);
	EXPECT_EQ(aNext[1], aFirst[0]);
}

TEST_F(ProjectedSound, EnvelopeMotionAndMuteDoNotBakeInThePreviousCamera)
{
	m_Sound.SetListenerPosition(vec2(4000.25f, -2200.5f));
	ISound::SVoiceStart Start;
	Start.m_Projection = ISound::SVoiceProjection{vec2(1, 1), vec2(5, 7)};
	Start.m_Shape = ISound::SHAPE_RECTANGLE;
	Start.m_Rectangle = {200, 200};
	const auto Voice = m_Sound.PlayAt(0, m_Sample, ISound::FLAG_LOOP, 1.0f, vec2(5, 7), &Start);
	ASSERT_TRUE(Voice.IsValid());
	const auto Centered = Mix();
	ASSERT_GT(Centered[0], 0);
	EXPECT_EQ(Centered[0], Centered[1]);

	// 同一局部位置的世界音效离听者很远，不能误用图层声场。
	Start.m_Projection.reset();
	ASSERT_TRUE(m_Sound.PlayAt(0, m_Sample, ISound::FLAG_LOOP, 1.0f, vec2(5, 7), &Start).IsValid());
	EXPECT_EQ(Mix(), Centered);
	ISound::CVoiceUpdateCache Cache;
	const ISound::SVoiceUpdate aUpdates[] = {{Voice, -1.0f, vec2(55, 7), 1.0f}};
	m_Sound.UpdateVoices(aUpdates, &Cache);
	const auto Moved = Mix();
	EXPECT_GT(Moved[0], 0);
	EXPECT_LT(Moved[0], Moved[1]);

	CSoundDeviceTestAccess::SetMasterVolume(m_Sound, 0);
	m_Sound.SetListenerPosition(vec2(-8000.5f, 1400.25f));
	EXPECT_EQ(Mix(), (std::array<short, 8>{}));
	CSoundDeviceTestAccess::SetMasterVolume(m_Sound, 100);
	EXPECT_EQ(Mix(), Moved);
	m_Sound.UpdateVoices(aUpdates, &Cache);
	EXPECT_EQ(Mix(), Moved);
}

TEST_F(CSoundDeviceTestAccess, DisabledSoundNeverOpensADevice)
{
	ASSERT_EQ(Start(false), 0);
	Update(10);
	EXPECT_FALSE(m_Sound.IsSoundEnabled());
	EXPECT_EQ(Device(), 0u);
	EXPECT_EQ(SDL_WasInit(SDL_INIT_AUDIO), 0u);
}

TEST_F(CSoundDeviceTestAccess, StartupFailureRetriesAndDeliversNonzeroSamples)
{
	ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "nonexistent-driver", SDL_HINT_OVERRIDE));
	ASSERT_EQ(Start(), 0);
	EXPECT_TRUE(m_Sound.IsSoundEnabled());
	EXPECT_EQ(Device(), 0u);
	ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
	Update(2);
	ASSERT_NE(Device(), 0u) << SDL_GetError();
	CheckSampleOutput();
}

TEST_F(CSoundDeviceTestAccess, AnotherActiveOutputDoesNotMakeAnAbsentDefaultAvailable)
{
	ASSERT_EQ(Start(), 0);
	ASSERT_NE(Device(), 0u);
	const char *pDefault = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
	ASSERT_NE(pDefault, nullptr);
	EXPECT_TRUE(SdlDefaultPlaybackAvailable(pDefault));
	EXPECT_FALSE(SdlDefaultPlaybackAvailable("disconnected headset"));
}

TEST_F(CSoundDeviceTestAccess, StalledStreamIsReplacedAndPlaybackRecovers)
{
	ASSERT_EQ(Start(), 0);
	const auto Previous = Device();
	ASSERT_NE(Previous, 0u);
	ASSERT_TRUE(SDL_PauseAudioDevice(Previous));
	Update(2);
	Update(10);
	ASSERT_NE(Device(), 0u);
	EXPECT_NE(Device(), Previous);
	CheckSampleOutput();
}

TEST_F(CSoundDeviceTestAccess, HealthyStreamSurvivesOutputChangeNotification)
{
	ASSERT_EQ(Start(), 0);
	const auto Previous = Device();
	ASSERT_NE(Previous, 0u);
	CheckSampleOutput();
	SDL_Event Event{};
	Event.type = SDL_EVENT_AUDIO_DEVICE_FORMAT_CHANGED;
	Event.adevice.which = Previous;
	ASSERT_TRUE(SDL_PushEvent(&Event));
	Update(10);
	EXPECT_EQ(Device(), Previous);
}

TEST_F(CSoundDeviceTestAccess, RecorderPauseAndUnrelatedEventsKeepTheStream)
{
	ASSERT_EQ(Start(), 0);
	const auto Previous = Device();
	ASSERT_NE(Previous, 0u);
	m_Sound.PauseAudioDevice();
	SDL_Event Event{};
	Event.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
	Event.adevice.which = Previous;
	Event.adevice.recording = true;
	ASSERT_TRUE(SDL_PushEvent(&Event));
	Update(10);
	EXPECT_EQ(Device(), Previous);
	EXPECT_TRUE(SDL_AudioDevicePaused(Device()));
	m_Sound.UnpauseAudioDevice();
	CheckSampleOutput();
}

TEST_F(CSoundDeviceTestAccess, ReplacementDeviceWaitsForTheRecorderToReleasePlayback)
{
	ASSERT_EQ(Start(), 0);
	const auto Previous = Device();
	ASSERT_NE(Previous, 0u);
	m_Sound.PauseAudioDevice();
	SDL_Event Event{};
	Event.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
	Event.adevice.which = Previous;
	ASSERT_TRUE(SDL_PushEvent(&Event));
	Update(0);
	ASSERT_NE(Device(), 0u);
	EXPECT_NE(Device(), Previous);
	EXPECT_TRUE(SDL_AudioDevicePaused(Device()));
	m_Sound.UnpauseAudioDevice();
	CheckSampleOutput();
}

TEST_F(CSoundDeviceTestAccess, RemovedLogicalOutputReopensWithoutWaitingForTimeout)
{
	ASSERT_EQ(Start(), 0);
	const auto Previous = Device();
	ASSERT_NE(Previous, 0u);
	SDL_Event Event{};
	Event.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
	Event.adevice.which = Previous;
	ASSERT_TRUE(SDL_PushEvent(&Event));
	Update(0);
	ASSERT_NE(Device(), 0u);
	EXPECT_NE(Device(), Previous);
	CheckSampleOutput();
}
