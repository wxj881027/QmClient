#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_LOADER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_LOADER_H

#include "map_image_requests.h"
#include "map_image_stream.h"
#include "preview_image_file.h"

#include <base/system.h>

#include <engine/client/map_download_resolver.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/layers.h>
#include <game/map/map_preview_camera.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// downloadedmaps 前缀枚举回调：挑出 <名>_<sha256|crc>.map 中修改时间最新的有效地图。
struct SMapDownloadProbeContext
{
	const char *m_pPrefix;
	char m_aBest[IO_MAX_PATH_LENGTH];
	time_t m_BestTime;
	IStorage *m_pStorage = nullptr;
	int64_t m_MaxBytes = -1;
	const IJob *m_pJob = nullptr;
};

inline int ProbeDownloadedMap(const CFsFileInfo *pInfo, int IsDir, int DirType, void *pUser)
{
	SMapDownloadProbeContext *pProbe = static_cast<SMapDownloadProbeContext *>(pUser);
	if(pProbe->m_pJob && pProbe->m_pJob->State() == IJob::STATE_ABORTED)
		return 1;
	if(IsDir || pInfo->m_TimeModified <= pProbe->m_BestTime)
		return 0;
	const std::string_view Name = pInfo->m_pName;
	const std::string_view Prefix = pProbe->m_pPrefix;
	if(Name.size() <= Prefix.size() || !Name.starts_with(Prefix) || Name[Prefix.size()] != '_' ||
		!QmMapDownloadSuffixIsHashed(Name.substr(Prefix.size() + 1)))
		return 0;
	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "downloadedmaps/%s", pInfo->m_pName);
	if(pProbe->m_pStorage != nullptr && !QmPreviewMapFileHasDataHeader(pProbe->m_pStorage, aPath, pProbe->m_MaxBytes))
		return 0;
	pProbe->m_BestTime = pInfo->m_TimeModified;
	str_copy(pProbe->m_aBest, aPath, sizeof(pProbe->m_aBest));
	return 0;
}

// 与 CClient::LoadMapSearch 的本地解析同序（绝不联网）：
// 1) 客户端刚加载过的地图直接用真实路径（哈希命名也能精确命中）；
// 2) maps/<名>.map 精确命中；3) maps/ 子目录搜索；
// 4) downloadedmaps/<名>_<sha256|crc>.map 前缀枚举，取修改时间最新。
inline bool ResolveLocalPreviewMapPath(IStorage *pStorage, const char *pCurrentMapPath, const char *pMapName, char *pOut, size_t OutSize, int64_t MaxBytes = -1, const IJob *pJob = nullptr)
{
	const auto Cancelled = [&] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
	if(pStorage == nullptr || pMapName == nullptr || pOut == nullptr || OutSize == 0 || Cancelled())
		return false;
	if(pCurrentMapPath != nullptr && pCurrentMapPath[0] != '\0')
	{
		str_copy(pOut, pCurrentMapPath, OutSize);
		if(pStorage->FileExists(pOut, IStorage::TYPE_ALL_OR_ABSOLUTE) && QmPreviewMapFileHasDataHeader(pStorage, pOut, MaxBytes))
			return true;
	}

	char aMapPath[IO_MAX_PATH_LENGTH];
	str_format(aMapPath, sizeof(aMapPath), "maps/%s.map", pMapName);
	if(pStorage->FileExists(aMapPath, IStorage::TYPE_ALL) && QmPreviewMapFileHasDataHeader(pStorage, aMapPath, MaxBytes))
	{
		str_copy(pOut, aMapPath, OutSize);
		return true;
	}

	char aLeaf[IO_MAX_PATH_LENGTH];
	if(Cancelled())
		return false;
	str_format(aLeaf, sizeof(aLeaf), "%s.map", pMapName);
	if(pStorage->FindFile(aLeaf, "maps", IStorage::TYPE_ALL, pOut, OutSize, Cancelled) && QmPreviewMapFileHasDataHeader(pStorage, pOut, MaxBytes))
		return true;

	SMapDownloadProbeContext Probe;
	if(Cancelled())
		return false;
	Probe.m_pJob = pJob;
	Probe.m_pStorage = pStorage;
	Probe.m_MaxBytes = MaxBytes;
	Probe.m_pPrefix = pMapName;
	Probe.m_aBest[0] = '\0';
	Probe.m_BestTime = 0;
	pStorage->ListDirectoryInfo(IStorage::TYPE_ALL, "downloadedmaps", ProbeDownloadedMap, &Probe);
	if(!Cancelled() && Probe.m_aBest[0] != '\0')
	{
		str_copy(pOut, Probe.m_aBest, OutSize);
		return true;
	}
	return false;
}

