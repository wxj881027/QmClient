/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_SOUND_H
#define ENGINE_CLIENT_SOUND_H

#include <base/lock.h>

#include <engine/sound.h>

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_events.h>

#include <atomic>
#include <limits>

struct CSample : public ISound::CDecodedSample
{
	friend class CSoundVoiceTestAccess;

	int m_Index = 0;
	int m_NextFreeSampleIndex = 0;
	int m_PausedAt = 0;
};

struct CChannel
{
	int m_Vol;
	int m_Pan;
};

struct CVoice
{
	CSample *m_pSample;
	CChannel *m_pChannel;
	int m_Age; // increases when reused
	int m_Tick;
	int m_Vol; // 0 - 255
	int m_Flags;
	vec2 m_Position;
	float m_Falloff; // [0.0, 1.0]

	int m_Shape;
	union
	{
		ISound::CVoiceShapeCircle m_Circle;
		ISound::CVoiceShapeRectangle m_Rectangle;
	};

	void Release()
	{
		// 结束当前播放并使旧句柄失效；共享样本仍由声音引擎持有。
		m_pSample = nullptr;
		m_Age = m_Age == std::numeric_limits<int>::max() ? 0 : m_Age + 1;
	}
};

class CSound : public IEngineSound
{
	friend class CSoundVoiceTestAccess;
	friend class CSoundDeviceTestAccess;

	enum
	{
		NUM_SAMPLES = 512,
		NUM_VOICES = 256,
		NUM_CHANNELS = 16,
	};

	std::atomic<bool> m_SoundEnabled{false};
	bool m_AudioInitialized = false;
	SDL_AudioSpec m_AudioSpec = {};
	SDL_AudioStream *m_pDevice = nullptr;
	bool m_DevicePaused = false;
	std::atomic<bool> m_DeviceChanged = false;
	std::atomic<SDL_AudioDeviceID> m_LogicalDevice{0};
	std::atomic<bool> m_StreamFed{false};
	std::atomic<bool> m_HasSignal{false};
	bool m_ReportedFeed = false;
	bool m_ReportedSignal = false;
	int64_t m_NextDeviceCheck = 0;
	int64_t m_FeedDeadline = 0;
	int64_t m_FeedTimeout = 0;
	CLock m_SoundLock;

