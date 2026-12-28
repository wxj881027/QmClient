#include "material_surface.h"

#include <base/dbg.h>
#include <base/mem.h>

#include <engine/client/rounded_rect_geometry.h>

#include <cmath>
#include <new>

namespace
{
	bool Subdivide(const IGraphics::SRenderTargetDrawParams &Params)
	{
		return Params.m_TopPinch > 0.0f || std::abs(Params.m_TiltX) > 0.0001f || std::abs(Params.m_TiltY) > 0.0001f;
	}
}

std::span<const GL_SVertex> material::CSurfaceMeshCache::Prepare(const TParams &Params)
{
	if(!(Params.m_W > 0.f && Params.m_H > 0.f))
		return {};
	static_assert(RECT_CORNER_SEGMENTS >= 2 && RECT_CORNER_SEGMENTS % 2 == 0);
	const bool Projected = Subdivide(Params);
	const float Rounding = std::clamp(Params.m_Rounding, 0.0f, std::min(Params.m_W, Params.m_H) * 0.5f);
	// 面板与模糊掩码共用曲线形状，按实际生成顶点的参数匹配。
	const int CornerCurve = (int)Params.m_CornerCurve;
	const SRoundedCornerShape CornerShape = ResolveRoundedCornerShape(Rounding, Params.m_W, Params.m_H, Params.m_CornerSmoothing, CornerCurve, Params.m_CornerSeam);
	const float CornerAmount = CornerShape.m_Amount;
	const float Inset = CornerShape.m_Radius;
	const bool Cache = Projected || (Rounding > 0.f && Params.m_Corners != IGraphics::CORNER_NONE);
	const SKey Key{{Params.m_X, Params.m_Y}, {Params.m_W, Params.m_H}, {Params.m_U0, Params.m_V0}, {Params.m_U1, Params.m_V1},
		Inset, CornerAmount, Params.m_EdgeFeather, CornerCurve, Params.m_Corners, Projected};
	if(Cache)
	{
		for(const auto &Entry : m_aEntries)
			if(Entry.m_Count && Entry.m_Key == Key)
				return {Entry.m_pVertices.get(), Entry.m_Count};
	}

	size_t NumVertices = 0;
	const float InvW = 1.0f / Params.m_W;
	const float InvH = 1.0f / Params.m_H;
	auto AddVertices = [&](vec2 Point0, vec2 Point1, vec2 Point2, vec2 Point3, unsigned TransparentMask = 0u) {
		dbg_assert(NumVertices + 4 <= MaxVertices, "render target vertex capacity exceeded");
		const vec2 aPositions[] = {Point0, Point1, Point2, Point3};
		for(unsigned i = 0; i < 4; ++i)
		{
			const vec2 Position = aPositions[i];
			GL_SVertex Vertex{};
			Vertex.m_Pos = Position;
			const float LocalU = (Position.x - Params.m_X) * InvW;
			const float LocalV = (Position.y - Params.m_Y) * InvH;
			Vertex.m_Tex = vec2(mix(Params.m_U0, Params.m_U1, LocalU), mix(Params.m_V0, Params.m_V1, LocalV));
			Vertex.m_Color = GL_SColor{255, 255, 255, static_cast<uint8_t>((TransparentMask & (1u << i)) ? 0 : 255)};
			m_aScratch[NumVertices++] = Vertex;
		}
	};

	const auto AddQuad = [&](vec2 Point0, vec2 Point1, vec2 Point2, vec2 Point3) {
		// 圆角扇形已有密集采样，直边与中心额外细分以近似透视纹理插值。
		const bool Rectangle = Point0.y == Point1.y && Point1.x == Point2.x && Point2.y == Point3.y && Point3.x == Point0.x;
		if(!Projected || !Rectangle)
		{
			AddVertices(Point0, Point1, Point2, Point3);
			return;
		}
		for(int Y = 0; Y < ProjectionRows; ++Y)
			for(int X = 0; X < ProjectionColumns; ++X)
			{
				const float Left = mix(Point0.x, Point1.x, static_cast<float>(X) / ProjectionColumns);
				const float Right = mix(Point0.x, Point1.x, static_cast<float>(X + 1) / ProjectionColumns);
				const float Top = mix(Point0.y, Point3.y, static_cast<float>(Y) / ProjectionRows);
				const float Bottom = mix(Point0.y, Point3.y, static_cast<float>(Y + 1) / ProjectionRows);
				AddVertices(vec2(Left, Top), vec2(Right, Top), vec2(Right, Bottom), vec2(Left, Bottom));
			}
	};

	if(Params.m_EdgeFeather > 0.0f && Params.m_Corners == IGraphics::CORNER_ALL && Inset > 0.0f)
	{
		// 横向切片共用端点，边缘和内部纹理一起变形。外圈顶点插值覆盖率。
		const float Edge = std::min(Params.m_EdgeFeather, Inset);
		struct SRow
		{
			vec2 m_Left, m_Right, m_OuterLeft, m_OuterRight;
		};
		const auto RowAt = [&](int Row) {
			float X = 1.0f, Y = 0.0f;
			const bool Top = Row <= CornerRows;
			const bool Bottom = Row >= CornerRows + BodyRows;
			if(Top || Bottom)
			{
				const int Index = Top ? CornerRows - Row : Row - CornerRows - BodyRows;
				RoundedCornerCurveDirection(CornerCurve, CornerAmount, Index, CornerRows, X, Y);
				Y *= Top ? -1.0f : 1.0f;
			}
			const float CenterY = Params.m_Y + mix(Inset, Params.m_H - Inset, std::clamp((Row - CornerRows) / static_cast<float>(BodyRows), 0.0f, 1.0f));
			const vec2 Left(Params.m_X + Inset, CenterY);
			const vec2 Right(Params.m_X + Params.m_W - Inset, CenterY);
			return SRow{Left + vec2(-X, Y) * (Inset - Edge), Right + vec2(X, Y) * (Inset - Edge),
				Left + vec2(-X, Y) * Inset, Right + vec2(X, Y) * Inset};
		};
		const auto Band = [&](vec2 L0, vec2 R0, vec2 L1, vec2 R1, unsigned Mask) {
			const int Columns = Projected ? ProjectionColumns : 1;
			for(int i = 0; i < Columns; ++i)
			{
				const float A = static_cast<float>(i) / Columns, B = static_cast<float>(i + 1) / Columns;
				AddVertices(mix(L0, R0, A), mix(L0, R0, B), mix(L1, R1, B), mix(L1, R1, A), Mask);
			}
		};
		SRow Previous = RowAt(0);
		Band(Previous.m_OuterLeft, Previous.m_OuterRight, Previous.m_Left, Previous.m_Right, 3u);
		for(int i = 1; i <= FeatherRows; ++i)
		{
			const SRow Next = RowAt(i);
			AddVertices(Previous.m_OuterLeft, Previous.m_Left, Next.m_Left, Next.m_OuterLeft, 9u);
			Band(Previous.m_Left, Previous.m_Right, Next.m_Left, Next.m_Right, 0u);
			AddVertices(Previous.m_Right, Previous.m_OuterRight, Next.m_OuterRight, Next.m_Right, 6u);
			Previous = Next;
		}
		Band(Previous.m_Left, Previous.m_Right, Previous.m_OuterLeft, Previous.m_OuterRight, 12u);
	}
	else if(Params.m_Corners == IGraphics::CORNER_NONE || Rounding <= 0.0f)
	{
		AddQuad(
			vec2(Params.m_X, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H),
			vec2(Params.m_X, Params.m_Y + Params.m_H));
	}
	else
	{
		// 角区采样点的归一化坐标（0..1），语义和原来的方向表一致：
		// 第 0 项落在竖直边上，最后一项落在水平边上。
		vec2 aCorner[RECT_CORNER_SEGMENTS + 1];
		for(int i = 0; i <= RECT_CORNER_SEGMENTS; i++)
		{
			float DirectionX, DirectionY;
			RoundedCornerCurveDirection(CornerCurve, CornerAmount, i, RECT_CORNER_SEGMENTS, DirectionX, DirectionY);
			aCorner[i] = vec2(DirectionX, DirectionY);
		}
		constexpr int NumSegments = RECT_CORNER_SEGMENTS;
		for(int i = 0; i < NumSegments; i += 2)
		{
			const float Ca1 = aCorner[i].x;
			const float Ca2 = aCorner[i + 1].x;
			const float Ca3 = aCorner[i + 2].x;
			const float Sa1 = aCorner[i].y;
			const float Sa2 = aCorner[i + 1].y;
			const float Sa3 = aCorner[i + 2].y;
			if(Params.m_Corners & IGraphics::CORNER_TL)
				AddQuad(
					vec2(Params.m_X + Inset, Params.m_Y + Inset),
					vec2(Params.m_X + (1.0f - Ca1) * Inset, Params.m_Y + (1.0f - Sa1) * Inset),
					vec2(Params.m_X + (1.0f - Ca2) * Inset, Params.m_Y + (1.0f - Sa2) * Inset),
					vec2(Params.m_X + (1.0f - Ca3) * Inset, Params.m_Y + (1.0f - Sa3) * Inset));
			if(Params.m_Corners & IGraphics::CORNER_TR)
				AddQuad(
					vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca1 * Inset, Params.m_Y + (1.0f - Sa1) * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca2 * Inset, Params.m_Y + (1.0f - Sa2) * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca3 * Inset, Params.m_Y + (1.0f - Sa3) * Inset));
			if(Params.m_Corners & IGraphics::CORNER_BL)
				AddQuad(
					vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
					vec2(Params.m_X + (1.0f - Ca1) * Inset, Params.m_Y + Params.m_H - Inset + Sa1 * Inset),
					vec2(Params.m_X + (1.0f - Ca2) * Inset, Params.m_Y + Params.m_H - Inset + Sa2 * Inset),
					vec2(Params.m_X + (1.0f - Ca3) * Inset, Params.m_Y + Params.m_H - Inset + Sa3 * Inset));
			if(Params.m_Corners & IGraphics::CORNER_BR)
				AddQuad(
					vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca1 * Inset, Params.m_Y + Params.m_H - Inset + Sa1 * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca2 * Inset, Params.m_Y + Params.m_H - Inset + Sa2 * Inset),
					vec2(Params.m_X + Params.m_W - Inset + Ca3 * Inset, Params.m_Y + Params.m_H - Inset + Sa3 * Inset));
		}

		// 掩码是硬边几何：内部用五块互不重叠的四边形铺满（中心 + 上下左右四条边带），
		// 每块都用上面同一个 Inset 算边，因此与四角扇形共用同一条边界，不会差出缝。
		// 不能用「两条覆盖整高/整宽、互相重叠 1 像素」的写法：那样交集处会把同一块
		// 模糊底合成两次。胶囊的短边正好是两倍圆角，交集就是横贯垂直中线的一条窄带，
		// 合成 alpha 不是 1 时（模糊纹理带透明度）会显出一条亮/暗横条。
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset));
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset));
		AddQuad(
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H));
		AddQuad(
			vec2(Params.m_X, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X, Params.m_Y + Params.m_H - Inset));
		AddQuad(
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Inset),
			vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset),
			vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_TL))
			AddQuad(vec2(Params.m_X, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y), vec2(Params.m_X + Inset, Params.m_Y + Inset), vec2(Params.m_X, Params.m_Y + Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_TR))
			AddQuad(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y), vec2(Params.m_X + Params.m_W, Params.m_Y + Inset), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Inset));
		if(!(Params.m_Corners & IGraphics::CORNER_BL))
			AddQuad(vec2(Params.m_X, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Inset, Params.m_Y + Params.m_H), vec2(Params.m_X, Params.m_Y + Params.m_H));
		if(!(Params.m_Corners & IGraphics::CORNER_BR))
			AddQuad(vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H - Inset), vec2(Params.m_X + Params.m_W, Params.m_Y + Params.m_H), vec2(Params.m_X + Params.m_W - Inset, Params.m_Y + Params.m_H));
	}

	if(Cache && NumVertices)
	{
		auto &Entry = m_aEntries[m_Next];
		if(Entry.m_Capacity < NumVertices)
		{
			std::unique_ptr<GL_SVertex[]> pVertices(new(std::nothrow) GL_SVertex[NumVertices]);
			if(!pVertices)
				return {m_aScratch.data(), NumVertices};
			Entry.m_pVertices = std::move(pVertices);
			Entry.m_Capacity = NumVertices;
		}
		Entry.m_Count = NumVertices;
		Entry.m_Key = Key;
		mem_copy(Entry.m_pVertices.get(), m_aScratch.data(), NumVertices * sizeof(GL_SVertex));
		m_Next = (m_Next + 1) % m_aEntries.size();
	}
	return {m_aScratch.data(), NumVertices};
}

void material::CSurfaceMeshCache::Write(std::span<const GL_SVertex> Mesh, const TParams &Params, GL_SVertex *pOut)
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
