#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SOLID_QUAD_BATCH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SOLID_QUAD_BATCH_H

#include <base/math.h>

#include <engine/graphics.h>

#include <array>
#include <cmath>
#include <cstddef>

// 仅在无纹理的 QuadsBegin/End 区间使用。固定块按生成顺序写入，跨块合并由前端处理。
// 不改变混合模式，调用方在切换绘制状态或结束通道前 Flush。
template<size_t Capacity = 512>
class CQmSolidQuadBatch
{
	static_assert(Capacity > 0);
	std::array<IGraphics::TSolidQuad, Capacity> m_aQuads;
	size_t m_Count = 0;

	void Submit(IGraphics &Graphics)
	{
		Graphics.QuadsDrawSolid({m_aQuads.data(), m_Count});
		m_Count = 0;
	}

public:
	void Add(IGraphics &Graphics, const IGraphics::TSolidQuad &Quad)
	{
		if(m_Count == Capacity)
			Submit(Graphics);
		m_aQuads[m_Count++] = Quad;
	}

	// 同 DrawCircle 保留完整的闭合角运算，不用首点覆盖末点造成位置偏差。
	template<int Segments>
	void AddCircle(IGraphics &Graphics, vec2 Center, float Radius, GL_SColor Color)
	{
		static_assert(Segments > 0 && Segments % 2 == 0);
		static const auto s_aDirections = [] {
			std::array<vec2, Segments + 1> aDirections;
			const float Step = 2 * pi / Segments;
			for(int i = 0; i <= Segments; ++i)
				aDirections[i] = vec2(std::cos(i * Step), std::sin(i * Step));
			return aDirections;
		}();

		vec2 First = Center + s_aDirections[0] * Radius;
		for(int j = 0; j < Segments; j += 2)
		{
			const vec2 Middle = Center + s_aDirections[j + 1] * Radius;
			const vec2 Last = Center + s_aDirections[j + 2] * Radius;
			Add(Graphics, {{{Center, Color}, {First, Color}, {Middle, Color}, {Last, Color}}});
			First = Last;
		}
	}

	void AddRect(IGraphics &Graphics, const IGraphics::CQuadItem &Rect, GL_SColor Color)
	{
		const float Right = Rect.m_X + Rect.m_Width;
		const float Bottom = Rect.m_Y + Rect.m_Height;
		Add(Graphics, {{{{Rect.m_X, Rect.m_Y}, Color}, {{Right, Rect.m_Y}, Color}, {{Right, Bottom}, Color}, {{Rect.m_X, Bottom}, Color}}});
	}

	// 接收四个完整的颜色槽，顺序与 CFreeformItem 相同。
	void AddFreeform(IGraphics &Graphics, const IGraphics::CFreeformItem &Item, const IGraphics::CColorVertex (&aColors)[4])
	{
		const auto Color = [&](int Index) {
			const auto &Vertex = aColors[Index];
			dbg_assert(Vertex.m_Index == Index, "Expected four ordered colors");
			return IGraphics::NormalizeColor(ColorRGBA(Vertex.m_R, Vertex.m_G, Vertex.m_B, Vertex.m_A));
		};
		Add(Graphics, {{{{Item.m_X0, Item.m_Y0}, Color(0)}, {{Item.m_X1, Item.m_Y1}, Color(1)}, {{Item.m_X3, Item.m_Y3}, Color(3)}, {{Item.m_X2, Item.m_Y2}, Color(2)}}});
	}

	void Flush(IGraphics &Graphics)
	{
		if(!m_Count)
			return;
		// 继承旧自由四边形的最终颜色槽。实际状态是 RGBA8，转回浮点再取整不会改变字节。
		const auto &Last = m_aQuads[m_Count - 1];
		Submit(Graphics);
		const auto Color = [&](size_t Index) {
			const auto &C = Last[Index].m_Color;
			return ColorRGBA(C.r / 255.f, C.g / 255.f, C.b / 255.f, C.a / 255.f);
		};
		Graphics.SetColor4(Color(0), Color(1), Color(2), Color(3));
	}
};

#endif
