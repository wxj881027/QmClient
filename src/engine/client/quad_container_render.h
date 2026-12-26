#ifndef ENGINE_CLIENT_QUAD_CONTAINER_RENDER_H
#define ENGINE_CLIENT_QUAD_CONTAINER_RENDER_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

class CGraphicsSpriteCache
{
public:
	struct SRegion
	{
		int m_X, m_Y, m_Width, m_Height;
		int m_GridX, m_GridY;
		bool operator==(const SRegion &) const = default;
	};
	struct SSelection
	{
		vec2 m_Scale;
		vec2 m_TopLeft;
		vec2 m_BottomRight;
	};

	SSelection Select(SRegion Region, bool FlipX, bool FlipY)
	{
		// 网格和矩形共同决定 UV，不保留精灵或皮肤指针。槽位冲突只触发重算。
		const unsigned Slot = Region.m_X + 5u * Region.m_Y + 7u * Region.m_GridX + 11u * Region.m_GridY;
		auto &Entry = m_aEntries[Slot % m_aEntries.size()];
		if(Entry.m_Region != Region)
		{
			const vec2 Size(Region.m_Width, Region.m_Height);
			const float Length = length(Size);
			const float HalfU = 0.5f / (Region.m_GridX * 32);
			const float HalfV = 0.5f / (Region.m_GridY * 32);
			Entry.m_Selection.m_Scale = vec2(Size.x / Length, Size.y / Length);
			Entry.m_Selection.m_TopLeft = vec2(Region.m_X / (float)Region.m_GridX + HalfU, Region.m_Y / (float)Region.m_GridY + HalfV);
			Entry.m_Selection.m_BottomRight = vec2((Region.m_X + Region.m_Width) / (float)Region.m_GridX - HalfU, (Region.m_Y + Region.m_Height) / (float)Region.m_GridY - HalfV);
			Entry.m_Region = Region;
		}
		auto Selection = Entry.m_Selection;
		if(FlipX)
			std::swap(Selection.m_TopLeft.x, Selection.m_BottomRight.x);
		if(FlipY)
			std::swap(Selection.m_TopLeft.y, Selection.m_BottomRight.y);
		return Selection;
	}

private:
	struct SEntry
	{
		SRegion m_Region{-1, -1, 0, 0, 0, 0};
		SSelection m_Selection{};
	};
	std::array<SEntry, 32> m_aEntries;
};

// 六个索引的后端有符号绘制计数及字节偏移都必须可表示；这不是一次CPU暂存的容量。
inline constexpr size_t GRAPHICS_MAX_CONTAINER_QUADS = std::min(
	static_cast<size_t>(std::numeric_limits<int>::max() / 6),
	std::numeric_limits<size_t>::max() / (6 * sizeof(unsigned int)));

inline bool GraphicsCanAppendQuads(size_t Current, int Count)
{
	return Count >= 0 && Current <= GRAPHICS_MAX_CONTAINER_QUADS &&
	       static_cast<size_t>(Count) <= GRAPHICS_MAX_CONTAINER_QUADS - Current;
}

// 先准备整批空间；回调只能填写给定的新项，不能修改容器或旧前缀。
template<typename TQuad, typename TFill>
int AppendGraphicsQuads(std::vector<TQuad> &Quads, int Count, TFill &&Fill)
{
	static_assert(std::is_nothrow_move_constructible_v<TQuad> && std::is_nothrow_destructible_v<TQuad>);
	if(!GraphicsCanAppendQuads(Quads.size(), Count))
		return -1;

	const size_t Start = Quads.size();
	Quads.resize(Start + static_cast<size_t>(Count));
	try
	{
		for(int i = 0; i < Count; ++i)
			Fill(Quads[Start + static_cast<size_t>(i)], i);
	}
	catch(...)
	{
		// 只缩短失败批次，不申请空间或触碰设备，保留原异常。
		Quads.resize(Start);
		throw;
	}
	return static_cast<int>(Start);
}

inline bool GraphicsResolveQuadRange(size_t Available, int Offset, int &Count)
{
	if(Available > GRAPHICS_MAX_CONTAINER_QUADS || Offset < 0 || Count < -1 || static_cast<size_t>(Offset) > Available)
		return false;

	const size_t Remaining = Available - static_cast<size_t>(Offset);
	if(Count == -1)
		Count = static_cast<int>(Remaining);
	return Count > 0 && static_cast<size_t>(Count) <= Remaining;
}

inline unsigned int GraphicsQuadIndicesToNotify(size_t EndQuad, size_t InitialQuadCapacity)
{
	return EndQuad > InitialQuadCapacity && EndQuad <= GRAPHICS_MAX_CONTAINER_QUADS ? static_cast<unsigned int>(EndQuad * 6) : 0;
}

// 容器范围已经过 GraphicsResolveQuadRange 检查。命令保留字节偏移，Vulkan 从索引缓冲起点绘制。
inline void *GraphicsQuadIndexOffset(size_t QuadOffset)
{
	return reinterpret_cast<void *>(QuadOffset * 6 * sizeof(unsigned int));
}

inline unsigned int GraphicsQuadFirstIndex(const void *pOffset)
{
	return static_cast<unsigned int>(reinterpret_cast<uintptr_t>(pOffset) / sizeof(unsigned int));
}

// 回调同步消费暂存区，不能修改源容器；提交失败继续传播，不重放已提交前缀。
template<typename TQuads, typename TVertex, size_t Capacity, typename TTransform, typename TSubmit>
bool StreamGraphicsQuads(const TQuads &Quads, int Offset, int Count, bool Triangles,
	TVertex (&aVertices)[Capacity], TTransform &&Transform, TSubmit &&Submit)
{
	static_assert(Capacity >= 6 && Capacity <= static_cast<size_t>(std::numeric_limits<int>::max()));
	if(!GraphicsResolveQuadRange(Quads.size(), Offset, Count))
		return false;

	const int VerticesPerQuad = Triangles ? 6 : 4;
	const int QuadsPerBatch = static_cast<int>(Capacity / VerticesPerQuad);
	for(int Done = 0; Done < Count;)
	{
		const int Batch = std::min(Count - Done, QuadsPerBatch);
		for(int i = 0; i < Batch; ++i)
		{
			const auto &Quad = Quads[static_cast<size_t>(Offset) + Done + i];
			auto *pVertices = &aVertices[i * VerticesPerQuad];
			if(Triangles)
			{
				constexpr int aOrder[] = {0, 1, 2, 0, 2, 3};
				for(int n = 0; n < 6; ++n)
					pVertices[n] = Quad.m_aVertices[aOrder[n]];
			}
			else
				std::copy_n(Quad.m_aVertices, 4, pVertices);
			Transform(pVertices, VerticesPerQuad);
		}
		Submit(Batch * VerticesPerQuad);
		Done += Batch;
	}
	return true;
}

#endif
