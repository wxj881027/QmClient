#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_SWITCH_SOUND_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_SWITCH_SOUND_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <new>
#include <span>
#include <vector>

namespace qm_bind_studio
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

	// 样本编号只在当前声音组件的生命周期内有效。首次按键只合成它自己的变体。
	class CSwitchSoundCache
	{
		std::array<int, 4> m_aIds{-1, -1, -1, -1};
		std::array<std::vector<int16_t>, 4> m_avPending;

	public:
		template<typename TRegister>
		int Resolve(ESwitchSoundVariant Variant, TRegister &&Register)
		{
			static constexpr std::array<const char *, 4> s_apNames{"qm_bind_alpha", "qm_bind_mod", "qm_bind_space", "qm_bind_mouse"};
			const auto Load = [&](size_t Index) {
				int &Id = m_aIds[Index];
				if(Id >= 0)
					return Id;
				// 声音槽已满时保留这份短 PCM，等有空位后重试。成功后只保留引擎的副本。
				auto &vPcm = m_avPending[Index];
				try
				{
					if(vPcm.empty())
						vPcm = SynthesizeSwitchClickPcm(static_cast<ESwitchSoundVariant>(Index), 48000);
					Id = Register(std::span<const int16_t>(vPcm), s_apNames[Index]);
				}
				catch(const std::bad_alloc &)
				{
					return -1;
				}
				if(Id >= 0)
					std::vector<int16_t>().swap(vPcm);
				return Id;
			};
			const size_t Index = static_cast<size_t>(Variant);
			if(Index >= m_aIds.size())
				return -1;
			const int Id = Load(Index);
			return Id < 0 && Variant != ESwitchSoundVariant::ALPHA ? Load(static_cast<size_t>(ESwitchSoundVariant::ALPHA)) : Id;
		}

		std::array<int, 4> Release()
		{
			const auto aIds = m_aIds;
			m_aIds.fill(-1);
			m_avPending = {};
			return aIds;
		}
	};
} // namespace qm_bind_studio

#endif
