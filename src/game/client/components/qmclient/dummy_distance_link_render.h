#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_DISTANCE_LINK_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_DISTANCE_LINK_RENDER_H

#include "dummy_distance_link.h"
#include "solid_quad_batch.h"

#include <array>

namespace qm_dummy_link
{
	// 先画三条连接带，再依次画主号和分身的填充、边缘。允许透明层相互覆盖。
	inline void DrawLinkGeometry(IGraphics &Graphics, const SLink &Link, float Pixel, ColorRGBA Color)
	{
		constexpr size_t Segments = 64;
		CQmSolidQuadBatch<3 + 2 * (Segments / 2 + Segments)> Batch;
		const vec2 Start = Link.LineStart();
		const vec2 End = Link.LineEnd();
		const vec2 Side(-Link.m_Direction.y, Link.m_Direction.x);
		const vec2 Offset = Side * Pixel;
		const auto Core = IGraphics::NormalizeColor(Color);
		GL_SColor Clear = Core;
		Clear.a = 0;
		const auto Strip = [&](float From, float To, GL_SColor Outer) {
			Batch.Add(Graphics, {{{Start + Offset * From, Core}, {End + Offset * From, Core},
				{End + Offset * To, Outer}, {Start + Offset * To, Outer}}});
		};
		Strip(-0.85f, 0.85f, Core);
		Strip(-0.85f, -1.85f, Clear);
		Strip(0.85f, 1.85f, Clear);

		if(Link.m_Shape.m_Radius > Pixel * 0.1f)
		{
			static const auto s_aUnit = [] {
				std::array<vec2, Segments> aUnit;
				for(size_t Index = 0; Index < Segments; ++Index)
					aUnit[Index] = direction(2.0f * pi * Index / Segments);
				return aUnit;
			}();
			std::array<vec2, Segments> aInner, aOuter;
			for(size_t Index = 0; Index < Segments; ++Index)
			{
				const vec2 Local = Link.m_Shape.Offset(s_aUnit[Index]);
				aInner[Index] = Link.m_Direction * Local.x + Side * Local.y;
			}
			for(size_t Index = 0; Index < Segments; ++Index)
			{
				const vec2 Tangent = aInner[(Index + 1) % Segments] - aInner[(Index + Segments - 1) % Segments];
				aOuter[Index] = aInner[Index] + normalize(vec2(Tangent.y, -Tangent.x)) * Pixel;
			}

			const auto Fill = IGraphics::NormalizeColor(Color.WithAlpha(Link.m_Alpha * (Link.m_InHookRange ? 0.82f : 0.55f)));
			for(const bool AtDummy : {false, true})
			{
				const vec2 Center = AtDummy ? Link.m_Dummy : Link.m_Main;
				const auto World = [&](vec2 Local) { return AtDummy ? Center - Local : Center + Local; };
				std::array<vec2, Segments> aRim;
				for(size_t i = 0; i < Segments; ++i)
					aRim[i] = World(aInner[i]);
				for(size_t i = 0; i < Segments; i += 2)
					Batch.Add(Graphics, {{{Center, Fill}, {aRim[i], Fill}, {aRim[i + 1], Fill}, {aRim[(i + 2) % Segments], Fill}}});
				vec2 First = World(aOuter[0]);
				for(size_t i = 0; i < Segments; ++i)
				{
					const size_t Next = (i + 1) % Segments;
					const vec2 Last = World(aOuter[Next]);
					Batch.Add(Graphics, {{{aRim[i], Fill}, {aRim[Next], Fill}, {Last, Clear}, {First, Clear}}});
					First = Last;
				}
			}
		}
		Batch.Flush(Graphics);
	}
}

#endif
