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
#include <memory>
#include <span>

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

struct CVoiceSettings
{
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
};

struct CVoice : public CVoiceSettings
{
	CSample *m_pSample;
	CChannel *m_pChannel;
	int m_Age; // increases when reused
	int m_Tick;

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
	// 混音器独占临时缓冲和本块借用的只读 PCM。仅撤销 PCM 时也需要等它读完。
	// 两把锁同时使用时先取混音锁。播放、停止和位置更新只需要状态锁。
	CLock m_MixLock;
	CLock m_SoundLock ACQUIRED_AFTER(m_MixLock);

	CSample m_aSamples[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	uint64_t m_aSampleGenerations[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	int m_FirstFreeSampleIndex GUARDED_BY(m_SoundLock) = 0;

	CVoice m_aVoices[NUM_VOICES] GUARDED_BY(m_SoundLock) = {};
	CChannel m_aChannels[NUM_CHANNELS] GUARDED_BY(m_SoundLock) = {{255, 0}};
	int m_NextVoice GUARDED_BY(m_SoundLock) = 0;
	uint32_t m_MaxFrames = 0;

	vec2 m_ListenerPosition GUARDED_BY(m_SoundLock) = vec2(0, 0);
	std::atomic<int> m_SoundVolume = 100;
	std::atomic<int> m_MixingRate{48000};

	class IEngineGraphics *m_pGraphics = nullptr;
	IStorage *m_pStorage = nullptr;

	struct SMixVoice
	{
		const short *m_pData;
		unsigned m_Frames;
		int m_Channels;
		CChannel m_Channel;
		CVoiceSettings m_Settings;
	};
	// 视图只在本次持有混音锁期间有效，下个块复用同一份声部存储。
	struct SMixBlock
	{
		std::span<const SMixVoice> m_Voices;
		unsigned m_Frames;
		vec2 m_Listener;
		int m_MasterVolume;
	};
	SMixVoice m_aMixVoices[NUM_VOICES] GUARDED_BY(m_MixLock) = {};
	std::unique_ptr<int[]> m_pMixBuffer GUARDED_BY(m_MixLock);
	std::unique_ptr<short[]> m_pCallbackBuffer;
	int64_t m_PlaybackTime = 0;

	bool PrepareMixBuffers(unsigned MaxFrames) REQUIRES(!m_MixLock, !m_SoundLock);
	SMixBlock CaptureBlock(unsigned Frames) REQUIRES(m_MixLock, !m_SoundLock);
	bool MixBlock(short *pFinalOut, const SMixBlock &Block) REQUIRES(m_MixLock);
	bool MixFrames(short *pFinalOut, unsigned Frames) REQUIRES(!m_MixLock, !m_SoundLock);
	void StopAllLocked() REQUIRES(m_SoundLock);
	CSample *AllocSampleLocked() REQUIRES(m_SoundLock);
	void RetireSamples(std::span<const int> SampleIds, std::span<std::shared_ptr<const short[]>> Retired) REQUIRES(!m_MixLock, !m_SoundLock);
	static bool AdoptPcm(CDecodedSample &Sample, short *pPcm);
	bool FinishPcm(CDecodedSample &Sample, const IJob *pJob, const short *pBorrowed = nullptr) const;
	void SetVoiceTimeOffsetLocked(CVoice &Voice, float TimeOffset) REQUIRES(m_SoundLock);

	static bool SDLCALL HandleAudioDeviceEvent(void *pUser, SDL_Event *pEvent);
	int InitPlayback(bool Enabled, int Rate, int BufferSize) REQUIRES(!m_MixLock, !m_SoundLock);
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
	int Init() override REQUIRES(!m_MixLock, !m_SoundLock);
	int Update() override REQUIRES(!m_SoundLock);
	void Shutdown() override REQUIRES(!m_MixLock, !m_SoundLock);

	bool IsSoundEnabled() override { return m_SoundEnabled; }
	CDecodedSample PrepareOpusSample(const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const override;
	CDecodedSample PrepareSampleFile(const char *pFilename, int StorageType, ESampleFormat Format, const IJob *pJob, const CDecodedSample *pPrevious = nullptr) const override;
	void SnapshotSoundPack(std::span<SSoundPackSample> Samples) override REQUIRES(!m_SoundLock);
	int RegisterSample(const CDecodedSample &Sample) override REQUIRES(!m_SoundLock);
	bool ReplaceSoundPack(std::span<SSoundPackSample> Samples) override REQUIRES(!m_MixLock, !m_SoundLock);

	int LoadOpus(const char *pFilename, int StorageType = IStorage::TYPE_ALL) override REQUIRES(!m_SoundLock);
	int LoadWV(const char *pFilename, int StorageType = IStorage::TYPE_ALL) override REQUIRES(!m_SoundLock);
	int LoadOpusFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	int LoadWVFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	int LoadRawPcmFromMem(const short *pSamples, int64_t NumFrames, int SampleRate, int Channels, bool ForceLoad, const char *pContextName) override REQUIRES(!m_SoundLock);
	void UnloadSample(int SampleId) override REQUIRES(!m_MixLock, !m_SoundLock);
	void UnloadSamples(std::span<const int> SampleIds) override REQUIRES(!m_MixLock, !m_SoundLock);

	float GetSampleTotalTime(int SampleId) override REQUIRES(!m_SoundLock); // in s
	float GetSampleCurrentTime(int SampleId) override REQUIRES(!m_SoundLock); // in s
	void SetSampleCurrentTime(int SampleId, float Time) override REQUIRES(!m_SoundLock);

	void SetChannel(int ChannelId, float Vol, float Pan) override REQUIRES(!m_SoundLock);
	void SetListenerPosition(vec2 Position) override REQUIRES(!m_SoundLock);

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
	void Mix(short *pFinalOut, unsigned Frames) override REQUIRES(!m_MixLock, !m_SoundLock);
	void FillAudioStream(SDL_AudioStream *pStream, int AdditionalAmount) REQUIRES(!m_MixLock, !m_SoundLock);

	void PauseAudioDevice() override;
	void UnpauseAudioDevice() override;
};

#endif
