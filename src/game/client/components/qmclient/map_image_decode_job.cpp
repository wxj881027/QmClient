#include "map_image_decode_job.h"

#include "map_image_requests.h"
#include "map_image_stream.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/perf_timer.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/shared/qm_loading_frame_budget.h>
#include <engine/storage.h>

#include <game/layers.h>
#include <game/map/map_render_items.h>

#include <algorithm>
#include <bitset>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <utility>

bool SMapImageUsage::Collect(const CLayers &Layers, bool BackgroundOnly, const IJob *pPrefetch, EMode Mode)
{
	*this = {};
	IMap *pMap = Layers.Map();
	if(!pMap)
		return false;
	const auto Cancelled = [&] { return pPrefetch && pPrefetch->State() == IJob::STATE_ABORTED; };
	pMap->GetType(MAPITEMTYPE_IMAGE, &m_Start, &m_Count);
	m_Count = std::clamp<int>(m_Count, 0, MAX_MAPIMAGES);

	int LayersStart, LayersCount;
	pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersCount);
	std::bitset<MAX_MAPIMAGES> Visible;
	bool BeforeGame = true;
	for(int GroupIndex = 0; GroupIndex < Layers.NumGroups(); ++GroupIndex)
	{
		const auto *pGroup = Layers.GetGroup(GroupIndex);
		if(!pGroup)
			continue;
		for(int Offset = 0; Offset < pGroup->m_NumLayers; ++Offset)
		{
			if(Cancelled())
				return false;
			const int Index = pGroup->m_StartLayer + Offset;
			const auto *pLayer = Layers.GetLayer(Index);
			if(!pLayer)
				continue;
			int Image = -1;
			unsigned char Usage = 0;
			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				const auto *pTilemap = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
				if(pTilemap->m_Flags & TILESLAYERFLAG_GAME)
				{
					// 背景缩略图从不绘制游戏及后续图层，后续图集也不影响缩略图的缩放。
					if(BackgroundOnly && Mode == EMode::PREVIEW)
						return !Cancelled();
					BeforeGame = false;
				}
				Image = pTilemap->m_Image;
				Usage = TILE;
				if(pPrefetch && (!BackgroundOnly || BeforeGame) && pTilemap->m_Flags == 0)
					pMap->GetData(pTilemap->m_Data);
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				const auto *pQuads = MapRenderItems::QuadLayer(*pMap, LayersStart + Index);
				if(!pQuads)
				{
					if(Mode == EMode::PREVIEW)
						return false;
					log_error("mapimages", "Ignoring truncated quad layer %d.", Index);
					m_ShowWarning = true;
					continue;
				}
				Image = pQuads->m_Image;
				Usage = QUAD;
				if(pPrefetch && (!BackgroundOnly || BeforeGame))
					MapRenderItems::QuadData(*pMap, *pQuads);
			}
			if(Image >= 0 && Image < m_Count)
			{
				// 即使背景只绘制 game 层之前的内容，也保留与前景共用的图集尺寸和数组标志。
				m_aFlags[Image] |= Usage;
				if(!BackgroundOnly || BeforeGame)
					Visible[Image] = true;
			}
		}
	}
	for(int i = 0; i < m_Count; ++i)
	{
		if(Cancelled())
			return false;
		if(!Visible[i])
			m_aFlags[i] = 0;
		// 预览只在分批解码时读取外部路径，不需要内嵌图片名。
		else if(pPrefetch && Mode == EMode::MAP)
		{
			if(const auto Image = MapRenderItems::ReadImage(*pMap, m_Start + i))
				pMap->GetDataString(Image->m_ImageName);
		}
	}
	return !Cancelled();
}

// 仅回放在首 tick 前必须拿到完整贴图。其他场景逐帧查询，不为普通解码申请等待对象。
struct CMapImageDecodeJob::SDemoWait
{
	std::mutex m_Mutex;
	std::condition_variable m_Condition;
	bool m_Returning = false;
};

CMapImageDecodeJob::CMapImageDecodeJob(IStorage *pStorage, const char *pPath, bool Trace, EPriority Priority, bool Demo) :
	IJob(Priority),
	m_pStorage(pStorage),
	m_Trace(Trace),
	m_Path(pPath),
	m_pDemoWait(Demo ? std::make_unique<SDemoWait>() : nullptr)
{
	Abortable(true);
}

CMapImageDecodeJob::~CMapImageDecodeJob()
{
	m_Image.Free();
}

void CMapImageDecodeJob::DecodeInline()
{
	Run();
	m_InlineComplete = true;
}

void CMapImageDecodeJob::WaitForDemoSlice(std::chrono::steady_clock::time_point Deadline) const
{
	if(!m_pDemoWait || Ready() || State() == STATE_ABORTED)
		return;
	const auto Now = std::chrono::steady_clock::now();
	if(Deadline <= Now)
		return;
	// 即使调用者未设期限，单次等待也不能越过标准 60 Hz 加载帧的资源预算。
	Deadline = std::min(Deadline, Now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(QmLoadingFrameBudget(60).m_Resources));
	std::unique_lock Lock(m_pDemoWait->m_Mutex);
	m_pDemoWait->m_Condition.wait_until(Lock, Deadline, [&] { return m_pDemoWait->m_Returning || Ready(); });
}

void CMapImageDecodeJob::Run()
{
	Decode();
	if(m_pDemoWait)
	{
		const std::lock_guard Lock(m_pDemoWait->m_Mutex);
		m_pDemoWait->m_Returning = true;
		m_pDemoWait->m_Condition.notify_one();
	}
}

