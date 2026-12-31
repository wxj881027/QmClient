#include "player_indicator.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/components/qmclient/solid_quad_batch.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>

void CPlayerIndicator::OnRender()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
		return;
	if(g_Config.m_QmPlayerIndicator != 1)
		return;

	const int LocalClientId = GameClient()->m_Snap.m_LocalClientId;

	// Don't render if we can't find our own tee
	if(LocalClientId == -1 || !GameClient()->m_Snap.m_aCharacters[LocalClientId].m_Active)
		return;

	// Don't render if not race gamemode or in demo
	if(!GameClient()->m_GameInfo.m_Race || Client()->State() == IClient::STATE_DEMOPLAYBACK || !GameClient()->m_Camera.ZoomAllowed())
		return;

	const auto &Scene = GameClient()->Scene();
	const auto &aClients = GameClient()->m_aClients;
	const vec2 Position = Scene.Position(LocalClientId);
	Graphics()->TextureClear();
	if(!(GameClient()->m_Teams.Team(LocalClientId) == 0 && g_Config.m_QmIndicatorTeamOnly))
	{
		const auto Side = Scene.TeamCharacters(aClients[LocalClientId].m_Team, aClients);
		auto Candidates = g_Config.m_QmPlayerIndicatorFreeze ? Side.m_Frozen : Side.m_Members;
		Candidates.erase(LocalClientId);
		if(!Candidates.empty() && g_Config.m_QmIndicatorHideVisible)
		{
			float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
			Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
			Candidates = Candidates.Without(Scene.OnScreenCharacters({ScreenX0, ScreenY0}, {ScreenX1, ScreenY1}));
		}

		auto &WarList = GameClient()->m_WarList;
		const bool UseWarList = !Candidates.empty() && g_Config.m_QmWarListIndicator != 0;
		const CWarType *pTeamType = UseWarList && g_Config.m_QmWarListIndicatorTeam ?
						    WarList.FindActiveBuiltinWarType(WARLIST_BUILTIN_GROUP_TEAM) :
						    nullptr;
		const CWarType *pEnemyType = UseWarList && g_Config.m_QmWarListIndicatorEnemy ?
						     WarList.FindActiveBuiltinWarType(WARLIST_BUILTIN_GROUP_ENEMY) :
						     nullptr;
		const bool DrawTees = g_Config.m_QmIndicatorTees != 0;
		const bool WarColors = UseWarList && g_Config.m_QmWarListIndicatorColors && !DrawTees;
		// 圆点按需转换每种颜色一次。绘制皮肤时只需要透明度。
		enum
		{
			ALIVE,
			FROZEN,
			SAVED,
			NUM_COLORS
		};
		ColorRGBA aColors[NUM_COLORS];
		bool aReady[NUM_COLORS]{};
		CQmSolidQuadBatch<64> Circles;
		bool DrawingCircles = false;
		for(const int Id : Candidates)
		{
			ColorRGBA Col;
			if(UseWarList)
			{
				bool Matches = g_Config.m_QmWarListIndicatorAll && WarList.GetAnyWar(Id);
				if(Matches && WarColors)
					Col = WarList.GetPriorityColor(Id);

				const auto &vMatches = WarList.GetWarData(Id).m_WarGroupMatches;
				const auto ApplyGroup = [&](const CWarType *pType) {
					if(!pType)
						return;
					// 槽位与匹配缓存由战争名单在同一次快照更新中刷新。
					const size_t Index = static_cast<size_t>(pType->m_Index);
					if(Index < vMatches.size() && vMatches[Index])
					{
						if(WarColors)
							Col = pType->m_Color;
						Matches = true;
					}
				};
				ApplyGroup(pTeamType);
				ApplyGroup(pEnemyType);
				if(!Matches)
					continue;
			}

			const vec2 Delta = Position - Scene.Position(Id);
			const float Distance = length(Delta);
			const vec2 Norm = Distance <= 0.0001f ? vec2(0.0f, 0.0f) : -(Delta / Distance);
			float Offset = g_Config.m_QmIndicatorOffset;
			if(g_Config.m_QmIndicatorVariableDistance && g_Config.m_QmIndicatorMaxDistance > 0)
			{
				Offset = mix((float)g_Config.m_QmIndicatorOffset, (float)g_Config.m_QmIndicatorOffsetMax,
					std::min(Distance / (float)g_Config.m_QmIndicatorMaxDistance, 1.0f));
			}

			const vec2 IndicatorPos = Norm * Offset + Position;
			const bool Frozen = Side.m_Frozen.contains(Id);
			const float Alpha = g_Config.m_QmIndicatorOpacity / 100.0f;
			if(DrawTees)
			{
				const auto &OtherTee = aClients[Id];
				STeeDrawInfo TeeInfo(OtherTee.m_RenderInfo);
				TeeInfo.m_Size = g_Config.m_QmIndicatorRadius * 4.0f;
				if(Frozen)
					TeeInfo.m_ClassicBrightness = 0.4f;
				RenderTools()->RenderTee(CAnimState::GetIdle(), TeeInfo, OtherTee.RenderFrame().m_Cur.m_Emote, vec2(1.0f, 0.0f), IndicatorPos, Frozen ? Alpha * 0.8f : Alpha);
			}
			else
			{
				if(!WarColors)
				{
					const int Slot = !Frozen ? ALIVE : GameClient()->m_Predictions.Current(Id).m_IsInFreeze ? FROZEN :
																  SAVED;
					if(!aReady[Slot])
					{
						const auto Color = Slot == ALIVE ? g_Config.m_QmIndicatorAlive : Slot == FROZEN ? g_Config.m_QmIndicatorFreeze :
																  g_Config.m_QmIndicatorSaved;
						aColors[Slot] = color_cast<ColorRGBA>(ColorHSLA(Color));
						aReady[Slot] = true;
					}
					Col = aColors[Slot];
				}
				if(!DrawingCircles)
				{
					Graphics()->QuadsBegin();
					DrawingCircles = true;
				}
				Col.a = Alpha;
				Circles.AddCircle<16>(*Graphics(), IndicatorPos, g_Config.m_QmIndicatorRadius, IGraphics::NormalizeColor(Col));
			}
		}
		if(DrawingCircles)
		{
			Circles.Flush(*Graphics());
			Graphics()->QuadsEnd();
		}
	}

	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}
