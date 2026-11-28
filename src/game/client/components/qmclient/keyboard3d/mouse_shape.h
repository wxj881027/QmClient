#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H

#include "math3d.h"

#include <algorithm>
#include <cmath>

// 鼠标外形唯一来源：一只参数化公模鼠标（毫米制）。
//
// 这一版是对用户提供的 MouseCAD 工程（mousecad/src/model/mouseGeometryMath.ts）
// 的 1:1 移植：参数、常量、平滑函数与求值入口逐条对应，数值必须和 TS 版一致。
// 上一版是手写的对称归一化曲线，既没有右手人体工学的非对称（拇指收腰、右侧外弧、
// 横向左高右低），也没有真实毫米尺寸，缩放后会读成「后边变肥了」的梨形。
//
// 坐标约定（与 MouseCAD 相同）：
//   T  0 = 鼻尖（前），1 = 尾端（后）
//   U  -1 = 左侧，+1 = 右侧，|U| <= 1 落在轮廓内
//   Y  0 = 桌面，向上为正
//   Z  = (T - 0.5) * 长度，-Z 是鼻尖
// 单位统一为毫米；调用方乘 Scale() 换算到世界单位，不要各自再缩放一次。
namespace qm_mouse_shape
{
	inline constexpr float PI = 3.14159265358979323846f;

	// 脚贴面与壳体下沿（毫米）。壳体最外圈（|U| = 1）恒等于 BASE_LIP_Y_MM。
	inline constexpr float SKATE_HEIGHT_MM = 0.85f;
	inline constexpr float BASE_LIP_Y_MM = 3.1f;

	// 按键分型：中线发丝缝宽与后缘外限。
	inline constexpr float BUTTON_CENTER_GAP_U = 0.0075f;
	inline constexpr float BUTTON_REAR_OUTER_U = 0.78f;

	// 滚轮槽（纵向 T 区间 + 横向半宽），以及滚轮本体的真实尺寸。
	inline constexpr float WHEEL_SLOT_T_START = 0.092f;
	inline constexpr float WHEEL_SLOT_T_END = 0.274f;
	inline constexpr float WHEEL_SLOT_HALF_U = 0.118f;
	inline constexpr float WHEEL_RADIUS_MM = 10.7f;
	inline constexpr float WHEEL_TIRE_WIDTH_MM = 7.35f;
	inline constexpr float WHEEL_HUB_WIDTH_MM = 7.52f;
	// 滚轮圆心比槽底高出的量：轮顶正好露出槽口一圈。
	inline constexpr float WHEEL_ABOVE_DECK_MM = 3.25f;

	// 左侧拇指键（M4/M5）贴左腰线的位置与尺寸。
	inline constexpr float SIDE_BUTTON_U = -0.845f;
	inline constexpr float SIDE_BUTTON_T_FORWARD = 0.425f;
	inline constexpr float SIDE_BUTTON_T_BACK = 0.575f;
	inline constexpr float SIDE_BUTTON_LEN_MM = 15.6f;
	inline constexpr float SIDE_BUTTON_HEIGHT_MM = 5.3f;
	inline constexpr float SIDE_BUTTON_PROTRUDE_MM = 1.55f;

	// 世界单位下的鼠标总长。整只鼠标按这个长度等比缩放，宽度/高度由参数比例决定。
	inline constexpr float WORLD_LENGTH = 3.44f;

