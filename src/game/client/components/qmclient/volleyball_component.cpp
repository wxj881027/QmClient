#include "volleyball_component.h"

#include <base/str.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

void CQmVolleyball::UpdateVolleyball()
{
	bool IsVolleyBall = false;
	if(g_Config.m_QmVolleyBallBetterBall > 0 && g_Config.m_QmVolleyBallBetterBallSkin[0] != '\0')
	{
		if(g_Config.m_QmVolleyBallBetterBall > 1)
			IsVolleyBall = true;
		else
			IsVolleyBall = str_startswith_nocase(Client()->GetCurrentMap(), "volleyball");
	}
	if(IsVolleyBall || m_VolleyBallEnabled)
	{
		for(auto &Client : GameClient()->m_aClients)
			Client.m_IsVolleyBall = IsVolleyBall && Client.m_DeepFrozen;
		m_VolleyBallEnabled = IsVolleyBall;
	}
}