// 内嵌 quad 图按 GPU 上限降采样；tile 图集依赖原始尺寸，不能缩放。
inline constexpr int QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION = 4096;
// 超过此大小的内嵌图若流式解码失败，不再回退整块解压，避免压力图拖垮内存。
inline constexpr int64_t QM_PREVIEW_EMBEDDED_IMAGE_STREAM_LIMIT = 64LL * 1024 * 1024;

inline bool QmPreviewImageDownsampleSize(int Width, int Height, int &OutWidth, int &OutHeight)
{
	if(Width <= 0 || Height <= 0)
		return false;
	if(Width <= QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION && Height <= QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION)
		return false;
	const double Scale = std::min(
		(double)QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION / Width,
		(double)QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION / Height);
	OutWidth = std::clamp((int)std::lround(Width * Scale), 1, QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION);
	OutHeight = std::clamp((int)std::lround(Height * Scale), 1, QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION);
	return OutWidth < Width || OutHeight < Height;
}

// 边解压边抽样到目标缩略尺寸：不分配原始分辨率的 RGBA 缓冲。
// 适用于只被 quad 层引用的超大内嵌图（例如 24000x16000 的压力测试图）。
inline bool QmPreviewLoadEmbeddedImageDownsampled(CDataFileReader &Reader, int DataIndex, int SrcWidth, int SrcHeight,
	int DstWidth, int DstHeight, CImageInfo &Out, const IJob *pJob)
{
	if(SrcWidth <= 0 || SrcHeight <= 0 || DstWidth <= 0 || DstHeight <= 0 || DstWidth > SrcWidth || DstHeight > SrcHeight)
		return false;
	if((pJob && pJob->State() == IJob::STATE_ABORTED) || !Reader.CanReadCompressedData(DataIndex))
		return false;
	const uint64_t PixelBytes = static_cast<uint64_t>(SrcWidth) * SrcHeight * 4;
	const int DataSize = Reader.GetDataSize(DataIndex);
	if(DataSize <= 0 || static_cast<uint64_t>(DataSize) < PixelBytes)
		return false;

	// 两个目标维度都不比来源大，字节数已经过上面的数据块长度校验。
	const size_t OutBytes = static_cast<size_t>(DstWidth) * DstHeight * 4;
	std::unique_ptr<uint8_t, decltype(&free)> pOut(static_cast<uint8_t *>(malloc(OutBytes)), free);
	std::unique_ptr<int[]> pColumns(new(std::nothrow) int[DstWidth]);
	if(!pOut || !pColumns)
		return false;
	for(int X = 0; X < DstWidth; ++X)
		pColumns[X] = static_cast<int>((static_cast<int64_t>(X) * SrcWidth + SrcWidth / 2) / DstWidth);

	// 横向取像素中心，纵向沿用映射到目标行的第一条源行。
	// 只跟踪下一个采样的绝对像素下标，无需为超宽图片分配整行。
	size_t Offset = 0;
	size_t RowStart = 0;
	int X = 0;
	int Y = 0;
	const bool Read = MapImageStream::Inflate(Reader, DataIndex, pJob, static_cast<size_t>(PixelBytes), nullptr, [&](const uint8_t *pPixels, size_t Count) {
		while(Y < DstHeight)
		{
			const size_t Index = RowStart + pColumns[X];
			if(Index >= Offset + Count)
				break;
			mem_copy(pOut.get() + (static_cast<size_t>(Y) * DstWidth + X) * 4, pPixels + (Index - Offset) * 4, 4);
			if(++X == DstWidth)
			{
				X = 0;
				++Y;
				const auto SrcY = (static_cast<int64_t>(Y) * SrcHeight + DstHeight - 1) / DstHeight;
				RowStart = static_cast<size_t>(SrcY) * SrcWidth;
			}
		}
		Offset += Count;
		return true;
	}, 4);
	if(!Read || Y != DstHeight)
		return false;
	Out.m_Width = static_cast<size_t>(DstWidth);
	Out.m_Height = static_cast<size_t>(DstHeight);
	Out.m_Format = CImageInfo::FORMAT_RGBA;
	Out.m_pData = pOut.release();
	return true;
}