	// 15 个形状参数，含义与范围见 MouseCAD 的 MouseShapeParams。
	struct SParams
	{
		// 总长（毫米，Z 轴，鼻尖到尾端）
		float m_Length = 123.0f;
		// 最大宽度（毫米，X 轴）
		float m_Width = 66.0f;
		// 壳体最高点（毫米，离桌面）
		float m_Height = 42.0f;
		// 驼峰纵向位置 0.40（靠前）~ 0.68（靠后，抓握）
		float m_HumpPos = 0.47f;
		// 前端按键台高度占最高点的比例 0.34 ~ 0.56
		float m_FrontHeightRatio = 0.48f;
		// 腰部收窄量 0.04（接近直筒）~ 0.22（明显沙漏）
		float m_WaistPinch = 0.055f;
		// 前端宽度占最大宽度的比例 0.78 ~ 0.96
		float m_FrontWidthRatio = 0.87f;
		// 尾部宽度占最大宽度的比例 0.86 ~ 1.0
		float m_RearWidthRatio = 0.97f;
		// 侧壁向脚贴内收的斜度 0.04 ~ 0.20
		float m_SideSlant = 0.075f;
		// 尾部饱满度 0.7（锥形卵石）~ 1.3（饱满掌根）
		float m_RearFullness = 1.05f;
		// 右手横截面倾角（度）：0 = 对称，6 ~ 12 = 人体工学
		float m_ErgoTiltDeg = 7.5f;
		// 左侧拇指凹槽深度（毫米）：0 = 对称，1.5 ~ 4.4 = 人体工学
		float m_ThumbScoop = 4.4f;
		// 右侧无名指/小指外弧（毫米）
		float m_RightFlare = 2.6f;
		// 左右键指腹舒适浅槽深度（毫米）
		float m_ButtonGroove = 0.45f;
		// 按键分型的纵向位置 0.34 ~ 0.42
		float m_ButtonSplitT = 0.42f;
	};

	// MouseCAD 内置的六个基准模具。RAPOO_MAX 是工程默认值，也是本库使用的公模：
	// 右手非对称人体工学轮廓（左高右低、左侧拇指收腰、右侧圆润外弧）。
	enum class EPreset
	{
		RAPOO_MAX = 0,
		GPW,
		VIPER,
		XM2,
		EC,
		DEATHADDER,
		NUM_PRESETS,
	};

	inline SParams PresetParams(const EPreset Preset)
	{
		SParams P;
		switch(Preset)
		{
		case EPreset::GPW:
			P.m_Length = 125.0f;
			P.m_Width = 63.5f;
			P.m_Height = 40.0f;
			P.m_HumpPos = 0.50f;
			P.m_FrontHeightRatio = 0.46f;
			P.m_WaistPinch = 0.085f;
			P.m_FrontWidthRatio = 0.88f;
			P.m_RearWidthRatio = 0.96f;
			P.m_SideSlant = 0.08f;
			P.m_RearFullness = 0.98f;
			P.m_ErgoTiltDeg = 0.0f;
			P.m_ThumbScoop = 0.0f;
			P.m_RightFlare = 0.0f;
			P.m_ButtonGroove = 0.8f;
			P.m_ButtonSplitT = 0.37f;
			break;
		case EPreset::VIPER:
			P.m_Length = 127.1f;
			P.m_Width = 63.9f;
			P.m_Height = 39.9f;
			P.m_HumpPos = 0.51f;
			P.m_FrontHeightRatio = 0.41f;
			P.m_WaistPinch = 0.115f;
			P.m_FrontWidthRatio = 0.92f;
			P.m_RearWidthRatio = 0.94f;
			P.m_SideSlant = 0.10f;
			P.m_RearFullness = 0.88f;
			P.m_ErgoTiltDeg = 0.0f;
			P.m_ThumbScoop = 0.0f;
			P.m_RightFlare = 0.0f;
			P.m_ButtonGroove = 1.35f;
			P.m_ButtonSplitT = 0.39f;
			break;
		case EPreset::XM2:
			P.m_Length = 122.1f;
			P.m_Width = 65.8f;
			P.m_Height = 38.3f;
			P.m_HumpPos = 0.64f;
			P.m_FrontHeightRatio = 0.37f;
			P.m_WaistPinch = 0.175f;
			P.m_FrontWidthRatio = 0.84f;
			P.m_RearWidthRatio = 1.0f;
			P.m_SideSlant = 0.165f;
			P.m_RearFullness = 1.24f;
			P.m_ErgoTiltDeg = 0.0f;
			P.m_ThumbScoop = 0.0f;
			P.m_RightFlare = 0.0f;
			P.m_ButtonGroove = 1.05f;
			P.m_ButtonSplitT = 0.36f;
			break;
		case EPreset::EC:
			P.m_Length = 123.0f;
			P.m_Width = 65.0f;
			P.m_Height = 42.0f;
			P.m_HumpPos = 0.48f;
			P.m_FrontHeightRatio = 0.47f;
			P.m_WaistPinch = 0.08f;
			P.m_FrontWidthRatio = 0.90f;
			P.m_RearWidthRatio = 0.95f;
			P.m_SideSlant = 0.09f;
			P.m_RearFullness = 1.0f;
			P.m_ErgoTiltDeg = 8.5f;
			P.m_ThumbScoop = 2.6f;
			P.m_RightFlare = 2.2f;
			P.m_ButtonGroove = 0.75f;
			P.m_ButtonSplitT = 0.38f;
			break;
		case EPreset::DEATHADDER:
			P.m_Length = 128.0f;
			P.m_Width = 68.0f;
			P.m_Height = 44.0f;
			P.m_HumpPos = 0.47f;
			P.m_FrontHeightRatio = 0.49f;
			P.m_WaistPinch = 0.095f;
			P.m_FrontWidthRatio = 0.95f;
			P.m_RearWidthRatio = 0.96f;
			P.m_SideSlant = 0.11f;
			P.m_RearFullness = 1.04f;
			P.m_ErgoTiltDeg = 10.5f;
			P.m_ThumbScoop = 3.4f;
			P.m_RightFlare = 2.8f;
			P.m_ButtonGroove = 1.15f;
			P.m_ButtonSplitT = 0.40f;
			break;
		case EPreset::RAPOO_MAX:
		case EPreset::NUM_PRESETS:
		default:
			break;
		}
		return P;
	}

