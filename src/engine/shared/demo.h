/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_DEMO_H
#define ENGINE_SHARED_DEMO_H

#include "snapshot.h"

#include <base/hash.h>
#include <base/system.h>

#include <engine/demo.h>
#include <engine/shared/protocol.h>

#include <atomic>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>

typedef std::function<void()> TUpdateIntraTimesFunc;

class CSnapshotDelta;
class IStorage;
namespace demo_output
{
	class COperations;
}

class CDemoRecorder : public IDemoRecorder
{
public:
	// 文件句柄由调用方管理；可替换的操作边界用于观察真实文件的读写失败。
	class CFileOperations
	{
	public:
		virtual ~CFileOperations() = default;
		virtual unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept;
		virtual unsigned Write(IOHANDLE File, const void *pData, unsigned Size) noexcept;
		virtual int Seek(IOHANDLE File, int64_t Offset, ESeekOrigin Origin) noexcept;
		virtual int64_t Length(IOHANDLE File) noexcept;
		virtual int Flush(IOHANDLE File) noexcept;
		virtual int Error(IOHANDLE File) noexcept;
		virtual int Close(IOHANDLE File) noexcept;
	};

private:
	class IStorage *m_pStorage = nullptr;
	// 借用操作对象，须覆盖记录器的使用期；nullptr 使用进程内默认操作。
	CFileOperations *m_pFileOperations = nullptr;
	bool m_WriteError = false;
	// 只在预录过期时创建。下一次 Start/Reset 不继承上一次后台封口的错误。
	std::shared_ptr<std::atomic<bool>> m_pDetachedWriteError;
	class CRaceCapture;
	std::weak_ptr<CRaceCapture> m_pRaceCapture;

	IOHANDLE m_File = nullptr;
	char m_aCurrentFilename[IO_MAX_PATH_LENGTH] = "";
	int m_LastTickMarker = -1;
	int m_LastKeyFrame = -1;
	int m_FirstTick = -1;

	struct CRecordingBuffers
	{
		CSnapshotBuffer m_LastSnapshotData{};
		// 先用完整空间生成 delta，再拆成两半做变长整数与网络压缩。头部留出 4 字节以保持 delta 对齐。
		static constexpr int MAX_CHUNK = 64 * 1024;
		static constexpr int DELTA_CAPACITY = sizeof(CSnapshotDeltaBuffer::m_aData);
		static_assert(DELTA_CAPACITY >= 2 * MAX_CHUNK);
		alignas(int32_t) unsigned char m_aWorkspace[sizeof(int32_t) + DELTA_CAPACITY];

		unsigned char *Data() { return m_aWorkspace + sizeof(int32_t); }
		unsigned char *Packed() { return Data() + MAX_CHUNK; }
	};
	std::unique_ptr<CRecordingBuffers> m_pBuffers;
	CSnapshotDelta *m_pSnapshotDelta = nullptr;

	int m_NumTimelineMarkers = 0;
	int m_aTimelineMarkers[MAX_TIMELINE_MARKERS];

	bool m_NoMapData = false;

	DEMOFUNC_FILTER m_pfnFilter = nullptr;
	void *m_pUser = nullptr;

	CFileOperations &FileOperations();
	void MarkWriteError() noexcept;
	bool WriteRaw(IOHANDLE File, const void *pData, unsigned Size);
	bool SeekRaw(IOHANDLE File, int64_t Offset);
	bool WriteTickMarker(int Tick, bool Keyframe);
	bool Write(int Type, const void *pData, int Size);

public:
	CDemoRecorder(CSnapshotDelta *pSnapshotDelta, bool NoMapData = false, CFileOperations *pFileOperations = nullptr);
	CDemoRecorder() = default;
	~CDemoRecorder() override;

	void Reset(CSnapshotDelta *pSnapshotDelta, bool NoMapData = false);

	int Start(class IStorage *pStorage, const char *pFilename, const char *pNetversion, const char *pMap, const SHA256_DIGEST &Sha256, unsigned MapCrc, const char *pType, unsigned MapSize, unsigned char *pMapData, IOHANDLE MapFile, DEMOFUNC_FILTER pfnFilter, void *pUser);
	std::shared_ptr<IRaceCapture> ReserveRaceCapture(const char *pExpectedFilename) override;
	std::unique_ptr<IDetachedStop> DetachExpiredPreparation(const char *pExpectedFilename) noexcept override;
	int Stop(IDemoRecorder::EStopMode Mode, const char *pTargetFilename = "") override;