	CSample m_aSamples[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	uint64_t m_aSampleGenerations[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	int m_FirstFreeSampleIndex GUARDED_BY(m_SoundLock) = 0;

	CVoice m_aVoices[NUM_VOICES] GUARDED_BY(m_SoundLock) = {{nullptr}};
	CChannel m_aChannels[NUM_CHANNELS] GUARDED_BY(m_SoundLock) = {{255, 0}};
	int m_NextVoice GUARDED_BY(m_SoundLock) = 0;
	uint32_t m_MaxFrames = 0;

	// This is not an std::atomic<vec2> as this would require linking with
	// libatomic with clang x86 as there is no native support for this.
	std::atomic<float> m_ListenerPositionX = 0.0f;
	std::atomic<float> m_ListenerPositionY = 0.0f;
	std::atomic<int> m_SoundVolume = 100;
	std::atomic<int> m_MixingRate{48000};

	class IEngineGraphics *m_pGraphics = nullptr;
	IStorage *m_pStorage = nullptr;

	int *m_pMixBuffer = nullptr;
	// Preallocated so the audio callback does not put a config sized buffer on its stack
	short *m_pCallbackBuffer = nullptr;
	int64_t m_PlaybackTime = 0;

	void StopAllLocked() REQUIRES(m_SoundLock);
	CSample *AllocSampleLocked() REQUIRES(m_SoundLock);
	void RetireSamples(std::span<const int> SampleIds, std::span<std::shared_ptr<const short[]>> Retired) REQUIRES(!m_SoundLock);
	static bool AdoptPcm(CDecodedSample &Sample, short *pPcm);
	bool FinishPcm(CDecodedSample &Sample, const IJob *pJob, const short *pBorrowed = nullptr) const;
	void SetVoiceTimeOffsetLocked(CVoice &Voice, float TimeOffset) REQUIRES(m_SoundLock);

	static bool SDLCALL HandleAudioDeviceEvent(void *pUser, SDL_Event *pEvent);
	int InitPlayback(bool Enabled, int Rate, int BufferSize) REQUIRES(!m_SoundLock);
	bool OpenDevice();
	void CloseDevice();
	void UpdateDevice(int64_t Now) REQUIRES(!m_SoundLock);
	bool HasAudioOutput() const;
	// Returns how many frames the voice advanced, looping or freeing it at the end of its sample
	unsigned AdvanceVoice(CVoice &Voice, unsigned Frames) REQUIRES(m_SoundLock);
	void AdvancePlayback() REQUIRES(!m_SoundLock);

	// pContextName used for error
	bool DecodeOpus(CDecodedSample &Sample, const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob = nullptr) const;
	bool DecodeWV(CDecodedSample &Sample, const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const;

	void UpdateVolume();

public:
	int Init() override REQUIRES(!m_SoundLock);
	int Update() override REQUIRES(!m_SoundLock);
	void Shutdown() override REQUIRES(!m_SoundLock);

	bool IsSoundEnabled() override { return m_SoundEnabled; }
	CDecodedSample PrepareOpusSample(const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const override;
	CDecodedSample PrepareSampleFile(const char *pFilename, int StorageType, ESampleFormat Format, const IJob *pJob, const CDecodedSample *pPrevious = nullptr) const override;
	void SnapshotSoundPack(std::span<SSoundPackSample> Samples) override REQUIRES(!m_SoundLock);
	int RegisterSample(const CDecodedSample &Sample) override REQUIRES(!m_SoundLock);
	bool ReplaceSoundPack(std::span<SSoundPackSample> Samples) override REQUIRES(!m_SoundLock);

	int LoadOpus(const char *pFilename, int StorageType = IStorage::TYPE_ALL) override REQUIRES(!m_SoundLock);
	int LoadWV(const char *pFilename, int StorageType = IStorage::TYPE_ALL) override REQUIRES(!m_SoundLock);
	int LoadOpusFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	int LoadWVFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	int LoadRawPcmFromMem(const short *pSamples, int64_t NumFrames, int SampleRate, int Channels, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	void UnloadSample(int SampleId) override REQUIRES(!m_SoundLock);
	void UnloadSamples(std::span<const int> SampleIds) override REQUIRES(!m_SoundLock);

	float GetSampleTotalTime(int SampleId) override REQUIRES(!m_SoundLock); // in s
	float GetSampleCurrentTime(int SampleId) override REQUIRES(!m_SoundLock); // in s
	void SetSampleCurrentTime(int SampleId, float Time) override REQUIRES(!m_SoundLock);

	void SetChannel(int ChannelId, float Vol, float Pan) override REQUIRES(!m_SoundLock);
	void SetListenerPosition(vec2 Position) override;

	void UpdateVoices(std::span<const SVoiceUpdate> Updates) override REQUIRES(!m_SoundLock);
	void SetVoiceVolume(CVoiceHandle Voice, float Volume) override REQUIRES(!m_SoundLock);
	void SetVoiceFalloff(CVoiceHandle Voice, float Falloff) override REQUIRES(!m_SoundLock);
	void SetVoicePosition(CVoiceHandle Voice, vec2 Position) override REQUIRES(!m_SoundLock);
	void SetVoiceTimeOffset(CVoiceHandle Voice, float TimeOffset) override REQUIRES(!m_SoundLock); // in s

	void SetVoiceCircle(CVoiceHandle Voice, float Radius) override REQUIRES(!m_SoundLock);
	void SetVoiceRectangle(CVoiceHandle Voice, float Width, float Height) override REQUIRES(!m_SoundLock);

	CVoiceHandle Play(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position) REQUIRES(!m_SoundLock);
	CVoiceHandle PlayAt(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position) override REQUIRES(!m_SoundLock);
	CVoiceHandle Play(int ChannelId, int SampleId, int Flags, float Volume) override REQUIRES(!m_SoundLock);
	void Pause(int SampleId) override REQUIRES(!m_SoundLock);
	void Stop(int SampleId) override REQUIRES(!m_SoundLock);
	void StopAll() override REQUIRES(!m_SoundLock);
	void StopVoice(CVoiceHandle Voice) override REQUIRES(!m_SoundLock);
	bool IsPlaying(int SampleId) override REQUIRES(!m_SoundLock);

	int MixingRate() const override { return m_MixingRate.load(std::memory_order_relaxed); }
	void Mix(short *pFinalOut, unsigned Frames) override REQUIRES(!m_SoundLock);
	void FillAudioStream(SDL_AudioStream *pStream, int AdditionalAmount) REQUIRES(!m_SoundLock);

	void PauseAudioDevice() override;
	void UnpauseAudioDevice() override;
};

#endif
