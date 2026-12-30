#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_FETCH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_GHOST_FETCH_H

#include <zlib.h>

#include <array>
#include <cstddef>
#include <memory>

class IStorage;

namespace rank_ghost_fetch
{
	bool ValidateOrUnpackDemo(IStorage *pStorage, const char *pStoragePath);

	// 固定缓冲区保证内存占用与回放长度无关。只接受完整的单个 gzip 流。
	template<typename TRead, typename TWrite, typename TCancelled>
	bool UnpackDemo(TRead Read, TWrite Write, TCancelled Cancelled, size_t Limit)
	{
		std::array<unsigned char, 64 * 1024> aInput;
		std::array<unsigned char, 64 * 1024> aOutput;
		z_stream Stream{};
		if(inflateInit2(&Stream, MAX_WBITS + 16) != Z_OK)
			return false;
		std::unique_ptr<z_stream, decltype(&inflateEnd)> pEnd(&Stream, inflateEnd);
		while(!Cancelled())
		{
			if(!Stream.avail_in)
			{
				Stream.avail_in = Read(aInput.data(), static_cast<unsigned>(aInput.size()));
				Stream.next_in = aInput.data();
			}
			Stream.next_out = aOutput.data();
			Stream.avail_out = static_cast<unsigned>(aOutput.size());
			const int Status = inflate(&Stream, Z_NO_FLUSH);
			const auto Bytes = static_cast<unsigned>(aOutput.size()) - Stream.avail_out;
			if((Status != Z_OK && Status != Z_STREAM_END) || Bytes > Limit || (Bytes && !Write(aOutput.data(), Bytes)))
				return false;
			Limit -= Bytes;
			if(Status == Z_STREAM_END)
				return Stream.total_out > 0 && !Stream.avail_in && Read(aInput.data(), 1) == 0;
		}
		return false;
	}
}

#endif
