/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_UISURFACE_H
#define GAME_CLIENT_QMUI_UISURFACE_H

#include "UiContext.h"

#include <base/color.h>

#include <engine/client/rounded_rect_geometry.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>

class CUi;
struct SQmColorGradient;

// 圆角强度按档位分开存：每档一个配置，切档时各自记住自己的值。
// 同一元素的所有绘制分支必须取同一个值，否则填充、边框、照片会各自圆角不同。
inline int *QmCornerSmoothingForCurve(const int Curve)
{
	switch(Curve)
	{
	case ROUNDED_CORNER_CURVE_SUPERELLIPSE: return &g_Config.m_QmUiCornerSmoothingSquircle;
	case ROUNDED_CORNER_CURVE_CONIC: return &g_Config.m_QmUiCornerSmoothingConic;
	case ROUNDED_CORNER_CURVE_APPLE: return &g_Config.m_QmUiCornerSmoothingApple;
	default: return &g_Config.m_QmUiCornerSmoothing;
	}
}

inline float QmEffectiveCornerSmoothing()
{
	return std::clamp((float)*QmCornerSmoothingForCurve(g_Config.m_QmUiCornerCurve) / 100.0f, 0.0f, 1.0f);
}

inline float QmEffectiveCapsuleSeam()
{
	switch(g_Config.m_QmUiCapsuleStyle)
	{
	case 1: return 0.5f;
	case 2: return 1.0f + std::clamp(g_Config.m_QmUiCapsuleAppleStrength / 100.0f, 0.0f, 1.0f);
	default: return 0.0f;
	}
}

// 普通 UI 圆角必须走 DrawRoundedSurface / CUIRect::Draw 公共路径。
// 旧直绘路径仅允许用于高频 HUD/聊天/名牌/观战/统计板渲染。
// 圆角边缘覆盖率过渡带宽度（物理像素）：线性近似 SDF smoothstep 的等效宽度，
// 且保证像素中心落在过渡带内满覆盖区域，避免贴边行缺模糊。
inline constexpr float ROUNDED_SURFACE_EDGE_FEATHER = 0.75f;
struct SRoundedSurfaceParams
{
	float m_Radius = 0.0f;
	float m_BorderWidth = 0.0f;
	// 未显式给像素尺寸时按当前屏幕映射求物理像素大小；0.0001f 只作为最终下限兜底。
	float m_PixelSize = 0.0f;
	int m_Corners = IGraphics::CORNER_ALL;
	// SDF 边框默认取单色 BorderColor；置位后边框改为沿用填充的渐变，
	// 用于彩虹描边这类需要沿边框逐像素取色的效果。几何回退路径忽略此项。
	bool m_BorderUsesGradient = false;
	// 只画边框、丢弃填充：渐变描边（彩虹光环）需要它，否则渐变会把内部整片染色。
	bool m_BorderOnly = false;
	// 边框沿带宽的羽化指数：0 为实心边框，越大越向外淡出。
	// 辉光类描边（彩虹光环）靠它把多层叠成渐变，而不是三道硬边。
	float m_BorderFalloff = 0.0f;
	// 形状外扩像素：整块形状按距离场向外偏移，而不是「矩形外扩 + 半径加一」。
	// 叠层（阴影 / 描边 / 填充）只有靠它才是同一条曲线的等距外扩，换成连续曲率后不会错位。
	float m_ShapeExpand = 0.0f;
	// 连续缩放的表面保留小数几何；抗锯齿仍使用真实物理像素大小。
	bool m_AlignToPixel = true;
	vec4 m_CornerRadiusScale{1.0f, 1.0f, 1.0f, 1.0f};
};

struct SRoundedSurfacePlan
{
	CUIRect m_Rect{};
	float m_Radius = 0.0f;
	float m_BorderWidth = 0.0f;
	float m_PixelSize = 0.0001f;
	vec4 m_CornerRadii{};
	vec4 m_CornerRadiusScale{1.0f, 1.0f, 1.0f, 1.0f};
	float m_CornerRadiusOffset = 0.0f;
	// 形状外扩：m_Rect 已经按它向外放大，着色器再用同一个值把形状本身外扩。
	float m_Expand = 0.0f;
	bool m_UseSdf = false;
};

// 半径是形状的唯一来源：只要调用点给了非零半径，就按四角全圆处理。
// 历史上「Corners 位掩码」是引擎四角接口的遗留，传 CORNER_NONE 会把圆角清零画出方块，
// 而传半径的调用点显然不是要方块，所以这里把这两个信号统一掉。
inline int ResolveRoundedSurfaceCorners(const float Radius, const int Corners)
{
	if(Radius > 0.0f && Corners == IGraphics::CORNER_NONE)
		return IGraphics::CORNER_ALL;
	return Corners;
}

