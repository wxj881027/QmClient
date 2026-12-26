#include "checkpoint_guide.h"

#include "checkpoint_guide_geometry.h"
#include "checkpoint_guide_render.h"
#include "modes.h"

#include <base/color.h>
#include <base/system.h>
#include <base/vmath.h>

#include <engine/client/enums.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/collision.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace
{
	bool IsGuideSwitchActive(unsigned char Number, void *pUser)
	{
		auto *pCharacter = static_cast<CCharacter *>(pUser);
		const auto &vSwitchers = pCharacter->Switchers();
		const int Team = pCharacter->Team();
		return Number < vSwitchers.size() && Team >= 0 && Team < NUM_DDRACE_TEAMS && Team != pCharacter->TeamsCore()->TeamSuper() && vSwitchers[Number].m_aStatus[Team];
	}
}

void CQmCheckpointGuide::OnReset()
{
	for(auto &Player : m_aPlayers)
	{
		Player.m_Planner.Reset();
		Player.m_ClientId = -1;
		Player.m_NextSearch = 0;
		Player.m_ObservationReady = false;
	}
	m_WasEnabled = false;
}

void CQmCheckpointGuide::OnMapLoad()
{
	OnReset();
}

void CQmCheckpointGuide::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
		OnReset();
}

void CQmCheckpointGuide::ObservePlayers()
{
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		auto &Player = m_aPlayers[Dummy];
		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if((Dummy != 0 && !Client()->DummyConnected()) || ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
		{
			Player.m_Planner.Reset();
			Player.m_ClientId = -1;
			Player.m_NextSearch = 0;
			Player.m_ObservationReady = false;
			continue;
		}
		if(Player.m_ClientId != ClientId)
		{
			Player.m_Planner.Reset();
			Player.m_ClientId = ClientId;
			Player.m_NextSearch = 0;
			Player.m_ObservationReady = false;
		}
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		int Checkpoint = -1;
		if(Character.m_HasExtendedData)
			Checkpoint = Character.m_ExtendedData.m_TeleCheckpoint;
		else if(const CCharacter *pCharacter = GameClient()->m_PredictedWorld.GetCharacterById(ClientId))
			Checkpoint = pCharacter->m_TeleCheckpoint;
		if(Player.m_Planner.Checkpoint() != Checkpoint)
			Player.m_NextSearch = 0;
		Player.m_ObservationReady = Player.m_Planner.ObserveCheckpoint(Checkpoint);
	}
}

void CQmCheckpointGuide::OnNewSnapshot()
{
	ObservePlayers();
}

void CQmCheckpointGuide::OnMessage(int MsgType, void *pRawMsg)
{
	if(MsgType != NETMSGTYPE_SV_KILLMSG && MsgType != NETMSGTYPE_SV_KILLMSGTEAM)
		return;
	for(auto &Player : m_aPlayers)
	{
		if(Player.m_ClientId < 0)
			continue;
		const bool Killed = MsgType == NETMSGTYPE_SV_KILLMSG ?
					    Player.m_ClientId == static_cast<const CNetMsg_Sv_KillMsg *>(pRawMsg)->m_Victim :
					    GameClient()->m_Teams.Team(Player.m_ClientId) == static_cast<const CNetMsg_Sv_KillMsgTeam *>(pRawMsg)->m_Team;
		if(Killed)
		{
			Player.m_Planner.Reset();
			Player.m_NextSearch = 0;
			Player.m_ObservationReady = false;
		}
	}
}

