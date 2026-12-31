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

	m_TeeScope = {Enabled && g_Config.m_QmRainbowTees, g_Config.m_QmRainbowOthers != 0};
	if(!m_TeeScope.m_Enabled && m_Affected.empty())
		return;

	const auto &Snap = GameClient()->m_Snap;
	const int LocalId = Snap.m_LocalClientId;
	CClientIdSet Targets;
	if(m_TeeScope.m_Enabled)
	{
		if(!m_TeeScope.m_Others)
		{
			if(LocalId >= 0 && LocalId < MAX_CLIENTS && Snap.m_aCharacters[LocalId].m_Active)
				Targets.insert(LocalId);
		}
		else if(GameClient()->Scene().HasRelations())
			Targets = GameClient()->Scene().Characters().Members();
		else
		{
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				if(Snap.m_aCharacters[Id].m_Active)
					Targets.insert(Id);
		}
	}

	// 仅恢复刚退出着色范围的玩家。切分身、关闭变色、离开视野都需要撤销旧的覆盖。
	for(int Id : m_Affected.Without(Targets))
	{
		auto &Client = GameClient()->m_aClients[Id];
		Client.m_RainbowTee.Restore(Client.m_RenderInfo);
	}
	for(int Id : Targets)
	{
		auto &Client = GameClient()->m_aClients[Id];
		Client.m_RainbowTee.Update(Client.m_RenderInfo, m_TeeScope, Id == LocalId, m_RainbowColor);
	}
	m_Affected = Targets;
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
		if(s_Col2.a == 0.0f)
			s_Col2 = ColorHSLA((float)rand() / (float)RAND_MAX, 1.0f, (float)rand() / (float)RAND_MAX, 1.0f);
		static float s_LastSwap = -INFINITY;
		if(m_Time - s_LastSwap > 1.0f)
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
