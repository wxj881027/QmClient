/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SOUND_H
#define ENGINE_SOUND_H

#include <base/hash.h>
#include <base/vmath.h>

#include <engine/kernel.h>
#include <engine/storage.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

class IJob;

class ISound : public IInterface
{
	MACRO_INTERFACE("sound")
public:
	enum
	{
		FLAG_LOOP = 1 << 0,
		FLAG_POS = 1 << 1,
		FLAG_NO_PANNING = 1 << 2,
		FLAG_PREVIEW = 1 << 3,
		FLAG_ALL = FLAG_LOOP | FLAG_POS | FLAG_NO_PANNING | FLAG_PREVIEW,
	};

	enum
	{
		SHAPE_CIRCLE,
		SHAPE_RECTANGLE,
	};

	// unused
	struct CSampleHandle
	{
		int m_SampleId;
	};

	struct CVoiceShapeCircle
	{
		float m_Radius;
	};

	struct CVoiceShapeRectangle
	{
		float m_Width;
		float m_Height;
	};

	class CVoiceHandle
	{
		friend class ISound;
		int m_Id;
		int m_Age;

	public:
		CVoiceHandle() :
			m_Id(-1), m_Age(-1)
		{
		}

		bool IsValid() const { return (Id() >= 0) && (Age() >= 0); }
		int Id() const { return m_Id; }
		int Age() const { return m_Age; }

		bool operator==(const CVoiceHandle &Other) const { return m_Id == Other.m_Id && m_Age == Other.m_Age; }
	};

	enum class ESampleFormat
	{
		NONE,
		OPUS,
		WAVPACK,
	};

	// 解码可以独立于混音器槽位完成。共享音频不包含暂停位置。
	class CDecodedSample
	{
		friend class CSound;

	protected:
		std::shared_ptr<const short[]> m_pData;
		int m_NumFrames = 0;
		int m_Rate = 0;
		int m_Channels = 0;
		int m_LoopStart = 0;
		ESampleFormat m_FileFormat = ESampleFormat::NONE;
		SHA256_DIGEST m_FileDigest{};

	public:
		bool IsLoaded() const { return m_pData != nullptr; }
		float TotalTime() const { return m_Rate > 0 ? m_NumFrames / (float)m_Rate : 0.0f; }
	};

	struct SSoundPackSample
	{
		int m_Id = -1;
		CDecodedSample m_Sample;
		uint64_t m_SlotGeneration = 0;
	};

	// 启动时固定声源坐标系。此后的位置更新仍使用局部坐标，整次混音请求共用同一听者位置。
	struct SVoiceProjection
	{
		vec2 m_ListenerScale;
		vec2 m_Offset;

		vec2 WorldPosition(vec2 Local, vec2 Listener) const
		{
			// 先叠加视差再减去图层偏移，保留大坐标下原来的浮点取整顺序。
			const vec2 Shift(Listener.x * m_ListenerScale.x, Listener.y * m_ListenerScale.y);
			Local += Shift;
			Local -= m_Offset;
			return Local;
		}
	};

	// 首次播放时连同位置和音量一次提交，避免混音线程读到尚未配置的地图声源。
	struct SVoiceStart
	{
		float m_TimeOffset = -1.0f;
		float m_Falloff = 0.0f;
		int m_Shape = SHAPE_CIRCLE;
		CVoiceShapeCircle m_Circle{1500.0f};
		CVoiceShapeRectangle m_Rectangle{};
		std::optional<SVoiceProjection> m_Projection;
	};

	// 由单个提交者持有，不借用地图或 PCM。缓存只证明一次更新没有可见变化，不能替代真实播放游标。
	class CVoiceUpdateCache
	{
		friend class CSound;
		static constexpr size_t CAPACITY = 256;
		struct STimeline
		{
			int m_Frames;
			int m_Rate;
			int m_LoopStart;
			float m_Threshold;
		};
		struct SState
		{
			uint64_t m_Revision = 0;
			CVoiceHandle m_Handle;
			vec2 m_Position;
			int m_Volume;
			STimeline m_Timeline;
		};
		const ISound *m_pOwner = nullptr;
		std::array<SState, CAPACITY> m_aStates{};

	public:
		CVoiceUpdateCache() = default;
		CVoiceUpdateCache(const CVoiceUpdateCache &) = delete;
		CVoiceUpdateCache &operator=(const CVoiceUpdateCache &) = delete;
	};