	bool HasMarkers() const { return m_NumTimelineMarkers > 0; }
	bool AddDemoMarker();
	bool AddDemoMarker(int Tick);

	void RecordSnapshot(int Tick, const void *pData, int Size);
	void RecordSnapshot(int Tick, const void *pData, int Size, bool Keyframe);
	void RecordTickMarker(int Tick, bool Keyframe = false);
	void RecordMessage(const void *pData, int Size);

	bool IsRecording() const override { return m_File != nullptr; }
	bool FlushForPlayback() override;
	bool HasWriteError() const override { return m_WriteError || (m_pDetachedWriteError && m_pDetachedWriteError->load(std::memory_order_acquire)); }
	const char *CurrentFilename() const override { return m_aCurrentFilename; }

	int Length() const override { return (m_LastTickMarker - m_FirstTick) / SERVER_TICK_SPEED; }
};

class CDemoPlayer : public IDemoPlayer
{
public:
	// 内部文件处理不读写主线程的帧时间缓存。
	enum class ETimeMode
	{
		CACHED_FRAME,
		UNCACHED,
	};
	// 借用操作对象；成功返回的地图缓冲须与 free 兼容，所有权交给调用方。
	class CMapDataOperations
	{
	public:
		virtual ~CMapDataOperations() = default;
		virtual unsigned char *Allocate(unsigned Size) noexcept;
		virtual void Free(unsigned char *pData) noexcept;
		virtual int64_t Tell(IOHANDLE File) noexcept;
		virtual int Seek(IOHANDLE File, int64_t Offset) noexcept;
		virtual unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept;
		// 块头和内嵌地图共用流错误状态，读取边界各自独立。
		virtual unsigned ReadChunkHeaderBytes(IOHANDLE File, void *pData, unsigned Size) noexcept;
		virtual int Error(IOHANDLE File) noexcept;
	};

	// 分配策略为借用，须覆盖播放器生命周期；返回缓冲由索引容器拥有并由同一策略 Free。
	// 分配结果须满足普通 new 的对齐要求。
	class CKeyFrameMemory
	{
	public:
		virtual ~CKeyFrameMemory() = default;
		virtual void *Allocate(size_t Bytes);
		virtual void Free(void *pMemory, size_t Bytes) noexcept;
	};

	class IListener
	{
	public:
		virtual ~IListener() = default;
		virtual void OnDemoPlayerSnapshot(void *pData, int Size) = 0;
		virtual void OnDemoPlayerMessage(void *pData, int Size) = 0;
	};

	class CPlaybackInfo
	{
	public:
		CDemoHeader m_Header;
		CTimelineMarkers m_TimelineMarkers;

		IDemoPlayer::CInfo m_Info;

		int64_t m_LastUpdate;
		int64_t m_LastScan;
		int64_t m_CurrentTime;

		int m_NextTick;
		int m_PreviousTick;

		float m_IntraTick;
		float m_IntraTickSincePrev;
		float m_TickTime;

		bool m_LiveStateUpdating;
		int m_LiveStateFailedCount;
		int m_LiveStateUnchangedCount;
	};

private:
	IListener *m_pListener;
	// 操作对象须覆盖播放器或同步裁剪的使用期；nullptr 使用默认实现。
	CMapDataOperations *m_pMapDataOperations = nullptr;
	CMapDataOperations &MapDataOperations();
	ETimeMode m_TimeMode = ETimeMode::CACHED_FRAME;
	int64_t SystemTime() const;

	TUpdateIntraTimesFunc m_UpdateIntraTimesFunc;

	// Playback
	class CKeyFrame
	{
	public:
		int64_t m_Filepos;
		int m_Tick;

		CKeyFrame(int64_t Filepos, int Tick) :
			m_Filepos(Filepos), m_Tick(Tick)
		{
		}
	};

