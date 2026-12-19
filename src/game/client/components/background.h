#ifndef GAME_CLIENT_COMPONENTS_BACKGROUND_H
#define GAME_CLIENT_COMPONENTS_BACKGROUND_H

#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/map.h>

#include <game/client/components/maplayers.h>
#include <game/map/map_load_task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#if defined(CONF_VIDEORECORDER)
// NOLINTNEXTLINE(readability-identifier-naming)
struct AVFormatContext;
// NOLINTNEXTLINE(readability-identifier-naming)
struct AVCodecContext;
// NOLINTNEXTLINE(readability-identifier-naming)
struct AVIOContext;
struct SwsContext;
// NOLINTNEXTLINE(readability-identifier-naming)
struct AVFrame;
// NOLINTNEXTLINE(readability-identifier-naming)
struct AVPacket;
#endif
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
// NOLINTNEXTLINE(cppcoreguidelines-virtual-class-destructor)
struct IMFSourceReader;
#endif

class CLayers;
class CMapImages;
class IJob;
// Special value to use background of current map
#define CURRENT_MAP "%current%"

// 界面图片背景纹理的最大边长：解码后在 worker 同步路径统一缩放至此上限。
inline constexpr int MAX_BACKGROUND_IMAGE_DIMENSION = 4096;

#if defined(CONF_VIDEORECORDER)
inline constexpr std::array<const char *, 10> BACKGROUND_IMAGE_EXTENSIONS = {
	".png",
	".webp",
	".jpg",
	".jpeg",
	".jfif",
	".bmp",
	".tga",
	".tif",
	".tiff",
	".gif",
};
#else
inline constexpr std::array<const char *, 2> BACKGROUND_IMAGE_EXTENSIONS = {
	".png",
	".webp",
};
#endif

#if defined(CONF_VIDEORECORDER)
inline constexpr std::array<const char *, 4> BACKGROUND_VIDEO_EXTENSIONS = {
	".mp4",
	".webm",
	".mov",
	".mkv",
};
#else
// 未启用 FFmpeg 时视频无法解码/播放，扫描与 UI 都不应把它当作可用背景格式。
inline constexpr std::array<const char *, 0> BACKGROUND_VIDEO_EXTENSIONS = {};
#endif

inline bool IsBackgroundImageExtension(const char *pName)
{
	if(pName == nullptr)
		return false;
	return std::any_of(BACKGROUND_IMAGE_EXTENSIONS.begin(), BACKGROUND_IMAGE_EXTENSIONS.end(), [pName](const char *pExtension) {
		return str_endswith_nocase(pName, pExtension);
	});
}

inline const char *FindBackgroundFileExtension(const char *pName)
{
	if(pName == nullptr)
		return nullptr;
	if(str_endswith_nocase(pName, ".map"))
		return ".map";
	for(const char *pExtension : BACKGROUND_IMAGE_EXTENSIONS)
	{
		if(str_endswith_nocase(pName, pExtension))
			return pExtension;
	}
	for(const char *pExtension : BACKGROUND_VIDEO_EXTENSIONS)
	{
		if(str_endswith_nocase(pName, pExtension))
			return pExtension;
	}
	return nullptr;
}

inline bool IsBackgroundVideoExtension(const char *pName)
{
	if(pName == nullptr)
		return false;
	return std::any_of(BACKGROUND_VIDEO_EXTENSIONS.begin(), BACKGROUND_VIDEO_EXTENSIONS.end(), [pName](const char *pExtension) {
		return str_endswith_nocase(pName, pExtension);
	});
}

inline void NormalizeBackgroundEntitiesValue(const char *pValue, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;

	if(pValue == nullptr)
	{
		pOut[0] = '\0';
		return;
	}

	while(*pValue == '/')
		++pValue;

	if(str_startswith_nocase(pValue, "assets/"))
		pValue += 7;

	if(str_startswith_nocase(pValue, "maps/"))
		pValue += 5;

	str_copy(pOut, pValue, OutSize);
}