inline vec4 ResolveRoundedSurfaceCornerRadii(const float Radius, const int Corners)
{
	return vec4(
		Corners & IGraphics::CORNER_TL ? Radius : 0.0f,
		Corners & IGraphics::CORNER_TR ? Radius : 0.0f,
		Corners & IGraphics::CORNER_BR ? Radius : 0.0f,
		Corners & IGraphics::CORNER_BL ? Radius : 0.0f);
}

inline SRoundedSurfacePlan ResolveRoundedSurfacePlan(const CUIRect &Rect, const SRoundedSurfaceParams &Params, const bool HasSdf)
{
	SRoundedSurfacePlan Plan;
	Plan.m_PixelSize = std::max(Params.m_PixelSize, 0.0001f);
	const SRoundedRectGeometry Geometry = ResolveRoundedRectGeometry(Rect.x, Rect.y, Rect.w, Rect.h, Params.m_Radius, Params.m_AlignToPixel ? Plan.m_PixelSize : 0.0f);
	Plan.m_Rect = {Geometry.m_X, Geometry.m_Y, Geometry.m_W, Geometry.m_H};
	Plan.m_Radius = Geometry.m_Rounding;
	const auto AlignToPixel = [](const float Value, const float Size) {
		return Size > 0.0f ? std::round(Value / Size) * Size : Value;
	};
	Plan.m_Expand = std::max(Params.m_ShapeExpand, 0.0f);
	// 外扩描边的带宽用逻辑尺寸，单独吸附带宽会让内缘偏离外壳。
	const bool ExpandedSdfBorder = HasSdf && Params.m_BorderOnly && Plan.m_Expand > 0.0f;
	const float BorderWidth = ExpandedSdfBorder ? Params.m_BorderWidth : AlignToPixel(Params.m_BorderWidth, Plan.m_PixelSize);
	const float HalfShortSide = std::min(Plan.m_Rect.w, Plan.m_Rect.h) * 0.5f;
	const float MaxBorderWidth = std::max(0.0f, HalfShortSide + (ExpandedSdfBorder ? Plan.m_Expand : 0.0f));
	Plan.m_BorderWidth = std::clamp(BorderWidth, 0.0f, MaxBorderWidth);
	if(Plan.m_Expand > 0.0f)
	{
		Plan.m_Rect.x -= Plan.m_Expand;
		Plan.m_Rect.y -= Plan.m_Expand;
		Plan.m_Rect.w += Plan.m_Expand * 2.0f;
		Plan.m_Rect.h += Plan.m_Expand * 2.0f;
	}
	Plan.m_CornerRadiusScale = Params.m_CornerRadiusScale;
	Plan.m_CornerRadii = ResolveRoundedSurfaceCornerRadii(Plan.m_Radius, ResolveRoundedSurfaceCorners(Params.m_Radius, Params.m_Corners)) * Plan.m_CornerRadiusScale;
	Plan.m_UseSdf = HasSdf && Plan.m_Rect.w > 0.0f && Plan.m_Rect.h > 0.0f;
	return Plan;
}

inline constexpr int ROUNDED_SURFACE_CORNER_SEGMENTS = 24;
inline constexpr int ROUNDED_SURFACE_OUTLINE_POINTS = 4 * (ROUNDED_SURFACE_CORNER_SEGMENTS + 1);

