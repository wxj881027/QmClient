#include "map_image_decode_job.h"

#include "map_image_stream.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/perf_timer.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <cstdlib>
#include <memory>
#include <new>
#include <utility>

CMapImageDecodeJob::CMapImageDecodeJob(IStorage *pStorage, const char *pPath, bool Trace, EPriority Priority) :
	IJob(Priority), m_pStorage(pStorage), m_Trace(Trace), m_Path(pPath)
{
	Abortable(true);
}

CMapImageDecodeJob::~CMapImageDecodeJob()
{
	m_Image.Free();
}

void CMapImageDecodeJob::Run()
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
		if(Item.m_pJob && !Item.m_pJob->Finished())
			Item.m_pJob->Abort();
	}
}

bool CMapImagePrefetch::Prepare(int DataSize)
{
	if(Empty())
		return true;
	constexpr int MaxParallelBytes = 8 * 1024 * 1024;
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

CMapImagePrefetch::SItem CMapImagePrefetch::PopReady()
{
	if(Empty() || !m_aItems[m_First].m_pJob->Finished())
		return {};
	SItem Item = std::move(m_aItems[m_First]);
	--m_Count;
	m_First = Empty() ? 0 : 1 - m_First;
	return Item;
}
