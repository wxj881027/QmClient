#ifndef ENGINE_CLIENT_QUAD_CONTAINER_RENDER_H
#define ENGINE_CLIENT_QUAD_CONTAINER_RENDER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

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

inline constexpr bool GraphicsQuadIndexRangeValid(size_t IndexCount, size_t FirstQuad = 0)
{
	constexpr size_t MaxQuads = static_cast<size_t>(std::numeric_limits<uint32_t>::max() / 4) + 1;
	return IndexCount % 6 == 0 && IndexCount <= std::numeric_limits<size_t>::max() / sizeof(uint32_t) &&
	       FirstQuad <= MaxQuads && IndexCount / 6 <= MaxQuads - FirstQuad;
}

// 所有后端沿用同一条对角线。追加时 FirstQuad 是原缓冲中完整四边形的数量。
[[nodiscard]] inline bool FillGraphicsQuadIndices(std::span<uint32_t> Indices, size_t FirstQuad = 0)
{
	if(!GraphicsQuadIndexRangeValid(Indices.size(), FirstQuad))
		return false;
	uint32_t Base = static_cast<uint32_t>(FirstQuad * 4);
	for(size_t i = 0; i < Indices.size(); i += 6, Base += 4)
	{
		Indices[i] = Base;
		Indices[i + 1] = Base + 1;
		Indices[i + 2] = Base + 2;
		Indices[i + 3] = Base;
		Indices[i + 4] = Base + 2;
		Indices[i + 5] = Base + 3;
	}
	return true;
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

// 每批单独取得写入地址。提交可能切换命令缓冲，后续批次不能沿用先前的指针。
template<size_t Capacity, typename TQuads, typename TPrepare, typename TTransform, typename TSubmit>
bool StreamGraphicsQuads(const TQuads &Quads, int Offset, int Count, bool Triangles,
	TPrepare &&Prepare, TTransform &&Transform, TSubmit &&Submit)
{
	static_assert(Capacity >= 6 && Capacity <= static_cast<size_t>(std::numeric_limits<int>::max()));
	if(!GraphicsResolveQuadRange(Quads.size(), Offset, Count))
		return false;

	const int VerticesPerQuad = Triangles ? 6 : 4;
	const int QuadsPerBatch = static_cast<int>(Capacity / VerticesPerQuad);
	for(int Done = 0; Done < Count;)
	{
		const int Batch = std::min(Count - Done, QuadsPerBatch);
		const int VertexCount = Batch * VerticesPerQuad;
		auto *pBatch = Prepare(VertexCount);
		if(!pBatch)
			return false;
		for(int i = 0; i < Batch; ++i)
		{
			const auto &Quad = Quads[static_cast<size_t>(Offset) + Done + i];
			auto *pVertices = pBatch + i * VerticesPerQuad;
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
		Submit(VertexCount);
		Done += Batch;
	}
	return true;
}

// 固定暂存区由回调同步消费。提交失败继续传播，不重放已提交前缀。
template<typename TQuads, typename TVertex, size_t Capacity, typename TTransform, typename TSubmit>
bool StreamGraphicsQuads(const TQuads &Quads, int Offset, int Count, bool Triangles,
	TVertex (&aVertices)[Capacity], TTransform &&Transform, TSubmit &&Submit)
{
	return StreamGraphicsQuads<Capacity>(Quads, Offset, Count, Triangles, [&](int) { return aVertices; }, Transform, Submit);
}

#endif
