#include "map_image_decode_job.h"

#include <base/log.h>
#include <base/perf_timer.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

CMapImageDecodeJob::CMapImageDecodeJob(IStorage *pStorage, const char *pPath, bool Trace) :
	m_pStorage(pStorage), m_Trace(Trace), m_Path(pPath)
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
		size_t PixelBytes;
		const int DataSize = m_pEmbeddedMap->GetDataSize(m_MapDataIndex);
		if(DataSize <= 0 || !m_Image.DataSize(PixelBytes) || PixelBytes == 0 || PixelBytes > static_cast<size_t>(DataSize))
			return;
		const void *pData = m_pEmbeddedMap->GetData(m_MapDataIndex);
		if(pData && State() != STATE_ABORTED)
		{
			m_Image.m_pData = static_cast<uint8_t *>(malloc(PixelBytes));
			if(m_Image.m_pData)
				std::memcpy(m_Image.m_pData, pData, PixelBytes);
		}
		m_pEmbeddedMap->UnloadData(m_MapDataIndex);
		m_ReadMs = Timer.ElapsedMs();
		Timer.Reset();
	}
	else if(m_pStorage)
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
		if(!CImageLoader::LoadPng(Reader, m_Path.c_str(), m_Image, m_PngliteIncompatible) ||
			(m_Image.m_Format != CImageInfo::FORMAT_RGB && m_Image.m_Format != CImageInfo::FORMAT_RGBA))
		{
			m_Image.Free();
			m_PngliteIncompatible = 0;
			if(!CImageLoader::LoadWebP(pData, Size, m_Path.c_str(), m_Image))
				log_error("mapimages", "Failed to decode map texture '%s'.", m_Path.c_str());
		}
		if(m_Image.m_pData && m_Image.m_Format != CImageInfo::FORMAT_RGBA)
		{
			ConvertToRgba(m_Image);
			if(m_Image.m_Format != CImageInfo::FORMAT_RGBA)
				m_Image.Free();
		}
	}
	if(m_Image.m_pData && m_MaxDimension > 0)
	{
		const int OldWidth = (int)m_Image.m_Width;
		const int OldHeight = (int)m_Image.m_Height;
		if(OldWidth > m_MaxDimension || OldHeight > m_MaxDimension)
		{
			const double Scale = std::min((double)m_MaxDimension / OldWidth, (double)m_MaxDimension / OldHeight);
			const int NewWidth = std::max(1, (int)(OldWidth * Scale));
			const int NewHeight = std::max(1, (int)(OldHeight * Scale));
			if(NewWidth < OldWidth || NewHeight < OldHeight)
				ResizeImage(m_Image, NewWidth, NewHeight);
		}
	}
	m_DecodeMs = Timer.ElapsedMs();
}
