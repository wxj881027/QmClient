#include "waterfall_component.h"

#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/mapitems.h>

void CQmWaterFall::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_ONLINE)
		return;
	for(int i = 0; i < NUM_DUMMIES; ++i)
	{
		m_aWasInDeath[i] = false;
		m_aLastWaterHeartTime[i] = 0;
	}
}

void CQmWaterFall::CheckWaterFall()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	if(!g_Config.m_QmFreezeChatEnabled || !g_Config.m_QmFreezeChatEmoticon)
		return;

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		// Only check for active dummy
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;

		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId < 0)
			continue;

		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active)
			continue;

		// Check if player is in death tile
		vec2 Pos = vec2(Char.m_Cur.m_X, Char.m_Cur.m_Y);
		int Index = Collision()->GetPureMapIndex(Pos);
		int TileIndex = Collision()->GetTileIndex(Index);
		bool IsInDeath = TileIndex == TILE_DEATH;

		// Detect entering death (transition from not in death to in death)
		if(IsInDeath && !m_aWasInDeath[Dummy])
		{
			int64_t Now = time_get();
			int64_t FreqMs = time_freq() / 1000;

			// Send emoticon (with 3 second cooldown)
			if(Now - m_aLastWaterHeartTime[Dummy] > 3000 * FreqMs)
			{
				GameClient()->m_Emoticon.Emote(g_Config.m_QmFreezeChatEmoticonId);
				m_aLastWaterHeartTime[Dummy] = Now;
			}
		}

		m_aWasInDeath[Dummy] = IsInDeath;
	}
}