	template<typename T>
	class CKeyFrameAllocator
	{
	public:
		using value_type = T;
		CKeyFrameMemory *m_pMemory;
		explicit CKeyFrameAllocator(CKeyFrameMemory *pMemory) noexcept :
			m_pMemory(pMemory) {}
		template<typename U>
		CKeyFrameAllocator(const CKeyFrameAllocator<U> &Other) noexcept :
			m_pMemory(Other.m_pMemory)
		{
		}
		T *allocate(size_t Count)
		{
			// 只替换索引条目缓冲，标准库调试代理等辅助对象保留原分配器。
			if constexpr(std::is_same_v<T, CKeyFrame>)
			{
				static_assert(alignof(T) <= alignof(std::max_align_t));
				if(m_pMemory)
				{
					if(Count > std::numeric_limits<size_t>::max() / sizeof(T))
						throw std::bad_array_new_length();
					void *pMemory = m_pMemory->Allocate(Count * sizeof(T));
					if(!pMemory)
						throw std::bad_alloc();
					return static_cast<T *>(pMemory);
				}
			}
			return std::allocator<T>{}.allocate(Count);
		}
		void deallocate(T *pMemory, size_t Count) noexcept
		{
			if constexpr(std::is_same_v<T, CKeyFrame>)
			{
				if(m_pMemory)
				{
					m_pMemory->Free(pMemory, Count * sizeof(T));
					return;
				}
			}
			std::allocator<T>{}.deallocate(pMemory, Count);
		}
		template<typename U>
		bool operator==(const CKeyFrameAllocator<U> &Other) const noexcept
		{
			return m_pMemory == Other.m_pMemory;
		}
		template<typename U>
		bool operator!=(const CKeyFrameAllocator<U> &Other) const noexcept
		{
			return !(*this == Other);
		}
	};

	IOHANDLE m_File;
	int64_t m_MapOffset;
	char m_aFilename[IO_MAX_PATH_LENGTH];
	char m_aErrorMessage[256];
	std::vector<CKeyFrame, CKeyFrameAllocator<CKeyFrame>> m_vKeyFrames;
	CMapInfo m_MapInfo;
	int m_SpeedIndex;

	CPlaybackInfo m_Info;
	// 扫描与播放各自保存游标。播放时扫描缓冲的字节空间复用为网络解压输出。
	struct CChunkBuffer
	{
		unsigned char m_aBytes[CSnapshot::MAX_SIZE];
		unsigned m_Begin = 0;
		unsigned m_End = 0;
		bool m_SeekFailed = false;
		int64_t m_Position = 0;

		void Reset(int64_t Position);
		const unsigned char *Read(IOHANDLE File, unsigned Size, CMapDataOperations *pOperations, bool Header);
		bool Skip(IOHANDLE File, unsigned Size);
	};
	CChunkBuffer m_PlaybackBuffer;
	CChunkBuffer m_ScanBuffer;
	int64_t m_ScanOffset = -1;
	int m_ScanTick = -1;
	bool m_StrictKeyFrameTicks = true;
	size_t FindKeyFrame(int WantedTick) const;

	// Depending on the chunk header
	// this is either a full CSnapshot or a CSnapshotDelta.
	alignas(int32_t) unsigned char m_aChunkData[CSnapshot::MAX_SIZE];
	// 将 delta 解到另一块缓冲，校验和回调完成后再切换基准。
	CSnapshotBuffer m_aSnapshots[2];
	int m_LastSnapshot = 0;
	int m_LastSnapshotDataSize;
	CSnapshotDelta *m_pSnapshotDelta;
	CSnapshotDelta *m_pSnapshotDeltaSixup;

	bool m_KeepOpenAtVideoEnd = false;
	bool m_UseVideo;
#if defined(CONF_VIDEORECORDER)
	bool m_WasRecording = false;
#endif

	enum EReadChunkHeaderResult
	{
		CHUNKHEADER_SUCCESS,
		CHUNKHEADER_ERROR,
		CHUNKHEADER_IO_ERROR,
		CHUNKHEADER_EOF,
	};
	EReadChunkHeaderResult ReadChunkHeader(CChunkBuffer &Buffer, int *pType, int *pSize, int *pTick);
	// 读到下一个 tick 标记时返回 true，暂停播放仍可定位。
	bool DoTick();
	enum class EScanFileResult
	{
		SUCCESS,
		ERROR_RECOVERABLE,
		ERROR_UNRECOVERABLE,
	};
	EScanFileResult ScanFile();
	void FailLoad(const char *pErrorMessage) noexcept;
	void UpdateTimes();

