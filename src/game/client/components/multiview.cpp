#include "multiview.h"

#include <base/vmath.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <game/client/components/camera.h>
#include <game/client/components/spectator.h>
#include <game/client/gameclient.h>

#include <algorithm>
#include <limits>

static float MapValue(float MaxValue, float MinValue, float MaxRange, float MinRange, float Value)
{
	return (MaxRange - MinRange) / (MaxValue - MinValue) * (Value - MinValue) + MinRange;
}

CMultiView::CMultiView()
{
	OnReset();
}

void CMultiView::OnReset()
{
	m_Targets.Reset();
	m_Team = 0;
	m_ShowHud = false;
	m_OnlyOnePlayer = false;
	m_IsInit = false;
	m_Teleported = false;
	m_OldPos = vec2(0.0f, 0.0f);
	m_OldPersonalZoom = 0.0f;
	m_SecondChance = 0.0f;
	m_OldCameraDistance = 0.0f;
	m_PersonalZoom = 0.0f;
	m_Activated = false;
	m_IsInit = false;
}

void CMultiView::Reset()
{
	GameClient()->m_Camera.SetZoom(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), g_Config.m_ClSmoothZoomTime, true);
	OnReset();
}

void CMultiView::OnKillMessage(const CNetMsg_Sv_KillMsg *pKillMessage)
{
	if(g_Config.m_SvSoloServer || g_Config.m_SvTeam == SV_TEAM_FORCED_SOLO || GameClient()->m_GameInfo.m_Pvp || !m_Targets.Any() || m_Team != 0 ||
		!IsViewed(pKillMessage->m_Victim) || GameClient()->m_aClients[pKillMessage->m_Victim].m_Spec || m_OnlyOnePlayer)
	{
		return;
	}

	// if we are spectating a static id set (team 0) and somebody killed, and its not a guy in solo, we remove them from the list
	// never remove players from the list if it is a pvp server or a solo map
	m_Targets.Set(pKillMessage->m_Victim, false);

	// if everyone of a team killed, we have no ids to spectate anymore, so we disable multi view
	if(!m_Targets.Any())
	{
		Reset();
		return;
	}

	// the "main" tee killed, search a new one
	if(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != pKillMessage->m_Victim)
	{
		return;
	}

	int NewClientId = FindFirstViewed();
	if(NewClientId == SPEC_FREEVIEW)
	{
		return;
	}

	ClearView(NewClientId);
	ViewPlayer(NewClientId);
	GameClient()->m_Spectator.Spectate(NewClientId);
}

void CMultiView::OnMessage(int MsgType, void *pRawMsg)
{
	switch(MsgType)
	{
	case NETMSGTYPE_SV_KILLMSG:
		OnKillMessage(static_cast<CNetMsg_Sv_KillMsg *>(pRawMsg));
		break;
	}
}

void CMultiView::UpdateActivation()
{
	// check if multi view got activated
	if(m_IsInit || !m_Activated)
		return;

	int TeamId = 0;
	if(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId >= 0 && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < MAX_CLIENTS)
		TeamId = GameClient()->m_Teams.Team(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId);

	if(TeamId > MAX_CLIENTS || TeamId < 0)
		TeamId = 0;

	if(!Init(TeamId))
	{
		Reset();
	}
}

void CMultiView::CheckReset()
{
	if(!m_Activated && m_IsInit)
		Reset();
}