void CQmCheckpointGuide::OnRender()
{
	if(!GameClient()->m_TClient.ModeDisplay().m_CheckpointGuide)
	{
		m_WasEnabled = false;
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE || !GameClient()->m_GameInfo.m_Race || GameClient()->m_Snap.m_SpecInfo.m_Active ||
		GameClient()->m_RankGhost.IsViewModeActive() || GetQmFocusModeDecisions().m_HideGuideLines)
		return;
	if(!m_WasEnabled)
	{
		for(auto &Player : m_aPlayers)
			Player.m_NextSearch = 0;
		m_WasEnabled = true;
	}
	ObservePlayers();
	const int Dummy = std::clamp(g_Config.m_ClDummy, 0, NUM_DUMMIES - 1);
	auto &Player = m_aPlayers[Dummy];
	if(Player.m_ClientId < 0 || !Player.m_ObservationReady)
		return;
	CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer() || !pCollision->TeleLayer())
		return;
	const vec2 Position = GameClient()->m_aClients[Player.m_ClientId].m_RenderPos;
	if(!QmCheckpointGuide::IsSafeCollisionPosition(Position))
	{
		Player.m_Planner.ClearRoute();
		return;
	}
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int StartIndex = pCollision->GetPureMapIndex(Position);
	const int64_t Now = time_get();
	CCharacter *pCharacter = GameClient()->m_GameWorld.GetCharacterById(Player.m_ClientId);
	if(!pCharacter)
		pCharacter = GameClient()->m_PredictedWorld.GetCharacterById(Player.m_ClientId);
	if(!pCharacter)
		return;
	const auto ReadTile = [&](int Index) {
		const auto Center = QmCheckpointGuide::TileCenter(Width, Height, Index);
		if(!Center)
			return QmMapProgress::MakeTile(TILE_SOLID);
		const CTeleTile &Tele = pCollision->TeleLayer()[Index];
		const int Restrictions = pCollision->GetMoveRestrictions(IsGuideSwitchActive, pCharacter, *Center, QmCheckpointGuide::MOVE_RESTRICTION_DISTANCE, Index);
		return QmMapProgress::MakeTile(pCollision->GameLayer()[Index].m_Index,
			pCollision->FrontLayer() ? pCollision->FrontLayer()[Index].m_Index : (unsigned char)TILE_AIR,
			Tele.m_Type, Tele.m_Number, Restrictions);
	};
	if(Now >= Player.m_NextSearch)
	{
		const bool Updated = Player.m_Planner.Update(Width, Height, StartIndex, ReadTile);
		Player.m_NextSearch = Now + time_freq() / 10;
		if(!Updated)
			return;
	}
	const auto &Result = Player.m_Planner.Result();
	if(Result.m_TargetIndex < 0)
		return;
	const auto Begin = Player.m_Planner.FindRouteEntry(pCollision->GetWidth(), StartIndex, ReadTile);
	if(Begin == Result.m_vRoute.end())
		return;
	const auto StartCenter = QmCheckpointGuide::TileCenter(Width, Height, StartIndex);
	const auto TargetCenter = QmCheckpointGuide::TileCenter(Width, Height, Result.m_TargetIndex);
	const auto CenterIsValid = [Width, Height](int Index) { return QmCheckpointGuide::TileCenter(Width, Height, Index).has_value(); };
	if(!StartCenter || !TargetCenter || std::distance(Begin, Result.m_vRoute.end()) > QmCheckpointGuide::SEARCH_RADIUS + 1 ||
		!std::all_of(Begin, Result.m_vRoute.cend(), CenterIsValid))
	{
		Player.m_Planner.ClearRoute();
		return;
	}
	const auto GetPos = [Width, Height](int Index) { return *QmCheckpointGuide::TileCenter(Width, Height, Index); };
	const vec2 Target = *TargetCenter;
	const bool Warning = Result.m_Warning;
	const int Checkpoint = Result.m_Checkpoint;
	const ColorRGBA Color = Result.m_Warning ? ui_token::color::WARNING : ui_token::color::ACCENT_PRIMARY;
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(Color.WithAlpha(0.85f));
	Result.VisitSegments(Begin, *StartCenter, Position, CCharacterCore::PhysicalSize(), GetPos, [&](vec2 From, vec2 To) {
		const vec2 Delta = To - From;
		const vec2 Normal = vec2(-Delta.y, Delta.x) / length(Delta) * (Warning ? 2.5f : 1.5f);
		IGraphics::CFreeformItem Segment(From + Normal, To + Normal, From - Normal, To - Normal);
		Graphics()->QuadsDrawFreeform(&Segment, 1);
	});
	const float Pulse = Warning ? 2.0f * std::sin((float)(Now % time_freq()) / time_freq() * 2.0f * pi) : 0.0f;
	const float Half = 18.0f + Pulse;
	IGraphics::CQuadItem aBorder[] = {
		{Target.x - Half, Target.y - Half, Half * 2.0f, 3.0f},
		{Target.x - Half, Target.y + Half - 3.0f, Half * 2.0f, 3.0f},
		{Target.x - Half, Target.y - Half, 3.0f, Half * 2.0f},
		{Target.x + Half - 3.0f, Target.y - Half, 3.0f, Half * 2.0f},
	};
	Graphics()->QuadsDrawTL(aBorder, (int)std::size(aBorder));
	Graphics()->QuadsEnd();
	QmCheckpointGuide::RenderLabels(*TextRender(), Position, Target, Checkpoint, Warning, Color);
}
