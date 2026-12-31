#ifndef ENGINE_CLIENT_TEXT_GRADIENT_H
#define ENGINE_CLIENT_TEXT_GRADIENT_H

#include <engine/textrender.h>

#include <algorithm>
#include <array>
#include <bit>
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

// CPU 网格与实例网格都用这两条轴，按原来逐点相除的顺序求坐标。
struct STextGradientAxes
{
	std::array<vec2, STextGridView::MAX_DIVISIONS + 1> m_aX, m_aY;
	STextGradientAxes(vec2 TopLeft, vec2 BottomRight, vec2 UvTopLeft, vec2 UvBottomRight, int Columns, int Rows)
	{
		const vec2 X(TopLeft.x, UvTopLeft.x);
		const vec2 Y(TopLeft.y, UvTopLeft.y);
		const vec2 Width = vec2(BottomRight.x, UvBottomRight.x) - X;
		const vec2 Height = vec2(BottomRight.y, UvBottomRight.y) - Y;
		for(int Column = 0; Column <= Columns; ++Column)
			m_aX[Column] = X + Width * (Column / static_cast<float>(Columns));
		for(int Row = 0; Row <= Rows; ++Row)
			m_aY[Row] = Y + Height * (Row / static_cast<float>(Rows));
	}
};

struct STextGradientSample
{
	GL_SColor m_Color;
	bool m_Transparent;
};

inline STextGradientSample QuantizeTextGradient(ColorRGBA Color, GL_SColor Base)
{
	return {GL_SColor(
			static_cast<unsigned char>(std::clamp(Color.r, 0.0f, 1.0f) * Base.r),
			static_cast<unsigned char>(std::clamp(Color.g, 0.0f, 1.0f) * Base.g),
			static_cast<unsigned char>(std::clamp(Color.b, 0.0f, 1.0f) * Base.b),
			static_cast<unsigned char>(std::clamp(Color.a, 0.0f, 1.0f) * Base.a)),
		Color.a <= 0.0f};
}

