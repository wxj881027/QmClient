#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCREENSHOT_MANAGER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCREENSHOT_MANAGER_H

#include <base/types.h>

#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/screenshot_image_job.h>
#include <game/client/components/qmclient/watermark_compositor.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class IEngine;
class CGpuUploadLimiter;
class CQmScreenshotWatermarkJob;
class CQmScreenshotWatermarkCache
{
public:
	std::shared_ptr<const CImageInfo> PreviewBase(IStorage *pStorage, const std::string &SourcePath, int StorageType, int MaxEdge, bool *pCreated = nullptr);
	std::shared_ptr<const CImageInfo> CachedPreviewBase() const;
	std::vector<std::shared_ptr<const std::vector<unsigned char>>> FontData(IStorage *pStorage, const std::vector<std::string> &vPaths);
	std::shared_ptr<const CImageInfo> LogoImage(IStorage *pStorage, const std::string &Path, int MaxEdge);
	std::shared_ptr<const CImageInfo> CachedLogoImage(const std::string &Path, int MaxEdge) const;
	std::shared_ptr<const CImageInfo> TextStamp(const std::string &Text, int ImageWidth, int LayerSize) const;
	void CacheTextStamp(const std::string &Text, int ImageWidth, int LayerSize, std::shared_ptr<const CImageInfo> pStamp);

	static std::shared_ptr<CImageInfo> MakeSharedImage()
	{
		return std::shared_ptr<CImageInfo>(new CImageInfo(), [](CImageInfo *pImage) {
			if(pImage != nullptr)
			{
				pImage->Free();
				delete pImage;
			}
		});
	}

private:
	mutable std::mutex m_Mutex;
	std::string m_BasePath;
	int m_BaseStorageType = 0;
	int m_BaseMaxEdge = 0;
	std::shared_ptr<const CImageInfo> m_pBaseImage;
	std::vector<std::string> m_vFontPaths;
	bool m_FontsLoaded = false;
	std::vector<std::shared_ptr<const std::vector<unsigned char>>> m_vFontData;
	std::string m_LogoPath;
	int m_LogoMaxEdge = 0;
	std::shared_ptr<const CImageInfo> m_pLogoImage;
	std::string m_TextStampText;
	int m_TextStampImageWidth = 0;
	int m_TextStampLayerSize = 0;
	std::shared_ptr<const CImageInfo> m_pTextStamp;
};

enum
{
	// 预览纹理上限按 4K 画布像素留余量；预览实际分辨率由编辑器画布物理像素决定。
	QM_SCREENSHOT_PREVIEW_MAX_EDGE = 4096,
};

// 预览纹理分辨率跟编辑器画布的实际物理像素 1:1，避免纹理被 GPU 二次放大或缩小。
// 传入源图尺寸时按 fit 后的显示尺寸计算；源图尺寸未知（首帧）时用画布长边估算。
inline int QmScreenshotPreviewEdge(int CanvasWidthPx, int CanvasHeightPx, int SourceWidth = 0, int SourceHeight = 0)
{
	if(CanvasWidthPx <= 0 || CanvasHeightPx <= 0)
		return 1;
	const int CanvasEdge = std::clamp(std::max(CanvasWidthPx, CanvasHeightPx), 1, (int)QM_SCREENSHOT_PREVIEW_MAX_EDGE);
	if(SourceWidth <= 0 || SourceHeight <= 0)
		return CanvasEdge;
	const double Scale = std::min(static_cast<double>(CanvasWidthPx) / SourceWidth, static_cast<double>(CanvasHeightPx) / SourceHeight);
	const int DisplayEdge = (int)std::lround(std::max(SourceWidth, SourceHeight) * Scale);
	return std::clamp(DisplayEdge, 1, (int)QM_SCREENSHOT_PREVIEW_MAX_EDGE);
}

// 取消与最终替换串行：取消先发生时保留旧文件，替换已提交时不撤回成功结果。
class CQmScreenshotExportControl
{
	mutable std::mutex m_Mutex;
	bool m_Canceled = false;
	bool m_Committed = false;

public:
	void Cancel();
	bool Canceled() const;
	bool Commit(const std::string &TempPath, const std::string &TargetPath);
	// 删除及其诊断可能分配内存；失败返回 false，不能让异常逃出候选析构。
	static bool TryRemoveCandidate(const std::string &Path) noexcept;
	// 回调按 fs_remove 约定返回 0 表示成功，仅在本次调用期间借用，不重试部分删除。
	template<typename TRemove>
	static bool TryRemoveCandidate(const std::string &Path, TRemove &&Remove) noexcept
	{
		try
		{
			return std::forward<TRemove>(Remove)(Path.c_str()) == 0;
		}
		catch(...)
		{
			return false;
		}
	}
};

// 截图页只负责选择文件，水印处理放在这个独立模块中，便于其它卡片复用。
class CQmScreenshotManager
{
	friend class CQmScreenshotWatermarkJob;

public:
	enum class EWatermarkPosition
	{
		BOTTOM_LEFT,
		BOTTOM_RIGHT,
		TOP_LEFT,
		TOP_RIGHT,
	};

