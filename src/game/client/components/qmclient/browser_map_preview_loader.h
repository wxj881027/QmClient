#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_LOADER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_MAP_PREVIEW_LOADER_H

#include <base/mem.h>
#include <base/system.h>

#include <engine/client/map_download_resolver.h>
#include <engine/gfx/image_loader.h>
#include <engine/shared/jobs.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/layers.h>
#include <game/map/map_preview_camera.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// 地图下载失败时（例如 HTTP 404 页面被写进 maps/）文件仍然存在，但
// CMap::Load 一定失败。预览调度先用文件头快速排除这些伪地图，避免每轮
// 可见预算都被坏条目吃掉，也避免把坏文件写进缓存身份。
inline bool QmPreviewMapFileHasDataHeader(IStorage *pStorage, const char *pPath, int64_t MaxBytes = -1)
{
	if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0')
		return false;
	IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL_OR_ABSOLUTE);
	if(File == nullptr)
		return false;
	const int64_t Length = io_length(File);
	char aMagic[4] = {};
	const int Read = io_read(File, aMagic, sizeof(aMagic));
	io_close(File);
	// CDataFileReader 同时接受小端和大端字节序的 magic。
	return (MaxBytes < 0 || (Length > 0 && Length <= MaxBytes)) &&
	       Read == (int)sizeof(aMagic) &&
	       (mem_comp(aMagic, "DATA", sizeof(aMagic)) == 0 || mem_comp(aMagic, "ATAD", sizeof(aMagic)) == 0);
}

// downloadedmaps 前缀枚举回调：挑出 <名>_<sha256|crc>.map 中修改时间最新的有效地图。
struct SMapDownloadProbeContext
{
	const char *m_pPrefix;
	char m_aBest[IO_MAX_PATH_LENGTH];
	time_t m_BestTime;
	IStorage *m_pStorage = nullptr;
	int64_t m_MaxBytes = -1;
};