// worker 只拥有本地地图与解码结果；不引用菜单、客户端状态或图形接口。
class CQmBrowserMapPreviewLoadJob : public IJob
{
	IStorage *m_pStorage;
	char m_aName[MAX_MAP_LENGTH];
	// 由读取任务独占。地图打开前保存候选路径，之后用于保留跨批次的外部贴图路径。
	char m_aReadPath[IO_MAX_PATH_LENGTH];
	bool m_Sixup;
	bool m_ExactSource = false;
	// 实体背景缩略图只需要游戏层之前的背景图层；跳过 game/front 后
	// 不再解码它们的图片，减少 worker 和显存开销。
	bool m_BackgroundOnly;
	int64_t m_MaxBytes;
	int m_MaxQuadDimension;

	bool Cancelled() const { return State() == STATE_ABORTED; }

public:
	void Run() override
	{
		char aPath[IO_MAX_PATH_LENGTH];
		if(Cancelled())
			return;
		if(m_ExactSource)
		{
			// 主题、实体背景和编辑器已选定具体文件。缺失或超限时不能拿同名游戏地图填缓存。
			if(!QmPreviewMapFileHasDataHeader(m_pStorage, m_aReadPath, m_MaxBytes))
				return;
			str_copy(aPath, m_aReadPath);
		}
		else if(!ResolveLocalPreviewMapPath(m_pStorage, m_aReadPath, m_aName, aPath, sizeof(aPath), m_MaxBytes, this))
			return;
		if(Cancelled())
			return;
		m_pMap = std::make_unique<CMap>(m_pStorage);
		if(!m_pMap->Load(aPath, IStorage::TYPE_ALL_OR_ABSOLUTE, {.m_Cancelled = [this] { return Cancelled(); }}) || Cancelled())
			return;
		m_pLayers = std::make_unique<CLayers>();
		// 预览渲染不需要瓦片 skip 表；完整初始化会同步解压并扫描所有 tile 层，
		// 对大型地图纯属额外成本。实体背景预览仍只认游戏层。
		m_pLayers->Init(m_pMap.get(), m_BackgroundOnly, false);
		// 实体背景预览也按游戏内初始镜头取景：优先普通出生点，其次队伍
		// 出生点/计时起点。没有游戏层的纯背景地图则保持无起点，由渲染端
		// 回退到原点；不能把所有地图都按整图中心取景。
		for(const auto *pLayer : {m_pLayers->GameLayer(), m_BackgroundOnly ? nullptr : m_pLayers->FrontLayer()})
		{
			if(Cancelled())
				return;
			// 完整设计图按游戏层尺寸取景，不需要扫描出生点。
			if(m_Start || (m_ExactSource && !m_BackgroundOnly))
				break;
			if(!pLayer)
				continue;
			const int DataIndex = pLayer == m_pLayers->GameLayer() ? pLayer->m_Data : pLayer->m_Front;
			const auto *pTiles = static_cast<const CTile *>(m_pMap->GetData(DataIndex));
			const int Size = m_pMap->GetDataSize(DataIndex);
			if(pTiles && Size > 0)
				m_Start = QmBrowserMapPreviewFindStart({pTiles, static_cast<size_t>(Size) / sizeof(CTile)}, pLayer->m_Width, pLayer->m_Height);
		}
		// 与实际地图复用用途判定和图层预读，避免渲染器初始化时在主线程展开装饰瓦片。
		if(!m_Usage.Collect(*m_pLayers, m_BackgroundOnly, this, SMapImageUsage::EMode::PREVIEW))
			return;
		m_vImages.resize(m_Usage.m_Count);
		// 仅分批上传方能消费别名。独立解码仍逐项交出可单独释放的像素。
		if(m_BatchBytes && m_Usage.m_Count > 1)
			m_pRequests.reset(new(std::nothrow) CMapImageRequests);
		m_FirstBatchEnd = DecodeImages(*this, 0, m_FirstOversized);
		m_Success = m_FirstBatchEnd >= 0;
	}

private:
	friend class CQmPreviewImageQueue;
	// 仅由主线程在初次加载结束后领取。取消后仍可能有旧 worker 在收尾，不能再交给另一队列。
	bool m_ImageQueueClaimed = false;
	int m_FirstBatchEnd = 0;
	bool m_FirstOversized = false;
	size_t m_BatchBytes = 0;
	std::unique_ptr<CMapImageRequests> m_pRequests;
	// 下一张图片需要另起一批时保留已核对的条目，避免重新解压名称和重复查找别名。
	std::optional<CMapItemImage_v2> m_DeferredImage;
	int m_DeferredSize = 0;
	// 工作线程只读已发布的来源编号，不能再读主线程可能已移走的像素。
	std::array<int, MAX_MAPIMAGES> m_aSource;