	struct SEntry
	{
		std::string m_RelativePath;
		time_t m_Modified = 0;
		int m_StorageType = IStorage::TYPE_SAVE;
	};

	struct SWatermarkOptions
	{
		bool m_ShowTimestamp = true;
		bool m_ShowMapName = true;
		std::string m_CustomText;
		EWatermarkPosition m_Position = EWatermarkPosition::BOTTOM_LEFT;
		bool m_Editor = false;
		SQmWatermarkLayer m_TextLayer;
		SQmWatermarkLayer m_LogoLayer;
		std::string m_LogoPath;
	};

	// 预览和导出共用同一套片段拼接规则，避免两条路径显示不同的水印内容。
	static std::string ComposeWatermarkText(const char *pTimestamp, const char *pMapName, const std::string &CustomText)
	{
		std::string Text;
		const auto AppendPart = [&Text](const char *pPart) {
			if(pPart == nullptr || pPart[0] == '\0')
				return;
			if(!Text.empty())
				Text += " | ";
			Text += pPart;
		};
		AppendPart(pTimestamp);
		if(pMapName != nullptr && pMapName[0] != '\0')
		{
			const std::string MapPart = std::string("MAP: ") + pMapName;
			AppendPart(MapPart.c_str());
		}
		AppendPart(CustomText.c_str());
		return Text;
	}

	// 缩略图条目：纹理就绪前 m_Loading 为真；加载失败是终态，不再重试同一路径。
	struct SThumbnail
	{
		IGraphics::CTextureHandle m_Texture;
		int m_Width = 0;
		int m_Height = 0;
		bool m_Loading = false;
		bool m_LoadFailed = false;
		// 纹理首次就绪后的淡入起点；列表与详情共用，mutable 因绘制持 const 引用。
		mutable int64_t m_AppearStart = 0;
	};

	void Refresh(IStorage *pStorage, const char *pFolder = "screenshots", int StorageType = IStorage::TYPE_ALL);
	const std::vector<SEntry> &Entries() const { return m_vEntries; }

	// 只查缓存并按可见性排队，不在渲染线程做任何磁盘或解码工作。
	// 返回的条目在 m_Loading 时纹理尚不可用，调用方保留占位底色即可。
	// 指针在下一次 LoadThumbnail 插入或 PumpThumbnails 淘汰之前有效，只可当帧使用。
	const SThumbnail *LoadThumbnail(const char *pPath, int StorageType);
	// 每帧渲染完可见项后调用一次：回收后台结果、按 GPU 上传预算上传纹理并淘汰超限条目。
	void PumpThumbnails(IGraphics *pGraphics, IStorage *pStorage, IEngine *pEngine, CGpuUploadLimiter *pLimiter);
	// 卸载失败或缺少图形接口时保留句柄，后续 Pump 重试；清理完成前不复用旧缓存。
	void ClearThumbnails(IGraphics *pGraphics);

	// 请求时保存时间、地图及配置的值快照；后台处理不访问菜单或当前连接状态。
	static SWatermarkOptions CurrentWatermarkOptions();
	static IGraphics::FScreenshotProcessor CaptureProcessor(IStorage *pStorage, bool Watermark, const SWatermarkOptions &Options, const char *pMapName, time_t Timestamp);

	std::string BuildWatermarkText(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const SWatermarkOptions &Options) const;

	// 编辑器会话内复用预览底图、字体、Logo 与文字印章；关闭编辑器即释放。
	static std::shared_ptr<CQmScreenshotWatermarkCache> CreateWatermarkPreviewCache();
	// 从指定存储路径读取图片，合成水印后写入用户保存目录。源文件不会被覆盖。
	bool ApplyWatermark(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const char *pTargetPath, const SWatermarkOptions &Options) const;
	std::shared_ptr<CQmScreenshotWatermarkJob> CreateWatermarkJob(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const char *pTargetPath, const SWatermarkOptions &Options, int PreviewMaxEdge = 0, std::shared_ptr<CQmScreenshotWatermarkCache> pCache = nullptr, bool BasePreviewOnly = false, bool ReturnPreviewImage = true) const;
	static bool SavePngAtomically(const std::string &TargetPath, const CImageInfo &Image, const char *pComment, CQmScreenshotExportControl *pControl = nullptr);

private:
	struct SCaptureMetadata
	{
		std::string m_Timestamp;
		std::string m_MapName;
		std::string m_Comment;
	};
	const SCaptureMetadata &CaptureMetadata(IStorage *pStorage, const char *pPath, int StorageType) const;
	static bool ReadCaptureMetadataRaw(IStorage *pStorage, const char *pPath, int StorageType, SCaptureMetadata &Metadata);
	static std::string BuildWatermarkTextFromMetadata(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const SWatermarkOptions &Options, const SCaptureMetadata &Metadata);
	static bool PrepareEditorWatermark(IStorage *pStorage, int ImageWidth, int ImageHeight, const std::string &Text, const SWatermarkOptions &Options, const std::vector<std::string> &vFontPaths, std::array<SQmWatermarkBounds, 2> *pBounds, CQmScreenshotWatermarkCache *pCache, std::shared_ptr<const CImageInfo> *ppTextStamp = nullptr, std::shared_ptr<const CImageInfo> *ppLogoStamp = nullptr);
	static bool DrawEditorWatermark(IStorage *pStorage, CImageInfo &Image, const std::string &Text, const SWatermarkOptions &Options, const std::vector<std::string> &vFontPaths, std::array<SQmWatermarkBounds, 2> *pBounds = nullptr, CQmScreenshotWatermarkCache *pCache = nullptr);
	static bool DrawWatermark(IStorage *pStorage, CImageInfo &Image, const std::string &Text, EWatermarkPosition Position, const std::vector<std::string> &vFontPaths = {});