inline bool IsDefaultBackgroundEntitiesValue(const char *pValue)
{
	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(pValue, aNormalized, sizeof(aNormalized));
	return aNormalized[0] == '\0';
}

inline bool IsCurrentMapBackgroundEntitiesValue(const char *pValue)
{
	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(pValue, aNormalized, sizeof(aNormalized));
	return str_comp(aNormalized, CURRENT_MAP) == 0;
}

inline bool TryGetBackgroundEntitiesAssetName(const char *pValue, char *pOut, int OutSize)
{
	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(pValue, aNormalized, sizeof(aNormalized));
	if(aNormalized[0] == '\0' || str_comp(aNormalized, CURRENT_MAP) == 0)
	{
		if(OutSize > 0)
			pOut[0] = '\0';
		return false;
	}

	str_copy(pOut, aNormalized, OutSize);
	if(str_endswith_nocase(pOut, ".map"))
		pOut[str_length(pOut) - 4] = '\0';
	return pOut[0] != '\0';
}

inline void BuildBackgroundEntitiesValueFromAsset(const char *pAssetName, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;

	if(pAssetName == nullptr || pAssetName[0] == '\0' || str_comp(pAssetName, "default") == 0)
	{
		pOut[0] = '\0';
		return;
	}

	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(pAssetName, aNormalized, sizeof(aNormalized));
	if(aNormalized[0] == '\0')
	{
		pOut[0] = '\0';
		return;
	}

	if(str_endswith_nocase(aNormalized, ".map") || IsBackgroundImageExtension(aNormalized) || IsBackgroundVideoExtension(aNormalized))
		str_copy(pOut, aNormalized, OutSize);
	else
		str_format(pOut, OutSize, "%s.map", aNormalized);
}

inline void BuildBackgroundEntitiesValueFromInput(const char *pValue, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return;

	if(pValue == nullptr)
	{
		pOut[0] = '\0';
		return;
	}

	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue(pValue, aNormalized, sizeof(aNormalized));
	if(aNormalized[0] == '\0')
	{
		pOut[0] = '\0';
		return;
	}

	if(str_comp(aNormalized, CURRENT_MAP) == 0)
	{
		str_copy(pOut, CURRENT_MAP, OutSize);
		return;
	}

	str_copy(pOut, aNormalized, OutSize);
}

inline bool BuildBackgroundEntitiesCommitValueFromInput(const char *pInputValue, const char *pCurrentConfigValue, char *pOut, int OutSize)
{
	if(OutSize <= 0)
		return false;

	BuildBackgroundEntitiesValueFromInput(pInputValue, pOut, OutSize);

	char aCurrentNormalized[IO_MAX_PATH_LENGTH];
	BuildBackgroundEntitiesValueFromInput(pCurrentConfigValue, aCurrentNormalized, sizeof(aCurrentNormalized));
	return str_comp(aCurrentNormalized, pOut) != 0;
}

// 图片背景超过阈值时改走 worker 解码（同步路径见 LoadImageBackground），
// 避免数百 MB 压缩数据与全尺寸像素在主线程整段解码冻结界面。
inline constexpr int64_t BACKGROUND_IMAGE_ASYNC_MIN_BYTES = 32LL * 1024 * 1024;
inline bool BackgroundImageShouldLoadAsync(int64_t FileSize)
{
	return FileSize > BACKGROUND_IMAGE_ASYNC_MIN_BYTES;
}

inline bool ShouldCommitBackgroundEntitiesInputOnBlur(bool WasActiveBeforeEditBox, bool IsActiveAfterEditBox, const char *pInputValue, const char *pCurrentConfigValue)
{
	if(!WasActiveBeforeEditBox || IsActiveAfterEditBox)
		return false;

	char aPendingValue[IO_MAX_PATH_LENGTH];
	return BuildBackgroundEntitiesCommitValueFromInput(pInputValue, pCurrentConfigValue, aPendingValue, sizeof(aPendingValue));
}