// 无 SDF 时的曲线轮廓。轮廓按「左上 → 右上 → 右下 → 左下」顺序取点，
// 每个角严格复用 SDF 的曲线采样；直边由相邻角点自然连成。
// 不分配内存，供填充扇、边框环带、行为测试和基准共用。
inline std::array<vec2, ROUNDED_SURFACE_OUTLINE_POINTS> ResolveRoundedSurfaceOutline(const SRoundedSurfacePlan &Plan, int Corners,
	int Curve, float Smoothing, float Seam)
{
	std::array<vec2, ROUNDED_SURFACE_OUTLINE_POINTS> aOutline{};
	const float aScales[] = {Plan.m_CornerRadiusScale.x, Plan.m_CornerRadiusScale.y, Plan.m_CornerRadiusScale.z, Plan.m_CornerRadiusScale.w};
	const int aCornerFlags[] = {IGraphics::CORNER_TL, IGraphics::CORNER_TR, IGraphics::CORNER_BR, IGraphics::CORNER_BL};
	// 同一条轮廓的曲线和段数固定，只有生效强度变化时才需要重新采样方向。
	std::array<vec2, ROUNDED_SURFACE_CORNER_SEGMENTS + 1> aDirections;
	float SampledAmount = -1.0f;
	for(int Corner = 0; Corner < 4; ++Corner)
	{
		const bool Right = Corner == 1 || Corner == 2;
		const bool Bottom = Corner >= 2;
		const float ScaledRadius = Plan.m_Radius * aScales[Corner];
		const SRoundedCornerShape Shape = ResolveRoundedCornerShape(
			aScales[Corner] > 0.0f ? std::max(0.0f, ScaledRadius + Plan.m_CornerRadiusOffset) : 0.0f,
			Plan.m_Rect.w, Plan.m_Rect.h, Smoothing, Curve, Seam);
		const float Radius = Corners & aCornerFlags[Corner] ? Shape.m_Radius : 0.0f;
		const vec2 Center(Plan.m_Rect.x + (Right ? Plan.m_Rect.w - Radius : Radius),
			Plan.m_Rect.y + (Bottom ? Plan.m_Rect.h - Radius : Radius));
		if(Radius == 0.0f)
		{
			std::fill_n(aOutline.begin() + Corner * (ROUNDED_SURFACE_CORNER_SEGMENTS + 1), aDirections.size(), Center);
			continue;
		}
		if(Shape.m_Amount != SampledAmount)
		{
			for(int i = 0; i <= ROUNDED_SURFACE_CORNER_SEGMENTS; ++i)
				RoundedCornerCurveDirection(Curve, Shape.m_Amount, i, ROUNDED_SURFACE_CORNER_SEGMENTS, aDirections[i].x, aDirections[i].y);
			SampledAmount = Shape.m_Amount;
		}
		for(int i = 0; i <= ROUNDED_SURFACE_CORNER_SEGMENTS; ++i)
		{
			// 采样器按「上边切点 → 侧边切点」参数化；两侧角在顺时针轮廓里要反向取点。
			const int Sample = Corner == 0 || Corner == 2 ? ROUNDED_SURFACE_CORNER_SEGMENTS - i : i;
			const float X = aDirections[Sample].x;
			const float Y = aDirections[Sample].y;
			const vec2 Direction = Corner == 0 ? vec2(-Y, -X) : Corner == 1 ? vec2(Y, -X) :
								    Corner == 2         ? vec2(Y, X) :
											  vec2(-Y, X);
			aOutline[Corner * (ROUNDED_SURFACE_CORNER_SEGMENTS + 1) + i] = Center + Direction * Radius;
		}
	}
	return aOutline;
}

// 固定大小环带网格，不分配内存；供几何回退、行为测试和基准共用。
inline std::array<IGraphics::CFreeformItem, ROUNDED_SURFACE_OUTLINE_POINTS> ResolveRoundedSurfaceBorderMesh(
	const SRoundedSurfacePlan &Plan, int Corners, int Curve = ROUNDED_CORNER_CURVE_CLASSIC,
	float Smoothing = 0.0f, float Seam = 0.0f)
{
	const auto aOuter = ResolveRoundedSurfaceOutline(Plan, Corners, Curve, Smoothing, Seam);
	SRoundedSurfacePlan InnerPlan = Plan;
	InnerPlan.m_Rect.x += Plan.m_BorderWidth;
	InnerPlan.m_Rect.y += Plan.m_BorderWidth;
	InnerPlan.m_Rect.w = std::max(0.0f, Plan.m_Rect.w - 2.0f * Plan.m_BorderWidth);
	InnerPlan.m_Rect.h = std::max(0.0f, Plan.m_Rect.h - 2.0f * Plan.m_BorderWidth);
	InnerPlan.m_CornerRadiusOffset -= Plan.m_BorderWidth;
	const auto aInner = Plan.m_BorderWidth == 0.0f ? aOuter : ResolveRoundedSurfaceOutline(InnerPlan, Corners, Curve, Smoothing, Seam);
	std::array<IGraphics::CFreeformItem, ROUNDED_SURFACE_OUTLINE_POINTS> aMesh;
	for(size_t i = 0; i < aMesh.size(); ++i)
	{
		const size_t Next = (i + 1) % aMesh.size();
		aMesh[i] = IGraphics::CFreeformItem(aOuter[i], aOuter[Next], aInner[i], aInner[Next]);
	}
	return aMesh;
}
// 圆角图片：图片直接作为圆角 SDF 的填充被采样，四角由圆角覆盖度真实裁掉。
// 启用缩放/平移时（UV 变换），只在设备支持纹理圆角时才会保留圆角；
// 否则由调用方自行提供预烘焙圆角的备用贴图（见 CUiEffects 的照片卡）。
struct SRoundedImageParams
{
	IGraphics::CTextureHandle m_Texture{};
	// 图片在圆角矩形内的 UV 变换：UV = 逻辑点 * m_UVScale + m_UVOffset。
	// 默认 (1,1)/0 表示图片正好铺满矩形。
	vec2 m_UVScale{1.0f, 1.0f};
	vec2 m_UVOffset{0.0f, 0.0f};
	float m_Alpha = 1.0f;
};