	struct SScanContext
	{
		std::vector<SEntry> *m_pEntries;
		std::string m_Folder;
	};

	struct SThumbnailEntry
	{
		SThumbnail m_Thumbnail;
		std::shared_ptr<CQmScreenshotImageJob> m_pJob;
		std::string m_Path;
		int m_StorageType = IStorage::TYPE_SAVE;
		uint64_t m_LastUsedFrame = 0;
		bool m_Requested = false;
		// 常规预算装不下的超采样静帧：改用大预算并独占全部解码槽位重试。
		bool m_LargeBudget = false;
	};

	static int ScanCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser);
	static bool LoadScreenshotImage(IStorage *pStorage, const char *pPath, int StorageType, CImageInfo &Image);
	static bool EnsureRgba(CImageInfo &Image);
	static void BlendPixel(CImageInfo &Image, int X, int Y, ColorRGBA Color);
	static void DrawBitmapText(CImageInfo &Image, const std::string &Text, int X, int Y, int Scale, ColorRGBA Color);
	static int TextWidth(const std::string &Text, int Scale);
	static std::string ThumbnailKey(const char *pPath, int StorageType);
	void PumpThumbnailWork(IGraphics *pGraphics, IStorage *pStorage, IEngine *pEngine, CGpuUploadLimiter *pLimiter);

	std::vector<SEntry> m_vEntries;
	mutable std::unordered_map<std::string, SCaptureMetadata> m_CaptureMetadata;
	std::unordered_map<std::string, SThumbnailEntry> m_vThumbnails;
	// 本帧按可见顺序排队的缩略图键：只在当前可见项上启动后台任务，滚动过快不会堆积陈旧请求。
	std::vector<std::string> m_vThumbnailRequests;
	uint64_t m_ThumbnailFrame = 0;
	bool m_ThumbnailClearPending = false;
};

// 后台任务只持有路径和内容快照，不借用菜单、配置或其 Storage。
class CQmScreenshotWatermarkJob : public IJob
{
	std::string m_SourcePath;
	std::string m_TargetPath;
	std::string m_Text;
	std::string m_Comment;
	std::vector<std::string> m_vFontPaths;
	CQmScreenshotManager::SWatermarkOptions m_Options;
	std::shared_ptr<CQmScreenshotWatermarkCache> m_pCache;
	int m_PreviewMaxEdge;
	CImageInfo m_Preview;
	std::array<SQmWatermarkBounds, 2> m_aBounds{};
	CQmScreenshotExportControl m_Control;
	bool m_Saved = false;
	bool m_Succeeded = false;
	bool m_BasePreviewOnly = false;
	bool m_ReturnPreviewImage = true;
	void Run() override;

public:
	CQmScreenshotWatermarkJob(std::string SourcePath, std::string TargetPath, std::string Text, std::string Comment, std::vector<std::string> vFontPaths, CQmScreenshotManager::SWatermarkOptions Options, int PreviewMaxEdge = 0, std::shared_ptr<CQmScreenshotWatermarkCache> pCache = nullptr, bool BasePreviewOnly = false, bool ReturnPreviewImage = true);
	~CQmScreenshotWatermarkJob() override { m_Preview.Free(); }
	const CImageInfo *Preview() const { return State() == STATE_DONE && m_Preview.m_pData != nullptr ? &m_Preview : nullptr; }
	// GPU 编辑器预览成功时可能只更新印章与边框，无需再返回整张底图。
	bool Succeeded() const { return State() == STATE_DONE && m_Succeeded; }
	const std::string &Text() const { return m_Text; }
	// 纹理上传直接接管预览像素，避免渲染线程再整图复制一份大纹理。
	CImageInfo TakePreview() { return State() == STATE_DONE ? std::move(m_Preview) : CImageInfo(); }
	const std::array<SQmWatermarkBounds, 2> &Bounds() const { return m_aBounds; }
	void Cancel() { m_Control.Cancel(); }
	bool Canceled() const { return m_Control.Canceled(); }
	bool Saved() const { return State() == STATE_DONE && m_Saved; }
};

#endif