class IStorage;
class CBackgroundImageLoadJob;

bool LoadBackgroundImageData(const void *pData, unsigned DataSize, const char *pContextName, CImageInfo &Image);
bool LoadBackgroundImageFile(IStorage *pStorage, const char *pPath, CImageInfo &Image);

class CBackgroundEngineMap : public CMap
{
	MACRO_INTERFACE("background_enginemap")

public:
	using CMap::CMap;
};

namespace EntityBackgroundMap
{
	enum class ELoadResult
	{
		NOT_READY,
		READY,
		FAILED,
	};

	template<typename FStep>
	ELoadResult TryLoadStep(FStep &&Step)
	{
		try
		{
			return std::forward<FStep>(Step)() ? ELoadResult::READY : ELoadResult::NOT_READY;
		}
		catch(const std::bad_alloc &)
		{
			return ELoadResult::FAILED;
		}
		catch(const std::length_error &)
		{
			return ELoadResult::FAILED;
		}
	}

	template<typename TRenderer, typename TImages, typename TLayers, typename TMap>
	bool ReleaseResources(TRenderer &Renderer, TImages &Images, TLayers &Layers, TMap &PrivateMap)
	{
		// 清理持有地图数据的对象后，才能释放地图本身。
		return TryLoadStep([&] {
			Renderer.UnloadMap();
			Images.Unload();
			Layers.Unload();
			PrivateMap.Unload();
			return true;
		}) == ELoadResult::READY;
	}
} // namespace EntityBackgroundMap

// 菜单是否可见与解码线程的生存期独立。在游戏内更换主题时，新线程也应等待菜单再次显示。
class CBackgroundVideoPlayback
{
	std::mutex m_Mutex;
	std::condition_variable m_Wakeup;
	bool m_Paused = false;
	bool m_Stopped = true;
	double m_FrameInterval = 0.0;

public:
	// 只在上一个线程已退出、下一个线程还未启动时调用。
	void Start(double FrameInterval)
	{
		m_FrameInterval = FrameInterval;
		m_Stopped = false;
	}

	void SetPaused(bool Paused)
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Paused = Paused;
		}
		if(!Paused)
			m_Wakeup.notify_one();
	}

	void SetFrameInterval(double FrameInterval)
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_FrameInterval = FrameInterval;
	}

	void Stop()
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Stopped = true;
		}
		m_Wakeup.notify_one();
	}

	bool WaitForDecode(double &FrameInterval)
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		m_Wakeup.wait(Lock, [this] { return m_Stopped || !m_Paused; });
		if(m_Stopped)
			return false;
		FrameInterval = m_FrameInterval;
		return true;
	}
};

class CBackground : public CMapLayers
{
	bool ResetMapBackground();
	bool HandleMapBackgroundLoadResult(EntityBackgroundMap::ELoadResult Result);
	bool TryAdvanceMapBackground();
	void CancelMapBackgroundLoad();

protected:
	IEngineMap *m_pMap;
	bool m_Loaded;
	bool m_ImageBackground;
	bool m_VideoBackground = false;
	char m_aMapName[MAX_MAP_LENGTH];
	IGraphics::CTextureHandle m_BackgroundTexture;
#if defined(CONF_VIDEORECORDER)
	AVFormatContext *m_pVideoFormatContext = nullptr;
	AVCodecContext *m_pVideoCodecContext = nullptr;
	AVIOContext *m_pVideoIoContext = nullptr;
	IOHANDLE m_VideoFile = nullptr;
	SwsContext *m_pVideoSwsContext = nullptr;
	AVFrame *m_pVideoFrame = nullptr;
	AVFrame *m_pVideoRgbaFrame = nullptr;
	AVPacket *m_pVideoPacket = nullptr;
	int m_VideoStreamIndex = -1;
	int64_t m_VideoStartTime = 0;
	double m_VideoDuration = 0.0;
	double m_VideoLastFrameTime = -1.0;
	double m_VideoFrameInterval = 1.0 / 30.0;
	int64_t m_VideoLastUploadTime = 0;
	int m_VideoWidth = 0;
	int m_VideoHeight = 0;
	std::vector<uint8_t> m_vVideoFrameBuffer;
#endif
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
	struct SMfVideoFrame
	{
		std::vector<uint8_t> m_vData;
	};

