#ifndef ENGINE_CLIENT_BACKEND_MATERIAL_INDICES_H
#define ENGINE_CLIENT_BACKEND_MATERIAL_INDICES_H

#include <engine/client/material_surface_pattern.h>
#include <engine/graphics.h>

#include <cstdint>

// 所有尺寸的规则网格共用一个只读索引缓冲。顶点编号即颜色序号，按行连续。
// 每格仍先画左上、右上、右下，再画左上、右下、左下，透明层的朝向和对角线不变。
struct SMaterialIndices
{
	static constexpr unsigned MAX_N = IGraphics::SMaterialGrid::MAX_DIVISIONS;
	static_assert((MAX_N + 1) * (MAX_N + 1) <= UINT16_MAX);
	static constexpr unsigned Count(unsigned N) { return N * N * 6; }
	// 从 1 至 N-1 的格数平方和乘以 6。
	static constexpr unsigned First(unsigned N) { return (N - 1) * N * (2 * N - 1); }
	uint16_t m_aIndices[MAX_N * (MAX_N + 1) * (2 * MAX_N + 1)];

	SMaterialIndices()
	{
		for(unsigned N = 1; N <= MAX_N; ++N)
		{
			const unsigned Side = N + 1;
			auto *pOut = m_aIndices + First(N);
			for(unsigned Y = 0; Y < N; ++Y)
				for(unsigned X = 0; X < N; ++X)
				{
					const unsigned Top = Y * Side + X;
					*pOut++ = static_cast<uint16_t>(Top);
					*pOut++ = static_cast<uint16_t>(Top + 1);
					*pOut++ = static_cast<uint16_t>(Top + Side + 1);
					*pOut++ = static_cast<uint16_t>(Top);
					*pOut++ = static_cast<uint16_t>(Top + Side + 1);
					*pOut++ = static_cast<uint16_t>(Top + Side);
				}
		}
	}
};

// 规则材质网格与面板共用一次只读缓冲上传，原网格的字节偏移保持不变。
struct SDeviceMaterialIndices
{
	SMaterialIndices m_Grid;
	uint16_t m_aSurfaces[material::surface::INDEX_COUNT];

	static constexpr unsigned SurfaceFirst(material::ESurfacePattern Pattern)
	{
		return sizeof(SMaterialIndices) / sizeof(uint16_t) + material::surface::Layout(Pattern).m_FirstIndex;
	}

	SDeviceMaterialIndices()
	{
		using namespace material::surface;
		for(size_t i = 0; i < LAYOUTS.size(); ++i)
		{
			const auto &Entry = LAYOUTS[i];
			auto *pWrite = m_aSurfaces + Entry.m_FirstIndex;
			for(unsigned Instance = 0; Instance < MAX_BATCH; ++Instance)
			{
				const unsigned Base = Instance * Entry.m_Vertices;
				Visit(static_cast<EPattern>(i), [&](unsigned A, unsigned B, unsigned C, unsigned D) {
					for(const auto Offset : {A, B, C, A, C, D})
						*pWrite++ = static_cast<uint16_t>(Base + Offset);
				});
			}
		}
	}

	static const SDeviceMaterialIndices &Shared()
	{
		static const SDeviceMaterialIndices s_Table;
		return s_Table;
	}
};

static_assert(offsetof(SDeviceMaterialIndices, m_aSurfaces) == sizeof(SMaterialIndices));

#endif