// 仅对显式启用二维取色的字形细分；固定上限让单个汉字也能显示七色和中心渐变。
template<typename TEmit, typename TColorTransform = std::identity>
void ForEachTextGradientCell(vec2 TopLeft, vec2 BottomRight, vec2 UvTopLeft, vec2 UvBottomRight,
	CTextCursor::FColorSampler pfnSample, const void *pContext, int Columns, int Rows, TEmit Emit, TColorTransform Transform = {})
{
	Columns = std::clamp(Columns, 1, 8);
	Rows = std::clamp(Rows, 1, 8);
	const STextGradientAxes Axes(TopLeft, BottomRight, UvTopLeft, UvBottomRight, Columns, Rows);
	const auto &aX = Axes.m_aX;
	const auto &aY = Axes.m_aY;
	// 共享角点只取色、量化一次，按原来的行优先顺序调用采样器。
	using TColor = std::remove_cvref_t<decltype(Transform(ColorRGBA{}))>;
	std::array<TColor, 9 * 9> aColors;
	for(int Row = 0; Row <= Rows; ++Row)
	{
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
	const auto Quantize = [Base](ColorRGBA Color) { return QuantizeTextGradient(Color, Base); };
	const auto &First = Glyph.m_aVertices[3];
	const auto &Last = Glyph.m_aVertices[1];
	// 空格等没有墨迹和图集区域的字形仍要保留一个位置，供光带、选区与字符跟踪使用。
	// 退化为同一点的格子共用全部坐标，无需重复保存最多 64 份相同几何。
	if(First.m_X == Last.m_X && First.m_Y == Last.m_Y && First.m_U == Last.m_U && First.m_V == Last.m_V)
		Columns = Rows = 1;
	// Append 可能使源容器扩容；进入回调前已按值取得全部布局数据。
	ForEachTextGradientCell(vec2(First.m_X, First.m_Y), vec2(Last.m_X, Last.m_Y), vec2(First.m_U, First.m_V), vec2(Last.m_U, Last.m_V),
		pfnSample, pContext, Columns, Rows, [&](const STextGradientCellData<STextGradientSample> &Cell) {
			if(SkipTransparent && std::all_of(Cell.m_aColors.begin(), Cell.m_aColors.end(), [](const STextGradientSample &Sample) { return Sample.m_Transparent; }))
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

// 动态填充直接输出每字的两轴坐标与共享颜色点。回调仍按行优先调用，抬升只改变绘制位置。
template<typename TDraw>
class CTextGridBatch
{
	std::array<uint32_t, STextGridView::MAX_VECTORS * 4> m_aWords;
	unsigned m_Capacity;
	TDraw m_Draw;

	unsigned Used() const { return 4 + m_aWords[2] * m_aWords[3]; }

public:
	CTextGridBatch(int Columns, int Rows, unsigned Capacity, TDraw Draw) :
		m_Capacity(std::min(Capacity, STextGridView::MAX_VECTORS) * 4), m_Draw(Draw)
	{
		m_aWords[0] = std::clamp(Columns, 1, static_cast<int>(STextGridView::MAX_DIVISIONS));
		m_aWords[1] = std::clamp(Rows, 1, static_cast<int>(STextGridView::MAX_DIVISIONS));
		m_aWords[2] = STextGridView::GlyphWords(m_aWords[0], m_aWords[1]);
		m_aWords[3] = 0;
	}

	bool Supported() const { return m_Capacity >= 4 + m_aWords[2]; }

	void Flush()
	{
		if(m_aWords[3])
		{
			m_Draw(STextGridView{{m_aWords.data(), Used()}});
			m_aWords[3] = 0;
		}
	}

	void Append(const STextCharQuad &Glyph, CTextCursor::FColorSampler pfnSample, const void *pContext, GL_SColor Base, float Lift, bool SkipTransparent)
	{
		if(!Supported())
			return;
		if(Used() + m_aWords[2] > m_Capacity)
			Flush();
		const auto &First = Glyph.m_aVertices[3];
		const auto &Last = Glyph.m_aVertices[1];
		const int Columns = static_cast<int>(m_aWords[0]);
		const int Rows = static_cast<int>(m_aWords[1]);
		const STextGradientAxes Axes({First.m_X, First.m_Y}, {Last.m_X, Last.m_Y}, {First.m_U, First.m_V}, {Last.m_U, Last.m_V}, Columns, Rows);
		auto *pOut = m_aWords.data() + Used();
		const auto *pEnd = pOut + m_aWords[2];
		for(int Column = 0; Column <= Columns; ++Column)
		{
			*pOut++ = std::bit_cast<uint32_t>(Axes.m_aX[Column].x);
			*pOut++ = std::bit_cast<uint32_t>(Axes.m_aX[Column].y);
		}
		for(int Row = 0; Row <= Rows; ++Row)
		{
			*pOut++ = std::bit_cast<uint32_t>(Axes.m_aY[Row].x - Lift);
			*pOut++ = std::bit_cast<uint32_t>(Axes.m_aY[Row].y);
		}
		bool Visible = !SkipTransparent;
		for(int Row = 0; Row <= Rows; ++Row)
		{
			for(int Column = 0; Column <= Columns; ++Column)
			{
				const auto Sample = QuantizeTextGradient(pfnSample({Axes.m_aX[Column].x, Axes.m_aY[Row].x}, pContext), Base);
				Visible |= !Sample.m_Transparent;
				const auto Color = Sample.m_Color;
				*pOut++ = Color.r | (Color.g << 8) | (Color.b << 16) | (static_cast<uint32_t>(Color.a) << 24);
			}
		}
		while(pOut != pEnd)
			*pOut++ = 0;
		if(Visible)
			++m_aWords[3];
	}
};

// 扫光和动态填充只保留一个工作批次。显式提交末批，异常展开时不发送绘制命令。
template<typename TDraw>
class CTextEffectBatch
{
	std::vector<STextCharQuad> &m_vQuads;
	TDraw m_Draw;
	size_t m_ExpectedQuads;

public:
	static constexpr size_t MAX_QUADS = 1024;

	CTextEffectBatch(std::vector<STextCharQuad> &vQuads, TDraw Draw, size_t ExpectedQuads = 0) :
		m_vQuads(vQuads), m_Draw(Draw), m_ExpectedQuads(std::min(ExpectedQuads, MAX_QUADS))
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
		// 逐字揭示会改变实际可见数量。在首次出现有效格子时为整行预留一批，透明行不分配。
		if(m_vQuads.empty() && m_ExpectedQuads > m_vQuads.capacity())
			m_vQuads.reserve(std::max<size_t>(m_ExpectedQuads, 16));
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
