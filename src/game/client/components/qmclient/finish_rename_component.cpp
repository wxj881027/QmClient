#include "finish_rename_component.h"

#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

void CQmFinishRename::OnUpdate()
{
	DoFinishCheck();
}

void CQmFinishRename::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
	{
		m_FinishTextTimeout = 0.0f;
		ResetFinishRenameState();
	}
}

void CQmFinishRename::ResetFinishRenameState(int Dummy)
{
	const int First = Dummy < 0 ? 0 : Dummy;
	const int Last = Dummy < 0 ? NUM_DUMMIES : Dummy + 1;
	for(int i = First; i < Last; ++i)
	{
		m_aFinishRenamePending[i] = false;
		m_aFinishRenameAttempts[i] = 0;
		m_aFinishRenamePendingSince[i] = 0;
		m_aaFinishRenameTarget[i][0] = '\0';
	}
}

void CQmFinishRename::DoFinishCheck()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		ResetFinishRenameState();
		return;
	}
	if(g_Config.m_QmChangeNameNearFinish <= 0)
	{
		m_FinishTextTimeout = 0.0f;
		ResetFinishRenameState();
		return;
	}
	m_FinishTextTimeout -= Client()->RenderFrameTime();
	if(m_FinishTextTimeout > 0.0f)
		return;
	m_FinishTextTimeout = 1.0f;
	static constexpr int FinishTileRadius = 10;
	static const std::array<float, FinishTileRadius * 2 + 1> s_aFinishArcHeights = []() {
		std::array<float, FinishTileRadius * 2 + 1> aHeights{};
		// 两端的高度为零，避免浮点 sin(pi) 略小于零。
		for(int i = 1; i < FinishTileRadius * 2; ++i)
		{
			aHeights[i] = std::ceil(std::pow(std::sin((float)i * pi / 2.0f / (float)FinishTileRadius), 0.5f) * pi / 2.0f * (float)FinishTileRadius);
		}
		return aHeights;
	}();

	// Check for finish tile.
	const auto &NearFinishTile = [this](vec2 Pos, int Tile) -> bool {
		const CCollision *pCollision = GameClient()->Collision();
		if(!pCollision)
			return false;
		for(int i = 0; i <= FinishTileRadius * 2; ++i)
		{
			const float h = s_aFinishArcHeights[i];
			const vec2 Pos1 = vec2(Pos.x + (float)(i - FinishTileRadius) * 32.0f, Pos.y - h);
			const vec2 Pos2 = vec2(Pos.x + (float)(i - FinishTileRadius) * 32.0f, Pos.y + h);
			std::vector<int> vIndices = pCollision->GetMapIndices(Pos1, Pos2);
			if(vIndices.empty())
				vIndices.push_back(pCollision->GetPureMapIndex(Pos1));
			for(const int Index : vIndices)
			{
				if(Index < 0)
					continue;
				if(pCollision->GetTileIndex(Index) == Tile)
					return true;
				if(pCollision->GetFrontTileIndex(Index) == Tile)
					return true;
			}
		}
		return false;
	};
	const auto &SendUrgentRename = [this](int Conn, const char *pNewName) {
		CNetMsg_Cl_ChangeInfo Msg;
		Msg.m_pName = pNewName;
		Msg.m_pClan = Conn == 0 ? g_Config.m_PlayerClan : g_Config.m_ClDummyClan;
		Msg.m_Country = Conn == 0 ? g_Config.m_PlayerCountry : g_Config.m_ClDummyCountry;
		Msg.m_pSkin = Conn == 0 ? g_Config.m_ClPlayerSkin : g_Config.m_ClDummySkin;
		Msg.m_UseCustomColor = Conn == 0 ? g_Config.m_ClPlayerUseCustomColor : g_Config.m_ClDummyUseCustomColor;
		Msg.m_ColorBody = Conn == 0 ? g_Config.m_ClPlayerColorBody : g_Config.m_ClDummyColorBody;
		Msg.m_ColorFeet = Conn == 0 ? g_Config.m_ClPlayerColorFeet : g_Config.m_ClDummyColorFeet;
		if(Client()->SendPackMsg(Conn, &Msg, MSGFLAG_VITAL) != 0)
			return false;
		// 终点临时改名由本组件自己的 pending/超时状态管理，不能进入通用
		// SendInfo 重发路径，否则会被配置名字覆盖并重复弹通知。
		GameClient()->m_aCheckInfo[Conn] = -1;
		return true;
	};

	const int Dummy = std::clamp(g_Config.m_ClDummy, 0, NUM_DUMMIES - 1);
	const int LocalId = GameClient()->m_aLocalIds[Dummy];
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
	{
		ResetFinishRenameState(Dummy);
		return;
	}
	const auto &Player = GameClient()->m_aClients[LocalId];
	if(!Player.m_Active)
	{
		ResetFinishRenameState(Dummy);
		return;
	}
	const char *pNewName = g_Config.m_QmFinishName;
	if(!pNewName || pNewName[0] == '\0')
	{
		ResetFinishRenameState(Dummy);
		return;
	}
	if(str_comp(m_aaFinishRenameTarget[Dummy], pNewName) != 0)
	{
		str_copy(m_aaFinishRenameTarget[Dummy], pNewName, sizeof(m_aaFinishRenameTarget[Dummy]));
		m_aFinishRenamePending[Dummy] = false;
		m_aFinishRenameAttempts[Dummy] = 0;
	}
	if(str_comp(Player.m_aName, pNewName) == 0)
	{
		m_aFinishRenamePending[Dummy] = false;
		m_aFinishRenameAttempts[Dummy] = 0;
		return;
	}
	if(!NearFinishTile(Player.m_RenderPos, TILE_FINISH))
	{
		m_aFinishRenamePending[Dummy] = false;
		m_aFinishRenameAttempts[Dummy] = 0;
		return;
	}
	if(m_aFinishRenamePending[Dummy])
	{
		if(time_get() - m_aFinishRenamePendingSince[Dummy] < 8 * time_freq())
			return;
		m_aFinishRenamePending[Dummy] = false;
	}
	if(m_aFinishRenameAttempts[Dummy] >= 3 || !SendUrgentRename(Dummy, pNewName))
		return;
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), Localize("Changing name to %s near finish"), pNewName);
	GameClient()->Echo(aBuf);
	m_aFinishRenamePending[Dummy] = true;
	m_aFinishRenamePendingSince[Dummy] = time_get();
	m_aFinishRenameAttempts[Dummy]++;
}
