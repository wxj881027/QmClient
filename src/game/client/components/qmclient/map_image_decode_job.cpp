#include "map_image_decode_job.h"

#include <base/log.h>
#include <base/perf_timer.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <zlib.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace
{
	// 将已读取的压缩数据直接解压到输出缓冲。旧路径经 GetData(uncompress) 再
	// 整体 memcpy 一份，两次 1.5 GB 级分配与拷贝；流式 inflate 用 8 MiB 分片
	// 输出并可中途响应中止。失败时释放输出并清空指针。
	bool InflateEmbeddedImage(const std::vector<unsigned char> &vCompressed, uint8_t *&pOut, size_t OutSize, const IJob *pJob)
	{
		if(vCompressed.size() > std::numeric_limits<uInt>::max())
			return false;
		z_stream Stream{};
		if(inflateInit(&Stream) != Z_OK)
			return false;
		Stream.next_in = const_cast<Bytef *>(vCompressed.data());
		Stream.avail_in = static_cast<uInt>(vCompressed.size());
		size_t OutPos = 0;
		bool Success = true;
		constexpr size_t ChunkSize = 8 * 1024 * 1024;
		while(OutPos < OutSize)
		{
			if(pJob->State() == IJob::STATE_ABORTED)
			{
				Success = false;
				break;
			}
			const uInt Chunk = static_cast<uInt>(std::min(ChunkSize, OutSize - OutPos));
			Stream.next_out = pOut + OutPos;
			Stream.avail_out = Chunk;
			const int Result = inflate(&Stream, Z_NO_FLUSH);
			OutPos += Chunk - Stream.avail_out;
			if(Result == Z_STREAM_END)
				break;
			if(Result != Z_OK)
			{
				Success = false;
				break;
			}
		}
		inflateEnd(&Stream);
		if(!Success || OutPos != OutSize)
		{
			free(pOut);
			pOut = nullptr;
			return false;
		}
		return true;
	}
} // namespace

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
		bool Decoded = false;
		std::vector<unsigned char> vCompressed;
		if(m_pEmbeddedMap->ReadCompressedData(m_MapDataIndex, vCompressed) && State() != STATE_ABORTED)
		{
			// 无处理器的普通块：压缩字节直接解压进任务自有缓冲，不再经
			// GetData 的第二份全尺寸缓冲与整体拷贝。
			m_Image.m_pData = static_cast<uint8_t *>(malloc(PixelBytes));
			Decoded = m_Image.m_pData && InflateEmbeddedImage(vCompressed, m_Image.m_pData, PixelBytes, this);
		}
		if(!Decoded && State() != STATE_ABORTED)
		{
			// 带数据处理器的块（或直解压失败）回退 GetData 路径，保留处理器语义。
			free(m_Image.m_pData);
			m_Image.m_pData = nullptr;
			const void *pData = m_pEmbeddedMap->GetData(m_MapDataIndex);
			if(pData && State() != STATE_ABORTED)
			{
				m_Image.m_pData = static_cast<uint8_t *>(malloc(PixelBytes));
				if(m_Image.m_pData)
					std::memcpy(m_Image.m_pData, pData, PixelBytes);
			}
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