	inline const SParams &DefaultParams()
	{
		static const SParams s_Params = PresetParams(EPreset::RAPOO_MAX);
		return s_Params;
	}

	// 模具的短代号：胶囊条上每个格子只有几十像素，用代号而不是全名。
	inline const char *PresetCode(const EPreset Preset)
	{
		switch(Preset)
		{
		case EPreset::GPW: return "GPW";
		case EPreset::VIPER: return "VIPER";
		case EPreset::XM2: return "XM2";
		case EPreset::EC: return "EC";
		case EPreset::DEATHADDER: return "DA";
		case EPreset::RAPOO_MAX:
		case EPreset::NUM_PRESETS:
		default: return "VT3";
		}
	}

	// 模具的完整名称（用于 tooltip）。
	inline const char *PresetName(const EPreset Preset)
	{
		switch(Preset)
		{
		case EPreset::GPW: return "Symmetric pebble (GPW-style)";
		case EPreset::VIPER: return "Low-back symmetric (Viper-style)";
		case EPreset::XM2: return "Rear-hump claw grip (XM2-style)";
		case EPreset::EC: return "Classic ergonomic (EC-style)";
		case EPreset::DEATHADDER: return "Large ergonomic (DeathAdder-style)";
		case EPreset::RAPOO_MAX:
		case EPreset::NUM_PRESETS:
		default: return "Asymmetric right-hand ergonomic (VT3 MAX-style)";
		}
	}

	// 毫米 → 世界单位。整只鼠标按总长等比缩放，宽高比例由参数保持。
	inline float Scale(const SParams &P = DefaultParams())
	{
		return WORLD_LENGTH / std::max(1.0f, P.m_Length);
	}

	inline float Clamp(const float V, const float Lo, const float Hi)
	{
		return std::max(Lo, std::min(Hi, V));
	}

	inline float Lerp(const float A, const float B, const float T)
	{
		return A + (B - A) * T;
	}

