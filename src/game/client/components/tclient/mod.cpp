#include "mod.h"

#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/components/tclient/qm_mod_weapon_text.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

static constexpr const float MOD_WEAPON_TIME = 1.5f;

void CMod::OnConsoleInit()
{
	Console()->Chain(
		"+fire", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			((CMod *)pUserData)->OnFire(pResult->GetInteger(0));
		},
		this);
}

void CMod::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	Graphics()->TextureClear();

	// Mod Weapon
	if(Client()->State() == IClient::STATE_ONLINE && m_ModWeaponActiveId >= 0 && m_ModWeaponActiveTimeLeft > 0.0f)
	{
		const auto &Player = GameClient()->m_aClients[m_ModWeaponActiveId];
		if(
			GameClient()->m_Menus.IsActive() || // In escape
			GameClient()->m_Chat.IsActive() || // In chat
			GameClient()->m_GameConsole.IsActive() || // In console
			!Player.m_Active || // In spectator
			g_Config.m_QmModWeaponCommand[0] == '\0') // Not active or empty command
		{
			m_ModWeaponActiveId = -1;
		}
		else
		{
			const float Delta = GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt;
			if(Delta < 1.0f / 30.0f) // Don't do anything if lagging
			{
				m_ModWeaponActiveTimeLeft -= Delta;
				if(m_ModWeaponActiveTimeLeft <= 0.0f)
				{
					m_ModWeaponActiveTimeLeft = 0.0f;
					ModWeapon(m_ModWeaponActiveId);
					m_ModWeaponActiveId = -1;
				}
			}
			float Y = Player.RenderPos().y + 20.0f;
			{
				char aBuf[32];
				str_format(aBuf, sizeof(aBuf), "%.2f", m_ModWeaponActiveTimeLeft);
				const auto Color = color_cast<ColorRGBA>(ColorHSLA(m_ModWeaponActiveTimeLeft / MOD_WEAPON_TIME, 0.5f, 0.5f, 1.0f));
				const auto Height = QmRenderModWeaponText(*TextRender(), aBuf, 25.0f, {Player.RenderPos().x, Y}, Color);
				if(Height)
					Y += *Height + 15.0f;
			}
			QmRenderModWeaponText(*TextRender(), g_Config.m_QmModWeaponCommand, 15.0f, {Player.RenderPos().x, Y}, {1, 1, 1, 1});
		}
	}

	// Hitboxes
	if(g_Config.m_QmShowPlayerHitBoxes > 0 && !GameClient()->IsFngServer())
	{
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		auto RenderHitbox = [&](vec2 Position, float Alpha) {
			if(Alpha <= 0.0f)
				return;
			const float RadiusInner = 16.0f;
			const float RadiusOuter = 30.0f;
			Graphics()->QuadsBegin();
			Graphics()->SetColor(ColorRGBA(0.0f, 1.0f, 0.0f, 0.2f * Alpha));
			Graphics()->DrawCircle(Position.x, Position.y, RadiusInner, 20);
			Graphics()->DrawCircle(Position.x, Position.y, RadiusOuter, 20);
			Graphics()->QuadsEnd();
			IEngineGraphics::CLineItem aLines[] = {
				{Position.x, Position.y - RadiusOuter, Position.x, Position.y + RadiusOuter},
				{Position.x - RadiusOuter, Position.y, Position.x + RadiusOuter, Position.y},
			};
			Graphics()->LinesBegin();
			Graphics()->SetColor(ColorRGBA(1.0f, 0.0f, 0.0f, 0.8f * Alpha));
			Graphics()->LinesDraw(aLines, std::size(aLines));
			Graphics()->LinesEnd();
		};

		for(int ClientId : GameClient()->Scene().Characters())
		{
			const auto &Player = GameClient()->m_aClients[ClientId];
			if(!Player.m_Active || Player.m_Team < 0)
				continue;

			if(!(in_range(Player.RenderPos().x, ScreenX0, ScreenX1) && in_range(Player.RenderPos().y, ScreenY0, ScreenY1)))
				continue;

			float Alpha = 1.0f;
			if(GameClient()->IsOtherTeam(ClientId))
				Alpha *= (float)g_Config.m_ClShowOthersAlpha / 100.0f;

			RenderHitbox(Player.RenderPos(), Alpha);

			if(g_Config.m_QmShowPlayerHitBoxes > 1)
			{
				// From CPlayers::RenderPlayer
				vec2 ShadowPosition = GameClient()->ServerPosition(ClientId, Client()->IntraGameTick(g_Config.m_ClDummy));
				RenderHitbox(ShadowPosition, Alpha * 0.75f);
			}
		}
	}
}

void CMod::OnStateChange(int NewState, int OldState)
{
	m_ModWeaponActiveId = -1;
	m_ModWeaponActiveTimeLeft = -1.0f;
}

void CMod::ModWeapon(int Id)
{
	char aBuf[256];

	const auto &Player = GameClient()->m_aClients[Id];
	if(!Player.m_Active)
		return;

	str_format(aBuf, sizeof(aBuf), Localize("Enable mod weapon on %d: %s"), Player.ClientId(), Player.m_aName);
	GameClient()->Echo(aBuf);

	str_format(aBuf, sizeof(aBuf), "%s %d", g_Config.m_QmModWeaponCommand, Id);
	Console()->ExecuteLine(aBuf);
}

void CMod::OnFire(bool Pressed)
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	if(!Pressed)
	{
		m_ModWeaponActiveId = -1;
		return;
	}
	if(m_ModWeaponActiveId >= 0)
		return;
	if(g_Config.m_QmModWeapon == 0)
		return;
	if(!Client()->RconAuthed())
		return;
	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;
	if(LocalClientId < 0 || LocalClientId >= MAX_CLIENTS)
		return;
	const auto &Player = GameClient()->m_aClients[LocalClientId];
	if(!Player.m_Active)
		return;
	// 空间查询只剔除范围外的玩家。保留原来的距离、角度打分与同分时 ID 升序。
	const bool Spectating = GameClient()->m_Snap.m_SpecInfo.m_Active || Player.m_Team == TEAM_SPECTATORS;
	const vec2 Pos = Spectating ? GameClient()->m_Camera.m_Center : Player.RenderPos();
	const vec2 Angle = Spectating ? vec2(0, 0) : normalize(GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy]);
	const float MaxRange = Spectating ? 250.0f : 750.0f;
	int BestId = -1;
	float BestScore = -INFINITY;
	GameClient()->VisitNearbyPlayers(Pos, Pos, MaxRange, [&](int Id) {
		if(!GameClient()->Scene().Characters().Contains(Id))
			return;
		if(!Spectating && (LocalClientId == Id || GameClient()->IsOtherTeam(Id)))
			return;
		const vec2 Other = GameClient()->Scene().Position(Id);
		const float PosDelta = distance(Other, Pos);
		if(PosDelta > MaxRange)
			return;
		float Score = MaxRange - PosDelta;
		if(!Spectating)
		{
			const float AngleDelta = dot(normalize(Other - Pos), Angle);
			if(AngleDelta < 0.9f)
				return;
			Score = (AngleDelta - 1.0f) * 10.0f * MaxRange + Score;
		}
		if(Score > BestScore)
		{
			BestScore = Score;
			BestId = Id;
		}
	});
	if(BestId < 0)
		return;
	m_ModWeaponActiveId = BestId;
	m_ModWeaponActiveTimeLeft = MOD_WEAPON_TIME;
}