	IMFSourceReader *m_pMfSourceReader = nullptr;
	std::thread m_MfVideoThread;
	std::mutex m_MfVideoFrameMutex;
	std::deque<SMfVideoFrame> m_vMfVideoQueuedFrames;
	std::vector<std::vector<uint8_t>> m_vMfVideoFreeFrameBuffers;
	std::atomic<bool> m_MfVideoThreadRunning{false};
	CBackgroundVideoPlayback m_MfVideoPlayback;
	int64_t m_MfVideoLastUploadTime = 0;
	bool m_MfVideoBackground = false;
	bool m_MfStarted = false;
#endif

	//to avoid memory leak when switching to %current%
	CBackgroundEngineMap *m_pBackgroundMap = nullptr;
	CLayers *m_pBackgroundLayers;
	CMapImages *m_pBackgroundImages;
	std::shared_ptr<IJob> m_pBackgroundMapLoadJob;
	bool m_BackgroundImagesLoading = false;
	std::shared_ptr<CBackgroundImageLoadJob> m_pBackgroundImageLoadJob;

	virtual CBackgroundEngineMap *CreateBGMap();
	void ClearImageBackground(bool UnloadTexture = true);
	bool LoadImageBackground(const char *pPath);
	bool BackgroundImageShouldLoadAsync(IStorage *pStorage, const char *pPath) const;
	bool BeginImageBackgroundLoad(const char *pPath);
	void CancelImageBackgroundLoad();
	bool AdvanceImageBackgroundLoad();
	bool HasPendingImageBackgroundLoad() const { return m_pBackgroundImageLoadJob != nullptr; }
	void ClearVideoBackground(bool UnloadTexture = true);
	bool LoadVideoBackground(const char *pPath);
	bool UpdateVideoBackground();
	void RenderBackgroundColor();
	bool RenderBackgroundTexture();
	IGraphics::CTextureHandle ActiveBackgroundTexture() const { return m_BackgroundTexture; }
#if defined(CONF_VIDEORECORDER)
	bool DecodeNextVideoFrame(bool StoreRgbaFrame = true);
	bool RestartVideoBackground();
	bool UploadVideoFrame();
#endif
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_VIDEORECORDER)
	bool LoadMediaFoundationVideoBackground(const char *pPath);
	bool DecodeNextMediaFoundationVideoFrame(double TargetFrameTime, std::vector<uint8_t> &vFrameBuffer);
	bool RestartMediaFoundationVideoBackground();
	void StopMediaFoundationVideoThread();
	void MediaFoundationVideoThreadFunc();
#endif

public:
	CBackground(ERenderType MapType = ERenderType::RENDERTYPE_BACKGROUND_FORCE, bool OnlineOnly = true);
	~CBackground() override;
	int Sizeof() const override { return sizeof(*this); }

	void OnInit() override;
	void OnShutdown() override;
	void OnMapLoad() override;
	void OnRender() override;
	// 返回是否已渲染背景，调用方需要区别于 CMapLayers::RenderCustom() 的 void 接口。
	// NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method)
	bool RenderCustom(const vec2 &Center, float Zoom);
	// 菜单预览显式请求实体背景，不依赖在线状态或全局实体开关。
	void RenderPreview(const vec2 &Center, float Zoom, CMapLayers &PreviewLayers);

	void LoadBackground();
	const char *MapName() const { return m_aMapName; }
};

#endif