inline int ProbeDownloadedMap(const CFsFileInfo *pInfo, int IsDir, int DirType, void *pUser)
{
	SMapDownloadProbeContext *pProbe = static_cast<SMapDownloadProbeContext *>(pUser);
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
inline bool ResolveLocalPreviewMapPath(IStorage *pStorage, const char *pCurrentMapPath, const char *pMapName, char *pOut, size_t OutSize, int64_t MaxBytes = -1)
{
	if(pStorage == nullptr || pMapName == nullptr || pOut == nullptr || OutSize == 0)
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
	str_format(aLeaf, sizeof(aLeaf), "%s.map", pMapName);
	if(pStorage->FindFile(aLeaf, "maps", IStorage::TYPE_ALL, pOut, OutSize) && QmPreviewMapFileHasDataHeader(pStorage, pOut, MaxBytes))
		return true;

	SMapDownloadProbeContext Probe;
	Probe.m_pStorage = pStorage;
	Probe.m_MaxBytes = MaxBytes;
	Probe.m_pPrefix = pMapName;
	Probe.m_aBest[0] = '\0';
	Probe.m_BestTime = 0;
	pStorage->ListDirectoryInfo(IStorage::TYPE_ALL, "downloadedmaps", ProbeDownloadedMap, &Probe);
	if(Probe.m_aBest[0] != '\0')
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
	const size_t RowBytes = static_cast<size_t>(SrcWidth) * 4;
	const int64_t OutBytes64 = static_cast<int64_t>(DstWidth) * DstHeight * 4;
	if(RowBytes > std::numeric_limits<uInt>::max() || OutBytes64 <= 0 ||
		static_cast<uint64_t>(OutBytes64) > std::numeric_limits<size_t>::max())
		return false;
	const size_t OutBytes = static_cast<size_t>(OutBytes64);
	std::unique_ptr<uint8_t, decltype(&free)> pRow(static_cast<uint8_t *>(malloc(RowBytes)), free);
	std::unique_ptr<uint8_t, decltype(&free)> pOut(static_cast<uint8_t *>(malloc(OutBytes)), free);
	if(!pRow || !pOut)
		return false;

	z_stream Stream{};
	if(inflateInit(&Stream) != Z_OK)
		return false;
	Stream.next_out = pRow.get();
	Stream.avail_out = static_cast<uInt>(RowBytes);
	int SrcY = 0;
	int LastDstY = -1;
	bool Done = false;
	bool Failed = false;
	const bool Read = Reader.ReadCompressedDataChunked(DataIndex, [&](const unsigned char *pData, size_t Size) {
		if(Done || Failed)
			return !Failed;
		if(Size > std::numeric_limits<uInt>::max())
		{
			Failed = true;
			return false;
		}
		Stream.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(pData));
		Stream.avail_in = static_cast<uInt>(Size);
		while(Stream.avail_in > 0 && !Done)
		{
			if(pJob != nullptr && pJob->State() == IJob::STATE_ABORTED)
			{
				Failed = true;
				return false;
			}
			const uInt BeforeIn = Stream.avail_in;
			const uInt BeforeOut = Stream.avail_out;
			const int Result = inflate(&Stream, Z_NO_FLUSH);
			if(Result != Z_OK && Result != Z_STREAM_END && Result != Z_BUF_ERROR)
			{
				Failed = true;
				return false;
			}
			if(Result == Z_BUF_ERROR && Stream.avail_in == BeforeIn && Stream.avail_out == BeforeOut)
			{
				Failed = true;
				return false;
			}
			if(Stream.avail_out == 0)
			{
				const int DstY = static_cast<int>(static_cast<int64_t>(SrcY) * DstHeight / SrcHeight);
				if(DstY != LastDstY)
				{
					uint8_t *pDst = pOut.get() + static_cast<size_t>(DstY) * DstWidth * 4;
					for(int DstX = 0; DstX < DstWidth; ++DstX)
					{
						const int SrcX = static_cast<int>((static_cast<int64_t>(DstX) * SrcWidth + SrcWidth / 2) / DstWidth);
						const uint8_t *pSrc = pRow.get() + static_cast<size_t>(std::min(SrcX, SrcWidth - 1)) * 4;
						mem_copy(pDst + static_cast<size_t>(DstX) * 4, pSrc, 4);
					}
					LastDstY = DstY;
				}
				++SrcY;
				if(SrcY >= SrcHeight)
				{
					Done = true;
					break;
				}
				Stream.next_out = pRow.get();
				Stream.avail_out = static_cast<uInt>(RowBytes);
			}
			if(Result == Z_STREAM_END)
			{
				if(SrcY < SrcHeight)
					Failed = true;
				else
					Done = true;
				break;
			}
			if(Result == Z_BUF_ERROR && Stream.avail_in == 0)
				break;
		}
		return !Failed;
	});
	inflateEnd(&Stream);
	if(!Read || Failed || !Done || SrcY < SrcHeight)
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
	char m_aCurrentPath[IO_MAX_PATH_LENGTH];
	bool m_Sixup;
	// 实体背景缩略图只需要游戏层之前的背景图层；跳过 game/front 后
	// 不再解码它们的图片，减少 worker 和显存开销。
	bool m_BackgroundOnly;
	int64_t m_MaxBytes;

	bool Cancelled() const { return m_Cancelled.load() || State() == STATE_ABORTED; }

public:
	void Run() override
	{
		char aPath[IO_MAX_PATH_LENGTH];
		if(Cancelled() || !ResolveLocalPreviewMapPath(m_pStorage, m_aCurrentPath, m_aName, aPath, sizeof(aPath), m_MaxBytes) || Cancelled())
			return;
		m_pMap = std::make_unique<CMap>(m_pStorage);
		if(!m_pMap->Load(aPath, IStorage::TYPE_ALL_OR_ABSOLUTE) || Cancelled())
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
			if(m_Start || !pLayer)
				continue;
			const int DataIndex = pLayer == m_pLayers->GameLayer() ? pLayer->m_Data : pLayer->m_Front;
			const auto *pTiles = static_cast<const CTile *>(m_pMap->GetData(DataIndex));
			const int Size = m_pMap->GetDataSize(DataIndex);
			if(pTiles && Size > 0)
				m_Start = QmBrowserMapPreviewFindStart({pTiles, static_cast<size_t>(Size) / sizeof(CTile)}, pLayer->m_Width, pLayer->m_Height);
		}
		int Start, Count;
		m_pMap->GetType(MAPITEMTYPE_IMAGE, &Start, &Count);
		Count = std::clamp<int>(Count, 0, MAX_MAPIMAGES);
		m_vImages.resize(Count);
		m_vUsage.resize(Count);
		int LayersStart, LayersCount;
		m_pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersCount);
		bool PassedGameLayer = false;
		for(int Group = 0; Group < m_pLayers->NumGroups(); ++Group)
		{
			const auto *pGroup = m_pLayers->GetGroup(Group);
			for(int Layer = 0; Layer < pGroup->m_NumLayers; ++Layer)
			{
				if(Cancelled())
					return;
				const auto *pLayer = m_pLayers->GetLayer(pGroup->m_StartLayer + Layer);
				if(m_BackgroundOnly && pLayer->m_Type == LAYERTYPE_TILES &&
					(reinterpret_cast<const CMapItemLayerTilemap *>(pLayer)->m_Flags & TILESLAYERFLAG_GAME))
				{
					PassedGameLayer = true;
					break;
				}
				int Image = -1, Usage = 0;
				if(pLayer->m_Type == LAYERTYPE_TILES)
				{
					Image = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer)->m_Image;
					Usage = 1;
				}
				else if(pLayer->m_Type == LAYERTYPE_QUADS)
				{
					const auto *pQuads = MapRenderItems::QuadLayer(*m_pMap, LayersStart + pGroup->m_StartLayer + Layer);
					if(pQuads == nullptr)
						return;
					Image = pQuads->m_Image;
					Usage = 2;
					// 四边形压缩数据也在 worker 预解压，GPU 初始化只读取准备好的数据。
					m_pMap->GetDataSwapped(pQuads->m_Data);
				}
				if(Image >= 0 && Image < Count)
					m_vUsage[Image] |= Usage;
			}
			if(PassedGameLayer)
				break;
		}
		for(int Index = 0; Index < Count && !Cancelled(); ++Index)
		{
			if(m_vUsage[Index] == 0)
				continue;
			const auto ImageItem = MapRenderItems::ReadImage(*m_pMap, Start + Index);
			if(!ImageItem)
				return;
			if(ImageItem->m_Version > 1 && ImageItem->m_MustBe1 != 1)
				continue;
			const char *pName = m_pMap->GetDataString(ImageItem->m_ImageName);
			if(ImageItem->m_External)
			{
				if(pName == nullptr || pName[0] == '\0')
					continue;
				const bool Translate = m_Sixup && (!str_comp(pName, "grass_doodads") || !str_comp(pName, "grass_main") || !str_comp(pName, "winter_main") || !str_comp(pName, "generic_shadows") || !str_comp(pName, "generic_unhookable") || !str_comp(pName, "easter"));
				str_format(aPath, sizeof(aPath), "mapres/%s%s.png", pName, Translate ? "_0.7" : "");
				void *pData = nullptr;
				unsigned Size = 0;
				const bool Read = m_pStorage->ReadFile(aPath, IStorage::TYPE_ALL, &pData, &Size);
				const std::unique_ptr<void, decltype(&free)> pFile(pData, free);
				if(Cancelled())
					return;
				if(Read)
					CImageLoader::LoadPng(pFile.get(), Size, aPath, m_vImages[Index]);
			}
			else if(ImageItem->m_Width > 0 && ImageItem->m_Height > 0)
			{
				CImageInfo &Image = m_vImages[Index];
				Image.m_Width = ImageItem->m_Width;
				Image.m_Height = ImageItem->m_Height;
				Image.m_Format = CImageInfo::FORMAT_RGBA;
				const int DataSize = m_pMap->GetDataSize(ImageItem->m_ImageData);
				const int64_t ExpectedSize = static_cast<int64_t>(ImageItem->m_Width) * ImageItem->m_Height * 4;
				int DstWidth = 0;
				int DstHeight = 0;
				bool Loaded = false;
				if((m_vUsage[Index] & 2) != 0 && (m_vUsage[Index] & 1) == 0 &&
					DataSize == ExpectedSize &&
					QmPreviewImageDownsampleSize(ImageItem->m_Width, ImageItem->m_Height, DstWidth, DstHeight))
				{
					Loaded = QmPreviewLoadEmbeddedImageDownsampled(
						*m_pMap->GetReader(), ImageItem->m_ImageData,
						ImageItem->m_Width, ImageItem->m_Height, DstWidth, DstHeight, Image, this);
					if(Cancelled())
						return;
				}
				// 超大内嵌图流式解码失败时不回退 GetData，避免一次分配数 GB 缓冲。
				if(!Loaded && !Cancelled() && DataSize == ExpectedSize &&
					ExpectedSize <= QM_PREVIEW_EMBEDDED_IMAGE_STREAM_LIMIT)
				{
					const void *pData = m_pMap->GetData(ImageItem->m_ImageData);
					if(Cancelled())
						return;
					size_t Size;
					if(pData && Image.DataSize(Size) && DataSize >= 0 && Size <= static_cast<size_t>(DataSize))
					{
						Image.m_pData = static_cast<uint8_t *>(malloc(Size));
						if(Image.m_pData)
							mem_copy(Image.m_pData, pData, Size);
					}
					m_pMap->UnloadData(ImageItem->m_ImageData);
				}
			}
		}
		m_Success = !Cancelled();
	}

public:
	std::atomic<bool> m_Cancelled{false};
	std::unique_ptr<CMap> m_pMap;
	std::unique_ptr<CLayers> m_pLayers;
	std::vector<CImageInfo> m_vImages;
	std::vector<int> m_vUsage;
	bool m_Success = false;
	std::optional<vec2> m_Start;
	CQmBrowserMapPreviewLoadJob(IStorage *pStorage, const char *pName, const char *pCurrentPath, bool Sixup, bool BackgroundOnly = false, int64_t MaxBytes = -1) :
		m_pStorage(pStorage), m_Sixup(Sixup), m_BackgroundOnly(BackgroundOnly), m_MaxBytes(MaxBytes)
	{
		str_copy(m_aName, pName);
		str_copy(m_aCurrentPath, pCurrentPath);
		Abortable(true);
	}
	~CQmBrowserMapPreviewLoadJob() override
	{
		for(auto &Image : m_vImages)
			Image.Free();
	}
};

#endif