bool CMultiView::Init(int Team)
{
	float Width, Height;
	m_Targets.Reset();
	m_IsInit = true;

	// get the current view coordinates
	Graphics()->CalcScreenParams(Graphics()->ScreenAspect(), GameClient()->m_Camera.m_Zoom, &Width, &Height);
	vec2 AxisX = vec2(GameClient()->m_Camera.m_Center.x - (Width / 2.0f), GameClient()->m_Camera.m_Center.x + (Width / 2.0f));
	vec2 AxisY = vec2(GameClient()->m_Camera.m_Center.y - (Height / 2.0f), GameClient()->m_Camera.m_Center.y + (Height / 2.0f));

	if(Team > 0)
	{
		m_Team = Team;
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			if(GameClient()->m_Teams.Team(ClientId) == Team)
			{
				ViewPlayer(ClientId);
			}
		}
	}
	else
	{
		// we want to allow spectating players in teams directly if there is no other team on screen
		// to do that, -1 is used temporarily for "we don't know which team to spectate yet"
		m_Team = -1;

		int Count = 0;
		for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
		{
			vec2 PlayerPos;

			// get the position of the player
			if(GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
				PlayerPos = vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y);
			else if(GameClient()->m_aClients[ClientId].m_Spec)
				PlayerPos = GameClient()->m_aClients[ClientId].m_SpecChar;
			else
				continue;

			// skip players that aren't in view
			if(PlayerPos.x <= AxisX.x || PlayerPos.x >= AxisX.y || PlayerPos.y <= AxisY.x || PlayerPos.y >= AxisY.y)
				continue;

			if(m_Team == -1)
			{
				// use the current player's team for now, but it might switch to team 0 if any other team is found
				m_Team = GameClient()->m_Teams.Team(ClientId);
			}
			else if(m_Team != 0 && GameClient()->m_Teams.Team(ClientId) != m_Team)
			{
				// mismatched teams; remove all previously added players again and switch to team 0 instead
				ClearViews();
				m_Team = 0;
			}

			ViewPlayer(ClientId);
			Count++;
		}

		// might still be -1 if not a single player was in view; fallback to team 0 in that case
		if(m_Team == -1)
			m_Team = 0;

		// we are spectating only one player
		m_OnlyOnePlayer = Count == 1;
	}

	if(m_Targets.Any())
	{
		int SpectatorId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;
		int NewSpectatorId = SPEC_FREEVIEW;

		vec2 CurPosition = GameClient()->m_Camera.m_Center;
		if(SpectatorId >= 0 && SpectatorId < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[SpectatorId].m_Active)
		{
			const CNetObj_Character &CurCharacter = GameClient()->m_Snap.m_aCharacters[SpectatorId].m_Cur;
			CurPosition.x = CurCharacter.m_X;
			CurPosition.y = CurCharacter.m_Y;
		}

		float ClosestDistance = std::numeric_limits<float>::max();
		const auto &Scene = GameClient()->Scene();
		const auto &Players = Scene.HasRelations() ? Scene.Players() : Scene.PositionCandidates(true);
		for(const int ClientId : Players)
		{
			if(!IsViewed(ClientId) || !GameClient()->m_Snap.m_apPlayerInfos[ClientId] || GameClient()->m_Snap.m_apPlayerInfos[ClientId]->m_Team == TEAM_SPECTATORS || GameClient()->m_Teams.Team(ClientId) != m_Team)
				continue;

			vec2 PlayerPos;
			if(GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
				PlayerPos = Scene.Position(ClientId);
			else if(GameClient()->m_aClients[ClientId].m_Spec) // tee is in spec
				PlayerPos = GameClient()->m_aClients[ClientId].m_SpecChar;
			else
				continue;

			const float Distance = distance(CurPosition, PlayerPos);
			if(NewSpectatorId == SPEC_FREEVIEW || Distance < ClosestDistance)
			{
				NewSpectatorId = ClientId;
				ClosestDistance = Distance;
			}
		}

		if(NewSpectatorId != SPEC_FREEVIEW)
			GameClient()->m_Spectator.Spectate(NewSpectatorId);
		return true;
	}
	return false;
}