bool DrawRoundedGradientSurface(IGraphics *pGraphics, const CUIRect &Rect, const SQmColorGradient &Gradient, float Alpha, const ColorRGBA &Border, const SRoundedSurfaceParams &Params);

// 光晕：沿同一圆角形状向外铺开的一条衰减带。
// 走 SDF 的「只描边 + 带宽羽化」：带宽内按幂次连续淡出，才是一团晕；叠几道窄环
// 在带宽较宽时会看到彼此的分界。形状外扩用距离场（m_ShapeExpand）而不是「矩形放大
// 加半径加宽」，换圆角曲线档位时才是同一条曲线的等距外扩。
struct SRoundedGlowParams
{
	// 必须与控件外壳同档：光晕和外壳错开半档就会在胶囊端头露出月牙。
	float m_Radius = 0.0f;
	// 光晕宽度（逻辑像素），从外壳边缘向外量。
	float m_Spread = 0.0f;
	// 带宽内的衰减指数；<= 0 时按 1 处理（线性淡出）。
	float m_Falloff = 1.0f;
	int m_Corners = IGraphics::CORNER_ALL;
	float m_PixelSize = 0.0f;
};

// Color 的 alpha 就是外壳边缘处的强度，向外逐渐衰减到 0。
// 设备不支持圆角 SDF 时退化为几道窄环（见实现注释），只是近似，不是同一条衰减带。
bool DrawRoundedSurfaceGlow(IGraphics *pGraphics, const CUIRect &Rect, const ColorRGBA &Color, const SRoundedGlowParams &Params);
bool DrawRoundedSurfaceGlow(CUi *pUi, const CUIRect &Rect, const ColorRGBA &Color, const SRoundedGlowParams &Params);
bool DrawRoundedSurfaceGlow(const IUiContext &Ctx, const CUIRect &Rect, const ColorRGBA &Color, const SRoundedGlowParams &Params);
// 圆角图片的 UV 变换：把「矩形内局部像素坐标 → 图片 UV」的仿射折算进 SDF 参数。
// 抽成纯函数，渲染与单元测试共用同一套换算，避免两边各写一份。
// 语义：UV = 局部像素坐标 * UVScale + UVOffset；着色器里的 Point 以矩形中心为原点，
// 因此这里补回半宽/半高。TextureParams1.y 是整张图片的透明度，默认 1（不透明），
// 调用方按淡入淡出需要覆盖（见 DrawRoundedImage 的 Image.m_Alpha）。
inline void ResolveRoundedImageUV(const float RectWidth, const float RectHeight, const vec2 &UVScale, const vec2 &UVOffset, vec4 &TextureParams0, vec4 &TextureParams1)
{
	TextureParams0 = vec4(1.0f, UVScale.x, UVScale.y, UVOffset.x + RectWidth * 0.5f * UVScale.x);
	TextureParams1 = vec4(UVOffset.y + RectHeight * 0.5f * UVScale.y, 1.0f, 0.0f, 0.0f);
}

bool DrawRoundedImage(IGraphics *pGraphics, const CUIRect &Rect, const SRoundedImageParams &Image, const ColorRGBA &Border, const SRoundedSurfaceParams &Params);
bool DrawRoundedSurface(IGraphics *pGraphics, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, const SRoundedSurfaceParams &Params);
// 需要形状外扩等完整参数时走参数重载，保留曲线与描边的统一语义。
bool DrawRoundedSurface(CUi *pUi, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, float Radius, float BorderWidth = 0.0f, int Corners = IGraphics::CORNER_ALL, bool AlignToPixel = true);
bool DrawRoundedSurface(CUi *pUi, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, const SRoundedSurfaceParams &Params);
bool DrawRoundedSurface(const IUiContext &Ctx, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, const SRoundedSurfaceParams &Params);
bool DrawRoundedImage(CUi *pUi, const CUIRect &Rect, const SRoundedImageParams &Image, const ColorRGBA &Border, float Radius, float BorderWidth = 0.0f);
bool DrawRoundedSurface(const IUiContext &Ctx, const CUIRect &Rect, const ColorRGBA &Fill, const ColorRGBA &Border, float Radius, float BorderWidth = 0.0f, int Corners = IGraphics::CORNER_ALL, bool AlignToPixel = true);

#endif
