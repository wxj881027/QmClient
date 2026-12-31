#ifndef ENGINE_CLIENT_MATERIAL_SURFACE_H
#define ENGINE_CLIENT_MATERIAL_SURFACE_H

#include <engine/client/material_surface_pattern.h>
#include <engine/graphics.h>

#include <algorithm>
#include <array>
#include <memory>
#include <span>

namespace material
{
	// 只缓存局部网格与 UV。绘制目标、投影、明暗和透明度在写入本帧指令时绑定。
	class CSurfaceMeshCache
	{
		using TParams = IGraphics::SRenderTargetDrawParams;
		struct SKey
		{
			vec2 m_Position, m_Size, m_TexTL, m_TexBR;
			float m_Inset, m_CornerAmount, m_Edge, m_Seam;
			bool m_Centered;
			int m_Curve, m_Corners;
			ESurfacePattern m_Pattern;
			bool operator==(const SKey &) const = default;
		};
		struct SEntry
		{
			SKey m_Key{};
			ESurfacePattern m_Pattern = ESurfacePattern::QUADS;
			std::unique_ptr<GL_SVertex[]> m_pVertices;
			size_t m_Count = 0;
			size_t m_Capacity = 0;
		};

		std::array<SEntry, 16> m_aEntries;
		size_t m_Next = 0;
		std::array<GL_SVertex, surface::MAX_VERTICES> m_aScratch;

	public:
		struct SPrepared
		{
			std::span<const GL_SVertex> m_Points;
			ESurfacePattern m_Pattern = ESurfacePattern::QUADS;
		};

		// 借用只到下一次 Prepare。旧设备在最后一次写入时才按四边形展开。
		SPrepared Prepare(const TParams &Params);
		static void Write(const SPrepared &Mesh, const TParams &Params, bool Indexed, GL_SVertex *pOut);
	};
}

#endif
