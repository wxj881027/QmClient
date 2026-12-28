#ifndef ENGINE_CLIENT_MATERIAL_SURFACE_H
#define ENGINE_CLIENT_MATERIAL_SURFACE_H

#include <engine/client/rounded_rect_directions.h>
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
		static constexpr int RECT_CORNER_SEGMENTS = CQmRoundedRectDirections::MAX_SEGMENTS;
		static constexpr int ProjectionColumns = 4;
		static constexpr int ProjectionRows = 2;
		static constexpr int CornerRows = 12;
		static constexpr int BodyRows = 8;
		static constexpr int FeatherRows = CornerRows * 2 + BodyRows;
		static constexpr size_t MaxVertices = std::max(RECT_CORNER_SEGMENTS / 2 * 4 + 9 * ProjectionColumns * ProjectionRows,
			(FeatherRows + 2) * (ProjectionColumns + 2)) * 4;

		struct SKey
		{
			vec2 m_Position, m_Size, m_TexTL, m_TexBR;
			float m_Inset, m_CornerAmount, m_Edge;
			int m_Curve, m_Corners;
			bool m_Subdivide;
			bool operator==(const SKey &) const = default;
		};
		struct SEntry
		{
			SKey m_Key{};
			std::unique_ptr<GL_SVertex[]> m_pVertices;
			size_t m_Count = 0;
			size_t m_Capacity = 0;
		};

		std::array<SEntry, 16> m_aEntries;
		size_t m_Next = 0;
		std::array<GL_SVertex, MaxVertices> m_aScratch;

	public:
		// 借用只到下一次 Prepare。Write 直接生成命令持有的完整顶点。
		std::span<const GL_SVertex> Prepare(const TParams &Params);
		static void Write(std::span<const GL_SVertex> Mesh, const TParams &Params, GL_SVertex *pOut);
	};
}

#endif
