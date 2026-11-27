#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_SWITCH_SOUND_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_KEYBOARD3D_SWITCH_SOUND_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace qm_keyboard3d
{
	enum class ESwitchSoundVariant
	{
		ALPHA = 0,
		MODIFIER,
		SPACE_THOCK,
		MOUSE_MICROSWITCH,
	};

	// 纯 CPU 合成机械键盘轴体与鼠标微动触底声（48kHz 单声道 16-bit PCM）：
	// 由瞬态敲击高频冲击（点击感）+ 腔体短衰减共鸣（Thock）+ 定位板微噪组成，零外部音频依赖。
	inline std::vector<int16_t> SynthesizeSwitchClickPcm(ESwitchSoundVariant Variant, int SampleRate = 48000)
	{
		const float DurationSec = Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 0.032f : 0.055f;
		const int NumFrames = std::max(256, static_cast<int>(static_cast<float>(SampleRate) * DurationSec));
		std::vector<int16_t> vPcm(static_cast<size_t>(NumFrames), 0);

		const float BodyFreq = Variant == ESwitchSoundVariant::SPACE_THOCK ? 195.0f : (Variant == ESwitchSoundVariant::MODIFIER ? 275.0f : (Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 440.0f : 340.0f));
		const float ClickFreq = Variant == ESwitchSoundVariant::SPACE_THOCK ? 1650.0f : (Variant == ESwitchSoundVariant::MODIFIER ? 2200.0f : (Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 3450.0f : 2650.0f));
		const float BodyDecay = Variant == ESwitchSoundVariant::SPACE_THOCK ? 58.0f : (Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 115.0f : 74.0f);
		const float ClickDecay = Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 440.0f : 320.0f;

		uint32_t Seed = Variant == ESwitchSoundVariant::SPACE_THOCK ? 0x91827364u : (Variant == ESwitchSoundVariant::MODIFIER ? 0x13572468u : (Variant == ESwitchSoundVariant::MOUSE_MICROSWITCH ? 0x55AA33CCu : 0x24681357u));
		for(int i = 0; i < NumFrames; ++i)
		{
			const float T = static_cast<float>(i) / static_cast<float>(SampleRate);
			// 线性同余白噪声模拟轴心撞击底壳的干脆杂音包络
			Seed = Seed * 1664525u + 1013904223u;
			const float Noise = (static_cast<float>(Seed >> 16) / 32768.0f) - 1.0f;

			const float ClickEnv = std::exp(-T * ClickDecay);
			const float BodyEnv = std::exp(-T * BodyDecay);
			const float ClickWave = std::sin(2.0f * 3.14159265f * ClickFreq * T) * 0.42f + Noise * 0.58f;
			const float BodyWave = std::sin(2.0f * 3.14159265f * BodyFreq * T * (1.0f - T * 4.5f)) + 0.35f * std::sin(2.0f * 3.14159265f * BodyFreq * 1.92f * T);

			// 前 0.8ms 平滑起音，避免爆音
			const float Attack = std::clamp(T / 0.0008f, 0.0f, 1.0f);
			const float Sample = Attack * (ClickWave * ClickEnv * 0.48f + BodyWave * BodyEnv * 0.42f);
			vPcm[static_cast<size_t>(i)] = static_cast<int16_t>(std::clamp(Sample * 24000.0f, -32767.0f, 32767.0f));
		}
		return vPcm;
	}
} // namespace qm_keyboard3d

#endif
