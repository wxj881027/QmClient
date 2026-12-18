#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_TEE_TRAIL_RENDER_H

#include <engine/graphics.h>

#include <game/client/components/tclient/qm_tee_trail.h>

#include <array>
#include <cstring>
#include <span>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace qm_tee_trail
{
	inline std::array<GL_SColor, 4> NormalizeQuadColors(const SQuad &Quad)
	{
#if defined(__SSE2__) || defined(_M_X64)
		// 四个通道同时执行 NormalizeColor 的钳位和舍入，加半后沿用标量转换的向零截断。
		const auto Normalize = [](const ColorRGBA &Color) {
			const __m128 Rgba = _mm_setr_ps(Color.r, Color.g, Color.b, Color.a);
			const __m128 Clamped = _mm_min_ps(_mm_max_ps(Rgba, _mm_setzero_ps()), _mm_set1_ps(1.0f));
			return _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(Clamped, _mm_set1_ps(255.0f)), _mm_set1_ps(0.5f)));
		};
		const auto First = _mm_packs_epi32(Normalize(Quad.m_aColor[0]), Normalize(Quad.m_aColor[1]));
		const auto Last = _mm_packs_epi32(Normalize(Quad.m_aColor[2]), Normalize(Quad.m_aColor[3]));
		const auto Packed = _mm_packus_epi16(First, Last);
		std::array<GL_SColor, 4> aColors;
		static_assert(sizeof(aColors) == sizeof(Packed));
		std::memcpy(aColors.data(), &Packed, sizeof(Packed));
		return aColors;
#else
		return {
			IGraphics::NormalizeColor(Quad.m_aColor[0]),
			IGraphics::NormalizeColor(Quad.m_aColor[1]),
			IGraphics::NormalizeColor(Quad.m_aColor[2]),
			IGraphics::NormalizeColor(Quad.m_aColor[3])};
#endif
	}

	inline void DrawFrame(IGraphics &Graphics, std::span<const SQuad> Frame)
	{
		Graphics.TextureClear();
		Graphics.BlendNormal();
		Graphics.QuadsBegin();
		bool Additive = false;
		std::array<IGraphics::TQuadVertices, 48> aBatch;
		size_t Count = 0;
		const auto Flush = [&]() {
			if(Count != 0)
			{
				Graphics.QuadsDrawVertices({aBatch.data(), Count});
				Count = 0;
			}
		};
		for(const SQuad &Quad : Frame)
		{
			if(Quad.m_Additive != Additive)
			{
				Flush();
				Graphics.QuadsEnd();
				Additive = Quad.m_Additive;
				if(Additive)
					Graphics.BlendAdditive();
				else
					Graphics.BlendNormal();
				Graphics.QuadsBegin();
			}

			// 保留原先 SetColor4 和自由四边形组合后的底边颜色、纹理坐标顺序。
			const auto aColors = NormalizeQuadColors(Quad);
			auto &Vertices = aBatch[Count++];
			Vertices[0] = {Quad.m_aPos[0], {0, 0}, aColors[0]};
			Vertices[1] = {Quad.m_aPos[1], {1, 0}, aColors[1]};
			Vertices[2] = {Quad.m_aPos[2], {0, 1}, aColors[3]};
			Vertices[3] = {Quad.m_aPos[3], {1, 1}, aColors[2]};
			if(Count == aBatch.size())
				Flush();
		}
		Flush();
		Graphics.SetColor(1, 1, 1, 1);
		Graphics.QuadsSetRotation(0);
		Graphics.QuadsSetSubset(0, 0, 1, 1);
		Graphics.QuadsEnd();
		Graphics.BlendNormal();
	}
}

#endif
