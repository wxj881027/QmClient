#include "material_surface.h"

#include <base/dbg.h>
#include <base/mem.h>

#include <engine/client/rounded_rect_geometry.h>

#include <bit>
#include <cmath>
#include <new>

namespace
{
	bool Subdivide(const IGraphics::SRenderTargetDrawParams &Params)
	{
		return Params.m_TopPinch > 0.0f || std::abs(Params.m_TiltX) > 0.0001f || std::abs(Params.m_TiltY) > 0.0001f;
	}
}

material::CSurfaceMeshCache::SPrepared material::CSurfaceMeshCache::Prepare(const TParams &Params)
{
	if(!(Params.m_W > 0.f && Params.m_H > 0.f))
		return {};
	using namespace surface;
	const bool Projected = Subdivide(Params);
	const float Rounding = std::clamp(Params.m_Rounding, 0.0f, std::min(Params.m_W, Params.m_H) * 0.5f);
	// 面板与模糊掩码共用曲线形状，按实际生成顶点的参数匹配。
	const int CornerCurve = (int)Params.m_CornerCurve;
	const SRoundedCornerShape CornerShape = ResolveRoundedCornerShape(Rounding, Params.m_W, Params.m_H, Params.m_CornerSmoothing, CornerCurve, Params.m_CornerSeam);
	const float CornerAmount = CornerShape.m_Amount;
	const float Inset = CornerShape.m_Radius;
	const int Mask = Params.m_Corners & IGraphics::CORNER_ALL;
	const bool Feather = Params.m_EdgeFeather > 0.f && Mask == IGraphics::CORNER_ALL && Inset > 0.f;
	const bool RoundedPanel = Rounding > 0.f && Mask != 0;
	const auto Pattern = Feather ? (Projected ? EPattern::FEATHER_GRID : EPattern::FEATHER) :
		RoundedPanel ? Rounded(std::popcount(static_cast<unsigned>(Mask)), Projected) :
		Projected ? EPattern::GRID : EPattern::QUADS;
	const bool Cache = Pattern != EPattern::QUADS;
	const SKey Key{{Params.m_X, Params.m_Y}, {Params.m_W, Params.m_H}, {Params.m_U0, Params.m_V0}, {Params.m_U1, Params.m_V1},
		Inset, CornerAmount, Params.m_EdgeFeather, CornerCurve, Mask, Pattern};
	if(Cache)
	{
		for(const auto &Entry : m_aEntries)
			if(Entry.m_Count && Entry.m_Key == Key)
				return {{Entry.m_pVertices.get(), Entry.m_Count}, Pattern};
	}

	size_t NumVertices = 0;
	const float InvW = 1.0f / Params.m_W;
	const float InvH = 1.0f / Params.m_H;
	const auto AddPoint = [&](vec2 Position, bool Transparent = false) {
		dbg_assert(NumVertices < m_aScratch.size(), "render target vertex capacity exceeded");
		auto &Vertex = m_aScratch[NumVertices++];
		Vertex.m_Pos = Position;
		const float LocalU = (Position.x - Params.m_X) * InvW;
		const float LocalV = (Position.y - Params.m_Y) * InvH;
		Vertex.m_Tex = vec2(mix(Params.m_U0, Params.m_U1, LocalU), mix(Params.m_V0, Params.m_V1, LocalV));
		Vertex.m_Color = GL_SColor{255, 255, 255, static_cast<uint8_t>(Transparent ? 0 : 255)};
	};

	const auto AddRect = [&](vec2 Point0, vec2 Point1, vec2 Point2, vec2 Point3) {
		if(!Projected)
		{
			AddPoint(Point0);
			AddPoint(Point1);
			AddPoint(Point2);
			AddPoint(Point3);
			return;
		}
		for(unsigned Y = 0; Y <= ROWS; ++Y)
		{
			const float Top = mix(Point0.y, Point3.y, static_cast<float>(Y) / ROWS);
			for(unsigned X = 0; X <= COLUMNS; ++X)
				AddPoint({mix(Point0.x, Point1.x, static_cast<float>(X) / COLUMNS), Top});
		}
	};

	if(Feather)
	{
		const float Edge = std::min(Params.m_EdgeFeather, Inset);
		struct SRow
		{
			vec2 m_Left, m_Right, m_OuterLeft, m_OuterRight;
		};
		const auto RowAt = [&](int Row) {
			float X = 1.0f, Y = 0.0f;
			const bool Top = Row <= CORNER_ROWS;
			const bool Bottom = Row >= CORNER_ROWS + BODY_ROWS;
			if(Top || Bottom)
			{
				const int Index = Top ? CORNER_ROWS - Row : Row - CORNER_ROWS - BODY_ROWS;
				RoundedCornerCurveDirection(CornerCurve, CornerAmount, Index, CORNER_ROWS, X, Y);
				Y *= Top ? -1.0f : 1.0f;
			}
			const float CenterY = Params.m_Y + mix(Inset, Params.m_H - Inset, std::clamp((Row - CORNER_ROWS) / static_cast<float>(BODY_ROWS), 0.0f, 1.0f));
			const vec2 Left(Params.m_X + Inset, CenterY);
			const vec2 Right(Params.m_X + Params.m_W - Inset, CenterY);
			return SRow{Left + vec2(-X, Y) * (Inset - Edge), Right + vec2(X, Y) * (Inset - Edge),
				Left + vec2(-X, Y) * Inset, Right + vec2(X, Y) * Inset};
		};
		const unsigned Columns = Projected ? COLUMNS : 1;
		const auto AddRow = [&](vec2 Left, vec2 Right, bool Outer) {
			for(unsigned i = 0; i <= Columns; ++i)
				AddPoint(mix(Left, Right, static_cast<float>(i) / Columns), Outer);
		};
		for(int i = 0; i <= FEATHER_ROWS; ++i)
		{
			const auto Row = RowAt(i);
			if(i == 0)
				AddRow(Row.m_OuterLeft, Row.m_OuterRight, true);
			AddPoint(Row.m_OuterLeft, true);
			AddPoint(Row.m_Left);
			AddPoint(Row.m_Right);
			AddPoint(Row.m_OuterRight, true);
			AddRow(Row.m_Left, Row.m_Right, false);
			if(i == FEATHER_ROWS)
				AddRow(Row.m_OuterLeft, Row.m_OuterRight, true);
		}
	}
	else if(!RoundedPanel)
	{
		AddRect(
			vec2(Params.m_X, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H),
			vec2(Params.m_X, Params.m_Y + Params.m_H));
	}
	else
	{
		// 每角只写一次中心和弧线采样点，索引表恢复原来的交替绘制次序。
		std::array<vec2, SEGMENTS + 1> aCorner;
		for(unsigned i = 0; i <= SEGMENTS; ++i)
			RoundedCornerCurveDirection(CornerCurve, CornerAmount, i, SEGMENTS, aCorner[i].x, aCorner[i].y);
		const float Right = Params.m_X + Params.m_W - Inset;
		const float Bottom = Params.m_Y + Params.m_H - Inset;
		if(Mask & IGraphics::CORNER_TL)
		{
			AddPoint({Params.m_X + Inset, Params.m_Y + Inset});
			for(vec2 Dir : aCorner)
				AddPoint({Params.m_X + (1.0f - Dir.x) * Inset, Params.m_Y + (1.0f - Dir.y) * Inset});
		}
		if(Mask & IGraphics::CORNER_TR)
		{
			AddPoint({Right, Params.m_Y + Inset});
			for(vec2 Dir : aCorner)
				AddPoint({Right + Dir.x * Inset, Params.m_Y + (1.0f - Dir.y) * Inset});
		}
		if(Mask & IGraphics::CORNER_BL)
		{
			AddPoint({Params.m_X + Inset, Bottom});
			for(vec2 Dir : aCorner)
				AddPoint({Params.m_X + (1.0f - Dir.x) * Inset, Bottom + Dir.y * Inset});
		}
		if(Mask & IGraphics::CORNER_BR)
		{
			AddPoint({Right, Bottom});
			for(vec2 Dir : aCorner)
				AddPoint({Right + Dir.x * Inset, Bottom + Dir.y * Inset});
		}

		// 掩码是硬边几何：内部用五块互不重叠的四边形铺满（中心 + 上下左右四条边带），
		// 每块都用上面同一个 Inset 算边，因此与四角扇形共用同一条边界，不会差出缝。
		// 不能用「两条覆盖整高/整宽、互相重叠 1 像素」的写法：那样交集处会把同一块
		// 模糊底合成两次。胶囊的短边正好是两倍圆角，交集就是横贯垂直中线的一条窄带，
		// 合成 alpha 不是 1 时（模糊纹理带透明度）会显出一条亮/暗横条。
		AddRect(
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset));
		AddRect(
			vec2(Params.m_X + Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset));
		AddRect(
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H));
		AddRect(
			vec2(Params.m_X, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X, Params.m_Y + Params.m_H - Inset));
		AddRect(
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_TL))
			AddRect(vec2(Params.m_X, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y + Inset), vec2(Params.m_X, Params.m_Y + Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_TR))
			AddRect(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y + Inset), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_BL))
			AddRect(vec2(Params.m_X, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H), vec2(Params.m_X, Params.m_Y + Params.m_H));
		if(!(Params.m_Corners & IGraphics::CORNER_BR))
			AddRect(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H));
	}

	dbg_assert(NumVertices == Layout(Pattern).m_Vertices, "surface mesh and index pattern differ");
	if(Cache && NumVertices)
	{
		auto &Entry = m_aEntries[m_Next];
		if(Entry.m_Capacity < NumVertices)
		{
			std::unique_ptr<GL_SVertex[]> pVertices(new(std::nothrow) GL_SVertex[NumVertices]);
			if(!pVertices)
				return {{m_aScratch.data(), NumVertices}, Pattern};
			Entry.m_pVertices = std::move(pVertices);
			Entry.m_Capacity = NumVertices;
		}
		Entry.m_Count = NumVertices;
		Entry.m_Key = Key;
		mem_copy(Entry.m_pVertices.get(), m_aScratch.data(), NumVertices * sizeof(GL_SVertex));
		m_Next = (m_Next + 1) % m_aEntries.size();
	}
	return {{m_aScratch.data(), NumVertices}, Pattern};
}