	static constexpr size_t VOICE_BATCH_SIZE = 32;
	struct SVoiceUpdate
	{
		CVoiceHandle m_Voice;
		float m_TimeOffset; // 小于 0 时保留当前播放位置。
		vec2 m_Position;
		float m_Volume;
		// 调用期间同步返回声部是否已经结束或被复用，不保存调用方指针。
		bool *m_pFinished = nullptr;
	};

	virtual bool IsSoundEnabled() = 0;
	virtual CDecodedSample PrepareOpusSample(const void *pData, unsigned DataSize, const char *pContextName, const IJob *pJob) const = 0;
	virtual CDecodedSample PrepareSampleFile(const char *pFilename, int StorageType, ESampleFormat Format, const IJob *pJob, const CDecodedSample *pPrevious = nullptr) const = 0;
	// 重载先记录当前编号的代际，可复用的文件样本也一并交给解码任务。
	virtual void SnapshotSoundPack(std::span<SSoundPackSample> Samples) = 0;
	virtual int RegisterSample(const CDecodedSample &Sample) = 0;
	// 成功时停止所有播放，原槽位就地更新，缺项补齐。旧 PCM 交还给调用方在锁外释放。
	// 任意项无效或容量不足时不修改声音、句柄或输入数组。
	virtual bool ReplaceSoundPack(std::span<SSoundPackSample> Samples) = 0;

	virtual int LoadOpus(const char *pFilename, int StorageType = IStorage::TYPE_ALL) = 0;
	virtual int LoadWV(const char *pFilename, int StorageType = IStorage::TYPE_ALL) = 0;
	virtual int LoadOpusFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) = 0;
	virtual int LoadWVFromMem(const void *pData, unsigned DataSize, bool ForceLoad, const char *pContextName) = 0;
	virtual int LoadRawPcmFromMem(const short *pSamples, int64_t NumFrames, int SampleRate, int Channels, bool ForceLoad, const char *pContextName) = 0;
	virtual void UnloadSample(int SampleId) = 0;
	virtual void UnloadSamples(std::span<const int> SampleIds) = 0;

	virtual float GetSampleTotalTime(int SampleId) = 0; // in s
	virtual float GetSampleCurrentTime(int SampleId) = 0; // in s
	virtual void SetSampleCurrentTime(int SampleId, float Time) = 0;

	virtual void SetChannel(int ChannelId, float Volume, float Panning) = 0;
	virtual void SetListenerPosition(vec2 Position) = 0;

	virtual void UpdateVoices(std::span<const SVoiceUpdate> Updates, CVoiceUpdateCache *pCache = nullptr) = 0;
	virtual void SetVoiceVolume(CVoiceHandle Voice, float Volume) = 0;
	virtual void SetVoiceFalloff(CVoiceHandle Voice, float Falloff) = 0;
	virtual void SetVoicePosition(CVoiceHandle Voice, vec2 Position) = 0;
	virtual void SetVoiceTimeOffset(CVoiceHandle Voice, float TimeOffset) = 0; // in s

	virtual void SetVoiceCircle(CVoiceHandle Voice, float Radius) = 0;
	virtual void SetVoiceRectangle(CVoiceHandle Voice, float Width, float Height) = 0;

	// 用于跳过确定无法启动的声源。实际分配仍由播放调用在状态锁内确认。
	virtual bool HasFreeVoice() const = 0;
	virtual CVoiceHandle PlayAt(int ChannelId, int SampleId, int Flags, float Volume, vec2 Position, const SVoiceStart *pStart = nullptr) = 0;
	virtual CVoiceHandle Play(int ChannelId, int SampleId, int Flags, float Volume) = 0;
	virtual void Pause(int SampleId) = 0;
	virtual void Stop(int SampleId) = 0;
	virtual void StopAll() = 0;
	virtual void StopVoice(CVoiceHandle Voice) = 0;
	virtual bool IsPlaying(int SampleId) = 0;

	virtual int MixingRate() const = 0;
	virtual void Mix(short *pFinalOut, unsigned Frames) = 0;

	// useful for thread synchronization
	virtual void PauseAudioDevice() = 0;
	virtual void UnpauseAudioDevice() = 0;

protected:
	CVoiceHandle CreateVoiceHandle(int Index, int Age)
	{
		CVoiceHandle Voice;
		Voice.m_Id = Index;
		Voice.m_Age = Age;
		return Voice;
	}
};

class IEngineSound : public ISound
{
	MACRO_INTERFACE("enginesound")
public:
	virtual int Init() = 0;
	virtual int Update() = 0;
	void Shutdown() override = 0;
};

extern IEngineSound *CreateEngineSound();

#endif
