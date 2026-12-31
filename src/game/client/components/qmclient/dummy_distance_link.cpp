#include "dummy_distance_link.h"

#include "dummy_distance_link_hook.h"
#include "dummy_distance_link_render.h"

#include <engine/graphics.h>
#include <engine/shared/snapshot.h>

#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/snapshot_evolution.h>

#include <algorithm>

namespace qm_dummy_link
{
	static SEndpoint SnapshotEndpoint(vec2 Pos, const CNetObj_DDNetCharacter *pExtended, bool LegacySolo)
	{
		SEndpoint Endpoint{Pos, LegacySolo};
		if(pExtended)
		{
			Endpoint.m_Solo = (pExtended->m_Flags & CHARACTERFLAG_SOLO) != 0;
			Endpoint.m_HookHitDisabled = (pExtended->m_Flags & CHARACTERFLAG_HOOK_HIT_DISABLED) != 0;
			Endpoint.m_Super = (pExtended->m_Flags & CHARACTERFLAG_SUPER) != 0;
			Endpoint.m_HookInputDisabled = pExtended->m_FreezeEnd != 0;
			Endpoint.m_Frozen = pExtended->m_FreezeEnd != 0 || (pExtended->m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) != 0;
		}
		return Endpoint;
	}

	std::optional<SEndpoint> CView::CurrentEndpoint(CGameClient &GameClient, int Connection)
	{
		const int ClientId = GameClient.m_aLocalIds[Connection];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return std::nullopt;
		const auto &Character = GameClient.m_Snap.m_aCharacters[ClientId];
		const auto &Tuning = GameClient.m_aTuning[Connection];
		const bool LegacySolo = !Tuning.m_PlayerHooking && !Tuning.m_PlayerCollision;
		if(Character.m_Active)
		{
			auto Endpoint = SnapshotEndpoint(GameClient.Scene().Position(ClientId), Character.m_HasExtendedData ? &Character.m_ExtendedData : nullptr, LegacySolo);
			Endpoint.m_HookTargetPos = GameClient.HookCollTargetPosition(ClientId, GameClient.Client()->IntraGameTick(g_Config.m_ClDummy));
			return Endpoint;
		}

		const int Tick = GameClient.Client()->GameTick(Connection);
		auto &Fallback = m_aFallback[Connection];
		if(Fallback.m_Tick == Tick && Fallback.m_ClientId == ClientId)
			return Fallback.m_Endpoint;
		Fallback = {Tick, ClientId, std::nullopt};
		const CSnapshot *pSnap = GameClient.Client()->CurrentSnapshotForConnection(Connection);
		const auto *pChar = pSnap ? static_cast<const CNetObj_Character *>(pSnap->FindItem(NETOBJTYPE_CHARACTER, ClientId)) : nullptr;
		if(pChar && CanUseFallbackSnapshot(pChar->m_Tick, Tick, GameClient.Client()->GameTickSpeed()))
		{
			CNetObj_Character Current = *pChar;
			if(Current.m_Tick && Current.m_Tick < Tick)
				CSnapshotEvolution::Advance(*GameClient.Collision(), Current, Tick);
			const auto *pExtended = static_cast<const CNetObj_DDNetCharacter *>(pSnap->FindItem(NETOBJTYPE_DDNETCHARACTER, ClientId));
			Fallback.m_Endpoint = SnapshotEndpoint(vec2(Current.m_X, Current.m_Y), pExtended, LegacySolo);
		}
		return Fallback.m_Endpoint;
	}

	std::optional<SLink> CView::CurrentLink(CGameClient &GameClient)
	{
		if(!g_Config.m_QmDummyDistanceLink || GameClient.Client()->State() != IClient::STATE_ONLINE || !GameClient.Client()->DummyConnected())
		{
			m_Motion = {};
			return std::nullopt;
		}
		const int Active = g_Config.m_ClDummy;
		const int MainId = GameClient.m_aLocalIds[IClient::CONN_MAIN];
		const int DummyId = GameClient.m_aLocalIds[IClient::CONN_DUMMY];
		const auto Main = CurrentEndpoint(GameClient, IClient::CONN_MAIN);
		const auto Dummy = CurrentEndpoint(GameClient, IClient::CONN_DUMMY);
		const auto Tuning = [&](int Connection) -> const CTuningParams & {
			const int Id = GameClient.m_aLocalIds[Connection];
			if(Id >= 0 && Id < MAX_CLIENTS && GameClient.Scene().Character(Id).m_IsPredicted)
				return GameClient.HookCollTuning(Id);
			return GameClient.m_aTuning[Connection];
		};
		auto Link = MakeLink(Main, Dummy);
		if(Link)
		{
			const auto HookReachFrom = [&](const SEndpoint &Source, const SEndpoint &Target, int Connection) {
				const auto &Params = Tuning(Connection);
				const bool SameTeam = GameClient.m_aConnectionTeams[Connection].SameTeam(MainId, DummyId);
				return HookReach(*GameClient.Collision(), Source, Target, Params, SameTeam);
			};
			const bool FromDummy = Active == IClient::CONN_DUMMY;
			const auto ActiveReach = FromDummy ? HookReachFrom(*Dummy, *Main, Active) : HookReachFrom(*Main, *Dummy, Active);
			auto OtherReach = EHookReach::BLOCKED;
			if(ActiveReach == EHookReach::BLOCKED)
				OtherReach = FromDummy ? HookReachFrom(*Main, *Dummy, IClient::CONN_MAIN) : HookReachFrom(*Dummy, *Main, IClient::CONN_DUMMY);
			if(!ApplyHookReach(*Link, ActiveReach, OtherReach))
				Link.reset();
		}
		if(Link && g_Config.m_QmDummyDistanceLinkStyle != 0)
		{
			const uint64_t Frame = GameClient.Client()->PerfFrame();
			const float Dt = Frame != m_LastDropletFrame ? QmUiRenderDeltaSeconds(GameClient.Client()->RenderFrameTime()) : 0.0f;
			m_LastDropletFrame = Frame;
			Link->m_Shape = m_Motion.Advance(Link->m_Distance, Dt, g_Config.m_QmUiMotionLevel);
		}
		else
			m_Motion = {};
		return Link;
	}

	void Draw(IGraphics &Graphics, const SLink &Link)
	{
		if(Link.m_Distance <= 0.0f)
			return;
		float Left, Top, Right, Bottom;
		Graphics.GetScreen(&Left, &Top, &Right, &Bottom);
		const float Pixel = (Right - Left) / std::max(Graphics.ScreenWidth(), 1);
		const ColorRGBA Color = Link.m_InHookRange ? ColorRGBA(0.18f, 1.0f, 0.40f, Link.m_Alpha) : ColorRGBA(0.85f, 0.90f, 1.0f, Link.m_Alpha);
		Graphics.TextureClear();
		Graphics.BlendNormal();
		Graphics.QuadsBegin();
		DrawLinkGeometry(Graphics, Link, Pixel, Color);
		Graphics.QuadsEnd();
	}
}
