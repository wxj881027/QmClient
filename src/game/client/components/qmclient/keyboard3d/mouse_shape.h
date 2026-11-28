#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H

#include "math3d.h"

#include <algorithm>
#include <cmath>

// 鼠标外形唯一来源：一只通用的、不带品牌特征的「公模」右手鼠标。
//
// 3D 键盘旁边的实体鼠标（model.cpp）与设置页顶视示意图（bind_mouse_diagram.cpp）
// 的比例都从这里取，两处不再各写一套宽度/高度曲线。上一轮两边分别维护，结果 3D
// 版本变成「尾部比腰部还宽」的梨形，和示意图完全不是同一只鼠标。
//
// 坐标约定（长度归一化为 1，调用方乘自己的 MouseLen）：
//   T  0 = 鼻尖（前），1 = 尾端（后）
//   U  -1 = 左侧，+1 = 右侧，|U| <= 1 落在轮廓内
//   Y  0 = 桌面，向上为正
//   Z  -0.5 = 鼻尖，+0.5 = 尾端
namespace qm_mouse_shape
{
	inline constexpr float PI = 3.14159265f;

	// ---- 平面轮廓 ----
	// 最宽点（腰线）在 BELLY_T，向前收成圆钝的鼻头，向后收成明显窄于腰线的钝尾。
	// 尾部必须窄于腰部：这是公模鼠标和「梨形」的分界，也是实机反馈
	// 「后边变肥了」的直接原因。
	inline constexpr float NOSE_T = 0.28f;
	inline constexpr float BELLY_T = 0.58f;
	inline constexpr float TAIL_SHOULDER_T = 0.80f;
	inline constexpr float HALF_W_NOSE = 0.216f;
	inline constexpr float HALF_W_BELLY = 0.272f;
	inline constexpr float HALF_W_TAIL = 0.206f;
	// 两端保底半宽（占该端峰值半宽的比例）：椭圆弧在端点本身是零宽，曲面包边会在
	// 那里退化成三角扇（低角度看就是壳体下沿垂出来的一根刺）。
	inline constexpr float TIP_FLOOR = 0.34f;

	// ---- 高度轮廓 ----
	inline constexpr float SPINE_PEAK = 0.300f;
	inline constexpr float SPINE_NOSE = 0.062f;
	inline constexpr float SPINE_TAIL = 0.064f;
	inline constexpr float EDGE_NOSE = 0.052f;
	inline constexpr float EDGE_BELLY = 0.085f;
	inline constexpr float EDGE_TAIL = 0.054f;

	// ---- 按键板 / 滚轮槽（顶视布局，3D 微动板与示意图共用同一组比例）----
	inline constexpr float BUTTON_FRONT_T = 0.028f;
	inline constexpr float BUTTON_BACK_T = 0.372f;
	inline constexpr float BUTTON_OUTER_U = 0.985f;
	inline constexpr float BUTTON_INNER_U = 0.165f;
	inline constexpr float BUTTON_SPLIT_U = 0.180f;
	inline constexpr float WHEEL_CENTER_T = 0.175f;
	inline constexpr float WHEEL_RADIUS = 0.054f;
	inline constexpr float WHEEL_WIDTH = 0.042f;

	// 长宽比：宽度 / 长度。示意图按它定本体框，3D 按它定俯视尺寸。
	inline constexpr float WIDTH_ASPECT = 2.0f * HALF_W_BELLY;

	inline float ClampT(const float T)
	{
		return std::clamp(T, 0.0f, 1.0f);
	}

	// 椭圆弧截面：S = 0 在端点、S = 1 在切口。sqrt(1-(1-S)^2) 的切线与轴线垂直，
	// 宽度在极短距离内就涨到可观值，侧影是圆钝头而不是尖角。
	inline float ArcHalfWidth(const float S, const float Peak)
	{
		const float Back = 1.0f - std::clamp(S, 0.0f, 1.0f);
		const float Ellipse = std::sqrt(std::max(0.0f, 1.0f - Back * Back));
		return Peak * std::max(Ellipse, TIP_FLOOR);
	}

	inline float HalfWidth(const float T)
	{
		const float Ct = ClampT(T);
		if(Ct < NOSE_T)
			return ArcHalfWidth(Ct / NOSE_T, HALF_W_NOSE);
		if(Ct < BELLY_T)
		{
			const float Ease = 0.5f - 0.5f * std::cos((Ct - NOSE_T) / (BELLY_T - NOSE_T) * PI);
			return HALF_W_NOSE + (HALF_W_BELLY - HALF_W_NOSE) * Ease;
		}
		if(Ct < TAIL_SHOULDER_T)
		{
			const float Ease = 0.5f - 0.5f * std::cos((Ct - BELLY_T) / (TAIL_SHOULDER_T - BELLY_T) * PI);
			return HALF_W_BELLY - (HALF_W_BELLY - HALF_W_TAIL) * Ease;
		}
		return ArcHalfWidth((1.0f - Ct) / (1.0f - TAIL_SHOULDER_T), HALF_W_TAIL);
	}

