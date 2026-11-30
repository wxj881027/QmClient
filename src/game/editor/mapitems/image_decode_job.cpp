#include "image_decode_job.h"

#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <zlib.h>

#include <algorithm>
#include <cstdlib>
#include <limits>

CEditorImageDecodeJob::CEditorImageDecodeJob(std::vector<unsigned char> &&vCompressed, size_t Width, size_t Height, int MaxDimension) :
	m_MaxDimension(MaxDimension), m_vCompressed(std::move(vCompressed))
{
	m_FullImage.m_Width = Width;
	m_FullImage.m_Height = Height;
	m_FullImage.m_Format = CImageInfo::FORMAT_RGBA;
	Abortable(true);
}

CEditorImageDecodeJob::CEditorImageDecodeJob(IStorage *pStorage, const char *pPath, int StorageType, int DataIndex, size_t Width, size_t Height, int MaxDimension) :
	m_MaxDimension(MaxDimension), m_pStorage(pStorage), m_Path(pPath != nullptr ? pPath : ""), m_StorageType(StorageType), m_DataIndex(DataIndex)
{
	m_FullImage.m_Width = Width;
	m_FullImage.m_Height = Height;
	m_FullImage.m_Format = CImageInfo::FORMAT_RGBA;
	Abortable(true);
}

CEditorImageDecodeJob::~CEditorImageDecodeJob()
{
	m_FullImage.Free();
	m_TextureImage.Free();
}

void CEditorImageDecodeJob::Run()
{
	if(State() == STATE_ABORTED)
		return;

	if(m_pStorage != nullptr && !ReadCompressedMapData())
	{
		m_Failed = true;
		return;
	}

	size_t DataSize = 0;
	if(!m_FullImage.DataSize(DataSize) || DataSize == 0)
	{
		m_Failed = true;
		return;
	}

	m_FullImage.m_pData = static_cast<uint8_t *>(malloc(DataSize));
	if(m_FullImage.m_pData == nullptr)
	{
		m_Failed = true;
		return;
	}

	if(!InflateCompressedData(m_FullImage.m_pData, DataSize))
	{
		m_FullImage.Free();
		m_Failed = true;
		return;
	}

	std::vector<unsigned char>().swap(m_vCompressed);
	if(State() == STATE_ABORTED)
		return;

	const int OldWidth = static_cast<int>(m_FullImage.m_Width);
	const int OldHeight = static_cast<int>(m_FullImage.m_Height);
	if(m_MaxDimension <= 0 || (OldWidth <= m_MaxDimension && OldHeight <= m_MaxDimension))
	{
		m_TextureFailed = true;
		return;
	}

	const double Scale = std::min(static_cast<double>(m_MaxDimension) / OldWidth, static_cast<double>(m_MaxDimension) / OldHeight);
	const int NewWidth = std::max(1, static_cast<int>(OldWidth * Scale));
	const int NewHeight = std::max(1, static_cast<int>(OldHeight * Scale));
	m_TextureImage.m_Width = NewWidth;
	m_TextureImage.m_Height = NewHeight;
	m_TextureImage.m_Format = CImageInfo::FORMAT_RGBA;
	m_TextureImage.m_pData = ResizeImage(m_FullImage.m_pData, OldWidth, OldHeight, NewWidth, NewHeight, 4);
	m_TextureFailed = m_TextureImage.m_pData == nullptr;
}

bool CEditorImageDecodeJob::ReadCompressedMapData()
{
	if(m_pStorage == nullptr || m_Path.empty() || m_DataIndex < 0)
		return false;

	CDataFileReader Reader;
	if(!Reader.Open(m_pStorage, m_Path.c_str(), m_StorageType))
		return false;
	const bool Read = Reader.ReadCompressedData(m_DataIndex, m_vCompressed);
	Reader.Close();
	return Read;
}

bool CEditorImageDecodeJob::InflateCompressedData(uint8_t *pOut, size_t OutSize)
{
	if(m_vCompressed.size() > std::numeric_limits<uInt>::max())
		return false;

	z_stream Stream{};
	if(inflateInit(&Stream) != Z_OK)
		return false;
	Stream.next_in = const_cast<Bytef *>(m_vCompressed.data());
	Stream.avail_in = static_cast<uInt>(m_vCompressed.size());

	size_t OutPos = 0;
	bool Success = true;
	constexpr size_t ChunkSize = 8 * 1024 * 1024;
	while(OutPos < OutSize)
	{
		if(State() == STATE_ABORTED)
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
	return Success && OutPos == OutSize;
}
