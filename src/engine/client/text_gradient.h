#ifndef ENGINE_CLIENT_TEXT_GRADIENT_H
#define ENGINE_CLIENT_TEXT_GRADIENT_H

#include <engine/textrender.h>

#include <algorithm>
#include <array>
#include <functional>
#include <span>
#include <type_traits>
#include <vector>

template<typename TColor>
struct STextGradientCellData
{
	std::array<vec2, 4> m_aPositions;
	std::array<vec2, 4> m_aUvs;
	std::array<TColor, 4> m_aColors;
};

using STextGradientCell = STextGradientCellData<ColorRGBA>;

// 仅对显式启用二维取色的字形细分；固定上限让单个汉字也能显示七色和中心渐变。
template<typename TEmit, typename TColorTransform = std::identity>
void ForEachTextGradientCell(vec2 TopLeft, vec2 BottomRight, vec2 UvTopLeft, vec2 UvBottomRight,
	CTextCursor::FColorSampler pfnSample, const void *pContext, int Columns, int Rows, TEmit Emit, TColorTransform Transform = {})
{
	Columns = std::clamp(Columns, 1, 8);
	Rows = std::clamp(Rows, 1, 8);
	// 所有格子共享两轴上的位置和图集坐标，沿用逐点相除的浮点顺序。
	std::array<vec2, 9> aX, aY;
	const vec2 X(TopLeft.x, UvTopLeft.x);
	const vec2 Y(TopLeft.y, UvTopLeft.y);
	const vec2 Width = vec2(BottomRight.x, UvBottomRight.x) - X;
	const vec2 Height = vec2(BottomRight.y, UvBottomRight.y) - Y;
	for(int Column = 0; Column <= Columns; ++Column)
		aX[Column] = X + Width * (Column / static_cast<float>(Columns));
	// 共享角点只取色、量化一次，按原来的行优先顺序调用采样器。
	using TColor = std::remove_cvref_t<decltype(Transform(ColorRGBA{}))>;
	std::array<TColor, 9 * 9> aColors;
	for(int Row = 0; Row <= Rows; ++Row)
	{
		aY[Row] = Y + Height * (Row / static_cast<float>(Rows));
		for(int Column = 0; Column <= Columns; ++Column)
			aColors[Row * 9 + Column] = Transform(pfnSample(vec2(aX[Column].x, aY[Row].x), pContext));
	}
	for(int Row = 0; Row < Rows; ++Row)
	{
		for(int Column = 0; Column < Columns; ++Column)
		{
			STextGradientCellData<TColor> Cell;
			for(int i = 0; i < 4; ++i)
			{
				const vec2 &ColumnPoint = aX[Column + i % 2];
				const vec2 &RowPoint = aY[Row + i / 2];
				Cell.m_aPositions[i] = vec2(ColumnPoint.x, RowPoint.x);
				Cell.m_aUvs[i] = vec2(ColumnPoint.y, RowPoint.y);
				Cell.m_aColors[i] = aColors[(Row + i / 2) * 9 + Column + i % 2];
			}
			Emit(Cell);
		}
	}
}

// 取色始终使用未抬升的布局坐标。静态渐变以白色为基色，动态填充沿用字形原色。
template<typename TAppend>
void AppendTextGradientQuads(const STextCharQuad &Glyph, CTextCursor::FColorSampler pfnSample, const void *pContext,
	int Columns, int Rows, GL_SColor Base, float Lift, bool SkipTransparent, TAppend Append)
{
	struct SSample
	{
		GL_SColor m_Color;
		bool m_Transparent;
	};
	const auto Quantize = [Base](ColorRGBA Color) {
		return SSample{GL_SColor(
				       static_cast<unsigned char>(std::clamp(Color.r, 0.0f, 1.0f) * Base.r),
				       static_cast<unsigned char>(std::clamp(Color.g, 0.0f, 1.0f) * Base.g),
				       static_cast<unsigned char>(std::clamp(Color.b, 0.0f, 1.0f) * Base.b),
				       static_cast<unsigned char>(std::clamp(Color.a, 0.0f, 1.0f) * Base.a)),
			Color.a <= 0.0f};
	};
	const auto &First = Glyph.m_aVertices[3];
	const auto &Last = Glyph.m_aVertices[1];
	// Append 可能使源容器扩容；进入回调前已按值取得全部布局数据。
	ForEachTextGradientCell(vec2(First.m_X, First.m_Y), vec2(Last.m_X, Last.m_Y), vec2(First.m_U, First.m_V), vec2(Last.m_U, Last.m_V),
		pfnSample, pContext, Columns, Rows, [&](const STextGradientCellData<SSample> &Cell) {
			if(SkipTransparent && std::all_of(Cell.m_aColors.begin(), Cell.m_aColors.end(), [](const SSample &Sample) { return Sample.m_Transparent; }))
				return;
			auto &Quad = Append();
			constexpr int aCorners[] = {2, 3, 1, 0};
			for(int i = 0; i < 4; ++i)
			{
				const int Corner = aCorners[i];
				auto &Vertex = Quad.m_aVertices[i];
				Vertex.m_X = Cell.m_aPositions[Corner].x;
				Vertex.m_Y = Cell.m_aPositions[Corner].y - Lift;
				Vertex.m_U = Cell.m_aUvs[Corner].x;
				Vertex.m_V = Cell.m_aUvs[Corner].y;
				Vertex.m_Color = Cell.m_aColors[Corner].m_Color;
			}
		}, Quantize);
}

// 扫光和动态填充只保留一个工作批次。显式提交末批，异常展开时不发送绘制命令。
template<typename TDraw>
class CTextEffectBatch
{
	std::vector<STextCharQuad> &m_vQuads;
	TDraw m_Draw;

public:
	static constexpr size_t MAX_QUADS = 1024;

	CTextEffectBatch(std::vector<STextCharQuad> &vQuads, TDraw Draw) :
		m_vQuads(vQuads), m_Draw(Draw)
	{
		m_vQuads.clear();
	}

	void Flush()
	{
		if(!m_vQuads.empty())
		{
			m_Draw(std::span<STextCharQuad>(m_vQuads));
			m_vQuads.clear();
		}
	}

	STextCharQuad &Append()
	{
		if(m_vQuads.size() == MAX_QUADS)
			Flush();
		if(m_vQuads.size() == m_vQuads.capacity())
			m_vQuads.reserve(std::clamp<size_t>(m_vQuads.size() * 2, 16, MAX_QUADS));
		return m_vQuads.emplace_back();
	}
};

// 保留原来的八乘八入口，IME 与既有调用方无需额外配置网格。
template<typename TEmit>
void ForEachTextGradientCell(vec2 TopLeft, vec2 BottomRight, vec2 UvTopLeft, vec2 UvBottomRight,
	CTextCursor::FColorSampler pfnSample, const void *pContext, TEmit Emit)
{
	ForEachTextGradientCell(TopLeft, BottomRight, UvTopLeft, UvBottomRight, pfnSample, pContext, 8, 8, Emit);
}

#endif
