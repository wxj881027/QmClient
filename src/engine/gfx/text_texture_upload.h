#ifndef ENGINE_GFX_TEXT_TEXTURE_UPLOAD_H
#define ENGINE_GFX_TEXT_TEXTURE_UPLOAD_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <utility>

// 同一张单通道图集的一组不重叠更新。描述表和像素只分配一次，
// 提交后独立于可继续修改的 CPU 图集，命令丢弃时由通用上传队列释放。
class CTextTextureUpload
{
public:
	static constexpr size_t MAX_REGIONS = 64;
	struct SRegion
	{
		int m_X, m_Y, m_Width, m_Height;

		size_t Size() const { return static_cast<size_t>(m_Width) * m_Height; }
		size_t AlignedSize() const { return (Size() + 3) & ~size_t(3); }
		bool Intersects(const SRegion &Other) const
		{
			return m_X < Other.m_X + Other.m_Width && m_X + m_Width > Other.m_X &&
			       m_Y < Other.m_Y + Other.m_Height && m_Y + m_Height > Other.m_Y;
		}
	};
	struct SView
	{
		std::span<const SRegion> m_Regions;
		const uint8_t *m_pPixels;
		size_t m_Bytes;

		template<typename F>
		bool Visit(F &&Apply) const
		{
			size_t Offset = 0;
			for(const auto &Region : m_Regions)
			{
				if(!Apply(Region, m_pPixels + Offset))
					return false;
				Offset += Region.AlignedSize();
			}
			return true;
		}
	};

private:
	struct SFree
	{
		void operator()(uint8_t *pData) const noexcept { std::free(pData); }
	};
	std::unique_ptr<uint8_t, SFree> m_pData;
	size_t m_Count = 0;
	size_t m_Bytes = 0;

public:
	static CTextTextureUpload Pack(const uint8_t *pAtlas, size_t Dimension, std::span<const SRegion> Regions)
	{
		constexpr size_t Max = std::numeric_limits<size_t>::max();
		if(!pAtlas || Dimension == 0 || Dimension > std::numeric_limits<int>::max() || Dimension > Max / Dimension ||
			Regions.empty() || Regions.size() > MAX_REGIONS)
			return {};
		size_t Total = Regions.size_bytes();
		for(const auto &Region : Regions)
		{
			if(Region.m_X < 0 || Region.m_Y < 0 || Region.m_Width <= 0 || Region.m_Height <= 0 ||
				Region.m_X > static_cast<int>(Dimension) - Region.m_Width || Region.m_Y > static_cast<int>(Dimension) - Region.m_Height ||
				Region.Size() > Max - 3 || Total > Max - Region.AlignedSize())
				return {};
			Total += Region.AlignedSize();
		}

		CTextTextureUpload Upload;
		Upload.m_pData.reset(static_cast<uint8_t *>(std::malloc(Total)));
		if(!Upload.m_pData)
			return {};
		Upload.m_Count = Regions.size();
		Upload.m_Bytes = Total - Regions.size_bytes();
		std::memcpy(Upload.m_pData.get(), Regions.data(), Regions.size_bytes());
		auto *pOut = Upload.m_pData.get() + Regions.size_bytes();
		for(const auto &Region : Regions)
		{
			const uint8_t *pIn = pAtlas + Region.m_Y * Dimension + Region.m_X;
			if(static_cast<size_t>(Region.m_Width) == Dimension)
				std::memcpy(pOut, pIn, Region.Size());
			else
				for(size_t Row = 0; Row < static_cast<size_t>(Region.m_Height); ++Row)
					std::memcpy(pOut + Row * Region.m_Width, pIn + Row * Dimension, Region.m_Width);
			// 每个复制起点按 4 字节对齐，末尾补齐部分不进入纹理。
			std::memset(pOut + Region.Size(), 0, Region.AlignedSize() - Region.Size());
			pOut += Region.AlignedSize();
		}
		return Upload;
	}

	static SView View(const uint8_t *pData, size_t Count, size_t Bytes)
	{
		return {{reinterpret_cast<const SRegion *>(pData), Count}, pData + Count * sizeof(SRegion), Bytes};
	}
	explicit operator bool() const { return m_pData != nullptr; }
	SView View() const { return View(m_pData.get(), m_Count, m_Bytes); }
	uint8_t *Data() const { return m_pData.get(); }
	void TransferToCommand()
	{
		// 入队成功后，命令中保存的同一块数据由渲染线程负责释放。
		[[maybe_unused]] uint8_t *const pData = m_pData.release();
	}
};

#endif