	inline float SmoothStep(const float E0, const float E1, const float X)
	{
		const float T = Clamp((X - E0) / (E1 - E0), 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}

	inline float Gaussian(const float X, const float Mu, const float Sigma)
	{
		const float D = (X - Mu) / Sigma;
		return std::exp(-0.5f * D * D);
	}

	struct SHalfWidths
	{
		float m_Left = 0.0f;
		float m_Right = 0.0f;
	};

	// 纵向 T 处的左右半宽（毫米，恒为正）。左右不对称来自四处：右手横截面倾角让
	// 右侧腰部不再内收、左侧拇指凹槽、尾段左侧掌根隆起、前段左侧饱满。
	inline SHalfWidths EvalHalfWidths(const SParams &P, const float TRaw)
	{
		const float T = Clamp(TRaw, 0.0f, 1.0f);
		const float HalfMax = P.m_Width * 0.5f;

		// 前鼻与后跟的平滑收口
		const float NoseBlend = T < 0.14f ? std::pow(std::sin((T / 0.14f) * (PI * 0.5f)), 0.42f) : 1.0f;
		const float TailBlend = T > 0.79f ? std::pow(std::sin(((1.0f - T) / 0.21f) * (PI * 0.5f)), 0.56f) : 1.0f;

		// 宏观宽度包络：标定到「最宽处正好等于 m_Width」
		const float FrontW = Lerp(P.m_FrontWidthRatio, 1.0f, 0.35f);
		const float RearW = std::min(1.02f, P.m_RearWidthRatio + 0.04f);
		const float BaseBody = Lerp(FrontW, RearW, SmoothStep(0.16f, 0.75f, T));

		// 腰部沙漏收窄（T = 0.46 最强）。右手人体工学的右侧不回缩，保持外凸外形。
		const float ErgoFactor = Clamp(P.m_ErgoTiltDeg / 10.0f, 0.0f, 1.0f);
		const float PinchLeft = P.m_WaistPinch * 0.72f * Gaussian(T, 0.46f, 0.145f);
		const float PinchRight = PinchLeft * (1.0f - 0.85f * ErgoFactor);

		// 尾段轻微外鼓，增加掌根支撑
		const float RearBulge = 0.035f * (P.m_RearFullness - 0.85f) * Gaussian(T, 0.75f, 0.12f);

		const float SymHalfL = HalfMax * std::max(0.12f, BaseBody - PinchLeft + RearBulge) * NoseBlend * TailBlend;
		const float SymHalfR = HalfMax * std::max(0.12f, BaseBody - PinchRight + RearBulge) * NoseBlend * TailBlend;

		// 人体工学非对称：左侧拇指深腔 + 尾段左侧掌根隆起 + 前段左侧饱满，右侧平滑外扩
		const float ThumbIndent = P.m_ThumbScoop * Gaussian(T, 0.43f, 0.165f) * NoseBlend * TailBlend;
		const float RearLeftHeel = ErgoFactor * 2.55f * Gaussian(T, 0.76f, 0.15f) * NoseBlend * TailBlend;
		const float RightExpansion = P.m_RightFlare * Gaussian(T, 0.48f, 0.24f) * NoseBlend * TailBlend;
		const float FrontLeftFull = ErgoFactor * 0.85f * Gaussian(T, 0.17f, 0.11f) * NoseBlend * TailBlend;

		// 两端保底 0.35mm：零宽截面会让底扇面和前后端面退化成三角扇（低角度看是一根刺）。
		SHalfWidths Out;
		Out.m_Left = std::hypot(std::max(0.0f, SymHalfL - ThumbIndent + RearLeftHeel + FrontLeftFull), 0.35f);
		Out.m_Right = std::hypot(std::max(0.0f, SymHalfR + RightExpansion), 0.35f);
		return Out;
	}

	// 纵向 T 处的中脊高度（毫米，离桌面）。驼峰前正弦上升，驼峰后按尾部饱满度决定
	// 衰减指数；鼻端与尾端各自向 BASE_LIP_Y 收拢成一道竖直薄壁。
	inline float EvalSpineHeight(const SParams &P, const float TRaw)
	{
		const float T = Clamp(TRaw, 0.0f, 1.0f);
		const float Hp = Clamp(P.m_HumpPos, 0.40f, 0.68f);
		const float PeakH = P.m_Height;
		const float FrontDeckH = PeakH * Clamp(P.m_FrontHeightRatio, 0.34f, 0.56f);

		float H;
		if(T <= Hp)
		{
			const float U = T / Hp;
			const float Rise = std::pow(std::sin(U * PI * 0.5f), 1.22f);
			H = Lerp(FrontDeckH, PeakH, Rise);
		}
		else
		{
			const float U = (T - Hp) / (1.0f - Hp);
			const float ExpVal = Lerp(1.55f, 2.35f, Clamp((P.m_RearFullness - 0.7f) / 0.6f, 0.0f, 1.0f));
			const float Fall = std::pow(std::max(0.0f, 1.0f - std::pow(U, ExpVal)), 0.76f);
			H = Lerp(BASE_LIP_Y_MM + 3.0f, PeakH, Fall);
		}

		// 前端竖壁（T 0 -> 0.045）：收敛到 BASE_LIP_Y 附近的水密单点
		if(T < 0.045f)
		{
			const float NoseRoll = SmoothStep(0.0f, 0.045f, T);
			H = Lerp(BASE_LIP_Y_MM + 0.05f, H, std::pow(NoseRoll, 0.28f));
		}

		// 尾端底部收口（T 0.90 -> 1.0）
		if(T > 0.90f)
		{
			const float TailRoll = SmoothStep(1.0f, 0.90f, T);
			H = Lerp(BASE_LIP_Y_MM + 0.6f, H, std::pow(TailRoll, 0.58f));
		}

		return std::max(BASE_LIP_Y_MM + 0.4f, H);
	}

	// 顶面点（毫米）。Grooves = false 时忽略按键指腹浅槽；WheelRecess = false 时
	// 忽略中脊滚轮槽凹陷（内衬 / 包边 / 轮廓采样用）。
	inline vec3 EvalSurface(const SParams &P, const float TRaw, const float URaw,
		const bool Grooves = true, const bool WheelRecess = true)
	{
		const float T = Clamp(TRaw, 0.0f, 1.0f);
		const float U = Clamp(URaw, -1.0f, 1.0f);
		const float AbsU = std::abs(U);

		const float Z = (T - 0.5f) * P.m_Length;
		const SHalfWidths Hw = EvalHalfWidths(P, T);
		const float SpineH = EvalSpineHeight(P, T);
		const float HalfW = U < 0.0f ? Hw.m_Left : Hw.m_Right;

		// 前段饱满圆润地卷进竖直前唇，后段过渡到掌根穹顶
		const float FrontFactor = 1.0f - SmoothStep(0.0f, 0.34f, T);
		const float ShoulderSharpness = Lerp(2.45f, 3.45f, FrontFactor);
		const float DomeExponent = Lerp(0.62f, 0.36f, FrontFactor);
		const float Arch = std::pow(std::max(0.0f, 1.0f - std::pow(AbsU, ShoulderSharpness)), DomeExponent);

		// 侧壁向脚贴内收，同时给中段一点点鼓起
		const float SlantCurve = SmoothStep(0.68f, 1.0f, AbsU);
		const float LocalSlant = P.m_SideSlant * (0.68f + 0.32f * Gaussian(T, 0.5f, 0.28f));
		const float WidthScale = 1.0f + 0.022f * std::sin(AbsU * PI) - LocalSlant * SlantCurve;

		const float XMag = HalfW * std::pow(AbsU, 0.88f) * WidthScale;
		const float X = U < 0.0f ? -XMag : XMag;

		// 右手人体工学横截面倾角（左高右低），一路带到前端左右键
		const float TiltRad = (P.m_ErgoTiltDeg * PI) / 180.0f;
		const float TiltEnvelope =
			std::pow(std::sin(std::max(0.06f, T) * PI), 0.72f) * (0.58f + 0.42f * SmoothStep(0.04f, 0.28f, T));
		const float ErgoDeltaY = -X * std::tan(TiltRad) * TiltEnvelope * Arch;

		// 人体工学鼠标左肩额外饱满度
		const float ErgoLeftFullness = P.m_ErgoTiltDeg > 0.1f ?
						       (P.m_ErgoTiltDeg / 10.0f) * 2.35f * Gaussian(U, -0.34f, 0.38f) * Gaussian(T, 0.40f, 0.27f) :
						       0.0f;

		// 左右键指腹舒适浅槽
		float GrooveDelta = 0.0f;
		if(Grooves && P.m_ButtonGroove > 0.0f)
		{
			const float FrontMask =
				SmoothStep(0.035f, 0.11f, T) * (1.0f - SmoothStep(0.28f, P.m_ButtonSplitT, T));
			GrooveDelta = -P.m_ButtonGroove * FrontMask * (Gaussian(U, -0.45f, 0.165f) + Gaussian(U, 0.45f, 0.165f));
		}

		// 中线滚轮槽
		float WheelRecessDelta = 0.0f;
		if(WheelRecess)
		{
			const float WellT = SmoothStep(0.09f, 0.145f, T) * (1.0f - SmoothStep(0.28f, 0.34f, T));
			const float WellU = 1.0f - SmoothStep(0.10f, 0.20f, AbsU);
			WheelRecessDelta = -4.6f * WellT * WellU;
		}

		const float RawY = BASE_LIP_Y_MM + (SpineH - BASE_LIP_Y_MM) * Arch + ErgoDeltaY + ErgoLeftFullness + GrooveDelta + WheelRecessDelta;

		// 最外圈锁到 BASE_LIP_Y：3D 侧壁与顶面共用同一条边界
		const float RimLock = SmoothStep(0.95f, 1.0f, AbsU);
		const float Y = Lerp(std::max(BASE_LIP_Y_MM, RawY), BASE_LIP_Y_MM, RimLock);

		return vec3(X, Y, Z);
	}

	// 分离「下裙 / 包边」与「左右键上盖」的水平到上扬分型腰线高度（毫米）。
	// 整个前脸都落在这条线上，端到端是一条干净的直（微斜）缝。
	inline float ButtonBeltY(const SParams &P, const float T, const float U)
	{
		const float BaseFrontBelt = std::max(10.0f, P.m_Height * 0.258f);
		const float RearBelt = std::max(16.8f, P.m_Height * 0.475f);
		const float RiseT = SmoothStep(0.055f, 0.38f, T);
		const float SideSign = U < 0.0f ? -1.0f : (U > 0.0f ? 1.0f : 0.0f);
		const float TiltBias = -SideSign * std::min(1.0f, std::abs(U)) * (P.m_ErgoTiltDeg / 7.5f) * 1.15f;
		return Lerp(BaseFrontBelt, RearBelt, RiseT) + TiltBias;
	}

	// 纵向 T 处左右键的内侧边缘 |U|：除滚轮槽区间外都是 0.5mm 发丝缝，
	// 槽口一段扩成贴合滚轮的圆角矩形切口。
	inline float InnerButtonEdgeU(const float T)
	{
		if(T <= WHEEL_SLOT_T_START || T >= WHEEL_SLOT_T_END)
			return BUTTON_CENTER_GAP_U;
		const float CornerR = 0.017f;
		const float DFront = Clamp((T - WHEEL_SLOT_T_START) / CornerR, 0.0f, 1.0f);
		const float DRear = Clamp((WHEEL_SLOT_T_END - T) / CornerR, 0.0f, 1.0f);
		const float DEdge = std::min(DFront, DRear);
		const float Mask = DEdge >= 1.0f ? 1.0f : std::sqrt(std::max(0.0f, 1.0f - (1.0f - DEdge) * (1.0f - DEdge)));
		return Lerp(BUTTON_CENTER_GAP_U, WHEEL_SLOT_HALF_U, Mask);
	}

	// 按键后缘分型线 T(U)：中段轻微前拱，外后角内收成圆角。
	inline float SplitSeamCurveT(const SParams &P, const float U)
	{
		const float AbsU = std::abs(U);
		const float GentleBow = 0.005f * std::cos(std::min(1.0f, AbsU / 0.56f) * PI * 0.5f);
		const float CornerBlend = SmoothStep(0.56f, BUTTON_REAR_OUTER_U, AbsU);
		const float CornerPull = 0.032f * CornerBlend * CornerBlend;
		return P.m_ButtonSplitT + GentleBow - CornerPull;
	}

	// 二分求前唇纵向位置：中脊顶面正好升到分型腰线（+ClearanceMm）的那一点。
	inline float SolveFrontLipT(const SParams &P, const float ClearanceMm)
	{
		float Lo = 0.001f;
		float Hi = 0.065f;
		for(int i = 0; i < 12; ++i)
		{
			const float Mid = 0.5f * (Lo + Hi);
			const vec3 Pt = EvalSurface(P, Mid, 0.0f, false, false);
			const float TargetY = ButtonBeltY(P, Mid, 0.0f) + ClearanceMm;
			if(Pt.y < TargetY)
				Lo = Mid;
			else
				Hi = Mid;
		}
		return Hi;
	}

	// 二分求纵向 T 处顶面跨过分型腰线的外侧 |U|（即左右键的真实外缘）。
	// 顶面高度对 |U| 严格单调递减，区间可安全落在 [内侧边缘, 0.985]。
	inline float SolveOuterUAtBelt(const SParams &P, const bool RightSide, const float T, const float ClearanceMm)
	{
		const float Sign = RightSide ? 1.0f : -1.0f;
		const float InnerMin = InnerButtonEdgeU(T) + 0.01f;
		float Lo = InnerMin;
		float Hi = 0.985f;
		for(int i = 0; i < 12; ++i)
		{
			const float Mid = 0.5f * (Lo + Hi);
			const vec3 Pt = EvalSurface(P, T, Sign * Mid, false, false);
			const float TargetY = ButtonBeltY(P, T, Sign * Mid) + ClearanceMm;
			if(Pt.y > TargetY)
				Lo = Mid;
			else
				Hi = Mid;
		}
		return Clamp(Lo, InnerMin, 0.975f);
	}

	// 二分求纵向 T 处顶面高度等于 TargetY 的左侧/右侧 |U|，也就是该高度上的侧壁
	// 横向位置。顶面高度对 |U| 严格单调递减（中脊 -> 肩部圆弧 -> 侧裙 -> BASE_LIP_Y），
	// 所以可以直接二分。贴壁的侧键、包边、槽口都用它取真实壁面，而不是猜一个 X。
	inline float SolveUAtHeight(const SParams &P, const bool RightSide, const float T, const float TargetY)
	{
		const float Sign = RightSide ? 1.0f : -1.0f;
		float Lo = 0.0f;
		float Hi = 1.0f;
		for(int i = 0; i < 18; ++i)
		{
			const float Mid = 0.5f * (Lo + Hi);
			const vec3 Pt = EvalSurface(P, T, Sign * Mid, false, false);
			if(Pt.y > TargetY)
				Lo = Mid;
			else
				Hi = Mid;
		}
		return 0.5f * (Lo + Hi);
	}

	// 点 (T, U) 是否落在左右键上盖区域（分型腰线之上、发丝缝之外的整块上盖）。
	inline bool IsOnButtonCap(const SParams &P, const float T, const float U, const float ClearanceMm = 0.36f)
	{
		const float AbsU = std::abs(U);
		if(AbsU < InnerButtonEdgeU(T) + 0.004f)
			return false;
		if(T > SplitSeamCurveT(P, U) - 0.007f)
			return false;
		const float OuterU = SolveOuterUAtBelt(P, U >= 0.0f, T, ClearanceMm);
		return AbsU <= OuterU;
	}

	// 毫米制轮廓转世界坐标：以 WorldCenter 为鼠标俯视中心，Scale 为缩放。
	// 世界 Y 直接取毫米高度乘 Scale —— 桌面固定在 y = 0，底壳与脚贴自己带厚度。
	inline vec3 ToWorld(const vec3 &PointsMm, const vec3 &WorldCenter, const float WorldScale)
	{
		return vec3(WorldCenter.x + PointsMm.x * WorldScale, PointsMm.y * WorldScale, WorldCenter.z + PointsMm.z * WorldScale);
	}
} // namespace qm_mouse_shape

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_MOUSE_SHAPE_H
