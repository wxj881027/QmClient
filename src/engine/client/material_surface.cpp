#include "material_surface.h"

#include <base/dbg.h>
#include <base/mem.h>

#include <engine/client/rounded_rect_geometry.h>

#include <bit>
#include <cmath>
#include <new>

// 与 data/shader/vulkan/rounded_rect_sdf.frag 的胶囊端头公式保持一致：
// 用于生成 Apple/丝滑胶囊的离屏模糊掩码轮廓，避免 CPU 圆形胶囊与 SDF 肩部错位。
static float QmSilkyCapsuleSdf(vec2 Point, vec2 HalfSize, float Radius)
{
	const float Drop = 0.04894348f;
	const float Span = 0.32669f;
	const float Power = 2.16882f;
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = std::abs(Horizontal ? Point.x : Point.y);
	const float Across = std::abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Junction = LongHalf - R * (1.0f - 0.30901699f);
	if(Along >= Junction)
		return length(vec2(Along - (LongHalf - R), Across)) - R;
	const float Start = Junction - R * Span;
	if(Along <= Start)
		return Across - R;
	const float U = (Along - Start) / (R * Span);
	const float Edge = R * (1.0f - Drop * std::pow(U, Power));
	const float Slope = Drop * Power * std::pow(U, Power - 1.0f) / Span;
	return (Across - Edge) / std::sqrt(1.0f + Slope * Slope);
}

static float QmAppleCapsuleSdf(vec2 Point, vec2 HalfSize, float Radius, float Strength)
{
	const float Shoulder = 0.4154f;
	const float Phi0 = 0.5976f;
	const float HandleEdge = 0.2591f;
	const float HandleCap = 0.3102f;
	const bool Horizontal = HalfSize.x >= HalfSize.y;
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Along = std::abs(Horizontal ? Point.x : Point.y);
	const float Across = std::abs(Horizontal ? Point.y : Point.x);
	const float R = Radius;
	const float Center = LongHalf - R;
	float A = std::clamp(Strength, 0.0f, 1.0f);
	A = std::min(A, std::max(Center, 0.0f) / std::max(Shoulder * R, 0.0001f));
	if(A <= 0.001f)
		return length(vec2(std::max(Along - Center, 0.0f), Across)) - R;
	const float Lambda = Shoulder * A * R;
	const float Phi = Phi0 * A;
	const float CapX = Center + R * std::sin(Phi);
	const float CapY = R * std::cos(Phi);
	const vec2 P0(Center - Lambda, R);
	const vec2 P1(P0.x + HandleEdge * A * R, R);
	const vec2 P3(CapX, CapY);
	const vec2 P2 = P3 - vec2(std::cos(Phi), -std::sin(Phi)) * (HandleCap * A * R);
	if(Along >= CapX)
		return length(vec2(Along - Center, Across)) - R;
	if(Along <= P0.x)
		return Across - R;
	float U = std::clamp((Along - P0.x) / std::max(P3.x - P0.x, 0.0001f), 0.0f, 1.0f);
	for(int i = 0; i < 3; i++)
	{
		const float V = 1.0f - U;
		const float X = V * V * V * P0.x + 3.0f * V * V * U * P1.x + 3.0f * V * U * U * P2.x + U * U * U * P3.x;
		const float DX = 3.0f * (V * V * (P1.x - P0.x) + 2.0f * V * U * (P2.x - P1.x) + U * U * (P3.x - P2.x));
		U = std::clamp(U - (X - Along) / (std::abs(DX) > 0.0001f ? DX : 0.0001f), 0.0f, 1.0f);
	}
	const float V = 1.0f - U;
	const vec2 Q = P0 * (V * V * V) + P1 * (3.0f * V * V * U) + P2 * (3.0f * V * U * U) + P3 * (U * U * U);
	const vec2 D = ((P1 - P0) * (V * V) + (P2 - P1) * (2.0f * V * U) + (P3 - P2) * (U * U)) * 3.0f;
	const float Slope = D.y / (std::abs(D.x) > 0.0001f ? D.x : 0.0001f);
	return (Across - Q.y) / std::sqrt(1.0f + Slope * Slope);
}