	// 数组在初次加载时一次分配。后续任务只写尚未发布的尾部，主线程仅消费完成的前缀。
	int DecodeImages(const IJob &Job, int First, bool &Oversized)
	{
		const auto Stopped = [&] { return Job.State() == STATE_ABORTED; };
		const int Count = m_Usage.m_Count;
		size_t Remaining = m_BatchBytes ? m_BatchBytes : SIZE_MAX;
		for(int Index = First; Index < Count && !Stopped(); ++Index)
		{
			const auto Usage = m_Usage.m_aFlags[Index];
			if(Usage == 0)
				continue;
			if(Remaining == 0)
				return Index;
			const int Limit = Usage == SMapImageUsage::QUAD ? m_MaxQuadDimension : 0;
			std::optional<CMapItemImage_v2> ImageItem;
			int DataSize = 0;
			if(m_DeferredImage)
			{
				ImageItem = m_DeferredImage;
				m_DeferredImage.reset();
				DataSize = m_DeferredSize;
			}
			else
			{
				ImageItem = MapRenderItems::ReadImage(*m_pMap, m_Usage.m_Start + Index);
				if(!ImageItem)
					return -1;
				if(ImageItem->m_Version > 1 && ImageItem->m_MustBe1 != 1)
					continue;
				if(ImageItem->m_External)
				{
					const char *pName = m_pMap->GetDataString(ImageItem->m_ImageName);
					const bool ValidName = pName && pName[0] != '\0';
					if(ValidName)
						MapImageStream::ExternalPath(m_aReadPath, sizeof(m_aReadPath), pName, m_Sixup);
					m_pMap->UnloadData(ImageItem->m_ImageName);
					if(!ValidName)
						continue;
				}
				if(m_pRequests)
				{
					const int Previous = m_pRequests->Previous(Index, *ImageItem, ImageItem->m_External ? m_aReadPath : "", Usage, Limit);
					if(Previous >= 0 && Previous < Index && m_aSource[Previous] >= 0)
					{
						m_aSource[Index] = m_aSource[Previous];
						continue;
					}
				}
				if(!ImageItem->m_External && ImageItem->m_Width > 0 && ImageItem->m_Height > 0)
					DataSize = m_pMap->GetDataSize(ImageItem->m_ImageData);
				// 外部图的尺寸由文件决定，单独开始一批。内嵌图按原始尺寸保守估算。
				if(m_BatchBytes && Remaining < m_BatchBytes &&
					(ImageItem->m_External || (DataSize > 0 && static_cast<size_t>(DataSize) > Remaining)))
				{
					m_DeferredImage = ImageItem;
					m_DeferredSize = DataSize;
					return Index;
				}
			}
			if(ImageItem->m_External)
			{
				const std::function<bool()> Cancelled = Stopped;
				if(IOHANDLE File = m_pStorage->OpenFile(m_aReadPath, IOFLAG_READ, IStorage::TYPE_ALL))
				{
					int Incompatible = 0;
					CImageLoader::LoadPngRaw(File, m_aReadPath, m_vImages[Index], Incompatible, Cancelled);
				}
			}
			else if(ImageItem->m_Width > 0 && ImageItem->m_Height > 0)
			{
				CImageInfo &Image = m_vImages[Index];
				Image.m_Width = ImageItem->m_Width;
				Image.m_Height = ImageItem->m_Height;
				Image.m_Format = CImageInfo::FORMAT_RGBA;
				size_t ExpectedSize = 0;
				const bool ValidSize = DataSize > 0 && Image.DataSize(ExpectedSize) && ExpectedSize == static_cast<size_t>(DataSize);
				int DstWidth = 0;
				int DstHeight = 0;
				bool Loaded = false;
				if(Usage == SMapImageUsage::QUAD &&
					ValidSize &&
					QmPreviewImageDownsampleSize(ImageItem->m_Width, ImageItem->m_Height, DstWidth, DstHeight))
				{
					Loaded = QmPreviewLoadEmbeddedImageDownsampled(
						*m_pMap->GetReader(), ImageItem->m_ImageData,
						ImageItem->m_Width, ImageItem->m_Height, DstWidth, DstHeight, Image, &Job);
					if(Stopped())
						return -1;
				}
				// 大图沿用上面的最近邻缩略规则。其余受限预览可直接解压到双三次缩放器。
				if(!Loaded && !Stopped() && ValidSize && DataSize <= QM_PREVIEW_EMBEDDED_IMAGE_STREAM_LIMIT)
				{
					MapImageStream::ReadEmbedded(*m_pMap, *m_pMap->GetReader(), ImageItem->m_ImageData, Job,
						Image, Limit, QM_PREVIEW_EMBEDDED_IMAGE_STREAM_LIMIT);
				}
			}
			if(Stopped())
				return -1;
			// 实体背景的外部图片沿用原有尺寸和双三次采样。浏览器未指定上限，
			// 同时被 tile 层使用的图集也始终保留原尺寸。
			CImageInfo &Image = m_vImages[Index];
			int Width = 0;
			int Height = 0;
			if(MapImageStream::ResizeDimensions(Image, Limit, Width, Height))
			{
				MapImageStream::Resize(Job, Image, Width, Height);
				if(Image.m_Width != (size_t)Width || Image.m_Height != (size_t)Height)
					return -1;
			}
			// 先按原通道数缩放，再在 worker 转换。内存不足时保留原图，交给上传路径重试。
			if(!Stopped() && Image.m_pData && Image.m_Format != CImageInfo::FORMAT_RGBA)
				(void)ConvertToRgba(Image);
			// 缺失或损坏的条目不参与复用，后续同源请求仍有独立解码机会。
			if(Image.m_pData)
			{
				m_aSource[Index] = Index;
				size_t Bytes;
				if(m_BatchBytes && Image.DataSize(Bytes))
				{
					Oversized = Bytes > m_BatchBytes;
					Remaining -= std::min(Bytes, Remaining);
				}
			}
		}
		m_pRequests.reset();
		return Stopped() ? -1 : Count;
	}

public:
	// 提交前启用分批。独立调用者默认一次获得整张地图。
	void BatchImages(size_t MaxBytes = 8 * 1024 * 1024) { m_BatchBytes = MaxBytes; }