void CMultiView::UpdateView()
{
	const auto Frame = m_Targets.Update(GameClient()->Scene(), GameClient()->m_Snap, GameClient()->m_aClients, GameClient()->m_Teams,
		m_Team, g_Config.m_ClDummy, m_OldPos, Client()->LocalTime(), [this](int Id) { GameClient()->m_Spectator.Spectate(Id); });
	const int AmountPlayers = Frame.m_Count;
	const vec2 MinPos = Frame.m_Min;
	const vec2 MaxPos = Frame.m_Max;

	// if we have found no players, we disable multi view
	if(AmountPlayers == 0)
	{
		if(m_SecondChance == 0.0f)
		{
			m_SecondChance = Client()->LocalTime() + 0.3f;
		}
		else if(m_SecondChance < Client()->LocalTime())
		{
			Reset();
		}
		return;
	}
	else if(m_SecondChance != 0.0f)
	{
		m_SecondChance = 0.0f;
	}

	m_OnlyOnePlayer = m_Targets.Single();

	vec2 TargetPos = vec2((MinPos.x + MaxPos.x) / 2.0f, (MinPos.y + MaxPos.y) / 2.0f);
	// dont hide the position hud if its only one player
	m_ShowHud = AmountPlayers == 1;
	// get the average velocity
	float AvgVel = std::clamp(Frame.m_SumVel / AmountPlayers, 0.0f, 1000.0f);

	if(m_OldPersonalZoom == m_PersonalZoom)
		GameClient()->m_Camera.SetZoom(CalculateZoom(MinPos, MaxPos, AvgVel), g_Config.m_ClMultiViewZoomSmoothness, false);
	else
		GameClient()->m_Camera.SetZoom(CalculateZoom(MinPos, MaxPos, AvgVel), 50, false);

	GameClient()->m_Snap.m_SpecInfo.m_Position = m_OldPos + ((TargetPos - m_OldPos) * CalculateMultiplier(TargetPos));
	m_OldPos = GameClient()->m_Snap.m_SpecInfo.m_Position;
	GameClient()->m_Snap.m_SpecInfo.m_UsePosition = true;
}

float CMultiView::CalculateMultiplier(vec2 TargetPos)
{
	float MaxCameraDist = 200.0f;
	float MinCameraDist = 20.0f;
	float MaxVel = g_Config.m_ClMultiViewSensitivity / 150.0f;
	float MinVel = 0.007f;
	float CurrentCameraDistance = distance(m_OldPos, TargetPos);
	float UpperLimit = 1.0f;

	if(m_Teleported && CurrentCameraDistance <= 100.0f)
		m_Teleported = false;

	// somebody got teleported very likely
	if((m_Teleported || CurrentCameraDistance - m_OldCameraDistance > 100.0f) && m_OldCameraDistance != 0.0f)
	{
		UpperLimit = 0.1f; // dont try to compensate it by flickering
		m_Teleported = true;
	}
	m_OldCameraDistance = CurrentCameraDistance;

	return std::clamp(MapValue(MaxCameraDist, MinCameraDist, MaxVel, MinVel, CurrentCameraDistance), MinVel, UpperLimit);
}

float CMultiView::CalculateZoom(vec2 MinPos, vec2 MaxPos, float Vel)
{
	float Ratio = Graphics()->ScreenAspect();
	float ZoomX = 0.0f, ZoomY;

	// only calc two axis if the aspect ratio is not 1:1
	if(Ratio != 1.0f)
		ZoomX = (0.001309f - 0.000328f * Ratio) * (MaxPos.x - MinPos.x) + (0.741413f - 0.032959f * Ratio);

	// calculate the according zoom with linear function
	ZoomY = 0.001309f * (MaxPos.y - MinPos.y) + 0.741413f;
	// choose the highest zoom
	float Zoom = std::max(ZoomX, ZoomY);
	// zoom out to maximum 10 percent of the current zoom for 70 velocity
	float Diff = std::clamp(MapValue(70.0f, 15.0f, Zoom * 0.10f, 0.0f, Vel), 0.0f, Zoom * 0.10f);
	// zoom should stay between 1.1 and 20.0
	Zoom = std::clamp(Zoom + Diff, 1.1f, 20.0f);
	// dont go below default zoom
	Zoom = std::max(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), Zoom);
	// add the user preference
	Zoom -= Zoom * 0.1f * m_PersonalZoom;
	m_OldPersonalZoom = m_PersonalZoom;

	return Zoom;
}
