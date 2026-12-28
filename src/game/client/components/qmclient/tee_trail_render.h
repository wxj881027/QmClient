#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_RENDER_H

#include <engine/gfx/material.h>

#include <game/client/components/tclient/qm_tee_trail.h>

#include <array>
#include <span>

namespace qm_tee_trail
{
	inline std::array<GL_SColor, 4> NormalizeQuadColors(const SQuad &Quad)
	{
		return {
			IGraphics::NormalizeColor(Quad.m_aColor[0]),
			IGraphics::NormalizeColor(Quad.m_aColor[1]),
			IGraphics::NormalizeColor(Quad.m_aColor[2]),
			IGraphics::NormalizeColor(Quad.m_aColor[3])};
	}

	// 先生成完整的单人几何再裁剪，保留样式的总量预算、像素网格回退及跨段混合顺序。
	inline void AppendVisible(material::CSolidMesh &Mesh, std::span<const SQuad> Quads, vec2 Min, vec2 Max)
	{
		for(const auto &Quad : Quads)
		{
			const auto &P = Quad.m_aPos;
			if((P[0].x < Min.x && P[1].x < Min.x && P[2].x < Min.x && P[3].x < Min.x) ||
				(P[0].x > Max.x && P[1].x > Max.x && P[2].x > Max.x && P[3].x > Max.x) ||
				(P[0].y < Min.y && P[1].y < Min.y && P[2].y < Min.y && P[3].y < Min.y) ||
				(P[0].y > Max.y && P[1].y > Max.y && P[2].y > Max.y && P[3].y > Max.y))
				continue;

			// 底边的着色顺序沿用自由四边形旧接口，保留四角独立的渐变。
			const auto Colors = NormalizeQuadColors(Quad);
			Mesh.Add({{{P[0], Colors[0]}, {P[1], Colors[1]}, {P[2], Colors[3]}, {P[3], Colors[2]}}}, Quad.m_Additive);
		}
	}
}

#endif
