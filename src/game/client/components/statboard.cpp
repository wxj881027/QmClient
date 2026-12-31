#include <base/log.h>

#include <engine/graphics.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/animstate.h>
#include <game/client/components/motd.h>
#include <game/client/components/statboard.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

CStatboard::CStatboard()
{
	m_Active = false;
	m_ScreenshotTaken = false;
	m_ScreenshotTime = -1;
}

void CStatboard::OnReset()
{
	m_Order.Invalidate();
	m_StatsDirty = true;
	for(auto &Stat : GameClient()->m_aStats)
		Stat.Reset();
	m_Active = false;
	m_ScreenshotTaken = false;
	m_ScreenshotTime = -1;
}

void CStatboard::OnRelease()
{
	m_Active = false;
}

void CStatboard::ConKeyStats(IConsole::IResult *pResult, void *pUserData)
{
	((CStatboard *)pUserData)->m_Active = pResult->GetInteger(0) != 0;
}

void CStatboard::OnConsoleInit()
{
	Console()->Register("+statboard", "", CFGFLAG_CLIENT, ConKeyStats, this, "Show stats");
}

bool CStatboard::IsActive() const
{
	return m_Active;
}

void CStatboard::OnMessage(int MsgType, void *pRawMsg)
{
	if(GameClient()->m_SuppressEvents)
		return;

	if(MsgType == NETMSGTYPE_SV_KILLMSG)
	{
		m_StatsDirty = true;
		CNetMsg_Sv_KillMsg *pMsg = (CNetMsg_Sv_KillMsg *)pRawMsg;
		CGameClient::CClientStats *pStats = GameClient()->m_aStats;

		pStats[pMsg->m_Victim].m_Deaths++;
		pStats[pMsg->m_Victim].m_CurrentSpree = 0;
		if(pMsg->m_Weapon >= 0)
			pStats[pMsg->m_Victim].m_aDeathsFrom[pMsg->m_Weapon]++;
		if(pMsg->m_Victim != pMsg->m_Killer)
		{
			pStats[pMsg->m_Killer].m_Frags++;
			pStats[pMsg->m_Killer].m_CurrentSpree++;

			if(pStats[pMsg->m_Killer].m_CurrentSpree > pStats[pMsg->m_Killer].m_BestSpree)
				pStats[pMsg->m_Killer].m_BestSpree = pStats[pMsg->m_Killer].m_CurrentSpree;
			if(pMsg->m_Weapon >= 0)
				pStats[pMsg->m_Killer].m_aFragsWith[pMsg->m_Weapon]++;
		}
		else
		{
			pStats[pMsg->m_Victim].m_Suicides++;
		}
	}
	else if(MsgType == NETMSGTYPE_SV_KILLMSGTEAM)
	{
		m_StatsDirty = true;
		CNetMsg_Sv_KillMsgTeam *pMsg = (CNetMsg_Sv_KillMsgTeam *)pRawMsg;
		CGameClient::CClientStats *pStats = GameClient()->m_aStats;

		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(GameClient()->m_Teams.Team(i) == pMsg->m_Team)
			{
				pStats[i].m_Deaths++;
				pStats[i].m_Suicides++;
			}
		}
	}
	else if(MsgType == NETMSGTYPE_SV_CHAT)
	{
		CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
		if(pMsg->m_ClientId < 0)
		{
			const char *p, *t;
			const char *pLookFor = "flag was captured by '";
			if((p = str_find(pMsg->m_pMessage, pLookFor)))
			{
				char aName[MAX_NAME_LENGTH];
				p += str_length(pLookFor);
				t = str_rchr(p, '\'');

				if(t <= p)
					return;
				str_truncate(aName, sizeof(aName), p, t - p);

				for(int i = 0; i < MAX_CLIENTS; i++)
				{
					if(!GameClient()->m_aStats[i].IsActive())
						continue;

					if(str_comp(GameClient()->m_aClients[i].m_aName, aName) == 0)
					{
						GameClient()->m_aStats[i].m_FlagCaptures++;
						break;
					}
				}
			}
		}
	}
}

