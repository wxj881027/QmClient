#include "rainbow.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/gameclient.h>

template<typename T>
static T color_lerp(T a, T b, float c)
{
	T Result;
	for(size_t i = 0; i < 4; ++i)
		Result[i] = a[i] + c * (b[i] - a[i]);
	return Result;
}

void CRainbow::OnRender()
{
	const bool Enabled = g_Config.m_QmRainbowEnabled && g_Config.m_QmRainbowMode != 0;
	if(Enabled && (g_Config.m_QmRainbowTees || g_Config.m_QmRainbowWeapon || g_Config.m_QmRainbowHook))
		UpdateColor();

	// 关闭后的第一帧仍需撤销之前的配色，之后跳过玩家遍历。
	const bool WasEnabled = m_TeeScope.m_Enabled;
	m_TeeScope = {Enabled && g_Config.m_QmRainbowTees, g_Config.m_QmRainbowOthers != 0};
	if(!m_TeeScope.m_Enabled && !WasEnabled)
		return;

	const auto &Snap = GameClient()->m_Snap;
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		auto &Client = GameClient()->m_aClients[i];
		if(Snap.m_aCharacters[i].m_Active)
			Client.m_RainbowTee.Update(Client.m_RenderInfo, m_TeeScope, i == Snap.m_LocalClientId, m_RainbowColor);
		else
			Client.m_RainbowTee.Restore(Client.m_RenderInfo);
	}
}

void CRainbow::UpdateColor()
{
	m_Time += GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt * ((float)g_Config.m_QmRainbowSpeed / 100.0f);
	float DefTick = std::fmod(m_Time, 1.0f);
	ColorRGBA Col;

	switch(g_Config.m_QmRainbowMode)
	{
	case COLORMODE_RAINBOW:
		Col = color_cast<ColorRGBA>(ColorHSLA(DefTick, 1.0f, 0.5f));
		break;
	case COLORMODE_PULSE:
		Col = color_cast<ColorRGBA>(ColorHSLA(std::fmod(std::floor(m_Time) * 0.1f, 1.0f), 1.0f, 0.5f + std::fabs(DefTick - 0.5f)));
		break;
	case COLORMODE_DARKNESS:
		Col = ColorRGBA(0.0f, 0.0f, 0.0f);
		break;
	case COLORMODE_RANDOM:
		static ColorHSLA s_Col1 = ColorHSLA(0.0f, 0.0f, 0.0f, 0.0f), s_Col2 = ColorHSLA(0.0f, 0.0f, 0.0f, 0.0f);
		if(s_Col2.a == 0.0f) // Create first target
			s_Col2 = ColorHSLA((float)rand() / (float)RAND_MAX, 1.0f, (float)rand() / (float)RAND_MAX, 1.0f);
		static float s_LastSwap = -INFINITY;
		if(m_Time - s_LastSwap > 1.0f) // Shift target to source, create new target
		{
			s_LastSwap = m_Time;
			s_Col1 = s_Col2;
			s_Col2 = ColorHSLA((float)rand() / (float)RAND_MAX, 1.0f, (float)rand() / (float)RAND_MAX, 1.0f);
		}
		Col = color_cast<ColorRGBA>(color_lerp(s_Col1, s_Col2, DefTick));
		break;
	}

	m_RainbowColor = Col;
}
