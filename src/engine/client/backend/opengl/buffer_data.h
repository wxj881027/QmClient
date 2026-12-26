#ifndef ENGINE_CLIENT_BACKEND_OPENGL_BUFFER_DATA_H
#define ENGINE_CLIENT_BACKEND_OPENGL_BUFFER_DATA_H

#include <engine/graphics.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace opengl_tile_draw
{
	constexpr size_t BATCH_SIZE = 64;

	// 沿用图层顺序。索引绘制用字节偏移，兼容路径用首个顶点编号。
	template<bool Indexed, typename TSubmit>
	void SubmitBatches(std::span<const STileLayerDrawRange> Ranges, TSubmit Submit)
	{
		std::array<std::conditional_t<Indexed, const void *, int>, BATCH_SIZE> aFirst;
		std::array<int, BATCH_SIZE> aCount;
		while(!Ranges.empty())
		{
			const size_t Size = std::min(Ranges.size(), BATCH_SIZE);
			for(size_t i = 0; i < Size; ++i)
			{
				if constexpr(Indexed)
				{
					aFirst[i] = reinterpret_cast<const void *>(Ranges[i].IndexBufferByteOffset());
					aCount[i] = static_cast<int>(Ranges[i].IndexCount());
				}
				else
				{
					aFirst[i] = static_cast<int>(Ranges[i].m_FirstQuad * 4u);
					aCount[i] = static_cast<int>(Ranges[i].m_QuadCount * 4u);
				}
			}
			Submit(aFirst.data(), aCount.data(), static_cast<int>(Size));
			Ranges = Ranges.subspan(Size);
		}
	}
}

// 仅在连续的普通绘制命令之间复用状态。上传、离屏切换和其他命令可能直接调用驱动。
class COpenGLDrawBindings
{
	struct STexture
	{
		uint32_t m_Target;
		uint32_t m_Texture;
		uint32_t m_Sampler;
		bool operator==(const STexture &) const = default;
	};

	bool m_Tracking = false;
	std::optional<uint32_t> m_VertexArray;
	std::array<std::optional<STexture>, 2> m_aTextures;
	std::optional<std::array<int, 4>> m_Clip;

	template<typename T>
	bool Change(std::optional<T> &Current, T Next)
	{
		if(!m_Tracking)
			return true;
		if(Current && *Current == Next)
			return false;
		Current = Next;
		return true;
	}

public:
	void BeginCommand(bool Track)
	{
		if(!Track && m_Tracking)
		{
			m_VertexArray.reset();
			for(auto &Texture : m_aTextures)
				Texture.reset();
			m_Clip.reset();
		}
		m_Tracking = Track;
	}

	bool ChangeVertexArray(uint32_t Id) { return Change(m_VertexArray, Id); }
	bool ChangeTexture(size_t Unit, uint32_t Target, uint32_t Texture, uint32_t Sampler)
	{
		return Unit >= m_aTextures.size() || Change(m_aTextures[Unit], STexture{Target, Texture, Sampler});
	}
	bool ChangeClip(int X, int Y, int W, int H)
	{
		return Change(m_Clip, std::array<int, 4>{X, Y, W, H});
	}
	void DisableClip() { m_Clip.reset(); }
};

// 兼容后端保留的 CPU 数据副本；候选分配失败时保留现有内容。
class COpenGLBufferData
{
	struct CFree
	{
		void operator()(uint8_t *pData) const noexcept { std::free(pData); }
	};
	std::unique_ptr<uint8_t, CFree> m_pData;
	size_t m_Size = 0;

public:
	COpenGLBufferData() = default;
	COpenGLBufferData(const COpenGLBufferData &) = delete;
	COpenGLBufferData &operator=(const COpenGLBufferData &) = delete;
	COpenGLBufferData(COpenGLBufferData &&Other) noexcept :
		m_pData(std::move(Other.m_pData)), m_Size(std::exchange(Other.m_Size, 0)) {}
	COpenGLBufferData &operator=(COpenGLBufferData &&Other) noexcept
	{
		if(this != &Other)
		{
			m_pData = std::move(Other.m_pData);
			m_Size = std::exchange(Other.m_Size, 0);
		}
		return *this;
	}

	// 自定义分配边界返回 nullptr 或可由 free 释放的内存。
	template<typename TAllocate>
	bool Assign(size_t Size, const void *pSource, TAllocate &&Allocate) noexcept
	{
		if(Size > static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max()))
			return false;
		try
		{
			std::unique_ptr<uint8_t, CFree> pData(Size ? static_cast<uint8_t *>(Allocate(Size)) : nullptr);
			if(Size && !pData)
				return false;
			if(Size && pSource)
				std::memcpy(pData.get(), pSource, Size);
			m_pData = std::move(pData);
			m_Size = Size;
			return true;
		}
		catch(...)
		{
			return false;
		}
	}

	bool Assign(size_t Size, const void *pSource) noexcept
	{
		return Assign(Size, pSource, std::malloc);
	}
	void Reset() noexcept
	{
		m_pData.reset();
		m_Size = 0;
	}

	uint8_t *Data() { return m_pData.get(); }
	const uint8_t *Data() const { return m_pData.get(); }
	size_t Size() const { return m_Size; }
	bool Contains(size_t Offset, size_t Size) const
	{
		return Offset <= m_Size && Size <= m_Size - Offset && (Size == 0 || m_pData != nullptr);
	}
	bool Write(size_t Offset, size_t Size, const void *pSource) noexcept
	{
		if(!Contains(Offset, Size) || (Size != 0 && pSource == nullptr))
			return false;
		if(Size)
			std::memmove(m_pData.get() + Offset, pSource, Size);
		return true;
	}
	bool CopyFrom(const COpenGLBufferData &Source, size_t ReadOffset, size_t WriteOffset, size_t Size) noexcept
	{
		if(!Source.Contains(ReadOffset, Size) || !Contains(WriteOffset, Size))
			return false;
		if(Size)
			std::memmove(m_pData.get() + WriteOffset, Source.Data() + ReadOffset, Size);
		return true;
	}
};

#endif