void CStatboard::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if((g_Config.m_ClAutoStatboardScreenshot || g_Config.m_ClAutoCSV) && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		if(m_ScreenshotTime < 0 && GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER)
			m_ScreenshotTime = time_get() + time_freq() * 3;
		if(m_ScreenshotTime > -1 && m_ScreenshotTime < time_get())
			m_Active = true;
		if(!m_ScreenshotTaken && m_ScreenshotTime > -1 && m_ScreenshotTime + time_freq() / 5 < time_get())
		{
			if(g_Config.m_ClAutoStatboardScreenshot)
				AutoStatScreenshot();
			if(g_Config.m_ClAutoCSV)
				AutoStatCSV();
			m_ScreenshotTaken = true;
		}
	}

	if(IsActive())
		RenderGlobalStats();
}

std::span<const int> CStatboard::PlayerRows()
{
	const auto &Snap = GameClient()->m_Snap;
	const auto ActiveTeam = [&](int Id) {
		return GameClient()->m_aStats[Id].IsActive() ? GameClient()->m_aClients[Id].m_Team : TEAM_SPECTATORS;
	};
	if(m_Order.Prepare(GameClient()->Scene().Revision(), GameClient()->IsTeamPlay(), Snap.m_apInfoByScore, ActiveTeam))
		m_StatsDirty = true;
	return m_Order.Indices();
}

