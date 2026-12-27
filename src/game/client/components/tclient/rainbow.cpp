#include "rainbow.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>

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
	// 彩虹总开关关闭时禁用全部彩虹渲染
	if(!g_Config.m_QmRainbowEnabled)
		return;

	if(!g_Config.m_QmRainbowTees && !g_Config.m_QmRainbowWeapon && !g_Config.m_QmRainbowHook)
		return;

	if(g_Config.m_QmRainbowMode == 0)
		return;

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

	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(!GameClient()->m_Snap.m_aCharacters[i].m_Active)
			continue;
		// check if local player
		bool Local = GameClient()->m_Snap.m_LocalClientId == i;
		CTeeRenderInfo *RenderInfo = &GameClient()->m_aClients[i].m_RenderInfo;

		// check if rainbow is enabled
		if(g_Config.m_QmRainbowEnabled && (Local ? g_Config.m_QmRainbowTees : (g_Config.m_QmRainbowTees && g_Config.m_QmRainbowOthers)))
		{
			// 回放复用外观时，下一次快照仍需覆盖彩虹写入的颜色。
			if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
				GameClient()->m_aClients[i].m_AppliedRemoteSixSkin = false;
			RenderInfo->m_BloodColor = Col;
			RenderInfo->m_ColorBody = Col;
			RenderInfo->m_ColorFeet = Col;
			RenderInfo->m_CustomColoredSkin = true;
		}
	}
}