static void WritePoints(std::span<const GL_SVertex> Mesh, const IGraphics::SRenderTargetDrawParams &Params, GL_SVertex *pOut)
{
	const bool Projected = Subdivide(Params);
	const auto Alpha = static_cast<uint8_t>(std::clamp(Params.m_Alpha, 0.f, 1.f) * 255.f + 0.5f);
	if(!Projected && !(Params.m_TopShade > 0.f) && Alpha == 255)
	{
		mem_copy(pOut, Mesh.data(), Mesh.size_bytes());
		return;
	}

	const auto Projection = Params.Projection();
	const float InvH = 1.f / Params.m_H;
	for(const auto &Source : Mesh)
	{
		*pOut = Source;
		if(Projected)
			pOut->m_Pos = Projection.Apply(Source.m_Pos);
		if(Params.m_TopShade > 0.f)
		{
			const float LocalV = (Source.m_Pos.y - Params.m_Y) * InvH;
			const auto Brightness = static_cast<uint8_t>(Params.BrightnessAt(LocalV) * 255.f + 0.5f);
			pOut->m_Color.r = pOut->m_Color.g = pOut->m_Color.b = Brightness;
		}
		if(Source.m_Color.a)
			pOut->m_Color.a = Alpha;
		++pOut;
	}
}

void material::CSurfaceMeshCache::Write(const SPrepared &Mesh, const TParams &Params, bool Indexed, GL_SVertex *pOut)
{
	if(Indexed || Mesh.m_Pattern == ESurfacePattern::QUADS)
	{
		WritePoints(Mesh.m_Points, Params, pOut);
		return;
	}

	// 无共享索引的设备也只对各采样点做一次投影、顶边亮度和透明度变换。
	std::array<GL_SVertex, surface::MAX_VERTICES> aPoints;
	WritePoints(Mesh.m_Points, Params, aPoints.data());
	surface::Visit(Mesh.m_Pattern, [&](unsigned A, unsigned B, unsigned C, unsigned D) {
		*pOut++ = aPoints[A];
		*pOut++ = aPoints[B];
		*pOut++ = aPoints[C];
		*pOut++ = aPoints[D];
	});
}