void CStatboard::RenderGlobalStats()
{
	const float StatboardWidth = 400 * 3.0f * Graphics()->ScreenAspect();
	const float StatboardHeight = 400 * 3.0f;
	float StatboardContentWidth = 260.0f;
	float StatboardContentHeight = 750.0f;

	const auto Rows = PlayerRows();
	const int NumPlayers = static_cast<int>(Rows.size());
	if(NumPlayers > MAX_VISIBLE_ROWS)
		return;

	//clear motd if it is active
	if(GameClient()->m_Motd.IsActive())
		GameClient()->m_Motd.Clear();

	bool GameWithFlags = GameClient()->m_Snap.m_pGameInfoObj &&
			     GameClient()->m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS;

	StatboardContentWidth += 7 * 85 + 95; // Suicides 95; other labels 85

	if(GameWithFlags)
		StatboardContentWidth += 150; // Grabs & Flags

	// 击杀消息会在两个快照间到达。每分钟击杀数还依赖当前游戏时钟，暂停或回放跳转时也按实际值刷新。
	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	const int TickSpeed = Client()->GameTickSpeed();
	if(m_StatsDirty || m_LastTick != Tick || m_LastTickSpeed != TickSpeed)
	{
		if(m_StatsDirty)
			m_aDisplayWeapon.fill(false);
		for(int i = 0; i < NumPlayers; ++i)
		{
			const int Id = GameClient()->m_Snap.m_apInfoByScore[Rows[i]]->m_ClientId;
			const auto &Stats = GameClient()->m_aStats[Id];
			auto &Text = m_aRowText[i];
			if(m_StatsDirty)
			{
				Text.UpdateFrags(Stats.m_Frags, Stats.m_Deaths);
				for(int j = 0; j < NUM_WEAPONS; ++j)
					m_aDisplayWeapon[j] = m_aDisplayWeapon[j] || Stats.m_aFragsWith[j] || Stats.m_aDeathsFrom[j];
			}
			Text.UpdateFpm(Stats.GetFPM(Tick, TickSpeed));
		}
		m_LastTick = Tick;
		m_LastTickSpeed = TickSpeed;
		m_StatsDirty = false;
	}
	for(bool DisplayWeapon : m_aDisplayWeapon)
		if(DisplayWeapon)
			StatboardContentWidth += 80;

	float x = StatboardWidth / 2 - StatboardContentWidth / 2;
	float y = 200.0f;

	Graphics()->MapScreen(0, 0, StatboardWidth, StatboardHeight);

	{
		SRoundedSurfaceParams StatboardSurface;
		StatboardSurface.m_Radius = 17.0f;
		StatboardSurface.m_Corners = IGraphics::CORNER_ALL;
		DrawRoundedSurface(Ui(), CUIRect{x - 10.f, y - 10.f, StatboardContentWidth, StatboardContentHeight}, ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), ColorRGBA(), StatboardSurface);
	}

	int px = 325;

	TextRender()->Text(x + 10, y - 5, 22.0f, Localize("Name"), -1.0f);
	const char *apHeaders[] = {
		Localize("Frags"), Localize("Deaths"), Localize("Suicides"),
		Localize("Ratio"), Localize("Net"), Localize("FPM"),
		Localize("Spree"), Localize("Best"), Localize("Grabs")};
	for(int i = 0; i < 9; i++)
	{
		if(i == 2)
			px += 10.0f; // Suicides
		if(i == 8 && !GameWithFlags) // Don't draw "Grabs" in game with no flag
			continue;
		const float TextWidth = TextRender()->TextWidth(22.0f, apHeaders[i], -1, -1.0f);
		TextRender()->Text(x + px - TextWidth, y - 5, 22.0f, apHeaders[i], -1.0f);
		px += 85;
	}

	px -= 40;
	for(int i = 0; i < NUM_WEAPONS; i++)
	{
		if(!m_aDisplayWeapon[i])
			continue;
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteBody, ScaleX, ScaleY);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeapons[i]);
		Graphics()->QuadsBegin();
		if(i == 0)
			Graphics()->DrawSprite(x + px, y + 10, g_pData->m_Weapons.m_aId[i].m_VisualSize * 0.8f * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * 0.8f * ScaleY);
		else
			Graphics()->DrawSprite(x + px, y + 10, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleX, g_pData->m_Weapons.m_aId[i].m_VisualSize * ScaleY);
		px += 80;
		Graphics()->QuadsEnd();
	}

	if(GameWithFlags)
	{
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteFlagRed);
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(SPRITE_FLAG_RED, ScaleX, ScaleY);
		Graphics()->QuadsBegin();
		Graphics()->QuadsSetRotation(0.78f);
		Graphics()->DrawSprite(x + px, y + 15, 48 * ScaleX, 48 * ScaleY);
		Graphics()->QuadsEnd();
	}

	y += 29.0f;

	float FontSize = 24.0f;
	float LineHeight = 50.0f;
	float TeeSizemod = 0.8f;
	float ContentLineOffset = LineHeight * 0.05f;

	if(NumPlayers > 16)
	{
		FontSize = 20.0f;
		LineHeight = 22.0f;
		TeeSizemod = 0.34f;
		ContentLineOffset = 0;
	}
	else if(NumPlayers > 14)
	{
		FontSize = 24.0f;
		LineHeight = 40.0f;
		TeeSizemod = 0.7f;
	}

	const auto LabelScope = scoreboard_score::SLabelScope::Current(*GameClient(), g_Config.m_QmStreamerFilterWords != 0);
	for(int j = 0; j < NumPlayers; j++)
	{
		const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apInfoByScore[Rows[j]];
		const CGameClient::CClientStats *pStats = &GameClient()->m_aStats[pInfo->m_ClientId];

		if(GameClient()->m_Snap.m_LocalClientId == pInfo->m_ClientId || (GameClient()->m_Snap.m_SpecInfo.m_Active && pInfo->m_ClientId == GameClient()->m_Snap.m_SpecInfo.m_SpectatorId))
		{
			// background so it's easy to find the local player
			Graphics()->DrawRect(x - 10, y + ContentLineOffset / 2, StatboardContentWidth, LineHeight - ContentLineOffset, ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f), IGraphics::CORNER_NONE, 0.0f);
		}

		STeeDrawInfo Teeinfo(GameClient()->m_aClients[pInfo->m_ClientId].m_RenderInfo, pInfo->m_ClientId == GameClient()->m_Snap.m_LocalClientId);
		Teeinfo.m_Size *= TeeSizemod;

		RenderTools()->RenderIdleTeeAtCenter(Teeinfo, vec2(x + Teeinfo.m_Size / 2, y + LineHeight / 2.0f), EMOTE_NORMAL, vec2(1, 0));

		CTextCursor Cursor;
		Cursor.SetPosition(vec2(x + 64, y + (LineHeight * 0.95f - FontSize) / 2.f));
		Cursor.m_FontSize = FontSize;
		Cursor.m_Flags |= TEXTFLAG_STOP_AT_END;
		Cursor.m_LineWidth = 220;
		auto &Text = m_aRowText[j];
		Text.m_Name.Prepare(*GameClient(), pInfo->m_ClientId, LabelScope);
		TextRender()->TextEx(&Cursor, Text.m_Name.m_aName, -1);

		px = 325;
		const float TextY = y + (LineHeight * 0.95f - FontSize) / 2.f;
		const auto DrawRight = [&](const char *pText) {
			const float Width = TextRender()->TextWidth(FontSize, pText, -1, -1.0f);
			TextRender()->Text(x - Width + px, TextY, FontSize, pText, -1.0f);
			px += 85;
		};
		DrawRight(Text.m_aFrags);
		DrawRight(Text.m_aDeaths);
		px += 10;
		DrawRight(Text.m_Suicides.Get(pStats->m_Suicides));
		DrawRight(Text.m_aRatio);
		DrawRight(Text.m_aNet);
		DrawRight(Text.m_aFpm);
		DrawRight(Text.m_Spree.Get(pStats->m_CurrentSpree));
		DrawRight(Text.m_Best.Get(pStats->m_BestSpree));
		if(GameWithFlags)
			DrawRight(Text.m_Grabs.Get(pStats->m_FlagGrabs));

		px -= 40;
		for(int i = 0; i < NUM_WEAPONS; ++i)
		{
			if(!m_aDisplayWeapon[i])
				continue;
			const char *pWeapon = Text.Weapon(i, pStats->m_aFragsWith[i], pStats->m_aDeathsFrom[i]);
			const float Width = TextRender()->TextWidth(FontSize, pWeapon, -1, -1.0f);
			TextRender()->Text(x + px - Width / 2, TextY, FontSize, pWeapon, -1.0f);
			px += 80;
		}
		if(GameWithFlags)
			DrawRight(Text.m_Captures.Get(pStats->m_FlagCaptures));
		y += LineHeight;
	}
}