static float QmCapsuleSeamSdf(vec2 Point, vec2 HalfSize, float Radius, float Seam)
{
	if(Seam > 0.9f)
		return QmAppleCapsuleSdf(Point, HalfSize, Radius, std::clamp(Seam - 1.0f, 0.0f, 1.0f));
	return QmSilkyCapsuleSdf(Point, HalfSize, Radius);
}

static constexpr int CAPSULE_SEAM_MAX_CONTOUR_POINTS = material::surface::CAPSULE_SIZES.back();

// 采样胶囊上半象限轮廓（从顶边中点到最右端），再镜像成完整闭合轮廓。
// 固定容量栈数组：调用点在 RenderGaussianBlur 热路径，不能每次分配 vector。
static int QmBuildCapsuleSeamContour(vec2 HalfSize, float Radius, float Seam, bool Horizontal, std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> &Contour)
{
	const float LongHalf = Horizontal ? HalfSize.x : HalfSize.y;
	const float Center = LongHalf - Radius;
	std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Half{};
	int QuarterCount = 0;
	Half[QuarterCount++] = vec2(0.0f, Radius);
	constexpr int SHOULDER_STEPS = 8;
	constexpr int CAP_STEPS = 8;
	const float Pi = 3.14159265358979323846f;
	if(Seam > 0.9f)
	{
		const float Shoulder = 0.4154f;
		const float Phi0 = 0.5976f;
		const float HandleEdge = 0.2591f;
		const float HandleCap = 0.3102f;
		float A = std::clamp(Seam - 1.0f, 0.0f, 1.0f);
		A = std::min(A, std::max(Center, 0.0f) / std::max(Shoulder * Radius, 0.0001f));
		if(A <= 0.001f)
		{
			if(Center > 0.001f)
				Half[QuarterCount++] = vec2(Center, Radius);
			for(int i = 1; i <= CAP_STEPS; ++i)
			{
				const float Angle = (float)i / (float)CAP_STEPS * Pi * 0.5f;
				Half[QuarterCount++] = vec2(Center + Radius * std::sin(Angle), Radius * std::cos(Angle));
			}
		}
		else
		{
			const float Lambda = Shoulder * A * Radius;
			const float Phi = Phi0 * A;
			const float CapX = Center + Radius * std::sin(Phi);
			const float CapY = Radius * std::cos(Phi);
			const vec2 P0(Center - Lambda, Radius);
			const vec2 P1(P0.x + HandleEdge * A * Radius, Radius);
			const vec2 P3(CapX, CapY);
			const vec2 P2 = P3 - vec2(std::cos(Phi), -std::sin(Phi)) * (HandleCap * A * Radius);
			if(P0.x > 0.001f)
				Half[QuarterCount++] = P0;
			for(int i = 1; i <= SHOULDER_STEPS; ++i)
			{
				const float U = (float)i / (float)SHOULDER_STEPS;
				const float V = 1.0f - U;
				Half[QuarterCount++] = P0 * (V * V * V) + P1 * (3.0f * V * V * U) + P2 * (3.0f * V * U * U) + P3 * (U * U * U);
			}
			for(int i = 1; i <= CAP_STEPS; ++i)
			{
				const float Beta = Phi + (float)i / (float)CAP_STEPS * (Pi * 0.5f - Phi);
				Half[QuarterCount++] = vec2(Center + Radius * std::sin(Beta), Radius * std::cos(Beta));
			}
		}
	}
	else
	{
		const float Drop = 0.04894348f;
		const float Span = 0.32669f;
		const float Power = 2.16882f;
		const float Junction = LongHalf - Radius * (1.0f - 0.30901699f);
		const float Start = Junction - Radius * Span;
		if(Start > 0.001f)
			Half[QuarterCount++] = vec2(Start, Radius);
		for(int i = 1; i <= SHOULDER_STEPS; ++i)
		{
			const float U = (float)i / (float)SHOULDER_STEPS;
			Half[QuarterCount++] = vec2(Start + U * (Junction - Start), Radius * (1.0f - Drop * std::pow(U, Power)));
		}
		const float Alpha0 = std::acos(0.30901699f);
		for(int i = 1; i <= CAP_STEPS; ++i)
		{
			const float Alpha = (1.0f - (float)i / (float)CAP_STEPS) * Alpha0;
			Half[QuarterCount++] = vec2(Center + Radius * std::cos(Alpha), Radius * std::sin(Alpha));
		}
	}
	// 先沿 x 轴镜像出上半轮廓，再沿 y 轴镜像成整圈。
	int HalfCount = QuarterCount;
	for(int i = QuarterCount - 2; i >= 0; --i)
		Half[HalfCount++] = vec2(Half[i].x, -Half[i].y);
	const auto MapPoint = [Horizontal](const vec2 &AC) { return Horizontal ? vec2(AC.x, AC.y) : vec2(AC.y, AC.x); };
	int Count = 0;
	for(int i = 0; i < HalfCount; ++i)
		Contour[Count++] = MapPoint(Half[i]);
	for(int i = HalfCount - 2; i >= 1; --i)
		Contour[Count++] = MapPoint(vec2(-Half[i].x, Half[i].y));
	return Count;
}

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
	const bool PartialFeather = Params.m_EdgeFeather > 0.f && Inset > 0.f && Mask != 0 && Mask != IGraphics::CORNER_ALL;
	auto Pattern = PartialFeather ? Partial(std::popcount(static_cast<unsigned>(Mask)), Projected) :
		Feather ? (Projected ? EPattern::FEATHER_GRID : EPattern::FEATHER) :
		RoundedPanel ? Rounded(std::popcount(static_cast<unsigned>(Mask)), Projected) :
		Projected ? EPattern::GRID : EPattern::QUADS;
	const bool Cache = Pattern != EPattern::QUADS;
	const SKey Key{{Params.m_X, Params.m_Y}, {Params.m_W, Params.m_H}, {Params.m_U0, Params.m_V0}, {Params.m_U1, Params.m_V1},
		Inset, CornerAmount, Params.m_EdgeFeather, Params.m_CornerSeam, Params.m_EdgeFeatherCentered, CornerCurve, Mask, Pattern};
	if(Cache)
	{
		for(const auto &Entry : m_aEntries)
			if(Entry.m_Count && Entry.m_Key == Key)
				return {{Entry.m_pVertices.get(), Entry.m_Count}, Entry.m_Pattern};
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

	const float CapsuleMinHalf = std::min(Params.m_W, Params.m_H) * 0.5f;
	const bool SeamCapsule = Params.m_CornerSeam > 0.001f && Inset >= CapsuleMinHalf * 0.9f &&
				 std::max(Params.m_W, Params.m_H) * 0.5f > CapsuleMinHalf * 1.2f;
	const bool SeamContour = Mask == IGraphics::CORNER_ALL && Inset > 0.0f && SeamCapsule;
	if(SeamContour)
	{
		// 丝滑/苹果胶囊的肩部与正圆端头不同，掩码必须沿同一轮廓展开；
		// 采样 SDF 边界并按外法线生成居中/内向羽化环带，避免端头肩部漏出模糊。
		// 投影与顶部渐变也走这条路径，轮廓顶点本身由 WritePoints 做投影/明暗插值。
		const float MinDim = std::min(Params.m_W, Params.m_H);
		const float Edge = Params.m_EdgeFeather > 0.0f ? (Params.m_EdgeFeatherCentered ? std::min({Params.m_EdgeFeather, Inset * 2.0f, MinDim}) : std::min(Params.m_EdgeFeather, Inset)) : 0.0f;
		const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
		const float InsetAmount = Edge - Outset;
		const vec2 HalfSize(Params.m_W * 0.5f, Params.m_H * 0.5f);
		const bool Horizontal = Params.m_W >= Params.m_H;
		std::array<vec2, CAPSULE_SEAM_MAX_CONTOUR_POINTS> Contour{};
		const int ContourCount = QmBuildCapsuleSeamContour(HalfSize, Inset, Params.m_CornerSeam, Horizontal, Contour);
		const vec2 WorldCenter(Params.m_X + HalfSize.x, Params.m_Y + HalfSize.y);
		const float Eps = std::max(0.001f, Inset * 0.001f);
		const auto SdfAt = [&](const vec2 &Point) { return QmCapsuleSeamSdf(Point, HalfSize, Inset, Params.m_CornerSeam); };
		Pattern = Capsule(ContourCount, Edge > 0.0f);
		if(Pattern == EPattern::COUNT)
			return {};
		AddPoint(WorldCenter);
		for(int i = 0; i < ContourCount; ++i)
		{
			const vec2 Point = Contour[i];
			const float GX = (SdfAt(Point + vec2(Eps, 0.0f)) - SdfAt(Point - vec2(Eps, 0.0f))) / (2.0f * Eps);
			const float GY = (SdfAt(Point + vec2(0.0f, Eps)) - SdfAt(Point - vec2(0.0f, Eps))) / (2.0f * Eps);
			vec2 Normal(GX, GY);
			const float Len = std::sqrt(Normal.x * Normal.x + Normal.y * Normal.y);
			if(Len > 0.00001f)
				Normal = Normal / Len;
			else
				Normal = vec2(0.0f, 1.0f);
			const vec2 WorldPoint = WorldCenter + Point;
			if(Edge > 0.0f)
				AddPoint(WorldPoint + Normal * Outset, true);
			AddPoint(WorldPoint - Normal * InsetAmount);
		}
	}
	else if(Feather)
	{
		// 横向切片共用端点，边缘和内部纹理一起变形。外圈顶点插值覆盖率。
		// 居中羽化：外轮廓外扩 Edge/2、内轮廓内缩 Edge/2，使边界处覆盖率为 50%，
		// 与 SDF 抗锯齿口径一致；默认仍只向矩形内部羽化，供“从外向内淡出”的调用方使用。
		const float Edge = Params.m_EdgeFeatherCentered ? std::min(Params.m_EdgeFeather, Inset * 2.0f) : std::min(Params.m_EdgeFeather, Inset);
		const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
		const float OuterRadius = Inset + Outset;
		const float InnerRadius = std::max(0.0f, Inset - (Edge - Outset));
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
			return SRow{Left + vec2(-X, Y) * InnerRadius, Right + vec2(X, Y) * InnerRadius,
				Left + vec2(-X, Y) * OuterRadius, Right + vec2(X, Y) * OuterRadius};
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
		const auto FillRounded = [&](float X, float Y, float W, float H, float Radius) {
			// 每角只写一次中心和弧线采样点，索引表恢复原来的交替绘制次序。
			std::array<vec2, SEGMENTS + 1> aCorner;
			for(unsigned i = 0; i <= SEGMENTS; ++i)
				RoundedCornerCurveDirection(CornerCurve, CornerAmount, i, SEGMENTS, aCorner[i].x, aCorner[i].y);
			const float Right = X + W - Radius;
			const float Bottom = Y + H - Radius;
			if(Mask & IGraphics::CORNER_TL)
			{
				AddPoint({X + Radius, Y + Radius});
				for(vec2 Dir : aCorner)
					AddPoint({X + (1.0f - Dir.x) * Radius, Y + (1.0f - Dir.y) * Radius});
			}
			if(Mask & IGraphics::CORNER_TR)
			{
				AddPoint({Right, Y + Radius});
				for(vec2 Dir : aCorner)
					AddPoint({Right + Dir.x * Radius, Y + (1.0f - Dir.y) * Radius});
			}
			if(Mask & IGraphics::CORNER_BL)
			{
				AddPoint({X + Radius, Bottom});
				for(vec2 Dir : aCorner)
					AddPoint({X + (1.0f - Dir.x) * Radius, Bottom + Dir.y * Radius});
			}
			if(Mask & IGraphics::CORNER_BR)
			{
				AddPoint({Right, Bottom});
				for(vec2 Dir : aCorner)
					AddPoint({Right + Dir.x * Radius, Bottom + Dir.y * Radius});
			}

			// 掩码是硬边几何：内部用五块互不重叠的四边形铺满（中心 + 上下左右四条边带），
			// 每块都用上面同一个 Radius 算边，因此与四角扇形共用同一条边界，不会差出缝。
			// 不能用「两条覆盖整高/整宽、互相重叠 1 像素」的写法：那样交集处会把同一块
			// 模糊底合成两次。胶囊的短边正好是两倍圆角，交集就是横贯垂直中线的一条窄带，
			// 合成 alpha 不是 1 时（模糊纹理带透明度）会显出一条亮/暗横条。
			AddRect(
				vec2(X + Radius, Y + Radius),
				vec2(X + W - Radius, Y + Radius),
				vec2(X + W - Radius, Y + H - Radius),
				vec2(X + Radius, Y + H - Radius));
			AddRect(
				vec2(X + Radius, Y),
				vec2(X + W - Radius, Y),
				vec2(X + W - Radius, Y + Radius),
				vec2(X + Radius, Y + Radius));
			AddRect(
				vec2(X + Radius, Y + H - Radius),
				vec2(X + W - Radius, Y + H - Radius),
				vec2(X + W - Radius, Y + H),
				vec2(X + Radius, Y + H));
			AddRect(
				vec2(X, Y + Radius),
				vec2(X + Radius, Y + Radius),
				vec2(X + Radius, Y + H - Radius),
				vec2(X, Y + H - Radius));
			AddRect(
				vec2(X + W - Radius, Y + Radius),
				vec2(X + W, Y + Radius),
				vec2(X + W, Y + H - Radius),
				vec2(X + W - Radius, Y + H - Radius));
			if(!(Mask & IGraphics::CORNER_TL))
				AddRect(vec2(X, Y), vec2(X + Radius, Y), vec2(X + Radius, Y + Radius), vec2(X, Y + Radius));
			if(!(Mask & IGraphics::CORNER_TR))
				AddRect(vec2(X + W - Radius, Y), vec2(X + W, Y), vec2(X + W, Y + Radius), vec2(X + W - Radius, Y + Radius));
			if(!(Mask & IGraphics::CORNER_BL))
				AddRect(vec2(X, Y + H - Radius), vec2(X + Radius, Y + H - Radius), vec2(X + Radius, Y + H), vec2(X, Y + H));
			if(!(Mask & IGraphics::CORNER_BR))
				AddRect(vec2(X + W - Radius, Y + H - Radius), vec2(X + W, Y + H - Radius), vec2(X + W, Y + H), vec2(X + W - Radius, Y + H));
		};
		if(!PartialFeather)
			FillRounded(Params.m_X, Params.m_Y, Params.m_W, Params.m_H, Inset);
		else
		{
			// 部分圆角同样需要羽化：外轮廓与内缩轮廓之间铺一圈透明到不透明的边带，
			// 再填满内缩后的圆角矩形。居中羽化时外轮廓外扩、内轮廓内缩各半，直边与方角
			// 由四条边带直接围成，圆角由圆弧带补上。
			const float X = Params.m_X, Y = Params.m_Y, W = Params.m_W, H = Params.m_H;
			const float MinDim = std::min(W, H);
			const float Edge = Params.m_EdgeFeatherCentered ? std::min({Params.m_EdgeFeather, Inset * 2.0f, MinDim}) : std::min(Params.m_EdgeFeather, Inset);
			const float Outset = Params.m_EdgeFeatherCentered ? Edge * 0.5f : 0.0f;
			const float InsetAmount = Edge - Outset;
			const float OuterRadius = Inset + Outset;
			const float InnerRadius = std::max(0.0f, Inset - InsetAmount);
			const float OX = X - Outset, OY = Y - Outset, OW = W + Outset * 2.0f, OH = H + Outset * 2.0f;
			const float IX = X + InsetAmount, IY = Y + InsetAmount, IW = std::max(0.0f, W - InsetAmount * 2.0f), IH = std::max(0.0f, H - InsetAmount * 2.0f);
			const bool RoundTL = (Mask & IGraphics::CORNER_TL) != 0;
			const bool RoundTR = (Mask & IGraphics::CORNER_TR) != 0;
			const bool RoundBL = (Mask & IGraphics::CORNER_BL) != 0;
			const bool RoundBR = (Mask & IGraphics::CORNER_BR) != 0;

			const auto ArcPoint = [&](bool Top, bool Left, float Radius, int Sample) {
				float DirectionX, DirectionY;
				RoundedCornerCurveDirection(CornerCurve, CornerAmount, Sample, CORNER_ROWS, DirectionX, DirectionY);
				const vec2 Center(Left ? X + Inset : X + W - Inset, Top ? Y + Inset : Y + H - Inset);
				return Center + vec2((Left ? -1.0f : 1.0f) * DirectionX * Radius, (Top ? -1.0f : 1.0f) * DirectionY * Radius);
			};
			const auto AddCornerArc = [&](bool Top, bool Left) {
				for(int i = 0; i <= CORNER_ROWS; ++i)
				{
					AddPoint(ArcPoint(Top, Left, OuterRadius, i), true);
					AddPoint(ArcPoint(Top, Left, InnerRadius, i));
				}
			};
			if(RoundTL)
				AddCornerArc(true, true);
			if(RoundTR)
				AddCornerArc(true, false);
			if(RoundBL)
				AddCornerArc(false, true);
			if(RoundBR)
				AddCornerArc(false, false);

			// 边带：圆角处端点取角心，方角处外/内轮廓端点各自落到矩形边界。
			const float OuterTopLeftX = RoundTL ? X + Inset : OX;
			const float OuterTopRightX = RoundTR ? X + W - Inset : OX + OW;
			const float InnerTopLeftX = RoundTL ? X + Inset : IX;
			const float InnerTopRightX = RoundTR ? X + W - Inset : IX + IW;
			const float OuterBottomLeftX = RoundBL ? X + Inset : OX;
			const float OuterBottomRightX = RoundBR ? X + W - Inset : OX + OW;
			const float InnerBottomLeftX = RoundBL ? X + Inset : IX;
			const float InnerBottomRightX = RoundBR ? X + W - Inset : IX + IW;
			const float OuterLeftTopY = RoundTL ? Y + Inset : OY;
			const float OuterLeftBottomY = RoundBL ? Y + H - Inset : OY + OH;
			const float InnerLeftTopY = RoundTL ? Y + Inset : IY;
			const float InnerLeftBottomY = RoundBL ? Y + H - Inset : IY + IH;
			const float OuterRightTopY = RoundTR ? Y + Inset : OY;
			const float OuterRightBottomY = RoundBR ? Y + H - Inset : OY + OH;
			const float InnerRightTopY = RoundTR ? Y + Inset : IY;
			const float InnerRightBottomY = RoundBR ? Y + H - Inset : IY + IH;

			const auto AddBand = [&](vec2 Outer0, vec2 Outer1, vec2 Inner1, vec2 Inner0) {
				AddPoint(Outer0, true);
				AddPoint(Outer1, true);
				AddPoint(Inner1);
				AddPoint(Inner0);
			};
			AddBand(vec2(OuterTopLeftX, OY), vec2(OuterTopRightX, OY), vec2(InnerTopRightX, IY), vec2(InnerTopLeftX, IY));
			AddBand(vec2(OuterBottomLeftX, OY + OH), vec2(OuterBottomRightX, OY + OH),
				vec2(InnerBottomRightX, IY + IH), vec2(InnerBottomLeftX, IY + IH));
			AddBand(vec2(OX, OuterLeftTopY), vec2(OX, OuterLeftBottomY),
				vec2(IX, InnerLeftBottomY), vec2(IX, InnerLeftTopY));
			AddBand(vec2(OX + OW, OuterRightTopY), vec2(OX + OW, OuterRightBottomY),
				vec2(IX + IW, InnerRightBottomY), vec2(IX + IW, InnerRightTopY));

			FillRounded(IX, IY, IW, IH, InnerRadius);
		}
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
		Entry.m_Pattern = Pattern;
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