	// 文件预览只接受调用方选定的路径，浏览器仍按地图名搜索本地目录。
	static std::shared_ptr<CQmBrowserMapPreviewLoadJob> ForFile(IStorage *pStorage, const char *pPath, bool BackgroundOnly, int64_t MaxBytes, int MaxQuadDimension)
	{
		auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(pStorage, "", pPath, false, BackgroundOnly, MaxBytes, MaxQuadDimension, EPriority::BACKGROUND);
		pJob->m_ExactSource = true;
		pJob->BatchImages();
		return pJob;
	}

	std::unique_ptr<CMap> m_pMap;
	std::unique_ptr<CLayers> m_pLayers;
	std::vector<CImageInfo> m_vImages;
	SMapImageUsage m_Usage;
	bool m_Success = false;
	std::optional<vec2> m_Start;
	CQmBrowserMapPreviewLoadJob(IStorage *pStorage, const char *pName, const char *pCurrentPath, bool Sixup, bool BackgroundOnly = false, int64_t MaxBytes = -1, int MaxQuadDimension = 0, EPriority Priority = EPriority::NORMAL) :
		IJob(Priority), m_pStorage(pStorage), m_Sixup(Sixup), m_BackgroundOnly(BackgroundOnly), m_MaxBytes(MaxBytes), m_MaxQuadDimension(MaxQuadDimension)
	{
		m_aSource.fill(-1);
		str_copy(m_aName, pName);
		str_copy(m_aReadPath, pCurrentPath);
		Abortable(true);
	}
	~CQmBrowserMapPreviewLoadJob() override
	{
		for(auto &Image : m_vImages)
			Image.Free();
	}
};

#endif
