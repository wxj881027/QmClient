#ifndef GAME_CLIENT_QMUI_QMDITHERBANDING_H
#define GAME_CLIENT_QMUI_QMDITHERBANDING_H

#include <base/color.h>

#include <engine/graphics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

// 8-bit 帧缓冲暗部渐变色带抑制：静态屏幕空间 IGN 抖动的 C++ 参考实现与开关判定。
// 常量与写法必须与 data/shader/quad.frag、data/shader/prim.frag、data/shader/vulkan/quad.frag、
// data/shader/vulkan/prim.frag 以及 data/shader/metal/qmclient.metal 内的 GLSL/Metal 实现保持一致。
namespace qm_dither
{
	inline constexpr float IGN_MULTIPLIER = 52.9829189f;
	inline constexpr float IGN_DOT_X = 0.06711056f;
	inline constexpr float IGN_DOT_Y = 0.00583715f;
	// (-0.5, +0.5) LSB 映射：收缩到 0.99/255，保证恰好落在 8-bit 整数色上的纯色量化后不变色。
	inline constexpr float AMPLITUDE = 0.99f / 255.0f;

	// 标准静态 IGN（不引入时间偏移），返回 [0,1)。
	inline float InterleavedGradientNoise(float PixelX, float PixelY)
	{
		const float Dot = PixelX * IGN_DOT_X + PixelY * IGN_DOT_Y;
		const float Frac = Dot - std::floor(Dot);
		const float Value = IGN_MULTIPLIER * Frac;
		return Value - std::floor(Value);
	}

	// 映射到 (-0.5, +0.5) LSB 的 0..1 颜色偏移量，供 shader 中 `color.rgb + Offset` 使用。
	inline float Offset(float PixelX, float PixelY, bool Enabled)
	{
		if(!Enabled)
			return 0.0f;
		return (InterleavedGradientNoise(PixelX, PixelY) - 0.5f) * AMPLITUDE;
	}

	// 模拟 GPU 写入 8-bit UNORM 帧缓冲的四舍五入量化。
	inline uint8_t QuantizeUnorm8(float Value)
	{
		const float Scaled = std::clamp(Value, 0.0f, 1.0f) * 255.0f;
		return static_cast<uint8_t>(std::floor(Scaled + 0.5f));
	}

	// UI 模糊最终全分辨率合成是否叠加抖动：配置开启且不是自带颗粒的 Noise 模糊（mode 3）。
	inline bool BlurCompositeDitherEnabled(bool ConfigEnabled, int BlurMode)
	{
		return ConfigEnabled && BlurMode != static_cast<int>(IGraphics::EBlurMode::NOISE);
	}

	// 模糊中间阶段不叠加抖动（升采样后会出现 2x2 斑点），只有最终全分辨率合成阶段才传递开关。
	inline bool BlurPassDitherEnabled(bool FinalComposite, bool ConfigEnabled, int BlurMode)
	{
		return FinalComposite && BlurCompositeDitherEnabled(ConfigEnabled, BlurMode);
	}

	// 仅无贴图顶点色 Quad 使用抖动；带贴图 Quad 即使总开关打开也保持原输出。
	inline float QuadDitherBand(bool ConfigEnabled, bool Textured)
	{
		return ConfigEnabled && !Textured ? 1.0f : 0.0f;
	}

	// 与 quad.frag 无贴图分支同口径：按像素坐标叠加 (-0.5,+0.5) LSB 抖动，只改 RGB。
	inline ColorRGBA ApplyQuadDither(ColorRGBA Color, float PixelX, float PixelY, bool ConfigEnabled, bool Textured = false)
	{
		const float Delta = Offset(PixelX, PixelY, QuadDitherBand(ConfigEnabled, Textured) > 0.0f);
		return ColorRGBA(
			std::clamp(Color.r + Delta, 0.0f, 1.0f),
			std::clamp(Color.g + Delta, 0.0f, 1.0f),
			std::clamp(Color.b + Delta, 0.0f, 1.0f),
			Color.a);
	}
}

#endif