void CMapImageDecodeJob::Decode()
{
	if(State() == STATE_ABORTED)
		return;
	CPerfTimer Timer(m_Trace);
	if(m_pEmbeddedMap)
	{
		if(!m_pEmbeddedMap->IsOpen() && !m_pEmbeddedMap->Open(m_pStorage, m_MapPath.c_str(), IStorage::TYPE_ALL_OR_ABSOLUTE))
			return;
		if(State() == STATE_ABORTED)
			return;
		MapImageStream::ReadEmbedded(*m_pEmbeddedMap, *m_pEmbeddedMap, m_MapDataIndex, *this, m_Image, m_MaxDimension);
		if(State() == STATE_ABORTED)
			m_Image.Free();
		// 内嵌图读取与缩放已交错进行，沿用上层的 read_includes_decode 计时口径。
		m_ReadMs = Timer.ElapsedMs();
		return;
	}
	if(m_pStorage)
	{
		void *pData = nullptr;
		unsigned Size = 0;
		const bool Read = m_pStorage->ReadFile(m_Path.c_str(), IStorage::TYPE_ALL, &pData, &Size);
		std::unique_ptr<void, decltype(&free)> pFile(pData, free);
		m_ReadMs = Timer.ElapsedMs();
		if(!Read || State() == STATE_ABORTED)
		{
			if(!Read)
				log_error("mapimages", "Failed to read map texture '%s'.", m_Path.c_str());
			return;
		}
		Timer.Reset();
		CByteBufferReader Reader(static_cast<const uint8_t *>(pData), Size);
		// 文件贴图沿用 LoadTexture 的 RGB/RGBA PNG 与 WebP 回退语义。
		const bool Png = CImageLoader::LoadPng(Reader, m_Path.c_str(), m_Image, m_PngliteIncompatible);
		m_NativeRgbaPng = Png && m_Image.m_Format == CImageInfo::FORMAT_RGBA;
		if(!Png || (m_Image.m_Format != CImageInfo::FORMAT_RGB && m_Image.m_Format != CImageInfo::FORMAT_RGBA))
		{
			m_Image.Free();
			if(State() == STATE_ABORTED)
				return;
			m_PngliteIncompatible = 0;
			if(!CImageLoader::LoadWebP(pData, Size, m_Path.c_str(), m_Image))
				log_error("mapimages", "Failed to decode map texture '%s'.", m_Path.c_str());
		}
		if(State() == STATE_ABORTED)
		{
			m_Image.Free();
			return;
		}
		if(m_Image.m_pData && m_Image.m_Format != CImageInfo::FORMAT_RGBA)
		{
			ConvertToRgba(m_Image);
			if(m_Image.m_Format != CImageInfo::FORMAT_RGBA)
				m_Image.Free();
		}
	}
	int Width = 0;
	int Height = 0;
	if(State() == STATE_ABORTED)
		m_Image.Free();
	else if(m_Image.m_pData && MapImageStream::ResizeDimensions(m_Image, m_MaxDimension, Width, Height))
	{
		MapImageStream::Resize(*this, m_Image, Width, Height);
		if(State() == STATE_ABORTED)
			m_Image.Free();
	}
	m_DecodeMs = Timer.ElapsedMs();
}

CMapImagePrefetch::~CMapImagePrefetch()
{
	for(auto &Item : m_aItems)
	{
		if(Item.m_pJob && !Item.m_pJob->Ready())
			Item.m_pJob->Abort();
	}
}

bool CMapImagePrefetch::Prepare(int DataSize)
{
	if(Empty())
		return true;
	constexpr int MaxParallelBytes = static_cast<int>(MAX_BATCH_BYTES);
	const int Previous = m_aItems[m_First].m_DataSize;
	if(Full() || DataSize <= 0 || DataSize > MaxParallelBytes || Previous <= 0 || Previous > MaxParallelBytes)
		return false;
	// 缺少第二个读取器时，保留顺序读取的退路。
	try
	{
		NextReader();
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

std::shared_ptr<CDataFileReader> CMapImagePrefetch::NextReader()
{
	dbg_assert(!Full(), "Map image prefetch queue is full");
	auto &pReader = m_apReaders[Next()];
	if(!pReader)
		pReader = std::make_shared<CDataFileReader>();
	return pReader;
}

void CMapImagePrefetch::Push(SItem Item)
{
	dbg_assert(!Full() && Item.m_pJob, "Invalid map image prefetch submission");
	m_aItems[Next()] = std::move(Item);
	++m_Count;
}

bool CMapImagePrefetch::Pending(int Index) const
{
	for(const auto &Item : m_aItems)
		if(Item.m_pJob && Item.m_Index == Index)
			return true;
	return false;
}

void CMapImagePrefetch::WaitForDemoSlice(std::chrono::steady_clock::time_point Deadline) const
{
	if(!Empty())
		m_aItems[m_First].m_pJob->WaitForDemoSlice(Deadline);
}

CMapImagePrefetch::SItem CMapImagePrefetch::PopReady(bool DeadlineExpired)
{
	if(Empty() || DeadlineExpired)
		return {};
	const auto &Job = *m_aItems[m_First].m_pJob;
	if(!Job.Ready())
		return {};
	// 小图可以在同一帧内连续提交；超过预算的单图必须能独立前进。按实际输出尺寸计费。
	size_t Bytes = 0;
	if(Job.CanPublish() && Job.m_Image.m_pData && !Job.m_Image.DataSize(Bytes))
		Bytes = MAX_BATCH_BYTES;
	if(m_SubmittedBytes && Bytes > MAX_BATCH_BYTES - m_SubmittedBytes)
		return {};
	m_SubmittedBytes += std::min(Bytes, MAX_BATCH_BYTES);
	SItem Item = std::move(m_aItems[m_First]);
	--m_Count;
	m_First = Empty() ? 0 : 1 - m_First;
	return Item;
}