	int64_t Time();
	bool m_Sixup;

	CSnapshotDelta *SnapshotDelta();
	void Construct(CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, bool UseVideo);

public:
	CDemoPlayer(CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, bool UseVideo, CMapDataOperations *pMapDataOperations = nullptr, ETimeMode TimeMode = ETimeMode::CACHED_FRAME, CKeyFrameMemory *pKeyFrameMemory = nullptr);
	CDemoPlayer(CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, bool UseVideo, TUpdateIntraTimesFunc &&UpdateIntraTimesFunc);
	~CDemoPlayer() override;

	void SetListener(IListener *pListener);

	int Load(class IStorage *pStorage, const char *pFilename, int StorageType, bool ResetSliceMarkers = true) noexcept;
	unsigned char *GetMapData(class IStorage *pStorage);
	// 操作对象为本次提取借用；默认使用原文件 I/O 和同目录提交。
	bool ExtractMap(class IStorage *pStorage, demo_output::COperations *pOutputOperations = nullptr, CDemoRecorder::CFileOperations *pFileOperations = nullptr) noexcept;
	// 返回预热是否完成；失败后可读取 ErrorMessage。
	bool Play();
	void Pause() override;
	void Unpause() override;
	void Stop(const char *pErrorMessage = "");
	void SetSpeed(float Speed) override;
	void SetSpeedIndex(int SpeedIndex) override;
	void AdjustSpeedIndex(int Offset) override;
	bool SeekPercent(float Percent) override;
	bool SeekTime(float Seconds) override;
	bool SeekTick(ETickOffset TickOffset) override;
	bool SetPos(int WantedTick) override;
	const CInfo *BaseInfo() const override { return &m_Info.m_Info; }
	void GetDemoName(char *pBuffer, size_t BufferSize) const override;
	bool GetDemoInfo(class IStorage *pStorage, const char *pFilename, int StorageType, CDemoHeader *pDemoHeader, CTimelineMarkers *pTimelineMarkers, CMapInfo *pMapInfo, IOHANDLE *pFile = nullptr, char *pErrorMessage = nullptr, size_t ErrorMessageSize = 0) const override;
	void KeepOpenAtVideoEnd(bool KeepOpen) { m_KeepOpenAtVideoEnd = KeepOpen; }
	const char *Filename() const override { return m_aFilename; }
	const char *ErrorMessage() const override { return m_aErrorMessage; }

	void Update(bool RealTime = true);
	bool IsSixup() const { return m_Sixup; }

	const CPlaybackInfo *Info() const { return &m_Info; }
	bool IsPlaying() const override { return m_File != nullptr; }
	const CMapInfo *GetMapInfo() const { return &m_MapInfo; }
};

class CDemoEditor : public IDemoEditor
{
	IStorage *m_pStorage;
	CSnapshotDelta *m_pSnapshotDelta;
	CSnapshotDelta *m_pSnapshotDeltaSixup;
	CDemoPlayer::CMapDataOperations *m_pMapDataOperations = nullptr;
	demo_output::COperations *m_pOutputOperations = nullptr;
	CDemoRecorder::CFileOperations *m_pRecordOperations = nullptr;
	bool SliceImpl(const char *pDemo, const char *pDst, const std::vector<SDemoSliceSegment> &vSegments, DEMOFUNC_FILTER pfnFilter, void *pUser, EDemoSliceOrder Order);

public:
	virtual void Init(CSnapshotDelta *pSnapshotDelta, CSnapshotDelta *pSnapshotDeltaSixup, class IStorage *pStorage, CDemoPlayer::CMapDataOperations *pMapDataOperations = nullptr, demo_output::COperations *pOutputOperations = nullptr, CDemoRecorder::CFileOperations *pRecordOperations = nullptr);
	bool Slice(const char *pDemo, const char *pDst, int StartTick, int EndTick, DEMOFUNC_FILTER pfnFilter, void *pUser) noexcept override;
	bool Slice(const char *pDemo, const char *pDst, const std::vector<SDemoSliceSegment> &vSegments, DEMOFUNC_FILTER pfnFilter, void *pUser, EDemoSliceOrder Order = EDemoSliceOrder::CHRONOLOGICAL) noexcept override;
};

#endif
