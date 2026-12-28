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

	struct SVisibleMesh
	{
		material::CSolidMesh &m_Mesh;
		vec2 m_Min;
		vec2 m_Max;

		bool Visible(vec2 A, vec2 B, vec2 C, vec2 D) const
		{
			return !((A.x < m_Min.x && B.x < m_Min.x && C.x < m_Min.x && D.x < m_Min.x) ||
				 (A.x > m_Max.x && B.x > m_Max.x && C.x > m_Max.x && D.x > m_Max.x) ||
				 (A.y < m_Min.y && B.y < m_Min.y && C.y < m_Min.y && D.y < m_Min.y) ||
				 (A.y > m_Max.y && B.y > m_Max.y && C.y > m_Max.y && D.y > m_Max.y));
		}

		void Add(const SQuad &Quad) const
		{
			const auto &P = Quad.m_aPos;
			if(!Visible(P[0], P[1], P[2], P[3]))
				return;

			// 底边的着色顺序沿用自由四边形旧接口，保留四角独立的渐变。
			const auto Colors = NormalizeQuadColors(Quad);
			m_Mesh.Add({{{P[0], Colors[0]}, {P[1], Colors[1]}, {P[2], Colors[3]}, {P[3], Colors[2]}}}, Quad.m_Additive);
		}
	};

	inline void AppendVisible(material::CSolidMesh &Mesh, std::span<const SQuad> Quads, vec2 Min, vec2 Max)
	{
		const SVisibleMesh Output{Mesh, Min, Max};
		for(const auto &Quad : Quads)
			Output.Add(Quad);
	}

	// 单段直接写入帧网格。跨段时暂存一名玩家的几何，主体排在该玩家全部发光层之前。
	void BuildVisibleEffect(const std::vector<CTrailPart> &vTrail, int Style, bool UsePresetPalette, double CurTime, float Width, int Seed,
		const SVisibleMesh &Target, std::vector<SQuad> &vSplitQuads, float PixelSize, bool Taper, bool Fade, CPixelNoiseCache *pPixelNoiseCache);
}

#endif
