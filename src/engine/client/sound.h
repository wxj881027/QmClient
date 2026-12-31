/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_SOUND_H
#define ENGINE_CLIENT_SOUND_H

#include <base/lock.h>

#include <engine/sound.h>

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_events.h>

#include <array>
#include <atomic>
#include <bit>
#include <limits>
#include <memory>
#include <optional>
#include <span>

struct CSample : public ISound::CDecodedSample
{
	friend class CSoundVoiceTestAccess;

	int m_Index = 0;
	int m_NextFreeSampleIndex = 0;
	int m_PausedAt = 0;
	uint64_t m_LastRead = 0;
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
	// 仅普通一次性音效记录起音请求。设备卡死后用它区分过期反馈与刚提交的新声部。
	int64_t m_RequestedAt = -1;
	std::optional<ISound::SVoiceProjection> m_Projection;

private:
	friend class CSound;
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
		NUM_VOICES = CVoiceUpdateCache::CAPACITY,
		NUM_CHANNELS = 16,
	};

	std::atomic<bool> m_SoundEnabled{false};
	bool m_AudioInitialized = false;
	SDL_AudioSpec m_AudioSpec = {};
	SDL_AudioStream *m_pDevice = nullptr;
	bool m_DevicePaused = false;
	std::atomic<bool> m_DeviceChanged = false;
	std::atomic<SDL_AudioDeviceID> m_LogicalDevice{0};
	std::atomic<int64_t> m_LastFeedAt{-1};
	std::atomic<bool> m_HasSignal{false};
	bool m_ReportedFeed = false;
	bool m_ReportedSignal = false;
	int64_t m_NextDeviceCheck = 0;
	int64_t m_FeedStarted = 0;
	int64_t m_FeedPeriod = 0;
	// 混音锁仅串行化声卡和录像对临时缓冲的使用。播放、停止、换包和卸载只需要状态锁。
	// 初始化和退出同时使用两把锁时先取混音锁。
	CLock m_MixLock;
	CLock m_SoundLock ACQUIRED_AFTER(m_MixLock);

	CSample m_aSamples[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	uint64_t m_aSampleGenerations[NUM_SAMPLES] GUARDED_BY(m_SoundLock) = {};
	int m_FirstFreeSampleIndex GUARDED_BY(m_SoundLock) = 0;

	// 全局和每个样本各自维护占用位。按槽号递增读取，保留多次播放同一样本时原有的暂停和定位顺序。
	class CVoiceSet
	{
		static constexpr int BITS = std::numeric_limits<uint64_t>::digits;
		static_assert(NUM_VOICES % BITS == 0);
		std::array<uint64_t, NUM_VOICES / BITS> m_aBits{};

		int Find(int Start, uint64_t Invert) const
		{
			if(Start >= NUM_VOICES)
				return -1;
			int Word = Start / BITS;
			uint64_t Bits = (m_aBits[Word] ^ Invert) & (~uint64_t{0} << (Start % BITS));
			while(!Bits)
			{
				if(++Word == NUM_VOICES / BITS)
					return -1;
				Bits = m_aBits[Word] ^ Invert;
			}
			return Word * BITS + std::countr_zero(Bits);
		}

	public:
		void Add(int Id) { m_aBits[Id / BITS] |= uint64_t{1} << (Id % BITS); }
		void Remove(int Id) { m_aBits[Id / BITS] &= ~(uint64_t{1} << (Id % BITS)); }
		int Next(int Start = 0) const { return Find(Start, 0); }
		int FreeFrom(int Start) const
		{
			const int Id = Find(Start, ~uint64_t{0});
			return Id < 0 && Start ? Find(0, ~uint64_t{0}) : Id;
		}
	};

	CVoiceSet m_ActiveVoices GUARDED_BY(m_SoundLock);
	CVoiceSet m_aSampleVoices[NUM_SAMPLES] GUARDED_BY(m_SoundLock);
	// 增减都在状态锁内串行完成，空闲和满载判断无需争锁。
	std::atomic<int> m_ActiveVoiceCount{0};
	CVoice m_aVoices[NUM_VOICES] GUARDED_BY(m_SoundLock) = {};
	// 非零版本只在首次登记或位置、音量改变时发布。回调只需推进被跟踪声部的游标。
	struct SPlaybackCursor
	{
		std::atomic<uint64_t> m_Revision{0};
		std::atomic<int> m_Tick{0};
	};
	std::array<SPlaybackCursor, NUM_VOICES> m_aPlaybackCursors{};
	// 推进、定位和撤销已跟踪声部时一起换代。零表示还在写入，提交者不能混用前后两个时刻的游标。
	std::atomic<uint64_t> m_PlaybackRevision{1};
	CChannel m_aChannels[NUM_CHANNELS] GUARDED_BY(m_SoundLock) = {{255, 0}};
	int m_NextVoice GUARDED_BY(m_SoundLock) = 0;
	uint32_t m_MaxFrames = 0;

	std::atomic<vec2> m_ListenerPosition{vec2(0, 0)};
	std::atomic<int> m_SoundVolume = 100;
	std::atomic<int> m_MixingRate{48000};

	class IEngineGraphics *m_pGraphics = nullptr;
	IStorage *m_pStorage = nullptr;

	struct SMixVoice
	{
		const short *m_pData;
		unsigned m_Frames;
		unsigned m_LoopFrames;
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
	// 同步起音的声部各自保留播放状态。只在锁外合并相同 PCM 片段已经取整的左右增益。
	struct SMixRun
	{
		unsigned m_Source;
		int m_Left;
		int m_Right;
	};
	SMixVoice m_aMixVoices[NUM_VOICES] GUARDED_BY(m_MixLock) = {};
	SMixRun m_aMixRuns[NUM_VOICES] GUARDED_BY(m_MixLock) = {};
	std::unique_ptr<int[]> m_pMixBuffer GUARDED_BY(m_MixLock);
	std::unique_ptr<short[]> m_pCallbackBuffer;
	int64_t m_PlaybackTime = 0;

	// 同时只有一个混音块读 PCM。仅在撤销正在被读的样本时由控制线程保留引用，
	// 回调不操作共享指针，也不会成为大块 PCM 的最后一个释放者。
	using TPcmHolds = std::array<std::shared_ptr<const short[]>, NUM_VOICES>;
	TPcmHolds m_apHeldPcm GUARDED_BY(m_SoundLock);
	size_t m_HeldCount GUARDED_BY(m_SoundLock) = 0;
	uint64_t m_ReadSerial GUARDED_BY(m_SoundLock) = 0;
	std::atomic<uint64_t> m_ReadingBlock{0};
	std::atomic<uint64_t> m_HeldBlock{0};
	uint64_t CollectPcmLocked(TPcmHolds &Released) REQUIRES(m_SoundLock);
	void HoldPcmLocked(CSample &Sample, uint64_t Reading) REQUIRES(m_SoundLock);
	void CollectPcm() REQUIRES(!m_SoundLock);

	bool PrepareMixBuffers(unsigned MaxFrames) REQUIRES(!m_MixLock, !m_SoundLock);
	SMixBlock CaptureBlock(unsigned Frames, vec2 Listener) REQUIRES(m_MixLock, !m_SoundLock);
	std::span<const SMixRun> PrepareMixRuns(const SMixBlock &Block) REQUIRES(m_MixLock);
	template<bool Add, typename TWrite>
	static void MixVoice(const int *pMix, const SMixBlock &Block, const SMixRun &Run, const SMixRun *pNext, const TWrite &Write);
	// 返回实际读取的 PCM 片段数。零表示没有可听声部，可省略设备信号检测。
	size_t MixBlock(short *pFinalOut, const SMixBlock &Block) REQUIRES(m_MixLock);
	bool MixFrames(short *pFinalOut, unsigned Frames, vec2 Listener) REQUIRES(!m_MixLock, !m_SoundLock);
	void ReleaseVoiceLocked(int VoiceId) REQUIRES(m_SoundLock);
	void StopSampleLocked(int SampleId, bool PausePlayback) REQUIRES(m_SoundLock);
	void StopAllLocked() REQUIRES(m_SoundLock);
	CSample *AllocSampleLocked() REQUIRES(m_SoundLock);
	void RetireSamples(std::span<const int> SampleIds, std::span<std::shared_ptr<const short[]>> Retired) REQUIRES(!m_MixLock, !m_SoundLock);
	static bool ValidSample(const CDecodedSample &Sample);
	static bool AdoptPcm(CDecodedSample &Sample, short *pPcm);
	bool FinishPcm(CDecodedSample &Sample, const IJob *pJob, const short *pBorrowed = nullptr) const;
	using TVoiceTimeline = CVoiceUpdateCache::STimeline;
	TVoiceTimeline VoiceTimeline(const CVoice &Voice) const REQUIRES(m_SoundLock);
	static int ResolveTick(const TVoiceTimeline &Timeline, int Current, float TimeOffset);
	void InvalidateVoiceLocked(int Id) REQUIRES(m_SoundLock);
	void PublishVoiceTickLocked(int Id) REQUIRES(m_SoundLock);
	void SetVoiceTimeOffsetLocked(int Id, float TimeOffset) REQUIRES(m_SoundLock);
	struct SVoiceCheck
	{
		uint64_t m_Revision;
		int m_ObservedTick;
		int m_NewTick;
		int m_Volume;
	};
	bool CheckVoice(const SVoiceUpdate &Update, const CVoiceUpdateCache &Cache, SVoiceCheck &Check) const;
	bool ApplyVoiceUpdateLocked(const SVoiceUpdate &Update, CVoiceUpdateCache *pCache, const SVoiceCheck *pCheck, uint64_t Revision) REQUIRES(m_SoundLock);

	static bool SDLCALL HandleAudioDeviceEvent(void *pUser, SDL_Event *pEvent);
	int InitPlayback(bool Enabled, int Rate, int BufferSize) REQUIRES(!m_MixLock, !m_SoundLock);
	bool OpenDevice();
	void CloseDevice();
	bool SetFeedPeriod(int Rate, int Frames, int64_t Now);
	bool FeedTimedOut(int64_t Now) const;
	void RetireUnheardVoices(int64_t Now) REQUIRES(!m_SoundLock);
	void UpdateDevice(int64_t Now) REQUIRES(!m_SoundLock);
	bool HasAudioOutput() const;
	// 返回第一段连续 PCM 的帧数，游标则按整块推进。
	unsigned AdvanceVoice(int VoiceId, unsigned Frames) REQUIRES(m_SoundLock);
	void AdvanceSilentPlayback(unsigned Frames) REQUIRES(!m_SoundLock);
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

	void UpdateVoices(std::span<const SVoiceUpdate> Updates, CVoiceUpdateCache *pCache = nullptr) override REQUIRES(!m_SoundLock);
	void SetVoiceVolume(CVoiceHandle Voice, float Volume) override REQUIRES(!m_SoundLock);
	void SetVoiceFalloff(CVoiceHandle Voice, float Falloff) override REQUIRES(!m_SoundLock);
	void SetVoicePosition(CVoiceHandle Voice, vec2 Position) override REQUIRES(!m_SoundLock);
	void SetVoiceTimeOffset(CVoiceHandle Voice, float TimeOffset) override REQUIRES(!m_SoundLock); // in s

	void SetVoiceCircle(CVoiceHandle Voice, float Radius) override REQUIRES(!m_SoundLock);
	void SetVoiceRectangle(CVoiceHandle Voice, float Width, float Height) override REQUIRES(!m_SoundLock);

	CVoiceHandle Play(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position, const SVoiceStart *pStart = nullptr) REQUIRES(!m_SoundLock);
	bool HasFreeVoice() const override { return m_ActiveVoiceCount.load(std::memory_order_acquire) < NUM_VOICES; }
	CVoiceHandle PlayAt(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position, const SVoiceStart *pStart = nullptr) override REQUIRES(!m_SoundLock);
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
