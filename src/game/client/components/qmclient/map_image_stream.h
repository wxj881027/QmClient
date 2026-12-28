#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_STREAM_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_IMAGE_STREAM_H

#include <base/str.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>

#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace MapImageStream
{
	inline void ExternalPath(char *pPath, int Length, const char *pName, bool Sixup)
	{
		const bool Translated = Sixup && (!str_comp(pName, "grass_doodads") ||
			!str_comp(pName, "grass_main") ||
			!str_comp(pName, "winter_main") ||
			!str_comp(pName, "generic_shadows") ||
			!str_comp(pName, "generic_unhookable") ||
			!str_comp(pName, "easter"));
		str_format(pPath, Length, "mapres/%s%s.png", pName, Translated ? "_0.7" : "");
	}

	inline bool ResizeDimensions(const CImageInfo &Image, int Limit, int &Width, int &Height)
	{
		if(Limit <= 0 || Image.m_Width == 0 || Image.m_Height == 0 ||
			(Image.m_Width <= (size_t)Limit && Image.m_Height <= (size_t)Limit))
			return false;
		const double Scale = std::min((double)Limit / Image.m_Width, (double)Limit / Image.m_Height);
		Width = std::max(1, (int)(Image.m_Width * Scale));
		Height = std::max(1, (int)(Image.m_Height * Scale));
		return Width < (int)Image.m_Width || Height < (int)Image.m_Height;
	}

	// 压缩块和像素均按固定上限分片。原尺寸输出直接写入纹理，缩放时只保留
	// 一个像素块。块内像素之后允许存在额外数据，仍须验证整个 zlib 流。
	inline bool Inflate(CDataFileReader &Reader, int Index, const IJob *pJob, size_t PixelBytes,
		uint8_t *pOutput, const FImagePixelSink &Sink, size_t PixelSize)
	{
		const auto Cancelled = [&] { return pJob && pJob->State() == IJob::STATE_ABORTED; };
		if(Cancelled() || !Reader.CanReadCompressedData(Index) || (!pOutput && !Sink) || PixelSize < 1 || PixelSize > 4)
			return false;
		const int SizeBytes = Reader.GetDataSize(Index);
		if(SizeBytes <= 0 || PixelBytes == 0 || PixelBytes > static_cast<size_t>(SizeBytes) || PixelBytes % PixelSize != 0)
			return false;
		const auto Expected = static_cast<size_t>(SizeBytes);
		const size_t ChunkSize = 256 * 1024 / PixelSize * PixelSize;
		std::unique_ptr<uint8_t[]> pBuffer;
		if(!pOutput || Expected > PixelBytes)
		{
			pBuffer.reset(new(std::nothrow) uint8_t[std::min(ChunkSize, Expected)]);
			if(!pBuffer)
				return false;
		}

		z_stream Stream{};
		if(inflateInit(&Stream) != Z_OK)
			return false;
		const auto EndStream = [](z_stream *pStream) { inflateEnd(pStream); };
		const std::unique_ptr<z_stream, decltype(EndStream)> Guard(&Stream, EndStream);
		size_t Offset = 0;
		size_t Capacity = 0;
		bool Done = false;
		uint8_t Overflow;
		const bool Read = Reader.ReadCompressedDataChunked(Index, [&](const unsigned char *pData, size_t Size) {
			Stream.next_in = const_cast<Bytef *>(pData);
			Stream.avail_in = static_cast<uInt>(Size);
			while(Stream.avail_in && !Done)
			{
				if(Cancelled())
					return false;
				if(Stream.avail_out == 0)
				{
					if(Offset < PixelBytes)
					{
						Capacity = std::min(ChunkSize, PixelBytes - Offset);
						Stream.next_out = pOutput ? pOutput + Offset : pBuffer.get();
					}
					else if(Offset < Expected)
					{
						Capacity = std::min(ChunkSize, Expected - Offset);
						Stream.next_out = pBuffer.get();
					}
					else
					{
						// 校验尾部可能独占最后一次读取。额外输出的字节不能越过目标缓冲。
						Capacity = 1;
						Stream.next_out = &Overflow;
					}
					Stream.avail_out = static_cast<uInt>(Capacity);
				}
				const int Result = inflate(&Stream, Z_NO_FLUSH);
				if(Result != Z_OK && Result != Z_STREAM_END)
					return false;
				if(Stream.avail_out == 0)
				{
					if(Offset >= Expected || (!pOutput && Offset < PixelBytes && !Sink(pBuffer.get(), Capacity / PixelSize)))
						return false;
					Offset += Capacity;
				}
				Done = Result == Z_STREAM_END;
			}
			return !Cancelled(); }, [&] { return !Cancelled(); });
		return Read && Done && Offset == Expected;
	}

	// 已解码的外部资源与经处理器改写的旧地图块同样要能中断缩放。
	// 超宽目标沿用分带缩放，避免为了取消检查改为按目标宽度分配临时空间。
	inline uint8_t *Resize(const IJob &Job, const uint8_t *pSource, int Width, int Height, int NewWidth, int NewHeight, int PixelSize)
	{
		if(!pSource || Job.State() == IJob::STATE_ABORTED)
			return nullptr;
		if(NewWidth > 4096)
			return ResizeImage(pSource, Width, Height, NewWidth, NewHeight, PixelSize);

		try
		{
			return ResizeImageStream(Width, Height, NewWidth, NewHeight, PixelSize, [&](const FImagePixelSink &Sink) {
				const size_t Pixels = static_cast<size_t>(Width) * Height;
				for(size_t Offset = 0; Offset < Pixels;)
				{
					const size_t Count = std::min<size_t>(65536, Pixels - Offset);
					if(Job.State() == IJob::STATE_ABORTED || !Sink(pSource + Offset * PixelSize, Count))
						return false;
					Offset += Count;
				}
				return Job.State() != IJob::STATE_ABORTED;
			});
		}
		catch(const std::bad_alloc &)
		{
			return nullptr;
		}
	}

	inline void Resize(const IJob &Job, CImageInfo &Image, int Width, int Height)
	{
		auto *pResized = Resize(Job, Image.m_pData, (int)Image.m_Width, (int)Image.m_Height, Width, Height, (int)Image.PixelSize());
		if(!pResized)
			return;
		free(Image.m_pData);
		Image.m_pData = pResized;
		Image.m_Width = Width;
		Image.m_Height = Height;
	}

	// 正式地图用独立读取器，预览通过 CMap 执行预算检查和图层固定块的释放规则。
	// 只有预览允许流式读取失败后，在给定上限内回退到整块读取。
	template<typename TMap>
	bool ReadEmbedded(TMap &Map, CDataFileReader &Reader, int Index, const IJob &Job, CImageInfo &Image, int Limit, int64_t RetryLimit = 0)
	{
		const auto Cancelled = [&] { return Job.State() == IJob::STATE_ABORTED; };
		size_t PixelBytes;
		const int DataSize = Map.GetDataSize(Index);
		if(Cancelled() || Image.m_pData || DataSize <= 0 || !Image.DataSize(PixelBytes) || PixelBytes == 0 || PixelBytes > static_cast<size_t>(DataSize))
			return false;
		int Width = 0;
		int Height = 0;
		const bool Scale = ResizeDimensions(Image, Limit, Width, Height);
		const int PixelSize = static_cast<int>(Image.PixelSize());
		std::unique_ptr<uint8_t, decltype(&free)> pPixels(nullptr, free);
		if(Reader.CanReadCompressedData(Index))
		{
			if(Scale)
			{
				pPixels.reset(ResizeImageStream((int)Image.m_Width, (int)Image.m_Height, Width, Height, PixelSize, [&](const FImagePixelSink &Sink) {
					return Inflate(Reader, Index, &Job, PixelBytes, nullptr, Sink, PixelSize);
				}));
			}
			else
			{
				pPixels.reset(static_cast<uint8_t *>(malloc(PixelBytes)));
				if(pPixels && !Inflate(Reader, Index, &Job, PixelBytes, pPixels.get(), {}, PixelSize))
					pPixels.reset();
			}
			if(!pPixels && DataSize > RetryLimit)
				return false;
		}

		if(!pPixels)
		{
			if(Cancelled())
				return false;
			// v3、已加载块与带处理器的块可能改变实际长度，须在 GetData 后重新校验。
			const auto Unload = [Index](TMap *pMap) { pMap->UnloadData(Index); };
			const std::unique_ptr<TMap, decltype(Unload)> Guard(&Map, Unload);
			const auto *pSource = static_cast<const uint8_t *>(Map.GetData(Index));
			const int Size = Map.GetDataSize(Index);
			if(!pSource || Cancelled() || Size <= 0 || static_cast<size_t>(Size) < PixelBytes)
				return false;
			if(Scale)
				pPixels.reset(Resize(Job, pSource, (int)Image.m_Width, (int)Image.m_Height, Width, Height, PixelSize));
			else if(static_cast<size_t>(Size) == PixelBytes)
				pPixels.reset(static_cast<uint8_t *>(Map.TakeData(Index)));

			// 固定层继续持有数据；带尾部填充的块只移交实际像素，避免延长大块内存的生命期。
			if(!Scale && !pPixels)
			{
				pPixels.reset(static_cast<uint8_t *>(malloc(PixelBytes)));
				if(!pPixels)
					return false;
				for(size_t Offset = 0; Offset < PixelBytes;)
				{
					if(Cancelled())
						return false;
					const size_t Bytes = std::min<size_t>(256 * 1024, PixelBytes - Offset);
					std::memcpy(pPixels.get() + Offset, pSource + Offset, Bytes);
					Offset += Bytes;
				}
			}
		}
		if(!pPixels || Cancelled())
			return false;
		Image.m_pData = pPixels.release();
		if(Scale)
		{
			Image.m_Width = Width;
			Image.m_Height = Height;
		}
		return true;
	}
} // namespace MapImageStream

#endif