	// 平面轮廓的半宽变化率。侧壁法线要用它，才能得到连续法线；用相邻段差估法线
	// 会在每段接缝处翻面，低角度看就是一排明暗交替的三角。
	inline float HalfWidthSlope(const float T)
	{
		constexpr float Eps = 1.0f / 512.0f;
		const float T0 = ClampT(T - Eps);
		const float T1 = ClampT(T + Eps);
		if(T1 - T0 < 1e-6f)
			return 0.0f;
		return (HalfWidth(T1) - HalfWidth(T0)) / (T1 - T0);
	}

	// 侧壁外法线（XZ 平面，已归一化）。U = +1 侧朝 +X，U = -1 侧朝 -X。
	inline vec2 SideNormalXZ(const float T, const float U)
	{
		const float Slope = HalfWidthSlope(T);
		const float Sign = U < 0.0f ? -1.0f : 1.0f;
		vec2 Normal(Sign, -Slope);
		const float Len = std::sqrt(Normal.x * Normal.x + Normal.y * Normal.y);
		if(Len <= 1e-6f)
			return vec2(Sign, 0.0f);
		return vec2(Normal.x / Len, Normal.y / Len);
	}

	inline float SpineHeight(const float T)
	{
		const float Ct = ClampT(T);
		if(Ct < 0.56f)
		{
			const float S = Ct / 0.56f;
			const float Rise = std::sin(S * PI * 0.5f) * (0.70f + 0.30f * S);
			return SPINE_NOSE + (SPINE_PEAK - SPINE_NOSE) * Rise;
		}
		const float S = (Ct - 0.56f) / 0.44f;
		return SPINE_PEAK - (SPINE_PEAK - SPINE_TAIL) * (1.0f - std::cos(S * PI * 0.5f));
	}

	inline float EdgeHeight(const float T)
	{
		const float Ct = ClampT(T);
		const float Bell = std::sin(Ct * PI);
		const float Base = EDGE_NOSE + (EDGE_TAIL - EDGE_NOSE) * Ct;
		return Base + (EDGE_BELLY - 0.5f * (EDGE_NOSE + EDGE_TAIL)) * Bell;
	}

	// 顶面某点。Grooves = false 时忽略按键分缝与滚轮槽的凹陷（给内衬/包边用）。
	inline vec3 SurfacePoint(const float T, const float U, const bool Grooves = true)
	{
		const float Hw = HalfWidth(T);
		const float Z = ClampT(T) - 0.5f;
		const float Spine = SpineHeight(T);
		const float Edge = EdgeHeight(T);
		const float AbsU = std::min(1.0f, std::abs(U));
		const float Crown = std::max(0.0f, 1.0f - std::pow(AbsU, 2.35f));
		float OffsetY = 0.0f;
		if(Grooves)
		{
			// 按键板与掌托之间的浅槽。深度按「归一化长度」给：调用方乘 MouseLen 后
			// 与真实比例的 1~2mm 浅缝一致，不会因为缩放变成一道深沟。
			const float GrooveZ = std::sin(std::clamp((T - 0.04f) / 0.32f, 0.0f, 1.0f) * PI);
			const float GrooveU = std::exp(-std::pow((AbsU - 0.52f) / 0.25f, 2.0f));
			OffsetY -= 0.0105f * GrooveZ * GrooveU;
			// 中脊滚轮槽
			const float ChannelU = 1.0f - std::clamp(AbsU / 0.17f, 0.0f, 1.0f);
			const float ChannelZ = std::sin(std::clamp((T - 0.04f) / 0.29f, 0.0f, 1.0f) * PI);
			OffsetY -= 0.0267f * ChannelU * ChannelU * ChannelZ;
		}
		const float Y = Edge + (Spine - Edge) * Crown + OffsetY;
		return vec3(Hw * U, Y, Z);
	}

	// 顶面法线：中心差分，并固定朝上一侧，避免跨过槽底时法线翻面。
	inline vec3 SurfaceNormal(const float T, const float U, const bool Grooves = true)
	{
		constexpr float Eps = 1.0f / 256.0f;
		const vec3 PtT0 = SurfacePoint(std::max(0.0f, T - Eps), U, Grooves);
		const vec3 PtT1 = SurfacePoint(std::min(1.0f, T + Eps), U, Grooves);
		const vec3 PtU0 = SurfacePoint(T, std::max(-1.0f, U - Eps), Grooves);
		const vec3 PtU1 = SurfacePoint(T, std::min(1.0f, U + Eps), Grooves);
		const vec3 Nrm = cross(PtU1 - PtU0, PtT1 - PtT0);
		const float Len = length(Nrm);
		if(Len <= 1e-6f)
			return vec3(0.0f, 1.0f, 0.0f);
		const vec3 Dir = Nrm / Len;
		return Dir.y < 0.0f ? (-Dir) : Dir;
	}
} // namespace qm_mouse_shape

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H
