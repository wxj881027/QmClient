#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_ISLAND_GLOW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_ISLAND_GLOW_H

#include <base/math.h>

#include <engine/shared/config.h>

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>

// 临时开发旋钮：qm_hud_island_glow_rim 按百分比缩放流光描边宽度，100 即设计基准。
// 纯单测里配置管理器未初始化时该值为 0，按基准处理。
inline float QmHudIslandGlowRimPixels()
{
	const int Percent = g_Config.m_QmHudIslandGlowRim;
	return ui_token::island_glow::RIM_PIXELS * (Percent > 0 ? Percent * 0.01f : 1.0f);
}

// 描边不透明度独立于流光颜色与脉冲强度。
inline float QmHudIslandGlowRimOpacity()
{
	return std::clamp(g_Config.m_QmHudIslandGlowOpacity, 0, 100) * 0.01f;
}

struct SHudIslandGlow
{
	float m_Phase = 0.0f;
	float m_Alpha = 0.0f;
	float m_RimPixels = ui_token::island_glow::RIM_PIXELS;
	float m_RimOpacity = 1.0f;
	std::array<ColorRGBA, 4> m_aColors{};
};

// 每个主岛只推进一条流光。消息替换时沿用相位和亮度，不为排队的旧消息补播。
class CHudIslandGlow
{
	double m_LastTime = -1.0;
	double m_Phase = 0.0;
	double m_Start = 0.0;
	double m_Duration = 0.0;
	float m_FromAlpha = 0.0f;
	float m_Peak = 0.0f;
	int64_t m_MessageStart = -1;
	uint64_t m_FinishId = 0;

	static float Fade(double Progress)
	{
		const float T = static_cast<float>(std::clamp(Progress, 0.0, 1.0));
		return T * T * (3.0f - 2.0f * T);
	}

	float Pulse(double Now) const
	{
		using namespace ui_token::island_glow;
		const double Age = Now - m_Start;
		if(Age < 0.0 || Age >= m_Duration)
			return 0.0f;
		return mix(m_FromAlpha, m_Peak, Fade(Age / FADE_IN_SECONDS)) * Fade((m_Duration - Age) / FADE_OUT_SECONDS);
	}

public:
	struct SInput
	{
		int m_Mode = 0;
		int m_MotionLevel = 0;
		double m_Now = 0.0;
		bool m_TrackChanged = false;
		int64_t m_MessageStart = -1;
		double m_MessageAge = 0.0;
		uint64_t m_FinishId = 0;
		const ColorRGBA *m_pAlbumColor = nullptr;
	};

	SHudIslandGlow Update(const SInput &Input)
	{
		using namespace ui_token::island_glow;
		if(Input.m_Now < m_LastTime)
			*this = {};
		const bool Finish = Input.m_FinishId != 0 && Input.m_FinishId != m_FinishId;
		const bool Message = Input.m_MessageStart >= 0 && Input.m_MessageStart != m_MessageStart &&
				     Input.m_MessageAge >= 0.0 && Input.m_MessageAge < MESSAGE_SECONDS;
		m_FinishId = Input.m_FinishId;
		m_MessageStart = Input.m_MessageStart;
		const double Dt = m_LastTime < 0.0 ? 0.0 : Input.m_Now - m_LastTime;
		m_LastTime = Input.m_Now;
		if(Input.m_Mode <= 0 || Input.m_MotionLevel <= 0)
		{
			m_Duration = 0.0;
			m_Phase = 0.0;
			return {};
		}

		const float Previous = Pulse(Input.m_Now);
		if(Finish || (!m_FinishId && (Input.m_TrackChanged || Message)))
		{
			const bool ShortPulse = !Finish && !Input.m_TrackChanged;
			m_Start = Input.m_Now - (ShortPulse ? Input.m_MessageAge : 0.0);
			m_Duration = ShortPulse ? MESSAGE_SECONDS : TURN_SECONDS;
			m_Peak = Finish ? FINISH_ALPHA : (ShortPulse ? MESSAGE_ALPHA : TRACK_ALPHA);
			m_FromAlpha = Previous;
		}

		const bool Always = Input.m_Mode == 2;
		const float PulseAlpha = Pulse(Input.m_Now);
		SHudIslandGlow Result;
		Result.m_Alpha = Always ? std::max(IDLE_ALPHA, PulseAlpha) : PulseAlpha;
		Result.m_RimPixels = QmHudIslandGlowRimPixels();
		Result.m_RimOpacity = QmHudIslandGlowRimOpacity();
		// 事件模式只用脉冲淡入淡出包络衰减描边，不跟随事件峰值透明度；常亮模式保持配置值。
		if(!Always)
		{
			const double Age = Input.m_Now - m_Start;
			const float Envelope = Age >= 0.0 && Age < m_Duration ? Fade(Age / FADE_IN_SECONDS) * Fade((m_Duration - Age) / FADE_OUT_SECONDS) : 0.0f;
			Result.m_RimOpacity *= Envelope;
		}
		if(Result.m_Alpha <= 0.0f)
			return Result;

		if(Input.m_MotionLevel >= 2)
		{
			const double Period = Input.m_Now < m_Start + m_Duration ? TURN_SECONDS : IDLE_TURN_SECONDS;
			m_Phase = std::fmod(m_Phase + Dt / Period, 1.0);
		}
		else
			Result.m_Alpha *= 0.6f;
		Result.m_Phase = static_cast<float>(m_Phase);

		static_assert(std::size(COLORS) == 4);
		// 保留四个色标之间的差异。结算用完整彩环，暂停或缺封面时直接使用原色。
		for(size_t i = 0; i < Result.m_aColors.size(); ++i)
		{
			const ColorRGBA Base = COLORS[i];
			if(Input.m_pAlbumColor && !m_FinishId)
			{
				const ColorRGBA Album = *Input.m_pAlbumColor;
				Result.m_aColors[i] = ColorRGBA(mix(Base.r, Album.r, 0.52f), mix(Base.g, Album.g, 0.52f), mix(Base.b, Album.b, 0.52f), 1.0f);
			}
			else
				Result.m_aColors[i] = Base;
		}
		return Result;
	}
};

#endif