void CStatboard::AutoStatScreenshot()
{
	if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
		Client()->AutoStatScreenshot_Start();
}

void CStatboard::AutoStatCSV()
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	char aDate[20], aFilename[IO_MAX_PATH_LENGTH];
	str_timestamp(aDate, sizeof(aDate));
	str_format(aFilename, sizeof(aFilename), "screenshots/auto/stats_%s.csv", aDate);
	bool Saved = false;
	try
	{
		Saved = FormatStats().Save(*Storage(), aFilename);
	}
	catch(...)
	{
		// 格式化失败时完整候选尚未生成。
	}
	if(Saved)
		Client()->AutoCSV_Start();
	else
		log_warn("statboard", "could not save automatic CSV '%s'", aFilename);
}

CStatboardCsv CStatboard::FormatStats()
{
	const CServerInfo &CurrentServerInfo = Client()->ServerInfo();
	CStatboardCsv Csv(CurrentServerInfo.m_aName, CurrentServerInfo.m_aGameType, CurrentServerInfo.m_aMap);

	const bool GameWithFlags = GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS);
	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	const int TickSpeed = Client()->GameTickSpeed();
	for(const int Index : PlayerRows())
	{
		const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apInfoByScore[Index];
		const int ClientId = pInfo->m_ClientId;
		const auto &ClientData = GameClient()->m_aClients[ClientId];
		const auto &Stats = GameClient()->m_aStats[ClientId];
		Csv.AddPlayer({
			.m_Local = GameClient()->m_Snap.m_LocalClientId == ClientId ||
				   (GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == ClientId),
			.m_Team = ClientData.m_Team,
			.m_Name = ClientData.m_aName,
			.m_Clan = ClientData.m_aClan,
			.m_Score = std::clamp(pInfo->m_Score, -999, 999),
			.m_Frags = Stats.m_Frags,
			.m_Deaths = Stats.m_Deaths,
			.m_Suicides = Stats.m_Suicides,
			.m_Fpm = Stats.GetFPM(Tick, TickSpeed),
			.m_Spree = Stats.m_CurrentSpree,
			.m_BestSpree = Stats.m_BestSpree,
			.m_FragsWith = Stats.m_aFragsWith,
			.m_DeathsFrom = Stats.m_aDeathsFrom,
			.m_GameWithFlags = GameWithFlags,
			.m_FlagGrabs = Stats.m_FlagGrabs,
			.m_FlagCaptures = Stats.m_FlagCaptures,
		});
	}
	return Csv;
}
