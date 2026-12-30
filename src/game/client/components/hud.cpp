/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "hud.h"

#include "binds.h"
#include "binds_deepfly_mode.h"
#include "camera.h"
#include "controls.h"
#include "jump_hint_utils.h"
#include "voting.h"

#include <base/color.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/image.h>
#include <engine/shared/config.h>
#include <engine/shared/video.h>
#include <engine/textrender.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmFinishSummary.h>
#include <game/client/QmUi/QmHookCountdownRender.h>
#include <game/client/QmUi/QmIslandMessage.h>
#include <game/client/QmUi/QmIslandSurface.h>
#include <game/client/QmUi/QmLayout.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/animstate.h>
#include <game/client/components/infomessages.h>
#include <game/client/components/qmclient/cursor_rotation.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/dummy_mini_view_layout.h>
#include <game/client/components/qmclient/dummy_miniview_render.h>
#include <game/client/components/qmclient/gores_relative_progress.h>
#include <game/client/components/qmclient/local_time_format.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/perf_mouse.h>
#include <game/client/components/qmclient/player_state_hud_bounds.h>
#include <game/client/components/qmclient/race_timing.h>
#include <game/client/components/qmclient/rank_ghost.h>
#include <game/client/components/qmclient/score_hud_layout.h>
#include <game/client/components/qmclient/smoothness_probe.h>
#include <game/client/components/qmclient/spectator_hud_layout.h>
#include <game/client/components/qmclient/spectator_hud_text.h>
#include <game/client/components/qmclient/voting_hud.h>
#include <game/client/components/scoreboard.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/qm_icon.h>
#include <game/client/qm_icon_font_render.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <vector>

namespace
{
	constexpr float MEDIA_ISLAND_SATELLITE_RING_RADIUS_SCALE = 0.75f;
	constexpr float MEDIA_ISLAND_SATELLITE_RING_THICKNESS_SCALE = 0.15f;
	constexpr float MEDIA_ISLAND_OUTER_SHADOW_PIXELS = 5.0f;
	constexpr float MEDIA_ISLAND_OUTER_SHADOW_OPACITY = 0.35f;

	ColorRGBA GetPredictionNetworkColor(float PacketLoss, bool ConnectionProblems)
	{
		if(ConnectionProblems || PacketLoss >= 5.0f)
			return ColorRGBA(1.0f, 0.25f, 0.18f, 1.0f);
		if(PacketLoss >= 1.0f)
			return ColorRGBA(1.0f, 0.74f, 0.18f, 1.0f);
		return ColorRGBA(0.35f, 1.0f, 0.38f, 1.0f);
	}

	uint64_t HudLocalTimeNodeKey(const char *pScope)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("hud_local_time_v2"));
		return (s_BaseKey << 32) | static_cast<uint64_t>(str_quickhash(pScope));
	}

	uint64_t HudMediaIslandNodeKey(const char *pScope)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("hud_media_island"));
		return (s_BaseKey << 32) | static_cast<uint64_t>(str_quickhash(pScope));
	}

	void RelaxMediaIslandEntranceSprings(CUiV2AnimationRuntime &AnimRuntime)
	{
		// 隐藏即打断：入场弹簧目标回落到 0，以当前速度回落；重现时继承速度继续（可中断 + 速度继承）。
		QmHudMediaIslandResolveEntranceSprings(AnimRuntime, HudMediaIslandNodeKey("entrance_drop"), HudMediaIslandNodeKey("entrance_expand"), false);
	}

	uint64_t HudMediaIslandSatelliteNodeKey(EHudMediaIslandCountdownType Type, int Id)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("hud_media_island_satellite_item"));
		return (s_BaseKey << 32) | (static_cast<uint64_t>(static_cast<int>(Type) & 0xff) << 24) | static_cast<uint64_t>(Id & 0x00ffffff);
	}

	uint64_t HudRecordingStatusNodeKey(const char *pScope)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("hud_recording_status"));
		return (s_BaseKey << 32) | static_cast<uint64_t>(str_quickhash(pScope));
	}

	uint64_t HudSwitchCountdownNodeKey(int Index)
	{
		static const uint64_t s_BaseKey = static_cast<uint64_t>(str_quickhash("hud_switch_countdown"));
		return (s_BaseKey << 32) | static_cast<uint64_t>(Index);
	}

	int GetDisplayedCheckpoint(CGameClient &GameClient)
	{
		if(GameClient.m_Snap.m_pGameInfoObj == nullptr)
			return 0;

		int ClientId = -1;
		if(GameClient.m_Snap.m_pLocalCharacter != nullptr && !GameClient.m_Snap.m_SpecInfo.m_Active &&
			!(GameClient.m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
		{
			ClientId = GameClient.m_Snap.m_LocalClientId;
		}
		else if(GameClient.m_Snap.m_SpecInfo.m_Active && GameClient.m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
		{
			ClientId = GameClient.m_Snap.m_SpecInfo.m_SpectatorId;
		}

		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return 0;

		CCharacter *pCharacter = nullptr;
		if(ClientId == GameClient.m_Snap.m_LocalClientId && !GameClient.m_Snap.m_SpecInfo.m_Active)
			pCharacter = GameClient.m_PredictedWorld.GetCharacterById(ClientId);
		if(pCharacter == nullptr)
			pCharacter = GameClient.m_GameWorld.GetCharacterById(ClientId);
		if(pCharacter == nullptr)
			pCharacter = GameClient.m_PredictedWorld.GetCharacterById(ClientId);

		if(pCharacter != nullptr && pCharacter->m_TeleCheckpoint > 0)
			return pCharacter->m_TeleCheckpoint;

		const auto &Character = GameClient.m_Snap.m_aCharacters[ClientId];
		if(Character.m_HasExtendedData && Character.m_ExtendedData.m_TeleCheckpoint > 0)
			return Character.m_ExtendedData.m_TeleCheckpoint;

		return 0;
	}

	ColorRGBA LerpColor(const ColorRGBA &From, const ColorRGBA &To, float Amount)
	{
		Amount = std::clamp(Amount, 0.0f, 1.0f);
		return ColorRGBA(
			mix(From.r, To.r, Amount),
			mix(From.g, To.g, Amount),
			mix(From.b, To.b, Amount),
			mix(From.a, To.a, Amount));
	}

	struct SSwapCountdownInfo
	{
		ColorRGBA m_TextColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		char m_aText[128] = {0};
		char m_aFromName[MAX_NAME_LENGTH]{}, m_aToName[MAX_NAME_LENGTH]{};
		int m_FromClientId = -1, m_ToClientId = -1;
		int m_Dummy = 0;
		int m_InstanceId = 0;
		int m_StartTick = 0;
		bool m_Outgoing = false;
		SHudMediaIslandSwapLifecycle m_Lifecycle{};
	};

	struct SSwapCountdownList
	{
		std::array<SSwapCountdownInfo, NUM_DUMMIES *(MAX_CLIENTS + 1)> m_aInfos{};
		int m_Count = 0;
	};

	struct SRestoreHudTransform
	{
		CHudEditor &m_Editor;
		const CHudEditor::STransformScope &m_Scope;
		~SRestoreHudTransform() { m_Editor.EndTransform(m_Scope); }
	};

	struct SHudGameTimerInfo
	{
		bool m_Visible = false;
		bool m_IsCritical = false;
		float m_Alpha = 1.0f;
		float m_FontSize = 10.0f;
		float m_X = 0.0f;
		float m_Y = 2.0f;
		float m_W = 0.0f;
		float m_Left = 0.0f;
		char m_aText[32] = {};
	};

	struct SHudTopTimerCapsuleInfo
	{
		bool m_Visible = false;
		bool m_IsCritical = false;
		float m_Alpha = 1.0f;
		float m_FontSize = 10.0f;
		float m_BoxX = 0.0f;
		float m_BoxY = 1.0f;
		float m_BoxW = 0.0f;
		float m_BoxH = 16.0f;
		float m_TextX = 0.0f;
		float m_TextY = 0.0f;
		char m_aText[32] = {};
	};

	SHudFrozenTeamInfo BuildHudFrozenTeamInfo(const CGameClient &GameClient)
	{
		SHudFrozenTeamInfo Result;
		if(!GameClient.m_GameInfo.m_EntitiesDDRace)
			return Result;

		Result.m_Available = true;
		if(GameClient.m_Snap.m_LocalClientId >= 0 && GameClient.m_Snap.m_SpecInfo.m_SpectatorId >= 0)
		{
			if(GameClient.m_Snap.m_SpecInfo.m_Active == 1 && GameClient.m_Snap.m_SpecInfo.m_SpectatorId != -1)
				Result.m_LocalTeamId = GameClient.m_Teams.Team(GameClient.m_Snap.m_SpecInfo.m_SpectatorId);
			else
				Result.m_LocalTeamId = GameClient.m_Teams.Team(GameClient.m_Snap.m_LocalClientId);
		}

		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(!GameClient.m_Snap.m_apPlayerInfos[i])
				continue;

			if(GameClient.m_Teams.Team(i) == Result.m_LocalTeamId)
			{
				Result.m_NumInTeam++;
				if(QmHudTeeIsFrozen(
					   GameClient.m_aClients[i].m_HudFrozenTeeState,
					   GameClient.m_aClients[i].m_FreezeEnd,
					   GameClient.m_aClients[i].m_DeepFrozen))
					Result.m_NumFrozen++;
			}
		}

		return Result;
	}

	bool BuildHudFrozenSummaryText(const SHudFrozenTeamInfo &FrozenInfo, char *pBuf, size_t BufSize)
	{
		pBuf[0] = '\0';
		if(!FrozenInfo.m_Available || g_Config.m_QmShowFrozenText <= 0)
			return false;

		if(g_Config.m_QmShowFrozenText == 1)
			str_format(pBuf, BufSize, "%d/%d", FrozenInfo.m_NumInTeam - FrozenInfo.m_NumFrozen, FrozenInfo.m_NumInTeam);
		else if(g_Config.m_QmShowFrozenText == 2)
			str_format(pBuf, BufSize, "%d/%d", FrozenInfo.m_NumFrozen, FrozenInfo.m_NumInTeam);
		else
			return false;

		return true;
	}

	bool BuildHudTeamText(const CGameClient &GameClient, char *pBuf, size_t BufSize)
	{
		pBuf[0] = '\0';
		int ClientId = GameClient.m_Snap.m_LocalClientId;
		if(GameClient.m_Snap.m_SpecInfo.m_Active)
		{
			if(GameClient.m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW)
				return false;
			ClientId = GameClient.m_Snap.m_SpecInfo.m_SpectatorId;
		}
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || GameClient.m_Snap.m_apPlayerInfos[ClientId] == nullptr)
			return false;

		const int Team = GameClient.m_Teams.Team(ClientId);
		if(!QmHudMediaIslandShouldShowTeam(g_Config.m_QmHudIslandShowTeam, GameClient.m_GameInfo.m_EntitiesDDRace, Team))
			return false;

		str_format(pBuf, BufSize, Localize("Team %d"), Team);
		return pBuf[0] != '\0';
	}

	SHudGameTimerInfo BuildHudGameTimerInfo(const CGameClient &GameClient, const IClient &Client, ITextRender *pTextRender, float HudWidth)
	{
		SHudGameTimerInfo Result;
		// Rank 1 查看模式有自己的 demo 播放头，不能从当前在线快照的 round start tick
		// 计算本地游戏时间；直接使用该回放的实际成绩与播放进度。
		CRankGhost::SViewState ViewState;
		if(GameClient.m_RankGhost.GetViewState(ViewState))
		{
			const int64_t TimeCentiseconds = (int64_t)std::llround(ViewState.m_CurSeconds * 100.0f);
			str_time(TimeCentiseconds, TIME_DAYS, Result.m_aText, sizeof(Result.m_aText));

			static float s_TextWidthM = pTextRender->TextWidth(Result.m_FontSize, "00:00", -1, -1.0f);
			static float s_TextWidthH = pTextRender->TextWidth(Result.m_FontSize, "00:00:00", -1, -1.0f);
			static float s_TextWidth0D = pTextRender->TextWidth(Result.m_FontSize, "0d 00:00:00", -1, -1.0f);
			static float s_TextWidth00D = pTextRender->TextWidth(Result.m_FontSize, "00d 00:00:00", -1, -1.0f);
			static float s_TextWidth000D = pTextRender->TextWidth(Result.m_FontSize, "000d 00:00:00", -1, -1.0f);
			Result.m_W = qm_race_timing::GameTimerTextWidth(TimeCentiseconds, s_TextWidthM, s_TextWidthH, s_TextWidth0D, s_TextWidth00D, s_TextWidth000D);
			Result.m_X = HudWidth * 0.5f - Result.m_W * 0.5f;
			Result.m_Left = Result.m_X;
			Result.m_Visible = true;
			return Result;
		}

		const CNetObj_GameInfo *pGameInfoObj = GameClient.m_Snap.m_pGameInfoObj;
		if(pGameInfoObj == nullptr || (pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_SUDDENDEATH) != 0)
			return Result;

		const int64_t Time = qm_race_timing::GameTimerSeconds(Client.GameTick(g_Config.m_ClDummy), pGameInfoObj->m_RoundStartTick,
			pGameInfoObj->m_WarmupTimer, pGameInfoObj->m_TimeLimit, Client.GameTickSpeed(),
			(pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME) != 0,
			(pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) != 0);
		const int64_t TimeCentiseconds = Time * 100;
		str_time(TimeCentiseconds, TIME_DAYS, Result.m_aText, sizeof(Result.m_aText));

		static float s_TextWidthM = pTextRender->TextWidth(Result.m_FontSize, "00:00", -1, -1.0f);
		static float s_TextWidthH = pTextRender->TextWidth(Result.m_FontSize, "00:00:00", -1, -1.0f);
		static float s_TextWidth0D = pTextRender->TextWidth(Result.m_FontSize, "0d 00:00:00", -1, -1.0f);
		static float s_TextWidth00D = pTextRender->TextWidth(Result.m_FontSize, "00d 00:00:00", -1, -1.0f);
		static float s_TextWidth000D = pTextRender->TextWidth(Result.m_FontSize, "000d 00:00:00", -1, -1.0f);

		Result.m_W = qm_race_timing::GameTimerTextWidth(TimeCentiseconds, s_TextWidthM, s_TextWidthH, s_TextWidth0D, s_TextWidth00D, s_TextWidth000D);

		Result.m_X = HudWidth * 0.5f - Result.m_W * 0.5f;
		Result.m_Left = Result.m_X;
		Result.m_IsCritical = pGameInfoObj->m_TimeLimit && Time <= 60 && pGameInfoObj->m_WarmupTimer <= 0;
		Result.m_Alpha = Time <= 10 && (2 * time_get() / time_freq()) % 2 ? 0.5f : 1.0f;
		Result.m_Visible = true;
		return Result;
	}

	SHudTopTimerCapsuleInfo BuildHudTopTimerCapsuleInfo(const SHudGameTimerInfo &TimerInfo)
	{
		SHudTopTimerCapsuleInfo Result;
		if(!TimerInfo.m_Visible)
			return Result;

		constexpr float BoxY = 1.0f;
		constexpr float BoxH = QmHudMediaIslandScaled(16.0f);
		constexpr float PaddingX = QmHudMediaIslandScaled(4.0f);
		const float TimerTextWidth = TimerInfo.m_W * QmHudMediaIslandDesignScale;

		Result.m_Visible = true;
		Result.m_IsCritical = TimerInfo.m_IsCritical;
		Result.m_Alpha = TimerInfo.m_Alpha;
		Result.m_FontSize = QmHudMediaIslandScaled(TimerInfo.m_FontSize);
		Result.m_BoxY = BoxY;
		Result.m_BoxH = BoxH;
		Result.m_BoxW = std::round(TimerTextWidth + PaddingX * 2.0f);
		Result.m_BoxX = std::round(TimerInfo.m_X + TimerInfo.m_W * 0.5f - Result.m_BoxW * 0.5f);
		Result.m_TextX = std::round(Result.m_BoxX + (Result.m_BoxW - TimerTextWidth) * 0.5f);
		Result.m_TextY = std::round(BoxY + (BoxH - Result.m_FontSize) * 0.5f - QmHudMediaIslandScaled(0.5f));
		str_copy(Result.m_aText, TimerInfo.m_aText, sizeof(Result.m_aText));
		return Result;
	}

	bool BuildHudRecordingStatusText(const CGameClient &GameClient, char *pBuf, size_t BufSize)
	{
		pBuf[0] = '\0';

		const auto &&AppendRecorderInfo = [&](int Recorder, const char *pName) {
			if(GameClient.DemoRecorder(Recorder)->IsRecording())
			{
				char aTime[32];
				str_time((int64_t)GameClient.DemoRecorder(Recorder)->Length() * 100, TIME_HOURS, aTime, sizeof(aTime));
				if(pBuf[0] != '\0')
					str_append(pBuf, "  ", BufSize);
				str_append(pBuf, pName, BufSize);
				str_append(pBuf, " ", BufSize);
				str_append(pBuf, aTime, BufSize);
			}
		};

		AppendRecorderInfo(RECORDER_MANUAL, Localize("Manual"));
		AppendRecorderInfo(RECORDER_RACE, Localize("Race"));
		AppendRecorderInfo(RECORDER_AUTO, Localize("Auto"));
		AppendRecorderInfo(RECORDER_REPLAYS, Localize("Replay"));
		return pBuf[0] != '\0';
	}

	bool ShouldRenderHudLocalTime(const CGameClient &GameClient)
	{
		return g_Config.m_ClShowLocalTimeAlways || GameClient.m_Scoreboard.IsActive() || GameClient.m_HudEditor.IsActive();
	}

	float MeasureInfoStackLineWidth(ITextRender *pTextRender, float FontSize, const char *pText)
	{
		if(pText == nullptr)
			return 0.0f;
		return std::round(pTextRender->TextBoundingBox(FontSize, pText).m_W);
	}

	void DrawSmoothRoundedRect(IGraphics *pGraphics, float x, float y, float w, float h, float r, ColorRGBA Color, int Corners = IGraphics::CORNER_ALL)
	{
		if(pGraphics == nullptr || w <= 0.0f || h <= 0.0f)
			return;

		r = std::clamp(r, 0.0f, std::min(w, h) * 0.5f);

		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);

		if(Corners == 0 || r <= 0.0f)
		{
			IGraphics::CQuadItem QuadItem(x, y, w, h);
			pGraphics->QuadsDrawTL(&QuadItem, 1);
			pGraphics->QuadsEnd();
			return;
		}

		constexpr int NumSegments = 20;
		constexpr float Pi = 3.14159265359f;
		const float SegmentAngle = Pi / 2.0f / NumSegments;
		std::array<IGraphics::CFreeformItem, NumSegments * 2> aFreeform;
		int NumFreeformItems = 0;

		for(int i = 0; i < NumSegments; i += 2)
		{
			const float A1 = i * SegmentAngle;
			const float A2 = (i + 1) * SegmentAngle;
			const float A3 = (i + 2) * SegmentAngle;
			const float Ca1 = std::cos(A1);
			const float Ca2 = std::cos(A2);
			const float Ca3 = std::cos(A3);
			const float Sa1 = std::sin(A1);
			const float Sa2 = std::sin(A2);
			const float Sa3 = std::sin(A3);

			if(Corners & IGraphics::CORNER_TL)
				aFreeform[NumFreeformItems++] = IGraphics::CFreeformItem(
					x + r, y + r,
					x + (1.0f - Ca1) * r, y + (1.0f - Sa1) * r,
					x + (1.0f - Ca3) * r, y + (1.0f - Sa3) * r,
					x + (1.0f - Ca2) * r, y + (1.0f - Sa2) * r);

			if(Corners & IGraphics::CORNER_TR)
				aFreeform[NumFreeformItems++] = IGraphics::CFreeformItem(
					x + w - r, y + r,
					x + w - r + Ca1 * r, y + (1.0f - Sa1) * r,
					x + w - r + Ca3 * r, y + (1.0f - Sa3) * r,
					x + w - r + Ca2 * r, y + (1.0f - Sa2) * r);

			if(Corners & IGraphics::CORNER_BL)
				aFreeform[NumFreeformItems++] = IGraphics::CFreeformItem(
					x + r, y + h - r,
					x + (1.0f - Ca1) * r, y + h - r + Sa1 * r,
					x + (1.0f - Ca3) * r, y + h - r + Sa3 * r,
					x + (1.0f - Ca2) * r, y + h - r + Sa2 * r);

			if(Corners & IGraphics::CORNER_BR)
				aFreeform[NumFreeformItems++] = IGraphics::CFreeformItem(
					x + w - r, y + h - r,
					x + w - r + Ca1 * r, y + h - r + Sa1 * r,
					x + w - r + Ca3 * r, y + h - r + Sa3 * r,
					x + w - r + Ca2 * r, y + h - r + Sa2 * r);
		}

		if(NumFreeformItems > 0)
			pGraphics->QuadsDrawFreeform(aFreeform.data(), NumFreeformItems);

		std::array<IGraphics::CQuadItem, 9> aQuads;
		int NumQuadItems = 0;
		aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + r, y + r, w - r * 2.0f, h - r * 2.0f);
		aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + r, y, w - r * 2.0f, r);
		aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + r, y + h - r, w - r * 2.0f, r);
		aQuads[NumQuadItems++] = IGraphics::CQuadItem(x, y + r, r, h - r * 2.0f);
		aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + w - r, y + r, r, h - r * 2.0f);

		if(!(Corners & IGraphics::CORNER_TL))
			aQuads[NumQuadItems++] = IGraphics::CQuadItem(x, y, r, r);
		if(!(Corners & IGraphics::CORNER_TR))
			aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + w, y, -r, r);
		if(!(Corners & IGraphics::CORNER_BL))
			aQuads[NumQuadItems++] = IGraphics::CQuadItem(x, y + h, r, -r);
		if(!(Corners & IGraphics::CORNER_BR))
			aQuads[NumQuadItems++] = IGraphics::CQuadItem(x + w, y + h, -r, -r);

		pGraphics->QuadsDrawTL(aQuads.data(), NumQuadItems);
		pGraphics->QuadsEnd();
	}

	// 分身小窗边框配色：沿用原有分层色，只把整条边框收窄。
	ColorRGBA DummyMiniViewFrameColor()
	{
		return ColorRGBA(0.07f, 0.09f, 0.13f, 0.96f);
	}

	ColorRGBA DummyMiniViewRimColor()
	{
		return ColorRGBA(0.02f, 0.03f, 0.05f, 0.92f);
	}

	ColorRGBA DummyMiniViewInnerColor()
	{
		return ColorRGBA(0.03f, 0.04f, 0.06f, 0.92f);
	}

	// 分身小窗边框给 HUD 的 SDF 圆角参数：x=边框宽、y=一个屏幕像素对应的 HUD 长度、
	// z=圆角羽化的外扩留白、w=边框取渐变（关闭）。
	IGraphics::SRoundedRectSdfParams HudRoundedRectSdfParams(const CUIRect &Rect, float Radius, int Corners, ColorRGBA FillColor, ColorRGBA BorderColor, float BorderWidth, float ScreenPixelSize)
	{
		IGraphics::SRoundedRectSdfParams Params;
		const float PixelSize = std::clamp(ScreenPixelSize, 0.0001f, 4.0f);
		Params.m_Rect = vec4(Rect.x, Rect.y, Rect.w, Rect.h);
		Params.m_FillColor = vec4(FillColor.r, FillColor.g, FillColor.b, FillColor.a);
		Params.m_BorderColor = vec4(BorderColor.r, BorderColor.g, BorderColor.b, BorderColor.a);
		Params.m_CornerRadii = QmDummyMiniViewLayout::ResolveFrameCornerRadii(Radius, Corners);
		Params.m_Params = vec4(std::max(0.0f, BorderWidth), PixelSize, PixelSize * 2.0f, 0.0f);
		return Params;
	}

	// 边框底层：先铺满画布色与内底色。离屏画面回贴用的圆角遮罩是几何光栅化，
	// 非整数像素边缘不抗锯齿，先垫底避免漏出背景；画面贴上来后再补环带羽化。
	void DrawHudDummyMiniViewFrameBase(IGraphics *pGraphics, const QmDummyMiniViewLayout::SFrameGeometry &Frame, int Corners, float ScreenPixelSize, ColorRGBA AccentColor)
	{
		if(pGraphics == nullptr || !Frame.m_HasContent)
			return;

		if(pGraphics->HasRoundedRectSdf())
		{
			pGraphics->RenderRoundedRectSdf(HudRoundedRectSdfParams(Frame.m_Outer, Frame.m_Radius, Corners,
				DummyMiniViewFrameColor(), DummyMiniViewFrameColor(), 0.0f, ScreenPixelSize));
			pGraphics->RenderRoundedRectSdf(HudRoundedRectSdfParams(Frame.m_Content, Frame.m_ContentRadius, Corners,
				DummyMiniViewInnerColor(), DummyMiniViewInnerColor(), 0.0f, ScreenPixelSize));
			return;
		}

		// 几何回退：引擎的圆角抗锯齿只羽化外缘，逐层内缩即可得到包边与强调线。
		pGraphics->DrawRoundedRectAntialias(Frame.m_Outer.x, Frame.m_Outer.y, Frame.m_Outer.w, Frame.m_Outer.h, Frame.m_Radius, Corners, DummyMiniViewRimColor());
		if(Frame.m_AccentWidth > 0.0f)
			pGraphics->DrawRoundedRectAntialias(Frame.m_Accent.x, Frame.m_Accent.y, Frame.m_Accent.w, Frame.m_Accent.h, Frame.m_AccentRadius, Corners, AccentColor);
		pGraphics->DrawRoundedRectAntialias(Frame.m_Body.x, Frame.m_Body.y, Frame.m_Body.w, Frame.m_Body.h, Frame.m_BodyRadius, Corners, DummyMiniViewFrameColor());
		pGraphics->DrawRoundedRectAntialias(Frame.m_Content.x, Frame.m_Content.y, Frame.m_Content.w, Frame.m_Content.h, Frame.m_ContentRadius, Corners, DummyMiniViewInnerColor());
	}

	// 画面回贴后的边框环带：SDF 环带内缘的 1 像素羽化正好磨平画面圆角遮罩的硬边，
	// 外面再叠强调线与外圈深色包边。几何回退路径的边框已在底层画完，这里直接跳过。
	void DrawHudDummyMiniViewFrameBezel(IGraphics *pGraphics, const QmDummyMiniViewLayout::SFrameGeometry &Frame, int Corners, float ScreenPixelSize, ColorRGBA AccentColor)
	{
		if(pGraphics == nullptr || !pGraphics->HasRoundedRectSdf() || !Frame.m_HasContent)
			return;

		const ColorRGBA Transparent(0.0f, 0.0f, 0.0f, 0.0f);
		pGraphics->RenderRoundedRectSdf(HudRoundedRectSdfParams(Frame.m_Outer, Frame.m_Radius, Corners,
			Transparent, DummyMiniViewFrameColor(), Frame.m_BezelWidth, ScreenPixelSize));
		if(Frame.m_AccentWidth > 0.0f)
			pGraphics->RenderRoundedRectSdf(HudRoundedRectSdfParams(Frame.m_Accent, Frame.m_AccentRadius, Corners,
				Transparent, AccentColor, Frame.m_AccentWidth, ScreenPixelSize));
		if(Frame.m_RimWidth > 0.0f)
			pGraphics->RenderRoundedRectSdf(HudRoundedRectSdfParams(Frame.m_Outer, Frame.m_Radius, Corners,
				Transparent, DummyMiniViewRimColor(), Frame.m_RimWidth, ScreenPixelSize));
	}

	void DrawSmoothCircle(IGraphics *pGraphics, vec2 Center, float Radius, ColorRGBA Color)
	{
		if(pGraphics == nullptr || Radius <= 0.0f)
			return;

		constexpr int NumSegments = 48;
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);
		pGraphics->DrawCircle(Center.x, Center.y, Radius, NumSegments);
		pGraphics->QuadsEnd();
	}

	void DrawMediaIslandArcGeometry(IGraphics *pGraphics, vec2 Center, float Radius, float Thickness, float Progress, ColorRGBA Color)
	{
		Progress = std::clamp(Progress, 0.0f, 1.0f);
		if(pGraphics == nullptr || Radius <= 0.0f || Thickness <= 0.0f || Progress <= 0.0f)
			return;

		constexpr int MaxSegments = 64;
		constexpr float Pi = 3.14159265359f;
		const int NumSegments = std::max(1, (int)std::ceil(MaxSegments * Progress));
		const float OuterRadius = Radius + Thickness * 0.5f;
		const float InnerRadius = std::max(0.0f, Radius - Thickness * 0.5f);
		const float Sweep = 2.0f * Pi * Progress;
		std::array<IGraphics::CFreeformItem, MaxSegments> aSegments;
		for(int i = 0; i < NumSegments; ++i)
		{
			const float Angle0 = Sweep * i / NumSegments;
			const float Angle1 = Sweep * (i + 1) / NumSegments;
			const vec2 Direction0(std::sin(Angle0), -std::cos(Angle0));
			const vec2 Direction1(std::sin(Angle1), -std::cos(Angle1));
			aSegments[i] = IGraphics::CFreeformItem(
				Center + Direction0 * OuterRadius,
				Center + Direction1 * OuterRadius,
				Center + Direction1 * InnerRadius,
				Center + Direction0 * InnerRadius);
		}

		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);
		pGraphics->QuadsDrawFreeform(aSegments.data(), NumSegments);
		pGraphics->QuadsEnd();
	}

	ColorRGBA MediaIslandCountdownColor(EHudMediaIslandCountdownType Type)
	{
		switch(Type)
		{
		case EHudMediaIslandCountdownType::SWAP: return ColorRGBA(0.10f, 0.90f, 1.0f, 1.0f);
		case EHudMediaIslandCountdownType::SWITCH: return ColorRGBA(1.0f, 0.55f, 0.10f, 1.0f);
		case EHudMediaIslandCountdownType::MUTE: return ColorRGBA(1.0f, 0.20f, 0.24f, 1.0f);
		}
		return ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	}

	// 灵动岛连接质量分档（用户校准：数据流量图标，Phosphor cell-signal 按档位）。
	// 语义对齐系统状态栏：图标常驻信息栈左缘。对局中按延迟分三档，
	// 未连接/延迟未知显示 NONE（空信号档、暗色），不隐藏——否则主菜单
	// 与断线时用户根本看不到该图标。
	enum class EHudConnectionQuality
	{
		NONE = 0,
		LOW,
		MEDIUM,
		HIGH,
	};
	// 延迟源：对局中用快照本地玩家的服务器广播延迟（与计分板同源、实时）；
	// m_CurrentServerInfo.m_Latency 是 client 主动探测的往返值，对局内每 10 分钟
	// 才刷新一次，用它分档会长期停留在旧档位（用户实测 44ms 显示两格）。
	// 快照不可用（未进图/断线瞬间）时回退 serverinfo 探测值。
	int HudConnectionLatency(const IClient *pClient, const CGameClient *pGameClient)
	{
		if(pClient == nullptr || pClient->State() != IClient::STATE_ONLINE)
			return -1;
		int Latency = -1;
		if(pGameClient != nullptr && pGameClient->m_Snap.m_LocalClientId >= 0 &&
			pGameClient->m_Snap.m_LocalClientId < MAX_CLIENTS &&
			pGameClient->m_Snap.m_apPlayerInfos[pGameClient->m_Snap.m_LocalClientId] != nullptr)
			Latency = pGameClient->m_Snap.m_apPlayerInfos[pGameClient->m_Snap.m_LocalClientId]->m_Latency;
		if(Latency <= 0)
			Latency = pClient->ServerInfo().m_Latency;
		return Latency;
	}

	EHudConnectionQuality HudConnectionQuality(int Latency)
	{
		if(Latency <= 0)
			return EHudConnectionQuality::NONE;
		if(Latency <= 60)
			return EHudConnectionQuality::HIGH;
		if(Latency <= 130)
			return EHudConnectionQuality::MEDIUM;
		return EHudConnectionQuality::LOW;
	}
	struct SLeftWingDetail
	{
		char m_aLabel[128]{};
		float m_IconWidth = 0.0f;
		float m_LabelWidth = 0.0f;
		float Width() const { return m_IconWidth + m_LabelWidth; }
	};

	SLeftWingDetail BuildLeftWingDetail(const SHudMediaIslandLeftWingPlan &Plan, ITextRender &TextRender, float Font, int Latency, const char *pFrozen, const char *pRecording)
	{
		SLeftWingDetail Detail;
		if(Plan.m_FrozenOnLeft)
			str_copy(Detail.m_aLabel, pFrozen);
		else if(Plan.m_RecordingOnLeft)
			str_copy(Detail.m_aLabel, pRecording);
		else if(Plan.m_MapProgressOnLeft)
			str_copy(Detail.m_aLabel, "100.0%");
		else if(Plan.m_SignalSplitLeft && Latency > 0)
			str_format(Detail.m_aLabel, sizeof(Detail.m_aLabel), "%dms", Latency);
		else if(Plan.m_SignalSplitLeft)
			str_copy(Detail.m_aLabel, "--");
		else
			return Detail;
		Detail.m_IconWidth = Plan.m_SignalSplitLeft ? QmHudConnectionSignalSlot().m_Width : Font + QmHudMediaIslandScaled(1.0f);
		Detail.m_LabelWidth = std::min(QmHudMediaIslandScaled(42.0f), TextRender.TextWidth(Font, Detail.m_aLabel));
		return Detail;
	}

	float IslandPanelWidth(bool SwapActive, bool VoteActive, float Compact)
	{
		const float VoteWidth = VoteActive ? QmHudMediaIslandScaled(mix(ui_token::island_vote::EXPANDED_WIDTH, ui_token::island_vote::COMPACT_WIDTH, Compact)) : 0.0f;
		return std::max(SwapActive ? QmHudMediaIslandScaled(132.0f) : 0.0f, VoteWidth);
	}

	EQmIcon HudConnectionQualityIcon(EHudConnectionQuality Quality)
	{
		switch(Quality)
		{
		case EHudConnectionQuality::HIGH: return EQmIcon::CELL_SIGNAL_HIGH;
		case EHudConnectionQuality::MEDIUM: return EQmIcon::CELL_SIGNAL_MEDIUM;
		case EHudConnectionQuality::LOW: return EQmIcon::CELL_SIGNAL_LOW;
		default: return EQmIcon::CELL_SIGNAL_NONE;
		}
	}
	const char *HudConnectionQualityFontIcon(EHudConnectionQuality Quality)
	{
		switch(Quality)
		{
		case EHudConnectionQuality::HIGH: return FontIcons::FONT_ICON_CELL_SIGNAL_HIGH;
		case EHudConnectionQuality::MEDIUM: return FontIcons::FONT_ICON_CELL_SIGNAL_MEDIUM;
		case EHudConnectionQuality::LOW: return FontIcons::FONT_ICON_CELL_SIGNAL_LOW;
		default: return FontIcons::FONT_ICON_CELL_SIGNAL_NONE;
		}
	}
	// 档位强调色：优/中用中性白，弱档琥珀；空档（未连接/延迟未知）用暗灰——
	// 图标常驻，空档是常态显示而非报警，不能抢注意力。
	ColorRGBA HudConnectionQualityColor(EHudConnectionQuality Quality)
	{
		switch(Quality)
		{
		case EHudConnectionQuality::HIGH: return ColorRGBA(0.98f, 0.99f, 1.0f, 1.0f);
		case EHudConnectionQuality::MEDIUM: return ColorRGBA(0.98f, 0.99f, 1.0f, 1.0f);
		case EHudConnectionQuality::LOW: return ColorRGBA(1.0f, 0.72f, 0.30f, 1.0f);
		default: return ColorRGBA(0.60f, 0.64f, 0.70f, 1.0f);
		}
	}

	void DrawMediaIslandOuterShadowFallback(IGraphics *pGraphics, const SHudMediaIslandSdfRenderState &State)
	{
		if(pGraphics == nullptr || State.m_OuterShadowSize <= 0.0f || State.m_OuterShadowOpacity <= 0.0f)
			return;

		constexpr int LayerCount = 4;
		const ColorRGBA LayerColor(0.0f, 0.0f, 0.0f, std::clamp(State.m_OuterShadowOpacity, 0.0f, 1.0f) / LayerCount);
		for(int Layer = LayerCount; Layer >= 1; --Layer)
		{
			const float Expansion = State.m_OuterShadowSize * Layer / LayerCount;
			DrawSmoothRoundedRect(
				pGraphics,
				State.m_MainRect.x - Expansion,
				State.m_MainRect.y - Expansion,
				State.m_MainRect.w + Expansion * 2.0f,
				State.m_MainRect.h + Expansion * 2.0f,
				State.m_MainRadius + Expansion,
				LayerColor,
				State.m_MainCorners);
			for(int i = 0; i < State.m_ItemCount; ++i)
			{
				const SHudMediaIslandSdfItem &Item = State.m_Items[i];
				const float Radius = std::max(0.0f, std::min(Item.m_Radii.x, Item.m_Radii.y));
				DrawSmoothRoundedRect(
					pGraphics,
					Item.m_Center.x - Item.m_Radii.x - Expansion,
					Item.m_Center.y - Item.m_Radii.y - Expansion,
					Item.m_Radii.x * 2.0f + Expansion * 2.0f,
					Item.m_Radii.y * 2.0f + Expansion * 2.0f,
					Radius + Expansion,
					LayerColor);
			}
			if(State.m_HasRightCapsule && State.m_RightCapsule.m_Rect.w > 0.0f && State.m_RightCapsule.m_Rect.h > 0.0f)
			{
				const CUIRect &Rect = State.m_RightCapsule.m_Rect;
				DrawSmoothRoundedRect(
					pGraphics,
					Rect.x - Expansion,
					Rect.y - Expansion,
					Rect.w + Expansion * 2.0f,
					Rect.h + Expansion * 2.0f,
					State.m_RightCapsule.m_Radius + Expansion,
					LayerColor,
					IGraphics::CORNER_ALL);
			}
		}
	}

	void DrawMediaIslandGeometryFallback(IGraphics *pGraphics, const SHudMediaIslandSdfRenderState &State)
	{
		if(pGraphics == nullptr)
			return;
		DrawMediaIslandOuterShadowFallback(pGraphics, State);
		DrawSmoothRoundedRect(pGraphics, State.m_MainRect.x, State.m_MainRect.y, State.m_MainRect.w, State.m_MainRect.h, State.m_MainRadius, State.m_BackgroundColor, State.m_MainCorners);
		qm_island::DrawGlowGeometry(*pGraphics, State.m_MainRect, State.m_MainRadius, State.m_ScreenPixelSize, State.m_Glow, false);
		for(int i = 0; i < State.m_ItemCount; ++i)
		{
			const SHudMediaIslandSdfItem &Item = State.m_Items[i];
			const float Radius = std::max(0.0f, std::min(Item.m_Radii.x, Item.m_Radii.y));
			DrawSmoothRoundedRect(
				pGraphics,
				Item.m_Center.x - Item.m_Radii.x,
				Item.m_Center.y - Item.m_Radii.y,
				Item.m_Radii.x * 2.0f,
				Item.m_Radii.y * 2.0f,
				Radius,
				State.m_BackgroundColor);
			if(Item.m_ContentAlpha > 0.001f)
			{
				const float RingRadius = State.m_RingRadius * Item.m_ContentScale;
				const float RingThickness = State.m_RingThickness * Item.m_ContentScale;
				DrawMediaIslandArcGeometry(pGraphics, Item.m_Center, RingRadius, RingThickness, 1.0f, Item.m_RingColor.WithAlpha(Item.m_RingColor.a * 0.18f * Item.m_ContentAlpha));
				DrawMediaIslandArcGeometry(pGraphics, Item.m_Center, RingRadius, RingThickness, Item.m_CountdownProgress, Item.m_RingColor.WithAlpha(Item.m_RingColor.a * Item.m_ContentAlpha));
			}
		}
		if(State.m_AttachedCard.m_Rect.w > 0.0f && State.m_AttachedCard.m_Rect.h > 0.0f)
		{
			const CUIRect &Rect = State.m_AttachedCard.m_Rect;
			DrawSmoothRoundedRect(pGraphics, Rect.x, Rect.y, Rect.w, Rect.h, State.m_AttachedCard.m_Radius, State.m_BackgroundColor, IGraphics::CORNER_ALL);
		}
		if(State.m_HasRightCapsule && State.m_RightCapsule.m_Rect.w > 0.0f && State.m_RightCapsule.m_Rect.h > 0.0f)
		{
			const CUIRect &Rect = State.m_RightCapsule.m_Rect;
			DrawSmoothRoundedRect(pGraphics, Rect.x, Rect.y, Rect.w, Rect.h, State.m_RightCapsule.m_Radius, State.m_BackgroundColor, IGraphics::CORNER_ALL);
		}
	}

	void DrawMediaIslandCountdownSatellite(
		IGraphics *pGraphics,
		vec2 Center,
		float SatelliteRadius,
		float RingRadius,
		float RingThickness,
		float Progress,
		float Alpha,
		float ScreenPixelSize,
		ColorRGBA BackgroundColor,
		ColorRGBA RingColor)
	{
		Alpha = std::clamp(Alpha, 0.0f, 1.0f);
		if(pGraphics == nullptr || SatelliteRadius <= 0.0f || RingRadius <= 0.0f || RingThickness <= 0.0f || Alpha <= 0.0f)
			return;

		BackgroundColor.a *= Alpha;
		SHudMediaIslandSdfRenderState State;
		State.m_MainRect = {Center.x - SatelliteRadius, Center.y - SatelliteRadius, SatelliteRadius * 2.0f, SatelliteRadius * 2.0f};
		State.m_MainRadius = SatelliteRadius;
		State.m_MainCorners = IGraphics::CORNER_ALL;
		State.m_ItemCount = 1;
		State.m_Items[0].m_Center = Center;
		State.m_Items[0].m_Radii = vec2();
		State.m_Items[0].m_ContentAlpha = Alpha;
		State.m_Items[0].m_CountdownProgress = std::clamp(Progress, 0.0f, 1.0f);
		State.m_Items[0].m_RingColor = RingColor;
		State.m_RingRadius = RingRadius;
		State.m_RingThickness = RingThickness;
		State.m_BackgroundColor = BackgroundColor;
		State.m_ScreenPixelSize = std::max(ScreenPixelSize, 0.0001f);
		State.m_OuterShadowSize = State.m_ScreenPixelSize * MEDIA_ISLAND_OUTER_SHADOW_PIXELS;
		State.m_OuterShadowOpacity = MEDIA_ISLAND_OUTER_SHADOW_OPACITY * BackgroundColor.a;
		State.m_Rect = QmHudMediaIslandSdfOuterRect(State);

		IGraphics::SMediaIslandSdfParams GpuSdfParams;
		if(!QmHudMediaIslandBuildGpuSdfParams(State, GpuSdfParams))
			return;
		if(pGraphics->HasMediaIslandSdf())
			pGraphics->RenderMediaIslandSdf(GpuSdfParams);
		else
			DrawMediaIslandGeometryFallback(pGraphics, State);
	}

	EQmIcon MediaIslandCountdownIcon(EHudMediaIslandCountdownType Type, bool Completed = false, bool SwapOutgoing = false)
	{
		if(Completed)
			return EQmIcon::CHECK;
		switch(Type)
		{
		case EHudMediaIslandCountdownType::SWAP: return SwapOutgoing ? EQmIcon::ARROW_RIGHT : EQmIcon::ARROW_LEFT;
		case EHudMediaIslandCountdownType::SWITCH: return EQmIcon::SWAP;
		case EHudMediaIslandCountdownType::MUTE: return EQmIcon::SPEAKER_SLASH;
		}
		return EQmIcon::COUNT;
	}

	const char *MediaIslandCountdownFontIcon(EQmIcon Icon)
	{
		switch(Icon)
		{
		case EQmIcon::CHECK: return "\xEE\x86\x82";
		case EQmIcon::ARROW_LEFT: return "\xEE\x81\x98";
		case EQmIcon::ARROW_RIGHT: return "\xEE\x81\xAC";
		case EQmIcon::SWAP: return "\xEE\xA0\xBC";
		case EQmIcon::SPEAKER_SLASH: return "\xEE\x91\x9A";
		default: return nullptr;
		}
	}

	// Rotation 为弧度，绕四边形中心旋转（QuadsSetRotation 的中心就是 quad 中心）；
	// 封面是圆形贴图，转起来只是图案在转，轮廓不变。
	bool DrawTexturedQuad(IGraphics *pGraphics, IGraphics::CTextureHandle Texture, vec2 Center, float Radius, float Alpha = 1.0f, float Rotation = 0.0f)
	{
		if(pGraphics == nullptr || !Texture.IsValid() || Texture.IsNullTexture() || Radius <= 0.0f || !pGraphics->IsTextureHandleAllocated(Texture))
			return false;

		pGraphics->WrapClamp();
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		pGraphics->QuadsSetRotation(Rotation);
		pGraphics->SetColor(1.0f, 1.0f, 1.0f, Alpha);
		const IGraphics::CQuadItem CoverQuad(Center.x - Radius, Center.y - Radius, Radius * 2.0f, Radius * 2.0f);
		pGraphics->QuadsDrawTL(&CoverQuad, 1);
		pGraphics->QuadsEnd();
		pGraphics->QuadsSetRotation(0.0f);
		pGraphics->WrapNormal();
		pGraphics->TextureClear();
		return true;
	}

	bool BuildSwapCountdownInfo(const CGameClient &GameClient, IClient &Client, int Dummy, const SSwapCountdownState &State, SSwapCountdownInfo &Out)
	{
		if(Dummy < 0 || Dummy >= NUM_DUMMIES)
			return false;

		const auto InstanceId = QmSwapCountdownDisplayId(State.m_InstanceId, Dummy);
		if(!InstanceId)
			return false;

		const int StartTick = State.m_StartTick;
		if(StartTick <= 0)
			return false;

		const int TickSpeed = Client.GameTickSpeed();
		const int CurTick = Client.GameTick(Dummy);
		const SHudMediaIslandSwapLifecycle Lifecycle = QmHudMediaIslandSwapLifecycle(StartTick, CurTick, TickSpeed);
		if(!Lifecycle.m_Visible)
			return false;

		const char *pCounterpart = State.m_Counterpart.c_str();
		if(pCounterpart[0] == '\0')
			pCounterpart = "?";
		const int TargetClientId = GameClient.m_aLocalIds[Dummy];
		const char *pLocal = TargetClientId >= 0 && TargetClientId < MAX_CLIENTS && GameClient.m_aClients[TargetClientId].m_aName[0] != '\0' ?
					     GameClient.m_aClients[TargetClientId].m_aName :
					     (Dummy == 0 ? Client.PlayerName() : Client.DummyName());
		const int SecondsLeft = Lifecycle.m_SecondsLeft;
		Out.m_Dummy = Dummy;
		Out.m_InstanceId = *InstanceId;
		Out.m_StartTick = StartTick;
		Out.m_Outgoing = State.m_Outgoing;
		Out.m_Lifecycle = Lifecycle;
		const char *pFrom = Out.m_Outgoing ? pLocal : pCounterpart;
		const char *pTo = Out.m_Outgoing ? pCounterpart : pLocal;
		str_copy(Out.m_aFromName, pFrom);
		str_copy(Out.m_aToName, pTo);
		int CounterpartId = -1;
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			if(GameClient.m_aClients[i].m_Active && str_comp(GameClient.m_aClients[i].m_aName, pCounterpart) == 0)
			{
				CounterpartId = i;
				break;
			}
		}
		Out.m_FromClientId = Out.m_Outgoing ? TargetClientId : CounterpartId;
		Out.m_ToClientId = Out.m_Outgoing ? CounterpartId : TargetClientId;
		if(!Lifecycle.m_Completed)
		{
			str_format(Out.m_aText, sizeof(Out.m_aText), "%s->%s Swap:%d秒", pFrom, pTo, SecondsLeft);
			Out.m_TextColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			str_format(Out.m_aText, sizeof(Out.m_aText), "%s->%s 可交换!", pFrom, pTo);
			Out.m_TextColor = ColorRGBA(0.5f, 1.0f, 0.5f, 1.0f);
		}

		return true;
	}

	bool BuildSwapCountdownList(const CGameClient &GameClient, IClient &Client, SSwapCountdownList &Out)
	{
		Out.m_Count = 0;
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			if(!QmHudMediaIslandSwapVisibleForConnection(Dummy, g_Config.m_ClDummy))
				continue;
			for(const SSwapCountdownState &State : GameClient.m_QmSwapCountdown.GetSwapCountdowns(Dummy))
			{
				if(Out.m_Count < (int)Out.m_aInfos.size() && BuildSwapCountdownInfo(GameClient, Client, Dummy, State, Out.m_aInfos[Out.m_Count]))
					++Out.m_Count;
			}
		}
		return Out.m_Count > 0;
	}

	float ResolveAnimatedLayoutValueEx(CUiV2AnimationRuntime &AnimRuntime, uint64_t NodeKey, EUiAnimProperty Property, float Target, float &LastTarget, float DurationSec, float DelaySec, EEasing Easing)
	{
		LastTarget = Target;
		if(DelaySec > 0.0f)
			return ResolveUiAnimValue(AnimRuntime, NodeKey, Property, Target, DurationSec + DelaySec, Easing);
		return ResolveUiAnimValue(AnimRuntime, NodeKey, Property, Target, DurationSec, Easing);
	}

	float ResolveAnimatedLayoutValue(CUiV2AnimationRuntime &AnimRuntime, uint64_t NodeKey, EUiAnimProperty Property, float Target, float &LastTarget)
	{
		return ResolveAnimatedLayoutValueEx(AnimRuntime, NodeKey, Property, Target, LastTarget, 0.10f, 0.0f, EEasing::EASE_OUT);
	}

	int GetMediaIslandSpectatorCount(const CGameClient &GameClient, const IClient &Client)
	{
		int Count = 0;
		if(Client.IsSixup())
		{
			for(int i = 0; i < MAX_CLIENTS; ++i)
			{
				if(i == GameClient.m_aLocalIds[0] || (Client.DummyConnected() && i == GameClient.m_aLocalIds[1]))
					continue;

				if(Client.m_TranslationContext.m_aClients[i].m_PlayerFlags7 & protocol7::PLAYERFLAG_WATCHING)
					++Count;
			}
		}
		else if(const CNetObj_SpectatorCount *pSpectatorCount = GameClient.m_Snap.m_pSpectatorCount)
		{
			Count = std::max(pSpectatorCount->m_NumSpectators, 0);
		}

		return Count;
	}

}

CHud::CHud()
{
	m_DDRaceEffectsTextContainerIndex.Reset();
	m_PlayerAngleTextContainerIndex.Reset();
	m_PlayerPrevAngle = -INFINITY;
	m_DiagnosticLossSignature = UINT64_MAX;
	m_LocalTimeV2AnimState.Reset();
	m_MediaIslandAnimState.Reset();
	m_MediaIslandFrameCache.Reset();
	m_RecordingStatusAnimState.Reset();
	m_SwitchCountdownAnimState.Reset();
	ResetSwitchCountdownRings();
	m_SwitchCountdownTracker.Reset();
	m_HookCountdownRing.Reset();
	m_MediaIslandMuteState.Reset();
	m_vLocalTimeLayoutChildrenScratch.resize(1);

	for(int i = 0; i < 2; i++)
	{
		m_aPlayerSpeedTextContainers[i].Reset();
		m_aPlayerPrevSpeed[i] = -INFINITY;
		m_aPlayerPositionContainers[i].Reset();
		m_aPlayerPrevPosition[i] = -INFINITY;
	}
}

void CHud::HandleSpamProtectionMessage(const char *pMessage)
{
	if(pMessage == nullptr || Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	const char *pMainName = Client()->PlayerName();
	const int MainId = GameClient()->m_aLocalIds[0];
	if(MainId >= 0 && MainId < MAX_CLIENTS && GameClient()->m_aClients[MainId].m_aName[0] != '\0')
		pMainName = GameClient()->m_aClients[MainId].m_aName;

	const char *pDummyName = "";
	if(Client()->DummyConnected())
	{
		pDummyName = Client()->DummyName();
		const int DummyId = GameClient()->m_aLocalIds[1];
		if(DummyId >= 0 && DummyId < MAX_CLIENTS && GameClient()->m_aClients[DummyId].m_aName[0] != '\0')
			pDummyName = GameClient()->m_aClients[DummyId].m_aName;
	}

	int Seconds = 0;
	const EHudMediaIslandMuteMessage Message = QmHudParseSpamProtectionMute(pMessage, pMainName, pDummyName, Seconds);
	if(Message == EHudMediaIslandMuteMessage::NONE || Seconds <= 0)
		return;

	auto &MuteState = m_MediaIslandMuteState;
	const int64_t Now = time_get();
	const int64_t RemainingTicks = static_cast<int64_t>(Seconds) * time_freq();
	if(Message == EHudMediaIslandMuteMessage::SPAM_BROADCAST)
	{
		const bool Duplicate = MuteState.m_Confirmed && Now < MuteState.m_EndTick && std::abs(MuteState.m_DurationTicks - RemainingTicks) < time_freq();
		if(Duplicate)
			return;
		MuteState.m_Confirmed = true;
		MuteState.m_TriggerTick = Now;
		MuteState.m_DurationTicks = RemainingTicks;
		MuteState.m_EndTick = Now + RemainingTicks;
	}
	else if(MuteState.m_Confirmed && Now < MuteState.m_EndTick)
	{
		MuteState.m_EndTick = Now + RemainingTicks;
	}
}

void CHud::ResetHudContainers()
{
	for(auto &ScoreInfo : m_aScoreInfo)
	{
		TextRender()->DeleteTextContainer(ScoreInfo.m_OptionalNameTextContainerIndex);
		TextRender()->DeleteTextContainer(ScoreInfo.m_TextRankContainerIndex);
		TextRender()->DeleteTextContainer(ScoreInfo.m_TextScoreContainerIndex);

		ScoreInfo.Reset();
	}

	TextRender()->DeleteTextContainer(m_DDRaceEffectsTextContainerIndex);
	TextRender()->DeleteTextContainer(m_PlayerAngleTextContainerIndex);
	m_PlayerPrevAngle = -INFINITY;
	for(int i = 0; i < 2; i++)
	{
		TextRender()->DeleteTextContainer(m_aPlayerSpeedTextContainers[i]);
		m_aPlayerPrevSpeed[i] = -INFINITY;
		TextRender()->DeleteTextContainer(m_aPlayerPositionContainers[i]);
		m_aPlayerPrevPosition[i] = -INFINITY;
	}

	m_DiagnosticLossSignature = UINT64_MAX;
	m_LocalTimeV2AnimState.Reset();
	m_MediaIslandAnimState.Reset();
	m_MediaIslandFrameCache.Reset();
	m_RecordingStatusAnimState.Reset();
	m_SwitchCountdownAnimState.Reset();
	ResetSwitchCountdownRings();
	m_SwitchCountdownTracker.Reset();
	m_HookCountdownRing.Reset();
	m_WeaponBarAnim.Reset();
}

void CHud::OnWindowResize()
{
	ResetHudContainers();
}

void CHud::OnReset()
{
	m_FinishSummarySurface.Reset(*Graphics());
	m_LyricsIslandAnchorValid = false;
	m_LyricsIslandAnchor = {};
	m_IslandGlow = {};
	m_MessageMotion = {};
	m_LyricsVisibility = {};
	m_TimeCpDiff = 0.0f;
	m_DDRaceTime = 0;
	m_FinishTimeLastReceivedTick = 0;
	m_TimeCpLastReceivedTick = 0;
	m_ShowFinishTime = false;
	m_aPlayerRecord[0] = -1.0f;
	m_aPlayerRecord[1] = -1.0f;
	m_aPlayerSpeed[0] = 0;
	m_aPlayerSpeed[1] = 0;
	m_aLastPlayerSpeedChange[0] = ESpeedChange::NONE;
	m_aLastPlayerSpeedChange[1] = ESpeedChange::NONE;
	m_LastSpectatorCountTick = 0;
	for(auto &Progress : m_aIslandMapProgress)
		Progress.Reset();
	for(auto &Progress : m_aMapProgress)
		Progress.Reset();
	m_MediaIslandAnimState.Reset();
	m_MediaIslandFrameCache.Reset();
	m_MediaIslandMuteState.Reset();
	m_RecordingStatusAnimState.Reset();

	ResetHudContainers();
}

void CHud::OnShutdown()
{
	m_QqIcon.Shutdown(Graphics());
}

void CHud::OnInit()
{
	OnReset();
	m_QqIcon.Init(Graphics());

	Graphics()->SetColor(1.0, 1.0, 1.0, 1.0);

	m_HudQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	PrepareAmmoHealthAndArmorQuads();

	// all cursors for the different weapons
	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[i].m_pSpriteCursor, ScaleX, ScaleY);
		m_aCursorOffset[i] = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 64.f * ScaleX, 64.f * ScaleY);
	}

	// the flags
	m_FlagOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 8.f, 16.f);

	PreparePlayerStateQuads();

	Graphics()->QuadContainerUpload(m_HudQuadContainerIndex);
}

void CHud::DestroyDummyMiniViewRenderTarget()
{
	if(m_DummyMiniViewGraphicsVersion == Graphics()->GraphicsResourcesResetVersion())
		Graphics()->DestroyRenderTarget(&m_DummyMiniViewRenderTarget);
	else
		m_DummyMiniViewRenderTarget.Invalidate();
	m_DummyMiniViewRenderTargetWidth = 0;
	m_DummyMiniViewRenderTargetHeight = 0;
}

IGraphics::CRenderTargetHandle CHud::MediaIslandBlurBackdrop()
{
	if(!QmHudMediaIslandShouldPrepareBackdropBlur(g_Config.m_QmHudIslandBgOpacity, g_Config.m_QmGaussianBlur != 0) || !Graphics()->HasMediaIslandSdf())
		return IGraphics::CRenderTargetHandle();
	// 共享背景层已冻结，HUD 按需复用本帧模糊，无需自行捕获交换链。
	Ui()->PrepareGaussianBlur();
	if(!Ui()->GaussianBlurTargetReady())
		return IGraphics::CRenderTargetHandle();
	return Ui()->GaussianBlurTarget();
}

void CHud::OnRelease()
{
	m_FinishSummarySurface.Reset(*Graphics());
	DestroyDummyMiniViewRenderTarget();
	m_MediaIslandFrameCache.Reset();
}

void CHud::RenderGameTimer()
{
	SHudGameTimerInfo TimerInfo = BuildHudGameTimerInfo(*GameClient(), *Client(), TextRender(), m_Width);
	const bool Preview = GameClient()->m_HudEditor.IsActive() && g_Config.m_ClShowhudTimer && !TimerInfo.m_Visible;
	if(!TimerInfo.m_Visible && !Preview)
		return;
	if(Preview)
	{
		str_copy(TimerInfo.m_aText, "11:56.13", sizeof(TimerInfo.m_aText));
		TimerInfo.m_FontSize = 10.0f;
		TimerInfo.m_W = TextRender()->TextWidth(TimerInfo.m_FontSize, TimerInfo.m_aText, -1, -1.0f);
		TimerInfo.m_X = m_Width * 0.5f - TimerInfo.m_W * 0.5f;
		TimerInfo.m_Left = TimerInfo.m_X;
		TimerInfo.m_Visible = true;
		TimerInfo.m_Alpha = 1.0f;
		TimerInfo.m_IsCritical = false;
	}

	if(!g_Config.m_QmHudIslandEnabled)
	{
		m_RecordingStatusAnimState.Reset();
		const float TimerWidth = TextRender()->TextWidth(TimerInfo.m_FontSize, TimerInfo.m_aText, -1, -1.0f);
		const CUIRect TimerRect = {TimerInfo.m_X - 4.0f, TimerInfo.m_Y - 2.0f, TimerWidth + 8.0f, TimerInfo.m_FontSize + 6.0f};
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::GameTimer, TimerRect);

		const ColorRGBA PrevTextColor = TextRender()->GetTextColor();
		if(TimerInfo.m_IsCritical)
			TextRender()->TextColor(1.0f, 0.25f, 0.25f, TimerInfo.m_Alpha);
		else
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, TimerInfo.m_Alpha);
		TextRender()->Text(TimerInfo.m_X, TimerInfo.m_Y, TimerInfo.m_FontSize, TimerInfo.m_aText, -1.0f);
		TextRender()->TextColor(PrevTextColor);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}

	const SHudTopTimerCapsuleInfo TimerCapsule = BuildHudTopTimerCapsuleInfo(TimerInfo);
	if(!TimerCapsule.m_Visible)
		return;

	constexpr float TimerRadius = QmHudMediaIslandScaled(8.0f);
	constexpr float StatusSectionGap = QmHudMediaIslandScaled(3.0f);
	constexpr float StatusPaddingLeft = QmHudMediaIslandScaled(4.0f);
	constexpr float StatusPaddingRight = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusDotSize = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusDotGap = QmHudMediaIslandScaled(4.0f);
	constexpr float StatusFontSize = QmHudMediaIslandScaled(5.3f);

	char aRecordingBuf[512];
	const bool ShowRecordingStatus = BuildHudRecordingStatusText(*GameClient(), aRecordingBuf, sizeof(aRecordingBuf));
	const float StatusTextWidth = ShowRecordingStatus ? std::round(TextRender()->TextBoundingBox(StatusFontSize, aRecordingBuf).m_W) : 0.0f;
	const float RawCollapsedWidth = StatusPaddingLeft + StatusDotSize + StatusPaddingRight;
	const float RawExpandedWidth = StatusPaddingLeft + StatusDotSize + StatusDotGap + StatusTextWidth + StatusPaddingRight;
	const bool ScoreboardExpanded = GameClient()->m_Scoreboard.IsActive();
	const float TimerBoxX = TimerCapsule.m_BoxX;
	const float TimerTextX = TimerCapsule.m_TextX;
	const float StatusSectionX = TimerBoxX + TimerCapsule.m_BoxW + StatusSectionGap;
	const float CollapsedWidth = RawCollapsedWidth;
	const float ExpandedWidth = RawExpandedWidth;
	const float TargetStatusWidth = ShowRecordingStatus ? (ScoreboardExpanded ? ExpandedWidth : CollapsedWidth) : 0.0f;
	const float TargetStatusAlpha = ShowRecordingStatus ? 1.0f : 0.0f;
	const float TargetTextAlpha = ShowRecordingStatus && ScoreboardExpanded ? 1.0f : 0.0f;

	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	const uint64_t StatusBoxNode = HudRecordingStatusNodeKey("box");
	const uint64_t StatusTextNode = HudRecordingStatusNodeKey("text");
	if(!m_RecordingStatusAnimState.m_Initialized)
	{
		m_RecordingStatusAnimState.m_TargetWidth = TargetStatusWidth;
		m_RecordingStatusAnimState.m_TargetAlpha = TargetStatusAlpha;
		m_RecordingStatusAnimState.m_TargetTextAlpha = TargetTextAlpha;
		SetUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::WIDTH, TargetStatusWidth);
		SetUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::ALPHA, TargetStatusAlpha);
		SetUiPresentationStateValue(AnimRuntime, StatusTextNode, EUiAnimProperty::ALPHA, TargetTextAlpha);
		m_RecordingStatusAnimState.m_Initialized = true;
	}

	const float StatusWidth = ResolveAnimatedLayoutValueEx(AnimRuntime, StatusBoxNode, EUiAnimProperty::WIDTH, TargetStatusWidth, m_RecordingStatusAnimState.m_TargetWidth, 0.16f, 0.0f, EEasing::EASE_OUT);
	const float StatusAlpha = std::clamp(ResolveAnimatedLayoutValueEx(AnimRuntime, StatusBoxNode, EUiAnimProperty::ALPHA, TargetStatusAlpha, m_RecordingStatusAnimState.m_TargetAlpha, 0.10f, 0.0f, EEasing::EASE_OUT), 0.0f, 1.0f);
	const float StatusTextAlpha = std::clamp(ResolveAnimatedLayoutValueEx(AnimRuntime, StatusTextNode, EUiAnimProperty::ALPHA, TargetTextAlpha, m_RecordingStatusAnimState.m_TargetTextAlpha, 0.08f, 0.0f, EEasing::EASE_OUT), 0.0f, 1.0f);
	const bool RenderStatusSection = StatusWidth > 1.0f && StatusAlpha > 0.01f;
	const float CombinedWidth = TimerCapsule.m_BoxW + (RenderStatusSection ? (StatusSectionGap + StatusWidth) : 0.0f);
	const CUIRect TimerRect = {TimerBoxX, TimerCapsule.m_BoxY, CombinedWidth, TimerCapsule.m_BoxH};
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::GameTimer, TimerRect);

	const unsigned int PrevFlags = TextRender()->GetRenderFlags();
	const ColorRGBA PrevTextColor = TextRender()->GetTextColor();
	const ColorRGBA PrevOutlineColor = TextRender()->GetTextOutlineColor();
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
	TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f);

	DrawSmoothRoundedRect(Graphics(), TimerBoxX, TimerCapsule.m_BoxY, CombinedWidth, TimerCapsule.m_BoxH, TimerRadius, ColorRGBA(0.04f, 0.05f, 0.07f, 0.80f), HudEditorScope.m_Corners);
	if(TimerCapsule.m_IsCritical)
		TextRender()->TextColor(1.0f, 0.25f, 0.25f, TimerCapsule.m_Alpha);
	else
		TextRender()->TextColor(0.98f, 0.99f, 1.0f, 0.98f);
	TextRender()->Text(TimerTextX, TimerCapsule.m_TextY, TimerCapsule.m_FontSize, TimerCapsule.m_aText, -1.0f);

	if(RenderStatusSection)
	{
		const float DividerX = TimerBoxX + TimerCapsule.m_BoxW + StatusSectionGap * 0.5f;
		Graphics()->DrawRect(DividerX, TimerCapsule.m_BoxY + QmHudMediaIslandScaled(4.0f), QmHudMediaIslandScaled(0.75f), TimerCapsule.m_BoxH - QmHudMediaIslandScaled(8.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f * StatusAlpha), IGraphics::CORNER_ALL, QmHudMediaIslandScaled(0.375f));

		const vec2 DotCenter(StatusSectionX + StatusPaddingLeft + StatusDotSize * 0.5f, TimerCapsule.m_BoxY + TimerCapsule.m_BoxH * 0.5f);
		(void)DotCenter;
		// 用户校准：录制状态不再显示红点；计分板（Tab）展开时保留文本状态显示。

		const float RecordingTextFade = QmHudRecordingPresentation(ShowRecordingStatus, ScoreboardExpanded, false, false).RecordingTextAlpha(StatusTextAlpha);
		if(RecordingTextFade > 0.001f && StatusWidth > RawCollapsedWidth + QmHudMediaIslandScaled(2.0f))
		{
			const float TextX = StatusSectionX + StatusPaddingLeft + StatusDotSize + StatusDotGap;
			const float TextY = TimerCapsule.m_BoxY + (TimerCapsule.m_BoxH - StatusFontSize) * 0.5f - QmHudMediaIslandScaled(0.5f);
			TextRender()->TextColor(0.97f, 0.98f, 1.0f, 0.90f);
			const CUiScopedControlAlphaScale AlphaScale(Ui(), RecordingTextFade);
			TextRender()->Text(TextX, TextY, StatusFontSize, aRecordingBuf, -1.0f);
		}
	}

	TextRender()->TextColor(PrevTextColor);
	TextRender()->TextOutlineColor(PrevOutlineColor);
	TextRender()->SetRenderFlags(PrevFlags);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderPauseNotification()
{
	const bool Paused = (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED) != 0;
	const bool GameOver = (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) != 0;
	if(!Paused || GameOver)
		return;

	const char *pText = Localize("Game paused");
	float FontSize = 20.0f;
	float w = TextRender()->TextWidth(FontSize, pText, -1, -1.0f);
	const float X = 150.0f * Graphics()->ScreenAspect() - w / 2.0f;
	const float Y = 50.0f;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::PauseNotification, {X, Y, w, FontSize + 4.0f});
	TextRender()->Text(X, Y, FontSize, pText, -1.0f);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderSuddenDeath()
{
	const bool SuddenDeath = (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_SUDDENDEATH) != 0;
	if(!SuddenDeath)
		return;

	float Half = m_Width / 2.0f;
	const char *pText = Localize("Sudden Death");
	float FontSize = 12.0f;
	float w = TextRender()->TextWidth(FontSize, pText, -1, -1.0f);
	const float X = Half - w / 2.0f;
	const float Y = 2.0f;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::SuddenDeath, {X, Y, w, FontSize + 4.0f});
	TextRender()->Text(X, Y, FontSize, pText, -1.0f);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderScoreHud()
{
	// render small score hud
	if(!(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
	{
		// 选框宽度跟随内容：分数位数、名次位数和旗帜/人物占位变化时都从左缘伸缩，
		// 不再用固定 150 宽的框把左侧空出来。
		const float EditorWidth = m_ScoreHudEditorWidth > 0.0f ? m_ScoreHudEditorWidth : 150.0f;
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::ScoreHud, {m_Width - EditorWidth, 229.0f, EditorWidth, 56.0f});
		const int ScoreHudCorners = HudEditorScope.m_Corners;
		float StartY = 229.0f; // the height of this display is 56, so EndY is 285

		const float ScoreSingleBoxHeight = 18.0f;

		bool ForceScoreInfoInit = !m_aScoreInfo[0].m_Initialized || !m_aScoreInfo[1].m_Initialized;
		m_aScoreInfo[0].m_Initialized = m_aScoreInfo[1].m_Initialized = true;

		if(GameClient()->IsTeamPlay() && GameClient()->m_Snap.m_pGameDataObj)
		{
			char aScoreTeam[2][16];
			str_format(aScoreTeam[TEAM_RED], sizeof(aScoreTeam[TEAM_RED]), "%d", GameClient()->m_Snap.m_pGameDataObj->m_TeamscoreRed);
			str_format(aScoreTeam[TEAM_BLUE], sizeof(aScoreTeam[TEAM_BLUE]), "%d", GameClient()->m_Snap.m_pGameDataObj->m_TeamscoreBlue);

			bool aRecreateTeamScore[2];

			const int aFlagCarrier[2] = {
				GameClient()->m_Snap.m_pGameDataObj->m_FlagCarrierRed,
				GameClient()->m_Snap.m_pGameDataObj->m_FlagCarrierBlue};

			bool RecreateRect = ForceScoreInfoInit;
			for(int t = 0; t < 2; t++)
			{
				aRecreateTeamScore[t] = str_comp(aScoreTeam[t], m_aScoreInfo[t].m_aScoreText) != 0 ||
							SScoreInfo::NeedsTextContainer(m_aScoreInfo[t].m_TextScoreContainerIndex, aScoreTeam[t]);
				if(aRecreateTeamScore[t])
				{
					m_aScoreInfo[t].m_ScoreTextWidth = TextRender()->TextWidth(14.0f, aScoreTeam[t], -1, -1.0f);
					str_copy(m_aScoreInfo[t].m_aScoreText, aScoreTeam[t]);
					RecreateRect = true;
				}
			}

			static float s_TextWidth100 = TextRender()->TextWidth(14.0f, "100", -1, -1.0f);
			float ScoreWidthMax = std::max(std::max(m_aScoreInfo[0].m_ScoreTextWidth, m_aScoreInfo[1].m_ScoreTextWidth), s_TextWidth100);
			float Split = 3.0f;
			float ImageSize = (GameClient()->m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS) ? 16.0f : Split;
			m_ScoreHudEditorWidth = QmScoreHudTeamBoxRect(m_Width, 229.0f, ScoreWidthMax, ImageSize, 56.0f).w;
			for(int t = 0; t < 2; t++)
			{
				const CUIRect TeamBox = QmScoreHudTeamBoxRect(m_Width, StartY + t * 20, ScoreWidthMax, ImageSize, ScoreSingleBoxHeight);
				// draw box
				const ColorRGBA TeamBoxColor = t == 0 ? ColorRGBA(0.975f, 0.17f, 0.17f, 0.3f) : ColorRGBA(0.17f, 0.46f, 0.975f, 0.3f);
				Ui()->RenderGaussianBlur({TeamBox.x, TeamBox.y, TeamBox.w, TeamBox.h}, 1.0f, ScoreHudCorners, 5.0f);
				DrawRoundedSurface(Ui(), TeamBox, TeamBoxColor, ColorRGBA(), 5.0f, 0.0f, ScoreHudCorners);

				// draw score
				if(aRecreateTeamScore[t])
				{
					CTextCursor Cursor;
					Cursor.SetPosition(vec2(m_Width - ScoreWidthMax + (ScoreWidthMax - m_aScoreInfo[t].m_ScoreTextWidth) / 2 - Split, StartY + t * 20 + (18.f - 14.f) / 2.f));
					Cursor.m_FontSize = 14.0f;
					TextRender()->RecreateTextContainer(m_aScoreInfo[t].m_TextScoreContainerIndex, &Cursor, aScoreTeam[t]);
				}
				if(m_aScoreInfo[t].m_TextScoreContainerIndex.Valid())
				{
					ColorRGBA TColor(1.f, 1.f, 1.f, 1.f);
					ColorRGBA TOutlineColor(0.f, 0.f, 0.f, 0.3f);
					TextRender()->RenderTextContainer(m_aScoreInfo[t].m_TextScoreContainerIndex, TColor, TOutlineColor);
				}

				if(GameClient()->m_Snap.m_pGameInfoObj->m_GameFlags & GAMEFLAG_FLAGS)
				{
					int BlinkTimer = (GameClient()->m_aFlagDropTick[t] != 0 &&
								 (Client()->GameTick(g_Config.m_ClDummy) - GameClient()->m_aFlagDropTick[t]) / Client()->GameTickSpeed() >= 25) ?
								 10 :
								 20;
					if(aFlagCarrier[t] == FLAG_ATSTAND || (aFlagCarrier[t] == FLAG_TAKEN && ((Client()->GameTick(g_Config.m_ClDummy) / BlinkTimer) & 1)))
					{
						// draw flag
						Graphics()->TextureSet(t == 0 ? GameClient()->m_GameSkin.m_SpriteFlagRed : GameClient()->m_GameSkin.m_SpriteFlagBlue);
						Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
						Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_FlagOffset, m_Width - ScoreWidthMax - ImageSize, StartY + 1.0f + t * 20);
					}
					else if(aFlagCarrier[t] >= 0)
					{
						// draw name of the flag holder
						int Id = aFlagCarrier[t] % MAX_CLIENTS;
						char aNameBuf[MAX_NAME_LENGTH];
						GameClient()->FormatStreamerName(Id, aNameBuf, sizeof(aNameBuf));
						const char *pName = aNameBuf;
						if(str_comp(pName, m_aScoreInfo[t].m_aPlayerNameText) != 0 || RecreateRect ||
							SScoreInfo::NeedsTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, pName))
						{
							str_copy(m_aScoreInfo[t].m_aPlayerNameText, pName);

							const float NameWidth = TextRender()->TextWidth(8.0f, pName, -1, -1.0f);

							CTextCursor Cursor;
							Cursor.SetPosition(vec2(QmScoreHudNameX(TeamBox.x, TeamBox.w, NameWidth, m_Width), StartY + (t + 1) * 20.0f - 2.0f));
							Cursor.m_FontSize = 8.0f;
							TextRender()->RecreateTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, &Cursor, pName);
						}

						if(m_aScoreInfo[t].m_OptionalNameTextContainerIndex.Valid())
						{
							ColorRGBA TColor(1.f, 1.f, 1.f, 1.f);
							ColorRGBA TOutlineColor(0.f, 0.f, 0.f, 0.3f);
							TextRender()->RenderTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, TColor, TOutlineColor);
						}

						// draw tee of the flag holder
						CTeeRenderInfo TeeInfo = GameClient()->m_aClients[Id].m_RenderInfo;
						TeeInfo.m_Size = ScoreSingleBoxHeight;

						RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(m_Width - ScoreWidthMax - TeeInfo.m_Size / 2 - Split, StartY + (t * 20) + ScoreSingleBoxHeight / 2.0f));
					}
				}
				StartY += 8.0f;
			}
		}
		else
		{
			int Local = -1;
			int aPos[2] = {1, 2};
			const CNetObj_PlayerInfo *apPlayerInfo[2] = {nullptr, nullptr};
			int i = 0;
			for(int t = 0; t < 2 && i < MAX_CLIENTS && GameClient()->m_Snap.m_apInfoByScore[i]; ++i)
			{
				if(GameClient()->m_Snap.m_apInfoByScore[i]->m_Team != TEAM_SPECTATORS)
				{
					apPlayerInfo[t] = GameClient()->m_Snap.m_apInfoByScore[i];
					if(apPlayerInfo[t]->m_ClientId == GameClient()->m_Snap.m_LocalClientId)
						Local = t;
					++t;
				}
			}
			// search local player info if not a spectator, nor within top2 scores
			if(Local == -1 && GameClient()->m_Snap.m_pLocalInfo && GameClient()->m_Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS)
			{
				for(; i < MAX_CLIENTS && GameClient()->m_Snap.m_apInfoByScore[i]; ++i)
				{
					if(GameClient()->m_Snap.m_apInfoByScore[i]->m_Team != TEAM_SPECTATORS)
						++aPos[1];
					if(GameClient()->m_Snap.m_apInfoByScore[i]->m_ClientId == GameClient()->m_Snap.m_LocalClientId)
					{
						apPlayerInfo[1] = GameClient()->m_Snap.m_apInfoByScore[i];
						Local = 1;
						break;
					}
				}
			}
			char aScore[2][16];
			for(int t = 0; t < 2; ++t)
			{
				if(apPlayerInfo[t])
					GameClient()->m_Snap.m_aPlayerScores[apPlayerInfo[t]->m_ClientId].Format(aScore[t], sizeof(aScore[t]));
				else
					aScore[t][0] = 0;
			}

			const bool RecreateScores = str_comp(aScore[0], m_aScoreInfo[0].m_aScoreText) != 0 ||
						    str_comp(aScore[1], m_aScoreInfo[1].m_aScoreText) != 0 ||
						    SScoreInfo::NeedsTextContainer(m_aScoreInfo[0].m_TextScoreContainerIndex, aScore[0]) ||
						    SScoreInfo::NeedsTextContainer(m_aScoreInfo[1].m_TextScoreContainerIndex, aScore[1]) ||
						    m_LastLocalClientId != GameClient()->m_Snap.m_LocalClientId;
			m_LastLocalClientId = GameClient()->m_Snap.m_LocalClientId;

			bool RecreateRect = ForceScoreInfoInit;
			for(int t = 0; t < 2; t++)
			{
				if(RecreateScores)
				{
					m_aScoreInfo[t].m_ScoreTextWidth = TextRender()->TextWidth(14.0f, aScore[t], -1, -1.0f);
					str_copy(m_aScoreInfo[t].m_aScoreText, aScore[t]);
					RecreateRect = true;
				}

				if(apPlayerInfo[t])
				{
					int Id = apPlayerInfo[t]->m_ClientId;
					if(Id >= 0 && Id < MAX_CLIENTS)
					{
						char aNameBuf[MAX_NAME_LENGTH];
						GameClient()->FormatStreamerName(Id, aNameBuf, sizeof(aNameBuf));
						const char *pName = aNameBuf;
						if(str_comp(pName, m_aScoreInfo[t].m_aPlayerNameText) != 0 ||
							SScoreInfo::NeedsTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, pName))
							RecreateRect = true;
					}
				}
				else
				{
					if(m_aScoreInfo[t].m_aPlayerNameText[0] != 0)
						RecreateRect = true;
				}

				char aBuf[16];
				str_format(aBuf, sizeof(aBuf), "%d.", aPos[t]);
				if(str_comp(aBuf, m_aScoreInfo[t].m_aRankText) != 0 ||
					SScoreInfo::NeedsTextContainer(m_aScoreInfo[t].m_TextRankContainerIndex, aBuf))
				{
					m_aScoreInfo[t].m_RankTextWidth = TextRender()->TextWidth(10.0f, aBuf, -1, -1.0f);
					RecreateRect = true;
				}
			}

			static float s_TextWidth10 = TextRender()->TextWidth(14.0f, "10", -1, -1.0f);
			float ScoreWidthMax = std::max(std::max(m_aScoreInfo[0].m_ScoreTextWidth, m_aScoreInfo[1].m_ScoreTextWidth), s_TextWidth10);
			float Split = 3.0f;
			const auto ScoreLayout = QmScoreHudLayout(m_Width, ScoreWidthMax, std::max(m_aScoreInfo[0].m_RankTextWidth, m_aScoreInfo[1].m_RankTextWidth), ScoreSingleBoxHeight);
			m_ScoreHudEditorWidth = ScoreLayout.m_BoxWidth;

			for(int t = 0; t < 2; t++)
			{
				// draw box
				const CUIRect ScoreBox{ScoreLayout.m_BoxLeft, StartY + t * 20, ScoreLayout.m_BoxWidth, ScoreSingleBoxHeight};
				const ColorRGBA ScoreBoxColor = t == Local ? ColorRGBA(1.0f, 1.0f, 1.0f, 0.25f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f);
				Ui()->RenderGaussianBlur(ScoreBox, 1.0f, ScoreHudCorners, 5.0f);
				DrawRoundedSurface(Ui(), ScoreBox, ScoreBoxColor, ColorRGBA(), 5.0f, 0.0f, ScoreHudCorners);

				if(RecreateScores)
				{
					CTextCursor Cursor;
					Cursor.SetPosition(vec2(m_Width - ScoreWidthMax + (ScoreWidthMax - m_aScoreInfo[t].m_ScoreTextWidth) - Split, StartY + t * 20 + (18.f - 14.f) / 2.f));
					Cursor.m_FontSize = 14.0f;
					TextRender()->RecreateTextContainer(m_aScoreInfo[t].m_TextScoreContainerIndex, &Cursor, aScore[t]);
				}
				// draw score
				if(m_aScoreInfo[t].m_TextScoreContainerIndex.Valid())
				{
					ColorRGBA TColor(1.f, 1.f, 1.f, 1.f);
					ColorRGBA TOutlineColor(0.f, 0.f, 0.f, 0.3f);
					TextRender()->RenderTextContainer(m_aScoreInfo[t].m_TextScoreContainerIndex, TColor, TOutlineColor);
				}

				if(apPlayerInfo[t])
				{
					// draw name
					int Id = apPlayerInfo[t]->m_ClientId;
					if(Id >= 0 && Id < MAX_CLIENTS)
					{
						char aNameBuf[MAX_NAME_LENGTH];
						GameClient()->FormatStreamerName(Id, aNameBuf, sizeof(aNameBuf));
						const char *pName = aNameBuf;
						if(RecreateRect)
						{
							str_copy(m_aScoreInfo[t].m_aPlayerNameText, pName);

							CTextCursor Cursor;
							Cursor.SetPosition(vec2(ScoreLayout.m_RankX, StartY + (t + 1) * 20.0f - 2.0f));
							Cursor.m_FontSize = 8.0f;
							Cursor.m_LineWidth = m_Width - Split - ScoreLayout.m_RankX;
							Cursor.m_Flags |= TEXTFLAG_ELLIPSIS_AT_END;
							TextRender()->RecreateTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, &Cursor, pName);
						}

						if(m_aScoreInfo[t].m_OptionalNameTextContainerIndex.Valid())
						{
							ColorRGBA TColor(1.f, 1.f, 1.f, 1.f);
							ColorRGBA TOutlineColor(0.f, 0.f, 0.f, 0.3f);
							TextRender()->RenderTextContainer(m_aScoreInfo[t].m_OptionalNameTextContainerIndex, TColor, TOutlineColor);
						}

						// draw tee
						CTeeRenderInfo TeeInfo = GameClient()->m_aClients[Id].m_RenderInfo;
						TeeInfo.m_Size = ScoreSingleBoxHeight;

						RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, vec2(ScoreLayout.m_TeeX, StartY + (t * 20) + ScoreSingleBoxHeight / 2.0f));
					}
				}
				else
				{
					m_aScoreInfo[t].m_aPlayerNameText[0] = 0;
				}

				// draw position
				char aBuf[16];
				str_format(aBuf, sizeof(aBuf), "%d.", aPos[t]);
				if(RecreateRect)
				{
					str_copy(m_aScoreInfo[t].m_aRankText, aBuf);

					CTextCursor Cursor;
					Cursor.SetPosition(vec2(ScoreLayout.m_RankX, StartY + t * 20 + (18.f - 10.f) / 2.f));
					Cursor.m_FontSize = 10.0f;
					TextRender()->RecreateTextContainer(m_aScoreInfo[t].m_TextRankContainerIndex, &Cursor, aBuf);
				}
				if(m_aScoreInfo[t].m_TextRankContainerIndex.Valid())
				{
					ColorRGBA TColor(1.f, 1.f, 1.f, 1.f);
					ColorRGBA TOutlineColor(0.f, 0.f, 0.f, 0.3f);
					TextRender()->RenderTextContainer(m_aScoreInfo[t].m_TextRankContainerIndex, TColor, TOutlineColor);
				}

				StartY += 8.0f;
			}
		}
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
	}
}

void CHud::RenderWarmupTimer()
{
	// render warmup timer
	const bool RaceTime = (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME) != 0;
	if(GameClient()->m_Snap.m_pGameInfoObj->m_WarmupTimer <= 0 || RaceTime)
		return;

	char aBuf[256];
	float FontSize = 20.0f;
	float w = TextRender()->TextWidth(FontSize, Localize("Warmup"), -1, -1.0f);
	const int Seconds = GameClient()->m_Snap.m_pGameInfoObj->m_WarmupTimer / Client()->GameTickSpeed();
	if(Seconds < 5)
		str_format(aBuf, sizeof(aBuf), "%d.%d", Seconds, (GameClient()->m_Snap.m_pGameInfoObj->m_WarmupTimer * 10 / Client()->GameTickSpeed()) % 10);
	else
		str_format(aBuf, sizeof(aBuf), "%d", Seconds);
	const float LabelWidth = w;
	w = TextRender()->TextWidth(FontSize, Seconds < 5 ? "0.0" : aBuf, -1, -1.0f);
	const float MaxWidth = std::max(LabelWidth, w);
	const float BaseX = 150.0f * Graphics()->ScreenAspect() - MaxWidth / 2.0f;
	const float BaseY = 50.0f;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::WarmupTimer, {BaseX, BaseY, MaxWidth, 45.0f});

	TextRender()->Text(150 * Graphics()->ScreenAspect() + -LabelWidth / 2, BaseY, FontSize, Localize("Warmup"), -1.0f);
	TextRender()->Text(150 * Graphics()->ScreenAspect() + -w / 2, BaseY + 25.0f, FontSize, aBuf, -1.0f);

	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

namespace
{
	struct SHudDummyMiniViewState
	{
		bool m_HasSignal = false;
		char m_aPlaceholderTitle[48] = {};
		char m_aPlaceholderSubtitle[256] = {};
		ColorRGBA m_TargetAccent = ColorRGBA(0.35f, 0.78f, 1.0f, 1.0f);
	};

	bool IsDummyMiniViewPredictedLocalTarget(const CGameClient &GameClient, int MiniViewClientId)
	{
		return GameClient.PredictDummy() &&
		       MiniViewClientId >= 0 &&
		       MiniViewClientId == GameClient.m_aLocalIds[!g_Config.m_ClDummy];
	}

	bool TryGetDummyMiniViewTargetPos(const CGameClient &GameClient, const IClient &Client, int MiniViewClientId, vec2 &OutPos, bool *pFromSnapshot = nullptr)
	{
		if(pFromSnapshot != nullptr)
			*pFromSnapshot = false;

		if(MiniViewClientId < 0 || MiniViewClientId >= MAX_CLIENTS)
			return false;

		const CGameClient::CClientData &MiniClient = GameClient.m_aClients[MiniViewClientId];
		if(!MiniClient.m_Active)
			return false;

		if(GameClient.m_Snap.m_aCharacters[MiniViewClientId].m_Active)
		{
			OutPos = MiniClient.m_RenderPos;
			if(MiniClient.m_RenderCur.m_Tick < 0 && MiniClient.m_RenderPrev.m_Tick < 0)
				OutPos = vec2(MiniClient.m_Snapped.m_X, MiniClient.m_Snapped.m_Y);
			if(pFromSnapshot != nullptr)
				*pFromSnapshot = true;
			return true;
		}

		if(MiniViewClientId == GameClient.m_Snap.m_LocalClientId)
		{
			OutPos = GameClient.m_LocalCharacterPos;
			return true;
		}

		if(IsDummyMiniViewPredictedLocalTarget(GameClient, MiniViewClientId))
		{
			OutPos = mix(MiniClient.m_PrevPredicted.m_Pos, MiniClient.m_Predicted.m_Pos, Client.PredIntraGameTick(g_Config.m_ClDummy));
			return true;
		}

		return false;
	}

	void RenderHudEllipsizedText(ITextRender *pTextRender, float X, float Y, float FontSize, float MaxWidth, const char *pText)
	{
		if(pTextRender == nullptr || pText == nullptr || pText[0] == '\0' || MaxWidth <= 0.0f)
			return;

		const float TextWidth = std::round(pTextRender->TextBoundingBox(FontSize, pText).m_W);
		if(TextWidth <= MaxWidth + 0.01f)
		{
			pTextRender->Text(X, Y, FontSize, pText, -1.0f);
			return;
		}

		CTextCursor Cursor;
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = MaxWidth;
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
		Cursor.SetPosition(vec2(X, Y));
		pTextRender->TextEx(&Cursor, pText);
	}

	SHudDummyMiniViewState BuildHudDummyMiniViewState(const CGameClient &GameClient, const IClient &Client, bool Preview, int DummyClientId, int MiniViewClientId)
	{
		SHudDummyMiniViewState State;
		const bool TargetIsDummy = MiniViewClientId >= 0 ? (MiniViewClientId == DummyClientId) : !g_Config.m_ClDummy;
		State.m_TargetAccent = TargetIsDummy ? ColorRGBA(0.35f, 0.78f, 1.0f, 1.0f) : ColorRGBA(1.0f, 0.74f, 0.34f, 1.0f);
		str_copy(State.m_aPlaceholderTitle, Localize("Dummy mini view"), sizeof(State.m_aPlaceholderTitle));

		if(MiniViewClientId >= 0 && MiniViewClientId < MAX_CLIENTS)
		{
			vec2 TargetPos;
			State.m_HasSignal = TryGetDummyMiniViewTargetPos(GameClient, Client, MiniViewClientId, TargetPos);
		}

		if(Preview)
		{
			str_copy(State.m_aPlaceholderSubtitle, Localize("HUD editor preview"), sizeof(State.m_aPlaceholderSubtitle));
		}
		else if(!Client.DummyConnected())
		{
			str_copy(State.m_aPlaceholderSubtitle, Localize("Connect dummy to enable"), sizeof(State.m_aPlaceholderSubtitle));
		}
		else
		{
			if(!State.m_HasSignal)
				str_copy(State.m_aPlaceholderSubtitle, Localize("Waiting for snapshot"), sizeof(State.m_aPlaceholderSubtitle));
		}

		return State;
	}

	bool IsDummyMiniViewTargetOutsideCurrentView(const CGameClient &GameClient, IGraphics *pGraphics, int MiniViewClientId)
	{
		if(!g_Config.m_QmDummyMiniViewAuto || pGraphics == nullptr)
			return true;
		if(MiniViewClientId < 0 || MiniViewClientId >= MAX_CLIENTS)
			return true;

		vec2 TargetPos;
		if(!TryGetDummyMiniViewTargetPos(GameClient, *GameClient.Client(), MiniViewClientId, TargetPos))
			return true;

		float ViewWidth = 0.0f;
		float ViewHeight = 0.0f;
		pGraphics->CalcScreenParams(pGraphics->GameScreenAspect(), GameClient.m_Camera.m_Zoom, &ViewWidth, &ViewHeight);

		const vec2 Center = GameClient.m_Camera.m_Center;
		constexpr float TileMargin = 32.0f;
		const float Left = Center.x - ViewWidth * 0.5f - TileMargin;
		const float Right = Center.x + ViewWidth * 0.5f + TileMargin;
		const float Top = Center.y - ViewHeight * 0.5f - TileMargin;
		const float Bottom = Center.y + ViewHeight * 0.5f + TileMargin;

		return TargetPos.x < Left || TargetPos.x > Right || TargetPos.y < Top || TargetPos.y > Bottom;
	}
}

bool CHud::GetDummyMiniMapRect(float &X, float &Y, float &W, float &H) const
{
	if(!g_Config.m_QmDummyMiniView)
		return false;
	if(!GameClient()->m_HudEditor.IsActive())
	{
		if(!Client()->DummyConnected())
			return false;

		const int DummyClientId = GameClient()->m_aLocalIds[1];
		const int MainClientId = GameClient()->m_aLocalIds[0];
		if(DummyClientId < 0 || DummyClientId >= MAX_CLIENTS)
			return false;
		const int MiniViewClientId = g_Config.m_ClDummy ? MainClientId : DummyClientId;
		if(MiniViewClientId < 0 || MiniViewClientId >= MAX_CLIENTS)
			return false;
		const CGameClient::CClientData &MiniClient = GameClient()->m_aClients[MiniViewClientId];
		if(!MiniClient.m_Active)
			return false;
		vec2 TargetPos;
		if(!TryGetDummyMiniViewTargetPos(*GameClient(), *Client(), MiniViewClientId, TargetPos))
			return false;
		if(!IsDummyMiniViewTargetOutsideCurrentView(*GameClient(), Graphics(), MiniViewClientId))
			return false;

		const int MapW = GameClient()->Collision()->GetWidth();
		const int MapH = GameClient()->Collision()->GetHeight();
		if(MapW <= 0 || MapH <= 0)
			return false;
	}

	const float SizeScale = g_Config.m_QmDummyMiniViewSize / 100.0f;
	const float MaxHeight = 80.0f * SizeScale;
	const float Margin = 5.0f;
	const float Aspect = m_Width / m_Height;

	H = MaxHeight;
	W = MaxHeight * Aspect;
	if(W > m_Width - Margin * 2.0f)
	{
		W = m_Width - Margin * 2.0f;
		H = W / Aspect;
	}

	X = m_Width - Margin - W;
	Y = Margin;

	Y = std::min(m_Height - H - Margin, QmHudTopEffectY(Y, H, X, X + W, m_FrozenHudRect, m_FrozenHudRect.w > 0.0f, 4.0f));
	return true;
}

void CHud::RenderDummyMiniMap()
{
	int BackendMajor = 0;
	int BackendMinor = 0;
	int BackendPatch = 0;
	const char *pBackendName = "";
	const auto Backend = Graphics()->GetDetectedContextVersion(BackendMajor, BackendMinor, BackendPatch, pBackendName) ?
				     QmDummyMiniViewLayout::ResolveBackend(pBackendName) :
				     QmDummyMiniViewLayout::EBackend::UNKNOWN;
	if(m_DummyMiniViewGraphicsVersion != Graphics()->GraphicsResourcesResetVersion())
	{
		// 图形重建已经释放旧 GPU 资源，旧 ID 不能再提交销毁命令。
		m_DummyMiniViewRenderTarget.Invalidate();
		m_DummyMiniViewRenderTargetWidth = 0;
		m_DummyMiniViewRenderTargetHeight = 0;
		m_DummyMiniViewGraphicsVersion = Graphics()->GraphicsResourcesResetVersion();
	}
	float MiniX = 0.0f;
	float MiniY = 0.0f;
	float MiniW = 0.0f;
	float MiniH = 0.0f;
	if(!GetDummyMiniMapRect(MiniX, MiniY, MiniW, MiniH))
	{
		if(m_DummyMiniViewRenderTarget.IsValid() && !g_Config.m_QmDummyMiniView)
			DestroyDummyMiniViewRenderTarget();
		return;
	}
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::DummyMiniMap, {MiniX, MiniY, MiniW, MiniH}, true, false);
	if(HudEditorScope.m_TargetRect.w > 0.0f && HudEditorScope.m_TargetRect.h > 0.0f)
	{
		MiniX = HudEditorScope.m_TargetRect.x;
		MiniY = HudEditorScope.m_TargetRect.y;
		MiniW = HudEditorScope.m_TargetRect.w;
		MiniH = HudEditorScope.m_TargetRect.h;
	}

	const int DummyClientId = GameClient()->m_aLocalIds[1];
	const int MainClientId = GameClient()->m_aLocalIds[0];
	int MiniViewClientId = g_Config.m_ClDummy ? MainClientId : DummyClientId;
	if(MiniViewClientId < 0 || MiniViewClientId >= MAX_CLIENTS)
		MiniViewClientId = -1;

	SHudDummyMiniViewState ViewState = BuildHudDummyMiniViewState(*GameClient(), *Client(), GameClient()->m_HudEditor.IsActive(), DummyClientId, MiniViewClientId);
	if(!Graphics()->IsRenderTargetSupported())
	{
		DestroyDummyMiniViewRenderTarget();
		ViewState.m_HasSignal = false;
		str_copy(ViewState.m_aPlaceholderSubtitle, Localize("Graphics backend does not support dummy mini view"));
	}

	// 边框各层尺寸统一由布局头文件解析：画面矩形与圆角必须和边框环带内缘同源，
	// 否则离屏画面回贴后会与边框错位或在圆角处露缝。
	const QmDummyMiniViewLayout::SFrameStyle FrameStyle;
	const float Radius = std::clamp(MiniH * 0.11f, 5.0f, 7.5f);
	const auto Frame = QmDummyMiniViewLayout::ResolveFrame({MiniX, MiniY, MiniW, MiniH}, Radius, FrameStyle);
	if(!Frame.m_HasContent)
	{
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}

	float SavedX0 = 0.0f;
	float SavedY0 = 0.0f;
	float SavedX1 = 0.0f;
	float SavedY1 = 0.0f;
	Graphics()->GetScreen(&SavedX0, &SavedY0, &SavedX1, &SavedY1);
	const int ScreenW = Graphics()->ScreenWidth();
	const int ScreenH = Graphics()->ScreenHeight();
	// 边框已经细到 1~2 屏幕像素，SDF 羽化宽度必须换算到当前映射下的实际像素。
	const float ScreenPixelSize = QmHudMediaIslandScreenPixelSize(SavedX0, SavedY0, SavedX1, SavedY1, ScreenW, ScreenH);
	const ColorRGBA MiniViewAccent = ViewState.m_TargetAccent.WithAlpha(0.24f);
	DrawHudDummyMiniViewFrameBase(Graphics(), Frame, HudEditorScope.m_Corners, ScreenPixelSize, MiniViewAccent);

	if(ViewState.m_HasSignal && MiniViewClientId >= 0)
	{
		Graphics()->TextureClear();

		// 使用 HUD 编辑器变换后的投影计算尺寸；离屏目标保留完整内框，屏幕交集仅判断可见性。
		const auto Viewport = QmDummyMiniViewLayout::ResolveViewport(
			{Frame.m_Content.x, Frame.m_Content.y, Frame.m_Content.w, Frame.m_Content.h},
			{SavedX0, SavedY0, SavedX1 - SavedX0, SavedY1 - SavedY0}, ScreenW, ScreenH);
		const int ViewW = Viewport.IsVisible() ? std::max(1, (int)std::round(Frame.m_Content.w * ScreenW / (SavedX1 - SavedX0))) : 0;
		const int ViewH = Viewport.IsVisible() ? std::max(1, (int)std::round(Frame.m_Content.h * ScreenH / (SavedY1 - SavedY0))) : 0;
		const auto TargetSize = ResolveQmDummyMiniViewTargetSize(ViewW, ViewH,
			m_DummyMiniViewRenderTargetWidth, m_DummyMiniViewRenderTargetHeight, ScreenW, ScreenH);
		if(TargetSize.m_W > 0 && TargetSize.m_H > 0)
		{
			const ColorRGBA MiniClearColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClOverlayEntities ? g_Config.m_ClBackgroundEntitiesColor : g_Config.m_ClBackgroundColor));
			const bool TargetSizeChanged = TargetSize.m_W != m_DummyMiniViewRenderTargetWidth || TargetSize.m_H != m_DummyMiniViewRenderTargetHeight;
			if(TargetSizeChanged || !m_DummyMiniViewRenderTarget.IsValid())
			{
				DestroyDummyMiniViewRenderTarget();
				m_DummyMiniViewRenderTarget = Graphics()->CreateRenderTarget(TargetSize.m_W, TargetSize.m_H);
				if(m_DummyMiniViewRenderTarget.IsValid())
				{
					m_DummyMiniViewRenderTargetWidth = TargetSize.m_W;
					m_DummyMiniViewRenderTargetHeight = TargetSize.m_H;
				}
			}
			const bool RenderingMiniView = m_DummyMiniViewRenderTarget.IsValid() && Graphics()->BeginRenderTarget(m_DummyMiniViewRenderTarget, MiniClearColor);
			if(!RenderingMiniView)
			{
				ViewState.m_HasSignal = false;
				str_copy(ViewState.m_aPlaceholderSubtitle, Localize("Dummy mini view rendering unavailable"));
			}

			if(RenderingMiniView)
			{
				Graphics()->MapScreen(0.0f, 0.0f, 100.0f, 100.0f);
				Graphics()->DrawRect(0.0f, 0.0f, 100.0f, 100.0f, MiniClearColor, IGraphics::CORNER_NONE, 0.0f);

				const CGameClient::CClientData &MiniClient = GameClient()->m_aClients[MiniViewClientId];
				vec2 MiniPos(0.0f, 0.0f);
				bool HasSnapshotSignal = false;
				if(!TryGetDummyMiniViewTargetPos(*GameClient(), *Client(), MiniViewClientId, MiniPos, &HasSnapshotSignal))
				{
					Graphics()->EndRenderTarget();
					Graphics()->MapScreen(SavedX0, SavedY0, SavedX1, SavedY1);
					// 目标位置失效时也要把边框补完，否则只剩底层画布色。
					DrawHudDummyMiniViewFrameBezel(Graphics(), Frame, HudEditorScope.m_Corners, ScreenPixelSize, MiniViewAccent);
					GameClient()->m_HudEditor.EndTransform(HudEditorScope);
					return;
				}

				const float ZoomScale = std::max(0.1f, g_Config.m_QmDummyMiniViewZoom / 100.0f);
				const float MiniZoom = GameClient()->m_Camera.m_Zoom * ZoomScale;

				bool RenderedBackground = false;
				if(g_Config.m_ClOverlayEntities == 100)
					RenderedBackground = GameClient()->m_Background.RenderCustom(MiniPos, MiniZoom);
				if(!RenderedBackground)
					GameClient()->m_MapLayersBackground.RenderCustom(MiniPos, MiniZoom);

				float aPoints[4];
				Graphics()->MapScreenToWorld(MiniPos.x, MiniPos.y, 100.0f, 100.0f, 100.0f, 0, 0, Graphics()->GameScreenAspect(), MiniZoom, aPoints);
				Graphics()->MapScreen(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);

				// 小窗只绘制已有状态，不新增特效或声音。
				const bool PrevMiniRender = GameClient()->IsRenderingDummyMiniMap();
				GameClient()->SetRenderingDummyMiniMap(true);

				GameClient()->m_Particles.RenderGroup(CParticles::GROUP_PROJECTILE_TRAIL);
				GameClient()->m_Particles.RenderGroup(CParticles::GROUP_TRAIL_EXTRA);
				GameClient()->m_Items.OnRender();
				GameClient()->m_Players.OnRender();
				GameClient()->m_MapLayersForeground.RenderCustom(MiniPos, MiniZoom);
				GameClient()->m_Particles.RenderGroup(CParticles::GROUP_EXPLOSIONS);
				GameClient()->m_Particles.RenderGroup(CParticles::GROUP_EXTRA);
				GameClient()->m_Particles.RenderGroup(CParticles::GROUP_GENERAL);

				if(!HasSnapshotSignal)
				{
					CTeeRenderInfo TeeInfo = MiniClient.m_RenderInfo;
					RenderTools()->RenderIdleTeeAtCenter(&TeeInfo, MiniPos);
				}

				GameClient()->SetRenderingDummyMiniMap(PrevMiniRender);

				Graphics()->EndRenderTarget();
				Graphics()->MapScreen(SavedX0, SavedY0, SavedX1, SavedY1);

				IGraphics::SRenderTargetDrawParams DrawParams;
				DrawParams.m_X = Frame.m_Content.x;
				DrawParams.m_Y = Frame.m_Content.y;
				DrawParams.m_W = Frame.m_Content.w;
				DrawParams.m_H = Frame.m_Content.h;
				DrawParams.m_Corners = HudEditorScope.m_Corners;
				DrawParams.m_Rounding = Frame.m_ContentRadius;
				DrawParams.m_CornerSmoothing = QmEffectiveCornerSmoothing();
				DrawParams.m_CornerCurve = (float)g_Config.m_QmUiCornerCurve;
				DrawParams.m_CornerSeam = QmEffectiveCapsuleSeam();
				DrawParams.m_Opaque = true;
				if(Backend == QmDummyMiniViewLayout::EBackend::VULKAN)
					DrawParams.SetTextureCoordinates(0.0f, 0.0f, 1.0f, 1.0f);
				Graphics()->DrawRenderTarget(m_DummyMiniViewRenderTarget, DrawParams);
			}
		}
	}

	// 画面回贴之后再补边框环带：SDF 内缘的 1 像素羽化盖住画面圆角遮罩的硬边，
	// 这也是「毛边」的来源；几何回退路径已在底层画好边框，这里不重复。
	DrawHudDummyMiniViewFrameBezel(Graphics(), Frame, HudEditorScope.m_Corners, ScreenPixelSize, MiniViewAccent);

	if(!ViewState.m_HasSignal)
	{
		const unsigned int PrevFlags = TextRender()->GetRenderFlags();
		const ColorRGBA PrevTextColor = TextRender()->GetTextColor();
		const ColorRGBA PrevOutlineColor = TextRender()->GetTextOutlineColor();
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
		TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.36f);

		const float PlaceholderIconSize = std::clamp(std::min(Frame.m_Content.w, Frame.m_Content.h) * 0.14f, 7.0f, 11.0f);
		const float PlaceholderTitleSize = std::clamp(MiniH * 0.078f, 5.3f, 6.6f);
		const float PlaceholderBodySize = std::clamp(MiniH * 0.062f, 4.6f, 5.4f);
		const vec2 PlaceholderCenter(Frame.m_Content.x + Frame.m_Content.w * 0.5f, Frame.m_Content.y + Frame.m_Content.h * 0.52f);

		DrawSmoothCircle(Graphics(), vec2(PlaceholderCenter.x, PlaceholderCenter.y - 7.5f), PlaceholderIconSize * 0.9f, ViewState.m_TargetAccent.WithAlpha(0.16f));
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.68f);
		const float CameraWidth = PlaceholderIconSize;
		Ui()->DrawQmIconAt(PlaceholderCenter.x - CameraWidth * 0.5f, PlaceholderCenter.y - PlaceholderIconSize - 8.0f, PlaceholderIconSize, EQmIcon::CAMERA, FontIcons::FONT_ICON_CAMERA, TextRender()->GetTextColor());

		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->TextColor(0.97f, 0.98f, 1.0f, 0.90f);
		const float TitleWidth = TextRender()->TextWidth(PlaceholderTitleSize, ViewState.m_aPlaceholderTitle);
		TextRender()->Text(PlaceholderCenter.x - TitleWidth * 0.5f, PlaceholderCenter.y - 3.0f, PlaceholderTitleSize, ViewState.m_aPlaceholderTitle, -1.0f);

		TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.64f);
		const float SubtitleMaxWidth = std::max(0.0f, Frame.m_Content.w - 16.0f);
		RenderHudEllipsizedText(TextRender(), PlaceholderCenter.x - SubtitleMaxWidth * 0.5f, PlaceholderCenter.y + 4.2f, PlaceholderBodySize, SubtitleMaxWidth, ViewState.m_aPlaceholderSubtitle);

		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		TextRender()->SetRenderFlags(PrevFlags);
		TextRender()->TextColor(PrevTextColor);
		TextRender()->TextOutlineColor(PrevOutlineColor);
	}

	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::DummyMiniMap, {MiniX, MiniY, MiniW, MiniH});
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderTextInfo()
{
	const bool ShowLoss = g_Config.m_ClShowPacketLoss && Client()->State() != IClient::STATE_DEMOPLAYBACK;
	char aLoss[16] = "";
	float X = 0.0f;
	float Y = 5.0f;
	if(ShowLoss)
	{
		const float PacketLoss = Client()->PacketLoss();
		str_format(aLoss, sizeof(aLoss), "%.1f%%", PacketLoss);
		constexpr float FontSize = ui_token::hud::font::BODY;
		const float Width = TextRender()->TextWidth(FontSize, aLoss);
		X = m_Width - 10.0f - Width;

		float MiniX, MiniY, MiniW, MiniH;
		if(GetDummyMiniMapRect(MiniX, MiniY, MiniW, MiniH))
		{
			X = MiniX + MiniW - Width;
			Y = MiniY + MiniH + 4.0f;
		}

		const auto Scope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::TextInfo, {X - 2.0f, Y - 2.0f, Width + 4.0f, FontSize + 4.0f});
		const CUiScopedTextRenderState TextState(*TextRender());
		TextRender()->TextColor(GetPredictionNetworkColor(PacketLoss, Client()->ConnectionProblems()));
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
		TextRender()->Text(X, Y, FontSize, aLoss, -1.0f);
		GameClient()->m_HudEditor.EndTransform(Scope);
	}

	if(QmMacosGraphicsDiagnosticsEnabled())
	{
		const auto PositionBucket = [](float Position) { return std::clamp(round_to_int(Position), -32768, 32767); };
		const int aFields[] = {ShowLoss, PositionBucket(X), PositionBucket(Y), str_length(aLoss)};
		uint64_t Signature = 1469598103934665603ULL;
		for(int Field : aFields)
			Signature = (Signature ^ static_cast<uint32_t>(Field)) * 1099511628211ULL;
		if(Signature != m_DiagnosticLossSignature)
		{
			char aPayload[384];
			const float Alpha = ShowLoss ? 1.0f : 0.0f;
			str_format(aPayload, sizeof(aPayload), "event=hud_text_info item=loss enabled=%d rendered=%d target_alpha=%.3f resolved_alpha=%.3f target_x=%.1f target_y=%.1f resolved_x=%.1f resolved_y=%.1f text_container=-1 text_container_valid=0 text_len=%d",
				ShowLoss, ShowLoss, Alpha, Alpha, X, Y, X, Y, str_length(aLoss));
			QmMacosGraphicsDiagnosticsLogPayload("perf/autodiag_hud", aPayload, Client());
			m_DiagnosticLossSignature = Signature;
		}
	}

	const auto &Snap = GameClient()->m_Snap;
	const auto MiniDebugTarget = g_Config.m_QmMiniDebug ?
					     QmHudMiniDebugTarget(Snap.m_SpecInfo.m_Active, Snap.m_LocalClientId, Snap.m_SpecInfo.m_SpectatorId) :
					     std::nullopt;
	if(MiniDebugTarget.has_value())
	{
		const auto Capture = GameClient()->m_HudEditor.Capture("mini_debug");
		const int PlayerId = *MiniDebugTarget;
		const bool FreeView = PlayerId == SPEC_FREEVIEW;
		float FontSize = 8.0f;
		float TextHeight = 11.0f;
		char aBuf[64];
		float OffsetY = 3.0f;

		if(!FreeView && g_Config.m_ClShowhudDDRace && Snap.m_aCharacters[PlayerId].m_HasExtendedData)
			OffsetY += 50.0f;
		else if(!FreeView && g_Config.m_ClShowhudHealthAmmo)
			OffsetY += 27.0f;

		const vec2 Pos = FreeView ? GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy] : GameClient()->m_aClients[PlayerId].m_RenderPos;

		str_format(aBuf, sizeof(aBuf), "X: %.2f", Pos.x / 32.0f);
		TextRender()->Text(4, OffsetY, FontSize, aBuf, -1.0f);

		OffsetY += TextHeight;
		str_format(aBuf, sizeof(aBuf), "Y: %.2f", Pos.y / 32.0f);
		TextRender()->Text(4, OffsetY, FontSize, aBuf, -1.0f);
		if(!FreeView)
		{
			OffsetY += TextHeight;
			str_format(aBuf, sizeof(aBuf), "Angle: %d", GameClient()->m_aClients[PlayerId].m_RenderCur.m_Angle);
			TextRender()->Text(4.0f, OffsetY, FontSize, aBuf, -1.0f);

			OffsetY += TextHeight;
			str_format(aBuf, sizeof(aBuf), "VelY: %.2f", Snap.m_aCharacters[PlayerId].m_Cur.m_VelY / 256.0f * 50.0f / 32.0f);
			TextRender()->Text(4.0f, OffsetY, FontSize, aBuf, -1.0f);

			OffsetY += TextHeight;

			str_format(aBuf, sizeof(aBuf), "VelX: %.2f", Snap.m_aCharacters[PlayerId].m_Cur.m_VelX / 256.0f * 50.0f / 32.0f);
			TextRender()->Text(4.0f, OffsetY, FontSize, aBuf, -1.0f);
		}
	}
	// 手机上不画这个准星：它本来是给鼠标用户标示屏幕中心，触屏观战只会被当成多余的“光标”。
	if(g_Config.m_QmRenderCursorSpec && !QmUiMobilePlatform() && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW)
	{
		int CurWeapon = 1;
		if(qm_glint::Style(g_Config, qm_glint::CROSSHAIR).Active())
		{
			vec2 Size;
			Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[CurWeapon].m_pSpriteCursor, Size.x, Size.y);
			GameClient()->m_Glint.Pointer(*Graphics(), qm_glint::CROSSHAIR, CurWeapon, GameClient()->m_GameSkin.m_aSpriteWeaponCursors[CurWeapon],
				{vec2(m_Width, m_Height) * 0.5f, Size * (64.0f * 0.36f), 0, g_Config.m_QmRenderCursorSpecAlpha / 100.0f}, Client()->GlobalTime());
		}
		Graphics()->SetColor(1.f, 1.f, 1.f, g_Config.m_QmRenderCursorSpecAlpha / 100.0f);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponCursors[CurWeapon]);
		Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_aCursorOffset[CurWeapon], m_Width / 2.0f, m_Height / 2.0f, 0.36f, 0.36f);
	}
}

void CHud::RenderFrozenHud()
{
	if((!g_Config.m_QmShowFrozenText && !g_Config.m_QmShowFrozenHud) || !GameClient()->m_GameInfo.m_EntitiesDDRace)
		return;

	const bool IslandVisible = HasVisibleMediaIsland();
	const auto FrozenInfo = !g_Config.m_QmHudIslandEnabled ? BuildHudFrozenTeamInfo(*GameClient()) : m_MediaIslandFrameCache.m_FrozenTeam;
	char aBuf[64];
	if(!IslandVisible && BuildHudFrozenSummaryText(FrozenInfo, aBuf, sizeof(aBuf)))
		TextRender()->Text(m_Width / 2.0f - TextRender()->TextWidth(10.0f, aBuf) / 2.0f, 12.0f, 10.0f, aBuf);

	if(!g_Config.m_QmShowFrozenHud || FrozenInfo.m_NumInTeam <= 0 || GameClient()->m_Scoreboard.IsActive() || (FrozenInfo.m_LocalTeamId == 0 && g_Config.m_QmFrozenHudTeamOnly))
		return;

	CHudEditor &Editor = GameClient()->m_HudEditor;
	const auto &State = Editor.LayoutState(EHudEditorElement::FrozenTees);
	const float Scale = State.Scale();
	// 只有默认位置跟随灵动岛，拖走后岛的伸缩不应改变列表的行数。
	const float IslandRight = State.m_HasCustom ? 0.0f : GetTopIslandAvoidanceRight();
	auto Layout = QmHudFrozenTeeLayout(m_Width, m_Height, FrozenInfo.m_NumInTeam, g_Config.m_QmFrozenHudTeeSize, g_Config.m_QmFrozenMaxRows,
		g_Config.m_ClShowPerf || g_Config.m_ClShowPacketLoss, IslandRight, Scale);
	if(Layout.Capacity() == 0)
		return;
	if(State.m_HasCustom && Layout.m_Rows > 1 && (g_Config.m_ClShowKillMessages || g_Config.m_ClShowFinishMessages) && !GetQmFocusModeDecisions().m_HideInfoMessages)
		Layout.LimitHeight(QmInfoMessages::MaxFrozenHudHeight(State.AnchorY(m_Height), GameClient()->m_InfoMessages.StartY()) / Scale);

	CTeeRenderInfo FreezeInfo;
	if(!g_Config.m_QmShowFrozenHudSkins)
	{
		const CSkin *pSkin = GameClient()->m_Skins.Find("x_ninja");
		FreezeInfo.m_OriginalRenderSkin = pSkin->m_OriginalSkin;
		FreezeInfo.m_ColorableRenderSkin = pSkin->m_ColorableSkin;
		FreezeInfo.m_BloodColor = pSkin->m_BloodColor;
		FreezeInfo.m_SkinMetrics = pSkin->m_Metrics;
		FreezeInfo.m_ColorBody = ColorRGBA(1.0f, 1.0f, 1.0f);
		FreezeInfo.m_ColorFeet = ColorRGBA(1.0f, 1.0f, 1.0f);
		FreezeInfo.m_CustomColoredSkin = false;
	}

	const auto Scope = Editor.BeginTransform(EHudEditorElement::FrozenTees, Layout.m_Rect);
	const SRestoreHudTransform RestoreTransform{Editor, Scope};
	m_FrozenHudRect = Scope.m_VisibleRect.w > 0.0f ? Scope.m_VisibleRect : Layout.m_Rect;
	{
		const CUiScopedGaussianBlur Blur(Ui());
		Layout.m_Rect.Draw(ui_token::color::SURFACE_GLASS, Scope.m_Corners, ui_token::radius::BASE);
	}

	// 空间不足时先显示未冻结的队员，再用剩余位置显示冻结的队员。
	const bool Overflow = FrozenInfo.m_NumInTeam > Layout.Capacity();
	int NumDisplayed = 0;
	for(int Pass = 0; Pass < (Overflow ? 2 : 1); ++Pass)
	{
		for(int i = 0; i < MAX_CLIENTS && NumDisplayed < Layout.Capacity(); ++i)
		{
			if(!GameClient()->m_Snap.m_apPlayerInfos[i] || GameClient()->m_Teams.Team(i) != FrozenInfo.m_LocalTeamId)
				continue;

			const auto &Player = GameClient()->m_aClients[i];
			const bool Frozen = QmHudTeeIsFrozen(Player.m_HudFrozenTeeState, Player.m_FreezeEnd, Player.m_DeepFrozen);
			if(Overflow && Frozen != (Pass == 1))
				continue;

			CTeeRenderInfo TeeInfo = Frozen && !g_Config.m_QmShowFrozenHudSkins ? FreezeInfo : Player.m_RenderInfo;
			TeeInfo.m_Size = Layout.m_TeeSize;
			float Alpha = 1.0f;
			if(g_Config.m_QmShowFrozenHudSkins && Frozen)
			{
				Alpha = 0.6f;
				TeeInfo.m_ColorBody.r *= 0.4f;
				TeeInfo.m_ColorBody.g *= 0.4f;
				TeeInfo.m_ColorBody.b *= 0.4f;
				TeeInfo.m_ColorFeet.r *= 0.4f;
				TeeInfo.m_ColorFeet.g *= 0.4f;
				TeeInfo.m_ColorFeet.b *= 0.4f;
			}
			RenderTools()->RenderTee(CAnimState::GetIdle(), &TeeInfo, Frozen ? EMOTE_PAIN : Player.m_RenderCur.m_Emote, vec2(1.0f, 0.0f), Layout.TeePosition(NumDisplayed), Alpha);
			++NumDisplayed;
		}
	}
}

void CHud::RenderSwapCountdown()
{
	SSwapCountdownList SwapList;
	if(!BuildSwapCountdownList(*GameClient(), *Client(), SwapList))
		return;

	const float FontSize = 8.0f;
	const float X = 5.0f;
	const float Y = m_Height - 12.0f;
	const float LineHeight = 9.0f;

	for(int i = 0; i < SwapList.m_Count; ++i)
	{
		TextRender()->TextColor(SwapList.m_aInfos[i].m_TextColor);
		TextRender()->Text(X, Y - LineHeight * i, FontSize, SwapList.m_aInfos[i].m_aText, -1.0f);
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CHud::UpdateSwitchCountdownTracker()
{
	if(!g_Config.m_QmSwitchCountdown)
	{
		if(!m_SwitchCountdownTracker.Empty())
			m_SwitchCountdownTracker.Reset();
		ResetSwitchCountdownRings();
		return;
	}
	if(!QmHudSwitchCountdownShowsFollowTee(g_Config.m_QmSwitchCountdownMode))
		ResetSwitchCountdownRings();

	const int TickSpeed = Client()->GameTickSpeed();
	if(TickSpeed <= 0 || Collision() == nullptr)
		return;

	const auto UpdateSwitchCountdownFromClient = [&](int ClientId, int Connection, bool UsePredictedPos) {
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || Connection < 0 || Connection >= NUM_DUMMIES)
			return;
		if(!GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
			return;

		const vec2 Pos = UsePredictedPos ?
					 GameClient()->m_aClients[ClientId].m_Predicted.m_Pos :
					 vec2(GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_X, GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Y);

		const int Team = GameClient()->m_Teams.Team(ClientId);
		if(Team < 0 || Team >= NUM_DDRACE_TEAMS)
			return;

		const int MapIndex = QmHudSwitchCountdownMapIndex(*Collision(), Pos);
		if(MapIndex < 0)
			return;

		const int SwitchType = Collision()->GetSwitchType(MapIndex);
		if(SwitchType != TILE_SWITCHTIMEDOPEN && SwitchType != TILE_SWITCHTIMEDCLOSE)
			return;

		const int SwitchNumber = Collision()->GetSwitchNumber(MapIndex);
		if(SwitchNumber <= 0 || SwitchNumber >= 256)
			return;

		const int CurTick = Client()->GameTick(Connection);
		const int Delay = Collision()->GetSwitchDelay(MapIndex);
		m_SwitchCountdownTracker.Track(Team, SwitchNumber, CurTick, Delay, TickSpeed, ClientId, Connection);
	};

	UpdateSwitchCountdownFromClient(GameClient()->m_aLocalIds[0], 0, GameClient()->Predict());
	if(Client()->DummyConnected())
		UpdateSwitchCountdownFromClient(GameClient()->m_aLocalIds[1], 1, GameClient()->PredictDummy());

	m_SwitchCountdownTracker.RemoveExpired([&](int Connection, int ClientId, int64_t EndTick) {
		const bool ConnectionActive = Connection == 0 || (Connection == 1 && Client()->DummyConnected());
		return !ConnectionActive || ClientId < 0 || ClientId != GameClient()->m_aLocalIds[Connection] || EndTick <= Client()->GameTick(Connection);
	});
}

bool CHud::HasActiveSwitchCountdown() const
{
	if(!g_Config.m_QmSwitchCountdown || !QmHudSwitchCountdownShowsMediaIsland(g_Config.m_QmSwitchCountdownMode))
		return false;
	const int TickSpeed = Client()->GameTickSpeed();
	if(TickSpeed <= 0)
		return false;

	const int Team = GameClient()->SwitchStateTeam();
	if(!m_SwitchCountdownTracker.TracksTeam(Team))
		return false;

	const int CurTick = Client()->GameTick(g_Config.m_ClDummy);
	for(int i = 1; i < 256; ++i)
	{
		if(m_SwitchCountdownTracker.m_aaEndTick[Team][i] > CurTick && m_SwitchCountdownTracker.m_aaTouchTick[Team][i] > 0)
			return true;
	}

	return false;
}

bool CHud::BuildSwitchCountdownSummary(char *pBuf, const size_t BufSize) const
{
	pBuf[0] = '\0';

	const int TickSpeed = Client()->GameTickSpeed();
	if(TickSpeed <= 0)
		return false;

	const int Team = GameClient()->SwitchStateTeam();
	if(!m_SwitchCountdownTracker.TracksTeam(Team))
		return false;

	struct SSwitchCountdownEntry
	{
		int m_Number = 0;
		int64_t m_EndTick = 0;
		int m_LastTouchTick = 0;
	};

	std::array<SSwitchCountdownEntry, 256> aEntries;
	int EntryCount = 0;
	const int CurTick = Client()->GameTick(g_Config.m_ClDummy);

	for(int i = 1; i < 256; ++i)
	{
		const int64_t EndTick = m_SwitchCountdownTracker.m_aaEndTick[Team][i];
		const int TouchTick = m_SwitchCountdownTracker.m_aaTouchTick[Team][i];
		if(EndTick <= CurTick || TouchTick <= 0)
			continue;

		if(EntryCount < (int)aEntries.size())
		{
			aEntries[EntryCount].m_Number = i;
			aEntries[EntryCount].m_EndTick = EndTick;
			aEntries[EntryCount].m_LastTouchTick = TouchTick;
			++EntryCount;
		}
	}

	if(EntryCount <= 0)
		return false;

	std::sort(aEntries.begin(), aEntries.begin() + EntryCount, [](const SSwitchCountdownEntry &A, const SSwitchCountdownEntry &B) {
		return A.m_LastTouchTick > B.m_LastTouchTick;
	});

	const int RenderCount = std::min(EntryCount, SWITCH_COUNTDOWN_MAX_LINES);
	for(int i = 0; i < RenderCount; ++i)
	{
		const uint64_t SecondsLeft = QmHudSwitchCountdownSecondsLeft(aEntries[i].m_EndTick, CurTick, TickSpeed);
		if(SecondsLeft == 0)
			continue;
		char aItemBuf[64];
		str_format(aItemBuf, sizeof(aItemBuf), "开关#%d:%" PRIu64 "秒", aEntries[i].m_Number, SecondsLeft);
		if(pBuf[0] != '\0')
			str_append(pBuf, "  ", BufSize);
		str_append(pBuf, aItemBuf, BufSize);
	}

	return pBuf[0] != '\0';
}

void CHud::RenderSwitchCountdowns()
{
	UpdateSwitchCountdownTracker();

	const int TickSpeed = Client()->GameTickSpeed();
	if(TickSpeed <= 0)
		return;

	const int CurTick = Client()->GameTick(g_Config.m_ClDummy);

	struct SSwitchCountdownEntry
	{
		int m_Number;
		int64_t m_EndTick;
		int m_LastTouchTick;
	};

	std::array<SSwitchCountdownEntry, 256> aEntries;
	int EntryCount = 0;

	const int Team = GameClient()->SwitchStateTeam();
	if(Team < 0 || Team >= NUM_DDRACE_TEAMS)
		return;

	for(int i = 1; i < 256; ++i)
	{
		const int64_t EndTick = m_SwitchCountdownTracker.m_aaEndTick[Team][i];
		if(EndTick <= CurTick)
		{
			m_SwitchCountdownTracker.m_aaEndTick[Team][i] = 0;
			m_SwitchCountdownTracker.m_aaTouchTick[Team][i] = 0;
			continue;
		}

		const int TouchTick = m_SwitchCountdownTracker.m_aaTouchTick[Team][i];
		if(TouchTick <= 0)
			continue;

		if(EntryCount < (int)aEntries.size())
		{
			aEntries[EntryCount] = {i, EndTick, TouchTick};
			EntryCount++;
		}
	}

	if(EntryCount > 0)
	{
		std::sort(aEntries.begin(), aEntries.begin() + EntryCount, [](const SSwitchCountdownEntry &A, const SSwitchCountdownEntry &B) {
			return A.m_LastTouchTick > B.m_LastTouchTick;
		});
	}

	const int RenderCount = std::min(EntryCount, SWITCH_COUNTDOWN_MAX_LINES);

	const float FontSize = 8.0f;
	const float BaseX = 5.0f;
	const float BaseY = m_Height - 12.0f;
	const float SwapGap = 6.0f;
	const float ItemGap = 8.0f;
	const float SlideOffsetY = 10.0f;
	const float SlideOffsetX = 12.0f;

	float SwitchBaseX = BaseX;
	SSwapCountdownList SwapList;
	if(BuildSwapCountdownList(*GameClient(), *Client(), SwapList))
	{
		float SwapWidth = 0.0f;
		for(int i = 0; i < SwapList.m_Count; ++i)
			SwapWidth = std::max(SwapWidth, TextRender()->TextWidth(FontSize, SwapList.m_aInfos[i].m_aText, -1, -1.0f));
		SwitchBaseX += SwapWidth + SwapGap;
	}

	CUiV2AnimationRuntime *pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
	SHudSwitchCountdownAnimState &AnimState = m_SwitchCountdownAnimState;
	std::array<bool, SWITCH_COUNTDOWN_MAX_LINES> aShouldShow = {false, false, false};
	std::array<char[64], SWITCH_COUNTDOWN_MAX_LINES> aCurrentText;
	std::array<float, SWITCH_COUNTDOWN_MAX_LINES> aCurrentWidth = {0.0f, 0.0f, 0.0f};
	std::array<int, SWITCH_COUNTDOWN_MAX_LINES> aCurrentNumber = {-1, -1, -1};
	std::array<float, SWITCH_COUNTDOWN_MAX_LINES> aCurrentTargetX = {0.0f, 0.0f, 0.0f};

	for(int i = 0; i < RenderCount; ++i)
	{
		const uint64_t SecondsLeft = QmHudSwitchCountdownSecondsLeft(aEntries[i].m_EndTick, CurTick, TickSpeed);
		if(SecondsLeft == 0)
			continue;
		str_format(aCurrentText[i], sizeof(aCurrentText[i]), "开关#%d:%" PRIu64 "秒", aEntries[i].m_Number, SecondsLeft);
		aCurrentWidth[i] = TextRender()->TextWidth(FontSize, aCurrentText[i], -1, -1.0f);
		aCurrentNumber[i] = aEntries[i].m_Number;
		aShouldShow[i] = true;
	}

	float CursorX = SwitchBaseX;
	for(int i = 0; i < SWITCH_COUNTDOWN_MAX_LINES; ++i)
	{
		if(!aShouldShow[i])
			continue;
		aCurrentTargetX[i] = CursorX;
		CursorX += aCurrentWidth[i] + ItemGap;
	}

	for(int i = 0; i < SWITCH_COUNTDOWN_MAX_LINES; ++i)
	{
		const bool ShouldShow = aShouldShow[i];
		const bool WasVisible = AnimState.m_aWasVisible[i];
		const bool IsNewEntry = ShouldShow && (!WasVisible || AnimState.m_aLastSwitchNumber[i] != aCurrentNumber[i]);

		if(ShouldShow)
		{
			str_copy(AnimState.m_aaLastText[i], aCurrentText[i], sizeof(AnimState.m_aaLastText[i]));
			AnimState.m_aLastWidth[i] = aCurrentWidth[i];
			AnimState.m_aLastSwitchNumber[i] = aCurrentNumber[i];
		}

		const float TargetX = ShouldShow ? aCurrentTargetX[i] : AnimState.m_aTargetX[i];
		const float TargetY = (!ShouldShow && WasVisible) ? (BaseY + SlideOffsetY) : BaseY;
		const float TargetAlpha = ShouldShow ? 1.0f : 0.0f;
		float X = TargetX;
		float Y = TargetY;
		float Alpha = TargetAlpha;

		if(pAnimRuntime != nullptr)
		{
			const uint64_t NodeKey = HudSwitchCountdownNodeKey(i);
			if(!AnimState.m_aPositionInitialized[i])
			{
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_X, TargetX);
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_Y, TargetY);
				AnimState.m_aTargetX[i] = TargetX;
				AnimState.m_aTargetY[i] = TargetY;
				AnimState.m_aPositionInitialized[i] = true;
			}
			if(!AnimState.m_aAlphaInitialized[i])
			{
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::ALPHA, TargetAlpha);
				AnimState.m_aTargetAlpha[i] = TargetAlpha;
				AnimState.m_aAlphaInitialized[i] = true;
			}

			if(IsNewEntry)
			{
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_X, TargetX);
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_Y, BaseY - SlideOffsetY);
				SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::ALPHA, 0.0f);
				AnimState.m_aTargetX[i] = TargetX;
				AnimState.m_aTargetY[i] = BaseY - SlideOffsetY;
				AnimState.m_aTargetAlpha[i] = 0.0f;
			}
			else
			{
				const bool ExistingEntry = ShouldShow && WasVisible;
				const bool ExistingReflow = ExistingEntry && std::abs(TargetX - AnimState.m_aTargetX[i]) > 0.5f;
				if(ExistingReflow)
				{
					// Existing items also replay declarative animation: slide in from left and fade in.
					SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_X, TargetX - SlideOffsetX);
					SetUiPresentationStateValue(*pAnimRuntime, NodeKey, EUiAnimProperty::ALPHA, 0.0f);
					AnimState.m_aTargetX[i] = TargetX - SlideOffsetX;
					AnimState.m_aTargetAlpha[i] = 0.0f;
				}
			}

			X = ResolveAnimatedLayoutValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_X, TargetX, AnimState.m_aTargetX[i]);
			Y = ResolveAnimatedLayoutValue(*pAnimRuntime, NodeKey, EUiAnimProperty::POS_Y, TargetY, AnimState.m_aTargetY[i]);
			Alpha = std::clamp(ResolveAnimatedLayoutValue(*pAnimRuntime, NodeKey, EUiAnimProperty::ALPHA, TargetAlpha, AnimState.m_aTargetAlpha[i]), 0.0f, 1.0f);
		}

		const char *pRenderText = AnimState.m_aaLastText[i];
		if(pRenderText[0] != '\0' && Alpha > 0.01f)
		{
			ColorRGBA TextColor = TextRender()->DefaultTextColor();
			ColorRGBA OutlineColor = TextRender()->DefaultTextOutlineColor();
			TextColor.a *= Alpha;
			OutlineColor.a *= Alpha;
			TextRender()->TextColor(TextColor);
			TextRender()->TextOutlineColor(OutlineColor);
			TextRender()->Text(X, Y, FontSize, pRenderText, -1.0f);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
		}

		if(!ShouldShow)
		{
			if(pAnimRuntime == nullptr)
			{
				AnimState.m_aaLastText[i][0] = '\0';
				AnimState.m_aLastWidth[i] = 0.0f;
				AnimState.m_aLastSwitchNumber[i] = -1;
			}
			else
			{
				const uint64_t NodeKey = HudSwitchCountdownNodeKey(i);
				if(Alpha <= 0.01f && !pAnimRuntime->HasActiveAnimation(NodeKey, EUiAnimProperty::ALPHA))
				{
					AnimState.m_aaLastText[i][0] = '\0';
					AnimState.m_aLastWidth[i] = 0.0f;
					AnimState.m_aLastSwitchNumber[i] = -1;
				}
			}
		}

		AnimState.m_aWasVisible[i] = ShouldShow;
	}
}

void CHud::ResetSwitchCountdownRings()
{
	for(auto &Ring : m_aSwitchCountdownRings)
		Ring.Reset();
}

void CHud::RenderFollowSwitchCountdowns()
{
	if(!g_Config.m_QmSwitchCountdown || !QmHudSwitchCountdownShowsFollowTee(g_Config.m_QmSwitchCountdownMode))
	{
		ResetSwitchCountdownRings();
		return;
	}
	const int TickSpeed = Client()->GameTickSpeed();
	if(TickSpeed <= 0)
	{
		ResetSwitchCountdownRings();
		return;
	}

	std::array<SHudSwitchCountdownEntry, NUM_DUMMIES * 255> aCandidates{};
	int CandidateCount = 0;
	for(int Connection = 0; Connection < NUM_DUMMIES; ++Connection)
	{
		if(Connection == 1 && !Client()->DummyConnected())
			continue;
		const int ClientId = GameClient()->m_aLocalIds[Connection];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
			continue;
		const int Team = GameClient()->m_Teams.Team(ClientId);
		if(!m_SwitchCountdownTracker.TracksTeam(Team))
			continue;
		const int CurTick = Client()->GameTick(Connection);
		for(int Number = 1; Number < 256; ++Number)
		{
			const int64_t EndTick = m_SwitchCountdownTracker.m_aaEndTick[Team][Number];
			const int TriggerTick = m_SwitchCountdownTracker.m_aaTouchTick[Team][Number];
			if(EndTick <= CurTick || TriggerTick <= 0 ||
				m_SwitchCountdownTracker.m_aaClientId[Team][Number] != ClientId ||
				m_SwitchCountdownTracker.m_aaConnection[Team][Number] != Connection)
				continue;
			aCandidates[CandidateCount++] = {Team, Number, ClientId, Connection, TriggerTick, EndTick, CurTick};
		}
	}

	std::array<SHudSwitchCountdownEntry, SWITCH_COUNTDOWN_MAX_LINES> aSelected{};
	const int SelectedCount = QmHudSelectLatestSwitchCountdowns(
		aCandidates.data(),
		CandidateCount,
		aSelected.data(),
		aSelected.size());
	for(auto &Ring : m_aSwitchCountdownRings)
		Ring.m_Seen = false;

	std::array<int, SWITCH_COUNTDOWN_MAX_LINES> aStateIndices{};
	aStateIndices.fill(-1);
	for(int i = 0; i < SelectedCount; ++i)
	{
		for(int StateIndex = 0; StateIndex < SWITCH_COUNTDOWN_MAX_LINES; ++StateIndex)
		{
			const auto &Ring = m_aSwitchCountdownRings[StateIndex];
			if(Ring.m_ClientId == aSelected[i].m_ClientId && Ring.m_Team == aSelected[i].m_Team && Ring.m_Number == aSelected[i].m_Number)
			{
				aStateIndices[i] = StateIndex;
				m_aSwitchCountdownRings[StateIndex].m_Seen = true;
				break;
			}
		}
	}
	for(int i = 0; i < SelectedCount; ++i)
	{
		if(aStateIndices[i] < 0)
		{
			for(int StateIndex = 0; StateIndex < SWITCH_COUNTDOWN_MAX_LINES; ++StateIndex)
			{
				if(m_aSwitchCountdownRings[StateIndex].m_Seen)
					continue;
				aStateIndices[i] = StateIndex;
				m_aSwitchCountdownRings[StateIndex].Reset();
				m_aSwitchCountdownRings[StateIndex].m_Seen = true;
				break;
			}
		}
		if(aStateIndices[i] < 0)
			continue;

		auto &Ring = m_aSwitchCountdownRings[aStateIndices[i]];
		Ring.m_Team = aSelected[i].m_Team;
		Ring.m_Number = aSelected[i].m_Number;
		Ring.m_ClientId = aSelected[i].m_ClientId;
		Ring.m_Connection = aSelected[i].m_Connection;
		Ring.m_TriggerTick = aSelected[i].m_TriggerTick;
		Ring.m_EndTick = aSelected[i].m_EndTick;
		Ring.m_LayoutSlot = 0;
		for(int Previous = 0; Previous < i; ++Previous)
		{
			if(aSelected[Previous].m_ClientId == aSelected[i].m_ClientId)
				++Ring.m_LayoutSlot;
		}
	}

	float SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1;
	Graphics()->GetScreen(&SavedScreenX0, &SavedScreenY0, &SavedScreenX1, &SavedScreenY1);
	Graphics()->MapScreenToGameInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, GameClient()->m_Camera.m_Zoom);
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const float Delta = GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt;
	// Preserve the previous ring's outer footprint while adopting the satellite proportions.
	const auto Capture = GameClient()->m_HudEditor.CaptureWorld("switch_countdown");
	const float SatelliteRadius = (9.0f + 2.5f * 0.5f) * Capture.Scale();
	const float RingRadius = SatelliteRadius * MEDIA_ISLAND_SATELLITE_RING_RADIUS_SCALE;
	const float RingThickness = std::max(1.0f, SatelliteRadius * MEDIA_ISLAND_SATELLITE_RING_THICKNESS_SCALE);
	const float ScreenPixelSize = std::max(
		(ScreenX1 - ScreenX0) / std::max(1, Graphics()->ScreenWidth()),
		(ScreenY1 - ScreenY0) / std::max(1, Graphics()->ScreenHeight()));
	const ColorRGBA RingColor = MediaIslandCountdownColor(EHudMediaIslandCountdownType::SWITCH);
	ColorRGBA BackgroundColor = ResolveConfiguredHudIslandBackground();
	for(auto &Ring : m_aSwitchCountdownRings)
	{
		if(Ring.m_Seen && (Ring.m_ClientId < 0 || Ring.m_ClientId >= MAX_CLIENTS || !GameClient()->m_Snap.m_aCharacters[Ring.m_ClientId].m_Active))
			Ring.m_Seen = false;
		if(Ring.m_Seen)
		{
			const vec2 TeePosition = GameClient()->m_aClients[Ring.m_ClientId].m_RenderPos;
			const bool PetVisible = g_Config.m_QmPetShow > 0 && GameClient()->m_Pet.IsVisibleForClient(Ring.m_ClientId);
			const vec2 PetPosition = PetVisible ? GameClient()->m_Pet.Position() : vec2();
			const int Side = QmHudSwitchCountdownFollowSide(TeePosition.x, PetVisible, PetPosition.x);
			const float Now = Client()->GameTick(Ring.m_Connection) / static_cast<float>(TickSpeed);
			const vec2 Target = QmHudSwitchCountdownFollowTarget(TeePosition, Side, Ring.m_LayoutSlot, Now);
			if(!Ring.m_Initialized)
			{
				Ring.m_Position = Target;
				Ring.m_Velocity = vec2();
				Ring.m_Initialized = true;
			}
			QmTClientPetAdvanceSpring(Ring.m_Position, Ring.m_Velocity, Target, Delta);
			Ring.m_Alpha = std::min(1.0f, Ring.m_Alpha + Delta);
		}
		else
		{
			Ring.m_Alpha = std::max(0.0f, Ring.m_Alpha - Delta);
		}

		if(Ring.m_Alpha <= 0.0f)
		{
			if(!Ring.m_Seen)
				Ring.Reset();
			continue;
		}
		if(!in_range(Ring.m_Position.x, ScreenX0 - SatelliteRadius, ScreenX1 + SatelliteRadius) ||
			!in_range(Ring.m_Position.y, ScreenY0 - SatelliteRadius, ScreenY1 + SatelliteRadius))
			continue;

		const int CurTick = Client()->GameTick(std::clamp(Ring.m_Connection, 0, NUM_DUMMIES - 1));
		const int64_t DurationTicks = Ring.m_EndTick - Ring.m_TriggerTick;
		const float Progress = DurationTicks > 0 ? std::clamp((Ring.m_EndTick - CurTick) / static_cast<float>(DurationTicks), 0.0f, 1.0f) : 0.0f;
		DrawMediaIslandCountdownSatellite(
			Graphics(),
			Ring.m_Position,
			SatelliteRadius,
			RingRadius,
			RingThickness,
			Progress,
			Ring.m_Alpha,
			ScreenPixelSize,
			BackgroundColor,
			RingColor);
	}
	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}

void CHud::ResetHookCountdownRing()
{
	m_HookCountdownRing.Reset();
}

void CHud::UpdateHookCountdownTracker()
{
	if(!g_Config.m_QmHookCountdown || Client()->GameTickSpeed() <= 0)
	{
		ResetHookCountdownRing();
		return;
	}

	// 仍只显示当前控制角色的玩家钩，切分身时不带走上一枚环。
	const int Connection = std::clamp(g_Config.m_ClDummy, 0, NUM_DUMMIES - 1);
	const int ClientId = GameClient()->m_aLocalIds[Connection];
	if(!in_range(ClientId, MAX_CLIENTS - 1) || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
	{
		ResetHookCountdownRing();
		return;
	}

	const auto &Local = GameClient()->m_aClients[ClientId];
	const CNetObj_Character &Character = Local.m_RenderCur;
	const CNetObj_Character &Previous = Local.m_RenderPrev;
	SQmHookCountdownInput Input;
	Input.m_ClientId = ClientId;
	Input.m_Connection = Connection;
	Input.m_HookAttached = Character.m_HookState == HOOK_GRABBED;
	const int HookedPlayer = Character.m_HookedPlayer;
	if(Input.m_HookAttached && in_range(HookedPlayer, MAX_CLIENTS - 1) && GameClient()->m_Snap.m_aCharacters[HookedPlayer].m_Active)
	{
		Input.m_HookedPlayer = HookedPlayer;
		Input.m_SourcePosition = Local.m_RenderPos;
		Input.m_TargetPosition = GameClient()->m_aClients[HookedPlayer].m_RenderPos;
		// 与 CPlayers::RenderHook 共用位置来源，平滑幽灵模式下也贴住可见钩链。
		if(GameClient()->PlayerGhostSettings().m_Swap && Client()->State() != IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_LocalClientId == ClientId)
			Input.m_TargetPosition = GameClient()->GetSmoothPos(HookedPlayer);
		const float Intra = Local.m_IsPredicted ? Client()->PredIntraGameTick(Connection) : Client()->IntraGameTick(Connection);
		const bool SameGrab = Previous.m_HookState == HOOK_GRABBED && Previous.m_HookedPlayer == HookedPlayer;
		Input.m_HookTick = QmHookCountdownInterpolatedTick(Previous.m_HookTick, Character.m_HookTick, Intra, SameGrab);
		Input.m_HookDurationSeconds = GameClient()->m_aTuning[Connection].m_HookDuration;
		Input.m_EndlessHook = Local.m_IsPredictedLocal ? Local.m_Predicted.m_EndlessHook : Local.m_EndlessHook;
	}
	m_HookCountdownRing.Update(Input, GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt);
}

void CHud::RenderFollowHookCountdown()
{
	const SQmHookCountdownVisual &Visual = m_HookCountdownRing.Visual();
	if(Visual.m_Alpha <= 0.0f)
		return;

	const auto Capture = GameClient()->m_HudEditor.CaptureWorld("hook_countdown");
	float SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1;
	Graphics()->GetScreen(&SavedScreenX0, &SavedScreenY0, &SavedScreenX1, &SavedScreenY1);
	Graphics()->MapScreenToGameInterface(GameClient()->m_Camera.m_Center.x, GameClient()->m_Camera.m_Center.y, GameClient()->m_Camera.m_Zoom);
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const float ScreenPixelSize = QmHudMediaIslandScreenPixelSize(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	// 裁剪半径必须跟着可调尺寸一起放大，并且带上彩虹光晕的外圈，
	// 否则调大后光晕边缘会被提前裁成一条硬边。
	const float Radius = qm_hook_countdown_ui::RenderClipRadius(Visual) * Capture.Scale() + ScreenPixelSize * 2.5f;
	if(in_range(Visual.m_Position.x, ScreenX0 - Radius, ScreenX1 + Radius) &&
		in_range(Visual.m_Position.y, ScreenY0 - Radius, ScreenY1 + Radius))
	{
		if(Capture.Scale() != 1.0f)
		{
			const vec2 Min = Visual.m_Position + (vec2(ScreenX0, ScreenY0) - Visual.m_Position) / Capture.Scale();
			const vec2 Max = Visual.m_Position + (vec2(ScreenX1, ScreenY1) - Visual.m_Position) / Capture.Scale();
			Graphics()->MapScreen(Min.x, Min.y, Max.x, Max.y);
		}
		qm_hook_countdown_ui::Render(Graphics(), Visual, ScreenPixelSize / Capture.Scale());
	}
	Graphics()->MapScreen(SavedScreenX0, SavedScreenY0, SavedScreenX1, SavedScreenY1);
}

void CHud::RenderConnectionWarning()
{
	if(Client()->ConnectionProblems())
	{
		const auto Capture = GameClient()->m_HudEditor.Capture("connection_warning");
		const char *pText = Localize("Connection Problems…");
		float w = TextRender()->TextWidth(24, pText, -1, -1.0f);
		TextRender()->Text(150 * Graphics()->ScreenAspect() - w / 2, 50, 24, pText, -1.0f);
	}
}

void CHud::RenderTeambalanceWarning()
{
	// render prompt about team-balance
	bool Flash = time() / (time_freq() / 2) % 2 == 0;
	if(GameClient()->IsTeamPlay())
	{
		int TeamDiff = GameClient()->m_Snap.m_aTeamSize[TEAM_RED] - GameClient()->m_Snap.m_aTeamSize[TEAM_BLUE];
		if(g_Config.m_ClWarningTeambalance && (TeamDiff >= 2 || TeamDiff <= -2))
		{
			const auto Capture = GameClient()->m_HudEditor.Capture("teambalance_warning");
			const char *pText = Localize("Please balance teams!");
			if(Flash)
				TextRender()->TextColor(1, 1, 0.5f, 1);
			else
				TextRender()->TextColor(0.7f, 0.7f, 0.2f, 1.0f);
			TextRender()->Text(5, 50, 6, pText, -1.0f);
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}
}

void CHud::RenderCursor()
{
	if(GameClient()->m_HudEditor.IsActive())
		return;

	const float Scale = (float)g_Config.m_QmCursorScale / 100.0f;
	if(Scale <= 0.0f)
		return;

	int CurWeapon = 0;
	vec2 TargetPos;
	float Alpha = 1.0f;

	const vec2 Center = GameClient()->m_Camera.m_Center;
	float aPoints[4];
	Graphics()->MapScreenToWorld(Center.x, Center.y, 100.0f, 100.0f, 100.0f, 0, 0, Graphics()->GameScreenAspect(), 1.0f, aPoints);
	Graphics()->MapScreen(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);

	if(Client()->State() != IClient::STATE_DEMOPLAYBACK && GameClient()->m_Snap.m_pLocalCharacter)
	{
		// Render local cursor
		CurWeapon = std::max(0, GameClient()->m_aClients[GameClient()->m_Snap.m_LocalClientId].m_Predicted.m_ActiveWeapon);
		TargetPos = GameClient()->m_Controls.m_aTargetPos[g_Config.m_ClDummy];
	}
	else
	{
		// Render spec cursor
		if(!g_Config.m_ClSpecCursor || !GameClient()->m_CursorInfo.IsAvailable())
			return;

		bool RenderSpecCursor = (GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW) || Client()->State() == IClient::STATE_DEMOPLAYBACK;

		if(!RenderSpecCursor)
			return;

		// Calculate factor to keep cursor on screen
		const vec2 HalfSize = vec2(Center.x - aPoints[0], Center.y - aPoints[1]);
		const vec2 ScreenPos = (GameClient()->m_CursorInfo.WorldTarget() - Center) / GameClient()->m_Camera.m_Zoom;
		const float ClampFactor = std::max({1.0f,
			absolute(ScreenPos.x / HalfSize.x),
			absolute(ScreenPos.y / HalfSize.y)});

		CurWeapon = std::max(0, GameClient()->m_CursorInfo.Weapon() % NUM_WEAPONS);
		TargetPos = ScreenPos / ClampFactor + Center;
		if(ClampFactor != 1.0f)
			Alpha /= 2.0f;
	}

	// 光标自转：绕武器光标精灵自身中心转，单位是度/秒；速度为 0 时保持原绘制路径。
	const bool Rotating = g_Config.m_QmCursorRotation != 0;
	const float Rotation = Rotating ? QmCursorRotationRadians(g_Config.m_QmCursorRotation, Client()->GlobalTime()) : 0;
	if(qm_glint::Style(g_Config, qm_glint::CROSSHAIR).Active())
	{
		vec2 Size;
		Graphics()->GetSpriteScale(g_pData->m_Weapons.m_aId[CurWeapon].m_pSpriteCursor, Size.x, Size.y);
		GameClient()->m_Glint.Pointer(*Graphics(), qm_glint::CROSSHAIR, CurWeapon, GameClient()->m_GameSkin.m_aSpriteWeaponCursors[CurWeapon],
			{TargetPos, Size * (64.0f * Scale), Rotation, Alpha}, Client()->GlobalTime());
	}
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponCursors[CurWeapon]);
	if(Rotating)
		Graphics()->QuadsSetRotation(Rotation);
	Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_aCursorOffset[CurWeapon], TargetPos.x, TargetPos.y, Scale, Scale);
	if(QmPerfEnabled() && Client()->State() == IClient::STATE_ONLINE && GameClient()->m_Snap.m_pLocalCharacter)
		QmPerfMouse().Cursor(g_Config.m_ClDummy, time_get_nanoseconds().count());
	if(g_Config.m_QmInputLatencyProbe && Client()->State() == IClient::STATE_ONLINE && GameClient()->m_Snap.m_pLocalCharacter)
		qm_smoothness::Cursor(g_Config.m_ClDummy);
	if(Rotating)
		Graphics()->QuadsSetRotation(0.0f);
}

void CHud::PrepareAmmoHealthAndArmorQuads()
{
	float x = 5;
	float y = 5;
	IGraphics::CQuadItem Array[10];

	// ammo of the different weapons
	for(int i = 0; i < NUM_WEAPONS; ++i)
	{
		// 0.6
		for(int n = 0; n < 10; n++)
			Array[n] = IGraphics::CQuadItem(x + n * 12, y, 10, 10);

		m_aAmmoOffset[i] = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

		// 0.7
		if(i == WEAPON_GRENADE)
		{
			// special case for 0.7 grenade
			for(int n = 0; n < 10; n++)
				Array[n] = IGraphics::CQuadItem(1 + x + n * 12, y, 10, 10);
		}
		else
		{
			for(int n = 0; n < 10; n++)
				Array[n] = IGraphics::CQuadItem(x + n * 12, y, 12, 12);
		}

		Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);
	}

	// health
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 10, 10);
	m_HealthOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// 0.7
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 12, 12);
	Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// empty health
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 10, 10);
	m_EmptyHealthOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// 0.7
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 12, 12);
	Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// armor meter
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y + 12, 10, 10);
	m_ArmorOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// 0.7
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y + 12, 12, 12);
	Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// empty armor meter
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y + 12, 10, 10);
	m_EmptyArmorOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// 0.7
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y + 12, 12, 12);
	Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);
}

void CHud::RenderAmmoHealthAndArmor(const CNetObj_Character *pCharacter)
{
	if(!pCharacter)
		return;

	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	bool IsSixupGameSkin = GameClient()->m_GameSkin.IsSixup();
	int QuadOffsetSixup = (IsSixupGameSkin ? 10 : 0);

	if(GameClient()->m_GameInfo.m_HudAmmo)
	{
		// ammo display
		float AmmoOffsetY = GameClient()->m_GameInfo.m_HudHealthArmor ? 24 : 0;
		int CurWeapon = pCharacter->m_Weapon % NUM_WEAPONS;
		// 0.7 only
		if(CurWeapon == WEAPON_NINJA)
		{
			if(!GameClient()->m_GameInfo.m_HudDDRace && Client()->IsSixup())
			{
				const int DurationTicks = g_pData->m_Weapons.m_Ninja.m_Duration * Client()->GameTickSpeed() / 1000;
				const float NinjaProgress = QmHudNinjaProgress(pCharacter->m_AmmoCount, Client()->GameTick(g_Config.m_ClDummy), DurationTicks);
				RenderNinjaBarPos(5 + 10 * 12, 5, 6.f, 24.f, NinjaProgress);
			}
		}
		else if(CurWeapon >= 0 && GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon].IsValid())
		{
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpriteWeaponProjectiles[CurWeapon]);
			if(AmmoOffsetY > 0)
			{
				Graphics()->RenderQuadContainerEx(m_HudQuadContainerIndex, m_aAmmoOffset[CurWeapon] + QuadOffsetSixup, std::clamp(pCharacter->m_AmmoCount, 0, 10), 0, AmmoOffsetY);
			}
			else
			{
				Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_aAmmoOffset[CurWeapon] + QuadOffsetSixup, std::clamp(pCharacter->m_AmmoCount, 0, 10));
			}
		}
	}

	if(GameClient()->m_GameInfo.m_HudHealthArmor)
	{
		// health display
		const int DisplayHealth = std::min(pCharacter->m_Health, 10);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteHealthFull);
		Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_HealthOffset + QuadOffsetSixup, DisplayHealth);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteHealthEmpty);
		Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_EmptyHealthOffset + QuadOffsetSixup + DisplayHealth, 10 - DisplayHealth);

		// armor display
		const int DisplayArmor = std::min(pCharacter->m_Armor, 10);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteArmorFull);
		Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_ArmorOffset + QuadOffsetSixup, DisplayArmor);
		Graphics()->TextureSet(GameClient()->m_GameSkin.m_SpriteArmorEmpty);
		Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_ArmorOffset + QuadOffsetSixup + DisplayArmor, 10 - DisplayArmor);
	}
}

void CHud::PreparePlayerStateQuads()
{
	float x = 5;
	float y = 5 + 24;
	IGraphics::CQuadItem Array[10];

	// Quads for displaying the available and used jumps
	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 12, 12);
	m_AirjumpOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	for(int i = 0; i < 10; ++i)
		Array[i] = IGraphics::CQuadItem(x + i * 12, y, 12, 12);
	m_AirjumpEmptyOffset = Graphics()->QuadContainerAddQuads(m_HudQuadContainerIndex, Array, 10);

	// Quads for displaying weapons
	for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
	{
		const CDataWeaponspec &WeaponSpec = g_pData->m_Weapons.m_aId[Weapon];
		float ScaleX, ScaleY;
		Graphics()->GetSpriteScale(WeaponSpec.m_pSpriteBody, ScaleX, ScaleY);
		constexpr float HudWeaponScale = 0.25f;
		float Width = WeaponSpec.m_VisualSize * ScaleX * HudWeaponScale;
		float Height = WeaponSpec.m_VisualSize * ScaleY * HudWeaponScale;
		m_aWeaponOffset[Weapon] = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, Width, Height);
		m_aWeaponHudSize[Weapon] = vec2(Width, Height);
	}

	// Quads for displaying capabilities
	m_EndlessJumpOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_EndlessHookOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_JetpackOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_TeleportGrenadeOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_TeleportGunOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_TeleportLaserOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);

	// Quads for displaying prohibited capabilities
	m_SoloOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_CollisionDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_HookHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_HammerHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_GunHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_ShotgunHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_GrenadeHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_LaserHitDisabledOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);

	// Quads for displaying freeze status
	m_DeepFrozenOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_LiveFrozenOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);

	// Quads for displaying dummy actions
	m_DummyHammerOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_DummyCopyOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);

	// Quads for displaying team modes
	m_PracticeModeOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_LockModeOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
	m_Team0ModeOffset = Graphics()->QuadContainerAddSprite(m_HudQuadContainerIndex, 0.f, 0.f, 12.f, 12.f);
}

QmHudMapProgress::ESurface CHud::MapProgressSurface() const
{
	const bool Enabled = GameClient()->m_HudEditor.IsActive() ||
			     (GameClient()->m_QmGores.IsGoresMapProgressEnabled() && !GetQmFocusModeDecisions().m_HideMapProgress);
	return QmHudMapProgress::ResolveSurface(Enabled, g_Config.m_QmPlayerStatsMapProgressStyle,
		g_Config.m_QmPlayerStatsHud != 0, g_Config.m_QmHudIslandEnabled);
}

void CHud::EnsureMediaIslandFrameCache() const
{
	const uint64_t CurrentFrame = Client()->PerfFrame();
	SHudMediaIslandFrameCache &Cache = m_MediaIslandFrameCache;
	if(Cache.m_Valid && Cache.m_Frame == CurrentFrame)
		return;

	Cache.Reset();
	Cache.m_Frame = CurrentFrame;
	Cache.m_Valid = true;
	const bool MusicLyricsEnabled = GameClient()->m_MusicAppWatcher.ActiveSource() != EQmMusicSource::NONE;
	const bool MediaHudEnabled = g_Config.m_QmSmtcShowHud && SystemMediaControls::AnyMediaSourceEnabled(g_Config.m_QmSmtcEnable != 0, MusicLyricsEnabled);
	const bool DetachedLyrics = g_Config.m_QmLyricsEnable && g_Config.m_QmLyricsSeparateIsland && g_Config.m_QmLyricsInMediaIsland;
	const bool HasSession = (MediaHudEnabled || DetachedLyrics) && GameClient()->m_SystemMediaControls.GetStateSnapshot(Cache.m_MediaState);
	Cache.m_HasMediaState = MediaHudEnabled && HasSession;

	const auto &Lyrics = GameClient()->m_LyricsPresentation.Frame();
	Cache.m_LyricsActive = Lyrics.m_Active;
	Cache.m_ShowLyrics = Lyrics.m_RowCount > 0;
	Cache.m_LyricsRowCount = Lyrics.m_RowCount;
	str_copy(Cache.m_aLyrics, Lyrics.m_aaRows[0], sizeof(Cache.m_aLyrics));
	str_copy(Cache.m_aLyricsTranslation, Lyrics.m_aaRows[1], sizeof(Cache.m_aLyricsTranslation));
	if(!g_Config.m_QmHudIslandEnabled)
		return;
	if(g_Config.m_QmShowFrozenText || g_Config.m_QmShowFrozenHud)
		Cache.m_FrozenTeam = BuildHudFrozenTeamInfo(*GameClient());
	Cache.m_SpectatorCount = GetMediaIslandSpectatorCount(*GameClient(), *Client());
	if(GameClient()->m_FinishSummary.Visible() || m_MediaIslandAnimState.m_FinishSummaryProgress > 0.001f || m_MediaIslandAnimState.m_FinishSummaryMorph.Active())
	{
		Cache.m_HasVisible = true;
		return;
	}
	if(MapProgressSurface() == QmHudMapProgress::ESurface::ISLAND)
	{
		Cache.m_HasVisible = true;
		return;
	}

	if(m_MediaIslandAnimState.HasVisibleSatellite())
	{
		Cache.m_HasVisible = true;
		return;
	}
	if(m_MediaIslandMuteState.m_Confirmed && time_get() < m_MediaIslandMuteState.m_EndTick)
	{
		Cache.m_HasVisible = true;
		return;
	}
	if(Cache.m_SpectatorCount > 0)
	{
		Cache.m_HasVisible = true;
		return;
	}

	const int Dummy = g_Config.m_ClDummy;
	const auto &vSwaps = GameClient()->m_QmSwapCountdown.GetSwapCountdowns(Dummy);
	if(std::any_of(vSwaps.begin(), vSwaps.end(), [&](const SSwapCountdownState &Swap) {
		   return QmHudMediaIslandVisibleSwap(Swap, Dummy, Client()->GameTick(Dummy), Client()->GameTickSpeed()).has_value();
	   }))
	{
		Cache.m_HasVisible = true;
		return;
	}

	if(HasActiveSwitchCountdown())
	{
		Cache.m_HasVisible = true;
		return;
	}

	if(ShouldRenderHudLocalTime(*GameClient()))
	{
		Cache.m_HasVisible = true;
		return;
	}
	char aFrozenSummaryBuf[64];
	if(BuildHudFrozenSummaryText(Cache.m_FrozenTeam, aFrozenSummaryBuf, sizeof(aFrozenSummaryBuf)))
	{
		Cache.m_HasVisible = true;
		return;
	}

	char aTeamBuf[32];
	if(BuildHudTeamText(*GameClient(), aTeamBuf, sizeof(aTeamBuf)))
	{
		Cache.m_HasVisible = true;
		return;
	}

	if(g_Config.m_ClShowhudTimer)
	{
		const SHudGameTimerInfo TimerInfo = BuildHudGameTimerInfo(*GameClient(), *Client(), TextRender(), m_Width);
		if(TimerInfo.m_Visible)
		{
			Cache.m_HasVisible = true;
			return;
		}
	}

	Cache.m_HasVisible = (!g_Config.m_QmLyricsSeparateIsland && (Cache.m_ShowLyrics || Cache.m_LyricsActive)) || Cache.m_HasMediaState;
}

bool CHud::HasVisibleMediaIsland() const
{
	const bool Enabled = g_Config.m_QmHudIslandEnabled;
	if(Enabled)
		EnsureMediaIslandFrameCache();
	const auto &Voting = GameClient()->m_Voting;
	const bool VoteVisible = (Voting.IsVoting() || m_MediaIslandAnimState.m_VoteActive) && Voting.GetVoteHudSurface() == EVoteHudSurface::ISLAND;
	return QmHudMediaIslandVisible(Enabled, m_MediaIslandFrameCache.m_HasVisible, m_MediaIslandAnimState.m_SwapSlice.m_Active, VoteVisible);
}

bool CHud::HasIncomingSwapSlice() const
{
	const int TickSpeed = Client()->GameTickSpeed();
	for(int Dummy = 0; Dummy < NUM_DUMMIES && TickSpeed > 0; ++Dummy)
	{
		if(!QmHudMediaIslandSwapVisibleForConnection(Dummy, g_Config.m_ClDummy))
			continue;
		const int CurTick = Client()->GameTick(Dummy);
		const double ExactTick = static_cast<double>(CurTick) + std::clamp(static_cast<double>(Client()->IntraGameTick(Dummy)), 0.0, 1.0);
		for(const auto &Swap : GameClient()->m_QmSwapCountdown.GetSwapCountdowns(Dummy))
		{
			const auto Lifecycle = QmHudMediaIslandSwapLifecycle(Swap.m_StartTick, CurTick, TickSpeed);
			if(!Swap.m_Outgoing && Lifecycle.m_Visible && !Lifecycle.m_Completed && static_cast<double>(Lifecycle.m_EndTick) - ExactTick <= 10.0 * static_cast<double>(TickSpeed))
				return true;
		}
	}
	return false;
}

namespace
{
	struct SSpectatorInk
	{
		float m_EyeWidth;
		float m_CountWidth;
	};

	SSpectatorInk MeasureSpectatorInk(ITextRender &TextRender, float IconSize, float FontSize, const char *pCount)
	{
		const float CountWidth = TextRender.TextBoundingBox(FontSize, pCount).m_W;
		const CUiScopedTextRenderState TextState(TextRender);
		TextRender.SetFontPreset(EFontPreset::ICON_FONT);
		return {TextRender.TextBoundingBox(IconSize, FontIcons::FONT_ICON_EYE).m_W, CountWidth};
	}

	float SpectatorInkCenterY(ITextRender &TextRender, float FontSize, const char *pText)
	{
		float Top, Bottom;
		STextSizeProperties Properties{};
		Properties.m_pVisualTop = &Top;
		Properties.m_pVisualBottom = &Bottom;
		TextRender.TextWidth(FontSize, pText, -1, -1.0f, 0, Properties);
		return (Top + Bottom) * 0.5f;
	}
}

float CHud::GetTopIslandAvoidanceRight() const
{
	if(!g_Config.m_QmHudIslandEnabled)
		return QmHudMediaIslandAvoidanceRight(false, 0.0f);
	EnsureMediaIslandFrameCache();
	if(m_MediaIslandFrameCache.m_AvoidanceValid)
		return m_MediaIslandFrameCache.m_AvoidanceRight;
	if(GameClient()->m_FinishSummary.Visible() || m_MediaIslandAnimState.m_FinishSummaryProgress > 0.001f || m_MediaIslandAnimState.m_FinishSummaryMorph.Active())
	{
		if(m_MediaIslandLastVisibleRectValid)
			return m_MediaIslandLastVisibleRect.x + m_MediaIslandLastVisibleRect.w;
		const CUIRect Expanded = qm_finish_summary::ExpandedRect(m_Width, m_Height, 0.0f);
		return Expanded.x + Expanded.w;
	}

	const bool ShowLocalTime = ShouldRenderHudLocalTime(*GameClient());
	const SHudGameTimerInfo TimerInfo = g_Config.m_ClShowhudTimer ? BuildHudGameTimerInfo(*GameClient(), *Client(), TextRender(), m_Width) : SHudGameTimerInfo{};
	const SHudTopTimerCapsuleInfo TimerCapsule = BuildHudTopTimerCapsuleInfo(TimerInfo);
	const auto &FrozenInfo = m_MediaIslandFrameCache.m_FrozenTeam;
	char aFrozenSummaryBuf[64];
	const bool ShowFrozenSummary = BuildHudFrozenSummaryText(FrozenInfo, aFrozenSummaryBuf, sizeof(aFrozenSummaryBuf));

	char aRecordingBuf[512];
	const bool ShowRecordingStatus = TimerCapsule.m_Visible && BuildHudRecordingStatusText(*GameClient(), aRecordingBuf, sizeof(aRecordingBuf));
	const bool ScoreboardExpanded = GameClient()->m_Scoreboard.IsActive();
	const SHudRecordingPresentation RecordingPresentation = QmHudRecordingPresentation(ShowRecordingStatus, ScoreboardExpanded, ShowLocalTime, ShowFrozenSummary);
	const bool ShowInfoStack = RecordingPresentation.m_ShowInfoStack;
	const int SpectatorCount = m_MediaIslandFrameCache.m_SpectatorCount;
	const bool ShowSpectator = SpectatorCount > 0;
	const bool ShowSpectatorSatellite = ShowSpectator || QmHudMediaIslandBlobProgressOf(m_MediaIslandAnimState.m_SpectatorLiquidSpring.m_Progress) > 0.0f;
	char aTeamBuf[32];
	const bool ShowTeam = BuildHudTeamText(*GameClient(), aTeamBuf, sizeof(aTeamBuf));

	const CSystemMediaControls::SState &MediaState = m_MediaIslandFrameCache.m_MediaState;
	const bool HasMediaState = m_MediaIslandFrameCache.m_HasMediaState;
	const bool ShowMapProgress = MapProgressSurface() == QmHudMapProgress::ESurface::ISLAND;
	const auto LeftPlan = QmHudMediaIslandPlanLeftWing(HasMediaState, ShowTeam, ShowFrozenSummary, ShowRecordingStatus, ShowMapProgress, ShowInfoStack, TimerCapsule.m_Visible);
	const bool ShowMapProgressRow = ShowMapProgress && !LeftPlan.m_MapProgressOnLeft;
	const auto &Voting = GameClient()->m_Voting;
	const bool VoteVisible = (Voting.IsVoting() || m_MediaIslandAnimState.m_VoteActive) && Voting.GetVoteHudSurface() == EVoteHudSurface::ISLAND;
	const bool SwapSliceActive = m_MediaIslandAnimState.m_SwapSlice.m_Active || HasIncomingSwapSlice();
	const bool ShowTopRow = HasMediaState || ShowInfoStack || TimerCapsule.m_Visible || ShowRecordingStatus || ShowSpectatorSatellite || LeftPlan.HasNonMediaLeftContent();
	if(!ShowTopRow && !ShowMapProgress && !VoteVisible && !SwapSliceActive)
	{
		m_MediaIslandFrameCache.m_AvoidanceValid = true;
		m_MediaIslandFrameCache.m_AvoidanceRight = 0.0f;
		return 0.0f;
	}

	constexpr float BaseIslandHeight = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	constexpr float CoverSize = QmHudMediaIslandScaled(12.0f);
	constexpr float PaddingX = QmHudMediaIslandScaled(2.0f);
	constexpr float Gap = QmHudMediaIslandScaled(2.0f);
	constexpr float SpectatorGap = QmHudMediaIslandScaled(1.0f);
	constexpr float SpectatorSatelliteIconSize = QmHudMediaIslandScaled(6.4f);
	constexpr float SpectatorSatelliteRestGap = QmHudMediaIslandScaled(3.0f);
	constexpr float TitleFontSize = QmHudMediaIslandScaled(5.8f);
	constexpr float MetaFontSize = QmHudMediaIslandScaled(5.3f);
	constexpr float ScreenPadding = 5.0f;
	constexpr float GapToTimer = QmHudMediaIslandScaled(3.0f);
	constexpr float TimerToStatusGap = QmHudMediaIslandScaled(3.0f);
	constexpr float StatusPaddingLeft = QmHudMediaIslandScaled(4.0f);
	constexpr float StatusPaddingRight = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusDotSize = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusFontSize = QmHudMediaIslandScaled(5.3f);
	constexpr float StackedStatusFontSize = QmHudMediaIslandScaled(4.4f);
	constexpr float WaveformSlotWidth = QmHudMediaIslandScaled(12.0f);

	char aSpectatorBuf[16];
	str_format(aSpectatorBuf, sizeof(aSpectatorBuf), "%d", ShowSpectator ? SpectatorCount : std::max(0, m_MediaIslandAnimState.m_SpectatorDisplayCount));

	char aTimeBuf[16];
	QmFormatLocalTime(aTimeBuf, sizeof(aTimeBuf), g_Config.m_QmShowLocalTimeSeconds != 0);
	if(aTimeBuf[0] == '\0')
		str_copy(aTimeBuf, "00:00", sizeof(aTimeBuf));

	const int Latency = LeftPlan.m_SignalSplitLeft ? HudConnectionLatency(Client(), GameClient()) : -1;
	const auto Detail = BuildLeftWingDetail(LeftPlan, *TextRender(), MetaFontSize, Latency, aFrozenSummaryBuf, RecordingPresentation.m_ShowRecordingText ? aRecordingBuf : "REC");
	const bool ShowWaveform = HasMediaState;
	const float TeamIconWidth = MetaFontSize;
	const auto SpectatorInk = ShowSpectatorSatellite ? MeasureSpectatorInk(*TextRender(), SpectatorSatelliteIconSize, MetaFontSize, aSpectatorBuf) : SSpectatorInk{};
	const float SpectatorSatelliteWidth = QmHudMediaIslandSpectatorContentLayout(0, 0, BaseIslandHeight, SpectatorSatellitePaddingX,
		SpectatorInk.m_EyeWidth, SpectatorGap, SpectatorInk.m_CountWidth, 1.0f)
						      .m_CapsuleWidth;
	const float TeamTextWidth = ShowTeam ? TextRender()->TextWidth(MetaFontSize, aTeamBuf) : 0.0f;
	const float TeamWidth = ShowTeam ? TeamIconWidth + SpectatorGap + TeamTextWidth : 0.0f;
	const float RawCollapsedStatusWidth = StatusPaddingLeft + StatusDotSize + StatusPaddingRight;
	// 状态区行内容：本地时间 > 冻结摘要 > 录像状态；多出来的退到第二行。
	// 计分板展开时录像详情不再顶掉本地时间（与 RenderMediaIsland 同源）。
	const SHudInfoStackLines InfoStackLines = QmHudInfoStackLines(ShowLocalTime ? aTimeBuf : "",
		ShowFrozenSummary && !LeftPlan.m_FrozenOnLeft ? aFrozenSummaryBuf : "",
		RecordingPresentation.m_ShowRecordingText && !LeftPlan.m_RecordingOnLeft ? aRecordingBuf : "");
	const bool StackHasTwoRows = InfoStackLines.m_HasSecondary;
	// 布局/测量按目标字号：单行 5.3，两行 4.4（见绘制处的分字号说明）。
	const float InfoStackFontSize = StackHasTwoRows ? StackedStatusFontSize : StatusFontSize;
	const float PrimaryTextWidth = MeasureInfoStackLineWidth(TextRender(), InfoStackFontSize, InfoStackLines.m_pPrimary);
	const float SecondaryTextWidth = StackHasTwoRows ? MeasureInfoStackLineWidth(TextRender(), InfoStackFontSize, InfoStackLines.m_aSecondary) : 0.0f;
	// 连接质量图标（数据流量语义，常驻）：对局中按延迟分档，其余情况空信号档；
	// 与 RenderMediaIsland 同口径。占位跟随状态区存在，不依赖信息栈。
	const SHudConnectionSignalSlot ConnectionSlot = QmHudConnectionSignalSlot();
	const float RightSignalWidth = LeftPlan.m_SignalSplitLeft ? 0.0f : ConnectionSlot.m_Width;
	const float InfoStackWidth = ShowInfoStack ? StatusPaddingLeft + RightSignalWidth + std::max(PrimaryTextWidth, SecondaryTextWidth) + StatusPaddingRight : 0.0f;
	const bool ShowCover = HasMediaState;

	const int MetaItemCount = (ShowTeam ? 1 : 0) + (ShowWaveform ? 1 : 0);
	float BaseWidth = PaddingX;
	if(ShowCover)
		BaseWidth += CoverSize;
	if(ShowCover && MetaItemCount > 0)
		BaseWidth += Gap;
	if(ShowTeam)
		BaseWidth += TeamWidth;
	if(ShowTeam && ShowWaveform)
		BaseWidth += Gap;
	if(ShowWaveform)
		BaseWidth += WaveformSlotWidth;
	BaseWidth += PaddingX;
	if(!ShowCover && MetaItemCount == 0)
		BaseWidth = 0.0f;
	if(Detail.Width() > 0)
		BaseWidth = PaddingX * 2 + Detail.Width() + (ShowTeam ? Gap + TeamWidth : 0.0f);
	// 与 RenderMediaIsland 共用同一判定，避免两处保留宽度不同源。
	if(QmHudMediaIslandShouldReserveMainCapsule(HasMediaState, ShowTeam, m_MediaIslandAnimState.HasVisibleCountdownSatellite(), TimerCapsule.m_Visible))
		BaseWidth = std::max(BaseWidth, BaseIslandHeight);

	const int64_t Now = time_get();
	const bool TrackDetailsExpanded = HasMediaState && QmHudMediaIslandShouldShowTrackDetails(Now, m_MediaIslandAnimState.m_TrackDetailsUntilTick, g_Config.m_QmHudIslandAlwaysShowTrackDetails != 0);
	const float MaxTitleWidth = std::clamp(m_Width * 0.18f * QmHudMediaIslandDesignScale, QmHudMediaIslandScaled(42.0f), QmHudMediaIslandScaled(88.0f));
	float RightSlotWidth = 0.0f;
	if(ShowInfoStack)
		RightSlotWidth = InfoStackWidth;
	else if(ShowRecordingStatus)
		RightSlotWidth = StatusPaddingLeft + ConnectionSlot.m_Width + RawCollapsedStatusWidth;
	QmHudMediaIslandEqualizeWingWidths(HasMediaState, TrackDetailsExpanded, TimerCapsule.m_Visible, LeftPlan.HasNonMediaLeftContent(), BaseWidth, RightSlotWidth);
	const float MaxUnifiedWidth = std::max(0.0f, m_Width - ScreenPadding * 2.0f);
	const float LogoWidth = QmHudMediaIslandLogoWidth(g_Config.m_QmHudIslandLogo, HasMediaState || LeftPlan.HasNonMediaLeftContent(),
		TimerCapsule.m_Visible, TimerCapsule.m_BoxW, RightSlotWidth, MaxUnifiedWidth, GapToTimer);
	BaseWidth = std::max(BaseWidth, LogoWidth);
	const float RightSlotGap = RightSlotWidth > 0.0f && (TimerCapsule.m_Visible || BaseWidth > 0.0f) ? TimerToStatusGap : 0.0f;
	const float MaxIslandWidth = TimerCapsule.m_Visible ?
					     std::max(BaseWidth, MaxUnifiedWidth - GapToTimer - TimerCapsule.m_BoxW - RightSlotGap - RightSlotWidth) :
					     BaseWidth + (ShowCover ? (Gap + MaxTitleWidth) : 0.0f);
	const float MaxExpandedTitleWidth = std::max(0.0f, MaxIslandWidth - BaseWidth - Gap);
	const char *pDisplayTitle = "";
	if(HasMediaState)
	{
		if(MediaState.m_aTitle[0] != '\0')
			pDisplayTitle = MediaState.m_aTitle;
		else if(MediaState.m_aArtist[0] != '\0')
			pDisplayTitle = MediaState.m_aArtist;
		else if(MediaState.m_aAlbum[0] != '\0')
			pDisplayTitle = MediaState.m_aAlbum;
	}
	char aAvoidanceTrackMeta[256];
	aAvoidanceTrackMeta[0] = '\0';
	if(HasMediaState && MediaState.m_aArtist[0] != '\0' && MediaState.m_aAlbum[0] != '\0')
		str_format(aAvoidanceTrackMeta, sizeof(aAvoidanceTrackMeta), "%s - %s", MediaState.m_aArtist, MediaState.m_aAlbum);
	else if(HasMediaState && MediaState.m_aArtist[0] != '\0')
		str_copy(aAvoidanceTrackMeta, MediaState.m_aArtist, sizeof(aAvoidanceTrackMeta));
	else if(HasMediaState && MediaState.m_aAlbum[0] != '\0')
		str_copy(aAvoidanceTrackMeta, MediaState.m_aAlbum, sizeof(aAvoidanceTrackMeta));
	const float NaturalTitleWidth = std::round(std::max(TextRender()->TextBoundingBox(TitleFontSize, pDisplayTitle).m_W, aAvoidanceTrackMeta[0] != '\0' ? TextRender()->TextBoundingBox(MetaFontSize, aAvoidanceTrackMeta).m_W : 0.0f));
	const float TitleWidth = (TrackDetailsExpanded && ShowCover) ? std::clamp(NaturalTitleWidth, 0.0f, std::min(MaxTitleWidth, MaxExpandedTitleWidth)) : 0.0f;

	float TargetWidth = BaseWidth;
	if(TrackDetailsExpanded && TitleWidth > 0.0f)
		TargetWidth += Gap + TitleWidth;

	if(ShowMapProgressRow)
	{
		const float OtherWidth = (TimerCapsule.m_Visible ? TimerCapsule.m_BoxW + GapToTimer : 0.0f) + RightSlotGap + RightSlotWidth;
		TargetWidth = std::max(TargetWidth, QmHudMapProgress::MeasureMinimumWidth(*TextRender(), QmHudMediaIslandDesignScale, Client()->GetCurrentMap()) - OtherWidth);
	}
	const float MainToTimerGap = TargetWidth > 0.0f ? GapToTimer : 0.0f;
	const float PlannedUnifiedWidth = TimerCapsule.m_Visible ?
						  TargetWidth + MainToTimerGap + TimerCapsule.m_BoxW + RightSlotGap + RightSlotWidth :
						  TargetWidth + RightSlotGap + RightSlotWidth;
	const float MaxTargetX = std::max(ScreenPadding, m_Width - ScreenPadding - PlannedUnifiedWidth);
	const float TargetX = TimerCapsule.m_Visible ?
				      QmHudMediaIslandAnchorTimer(m_Width * 0.5f, TimerCapsule.m_BoxW, TargetWidth, MainToTimerGap).m_MainX :
				      std::clamp(m_Width * 0.5f - PlannedUnifiedWidth * 0.5f, ScreenPadding, MaxTargetX);
	const float TimerBoxX = TimerCapsule.m_Visible ? TargetX + TargetWidth + MainToTimerGap : TimerCapsule.m_BoxX;
	const float TimerBoxRight = TimerBoxX + TimerCapsule.m_BoxW;

	const float StatusAnchorRight = TimerCapsule.m_Visible ? TimerBoxRight : TargetX + TargetWidth;
	const float Compact = m_MediaIslandAnimState.m_VoteActive ? m_MediaIslandAnimState.m_Vote.m_CompactProgress : 0.0f;
	const float PanelWidth = std::min(MaxUnifiedWidth, IslandPanelWidth(SwapSliceActive, VoteVisible, Compact));
	const float UnifiedRight = StatusAnchorRight + RightSlotGap + RightSlotWidth + std::max(0.0f, PanelWidth - PlannedUnifiedWidth) * 0.5f;
	const float AvoidanceRight = ShowSpectatorSatellite ? UnifiedRight + SpectatorSatelliteRestGap + SpectatorSatelliteWidth : UnifiedRight;
	m_MediaIslandFrameCache.m_AvoidanceValid = true;
	m_MediaIslandFrameCache.m_AvoidanceRight = AvoidanceRight;
	return AvoidanceRight;
}

void CHud::UpdateIslandIdle(bool Unobstructed, bool MediaChanged)
{
	auto &State = m_MediaIslandAnimState;
	const int Dummy = g_Config.m_ClDummy;
	const int LocalId = GameClient()->m_aLocalIds[Dummy];
	const bool Playing = Client()->State() == IClient::STATE_ONLINE && !GameClient()->ReplaySessionStatus().ViewMode() && QmHudHasClientTarget(LocalId) &&
			     !GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_aCharacters[LocalId].m_Active;
	const bool Eligible = Playing && Unobstructed && !GameClient()->m_Menus.IsActive() &&
			      !GameClient()->m_HudEditor.IsActive() && !GameClient()->m_Scoreboard.IsActive();
	bool Active = MediaChanged;
	const bool ServerAfk = Playing && GameClient()->m_aClients[LocalId].m_Afk;
	if(Playing)
	{
		const auto &Character = GameClient()->m_Snap.m_aCharacters[LocalId].m_Cur;
		const auto &Controls = GameClient()->m_Controls;
		const auto &InputData = Controls.m_aInputData[Dummy];
		const std::array<int, 14> aActivity = {LocalId, Character.m_X, Character.m_Y, Character.m_VelX, Character.m_VelY,
			InputData.m_Direction, InputData.m_Jump, InputData.m_Fire, InputData.m_Hook, InputData.m_WantedWeapon,
			InputData.m_NextWeapon, InputData.m_PrevWeapon, InputData.m_PlayerFlags, Controls.m_aShowHookColl[Dummy]};
		Active |= aActivity != State.m_aLastActivity || Controls.m_aMousePos[Dummy] != State.m_LastMouse ||
			  InputData.m_Direction || InputData.m_Jump || InputData.m_Hook || (InputData.m_Fire & 1);
		State.m_aLastActivity = aActivity;
		State.m_LastMouse = Controls.m_aMousePos[Dummy];
	}
	const float Dt = std::clamp(GameClient()->UiRuntimeV2()->FrameDt(), 0.0f, 0.1f);
	const bool Roll = Eligible && !Active && g_Config.m_QmUiMotionLevel > 0 && State.m_IdleEgg.NeedsRandom(Dt, ServerAfk);
	const float RandomRoll = Roll ? random_float() : 1.0f;
	const float RandomChoice = Roll ? random_float() : 0.0f;
	State.m_IdleEgg.Update(Eligible, Active, ServerAfk, Dt, g_Config.m_QmUiMotionLevel, RandomRoll, RandomChoice);
}

SHudIslandGlow CHud::UpdateIslandGlow(int64_t Now, bool TrackChanged, uint64_t FinishId)
{
	CHudIslandGlow::SInput Glow;
	Glow.m_Mode = g_Config.m_QmHudIslandGlow;
	Glow.m_MotionLevel = g_Config.m_QmUiMotionLevel;
	Glow.m_Now = Now / static_cast<double>(time_freq());
	Glow.m_TrackChanged = TrackChanged;
	Glow.m_MessageStart = m_MessageMotion.m_MessageStart;
	if(Glow.m_MessageStart >= 0)
		Glow.m_MessageAge = (Now - Glow.m_MessageStart) / static_cast<double>(time_freq());
	Glow.m_FinishId = FinishId;
	const auto &MediaState = m_MediaIslandFrameCache.m_MediaState;
	if(g_Config.m_QmHudIslandGlowAlbum && m_MediaIslandFrameCache.m_HasMediaState && MediaState.m_Playing && MediaState.m_AlbumArtGradient.m_Valid)
		Glow.m_pAlbumColor = &MediaState.m_AlbumArtGradient.m_DominantColor;
	return m_IslandGlow.Update(Glow);
}

void CHud::RenderMediaIsland(bool HideLyrics)
{
	EnsureMediaIslandFrameCache();
	auto &AnimState = m_MediaIslandAnimState;
	const auto *pFinishSnapshot = GameClient()->m_FinishSummary.Snapshot();
	const bool ShowFinish = pFinishSnapshot && GameClient()->m_FinishSummary.Visible();
	const uint64_t FinishId = pFinishSnapshot ? pFinishSnapshot->m_Id : 0;
	if(!AnimState.m_LayoutInitialized || !FinishId)
	{
		AnimState.m_FinishSummaryMorph.Reset();
		AnimState.m_FinishSummaryProgress = 0.0f;
	}
	AnimState.m_FinishSummaryId = FinishId;
	const bool RenderFinish = pFinishSnapshot && (ShowFinish || AnimState.m_FinishSummaryMorph.Active());
	const int64_t Now = time_get();
	const CSystemMediaControls::SState &MediaState = m_MediaIslandFrameCache.m_MediaState;
	const bool HasMediaState = m_MediaIslandFrameCache.m_HasMediaState;
	const bool LyricsActive = !g_Config.m_QmLyricsSeparateIsland && m_MediaIslandFrameCache.m_LyricsActive;
	const bool ShowMapProgress = MapProgressSurface() == QmHudMapProgress::ESurface::ISLAND;
	if(!ShowMapProgress)
	{
		for(auto &Progress : m_aIslandMapProgress)
			Progress.Reset();
	}
	const bool AlwaysShowTrackDetails = g_Config.m_QmHudIslandAlwaysShowTrackDetails != 0;
	if(!HasMediaState)
	{
		AnimState.m_WaveformClock.Reset();
		AnimState.m_WaveformWasPlaying = false;
		AnimState.m_WaveformSettling = false;
		AnimState.m_WaveformSettleStartTick = 0;
		AnimState.m_WaveformSettleSampleTime = 0.0f;
	}
	// 封面自转：播放时匀速转（QM_MEDIA_COVER_SPIN_PERIOD_SECONDS 一圈），暂停就定格；
	// 动效等级 0 不转。每帧只推进一次，进出场交叉淡化的两张封面共用同一个角度。
	// time_get() 是大整数，先折成 double 再转 float 秒，避免低 20 位被浮点吃掉。
	const float CoverSpinAngle = AnimState.m_CoverSpin.Advance(HasMediaState && MediaState.m_Playing, g_Config.m_QmUiMotionLevel > 0,
		static_cast<float>(static_cast<double>(Now) / static_cast<double>(time_freq())));
	const int TickSpeed = Client()->GameTickSpeed();
	const int SwapDummy = g_Config.m_ClDummy;
	const auto &vSwaps = GameClient()->m_QmSwapCountdown.GetSwapCountdowns(SwapDummy);
	std::array<SHudMediaIslandCountdownInput, SHudMediaIslandAnimState::SATELLITE_LIVE_MAX_ITEMS> aCountdownInputs{};
	SHudMediaIslandSwapSelection Swaps;
	if(!vSwaps.empty())
		Swaps = QmHudMediaIslandCollectSwaps(vSwaps, SwapDummy, Client()->GameTick(SwapDummy), Client()->IntraGameTick(SwapDummy), TickSpeed, aCountdownInputs);
	int CountdownInputCount = Swaps.m_Count;

	auto &Slice = AnimState.m_SwapSlice;
	float CloseProgress = 0.0f;
	SSwapCountdownInfo Incoming;
	if(Swaps.m_IncomingIndex >= 0 && BuildSwapCountdownInfo(*GameClient(), *Client(), SwapDummy, vSwaps[Swaps.m_IncomingIndex], Incoming))
	{
		Slice.m_Active = true;
		Slice.m_CloseStart = 0;
		Slice.m_Elapsed = Slice.m_WallClock.Advance(
			Incoming.m_InstanceId,
			Incoming.m_Lifecycle.m_EndTick,
			Client()->GameTick(Incoming.m_Dummy),
			Client()->IntraGameTick(Incoming.m_Dummy),
			TickSpeed,
			Now,
			time_freq());
		str_copy(Slice.m_aFromName, Incoming.m_aFromName);
		str_copy(Slice.m_aToName, Incoming.m_aToName);
		Slice.m_FromClientId = Incoming.m_FromClientId;
		Slice.m_ToClientId = Incoming.m_ToClientId;
	}
	else if(Slice.m_Active)
	{
		if(!Slice.m_CloseStart)
			Slice.m_CloseStart = Now;
		CloseProgress = std::clamp(static_cast<float>(static_cast<double>(Now - Slice.m_CloseStart) / (static_cast<double>(qm_island_swap::CLOSE_DURATION_SECONDS) * static_cast<double>(time_freq()))), 0.0f, 1.0f);
		if(CloseProgress >= 1.0f || g_Config.m_QmUiMotionLevel <= 0)
			Slice = {};
	}
	const bool SwapSliceActive = Slice.m_Active && !RenderFinish;
	const bool SwapNeedsPanelWidth = SwapSliceActive && (!Slice.m_CloseStart || CloseProgress < 0.65f);

	const int Team = GameClient()->SwitchStateTeam();
	const int SwitchNow = Client()->GameTick(g_Config.m_ClDummy);
	if(g_Config.m_QmSwitchCountdown &&
		QmHudSwitchCountdownShowsMediaIsland(g_Config.m_QmSwitchCountdownMode) &&
		TickSpeed > 0 && m_SwitchCountdownTracker.TracksTeam(Team))
	{
		std::array<SHudMediaIslandCountdownInput, 255> aSwitchInputs{};
		int SwitchInputCount = 0;
		for(int Number = 1; Number < 256; ++Number)
		{
			const int64_t EndTick = m_SwitchCountdownTracker.m_aaEndTick[Team][Number];
			const int TouchTick = m_SwitchCountdownTracker.m_aaTouchTick[Team][Number];
			if(EndTick <= SwitchNow || TouchTick <= 0)
				continue;
			SHudMediaIslandCountdownInput &Input = aSwitchInputs[SwitchInputCount++];
			const int InstanceId = QmHudMediaIslandSwitchInstanceId(Team, Number);
			Input = {EHudMediaIslandCountdownType::SWITCH, InstanceId, TouchTick, EndTick, EndTick - TouchTick};
			Input.m_Progress = QmHudMediaIslandCountdownProgress(Input, SwitchNow);
		}
		QmHudSortMediaIslandCountdowns(aSwitchInputs.data(), SwitchInputCount);
		const int VisibleSwitchCount = std::min(SwitchInputCount, SWITCH_COUNTDOWN_MAX_LINES);
		const int FirstVisibleSwitch = QmHudMediaIslandVisibleSuffixStart(SwitchInputCount, VisibleSwitchCount);
		for(int i = FirstVisibleSwitch; i < SwitchInputCount && CountdownInputCount < (int)aCountdownInputs.size(); ++i)
			aCountdownInputs[CountdownInputCount++] = aSwitchInputs[i];
	}

	if(m_MediaIslandMuteState.m_Confirmed && Now < m_MediaIslandMuteState.m_EndTick && CountdownInputCount < (int)aCountdownInputs.size())
	{
		SHudMediaIslandCountdownInput &Input = aCountdownInputs[CountdownInputCount++];
		Input = {EHudMediaIslandCountdownType::MUTE, 0, m_MediaIslandMuteState.m_TriggerTick, m_MediaIslandMuteState.m_EndTick, m_MediaIslandMuteState.m_DurationTicks};
		Input.m_Progress = QmHudMediaIslandCountdownProgress(Input, Now);
	}
	else if(m_MediaIslandMuteState.m_Confirmed && Now >= m_MediaIslandMuteState.m_EndTick)
	{
		m_MediaIslandMuteState.Reset();
	}
	QmHudSortMediaIslandCountdowns(aCountdownInputs.data(), CountdownInputCount);

	for(auto &Item : AnimState.m_aSatelliteItems)
		Item.m_Seen = false;
	for(int i = 0; i < CountdownInputCount; ++i)
	{
		const SHudMediaIslandCountdownInput &Input = aCountdownInputs[i];
		auto *pItem = static_cast<SHudMediaIslandAnimState::SSatelliteItem *>(nullptr);
		for(auto &Item : AnimState.m_aSatelliteItems)
		{
			if(Item.m_Used && Item.m_Type == Input.m_Type && Item.m_Id == Input.m_Id)
			{
				pItem = &Item;
				break;
			}
		}
		if(pItem == nullptr)
		{
			for(auto &Item : AnimState.m_aSatelliteItems)
			{
				if(!Item.m_Used)
				{
					pItem = &Item;
					break;
				}
			}
		}
		if(pItem == nullptr)
		{
			for(auto &Item : AnimState.m_aSatelliteItems)
			{
				if(!Item.m_Active)
				{
					Item.Reset();
					pItem = &Item;
					break;
				}
			}
		}
		if(pItem == nullptr)
			continue;

		if(!pItem->m_Used)
		{
			pItem->Reset();
			pItem->m_Used = true;
			pItem->m_Type = Input.m_Type;
			pItem->m_Id = Input.m_Id;
			pItem->m_TriggerTick = Input.m_TriggerTick;
		}
		pItem->m_Active = true;
		pItem->m_Seen = true;
		pItem->m_ExitStartTick = 0;
		pItem->m_Progress = Input.m_Progress;
		pItem->m_Completed = Input.m_Completed;
		pItem->m_SwapOutgoing = Input.m_SwapOutgoing;
	}

	for(auto &Item : AnimState.m_aSatelliteItems)
	{
		if(Item.m_Used && Item.m_Active && !Item.m_Seen)
		{
			Item.m_Active = false;
			Item.m_ExitStartTick = Now;
		}
	}
	const bool HadSatellitePresentation = AnimState.HasVisibleSatellite();
	const auto &FrozenInfo = m_MediaIslandFrameCache.m_FrozenTeam;
	char aFrozenSummaryBuf[64];
	const bool ShowFrozenSummary = BuildHudFrozenSummaryText(FrozenInfo, aFrozenSummaryBuf, sizeof(aFrozenSummaryBuf));

	const bool ShowLocalTime = ShouldRenderHudLocalTime(*GameClient());
	const SHudGameTimerInfo TimerInfo = g_Config.m_ClShowhudTimer ? BuildHudGameTimerInfo(*GameClient(), *Client(), TextRender(), m_Width) : SHudGameTimerInfo{};
	SHudTopTimerCapsuleInfo TimerCapsule = BuildHudTopTimerCapsuleInfo(TimerInfo);
	char aRecordingBuf[512];
	const bool ShowRecordingStatus = TimerCapsule.m_Visible && BuildHudRecordingStatusText(*GameClient(), aRecordingBuf, sizeof(aRecordingBuf));
	const bool ScoreboardExpanded = GameClient()->m_Scoreboard.IsActive();
	const SHudRecordingPresentation RecordingPresentation = QmHudRecordingPresentation(ShowRecordingStatus, ScoreboardExpanded, ShowLocalTime, ShowFrozenSummary);
	const bool ShowInfoStack = RecordingPresentation.m_ShowInfoStack;
	const int SpectatorCount = m_MediaIslandFrameCache.m_SpectatorCount;
	const bool ShowSpectator = SpectatorCount > 0;
	const float SpectatorLiquidProgressBeforeUpdate = QmHudMediaIslandBlobProgress(AnimState.m_SpectatorLiquidSpring);
	const bool AnimateSpectatorEyeOpen = QmHudMediaIslandShouldAnimateSpectatorEyeOpen(ShowSpectator, AnimState.m_SpectatorHadWatchers, SpectatorLiquidProgressBeforeUpdate);
	if(ShowSpectator)
		AnimState.m_SpectatorDisplayCount = SpectatorCount;
	if(!ShowSpectator && AnimState.m_SpectatorHadWatchers)
	{
		AnimState.m_SpectatorExitLiquidStart = SpectatorLiquidProgressBeforeUpdate;
		AnimState.m_SpectatorExitIconStart = AnimState.m_SpectatorIconProgress;
	}
	QmHudAdvanceMediaIslandLiquidProgress(
		AnimState.m_SpectatorLiquidSpring,
		AnimState.m_SpectatorLiquidLastTick,
		Now,
		ShowSpectator,
		g_Config.m_QmUiMotionLevel > 0);
	if(!ShowSpectator && QmHudMediaIslandBlobProgress(AnimState.m_SpectatorLiquidSpring) <= 0.0f)
		AnimState.m_SpectatorLiquidLastTick = 0;
	if(!ShowSpectator)
	{
		AnimState.m_SpectatorIconProgress = QmHudMediaIslandSpectatorIconProgressDuringExit(AnimState.m_SpectatorExitIconStart, AnimState.m_SpectatorExitLiquidStart, QmHudMediaIslandBlobProgress(AnimState.m_SpectatorLiquidSpring));
		AnimState.m_SpectatorIconLastTick = 0;
	}
	else if(AnimateSpectatorEyeOpen)
	{
		AnimState.m_SpectatorIconLastTick = Now;
	}
	else if(!AnimState.m_SpectatorHadWatchers)
	{
		AnimState.m_SpectatorIconProgress = 1.0f;
		AnimState.m_SpectatorIconLastTick = 0;
	}
	if(ShowSpectator && AnimState.m_SpectatorIconProgress < 1.0f)
	{
		float SpectatorIconDeltaSeconds = 0.0f;
		if(AnimState.m_SpectatorIconLastTick > 0 && Now >= AnimState.m_SpectatorIconLastTick)
			SpectatorIconDeltaSeconds = std::min((Now - AnimState.m_SpectatorIconLastTick) / (float)time_freq(), 0.10f);
		AnimState.m_SpectatorIconLastTick = Now;
		AnimState.m_SpectatorIconProgress = QmHudAdvanceMediaIslandSpectatorIconProgress(AnimState.m_SpectatorIconProgress, SpectatorIconDeltaSeconds, g_Config.m_QmUiMotionLevel);
		if(AnimState.m_SpectatorIconProgress >= 1.0f)
			AnimState.m_SpectatorIconLastTick = 0;
	}
	AnimState.m_SpectatorHadWatchers = ShowSpectator;
	const bool HasSpectatorSatellitePresentation = ShowSpectator || QmHudMediaIslandBlobProgressOf(AnimState.m_SpectatorLiquidSpring.m_Progress) > 0.0f;
	const bool HasSatellitePresentation = HadSatellitePresentation || HasSpectatorSatellitePresentation;
	char aTeamBuf[32];
	const bool ShowTeam = BuildHudTeamText(*GameClient(), aTeamBuf, sizeof(aTeamBuf));
	const char *pLyricsIslandBuf = m_MediaIslandFrameCache.m_aLyrics;
	const ColorRGBA &LyricsIslandColor = m_MediaIslandFrameCache.m_LyricsColor;
	const bool ShowLyricsIslandLine = !HideLyrics && !g_Config.m_QmLyricsSeparateIsland && (m_MediaIslandFrameCache.m_ShowLyrics || LyricsActive);
	const SHudMediaIslandSwapRows SwapRows = QmHudMediaIslandSwapRows(0, TimerCapsule.m_Visible, ShowLyricsIslandLine, m_MediaIslandFrameCache.m_LyricsRowCount);
	const auto LeftPlan = QmHudMediaIslandPlanLeftWing(HasMediaState, ShowTeam, ShowFrozenSummary, ShowRecordingStatus, ShowMapProgress, ShowInfoStack, TimerCapsule.m_Visible);
	const bool ShowMapProgressRow = ShowMapProgress && !LeftPlan.m_MapProgressOnLeft;
	const bool ShowTopRow = HasMediaState || ShowInfoStack || TimerCapsule.m_Visible || ShowRecordingStatus || ShowSpectator || LeftPlan.HasNonMediaLeftContent();

	const auto &Voting = GameClient()->m_Voting;
	const bool IslandTakesVote = Voting.GetVoteHudSurface() == EVoteHudSurface::ISLAND;
	const bool ShowIslandVote = IslandTakesVote && Voting.IsVoting() && !RenderFinish;
	auto &Vote = AnimState.m_Vote;
	CUiV2AnimationRuntime &AnimRuntime = GameClient()->UiRuntimeV2()->AnimRuntime();
	if(ShowIslandVote)
	{
		if(!AnimState.m_VoteActive || str_comp(AnimState.m_aVoteDescription, Voting.VoteDescription()) != 0)
		{
			for(const char *pNode : {"vote_alpha", "vote_compact", "vote_yes", "vote_no"})
				SetUiPresentationStateValue(AnimRuntime, HudMediaIslandNodeKey(pNode), EUiAnimProperty::ALPHA, 0.0f);
		}
		AnimState.m_VoteActive = true;
		AnimState.m_VoteLastTick = Now;
		AnimState.m_VoteCloseElapsed = 0.0f;
		str_copy(AnimState.m_aVoteDescription, Voting.VoteDescription());
		str_copy(AnimState.m_aVoteReason, Voting.VoteReason());
		Vote.m_Yes = Voting.YesCount();
		Vote.m_No = Voting.NoCount();
		Vote.m_Total = Voting.TotalCount();
		Vote.m_TakenChoice = Voting.TakenChoice();
		Vote.m_SecondsLeft = std::max(0, Voting.SecondsLeft());
	}
	else if(AnimState.m_VoteActive)
	{
		AnimState.m_VoteCloseElapsed = static_cast<float>(Now - AnimState.m_VoteLastTick) / time_freq();
		if(!IslandTakesVote || RenderFinish || AnimState.m_VoteCloseElapsed >= 0.4f || g_Config.m_QmUiMotionLevel <= 0)
			AnimState.m_VoteActive = false;
	}
	if(AnimState.m_VoteActive)
	{
		const auto ResolveVote = [&](const char *pName, float Target) {
			if(g_Config.m_QmUiMotionLevel <= 0)
				return Target;
			return std::clamp(ResolveUiPresentationStateValue(AnimRuntime, HudMediaIslandNodeKey(pName), EUiAnimProperty::ALPHA, Target, {}, 2, 0.001f), 0.0f, 1.0f);
		};
		Vote.m_Alpha = ResolveVote("vote_alpha", ShowIslandVote ? 1.0f : 0.0f);
		Vote.m_CompactProgress = ResolveVote("vote_compact", Vote.m_TakenChoice != 0 ? 1.0f : 0.0f);
		const float Total = static_cast<float>(std::max(1, Vote.m_Total));
		Vote.m_AnimatedYes = ResolveVote("vote_yes", Vote.m_Yes / Total);
		Vote.m_AnimatedNo = ResolveVote("vote_no", Vote.m_No / Total);
	}

	if(!ShowTopRow && !ShowLyricsIslandLine && !HasSatellitePresentation && !ShowMapProgress && !ShowFinish && !RenderFinish && !SwapSliceActive && !AnimState.m_VoteActive)
	{
		RelaxMediaIslandEntranceSprings(GameClient()->UiRuntimeV2()->AnimRuntime());
		m_MediaIslandAnimState.Reset();
		m_MediaIslandLastVisibleRectValid = false;
		return;
	}

	const int64_t AutoCollapseTicks = std::max<int64_t>(1, (int64_t)3000 * time_freq() / 1000);
	const bool WasLyricsActive = AnimState.m_LyricsActive;
	// bool MediaChanged = HasMediaState != AnimState.m_HasTrackIdentity;
	EHudMediaIslandTrackUpdate TrackUpdate = EHudMediaIslandTrackUpdate::NONE;

	if(HasMediaState)
	{
		const bool HadMeaningfulTrackIdentity = AnimState.m_HasTrackIdentity && AnimState.m_CurrentTrack.HasMeaningfulIdentity();
		SHudMediaIslandTrackInput TrackInput;
		TrackInput.m_pTitle = MediaState.m_aTitle;
		TrackInput.m_pArtist = MediaState.m_aArtist;
		TrackInput.m_pAlbum = MediaState.m_aAlbum;
		TrackInput.m_aBarColors = MediaState.m_AlbumArtGradient.m_aBarColors;
		TrackInput.m_HasBarColors = MediaState.m_AlbumArtGradient.m_HasBarColors;
		TrackInput.m_aCoverGradient = MediaState.m_AlbumArtGradient.m_aStops;
		TrackInput.m_HasCoverGradient = MediaState.m_AlbumArtGradient.m_Valid;
		TrackInput.m_SessionGeneration = MediaState.m_SessionGeneration;
		TrackInput.m_AlbumArtGeneration = MediaState.m_AlbumArtGeneration;
		TrackInput.m_Cover = MediaState.m_AlbumArtCircular;
		TrackInput.m_HasCover = MediaState.m_AlbumArtCircular.IsValid() && !MediaState.m_AlbumArtCircular.IsNullTexture();
		TrackInput.m_DurationMs = MediaState.m_DurationMs;
		TrackUpdate = QmHudMediaIslandUpdateTrackSnapshots(
			AnimState.m_CurrentTrack,
			AnimState.m_OutgoingTrack,
			AnimState.m_HasTrackIdentity,
			AnimState.m_TrackTransitionActive,
			AnimState.m_TrackTransitionNeedsNodeReset,
			AnimState.m_TrackTransitionStartTick,
			Now,
			TrackInput);

		// MediaChanged |= TrackUpdate == EHudMediaIslandTrackUpdate::TRACK_CHANGED;
		if(QmHudMediaIslandShouldRevealTrackDetails(
			   TrackUpdate,
			   HadMeaningfulTrackIdentity,
			   AnimState.m_CurrentTrack.HasMeaningfulIdentity()))
		{
			AnimState.m_VisualState = SHudMediaIslandAnimState::EVisualState::EXPANDED;
			AnimState.m_ExpandUntilTick = Now + AutoCollapseTicks;
			AnimState.m_TrackDetailsUntilTick = Now + AutoCollapseTicks;
			AnimState.StartCapsuleMorph();
		}
	}
	else if(AnimState.m_HasTrackIdentity && !LyricsActive)
	{
		AnimState.m_VisualState = SHudMediaIslandAnimState::EVisualState::MINIMIZED;
		AnimState.m_ExpandUntilTick = 0;
		AnimState.m_HasTrackIdentity = false;
		AnimState.m_CurrentTrack.Reset();
		AnimState.m_OutgoingTrack.Reset();
		AnimState.m_TrackTransitionActive = false;
		AnimState.m_TrackTransitionNeedsNodeReset = false;
		AnimState.m_TrackTransitionStartTick = 0;
		AnimState.m_OldTrackExitProgress = 1.0f;
		AnimState.m_NewTrackEnterProgress = 1.0f;
		AnimState.m_TrackDetailsUntilTick = 0;
	}

	// 暂停灵动岛待机动作。恢复时一并取消上方两处 MediaChanged 的注释。
	// UpdateIslandIdle(Swaps.m_Count == 0 && !SwapSliceActive && !GameClient()->m_Voting.IsVoting() &&
	// 			 !AnimState.m_VoteActive && !RenderFinish,
	// 	MediaChanged);

	if(LyricsActive || (HasMediaState && AlwaysShowTrackDetails))
	{
		if(AnimState.m_VisualState != SHudMediaIslandAnimState::EVisualState::EXPANDED)
		{
			AnimState.m_VisualState = SHudMediaIslandAnimState::EVisualState::EXPANDED;
			AnimState.StartCapsuleMorph();
		}
	}
	else
	{
		if(WasLyricsActive && HasMediaState && AnimState.m_VisualState == SHudMediaIslandAnimState::EVisualState::EXPANDED)
			AnimState.m_ExpandUntilTick = Now + AutoCollapseTicks;
		if(AnimState.m_VisualState == SHudMediaIslandAnimState::EVisualState::EXPANDED && AnimState.m_ExpandUntilTick > 0 && Now >= AnimState.m_ExpandUntilTick)
		{
			AnimState.m_VisualState = SHudMediaIslandAnimState::EVisualState::MINIMIZED;
			AnimState.m_ExpandUntilTick = 0;
			AnimState.m_TrackDetailsUntilTick = 0;
			AnimState.StartCapsuleMorph();
		}
	}
	AnimState.m_LyricsActive = LyricsActive;
	const bool TrackDetailsExpanded = HasMediaState && QmHudMediaIslandShouldShowTrackDetails(Now, AnimState.m_TrackDetailsUntilTick, AlwaysShowTrackDetails);
	const char *pDisplayTitle = "";
	if(HasMediaState)
	{
		if(AnimState.m_CurrentTrack.m_aTitle[0] != '\0')
			pDisplayTitle = AnimState.m_CurrentTrack.m_aTitle;
		else if(AnimState.m_CurrentTrack.m_aArtist[0] != '\0')
			pDisplayTitle = AnimState.m_CurrentTrack.m_aArtist;
		else if(AnimState.m_CurrentTrack.m_aAlbum[0] != '\0')
			pDisplayTitle = AnimState.m_CurrentTrack.m_aAlbum;
	}

	char aSpectatorBuf[16];
	str_format(aSpectatorBuf, sizeof(aSpectatorBuf), "%d", std::max(0, AnimState.m_SpectatorDisplayCount));

	char aTimeBuf[16];
	QmFormatLocalTime(aTimeBuf, sizeof(aTimeBuf), g_Config.m_QmShowLocalTimeSeconds != 0);
	if(aTimeBuf[0] == '\0')
		str_copy(aTimeBuf, "00:00", sizeof(aTimeBuf));

	const int Checkpoint = GetDisplayedCheckpoint(*GameClient());
	char aCheckpointBuf[16];
	aCheckpointBuf[0] = '\0';
	if(Checkpoint > 0)
		str_format(aCheckpointBuf, sizeof(aCheckpointBuf), "CP%d", Checkpoint);

	constexpr float BaseIslandHeight = QmHudMediaIslandScaled(QmHudMediaIslandBaseHeight);
	const float IslandY = 0.0f;
	constexpr float CoverSize = QmHudMediaIslandScaled(12.0f);
	constexpr float PaddingX = QmHudMediaIslandScaled(2.0f);
	constexpr float Gap = QmHudMediaIslandScaled(2.0f);
	constexpr float SpectatorGap = QmHudMediaIslandScaled(1.0f);
	constexpr float SpectatorSatelliteIconSize = QmHudMediaIslandScaled(6.4f);
	constexpr float SpectatorSatelliteRestGap = QmHudMediaIslandScaled(3.0f);
	constexpr float TitleFontSize = QmHudMediaIslandScaled(5.8f);
	constexpr float MetaFontSize = QmHudMediaIslandScaled(5.3f);
	constexpr float ScreenPadding = 5.0f;
	constexpr float GapToTimer = QmHudMediaIslandScaled(3.0f);
	constexpr float TimerToStatusGap = QmHudMediaIslandScaled(3.0f);
	constexpr float StatusPaddingLeft = QmHudMediaIslandScaled(4.0f);
	constexpr float StatusPaddingRight = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusDotSize = QmHudMediaIslandScaled(5.0f);
	constexpr float StatusFontSize = QmHudMediaIslandScaled(5.3f);
	constexpr float StackedStatusFontSize = QmHudMediaIslandScaled(4.4f);
	constexpr float InfoStackGap = QmHudMediaIslandScaled(0.8f);
	constexpr float WaveformSlotWidth = QmHudMediaIslandScaled(12.0f);
	constexpr float BottomFontSize = QmHudMediaIslandScaled(5.2f);
	constexpr float LyricsFontSize = BottomFontSize * 1.2f;
	constexpr float BottomRowPaddingX = QmHudMediaIslandScaled(7.0f);
	constexpr float BottomRowLineHeight = QmHudMediaIslandScaled(7.0f);
	constexpr float BottomRowPaddingY = QmHudMediaIslandScaled(2.5f);
	constexpr float BottomRowDividerInset = QmHudMediaIslandScaled(7.0f);
	const float MaxUnifiedWidth = std::max(0.0f, m_Width - ScreenPadding * 2.0f);
	const float MaxTitleWidth = std::clamp(m_Width * 0.18f * QmHudMediaIslandDesignScale, QmHudMediaIslandScaled(42.0f), QmHudMediaIslandScaled(88.0f));
	const int Latency = LeftPlan.m_SignalSplitLeft ? HudConnectionLatency(Client(), GameClient()) : -1;
	const auto Detail = BuildLeftWingDetail(LeftPlan, *TextRender(), MetaFontSize, Latency, aFrozenSummaryBuf, RecordingPresentation.m_ShowRecordingText ? aRecordingBuf : "REC");
	const bool ShowWaveform = HasMediaState;
	const float TeamIconWidth = MetaFontSize;
	const float PlaceholderWidth = MetaFontSize;
	const auto SpectatorInk = HasSpectatorSatellitePresentation ? MeasureSpectatorInk(*TextRender(), SpectatorSatelliteIconSize, MetaFontSize, aSpectatorBuf) : SSpectatorInk{};
	const float SpectatorSatelliteWidth = QmHudMediaIslandSpectatorContentLayout(0, 0, BaseIslandHeight, SpectatorSatellitePaddingX,
		SpectatorInk.m_EyeWidth, SpectatorGap, SpectatorInk.m_CountWidth, 1.0f)
						      .m_CapsuleWidth;
	const float TeamTextWidth = ShowTeam ? TextRender()->TextWidth(MetaFontSize, aTeamBuf) : 0.0f;
	const float TeamWidth = ShowTeam ? TeamIconWidth + SpectatorGap + TeamTextWidth : 0.0f;
	const float RawCollapsedStatusWidth = StatusPaddingLeft + StatusDotSize + StatusPaddingRight;
	// 状态区行内容：本地时间 > 冻结摘要 > 录像状态；多出来的退到第二行。
	// 计分板展开时录像详情不再顶掉本地时间（与 GetTopIslandAvoidanceRight 同源）。
	const SHudInfoStackLines InfoStackLines = QmHudInfoStackLines(ShowLocalTime ? aTimeBuf : "",
		ShowFrozenSummary && !LeftPlan.m_FrozenOnLeft ? aFrozenSummaryBuf : "",
		RecordingPresentation.m_ShowRecordingText && !LeftPlan.m_RecordingOnLeft ? aRecordingBuf : "");
	const bool StackHasTwoRows = InfoStackLines.m_HasSecondary;
	// 次行文本留一份缓存：行数回落（录像结束/冻结解除）时靠它淡出，否则内容一消失
	// 就只剩硬切，StackBlend 的过渡也就没有可渲染的对象了。
	if(InfoStackLines.m_HasSecondary)
		str_copy(m_RecordingStatusAnimState.m_aSecondaryCache, InfoStackLines.m_aSecondary, sizeof(m_RecordingStatusAnimState.m_aSecondaryCache));
	// 布局/测量按目标字号：单行 5.3，两行 4.4（见绘制处的分字号说明）。
	const float InfoStackFontSize = StackHasTwoRows ? StackedStatusFontSize : StatusFontSize;
	const float PrimaryTextWidth = MeasureInfoStackLineWidth(TextRender(), InfoStackFontSize, InfoStackLines.m_pPrimary);
	const float SecondaryTextWidth = StackHasTwoRows ? MeasureInfoStackLineWidth(TextRender(), InfoStackFontSize, InfoStackLines.m_aSecondary) : 0.0f;
	// 连接质量图标（数据流量语义，常驻）：对局中按延迟分档，其余情况空信号档；
	// 与 GetTopIslandAvoidanceRight 同口径。占位跟随状态区存在，不依赖信息栈。
	const EHudConnectionQuality ConnectionQuality = HudConnectionQuality(LeftPlan.m_SignalSplitLeft ? Latency : HudConnectionLatency(Client(), GameClient()));
	const SHudConnectionSignalSlot ConnectionSlot = QmHudConnectionSignalSlot();
	const float RightSignalWidth = LeftPlan.m_SignalSplitLeft ? 0.0f : ConnectionSlot.m_Width;
	const float InfoStackWidth = ShowInfoStack ? StatusPaddingLeft + RightSignalWidth + std::max(PrimaryTextWidth, SecondaryTextWidth) + StatusPaddingRight : 0.0f;
	float PlannedStatusWidth = 0.0f;
	if(ShowInfoStack)
		PlannedStatusWidth = InfoStackWidth;
	else if(ShowRecordingStatus)
		PlannedStatusWidth = StatusPaddingLeft + ConnectionSlot.m_Width + RawCollapsedStatusWidth;
	const QmHudMapProgress::SIslandRows ProgressRows = QmHudMapProgress::IslandRows(
		ShowTopRow || HasSatellitePresentation || SwapSliceActive, ShowMapProgressRow, SwapRows.m_BottomLineCount,
		BaseIslandHeight, BottomRowLineHeight, BottomRowPaddingY);
	const auto VoteRows = QmHudIslandVoteRows(AnimState.m_VoteActive, ShowTopRow, ShowMapProgressRow, ShowLyricsIslandLine, SwapSliceActive, BaseIslandHeight, ProgressRows.m_BottomHeight,
		QmHudMediaIslandScaled(ui_token::island_vote::EXPANDED_HEIGHT), QmHudMediaIslandScaled(ui_token::island_vote::COMPACT_HEIGHT), Vote.m_CompactProgress);
	const float BaseRadius = BaseIslandHeight * 0.5f;
	const float ExpandedRadius = QmHudMediaIslandScaled(ui_token::island_vote::EXPANDED_RADIUS);
	const bool HasHeaderRow = ShowTopRow && !VoteRows.m_Standalone;
	const float TargetHeaderCornerInset = QmHudMediaIslandTargetHeaderCornerInset(
		BaseRadius, ExpandedRadius, BaseIslandHeight, VoteRows.m_TargetIslandHeight, HasHeaderRow);
	const bool ShowBottomRow = ProgressRows.m_BottomHeight > 0.0f;
	float DesiredBottomUnifiedWidth = QmHudMediaIslandDesiredBottomWidth(
		ShowLyricsIslandLine,
		ShowTopRow,
		false,
		0.0f,
		MaxTitleWidth,
		MaxUnifiedWidth,
		BottomRowPaddingX);
	if(ShowMapProgressRow)
		DesiredBottomUnifiedWidth = std::min(MaxUnifiedWidth, std::max(DesiredBottomUnifiedWidth, QmHudMapProgress::MeasureMinimumWidth(*TextRender(), QmHudMediaIslandDesignScale, Client()->GetCurrentMap())));
	const bool ShowCover = HasMediaState;
	const int MetaItemCount = (ShowTeam ? 1 : 0) + (ShowWaveform ? 1 : 0);
	const float TargetLeftPaddingX = PaddingX + TargetHeaderCornerInset;
	const float TargetRightPaddingX = (TimerCapsule.m_Visible || PlannedStatusWidth > 0.0f) ? PaddingX : TargetLeftPaddingX;
	float BaseWidth = TargetLeftPaddingX;
	if(ShowCover)
		BaseWidth += CoverSize;
	if(ShowCover && MetaItemCount > 0)
		BaseWidth += Gap;
	if(ShowTeam)
		BaseWidth += TeamWidth;
	if(ShowTeam && ShowWaveform)
		BaseWidth += Gap;
	if(ShowWaveform)
		BaseWidth += WaveformSlotWidth;
	BaseWidth += TargetRightPaddingX;
	if(!ShowCover && MetaItemCount == 0)
		BaseWidth = 0.0f;
	if(Detail.Width() > 0)
		BaseWidth = TargetLeftPaddingX + Detail.Width() + (ShowTeam ? Gap + TeamWidth : 0.0f) + TargetRightPaddingX;
	// 状态区（时钟/冰冻统计）在计时器右侧，不属于主胶囊内容，不能作为保留依据。
	if(QmHudMediaIslandShouldReserveMainCapsule(HasMediaState, ShowTeam, AnimState.HasVisibleCountdownSatellite(), TimerCapsule.m_Visible))
		BaseWidth = std::max(BaseWidth, BaseIslandHeight + TargetHeaderCornerInset);
	QmHudMediaIslandEqualizeWingWidths(HasMediaState, TrackDetailsExpanded, TimerCapsule.m_Visible, LeftPlan.HasNonMediaLeftContent(), BaseWidth, PlannedStatusWidth);
	const float LogoWidth = QmHudMediaIslandLogoWidth(g_Config.m_QmHudIslandLogo, HasMediaState || LeftPlan.HasNonMediaLeftContent(),
		TimerCapsule.m_Visible, TimerCapsule.m_BoxW, PlannedStatusWidth, MaxUnifiedWidth, GapToTimer);
	BaseWidth = std::max(BaseWidth, LogoWidth);
	const float MaxIslandWidth = TimerCapsule.m_Visible ?
					     std::max(BaseWidth, (MaxUnifiedWidth - TimerCapsule.m_BoxW) * 0.5f - GapToTimer) :
					     BaseWidth + (ShowCover ? (Gap + MaxTitleWidth) : 0.0f);
	const float MaxExpandedTitleWidth = std::max(0.0f, MaxIslandWidth - BaseWidth - Gap);
	char aLayoutTrackMeta[256];
	aLayoutTrackMeta[0] = '\0';
	if(AnimState.m_CurrentTrack.m_aArtist[0] != '\0' && AnimState.m_CurrentTrack.m_aAlbum[0] != '\0')
		str_format(aLayoutTrackMeta, sizeof(aLayoutTrackMeta), "%s - %s", AnimState.m_CurrentTrack.m_aArtist, AnimState.m_CurrentTrack.m_aAlbum);
	else if(AnimState.m_CurrentTrack.m_aArtist[0] != '\0')
		str_copy(aLayoutTrackMeta, AnimState.m_CurrentTrack.m_aArtist, sizeof(aLayoutTrackMeta));
	else if(AnimState.m_CurrentTrack.m_aAlbum[0] != '\0')
		str_copy(aLayoutTrackMeta, AnimState.m_CurrentTrack.m_aAlbum, sizeof(aLayoutTrackMeta));
	const float NaturalTitleWidth = std::round(std::max(TextRender()->TextBoundingBox(TitleFontSize, pDisplayTitle).m_W, aLayoutTrackMeta[0] != '\0' ? TextRender()->TextBoundingBox(MetaFontSize, aLayoutTrackMeta).m_W : 0.0f));
	const float TitleWidth = (TrackDetailsExpanded && ShowCover) ? std::clamp(NaturalTitleWidth, 0.0f, std::min(MaxTitleWidth, MaxExpandedTitleWidth)) : 0.0f;
	float TargetWidth = BaseWidth;
	if(TrackDetailsExpanded && TitleWidth > 0.0f)
		TargetWidth += Gap + TitleWidth;
	float MainToTimerGap = TargetWidth > 0.0f ? GapToTimer : 0.0f;
	float PlannedUnifiedWidth = TimerCapsule.m_Visible ?
					    (TargetWidth + MainToTimerGap + TimerCapsule.m_BoxW + (PlannedStatusWidth > 0.0f ? (TimerToStatusGap + PlannedStatusWidth) : 0.0f)) :
					    (TargetWidth + (TargetWidth > 0.0f && PlannedStatusWidth > 0.0f ? TimerToStatusGap : 0.0f) + PlannedStatusWidth);
	if(DesiredBottomUnifiedWidth > PlannedUnifiedWidth)
	{
		const float ExtraWidth = DesiredBottomUnifiedWidth - PlannedUnifiedWidth;
		TargetWidth += ExtraWidth;
		if(TimerCapsule.m_Visible)
			TargetWidth = std::min(TargetWidth, MaxIslandWidth);
		MainToTimerGap = TargetWidth > 0.0f ? GapToTimer : 0.0f;
		PlannedUnifiedWidth = TimerCapsule.m_Visible ?
					      (TargetWidth + MainToTimerGap + TimerCapsule.m_BoxW + (PlannedStatusWidth > 0.0f ? (TimerToStatusGap + PlannedStatusWidth) : 0.0f)) :
					      (TargetWidth + (TargetWidth > 0.0f && PlannedStatusWidth > 0.0f ? TimerToStatusGap : 0.0f) + PlannedStatusWidth);
	}
	const float MaxTargetX = std::max(ScreenPadding, m_Width - ScreenPadding - PlannedUnifiedWidth);
	const float TargetX = TimerCapsule.m_Visible ?
				      QmHudMediaIslandAnchorTimer(m_Width * 0.5f, TimerCapsule.m_BoxW, TargetWidth, MainToTimerGap).m_MainX :
				      std::clamp(m_Width * 0.5f - PlannedUnifiedWidth * 0.5f, ScreenPadding, MaxTargetX);
	const float TargetHeight = VoteRows.m_TargetIslandHeight + TargetHeaderCornerInset;
	const float TitleAlphaTarget = TrackDetailsExpanded && TitleWidth > 0.0f ? 1.0f : 0.0f;
	const float TitleOffsetTarget = TrackDetailsExpanded ? 0.0f : QmHudMediaIslandScaled(4.0f);
	const float BottomAlphaTarget = ShowBottomRow ? 1.0f : 0.0f;
	const int MotionLevel = std::clamp(g_Config.m_QmUiMotionLevel, 0, 2);
	const bool FullTrackMotion = MotionLevel >= 2;
	const float TrackTextOffset = FullTrackMotion ? QmHudMediaIslandScaled(5.0f) : 0.0f;
	const float CoverEnterScale = FullTrackMotion ? 0.95f : 1.0f;
	const float CoverExitScale = FullTrackMotion ? 0.96f : 1.0f;
	SUiSpringConfig CapsuleSpring;
	CapsuleSpring.m_Stiffness = FullTrackMotion ? 430.0f : 520.0f;
	CapsuleSpring.m_Damping = FullTrackMotion ? 32.5f : 28.0f; // 减弱档由动画后端再乘 1.35。
	CapsuleSpring.m_RestEpsilon = 0.025f;
	CapsuleSpring.m_RestVelocity = 0.16f;
	SUiSpringConfig SatelliteSpring = CapsuleSpring;
	SatelliteSpring.m_Stiffness = FullTrackMotion ? 500.0f : 620.0f;
	SatelliteSpring.m_Damping = FullTrackMotion ? 39.0f : 54.0f;
	SatelliteSpring.m_RestEpsilon = 0.012f;
	SatelliteSpring.m_RestVelocity = 0.10f;
	const auto BuildContentSpring = [FullTrackMotion](bool Entering) {
		SUiSpringConfig Spring;
		Spring.m_Stiffness = FullTrackMotion ? 360.0f : 520.0f;
		Spring.m_Damping = FullTrackMotion ? 34.0f : 52.0f;
		Spring.m_RestEpsilon = 0.008f;
		Spring.m_RestVelocity = 0.08f;
		if(!Entering)
		{
			constexpr float ExitTimeScale = 0.34f;
			Spring.m_Stiffness /= ExitTimeScale * ExitTimeScale;
			Spring.m_Damping /= ExitTimeScale;
			Spring.m_RestVelocity /= ExitTimeScale;
		}
		return Spring;
	};
	SUiSpringConfig ContentSpring = BuildContentSpring(true);
	SUiSpringConfig ContentExitSpring = BuildContentSpring(false);
	const SUiSpringConfig TitleSpring = TitleAlphaTarget > 0.0f ? ContentSpring : ContentExitSpring;
	const SUiSpringConfig BottomSpring = BottomAlphaTarget > 0.0f ? ContentSpring : ContentExitSpring;
	SUiSpringConfig TrackSpring;
	TrackSpring.m_Stiffness = FullTrackMotion ? 520.0f : 650.0f;
	TrackSpring.m_Damping = FullTrackMotion ? 38.0f : 58.0f;
	TrackSpring.m_RestEpsilon = 0.008f;
	TrackSpring.m_RestVelocity = 0.10f;
	SUiSpringConfig TrackExitSpring = TrackSpring;
	{
		constexpr float ExitTimeScale = 0.42f;
		TrackExitSpring.m_Stiffness /= ExitTimeScale * ExitTimeScale;
		TrackExitSpring.m_Damping /= ExitTimeScale;
		TrackExitSpring.m_RestVelocity /= ExitTimeScale;
	}
	float EffectiveTargetX = TargetX;
	float EffectiveTargetWidth = TargetWidth;
	float EffectiveTargetHeight = TargetHeight;

	const uint64_t CapsuleNode = HudMediaIslandNodeKey("capsule");
	const uint64_t LogoNode = HudMediaIslandNodeKey("empty_left_logo");
	const float LogoTarget = LogoWidth > 0.0f ? 1.0f : 0.0f;
	const uint64_t TitleNode = HudMediaIslandNodeKey("title");
	const uint64_t BottomNode = HudMediaIslandNodeKey("bottom");
	const uint64_t CoverInNode = HudMediaIslandNodeKey("cover_in");
	const uint64_t CoverOutNode = HudMediaIslandNodeKey("cover_out");
	const uint64_t TrackTitleInNode = HudMediaIslandNodeKey("track_title_in");
	const uint64_t TrackTitleOutNode = HudMediaIslandNodeKey("track_title_out");
	const uint64_t TrackMetaInNode = HudMediaIslandNodeKey("track_meta_in");
	const uint64_t TrackMetaOutNode = HudMediaIslandNodeKey("track_meta_out");
	// 入场弹簧：掉落→展开两阶段（阶段语义保留，隐藏时回落、重现时继承速度）。
	const SHudMediaIslandEntranceSpringResult EntranceSprings = QmHudMediaIslandResolveEntranceSprings(
		AnimRuntime, HudMediaIslandNodeKey("entrance_drop"), HudMediaIslandNodeKey("entrance_expand"), true);
	// 胶囊挤压弹簧：展开/折叠时的 squeeze 形态（响应≈0.18s，ζ≈0.95）。
	SUiSpringConfig MorphSpring;
	MorphSpring.m_Stiffness = 1200.0f;
	MorphSpring.m_Damping = 66.0f;
	MorphSpring.m_RestEpsilon = 0.002f;
	MorphSpring.m_RestVelocity = 0.02f;
	const uint64_t MorphNode = HudMediaIslandNodeKey("capsule_morph");
	const uint64_t TimerSlotNode = HudMediaIslandNodeKey("timer_slot");
	const float TimerWidthTarget = TimerCapsule.m_Visible ? TimerCapsule.m_BoxW : 0.0f;
	const float TimerGapTarget = TimerCapsule.m_Visible ? MainToTimerGap : 0.0f;
	const uint64_t PanelExtraNode = HudMediaIslandNodeKey("panel_extra_half_width");
	const float TargetPanelMinWidth = std::min(MaxUnifiedWidth, IslandPanelWidth(SwapNeedsPanelWidth, AnimState.m_VoteActive, Vote.m_CompactProgress));
	const float TargetHalfPanelExtra = QmHudMediaIslandTargetHalfPanelExtra(TargetPanelMinWidth, PlannedUnifiedWidth);
	if(AnimState.m_SwapNeedsPanelWidth != SwapNeedsPanelWidth || AnimState.m_VoteWasActive != AnimState.m_VoteActive)
		AnimState.StartCapsuleMorph();
	AnimState.m_SwapNeedsPanelWidth = SwapNeedsPanelWidth;
	AnimState.m_VoteWasActive = AnimState.m_VoteActive;
	if(!AnimState.m_LayoutInitialized)
	{
		AnimState.m_TargetX = TargetX;
		AnimState.m_TargetWidth = TargetWidth;
		AnimState.m_TargetHeight = TargetHeight;
		AnimState.m_TargetTitleAlpha = TitleAlphaTarget;
		AnimState.m_TargetTitleOffset = TitleOffsetTarget;
		AnimState.m_TargetSpectatorAlpha = 0.0f;
		AnimState.m_TargetBottomAlpha = BottomAlphaTarget;
		SetUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::POS_X, TargetX);
		SetUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::WIDTH, TargetWidth);
		SetUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::HEIGHT, TargetHeight);
		SetUiPresentationStateValue(AnimRuntime, LogoNode, EUiAnimProperty::ALPHA, LogoTarget);
		SetUiPresentationStateValue(AnimRuntime, TimerSlotNode, EUiAnimProperty::WIDTH, TimerWidthTarget);
		SetUiPresentationStateValue(AnimRuntime, TimerSlotNode, EUiAnimProperty::POS_X, TimerGapTarget);
		SetUiPresentationStateValue(AnimRuntime, PanelExtraNode, EUiAnimProperty::WIDTH, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TitleNode, EUiAnimProperty::ALPHA, TitleAlphaTarget);
		SetUiPresentationStateValue(AnimRuntime, TitleNode, EUiAnimProperty::POS_X, TitleOffsetTarget);
		SetUiPresentationStateValue(AnimRuntime, BottomNode, EUiAnimProperty::ALPHA, BottomAlphaTarget);
		SetUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::ALPHA, 1.0f);
		SetUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::SCALE, 1.0f);
		SetUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::SCALE, 1.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::ALPHA, 1.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::POS_X, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::POS_X, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::ALPHA, 1.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::POS_X, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::POS_X, 0.0f);
		AnimState.m_LayoutInitialized = true;
	}

	const bool KeepCoverExit = TrackUpdate == EHudMediaIslandTrackUpdate::COVER_ARRIVED_DURING_FADE;
	if(AnimState.m_TrackTransitionNeedsNodeReset || TrackUpdate == EHudMediaIslandTrackUpdate::COVER_CHANGED || KeepCoverExit)
	{
		if(!KeepCoverExit)
		{
			const float CurrentCoverAlpha = AnimRuntime.GetValue(CoverInNode, EUiAnimProperty::ALPHA, 1.0f);
			const float CurrentCoverScale = AnimRuntime.GetValue(CoverInNode, EUiAnimProperty::SCALE, 1.0f);
			SetUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::ALPHA, CurrentCoverAlpha);
			SetUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::SCALE, CurrentCoverScale);
			AnimState.m_TargetCoverOutAlpha = CurrentCoverAlpha;
			AnimState.m_TargetCoverOutScale = CurrentCoverScale;
		}
		SetUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::SCALE, CoverEnterScale);
		AnimState.m_TargetCoverInAlpha = 0.0f;
		AnimState.m_TargetCoverInScale = CoverEnterScale;
	}

	if(AnimState.m_TrackTransitionNeedsNodeReset)
	{
		const float CurrentTitleAlpha = AnimRuntime.GetValue(TrackTitleInNode, EUiAnimProperty::ALPHA, 1.0f);
		const float CurrentTitleOffset = AnimRuntime.GetValue(TrackTitleInNode, EUiAnimProperty::POS_X, 0.0f);
		const float CurrentMetaAlpha = AnimRuntime.GetValue(TrackMetaInNode, EUiAnimProperty::ALPHA, 1.0f);
		const float CurrentMetaOffset = AnimRuntime.GetValue(TrackMetaInNode, EUiAnimProperty::POS_X, 0.0f);

		SetUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::ALPHA, CurrentTitleAlpha);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::POS_X, CurrentTitleOffset);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::ALPHA, CurrentMetaAlpha);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::POS_X, CurrentMetaOffset);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::POS_X, TrackTextOffset);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::ALPHA, 0.0f);
		SetUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::POS_X, TrackTextOffset);

		AnimState.m_TargetTrackTitleOutAlpha = CurrentTitleAlpha;
		AnimState.m_TargetTrackTitleOutOffset = CurrentTitleOffset;
		AnimState.m_TargetTrackMetaOutAlpha = CurrentMetaAlpha;
		AnimState.m_TargetTrackMetaOutOffset = CurrentMetaOffset;
		AnimState.m_TargetTrackTitleInAlpha = 0.0f;
		AnimState.m_TargetTrackTitleInOffset = TrackTextOffset;
		AnimState.m_TargetTrackMetaInAlpha = 0.0f;
		AnimState.m_TargetTrackMetaInOffset = TrackTextOffset;
		AnimState.m_TrackTransitionNeedsNodeReset = false;
	}

	if(MotionLevel <= 0)
	{
		AnimState.m_CapsuleMorphActive = false;
		AnimState.m_CapsuleMorphNeedsCapture = false;
	}
	else if(AnimState.m_CapsuleMorphActive)
	{
		if(AnimState.m_CapsuleMorphNeedsCapture)
		{
			AnimState.m_CapsuleMorphFromX = AnimRuntime.GetValue(CapsuleNode, EUiAnimProperty::POS_X, AnimState.m_TargetX);
			AnimState.m_CapsuleMorphFromWidth = std::max(0.0f, AnimRuntime.GetValue(CapsuleNode, EUiAnimProperty::WIDTH, AnimState.m_TargetWidth));
			AnimState.m_CapsuleMorphFromHeight = std::max(0.0f, AnimRuntime.GetValue(CapsuleNode, EUiAnimProperty::HEIGHT, AnimState.m_TargetHeight));
			if(AnimState.m_CapsuleMorphFromWidth <= 0.01f)
				AnimState.m_CapsuleMorphFromWidth = TargetWidth;
			if(AnimState.m_CapsuleMorphFromHeight <= 0.01f)
				AnimState.m_CapsuleMorphFromHeight = TargetHeight;
			AnimState.m_CapsuleMorphNeedsCapture = false;
			// 新一次挤压从头开始：把 morph 弹簧进度瞬移到 0（目标仍为 1，弹簧重新起跳）。
			SetUiPresentationStateValue(AnimRuntime, MorphNode, EUiAnimProperty::ALPHA, 0.0f);
		}
	}

	// 挤压弹簧：morph 意图开启时目标 1，SqueezeAmount = 1 - MorphProgress 平滑衰减挤压量；
	// 弹簧落定后本次 morph 结束，目标回落 0（下次 morph 由 capture 重新从 0 起跳）。
	const float MorphTarget = AnimState.m_CapsuleMorphActive ? 1.0f : 0.0f;
	const float MorphProgress = ResolveUiPresentationStateValue(AnimRuntime, MorphNode, EUiAnimProperty::ALPHA, MorphTarget, MorphSpring, 3, 0.001f);
	if(AnimState.m_CapsuleMorphActive)
	{
		if(FullTrackMotion && MorphProgress < 1.0f)
		{
			const float FromCenterX = AnimState.m_CapsuleMorphFromX + AnimState.m_CapsuleMorphFromWidth * 0.5f;
			QmHudMediaIslandApplyCapsuleSqueeze(FromCenterX, AnimState.m_CapsuleMorphFromWidth, AnimState.m_CapsuleMorphFromHeight, 1.0f - MorphProgress, BaseIslandHeight, PaddingX, ScreenPadding, m_Width, EffectiveTargetX, EffectiveTargetWidth, EffectiveTargetHeight);
			// 挤压释放的同时向新布局展开，避免等到挤压结束才开始追赶面板高度。
			EffectiveTargetX = mix(EffectiveTargetX, TargetX, MorphProgress);
			EffectiveTargetWidth = mix(EffectiveTargetWidth, TargetWidth, MorphProgress);
			EffectiveTargetHeight = mix(EffectiveTargetHeight, TargetHeight, MorphProgress);
		}
		else if(MorphProgress >= 1.0f - 0.001f)
		{
			AnimState.m_CapsuleMorphActive = false;
		}
	}

	if(TimerCapsule.m_Visible)
		EffectiveTargetX = QmHudMediaIslandAnchorTimer(m_Width * 0.5f, TimerCapsule.m_BoxW, EffectiveTargetWidth, MainToTimerGap).m_MainX;
	AnimState.m_TargetX = EffectiveTargetX;
	AnimState.m_TargetWidth = EffectiveTargetWidth;
	AnimState.m_TargetHeight = EffectiveTargetHeight;
	AnimState.m_TargetTitleAlpha = TitleAlphaTarget;
	AnimState.m_TargetTitleOffset = TitleOffsetTarget;
	AnimState.m_TargetSpectatorAlpha = 0.0f;
	AnimState.m_TargetBottomAlpha = BottomAlphaTarget;
	AnimState.m_TargetCoverInAlpha = 1.0f;
	AnimState.m_TargetCoverOutAlpha = 0.0f;
	AnimState.m_TargetCoverInScale = 1.0f;
	AnimState.m_TargetCoverOutScale = CoverExitScale;
	AnimState.m_TargetTrackTitleInAlpha = 1.0f;
	AnimState.m_TargetTrackTitleOutAlpha = 0.0f;
	AnimState.m_TargetTrackTitleInOffset = 0.0f;
	AnimState.m_TargetTrackTitleOutOffset = -TrackTextOffset;
	AnimState.m_TargetTrackMetaInAlpha = 1.0f;
	AnimState.m_TargetTrackMetaOutAlpha = 0.0f;
	AnimState.m_TargetTrackMetaInOffset = 0.0f;
	AnimState.m_TargetTrackMetaOutOffset = -TrackTextOffset;

	float IslandWidth = ResolveUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::WIDTH, AnimState.m_TargetWidth, CapsuleSpring, 3, 0.01f);
	const float HalfPanelExtra = ResolveUiPresentationStateValue(AnimRuntime, PanelExtraNode, EUiAnimProperty::WIDTH, TargetHalfPanelExtra, CapsuleSpring, 3, 0.001f);
	float AnimatedIslandHeight = ResolveUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::HEIGHT, AnimState.m_TargetHeight, CapsuleSpring, 3, 0.01f);
	float IslandX = ResolveUiPresentationStateValue(AnimRuntime, CapsuleNode, EUiAnimProperty::POS_X, AnimState.m_TargetX, CapsuleSpring, 3, 0.01f);
	const float TimerWidth = ResolveUiPresentationStateValue(AnimRuntime, TimerSlotNode, EUiAnimProperty::WIDTH, TimerWidthTarget, CapsuleSpring, 3, 0.01f);
	const float TimerGap = ResolveUiPresentationStateValue(AnimRuntime, TimerSlotNode, EUiAnimProperty::POS_X, TimerGapTarget, CapsuleSpring, 3, 0.01f);
	const float TimerBoxX = IslandX + IslandWidth + TimerGap;
	const float TimerBoxRight = TimerBoxX + TimerWidth;
	const float LogoAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, LogoNode, EUiAnimProperty::ALPHA, LogoTarget, ContentSpring, 2, 0.004f), 0.0f, 1.0f);
	const float TitleAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, TitleNode, EUiAnimProperty::ALPHA, AnimState.m_TargetTitleAlpha, TitleSpring, 2, 0.004f), 0.0f, 1.0f);
	const float TitleOffset = ResolveUiPresentationStateValue(AnimRuntime, TitleNode, EUiAnimProperty::POS_X, AnimState.m_TargetTitleOffset, TitleSpring, 2, 0.01f);
	const float BottomAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, BottomNode, EUiAnimProperty::ALPHA, AnimState.m_TargetBottomAlpha, BottomSpring, 2, 0.004f), 0.0f, 1.0f);
	const float CoverInAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::ALPHA, AnimState.m_TargetCoverInAlpha, TrackSpring, 2, 0.003f), 0.0f, 1.0f);
	const float CoverOutAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::ALPHA, AnimState.m_TargetCoverOutAlpha, TrackExitSpring, 2, 0.003f), 0.0f, 1.0f);
	const float CoverInScale = ResolveUiPresentationStateValue(AnimRuntime, CoverInNode, EUiAnimProperty::SCALE, AnimState.m_TargetCoverInScale, TrackSpring, 2, 0.004f);
	const float CoverOutScale = ResolveUiPresentationStateValue(AnimRuntime, CoverOutNode, EUiAnimProperty::SCALE, AnimState.m_TargetCoverOutScale, TrackExitSpring, 2, 0.004f);
	const float TrackTitleInAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::ALPHA, AnimState.m_TargetTrackTitleInAlpha, TrackSpring, 2, 0.003f), 0.0f, 1.0f);
	const float TrackTitleOutAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::ALPHA, AnimState.m_TargetTrackTitleOutAlpha, TrackExitSpring, 2, 0.003f), 0.0f, 1.0f);
	const float TrackTitleInOffset = ResolveUiPresentationStateValue(AnimRuntime, TrackTitleInNode, EUiAnimProperty::POS_X, AnimState.m_TargetTrackTitleInOffset, TrackSpring, 2, 0.01f);
	const float TrackTitleOutOffset = ResolveUiPresentationStateValue(AnimRuntime, TrackTitleOutNode, EUiAnimProperty::POS_X, AnimState.m_TargetTrackTitleOutOffset, TrackExitSpring, 2, 0.01f);
	const float TrackMetaInAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::ALPHA, AnimState.m_TargetTrackMetaInAlpha, TrackSpring, 2, 0.003f), 0.0f, 1.0f);
	const float TrackMetaOutAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::ALPHA, AnimState.m_TargetTrackMetaOutAlpha, TrackExitSpring, 2, 0.003f), 0.0f, 1.0f);
	const float TrackMetaInOffset = ResolveUiPresentationStateValue(AnimRuntime, TrackMetaInNode, EUiAnimProperty::POS_X, AnimState.m_TargetTrackMetaInOffset, TrackSpring, 2, 0.01f);
	const float TrackMetaOutOffset = ResolveUiPresentationStateValue(AnimRuntime, TrackMetaOutNode, EUiAnimProperty::POS_X, AnimState.m_TargetTrackMetaOutOffset, TrackExitSpring, 2, 0.01f);
	AnimState.m_OldTrackExitProgress = 1.0f - CoverOutAlpha;
	AnimState.m_NewTrackEnterProgress = CoverInAlpha;
	if(AnimState.m_TrackTransitionActive && CoverOutAlpha <= 0.01f && TrackTitleOutAlpha <= 0.01f && CoverInAlpha >= 0.99f && TrackTitleInAlpha >= 0.99f)
	{
		AnimState.m_TrackTransitionActive = false;
		AnimState.m_OutgoingTrack.Reset();
		AnimState.m_OldTrackExitProgress = 1.0f;
		AnimState.m_NewTrackEnterProgress = 1.0f;
	}

	const float TargetStatusWidth = PlannedStatusWidth;
	const float TargetStatusAlpha = (ShowInfoStack || ShowRecordingStatus) ? 1.0f : 0.0f;
	// 单行 ↔ 两行的混合目标：行数变化时字号、行位置、次行透明度一起过渡，
	// 录像状态的出现与消失因此是滑入/淡出而不是一帧换版。
	const float TargetStackBlend = StackHasTwoRows ? 1.0f : 0.0f;

	const uint64_t StatusBoxNode = HudRecordingStatusNodeKey("box");
	const uint64_t StackBlendNode = HudRecordingStatusNodeKey("stack");
	if(!m_RecordingStatusAnimState.m_Initialized)
	{
		m_RecordingStatusAnimState.m_TargetWidth = TargetStatusWidth;
		m_RecordingStatusAnimState.m_TargetAlpha = TargetStatusAlpha;
		m_RecordingStatusAnimState.m_TargetStackBlend = TargetStackBlend;
		SetUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::WIDTH, TargetStatusWidth);
		SetUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::ALPHA, TargetStatusAlpha);
		SetUiPresentationStateValue(AnimRuntime, StackBlendNode, EUiAnimProperty::ALPHA, TargetStackBlend);
		m_RecordingStatusAnimState.m_Initialized = true;
	}

	m_RecordingStatusAnimState.m_TargetWidth = TargetStatusWidth;
	m_RecordingStatusAnimState.m_TargetAlpha = TargetStatusAlpha;
	m_RecordingStatusAnimState.m_TargetStackBlend = TargetStackBlend;
	const SUiSpringConfig StatusSpring = TargetStatusAlpha > 0.0f ? ContentSpring : ContentExitSpring;
	const SUiSpringConfig StackBlendSpring = TargetStackBlend > 0.0f ? ContentSpring : ContentExitSpring;
	const float StatusWidth = ResolveUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::WIDTH, m_RecordingStatusAnimState.m_TargetWidth, StatusSpring, 2, 0.01f);
	const float StatusAlpha = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, StatusBoxNode, EUiAnimProperty::ALPHA, m_RecordingStatusAnimState.m_TargetAlpha, StatusSpring, 2, 0.004f), 0.0f, 1.0f);
	const float StackBlend = std::clamp(ResolveUiPresentationStateValue(AnimRuntime, StackBlendNode, EUiAnimProperty::ALPHA, m_RecordingStatusAnimState.m_TargetStackBlend, StackBlendSpring, 2, 0.004f), 0.0f, 1.0f);
	const bool RenderStatusSection = StatusWidth > 1.0f && StatusAlpha > 0.01f;

	const float StatusAnchorRight = TimerBoxRight;
	const float StatusSectionGap = QmHudMediaIslandAnimatedStatusGap(TimerToStatusGap, StatusAlpha, TimerWidth > 0.01f || IslandWidth > 0.01f);
	const float BaseUnifiedRight = StatusAnchorRight + StatusSectionGap + StatusWidth;
	const float BaseUnifiedWidth = std::max(IslandWidth, BaseUnifiedRight - IslandX);
	IslandX -= HalfPanelExtra;
	IslandWidth += HalfPanelExtra;
	const float StatusSectionX = StatusAnchorRight + StatusSectionGap + HalfPanelExtra;
	const float UnifiedRight = BaseUnifiedRight + HalfPanelExtra;
	const float UnifiedWidth = BaseUnifiedWidth + HalfPanelExtra * 2.0f;

	const float Radius = BaseRadius;
	const float SurfaceRadius = QmHudMediaIslandExpandedRadius(Radius, ExpandedRadius, BaseIslandHeight, AnimatedIslandHeight);
	const float HeaderCornerInset = QmHudMediaIslandHeaderCornerInset(Radius, SurfaceRadius, HasHeaderRow);
	const float HeaderY = IslandY + HeaderCornerInset;
	const float LeftPaddingX = PaddingX + HeaderCornerInset;
	const float RightPaddingX = (TimerCapsule.m_Visible || RenderStatusSection) ? PaddingX : LeftPaddingX;
	const float CoverX = IslandX + LeftPaddingX;
	const float CoverY = HeaderY + (BaseIslandHeight - CoverSize) * 0.5f;
	const vec2 CoverCenter(CoverX + CoverSize * 0.5f, CoverY + CoverSize * 0.5f);
	const float CoverRadius = CoverSize * 0.5f;
	const auto RightMeta = QmHudMediaIslandRightMetaLayout(IslandX, IslandWidth, RightPaddingX, Gap, ShowWaveform, WaveformSlotWidth, ShowTeam, TeamWidth);
	const float MetaY = HeaderY + (BaseIslandHeight - MetaFontSize) * 0.5f - QmHudMediaIslandScaled(0.5f);
	const float LeftDividerX = TimerBoxX - GapToTimer * 0.5f;
	const float TitleBaseX = CoverX + CoverSize + Gap;
	const float TitleX = TitleBaseX + TitleOffset;
	const float TitleAvailableWidth = std::max(0.0f, RightMeta.m_TitleRight - TitleX);
	const float TitleY = HeaderY + (BaseIslandHeight - TitleFontSize) * 0.5f - QmHudMediaIslandScaled(0.5f);

	const float SatelliteRadius = Radius;
	const float SatelliteDiameter = SatelliteRadius * 2.0f;
	constexpr float SatelliteItemGap = QmHudMediaIslandScaled(2.0f);
	constexpr float SatelliteRestGap = QmHudMediaIslandScaled(3.0f);
	const float SatelliteRingRadius = SatelliteRadius * MEDIA_ISLAND_SATELLITE_RING_RADIUS_SCALE;
	const float SatelliteRingThickness = std::max(QmHudMediaIslandScaled(1.25f), SatelliteRadius * MEDIA_ISLAND_SATELLITE_RING_THICKNESS_SCALE);
	const float SatelliteIconSize = SatelliteRadius * 0.94f;
	const float SatelliteCenterY = HeaderY + BaseIslandHeight * 0.5f;

	std::array<SHudMediaIslandAnimState::SSatelliteItem *, SHudMediaIslandAnimState::SATELLITE_MAX_ITEMS> aActiveSatelliteItems{};
	std::array<float, SHudMediaIslandAnimState::SATELLITE_MAX_ITEMS> aActiveSatelliteTargetWidths{};
	std::array<float, SHudMediaIslandAnimState::SATELLITE_MAX_ITEMS> aActiveSatelliteTargetCenters{};
	int ActiveSatelliteCount = 0;
	for(int i = 0; i < CountdownInputCount; ++i)
	{
		for(auto &Item : AnimState.m_aSatelliteItems)
		{
			if(Item.m_Used && Item.m_Active && Item.m_Type == aCountdownInputs[i].m_Type && Item.m_Id == aCountdownInputs[i].m_Id)
			{
				aActiveSatelliteItems[ActiveSatelliteCount++] = &Item;
				break;
			}
		}
	}

	float LogicalSatelliteWidth = 0.0f;
	for(int i = 0; i < ActiveSatelliteCount; ++i)
	{
		aActiveSatelliteTargetWidths[i] = SatelliteDiameter;
		LogicalSatelliteWidth += aActiveSatelliteTargetWidths[i];
	}
	if(ActiveSatelliteCount > 1)
		LogicalSatelliteWidth += SatelliteItemGap * (ActiveSatelliteCount - 1);
	const float TargetSatelliteX = ActiveSatelliteCount > 0 ? IslandX - SatelliteRestGap - LogicalSatelliteWidth : IslandX;
	float SatelliteCursorX = TargetSatelliteX;
	for(int i = 0; i < ActiveSatelliteCount; ++i)
	{
		aActiveSatelliteTargetCenters[i] = SatelliteCursorX + aActiveSatelliteTargetWidths[i] * 0.5f;
		SatelliteCursorX += aActiveSatelliteTargetWidths[i] + SatelliteItemGap;
	}
	AnimState.m_TargetSatelliteX = TargetSatelliteX;
	AnimState.m_TargetSatelliteWidth = LogicalSatelliteWidth;
	AnimState.m_TargetSatelliteAlpha = ActiveSatelliteCount > 0 ? 1.0f : 0.0f;

	struct SSatelliteRenderItem
	{
		EHudMediaIslandCountdownType m_Type = EHudMediaIslandCountdownType::SWAP;
		vec2 m_Center{};
		vec2 m_Radii{};
		float m_SmoothUnion = 0.0f;
		float m_ContentAlpha = 0.0f;
		float m_ContentScale = 1.0f;
		float m_Progress = 0.0f;
		bool m_Completed = false;
		bool m_SwapOutgoing = false;
	};
	static_assert(SHudMediaIslandAnimState::SATELLITE_MAX_ITEMS == QmHudMediaIslandSdfMaxItems);
	std::array<SSatelliteRenderItem, SHudMediaIslandAnimState::SATELLITE_MAX_ITEMS> aSatelliteRenderItems{};
	int SatelliteRenderItemCount = 0;
	float LeftShellVelocity = 0.0f;
	const bool CountdownUsesTimer = TimerCapsule.m_Visible && !HasMediaState && !ShowTeam;
	for(auto &Item : AnimState.m_aSatelliteItems)
	{
		if(!Item.m_Used)
			continue;

		int ActiveIndex = -1;
		for(int i = 0; i < ActiveSatelliteCount; ++i)
		{
			if(aActiveSatelliteItems[i] == &Item)
			{
				ActiveIndex = i;
				break;
			}
		}
		const bool Active = Item.m_Active && ActiveIndex >= 0;
		QmHudAdvanceMediaIslandLiquidProgress(Item.m_LiquidSpring, Item.m_LiquidLastTick, Now, Active, MotionLevel > 0);
		const SHudMediaIslandBlobPose BlobPose = QmHudMediaIslandBlobPose(Item.m_LiquidSpring);
		// 多颗副岛共享一次外壳响应，最终由软体状态限制幅度。
		LeftShellVelocity += BlobPose.m_Velocity;
		if(!Active && QmHudMediaIslandBlobProgress(Item.m_LiquidSpring) <= 0.0f)
		{
			Item.Reset();
			continue;
		}

		float FinalCenterX = Item.m_LiquidOriginCenterX;
		float FinalWidth = Item.m_LiquidOriginWidth;
		if(Active)
		{
			const float TargetCenterX = aActiveSatelliteTargetCenters[ActiveIndex];
			const float SatelliteWidth = aActiveSatelliteTargetWidths[ActiveIndex];
			const uint64_t ItemNode = HudMediaIslandSatelliteNodeKey(Item.m_Type, Item.m_Id);
			if(!Item.m_NodeInitialized)
			{
				SetUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::POS_X, TargetCenterX);
				SetUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::WIDTH, SatelliteWidth);
				Item.m_NodeInitialized = true;
			}
			if(MotionLevel <= 0)
			{
				SetUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::POS_X, TargetCenterX);
				SetUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::WIDTH, SatelliteWidth);
			}
			FinalCenterX = ResolveUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::POS_X, TargetCenterX, SatelliteSpring, 3, 0.004f);
			FinalWidth = ResolveUiPresentationStateValue(AnimRuntime, ItemNode, EUiAnimProperty::WIDTH, SatelliteWidth, SatelliteSpring, 3, 0.01f);
			Item.m_LiquidOriginCenterX = FinalCenterX;
			Item.m_LiquidOriginWidth = FinalWidth;
		}
		if(FinalCenterX == 0.0f)
			FinalCenterX = IslandX - SatelliteRestGap - SatelliteRadius;
		if(FinalWidth <= 0.0f)
			FinalWidth = SatelliteDiameter;

		const SHudMediaIslandSdfItem BlobItem = QmHudMediaIslandLeftBlobItem(
			IslandX, SatelliteCenterY, SatelliteRadius, FinalCenterX, FinalWidth, BlobPose, CountdownUsesTimer);

		SSatelliteRenderItem &RenderItem = aSatelliteRenderItems[SatelliteRenderItemCount++];
		RenderItem.m_Type = Item.m_Type;
		RenderItem.m_Center = BlobItem.m_Center;
		RenderItem.m_Radii = BlobItem.m_Radii;
		RenderItem.m_SmoothUnion = BlobItem.m_SmoothUnion;
		RenderItem.m_ContentAlpha = BlobItem.m_ContentAlpha;
		RenderItem.m_ContentScale = BlobItem.m_ContentScale;
		RenderItem.m_Progress = Item.m_Progress;
		RenderItem.m_Completed = Item.m_Completed;
		RenderItem.m_SwapOutgoing = Item.m_SwapOutgoing;
	}

	float SatelliteVisibleLeft = IslandX;
	for(int i = 0; i < SatelliteRenderItemCount; ++i)
	{
		const SSatelliteRenderItem &Item = aSatelliteRenderItems[i];
		SatelliteVisibleLeft = std::min(SatelliteVisibleLeft, Item.m_Center.x - Item.m_Radii.x - QmHudMediaIslandScaled(1.0f));
	}
	const unsigned int PrevFlags = TextRender()->GetRenderFlags();
	const ColorRGBA PrevTextColor = TextRender()->GetTextColor();
	const ColorRGBA PrevOutlineColor = TextRender()->GetTextOutlineColor();
	const bool SubpixelText = EntranceSprings.m_DropProgress != 1.0f || EntranceSprings.m_ExpandProgress != 1.0f ||
				  AnimRuntime.HasActiveAnimation(CapsuleNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(CapsuleNode, EUiAnimProperty::WIDTH) ||
				  AnimRuntime.HasActiveAnimation(CapsuleNode, EUiAnimProperty::HEIGHT) ||
				  AnimRuntime.HasActiveAnimation(PanelExtraNode, EUiAnimProperty::WIDTH) ||
				  AnimRuntime.HasActiveAnimation(TimerSlotNode, EUiAnimProperty::WIDTH) ||
				  AnimRuntime.HasActiveAnimation(TimerSlotNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(StatusBoxNode, EUiAnimProperty::WIDTH) ||
				  AnimRuntime.HasActiveAnimation(TitleNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(TrackTitleInNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(TrackTitleOutNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(TrackMetaInNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(TrackMetaOutNode, EUiAnimProperty::POS_X) ||
				  AnimRuntime.HasActiveAnimation(StackBlendNode, EUiAnimProperty::ALPHA);
	TextRender()->SetRenderFlags(SubpixelText ? TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT : 0);

	// 将玩家保存的 HUD 原点固定在布局目标中心，避免编辑器平移抵消胶囊的位置弹簧。
	const CUIRect EditorAnchorRect = TimerCapsule.m_Visible ?
						 CUIRect{m_Width * 0.5f - TimerCapsule.m_BoxW * 0.5f, IslandY, TimerCapsule.m_BoxW, AnimatedIslandHeight} :
						 CUIRect{TargetX, IslandY, PlannedUnifiedWidth, AnimatedIslandHeight};
	const CUIRect EditorTransformRect = QmHudMediaIslandEditorTransformRect(EditorAnchorRect);
	float FinishHudScale = 1.0f;
	if(RenderFinish)
	{
		const auto Preview = GameClient()->m_HudEditor.PreviewTransform(EHudEditorElement::MediaIsland, EditorTransformRect);
		FinishHudScale = Preview.m_TargetRect.w / EditorTransformRect.w;
	}
	const float FinishShadowPadding = std::max(m_Width / std::max(1, Graphics()->ScreenWidth()),
						  m_Height / std::max(1, Graphics()->ScreenHeight())) *
					  MEDIA_ISLAND_OUTER_SHADOW_PIXELS;
	CUIRect FinishTargetRect = qm_finish_summary::ExpandedRect(m_Width, m_Height,
		IslandY, FinishHudScale, FinishShadowPadding);
	FinishTargetRect.x = IslandX + UnifiedWidth * 0.5f - FinishTargetRect.w * 0.5f;
	const SHudMediaIslandBlobPose SpectatorBlobPose = QmHudMediaIslandBlobPose(AnimState.m_SpectatorLiquidSpring);
	const SHudMediaIslandSpectatorIconPose SpectatorIconPose = QmHudMediaIslandSpectatorIconPose(AnimState.m_SpectatorIconProgress);
	const SHudMediaIslandLiquidCapsule SpectatorLiquidCapsule = QmHudMediaIslandRightBlobCapsule(
		UnifiedRight,
		SatelliteCenterY,
		Radius,
		SpectatorSatelliteWidth,
		SpectatorSatelliteRestGap,
		SpectatorBlobPose);
	const float SpectatorVisibleRight = SpectatorLiquidCapsule.m_Rect.x + SpectatorLiquidCapsule.m_Rect.w + QmHudMediaIslandScaled(1.0f);
	const float EditorVisibleRight = std::max(UnifiedRight, SpectatorVisibleRight);
	// 整组可见范围用于命中，定位单独使用时间中心，越界内容不再参与平移约束。
	CUIRect EditorVisibleRect = {SatelliteVisibleLeft, IslandY, EditorVisibleRight - SatelliteVisibleLeft, AnimatedIslandHeight};
	if(RenderFinish)
	{
		const float Left = std::min(EditorVisibleRect.x, FinishTargetRect.x);
		const float Right = std::max(EditorVisibleRect.x + EditorVisibleRect.w, FinishTargetRect.x + FinishTargetRect.w);
		EditorVisibleRect.x = Left;
		EditorVisibleRect.w = Right - Left;
		EditorVisibleRect.h = std::max(EditorVisibleRect.h, FinishTargetRect.y + FinishTargetRect.h - IslandY);
	}
	const bool RenderLeftSection = ShowCover || LeftPlan.HasNonMediaLeftContent() || ShowWaveform || LogoWidth > 0.0f;
	const bool ShowTimerSecondaryLine = Checkpoint > 0;
	const SHudMediaIslandTimerRowLayout TimerRows = QmHudMediaIslandTimerRows(TimerCapsule.m_BoxY + HeaderCornerInset, TimerCapsule.m_BoxH, ShowTimerSecondaryLine);
	const float TimerRaceFontSize = std::min(TimerCapsule.m_FontSize, TimerRows.m_RaceH);
	const float TimerRaceTextWidth = TextRender()->TextWidth(TimerRaceFontSize, TimerCapsule.m_aText);
	const float TimerTextX = TimerBoxX + (TimerWidth - TimerRaceTextWidth) * 0.5f;
	const float TimerRaceTextY = TimerRows.m_RaceY + (TimerRows.m_RaceH - TimerRaceFontSize) * 0.5f;
	const float CheckpointFontSize = std::min(TimerCapsule.m_FontSize * 0.40f, TimerRows.m_CheckpointH);
	const float CheckpointTextY = TimerRows.m_CheckpointY + (TimerRows.m_CheckpointH - CheckpointFontSize) * 0.5f - QmHudMediaIslandScaled(0.5f);
	ColorRGBA IslandBackgroundColor = ResolveConfiguredHudIslandBackground();
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::MediaIsland, EditorTransformRect, EditorVisibleRect, QmHudEditor::EHorizontalPlacement::TransformOrigin);
	m_MediaIslandLastVisibleRect = HudEditorScope.m_VisibleRect;
	m_MediaIslandLastVisibleRectValid = true;

	float TransformedScreenX0, TransformedScreenY0, TransformedScreenX1, TransformedScreenY1;
	Graphics()->GetScreen(&TransformedScreenX0, &TransformedScreenY0, &TransformedScreenX1, &TransformedScreenY1);
	const CUIRect TargetMainIslandSdfRect = {IslandX, IslandY, UnifiedWidth, AnimatedIslandHeight};
	const SHudMediaIslandEntrancePose EntrancePose = QmHudMediaIslandEntrancePose(TargetMainIslandSdfRect, SurfaceRadius, IslandBackgroundColor, EntranceSprings.m_ExpandProgress, EntranceSprings.m_DropProgress, TransformedScreenY0);
	const float BaseEntranceContentAlpha = EntrancePose.m_ContentAlpha;
	const CUIRect MainIslandSdfRect = EntrancePose.m_Rect;
	const float SoftBodyDelta = AnimState.m_SoftBodyLastTick != 0 ? (Now - AnimState.m_SoftBodyLastTick) / static_cast<float>(time_freq()) : 0.0f;
	AnimState.m_SoftBodyLastTick = Now;
	const CHudIslandSoftBody::SPose ShellPose = AnimState.m_SoftBody.Update(
		SoftBodyDelta, vec2(MainIslandSdfRect.w, MainIslandSdfRect.h), LeftShellVelocity, SpectatorBlobPose.m_Velocity, MotionLevel);
	// HUD 编辑器的屏幕映射确定后，再限制原位结算卡的最终落点。
	FinishTargetRect.x = std::clamp(FinishTargetRect.x, TransformedScreenX0 + FinishShadowPadding,
		std::max(TransformedScreenX0 + FinishShadowPadding, TransformedScreenX1 - FinishShadowPadding - FinishTargetRect.w));
	CUIRect RestShell = ShellPose.ShellRect(MainIslandSdfRect);
	const float Breath = AnimState.m_IdleEgg.ShellScaleOffset();
	RestShell.x -= RestShell.w * Breath * 0.5f;
	RestShell.w *= 1.0f + Breath;
	RestShell.h *= 1.0f + Breath;
	const bool FinishOpening = ShowFinish && EntranceSprings.m_DropProgress >= 0.985f;
	const qm_finish_summary::SMorphPose FinishMorphPose = AnimState.m_FinishSummaryMorph.Update(
		RenderFinish ? FinishId : 0,
		Now / static_cast<double>(time_freq()),
		FinishOpening,
		RestShell,
		EntrancePose.m_Radius,
		FinishTargetRect,
		MotionLevel);
	const bool RenderFinishActive = pFinishSnapshot && FinishMorphPose.m_Active;
	AnimState.m_FinishSummaryProgress = RenderFinishActive ? 1.0f : 0.0f;
	vec2 FinishVelocity{};
	const int FinishClientId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(RenderFinishActive && FinishClientId >= 0 && FinishClientId < MAX_CLIENTS && !GameClient()->m_Snap.m_SpecInfo.m_Active &&
		GameClient()->m_Snap.m_aCharacters[FinishClientId].m_Active)
	{
		if(GameClient()->m_aClients[FinishClientId].m_IsPredictedLocal)
		{
			const auto &Player = GameClient()->m_aClients[FinishClientId];
			FinishVelocity = Player.m_Predicted.m_Pos - Player.m_PrevPredicted.m_Pos;
		}
		else
		{
			const auto &Character = GameClient()->m_Snap.m_aCharacters[FinishClientId];
			const int64_t Ticks = std::max<int64_t>(1, qm_race_timing::TickDifference(Client()->GameTick(g_Config.m_ClDummy), Client()->PrevGameTick(g_Config.m_ClDummy)));
			const float DeltaX = static_cast<float>(static_cast<int64_t>(Character.m_Cur.m_X) - Character.m_Prev.m_X);
			const float DeltaY = static_cast<float>(static_cast<int64_t>(Character.m_Cur.m_Y) - Character.m_Prev.m_Y);
			FinishVelocity = vec2(DeltaX, DeltaY) / static_cast<float>(Ticks);
		}
	}
	AnimState.m_FinishSummaryMotion.Update(RenderFinishActive ? pFinishSnapshot->m_Id : 0,
		Now / static_cast<double>(time_freq()), ShowFinish, FinishMorphPose.m_TiltBlend, FinishVelocity, MotionLevel);
	const bool UseFinish3DSurface = RenderFinishActive && Graphics()->IsRenderTargetSupported() && FinishMorphPose.m_HeightReached &&
					(!FinishMorphPose.m_Closing || FinishMorphPose.m_TiltBlend > 0.001f || FinishMorphPose.m_CardContentAlpha > 0.001f);
	const bool FinishFullyExpanded = ShowFinish && FinishMorphPose.m_HeightReached &&
					 EntranceSprings.m_ExpandProgress >= 0.999f && EntranceSprings.m_DropProgress >= 0.999f;
	// 通关结算原位变形前先清空主岛普通元素与两侧卫星。
	float EntranceContentAlpha = BaseEntranceContentAlpha * FinishMorphPose.m_IslandContentAlpha;
	m_LyricsIslandAnchor = QmLyricsHudAnchor(RenderFinishActive ? FinishMorphPose.m_Rect : MainIslandSdfRect, EditorTransformRect, HudEditorScope.m_TargetRect);
	m_LyricsIslandAnchorValid = true;
	TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * EntranceContentAlpha);
	const float SpectatorCenterX = SpectatorLiquidCapsule.m_Rect.x + SpectatorLiquidCapsule.m_Rect.w * 0.5f;
	const float SpectatorCenterY = SpectatorLiquidCapsule.m_Rect.y + SpectatorLiquidCapsule.m_Rect.h * 0.5f;
	const SHudMediaIslandSdfCapsule SpectatorSdfCapsule = {
		{SpectatorCenterX - SpectatorLiquidCapsule.m_Rect.w * EntranceContentAlpha * 0.5f,
			SpectatorCenterY - SpectatorLiquidCapsule.m_Rect.h * EntranceContentAlpha * 0.5f,
			SpectatorLiquidCapsule.m_Rect.w * EntranceContentAlpha,
			SpectatorLiquidCapsule.m_Rect.h * EntranceContentAlpha},
		SpectatorLiquidCapsule.m_Radius * EntranceContentAlpha,
		SpectatorLiquidCapsule.m_SmoothUnion * EntranceContentAlpha};
	SHudMediaIslandSdfRenderState CurrentSdfState;
	for(int i = 0; i < SatelliteRenderItemCount; ++i)
	{
		const SSatelliteRenderItem &Item = aSatelliteRenderItems[i];
		SHudMediaIslandSdfItem &SdfItem = CurrentSdfState.m_Items[i];
		SdfItem.m_Center = Item.m_Center;
		SdfItem.m_Radii = Item.m_Radii * EntranceContentAlpha;
		SdfItem.m_SmoothUnion = Item.m_SmoothUnion * EntranceContentAlpha;
		SdfItem.m_ContentAlpha = Item.m_ContentAlpha * EntranceContentAlpha;
		SdfItem.m_ContentScale = Item.m_ContentScale * EntranceContentAlpha;
		SdfItem.m_CountdownProgress = Item.m_Progress;
		SdfItem.m_RingColor = MediaIslandCountdownColor(Item.m_Type);
	}

	const float ScreenPixelSize = std::max(
		(TransformedScreenX1 - TransformedScreenX0) / std::max(1, Graphics()->ScreenWidth()),
		(TransformedScreenY1 - TransformedScreenY0) / std::max(1, Graphics()->ScreenHeight()));
	CurrentSdfState.m_MainRect = RenderFinishActive ? FinishMorphPose.m_Rect : RestShell;
	const float DripRipple = AnimState.m_IdleEgg.Kind() == CQmIslandIdleEasterEgg::EKind::LIQUID_DRIP ? std::abs(Breath) * RestShell.h : 0.0f;
	CurrentSdfState.m_ShellRippleAmplitude = (ShellPose.RippleAmplitude(MainIslandSdfRect, ScreenPixelSize) + DripRipple) * EntranceContentAlpha;
	CurrentSdfState.m_ShellRipplePhase = ShellPose.m_RipplePhase;
	CurrentSdfState.m_MainRadius = RenderFinishActive ? FinishMorphPose.m_Radius : EntrancePose.m_Radius;
	CurrentSdfState.m_MainCorners = HudEditorScope.m_Corners;
	CurrentSdfState.m_MainDisabledCornerRadius = RenderFinishActive ? 0.0f : EntrancePose.m_DisabledCornerRadius;
	CurrentSdfState.m_ItemCount = SatelliteRenderItemCount;
	CurrentSdfState.m_HasRightCapsule = SpectatorSdfCapsule.m_Rect.w > 0.0f && SpectatorSdfCapsule.m_Rect.h > 0.0f;
	CurrentSdfState.m_RightCapsule = SpectatorSdfCapsule;
	if(HideLyrics && !RenderFinishActive)
		CurrentSdfState.m_AttachedCard = m_MessageMotion.Attachment(m_LyricsIslandAnchor, m_Height, EditorTransformRect, HudEditorScope.m_TargetRect);
	CurrentSdfState.m_RingRadius = SatelliteRingRadius;
	CurrentSdfState.m_RingThickness = SatelliteRingThickness;
	// 通关结算原位变形时，若背景不是黑色则平滑渐变到纯黑。
	const float BlackMix = RenderFinishActive ? FinishMorphPose.m_BlackMix : 0.0f;
	CurrentSdfState.m_BackgroundColor = ColorRGBA(
		EntrancePose.m_BackgroundColor.r * (1.0f - BlackMix),
		EntrancePose.m_BackgroundColor.g * (1.0f - BlackMix),
		EntrancePose.m_BackgroundColor.b * (1.0f - BlackMix),
		mix(EntrancePose.m_BackgroundColor.a, 1.0f, BlackMix));
	CurrentSdfState.m_Glow = UpdateIslandGlow(Now, TrackUpdate == EHudMediaIslandTrackUpdate::TRACK_CHANGED, FinishOpening ? FinishId : 0);
	CurrentSdfState.m_Glow.m_Alpha *= BaseEntranceContentAlpha;
	CurrentSdfState.m_Glow.m_RimOpacity *= EntranceContentAlpha;
	CurrentSdfState.m_ScreenPixelSize = ScreenPixelSize;
	CurrentSdfState.m_Rect = QmHudMediaIslandSdfOuterRect(CurrentSdfState);
	const IGraphics::CRenderTargetHandle Backdrop = MediaIslandBlurBackdrop();
	if(Backdrop.IsValid())
	{
		const CUIRect BackdropScreenRect = {
			TransformedScreenX0,
			TransformedScreenY0,
			TransformedScreenX1 - TransformedScreenX0,
			TransformedScreenY1 - TransformedScreenY0};
		CurrentSdfState.m_BackdropUv = QmHudMediaIslandBackdropUv(CurrentSdfState.m_Rect, BackdropScreenRect);
	}
	if(!UseFinish3DSurface)
	{
		IGraphics::SMediaIslandSdfParams GpuSdfParams;
		if(QmHudMediaIslandBuildGpuSdfParams(CurrentSdfState, GpuSdfParams))
		{
			if(Graphics()->HasMediaIslandSdf())
				Graphics()->RenderMediaIslandSdf(GpuSdfParams, Backdrop);
			else
				DrawMediaIslandGeometryFallback(Graphics(), CurrentSdfState);
			m_MessageSurfaceDrawn = CurrentSdfState.m_AttachedCard.m_Rect.w > 0.0f;
		}
	}

	AnimState.m_IdleEgg.RenderOverlay(*Graphics(), RestShell, IslandBackgroundColor, EntranceContentAlpha);

	if(SpectatorLiquidCapsule.m_ContentAlpha * EntranceContentAlpha > 0.001f && SpectatorLiquidCapsule.m_Rect.w > 0.01f)
	{
		const float ContentScale = std::clamp(SpectatorBlobPose.m_RadiusScale, 0.0f, 1.0f) * EntranceContentAlpha;
		const float IconSize = SpectatorSatelliteIconSize * ContentScale;
		const float FontSize = MetaFontSize * ContentScale;
		const float CountAlpha = QmHudMediaIslandSpectatorCountAlpha(ShowSpectator, SpectatorIconPose);
		const auto Ink = ContentScale == 1.0f ? SpectatorInk : MeasureSpectatorInk(*TextRender(), IconSize, FontSize, aSpectatorBuf);
		const auto Layout = QmHudMediaIslandSpectatorContentLayout(SpectatorLiquidCapsule.m_Rect.x, SpectatorLiquidCapsule.m_Rect.w,
			BaseIslandHeight, SpectatorSatellitePaddingX, Ink.m_EyeWidth, SpectatorGap * ContentScale, Ink.m_CountWidth, CountAlpha);
		const float EyeCenter = Layout.m_IconVisualX + Ink.m_EyeWidth * 0.5f;
		const float IconAlpha = 0.88f * SpectatorLiquidCapsule.m_ContentAlpha * EntranceContentAlpha;
		const auto RenderTextEye = [&](const char *pGlyph, float ScaleX, float ScaleY, float Alpha) {
			if(Alpha <= 0.001f)
				return;
			const CUiScopedTextRenderState TextState(*TextRender());
			TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
			const float GlyphSize = IconSize * ScaleY;
			const float GlyphWidth = TextRender()->TextBoundingBox(GlyphSize, pGlyph).m_W;
			const ColorRGBA IconColor = ConfiguredQmUiIconColor(ColorRGBA(0.98f, 0.99f, 1.0f, IconAlpha * Alpha));
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(EyeCenter - GlyphWidth * 0.5f, SatelliteCenterY - SpectatorInkCenterY(*TextRender(), GlyphSize, pGlyph)));
			Cursor.m_FontSize = GlyphSize;
			Cursor.m_LineWidth = -1.0f;
			// 围绕图标中心横向拉伸，保持睁眼动画的宽高变化。
			const auto DrawEye = [&] {
				QmRenderImmediateFontIcon(*TextRender(), &Cursor, pGlyph, -1, IconColor, ConfiguredQmUiIconContrastColor(IconColor));
			};
			if(ScaleX == ScaleY)
			{
				DrawEye();
				return;
			}
			struct SRestoreScreen
			{
				IGraphics &m_Graphics;
				CScreenRect m_Screen;
				~SRestoreScreen() { m_Graphics.MapScreen(m_Screen); }
			} Restore{*Graphics(), Graphics()->GetScreen()};
			auto Screen = Restore.m_Screen;
			Screen.m_TopLeft.x = EyeCenter + (Screen.m_TopLeft.x - EyeCenter) * ScaleY / ScaleX;
			Screen.m_BottomRight.x = EyeCenter + (Screen.m_BottomRight.x - EyeCenter) * ScaleY / ScaleX;
			Graphics()->MapScreen(Screen);
			DrawEye();
		};
		RenderTextEye(FontIcons::FONT_ICON_EYE_SLASH, SpectatorIconPose.m_ClosedScale, SpectatorIconPose.m_ClosedScale, SpectatorIconPose.m_ClosedAlpha);
		RenderTextEye(FontIcons::FONT_ICON_EYE, SpectatorIconPose.m_OpenScaleX, SpectatorIconPose.m_OpenScaleY, SpectatorIconPose.m_OpenAlpha);
		if(CountAlpha > 0.001f)
		{
			// 旁观计数还会随胶囊内容与数字显隐淡出，描边必须跟正文走同一系数，
			// 不能继续沿用只乘入场透明度的全局描边。
			const float CountFade = SpectatorLiquidCapsule.m_ContentAlpha * CountAlpha;
			TextRender()->TextColor(0.98f, 0.99f, 1.0f, 0.86f * EntranceContentAlpha);
			const CUiScopedControlAlphaScale Fade(Ui(), CountFade);
			TextRender()->Text(Layout.m_CountVisualX + SpectatorIconPose.m_CountOffsetX * ContentScale, SatelliteCenterY - SpectatorInkCenterY(*TextRender(), FontSize, aSpectatorBuf), FontSize, aSpectatorBuf, -1.0f);
		}
	}

	for(int i = 0; i < SatelliteRenderItemCount; ++i)
	{
		const SSatelliteRenderItem &Item = aSatelliteRenderItems[i];
		if(Item.m_ContentAlpha * EntranceContentAlpha <= 0.001f || Item.m_ContentScale <= 0.01f)
			continue;
		const float IconSize = SatelliteIconSize * Item.m_ContentScale * EntranceContentAlpha;
		const CUIRect IconRect = {Item.m_Center.x - IconSize * 0.5f, Item.m_Center.y - IconSize * 0.5f, IconSize, IconSize};
		const ColorRGBA IconColor = Item.m_Completed ? ColorRGBA(0.20f, 1.0f, 0.42f, 0.96f * Item.m_ContentAlpha * EntranceContentAlpha) : ColorRGBA(0.98f, 0.99f, 1.0f, 0.94f * Item.m_ContentAlpha * EntranceContentAlpha);
		const EQmIcon Icon = MediaIslandCountdownIcon(Item.m_Type, Item.m_Completed, Item.m_SwapOutgoing);
		Ui()->DrawQmIcon(IconRect, Icon, MediaIslandCountdownFontIcon(Icon), IconColor);
	}

	const auto BuildTrackMetaText = [](const SHudMediaIslandTrackSnapshot &Track, char *pBuf, size_t BufSize) {
		pBuf[0] = '\0';
		if(Track.m_aArtist[0] != '\0' && Track.m_aAlbum[0] != '\0')
			str_format(pBuf, BufSize, "%s - %s", Track.m_aArtist, Track.m_aAlbum);
		else if(Track.m_aArtist[0] != '\0')
			str_copy(pBuf, Track.m_aArtist, BufSize);
		else if(Track.m_aAlbum[0] != '\0')
			str_copy(pBuf, Track.m_aAlbum, BufSize);
		return pBuf[0] != '\0';
	};
	const auto TrackDisplayTitle = [](const SHudMediaIslandTrackSnapshot &Track) {
		if(Track.m_aTitle[0] != '\0')
			return Track.m_aTitle;
		if(Track.m_aArtist[0] != '\0')
			return Track.m_aArtist;
		if(Track.m_aAlbum[0] != '\0')
			return Track.m_aAlbum;
		return "";
	};
	char aCurrentTrackMeta[256];
	char aOutgoingTrackMeta[256];
	const bool HasCurrentTrackMeta = BuildTrackMetaText(AnimState.m_CurrentTrack, aCurrentTrackMeta, sizeof(aCurrentTrackMeta));
	const bool HasOutgoingTrackMeta = BuildTrackMetaText(AnimState.m_OutgoingTrack, aOutgoingTrackMeta, sizeof(aOutgoingTrackMeta));
	const auto RenderTrackCover = [&](const SHudMediaIslandTrackSnapshot &Track, float Alpha, float Scale) {
		if(!ShowCover || Alpha <= 0.001f)
			return;

		const float CoverDrawRadius = CoverRadius * std::max(0.01f, Scale);
		if(Track.m_HasCover && DrawTexturedQuad(Graphics(), Track.m_Cover, CoverCenter, CoverDrawRadius, Alpha, CoverSpinAngle))
			return;

		DrawSmoothCircle(Graphics(), CoverCenter, CoverDrawRadius, ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * Alpha));
		const float PlaceholderFontSize = MetaFontSize * Scale;
		Ui()->DrawQmIconAt(CoverCenter.x - PlaceholderWidth * Scale * 0.5f, CoverCenter.y - PlaceholderFontSize * 0.5f - QmHudMediaIslandScaled(0.5f), PlaceholderFontSize, EQmIcon::MUSIC, FontIcons::FONT_ICON_MUSIC, ColorRGBA(1.0f, 1.0f, 1.0f, 0.35f * Alpha));
	};
	const auto RenderTrackText = [&](const SHudMediaIslandTrackSnapshot &Track, const char *pMeta, bool HasMeta, float TitleLayerAlpha, float MetaLayerAlpha, float TitleLayerOffset, float MetaLayerOffset) {
		if(!ShowCover || TitleAlpha <= 0.001f || TitleAvailableWidth <= QmHudMediaIslandScaled(2.0f))
			return;

		const char *pTitle = TrackDisplayTitle(Track);
		const float EffectiveTitleAlpha = TitleAlpha * TitleLayerAlpha;
		const float EffectiveMetaAlpha = TitleAlpha * MetaLayerAlpha;
		const bool RenderMeta = HasMeta && EffectiveMetaAlpha > 0.001f && TitleAvailableWidth > QmHudMediaIslandScaled(12.0f);
		const float TitleDrawY = RenderMeta ? (HeaderY + QmHudMediaIslandScaled(2.0f)) : TitleY;
		if(pTitle[0] != '\0' && EffectiveTitleAlpha > 0.001f)
		{
			CTextCursor Cursor;
			Cursor.m_FontSize = TitleFontSize;
			Cursor.m_LineWidth = TitleAvailableWidth;
			Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
			Cursor.SetPosition(vec2(TitleX + TitleLayerOffset, TitleDrawY));
			TextRender()->TextColor(0.97f, 0.98f, 1.0f, 0.94f * EffectiveTitleAlpha);
			TextRender()->TextEx(&Cursor, pTitle);
		}
		if(RenderMeta)
		{
			CTextCursor Cursor;
			Cursor.m_FontSize = MetaFontSize;
			Cursor.m_LineWidth = TitleAvailableWidth;
			Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
			Cursor.SetPosition(vec2(TitleX + MetaLayerOffset, HeaderY + QmHudMediaIslandScaled(8.3f)));
			TextRender()->TextColor(0.85f, 0.88f, 0.94f, 0.68f * EffectiveMetaAlpha);
			TextRender()->TextEx(&Cursor, pMeta);
		}
	};

	if(EntranceContentAlpha > 0.002f)
	{
		// 稳定显示时复用计时、队伍与状态文字，进出场和终点卡片不占用绘制缓存。
		const ITextRender::CScopedDrawCache IslandTextCache(*TextRender(), EntranceContentAlpha >= 0.999f && !RenderFinishActive && !GameClient()->m_HudEditor.IsActive());
		const int DummyIndex = g_Config.m_ClDummy ? 1 : 0;
		const bool Preview = GameClient()->m_HudEditor.IsActive();
		const bool HasProgress = ShowMapProgress && (Preview || GameClient()->m_QmGores.HasGoresMapProgress(DummyIndex));
		const float TargetProgress = Preview ? 0.426f : (HasProgress ? GameClient()->m_QmGores.GetGoresMapProgress(DummyIndex) : 0.0f);
		const int ProgressClientId = HasProgress && !Preview ? GameClient()->m_QmGores.GetGoresMapProgressClientId(DummyIndex) : -1;
		const float Progress = ShowMapProgress ? m_aIslandMapProgress[DummyIndex].Update(HasProgress, TargetProgress, GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt, ProgressClientId) : 0.0f;
		const ColorRGBA ProgressColor = QmHudMapProgress::ResolveProgressColor(Progress);
		float WaveSampleTime = 0.0f;
		float WaveSettleElapsed = 0.0f;
		if(ShowWaveform)
		{
			bool UseVideoClock = false;
#if defined(CONF_VIDEORECORDER)
			UseVideoClock = IVideo::Current() != nullptr;
#endif
			const int64_t WaveNow = AnimState.m_WaveformClock.Update(Now, time(), UseVideoClock);
			const float WaveTime = WaveNow / static_cast<float>(time_freq());
			if(MediaState.m_Playing)
			{
				AnimState.m_WaveformWasPlaying = true;
				AnimState.m_WaveformSettling = false;
			}
			else if(AnimState.m_WaveformWasPlaying)
			{
				AnimState.m_WaveformWasPlaying = false;
				AnimState.m_WaveformSettling = true;
				AnimState.m_WaveformSettleStartTick = WaveNow;
				AnimState.m_WaveformSettleSampleTime = WaveTime;
			}
			if(AnimState.m_WaveformSettling && WaveNow >= AnimState.m_WaveformSettleStartTick)
				WaveSettleElapsed = (WaveNow - AnimState.m_WaveformSettleStartTick) / static_cast<float>(time_freq());
			WaveSampleTime = AnimState.m_WaveformSettling ? AnimState.m_WaveformSettleSampleTime : WaveTime;
		}

		// 进度仍按满值预留岛宽，居中只计算当前显示的百分比或占位符。
		char aProgress[16];
		const char *pDetailLabel = Detail.m_aLabel;
		float DetailWidth = Detail.Width();
		if(LeftPlan.m_MapProgressOnLeft)
		{
			if(HasProgress)
				str_format(aProgress, sizeof(aProgress), "%.1f%%", Progress * 100.0f);
			else
				str_copy(aProgress, "--");
			pDetailLabel = aProgress;
			DetailWidth = Detail.m_IconWidth + std::min(Detail.m_LabelWidth, TextRender()->TextWidth(MetaFontSize, pDetailLabel));
		}
		const float LeftWingRight = TimerCapsule.m_Visible ? LeftDividerX : IslandX + IslandWidth;
		const auto LeftWing = QmHudMediaIslandLeftWingLayout(IslandX, LeftWingRight, DetailWidth, Gap, TeamWidth);
		const float TeamX = HasMediaState ? RightMeta.m_TeamX : LeftWing.m_TeamX;

		// 过渡中按当前宽度和目标宽度的较小值排版，防止收起时闪出一帧字样。
		static constexpr char s_aWordmark[] = "QmClient";
		SHudMediaIslandLogoLayout Logo;
		if(LogoWidth > 0.0f && LogoAlpha > 0.001f)
		{
			const float SlotWidth = std::min(IslandWidth, TargetWidth + TargetHalfPanelExtra) - LeftPaddingX - RightPaddingX;
			const CUIRect Slot{IslandX + LeftPaddingX, HeaderY, SlotWidth, BaseIslandHeight};
			Logo = QmHudMediaIslandLogoLayout(Slot, TextRender()->TextWidth(MetaFontSize, s_aWordmark), Now / static_cast<double>(time_freq()), MotionLevel);
		}

		const CUIRect HeaderRect{IslandX, HeaderY, UnifiedWidth, BaseIslandHeight};
		const float CompositeAlpha = EntranceContentAlpha;
		const auto DrawHeaderLayer = [&](float LayerAlpha, float ClipHudX0, float ClipHudX1) {
			const auto SpanOverlaps = [ClipHudX0, ClipHudX1](float X0, float X1) {
				constexpr float Margin = QmHudMediaIslandScaled(4.0f);
				return X1 + Margin >= ClipHudX0 && X0 - Margin <= ClipHudX1;
			};
			const float SavedEntranceAlpha = EntranceContentAlpha;
			EntranceContentAlpha = LayerAlpha;

			if(SpanOverlaps(IslandX, IslandX + IslandWidth))
			{
				RenderTrackCover(AnimState.m_OutgoingTrack, CoverOutAlpha * EntranceContentAlpha, CoverOutScale);
				RenderTrackCover(AnimState.m_CurrentTrack, CoverInAlpha * EntranceContentAlpha, CoverInScale);

				if(Logo.m_Alpha > 0.0f)
				{
					const float Alpha = LogoAlpha * EntranceContentAlpha;
					GameClient()->m_QmClient.TitleBadge().RenderLogo(Graphics(), Logo.m_Icon, ui_token::color::NEUTRAL_WHITE.WithAlpha(Logo.m_Alpha * Alpha));
					if(Logo.m_ShowLabel)
					{
						TextRender()->TextColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(ui_token::island_logo::OPACITY * Alpha));
						TextRender()->Text(Logo.m_LabelX, MetaY, MetaFontSize, s_aWordmark, -1.0f);
					}
				}

				if(LeftPlan.m_TeamOnLeft && (HasMediaState || LeftWing.m_ShowTeam))
				{
					TextRender()->TextColor(1.0f, 1.0f, 1.0f, 0.82f * EntranceContentAlpha);
					Ui()->DrawQmIconAt(TeamX, MetaY, MetaFontSize, EQmIcon::USERS, FontIcons::FONT_ICON_USERS, TextRender()->GetTextColor());
					TextRender()->Text(TeamX + TeamIconWidth + SpectatorGap, MetaY, MetaFontSize, aTeamBuf, -1.0f);
				}

				if(LeftWing.m_ShowDetail)
				{
					const float X = LeftWing.m_DetailX;
					const float CenterY = HeaderY + BaseIslandHeight * 0.5f;
					const vec2 Center(X + MetaFontSize * 0.5f, CenterY);
					const ColorRGBA White = ui_token::color::NEUTRAL_WHITE.WithAlpha(EntranceContentAlpha);
					if(LeftPlan.m_FrozenOnLeft)
					{
						TextRender()->TextColor(White);
						TextRender()->Text(X, MetaY, MetaFontSize, "❄", -1);
					}
					else if(LeftPlan.m_RecordingOnLeft)
					{
						const float RecordingBreath = MotionLevel > 0 ? 0.75f + 0.25f * std::sin(static_cast<float>(std::fmod(static_cast<double>(Now) / time_freq(), 2.0)) * pi) : 1.0f;
						DrawSmoothCircle(Graphics(), Center, MetaFontSize * 0.32f, ui_token::color::DANGER.WithAlpha(RecordingBreath * EntranceContentAlpha));
					}
					else if(LeftPlan.m_MapProgressOnLeft)
					{
						DrawMediaIslandArcGeometry(Graphics(), Center, MetaFontSize * 0.46f, MetaFontSize * 0.15f, 1.0f, White.WithMultipliedAlpha(0.2f));
						DrawMediaIslandArcGeometry(Graphics(), Center, MetaFontSize * 0.46f, MetaFontSize * 0.15f, Progress, ProgressColor.WithMultipliedAlpha(EntranceContentAlpha));
					}
					else if(LeftPlan.m_SignalSplitLeft)
					{
						const CUIRect Rect{X, QmHudConnectionSignalIconY(HeaderY, ConnectionSlot.m_Size, (int)ConnectionQuality), ConnectionSlot.m_Size, ConnectionSlot.m_Size};
						const auto Color = HudConnectionQualityColor(ConnectionQuality).WithAlpha(EntranceContentAlpha);
						Ui()->DrawQmIcon(Rect, HudConnectionQualityIcon(ConnectionQuality), HudConnectionQualityFontIcon(ConnectionQuality), ConfiguredQmSignalIconColor(Color, Color));
					}
					CTextCursor Cursor;
					Cursor.m_FontSize = MetaFontSize;
					Cursor.m_LineWidth = Detail.m_LabelWidth + 0.01f;
					Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
					Cursor.SetPosition(vec2(X + Detail.m_IconWidth, MetaY));
					TextRender()->TextColor(White);
					TextRender()->TextEx(&Cursor, pDetailLabel);
				}
				RenderTrackText(AnimState.m_OutgoingTrack, aOutgoingTrackMeta, HasOutgoingTrackMeta, TrackTitleOutAlpha * EntranceContentAlpha, TrackMetaOutAlpha * 0.88f * EntranceContentAlpha, TrackTitleOutOffset, TrackMetaOutOffset);
				RenderTrackText(AnimState.m_CurrentTrack, aCurrentTrackMeta, HasCurrentTrackMeta, TrackTitleInAlpha * EntranceContentAlpha, TrackMetaInAlpha * EntranceContentAlpha, TrackTitleInOffset, TrackMetaInOffset);

				if(ShowWaveform)
				{
					constexpr int WaveBarCount = 7;
					constexpr int WaveTargetBarCount = 6;
					constexpr float OriginalWaveBarWidth = QmHudMediaIslandScaled(1.15f);
					constexpr float OriginalWaveBarGap = QmHudMediaIslandScaled(0.70f);
					constexpr float WaveTargetWidth = WaveTargetBarCount * OriginalWaveBarWidth + (WaveTargetBarCount - 1) * OriginalWaveBarGap;
					constexpr float WaveNaturalWidth = WaveBarCount * OriginalWaveBarWidth + (WaveBarCount - 1) * OriginalWaveBarGap;
					constexpr float WaveCompression = WaveTargetWidth / WaveNaturalWidth;
					constexpr float WaveBarWidth = OriginalWaveBarWidth * WaveCompression;
					constexpr float WaveBarGap = OriginalWaveBarGap * WaveCompression;
					constexpr float WaveMaxHeight = QmHudMediaIslandScaled(7.2f);
					const float WaveWidth = WaveBarCount * WaveBarWidth + (WaveBarCount - 1) * WaveBarGap;
					const float WaveX = RightMeta.m_WaveformSlotX + (WaveformSlotWidth - WaveWidth) * 0.5f;
					const float WaveCenterY = HeaderY + BaseIslandHeight * 0.5f;
					const bool WaveMotionEnabled = g_Config.m_QmUiMotionLevel > 0;
					for(int Bar = 0; Bar < WaveBarCount; ++Bar)
					{
						float SettleProgress = 1.0f;
						if(WaveMotionEnabled && MediaState.m_Playing)
							SettleProgress = 0.0f;
						else if(WaveMotionEnabled && AnimState.m_WaveformSettling)
							SettleProgress = QmHudMediaIslandWaveBarSettleProgress(Bar, WaveBarCount, WaveSettleElapsed);
						const float NormalizedHeight = QmHudMediaIslandWaveBarHeight(Bar, WaveSampleTime, 1.0f - SettleProgress);
						const float Height = WaveMaxHeight * NormalizedHeight;
						const auto BarColor = [&](const SHudMediaIslandTrackSnapshot &Track) {
							return QmHudMediaIslandWaveBarColor(Track.m_aCoverGradient, Track.m_HasCoverGradient, Track.m_aBarColors, Track.m_HasBarColors, Bar, WaveBarCount, NormalizedHeight, 0.88f * EntranceContentAlpha);
						};
						auto Color = BarColor(AnimState.m_CurrentTrack);
						if(CoverOutAlpha > 0.001f)
						{
							auto Previous = BarColor(AnimState.m_OutgoingTrack);
							const float Weight = CoverOutAlpha / (CoverInAlpha + CoverOutAlpha);
							for(int Channel = 0; Channel < 3; ++Channel)
								Color[Channel] = mix(Color[Channel], Previous[Channel], Weight);
						}
						Graphics()->DrawRect(
							WaveX + Bar * (WaveBarWidth + WaveBarGap),
							WaveCenterY - Height * 0.5f,
							WaveBarWidth,
							Height,
							Color,
							IGraphics::CORNER_ALL,
							WaveBarWidth * 0.5f);
					}
				}
			}

			if(TimerCapsule.m_Visible && SpanOverlaps(TimerBoxX - GapToTimer, TimerBoxRight))
			{
				if(RenderLeftSection)
				{
					Graphics()->DrawRect(LeftDividerX, HeaderY + QmHudMediaIslandScaled(4.0f), QmHudMediaIslandScaled(0.75f), BaseIslandHeight - QmHudMediaIslandScaled(8.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f * EntranceContentAlpha), IGraphics::CORNER_ALL, QmHudMediaIslandScaled(0.375f));
				}

				if(TimerCapsule.m_IsCritical)
					TextRender()->TextColor(1.0f, 0.25f, 0.25f, TimerCapsule.m_Alpha * EntranceContentAlpha);
				else
					TextRender()->TextColor(0.98f, 0.99f, 1.0f, 0.98f * EntranceContentAlpha);
				TextRender()->Text(TimerTextX, TimerRaceTextY, TimerRaceFontSize, TimerCapsule.m_aText, -1.0f);
				if(Checkpoint > 0)
				{
					const float CheckpointWidth = TextRender()->TextWidth(CheckpointFontSize, aCheckpointBuf);
					const float CheckpointTextX = TimerBoxX + std::max(0.0f, (TimerWidth - CheckpointWidth) * 0.5f);
					TextRender()->TextColor(0.86f, 0.89f, 0.95f, 0.82f * EntranceContentAlpha);
					TextRender()->Text(CheckpointTextX, CheckpointTextY, CheckpointFontSize, aCheckpointBuf, -1.0f);
				}
			}

			if(RenderStatusSection && SpanOverlaps(StatusAnchorRight, UnifiedRight))
			{
				if(StatusSectionGap > 0.0f)
				{
					const float DividerX = StatusAnchorRight + StatusSectionGap * 0.5f;
					Graphics()->DrawRect(DividerX, HeaderY + QmHudMediaIslandScaled(4.0f), QmHudMediaIslandScaled(0.75f), BaseIslandHeight - QmHudMediaIslandScaled(8.0f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.10f * StatusAlpha * EntranceContentAlpha), IGraphics::CORNER_ALL, QmHudMediaIslandScaled(0.375f));
				}

				if(ShowInfoStack)
				{
					// 位置和行数收敛后，状态区回到整像素字号。
					const CUiScopedFloatFontSize ScopedFloatFontSize(TextRender(), SubpixelText);
					// 连接质量图标（数据流量语义，常驻）：对局中按延迟分档，其余空信号档；
					// 驻信息栈左缘，文本组整体右移让位。
					const CUIRect SignalIconRect{StatusSectionX + StatusPaddingLeft + ConnectionSlot.m_Inset,
						QmHudConnectionSignalIconY(HeaderY, ConnectionSlot.m_Size, (int)ConnectionQuality),
						ConnectionSlot.m_Size, ConnectionSlot.m_Size};
					const ColorRGBA SignalQualityColor = HudConnectionQualityColor(ConnectionQuality).WithAlpha(0.92f * StatusAlpha * EntranceContentAlpha);
					if(!LeftPlan.m_SignalSplitLeft)
						Ui()->DrawQmIcon(SignalIconRect, HudConnectionQualityIcon(ConnectionQuality), HudConnectionQualityFontIcon(ConnectionQuality), ConfiguredQmSignalIconColor(SignalQualityColor, SignalQualityColor));
					const float InfoTextInset = StatusPaddingLeft + RightSignalWidth;
					// 主行字号随 StackBlend 插值（5.3 → 4.4）：连续字号下这是一次平滑缩小。
					// 次行字号固定 4.4：录像/冻结状态只做滑入 + 淡出，不再叠加字号变化。
					const float PrimaryFontSize = mix(StatusFontSize, StackedStatusFontSize, StackBlend);
					const auto RenderInfoLine = [&](const char *pText, float FontSize, float CenterY, const ColorRGBA &Color, float Fade) {
						if(pText == nullptr || pText[0] == '\0' || Fade <= 0.001f)
							return;
						const float TextWidth = std::round(TextRender()->TextBoundingBox(FontSize, pText).m_W);
						const float TextX = StatusSectionX + InfoTextInset + std::max(0.0f, (StatusWidth - InfoTextInset - StatusPaddingRight - TextWidth) * 0.5f);
						const float TextY = CenterY - FontSize * 0.5f - QmHudMediaIslandScaled(0.4f);
						TextRender()->TextColor(Color);
						// 描边同样乘淡出系数，否则正文透明后黑色轮廓会残留成一块黑字。
						const CUiScopedControlAlphaScale AlphaScale(Ui(), Fade);
						TextRender()->Text(TextX, TextY, FontSize, pText, -1.0f);
					};

					// 单行时主行居中；两行时主行上移、次行出现在下方。两者都按 StackBlend 插值，
					// 次行透明度同源，所以录像/冻结状态的出现与消失都是滑动 + 淡入淡出。
					// 两行位置按次行字号（4.4）固定计算：它是两行布局的基准，不随过渡改变。
					const float SingleCenterY = HeaderY + BaseIslandHeight * 0.5f;
					const SHudMediaIslandInfoStackLayout InfoStackLayout = QmHudMediaIslandMirroredInfoStack(HeaderY, BaseIslandHeight, StackedStatusFontSize, InfoStackGap);
					const float PrimaryCenterY = mix(SingleCenterY, InfoStackLayout.m_TopCenterY, StackBlend);
					const float SecondaryCenterY = mix(SingleCenterY, InfoStackLayout.m_BottomCenterY, StackBlend);
					RenderInfoLine(InfoStackLines.m_pPrimary, PrimaryFontSize, PrimaryCenterY, ColorRGBA(0.98f, 0.99f, 1.0f, 0.94f * EntranceContentAlpha), StatusAlpha);
					// 行数回落时内容已经不在 InfoStackLines 里，用上一帧缓存把它淡出。
					const char *pSecondaryText = InfoStackLines.m_HasSecondary ? InfoStackLines.m_aSecondary : m_RecordingStatusAnimState.m_aSecondaryCache;
					if(StackBlend > 0.002f)
						RenderInfoLine(pSecondaryText, StackedStatusFontSize, SecondaryCenterY, ColorRGBA(0.86f, 0.90f, 0.97f, 0.86f * EntranceContentAlpha), StatusAlpha * StackBlend);
				}
				else
				{
					// 无信息栈时连接图标仍常驻状态区左缘（方案 A：占位跟随状态区，
					// 不依赖信息栈）。录制文本已并入信息栈（计分板展开时与本地时间并列），
					// 这里不再单独绘制。
					const CUIRect SignalIconRect{StatusSectionX + StatusPaddingLeft + ConnectionSlot.m_Inset,
						QmHudConnectionSignalIconY(HeaderY, ConnectionSlot.m_Size, (int)ConnectionQuality),
						ConnectionSlot.m_Size, ConnectionSlot.m_Size};
					const ColorRGBA SignalQualityColor = HudConnectionQualityColor(ConnectionQuality).WithAlpha(0.92f * StatusAlpha * EntranceContentAlpha);
					if(!LeftPlan.m_SignalSplitLeft)
						Ui()->DrawQmIcon(SignalIconRect, HudConnectionQualityIcon(ConnectionQuality), HudConnectionQualityFontIcon(ConnectionQuality), ConfiguredQmSignalIconColor(SignalQualityColor, SignalQualityColor));
				}
			}
			EntranceContentAlpha = SavedEntranceAlpha;
		};

		if(!SwapSliceActive)
		{
			DrawHeaderLayer(CompositeAlpha, IslandX, UnifiedRight);
		}
		else
		{
			const auto Tee = [&](int Id, const char *pName) -> const CTeeRenderInfo * {
				if(!QmHudHasClientTarget(Id) || !GameClient()->m_aClients[Id].m_Active || str_comp(GameClient()->m_aClients[Id].m_aName, pName) != 0)
					return nullptr;
				return &GameClient()->m_aClients[Id].m_RenderInfo;
			};
			qm_island_swap::SSwapRenderInput Input;
			Input.m_pRequesterName = Slice.m_aFromName;
			Input.m_pTargetName = Slice.m_aToName;
			Input.m_pRequesterTee = Tee(Slice.m_FromClientId, Slice.m_aFromName);
			Input.m_pTargetTee = Tee(Slice.m_ToClientId, Slice.m_aToName);
			Input.m_HookChainTexture = GameClient()->m_GameSkin.m_SpriteHookChain;
			Input.m_HookHeadTexture = GameClient()->m_GameSkin.m_SpriteHookHead;
			Input.m_ElapsedSeconds = Slice.m_Elapsed;
			Input.m_Closing = Slice.m_CloseStart != 0;
			Input.m_CloseProgress = CloseProgress;
			Input.m_ClockSeconds = static_cast<double>(Now) / static_cast<double>(time_freq());
			Input.m_Alpha = CompositeAlpha;
			Input.m_MotionLevel = MotionLevel;
			qm_island_swap::RenderSliceRoll(*Graphics(), *TextRender(), *RenderTools(), HeaderRect, QmHudMediaIslandDesignScale, Input, DrawHeaderLayer);
		}

		if(ShowMapProgressRow)
		{
			const float RowY = HeaderY + ProgressRows.m_ProgressY;
			const float RowHeight = std::min(BottomRowLineHeight, std::max(0.0f, IslandY + AnimatedIslandHeight - BottomRowPaddingY - RowY));
			const float ProgressAlpha = EntranceContentAlpha * (ProgressRows.m_ProgressInHeader ? 1.0f : BottomAlpha);
			QmHudMapProgress::RenderIslandStrip(*Graphics(), *TextRender(), {IslandX, RowY, UnifiedWidth, RowHeight},
				QmHudMediaIslandDesignScale, HasProgress, Progress, ProgressColor, ProgressAlpha, Client()->GetCurrentMap());
		}

		if(AnimState.m_VoteActive)
		{
			qm_island_vote::SVoteRenderInput Input = Vote;
			const auto &Binds = GameClient()->m_Binds;
			if(AnimState.m_VoteBindRevision != Binds.Revision())
			{
				Binds.GetKey("vote yes", AnimState.m_aVoteYesKey, sizeof(AnimState.m_aVoteYesKey));
				Binds.GetKey("vote no", AnimState.m_aVoteNoKey, sizeof(AnimState.m_aVoteNoKey));
				AnimState.m_VoteBindRevision = Binds.Revision();
			}
			Input.m_pYesKey = AnimState.m_aVoteYesKey;
			Input.m_pNoKey = AnimState.m_aVoteNoKey;
			Input.m_pDescription = AnimState.m_aVoteDescription;
			Input.m_pReason = AnimState.m_aVoteReason;
			Input.m_ShowTopDivider = !VoteRows.m_Standalone;
			Input.m_Scale = QmHudMediaIslandDesignScale;
			Input.m_Alpha *= EntranceContentAlpha;
			const float VoteTopY = VoteRows.m_VoteTopY + (VoteRows.m_Standalone ? 0.0f : HeaderCornerInset);
			const float H = std::min(VoteRows.m_VoteBlockHeight, AnimatedIslandHeight - VoteTopY);
			qm_island_vote::Render(*Graphics(), *TextRender(), {IslandX, IslandY + VoteTopY, UnifiedWidth, H}, Input);
		}
		const float VisibleBottomAlpha = BottomAlpha * EntranceContentAlpha;
		if(VisibleBottomAlpha > 0.01f && AnimatedIslandHeight > BaseIslandHeight + HeaderCornerInset + QmHudMediaIslandScaled(0.5f))
		{
			const float BottomRowY = HeaderY + BaseIslandHeight;
			const float DividerInset = std::min(BottomRowDividerInset, UnifiedWidth * 0.25f);
			const float DividerWidth = std::max(0.0f, UnifiedWidth - DividerInset * 2.0f);
			if(DividerWidth > 0.0f && !ShowMapProgressRow && !AnimState.m_VoteActive)
			{
				Graphics()->DrawRect(IslandX + DividerInset, BottomRowY, DividerWidth, QmHudMediaIslandScaled(0.75f), ColorRGBA(1.0f, 1.0f, 1.0f, 0.08f * VisibleBottomAlpha), IGraphics::CORNER_ALL, QmHudMediaIslandScaled(0.375f));
			}

			const float BottomTextY = HeaderY + ProgressRows.m_TextY;
			const float ContentX = IslandX + BottomRowPaddingX;
			const float ContentWidth = std::max(0.0f, UnifiedWidth - BottomRowPaddingX * 2.0f);
			if(ShowLyricsIslandLine)
			{
				const char *apRows[] = {pLyricsIslandBuf, m_MediaIslandFrameCache.m_aLyricsTranslation};
				const int Count = m_MediaIslandFrameCache.m_LyricsRowCount;
				const float LyricsProgress = GameClient()->m_LyricsPresentation.Frame().m_Progress;
				const CUIRect LyricsRect{ContentX, BottomTextY + BottomRowLineHeight * SwapRows.m_LyricsLineIndex,
					ContentWidth, BottomRowLineHeight * std::max(1, Count)};
				QmRenderLyricsRows(*Graphics(), *TextRender(), LyricsRect, apRows, Count, LyricsFontSize,
					LyricsIslandColor.WithMultipliedAlpha(VisibleBottomAlpha), LyricsProgress);
			}
		}
	}

	if(RenderFinishActive && (UseFinish3DSurface || FinishMorphPose.m_CardContentAlpha * BaseEntranceContentAlpha > 0.002f))
	{
		qm_finish_summary::SSurfaceStyle Style;
		Style.m_Alpha = UseFinish3DSurface ? BaseEntranceContentAlpha : BaseEntranceContentAlpha * FinishMorphPose.m_CardContentAlpha;
		Style.m_ContentAlpha = UseFinish3DSurface ? FinishMorphPose.m_CardContentAlpha : 1.0f;
		Style.m_TiltX = UseFinish3DSurface ? AnimState.m_FinishSummaryMotion.TiltX() * FinishMorphPose.m_TiltBlend : 0.0f;
		Style.m_TiltY = UseFinish3DSurface ? AnimState.m_FinishSummaryMotion.TiltY() * FinishMorphPose.m_TiltBlend : 0.0f;
		Style.m_Radius = FinishMorphPose.m_Radius;
		Style.m_DrawBackground = UseFinish3DSurface;
		Style.m_Glow = CurrentSdfState.m_Glow;
		Style.m_Closing = false;
		Style.m_MorphState.m_SeqTime = FinishMorphPose.m_SeqTime;
		Style.m_MorphState.m_WidthExpandStarted = FinishMorphPose.m_WidthExpandStarted;
		Style.m_MorphState.m_HeightReached = FinishMorphPose.m_HeightReached;
		Style.m_MorphState.m_BaseIslandHeight = BaseIslandHeight;
		Style.m_CoverTexture = GameClient()->m_FinishSummary.CoverTexture();
		Style.m_Backdrop = Backdrop;
		Style.m_ScreenRect = {TransformedScreenX0, TransformedScreenY0, TransformedScreenX1 - TransformedScreenX0, TransformedScreenY1 - TransformedScreenY0};
		Style.m_BackgroundColor = CurrentSdfState.m_BackgroundColor;
		const bool ContentComplete = m_FinishSummarySurface.Render(*Graphics(), *TextRender(), *RenderTools(), FinishMorphPose.m_Rect,
			*pFinishSnapshot, GameClient()->m_FinishSummary.TeeRenderInfo(), AnimState.m_FinishSummaryContent, Style,
			Now / static_cast<double>(time_freq()), FinishFullyExpanded, MotionLevel);
		GameClient()->m_FinishSummary.SetExpanded(FinishFullyExpanded && ContentComplete);
		// 分离歌词排在原位结算卡下方。
		const CUIRect CardAnchor = QmLyricsHudAnchor(FinishMorphPose.m_Rect, EditorTransformRect, HudEditorScope.m_TargetRect);
		m_LyricsIslandAnchor.h = std::max(m_LyricsIslandAnchor.h, CardAnchor.y + CardAnchor.h - m_LyricsIslandAnchor.y);
	}

	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->TextColor(PrevTextColor);
	TextRender()->TextOutlineColor(PrevOutlineColor);
	TextRender()->SetRenderFlags(PrevFlags);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderPlayerState(const int ClientId)
{
	const auto &CharacterData = GameClient()->m_Snap.m_aCharacters[ClientId];
	const auto &ClientData = GameClient()->m_aClients[ClientId];
	RenderPlayerStateCore(
		ClientData.m_Predicted, ClientData.m_RenderCur, ClientId,
		GameClient()->m_FastPractice.IsPracticeParticipant(ClientId),
		CharacterData.m_HasExtendedDisplayInfo,
		CharacterData.m_HasExtendedDisplayInfo ? CharacterData.m_ExtendedData.m_Flags : 0,
		CharacterData.m_ExtendedData.m_Jumps,
		Client()->GameTick(g_Config.m_ClDummy));
}

void CHud::RenderPlayerStateCore(const CCharacterCore &Character, const CNetObj_Character &Player, const int AnimClientId, const bool FastPracticeParticipant, const bool HasExtendedDisplayInfo, const uint32_t ExtendedFlags, const int ExtendedJumps, const int CurrentTick)
{
	CQmPlayerStateHudBounds VisibleBounds;
	const auto RenderStatusIcon = [&](int QuadOffset, float X, float Y) {
		Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, QuadOffset, X, Y);
		VisibleBounds.AddRect({X, Y, 12.0f, 12.0f});
	};
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	// 在线玩家用预测角色/快照渲染；回放模式传入由录制状态重建的只读副本。
	const CCharacterCore *pCharacter = &Character;
	const CNetObj_Character *pPlayer = &Player;
	int TotalJumpsToDisplay = 0;
	if(g_Config.m_ClShowhudJumpsIndicator)
	{
		int AvailableJumpsToDisplay;
		if(HasExtendedDisplayInfo)
		{
			const bool Grounded = Collision()->IsOnGround(vec2(pPlayer->m_X, pPlayer->m_Y), CCharacterCore::PhysicalSize());
			int UsedJumps = pCharacter->m_JumpedTotal;
			if(pCharacter->m_Jumps > 1)
			{
				UsedJumps += !Grounded;
			}
			else if(pCharacter->m_Jumps == 1)
			{
				// If the player has only one jump, each jump is the last one
				UsedJumps = pPlayer->m_Jumped & 2;
			}
			else if(pCharacter->m_Jumps == -1)
			{
				// The player has only one ground jump
				UsedJumps = !Grounded;
			}

			if(pCharacter->m_EndlessJump && UsedJumps >= absolute(pCharacter->m_Jumps))
			{
				UsedJumps = absolute(pCharacter->m_Jumps) - 1;
			}

			int UnusedJumps = absolute(pCharacter->m_Jumps) - UsedJumps;
			if(!(pPlayer->m_Jumped & 2) && UnusedJumps <= 0)
			{
				// In some edge cases when the player just got another number of jumps, UnusedJumps is not correct
				UnusedJumps = 1;
			}
			TotalJumpsToDisplay = std::clamp(absolute(pCharacter->m_Jumps), 0, 10);
			AvailableJumpsToDisplay = std::clamp(UnusedJumps, 0, TotalJumpsToDisplay);
		}
		else
		{
			// 服务器下发的跳跃数可能越界，直接当绘制数量会越界读取 quad。
			TotalJumpsToDisplay = AvailableJumpsToDisplay = std::clamp(absolute(ExtendedJumps), 0, 10);
		}

		// render available and used jumps
		int JumpsOffsetY = ((GameClient()->m_GameInfo.m_HudHealthArmor && g_Config.m_ClShowhudHealthAmmo ? 24 : 0) +
				    (GameClient()->m_GameInfo.m_HudAmmo && g_Config.m_ClShowhudHealthAmmo ? 12 : 0));
		VisibleBounds.AddRect({5.0f, 29.0f + JumpsOffsetY, TotalJumpsToDisplay * 12.0f, 12.0f});
		if(JumpsOffsetY > 0)
		{
			Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudAirjump);
			Graphics()->RenderQuadContainerEx(m_HudQuadContainerIndex, m_AirjumpOffset, AvailableJumpsToDisplay, 0, JumpsOffsetY);
			Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudAirjumpEmpty);
			Graphics()->RenderQuadContainerEx(m_HudQuadContainerIndex, m_AirjumpEmptyOffset + AvailableJumpsToDisplay, TotalJumpsToDisplay - AvailableJumpsToDisplay, 0, JumpsOffsetY);
		}
		else
		{
			Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudAirjump);
			Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_AirjumpOffset, AvailableJumpsToDisplay);
			Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudAirjumpEmpty);
			Graphics()->RenderQuadContainer(m_HudQuadContainerIndex, m_AirjumpEmptyOffset + AvailableJumpsToDisplay, TotalJumpsToDisplay - AvailableJumpsToDisplay);
		}
	}

	float x = 5 + 12;
	float y = (5 + 12 + (GameClient()->m_GameInfo.m_HudHealthArmor && g_Config.m_ClShowhudHealthAmmo ? 24 : 0) +
		   (GameClient()->m_GameInfo.m_HudAmmo && g_Config.m_ClShowhudHealthAmmo ? 12 : 0));

	// render weapons
	{
		constexpr float aWeaponWidth[NUM_WEAPONS] = {16, 12, 12, 12, 12, 12};
		constexpr float aWeaponInitialOffset[NUM_WEAPONS] = {-3, -4, -1, -1, -2, -4};
		std::array<qm_hud_weapon_bar::SWeaponTarget, NUM_WEAPONS> aWeaponTargets{};
		float WeaponLayoutX = x;
		bool InitialOffsetAdded = false;
		for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
		{
			if(!pCharacter->m_aWeapons[Weapon].m_Got)
				continue;
			if(!InitialOffsetAdded)
			{
				WeaponLayoutX += aWeaponInitialOffset[Weapon];
				InitialOffsetAdded = true;
			}
			aWeaponTargets[Weapon] = {true, WeaponLayoutX};
			WeaponLayoutX += aWeaponWidth[Weapon];
		}

		const float Dt = std::clamp(GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt, 0.0f, qm_hud_weapon_bar::MAX_FRAME_DT);
		m_WeaponBarAnim.Update(AnimClientId, pPlayer->m_Weapon, aWeaponTargets, g_Config.m_QmUiMotionLevel, Dt);
		VisibleBounds.AddWeaponBar(m_WeaponBarAnim, y, m_aWeaponHudSize);
		const int ActiveWeapon = m_WeaponBarAnim.ActiveWeapon();
		const auto RenderWeapon = [&](int Weapon) {
			const auto &Slot = m_WeaponBarAnim.Slot(Weapon);
			if(Slot.m_Alpha <= 0.0f)
				return;
			Graphics()->SetColor(1.0f, 1.0f, 1.0f, Slot.m_Alpha);
			Graphics()->TextureSet(GameClient()->m_GameSkin.m_aSpritePickupWeapons[Weapon]);
			Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_aWeaponOffset[Weapon], Slot.m_PosX, y, Slot.m_Scale, Slot.m_Scale);
		};

		Graphics()->QuadsSetRotation(pi * 7 / 4);
		for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
		{
			if(Weapon != ActiveWeapon)
				RenderWeapon(Weapon);
		}
		if(ActiveWeapon >= 0)
			RenderWeapon(ActiveWeapon);
		Graphics()->QuadsSetRotation(0);
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
		x = WeaponLayoutX;

		if(pCharacter->m_aWeapons[WEAPON_NINJA].m_Got)
		{
			const int DurationTicks = g_pData->m_Weapons.m_Ninja.m_Duration * Client()->GameTickSpeed() / 1000;
			const int64_t EndTick = static_cast<int64_t>(pCharacter->m_Ninja.m_ActivationTick) + DurationTicks;
			const float NinjaProgress = QmHudNinjaProgress(EndTick, CurrentTick, DurationTicks);
			if(NinjaProgress > 0.0f && HasExtendedDisplayInfo)
			{
				RenderNinjaBarPos(x, y - 12, 6.f, 24.f, NinjaProgress);
				VisibleBounds.AddRect({x, y - 12.0f, 6.0f, 24.0f});
			}
		}
	}

	if(!g_Config.m_QmHudIslandEnabled)
	{
		constexpr float LegacyMediaBottomGap = 4.0f;
		const float MediaBottomY = RenderLegacyMediaInfoAt(x + 4.0f, y);
		y = std::max(y, MediaBottomY - 12.0f + LegacyMediaBottomGap);
	}

	// render capabilities
	x = 5;
	y += 12;
	if(TotalJumpsToDisplay > 0)
	{
		y += 12;
	}
	bool HasCapabilities = false;
	if(pCharacter->m_EndlessJump)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudEndlessJump);
		RenderStatusIcon(m_EndlessJumpOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_EndlessHook)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudEndlessHook);
		RenderStatusIcon(m_EndlessHookOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_Jetpack)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudJetpack);
		RenderStatusIcon(m_JetpackOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_HasTelegunGun && pCharacter->m_aWeapons[WEAPON_GUN].m_Got)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudTeleportGun);
		RenderStatusIcon(m_TeleportGunOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_HasTelegunGrenade && pCharacter->m_aWeapons[WEAPON_GRENADE].m_Got)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudTeleportGrenade);
		RenderStatusIcon(m_TeleportGrenadeOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_HasTelegunLaser && pCharacter->m_aWeapons[WEAPON_LASER].m_Got)
	{
		HasCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudTeleportLaser);
		RenderStatusIcon(m_TeleportLaserOffset, x, y);
	}

	// render prohibited capabilities
	x = 5;
	if(HasCapabilities)
	{
		y += 12;
	}
	bool HasProhibitedCapabilities = false;
	if(pCharacter->m_Solo)
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudSolo);
		RenderStatusIcon(m_SoloOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_CollisionDisabled)
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudCollisionDisabled);
		RenderStatusIcon(m_CollisionDisabledOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_HookHitDisabled)
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudHookHitDisabled);
		RenderStatusIcon(m_HookHitDisabledOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_HammerHitDisabled)
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudHammerHitDisabled);
		RenderStatusIcon(m_HammerHitDisabledOffset, x, y);
		x += 12;
	}
	if((pCharacter->m_GrenadeHitDisabled && pCharacter->m_HasTelegunGun && pCharacter->m_aWeapons[WEAPON_GUN].m_Got))
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudGunHitDisabled);
		RenderStatusIcon(m_LaserHitDisabledOffset, x, y);
		x += 12;
	}
	if((pCharacter->m_ShotgunHitDisabled && pCharacter->m_aWeapons[WEAPON_SHOTGUN].m_Got))
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudShotgunHitDisabled);
		RenderStatusIcon(m_ShotgunHitDisabledOffset, x, y);
		x += 12;
	}
	if((pCharacter->m_GrenadeHitDisabled && pCharacter->m_aWeapons[WEAPON_GRENADE].m_Got))
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudGrenadeHitDisabled);
		RenderStatusIcon(m_GrenadeHitDisabledOffset, x, y);
		x += 12;
	}
	if((pCharacter->m_LaserHitDisabled && pCharacter->m_aWeapons[WEAPON_LASER].m_Got))
	{
		HasProhibitedCapabilities = true;
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudLaserHitDisabled);
		RenderStatusIcon(m_LaserHitDisabledOffset, x, y);
	}

	// render dummy actions and freeze state
	x = 5;
	if(HasProhibitedCapabilities)
	{
		y += 12;
	}
	if(HasExtendedDisplayInfo && (ExtendedFlags & CHARACTERFLAG_LOCK_MODE))
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudLockMode);
		RenderStatusIcon(m_LockModeOffset, x, y);
		x += 12;
	}
	if((HasExtendedDisplayInfo && (ExtendedFlags & CHARACTERFLAG_PRACTICE_MODE)) || FastPracticeParticipant)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudPracticeMode);
		RenderStatusIcon(m_PracticeModeOffset, x, y);
		x += 12;
	}
	if(HasExtendedDisplayInfo && (ExtendedFlags & CHARACTERFLAG_TEAM0_MODE))
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudTeam0Mode);
		RenderStatusIcon(m_Team0ModeOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_DeepFrozen)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudDeepFrozen);
		RenderStatusIcon(m_DeepFrozenOffset, x, y);
		x += 12;
	}
	if(pCharacter->m_LiveFrozen)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudLiveFrozen);
		RenderStatusIcon(m_LiveFrozenOffset, x, y);
	}

	// 编辑边界按玩家状态的内容范围计算，武器栏使用稳态位置和尺寸。
	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::HudPlayerState, VisibleBounds.Rect());
}

void CHud::RenderNinjaBarPos(const float x, float y, const float Width, const float Height, float Progress, const float Alpha)
{
	Progress = std::clamp(Progress, 0.0f, 1.0f);

	// what percentage of the end pieces is used for the progress indicator and how much is the rest
	// half of the ends are used for the progress display
	const float RestPct = 0.5f;
	const float ProgPct = 0.5f;

	const float EndHeight = Width; // to keep the correct scale - the width of the sprite is as long as the height
	const float BarWidth = Width;
	const float WholeBarHeight = Height;
	const float MiddleBarHeight = WholeBarHeight - (EndHeight * 2.0f);
	const float EndProgressHeight = EndHeight * ProgPct;
	const float EndRestHeight = EndHeight * RestPct;
	const float ProgressBarHeight = WholeBarHeight - (EndProgressHeight * 2.0f);
	const float EndProgressProportion = EndProgressHeight / ProgressBarHeight;
	const float MiddleProgressProportion = MiddleBarHeight / ProgressBarHeight;

	// beginning piece
	float BeginningPieceProgress = 1;
	if(Progress <= 1)
	{
		if(Progress <= (EndProgressProportion + MiddleProgressProportion))
		{
			BeginningPieceProgress = 0;
		}
		else
		{
			BeginningPieceProgress = (Progress - EndProgressProportion - MiddleProgressProportion) / EndProgressProportion;
		}
	}
	// empty
	Graphics()->WrapClamp();
	Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarEmptyRight);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
	// Subset: btm_r, top_r, top_m, btm_m | it is mirrored on the horizontal axe and rotated 90 degrees counterclockwise
	Graphics()->QuadsSetSubsetFree(1, 1, 1, 0, ProgPct - ProgPct * (1.0f - BeginningPieceProgress), 0, ProgPct - ProgPct * (1.0f - BeginningPieceProgress), 1);
	IGraphics::CQuadItem QuadEmptyBeginning(x, y, BarWidth, EndRestHeight + EndProgressHeight * (1.0f - BeginningPieceProgress));
	Graphics()->QuadsDrawTL(&QuadEmptyBeginning, 1);
	Graphics()->QuadsEnd();
	// full
	if(BeginningPieceProgress > 0.0f)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarFullLeft);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
		// Subset: btm_m, top_m, top_r, btm_r | it is rotated 90 degrees clockwise
		Graphics()->QuadsSetSubsetFree(RestPct + ProgPct * (1.0f - BeginningPieceProgress), 1, RestPct + ProgPct * (1.0f - BeginningPieceProgress), 0, 1, 0, 1, 1);
		IGraphics::CQuadItem QuadFullBeginning(x, y + (EndRestHeight + EndProgressHeight * (1.0f - BeginningPieceProgress)), BarWidth, EndProgressHeight * BeginningPieceProgress);
		Graphics()->QuadsDrawTL(&QuadFullBeginning, 1);
		Graphics()->QuadsEnd();
	}

	// middle piece
	y += EndHeight;

	float MiddlePieceProgress = 1;
	if(Progress <= EndProgressProportion + MiddleProgressProportion)
	{
		if(Progress <= EndProgressProportion)
		{
			MiddlePieceProgress = 0;
		}
		else
		{
			MiddlePieceProgress = (Progress - EndProgressProportion) / MiddleProgressProportion;
		}
	}

	const float FullMiddleBarHeight = MiddleBarHeight * MiddlePieceProgress;
	const float EmptyMiddleBarHeight = MiddleBarHeight - FullMiddleBarHeight;

	// empty ninja bar
	if(EmptyMiddleBarHeight > 0.0f)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarEmpty);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
		// select the middle portion of the sprite so we don't get edge bleeding
		if(EmptyMiddleBarHeight <= EndHeight)
		{
			// prevent pixel puree, select only a small slice
			// Subset: btm_r, top_r, top_m, btm_m | it is mirrored on the horizontal axe and rotated 90 degrees counterclockwise
			Graphics()->QuadsSetSubsetFree(1, 1, 1, 0, 1.0f - (EmptyMiddleBarHeight / EndHeight), 0, 1.0f - (EmptyMiddleBarHeight / EndHeight), 1);
		}
		else
		{
			// Subset: btm_r, top_r, top_l, btm_l | it is mirrored on the horizontal axe and rotated 90 degrees counterclockwise
			Graphics()->QuadsSetSubsetFree(1, 1, 1, 0, 0, 0, 0, 1);
		}
		IGraphics::CQuadItem QuadEmpty(x, y, BarWidth, EmptyMiddleBarHeight);
		Graphics()->QuadsDrawTL(&QuadEmpty, 1);
		Graphics()->QuadsEnd();
	}

	// full ninja bar
	Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarFull);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
	// select the middle portion of the sprite so we don't get edge bleeding
	if(FullMiddleBarHeight <= EndHeight)
	{
		// prevent pixel puree, select only a small slice
		// Subset: btm_m, top_m, top_r, btm_r | it is rotated 90 degrees clockwise
		Graphics()->QuadsSetSubsetFree(1.0f - (FullMiddleBarHeight / EndHeight), 1, 1.0f - (FullMiddleBarHeight / EndHeight), 0, 1, 0, 1, 1);
	}
	else
	{
		// Subset: btm_l, top_l, top_r, btm_r | it is rotated 90 degrees clockwise
		Graphics()->QuadsSetSubsetFree(0, 1, 0, 0, 1, 0, 1, 1);
	}
	IGraphics::CQuadItem QuadFull(x, y + EmptyMiddleBarHeight, BarWidth, FullMiddleBarHeight);
	Graphics()->QuadsDrawTL(&QuadFull, 1);
	Graphics()->QuadsEnd();

	// ending piece
	y += MiddleBarHeight;
	float EndingPieceProgress = 1;
	if(Progress <= EndProgressProportion)
	{
		EndingPieceProgress = Progress / EndProgressProportion;
	}
	// empty
	if(EndingPieceProgress < 1.0f)
	{
		Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarEmptyRight);
		Graphics()->QuadsBegin();
		Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
		// Subset: btm_l, top_l, top_m, btm_m | it is rotated 90 degrees clockwise
		Graphics()->QuadsSetSubsetFree(0, 1, 0, 0, ProgPct - ProgPct * EndingPieceProgress, 0, ProgPct - ProgPct * EndingPieceProgress, 1);
		IGraphics::CQuadItem QuadEmptyEnding(x, y, BarWidth, EndProgressHeight * (1.0f - EndingPieceProgress));
		Graphics()->QuadsDrawTL(&QuadEmptyEnding, 1);
		Graphics()->QuadsEnd();
	}
	// full
	Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudNinjaBarFullLeft);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.f, 1.f, 1.f, Alpha);
	// Subset: btm_m, top_m, top_l, btm_l | it is mirrored on the horizontal axe and rotated 90 degrees counterclockwise
	Graphics()->QuadsSetSubsetFree(RestPct + ProgPct * EndingPieceProgress, 1, RestPct + ProgPct * EndingPieceProgress, 0, 0, 0, 0, 1);
	IGraphics::CQuadItem QuadFullEnding(x, y + (EndProgressHeight * (1.0f - EndingPieceProgress)), BarWidth, EndRestHeight + EndProgressHeight * EndingPieceProgress);
	Graphics()->QuadsDrawTL(&QuadFullEnding, 1);
	Graphics()->QuadsEnd();

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->WrapNormal();
}

void CHud::RenderSpectatorCount()
{
	if(!g_Config.m_ClShowhudSpectatorCount)
	{
		return;
	}

	const bool Preview = GameClient()->m_HudEditor.IsActive();
	int Count = 0;
	if(Client()->IsSixup())
	{
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			if(i == GameClient()->m_aLocalIds[0] || (GameClient()->Client()->DummyConnected() && i == GameClient()->m_aLocalIds[1]))
				continue;

			if(Client()->m_TranslationContext.m_aClients[i].m_PlayerFlags7 & protocol7::PLAYERFLAG_WATCHING)
			{
				Count++;
			}
		}
	}
	else
	{
		const CNetObj_SpectatorCount *pSpectatorCount = GameClient()->m_Snap.m_pSpectatorCount;
		if(!pSpectatorCount)
		{
			m_LastSpectatorCountTick = Client()->GameTick(g_Config.m_ClDummy);
			return;
		}
		Count = pSpectatorCount->m_NumSpectators;
	}

	if(Count == 0 && !Preview)
	{
		m_LastSpectatorCountTick = Client()->GameTick(g_Config.m_ClDummy);
		return;
	}
	if(Count == 0 && Preview)
		Count = 8;

	// 1 second delay
	if(qm_race_timing::TickDifference(Client()->GameTick(g_Config.m_ClDummy), m_LastSpectatorCountTick) < Client()->GameTickSpeed())
		return;

	char aBuf[16];
	str_format(aBuf, sizeof(aBuf), "%d", Count);

	float StartX = 0.0f;
	float StartY = 0.0f;
	if(!g_Config.m_QmHudIslandEnabled)
	{
		const float Fontsize = 6.0f;
		const float BoxHeight = 14.0f;
		const float BoxWidth = 13.0f + TextRender()->TextWidth(Fontsize, aBuf);

		if(m_MovementInfoBoxValid)
		{
			StartX = m_MovementInfoBoxX + m_MovementInfoBoxW - BoxWidth;
			StartY = m_MovementInfoBoxY - BoxHeight - 4.0f;
		}
		else
		{
			StartX = m_Width - BoxWidth;
			StartY = 285.0f - BoxHeight - 4.0f;
			if(g_Config.m_ClShowhudPlayerPosition || g_Config.m_ClShowhudPlayerSpeed || g_Config.m_ClShowhudPlayerAngle)
				StartY -= 4.0f;
			StartY -= GetMovementInformationBoxHeight();

			if(g_Config.m_ClShowhudScore)
				StartY -= 56.0f;

			if(g_Config.m_ClShowhudDummyActions && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) && Client()->DummyConnected())
				StartY -= 29.0f + 4.0f;
		}

		StartX = std::clamp(StartX, 0.0f, std::max(0.0f, m_Width - BoxWidth));
		StartY = std::max(0.0f, StartY);
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::SpectatorCount, {StartX, StartY, BoxWidth, BoxHeight});

		Graphics()->DrawRect(StartX, StartY, BoxWidth, BoxHeight, ui_token::color::SURFACE_GLASS, HudEditorScope.m_Corners, ui_token::radius::BASE);

		const float y = StartY + BoxHeight / 3.0f;
		const float x = StartX + 2.0f;

		Ui()->DrawQmIconAt(x, y, Fontsize, EQmIcon::EYE, FontIcons::FONT_ICON_EYE, TextRender()->GetTextColor());
		TextRender()->Text(x + Fontsize + 3.0f, y, Fontsize, aBuf, -1.0f);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}
	else
	{
		const float Fontsize = 5.0f;
		const float BoxHeight = 12.5f;
		const float IconWidth = Fontsize;
		const float TextWidth = TextRender()->TextWidth(Fontsize, aBuf);
		const float BoxWidth = IconWidth + 3.0f + TextWidth + 10.0f;

		const float TimeAnchorX = (m_Width / 7.0f) * 3.0f;
		char aTimeStr[16];
		QmFormatLocalTime(aTimeStr, sizeof(aTimeStr), g_Config.m_QmShowLocalTimeSeconds != 0);
		const float TimeWidth = std::round(TextRender()->TextBoundingBox(5.0f, aTimeStr).m_W);
		const float TimeLeft = TimeAnchorX - (TimeWidth + 15.0f);
		StartX = TimeLeft - 5.0f - BoxWidth;
		StartY = 0.0f;
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::SpectatorCount, {StartX, StartY, BoxWidth, BoxHeight});

		Graphics()->DrawRect(StartX, StartY, BoxWidth, BoxHeight, ui_token::color::SURFACE_GLASS, HudEditorScope.m_Corners, ui_token::radius::BASE);

		const float y = StartY + (BoxHeight - Fontsize) / 2.0f;
		float x = StartX + 5.0f;

		Ui()->DrawQmIconAt(x, y, Fontsize, EQmIcon::EYE, FontIcons::FONT_ICON_EYE, TextRender()->GetTextColor());
		x += IconWidth + 3.0f;
		TextRender()->Text(x, y, Fontsize, aBuf, -1.0f);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}
}

void CHud::RenderDummyActions()
{
	if(!g_Config.m_ClShowhudDummyActions || (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) || !Client()->DummyConnected())
	{
		return;
	}

	// render small dummy actions hud
	const float BoxHeight = 29.0f;
	const float BoxWidth = 16.0f;

	float StartX = m_Width - BoxWidth;
	float StartY = 285.0f - BoxHeight - 4; // 距离显示下一个还有4个单位；

	if(g_Config.m_ClShowhudScore)
	{
		StartY -= 56;
	}

	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::DummyActions, {StartX, StartY, BoxWidth, BoxHeight});

	Graphics()->DrawRect(StartX, StartY, BoxWidth, BoxHeight, ResolveConfiguredInterfaceSurface(), HudEditorScope.m_Corners, ui_token::radius::BASE);

	float y = StartY + 2;
	float x = StartX + 2;
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.4f);
	if(g_Config.m_ClDummyHammer)
	{
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
	Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudDummyHammer);
	Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_DummyHammerOffset, x, y);
	y += 13;
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.4f);
	if(g_Config.m_ClDummyCopyMoves)
	{
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	}
	Graphics()->TextureSet(GameClient()->m_HudSkin.m_SpriteHudDummyCopy);
	Graphics()->RenderQuadContainerAsSprite(m_HudQuadContainerIndex, m_DummyCopyOffset, x, y);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

namespace
{
	// 内置状态行的语义配色档位。
	enum class EQmBindStatusTone
	{
		NONE = 0,
		OK,
		WARNING,
		DANGER,
	};

	// 内置状态行标识。
	enum class EQmBindStatusLine
	{
		KEY_STICKING = 0,
		HAMMER,
		DUMMY_CONTROL,
		DUMMY_COPY,
	};

	EQmBindStatusTone ResolveBuiltinBindStatusTone(EQmBindStatusLine Line, int Value)
	{
		switch(Line)
		{
		case EQmBindStatusLine::KEY_STICKING:
			switch(Value)
			{
			case 0: return EQmBindStatusTone::OK;
			case 1: return EQmBindStatusTone::DANGER;
			case 2: return EQmBindStatusTone::WARNING;
			default: return EQmBindStatusTone::NONE;
			}
		case EQmBindStatusLine::HAMMER:
			switch(Value)
			{
			case 0: return EQmBindStatusTone::OK;
			case 1: return EQmBindStatusTone::DANGER;
			case 2:
			case 3:
			case 4: return EQmBindStatusTone::WARNING;
			default: return EQmBindStatusTone::NONE;
			}
		case EQmBindStatusLine::DUMMY_CONTROL:
		case EQmBindStatusLine::DUMMY_COPY:
			return Value != 0 ? EQmBindStatusTone::OK : EQmBindStatusTone::DANGER;
		}
		return EQmBindStatusTone::NONE;
	}

	struct SKeyStatusLines
	{
		const char *m_pKeyStatusText;
		bool m_ShowKey;
		EQmBindStatusTone m_KeyTone;
		char m_aHammerLine[64];
		bool m_ShowHammer;
		EQmBindStatusTone m_HammerTone;
		char m_aControlLine[64];
		bool m_ShowControl;
		EQmBindStatusTone m_ControlTone;
		char m_aSyncLine[64];
		bool m_ShowSync;
		EQmBindStatusTone m_SyncTone;
	};

	struct SKeyStatusLayout
	{
		float m_X;
		float m_Y;
		float m_W;
		float m_H;
		float m_FontSize;
		float m_LineHeight;
		float m_PaddingX;
		float m_PaddingY;
	};

	constexpr float KEY_STATUS_RIGHT_MARGIN = 0.0f;

	// 关闭彩虹色 HUD 时按状态语义着色：开/正常=绿，关/DF=红，警示=黄，未分类沿用默认文字色
	ColorRGBA KeyStatusToneColor(EQmBindStatusTone Tone, ColorRGBA DefaultColor)
	{
		switch(Tone)
		{
		case EQmBindStatusTone::OK: return ui_token::color::SUCCESS;
		case EQmBindStatusTone::WARNING: return ui_token::color::WARNING;
		case EQmBindStatusTone::DANGER: return ui_token::color::DANGER;
		case EQmBindStatusTone::NONE: return DefaultColor;
		}
		return DefaultColor;
	}

	SKeyStatusLines GetKeyStatusLines(const CGameClient *pGameClient)
	{
		SKeyStatusLines Lines{};
		Lines.m_ShowKey = g_Config.m_ClShowhudKeyStatusReset != 0;
		Lines.m_ShowHammer = g_Config.m_ClShowhudKeyStatusHammer != 0;
		Lines.m_ShowControl = g_Config.m_ClShowhudKeyStatusControl != 0;
		Lines.m_ShowSync = g_Config.m_ClShowhudKeyStatusSync != 0;
		const CGameClient::SDemoHudPlaybackState *pDemoState = pGameClient != nullptr ? pGameClient->DemoHudPlaybackState() : nullptr;
		const int DummyResetOnSwitch = pDemoState != nullptr ? pDemoState->m_DummyResetOnSwitch : g_Config.m_ClDummyResetOnSwitch;
		const int DeepflyMode = pDemoState != nullptr ? pDemoState->m_DeepflyMode : g_Config.m_QmDeepflyMode;
		const bool DummyControl = pDemoState != nullptr ? pDemoState->m_DummyControl : g_Config.m_ClDummyControl != 0;
		const bool DummyCopyMoves = pDemoState != nullptr ? pDemoState->m_DummyCopyMoves : g_Config.m_ClDummyCopyMoves != 0;

		if(Lines.m_ShowKey)
		{
			Lines.m_KeyTone = ResolveBuiltinBindStatusTone(EQmBindStatusLine::KEY_STICKING, DummyResetOnSwitch);
			Lines.m_pKeyStatusText = Localize("Key Sticking: ?");
			if(DummyResetOnSwitch == 0)
				Lines.m_pKeyStatusText = Localize("Key Sticking: On");
			else if(DummyResetOnSwitch == 1)
				Lines.m_pKeyStatusText = Localize("Key Sticking: Off");
			else if(DummyResetOnSwitch == 2)
				Lines.m_pKeyStatusText = Localize("Key Sticking: Reset Self");
		}

		if(Lines.m_ShowHammer)
		{
			Lines.m_HammerTone = ResolveBuiltinBindStatusTone(EQmBindStatusLine::HAMMER, DeepflyMode);
			const char *pHammerState = Localize("Normal");
			if(DeepflyMode == 1)
				pHammerState = Localize("DF");
			else if(DeepflyMode == 2)
				pHammerState = Localize("HDF");
			else if(DeepflyMode == 3)
				pHammerState = Localize("Custom");
			else if(DeepflyMode == DEEPFLY_MODE_PF)
				pHammerState = Localize("PF");
			str_format(Lines.m_aHammerLine, sizeof(Lines.m_aHammerLine), Localize("Hammer: %s"), pHammerState);
		}

		if(Lines.m_ShowControl)
		{
			Lines.m_ControlTone = ResolveBuiltinBindStatusTone(EQmBindStatusLine::DUMMY_CONTROL, DummyControl ? 1 : 0);
			const char *pControlState = DummyControl ? Localize("On") : Localize("Off");
			str_format(Lines.m_aControlLine, sizeof(Lines.m_aControlLine), Localize("Dummy Control: %s"), pControlState);
		}

		if(Lines.m_ShowSync)
		{
			Lines.m_SyncTone = ResolveBuiltinBindStatusTone(EQmBindStatusLine::DUMMY_COPY, DummyCopyMoves ? 1 : 0);
			const char *pSyncState = DummyCopyMoves ? Localize("On") : Localize("Off");
			// 对应 cl_dummy_copy_moves：英文用 Dummy copy，中文术语「分身同步」
			str_format(Lines.m_aSyncLine, sizeof(Lines.m_aSyncLine), Localize("Dummy copy: %s"), pSyncState);
		}

		return Lines;
	}

	SKeyStatusLayout GetKeyStatusLayout(ITextRender *pTextRender, const SKeyStatusLines &Lines, float HudWidth)
	{
		SKeyStatusLayout Layout{};
		Layout.m_FontSize = 7.0f;
		Layout.m_LineHeight = 9.0f;
		Layout.m_PaddingX = 4.0f;
		Layout.m_PaddingY = 3.0f;
		Layout.m_Y = 38.0f;

		int LineCount = 0;
		float MaxWidth = 0.0f;
		if(Lines.m_ShowKey)
		{
			MaxWidth = std::max(MaxWidth, pTextRender->TextWidth(Layout.m_FontSize, Lines.m_pKeyStatusText, -1, -1.0f));
			LineCount++;
		}
		if(Lines.m_ShowHammer)
		{
			MaxWidth = std::max(MaxWidth, pTextRender->TextWidth(Layout.m_FontSize, Lines.m_aHammerLine, -1, -1.0f));
			LineCount++;
		}
		if(Lines.m_ShowControl)
		{
			MaxWidth = std::max(MaxWidth, pTextRender->TextWidth(Layout.m_FontSize, Lines.m_aControlLine, -1, -1.0f));
			LineCount++;
		}
		if(Lines.m_ShowSync)
		{
			MaxWidth = std::max(MaxWidth, pTextRender->TextWidth(Layout.m_FontSize, Lines.m_aSyncLine, -1, -1.0f));
			LineCount++;
		}

		if(LineCount == 0)
		{
			Layout.m_W = 0.0f;
			Layout.m_H = 0.0f;
			return Layout;
		}

		Layout.m_W = MaxWidth + Layout.m_PaddingX * 2.0f;
		Layout.m_H = Layout.m_LineHeight * (float)LineCount + Layout.m_PaddingY * 2.0f;
		const float MaxX = std::max(HudWidth - Layout.m_W, 0.0f);
		Layout.m_X = std::clamp(HudWidth - Layout.m_W - KEY_STATUS_RIGHT_MARGIN, 0.0f, MaxX);
		return Layout;
	}
}

void CHud::RenderKeyStatus()
{
	const SKeyStatusLines Lines = GetKeyStatusLines(GameClient());
	const SKeyStatusLayout Layout = GetKeyStatusLayout(TextRender(), Lines, m_Width);
	if(Layout.m_H <= 0.0f)
		return;

	const CUIRect KeyStatusRect{Layout.m_X, Layout.m_Y, Layout.m_W, Layout.m_H};
	Ui()->RenderGaussianBlur(KeyStatusRect, 1.0f, IGraphics::CORNER_ALL, ui_token::radius::BASE);
	SRoundedSurfaceParams KeyStatusSurface;
	KeyStatusSurface.m_Radius = ui_token::radius::BASE;
	KeyStatusSurface.m_Corners = IGraphics::CORNER_ALL;
	DrawRoundedSurface(Ui(), KeyStatusRect, ui_token::color::SURFACE_GLASS, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), KeyStatusSurface);

	float TextX = Layout.m_X + Layout.m_PaddingX;
	float TextY = Layout.m_Y + Layout.m_PaddingY;

	const float KeyTime = Client()->GlobalTime();
	const float KeyHue = std::fmod(KeyTime * 0.2f, 1.0f);
	ColorHSLA KeyRainbowHsla(KeyHue, 0.75f, 0.6f, 1.0f);
	ColorRGBA KeyRainbowColor = color_cast<ColorRGBA>(KeyRainbowHsla);

	const ColorRGBA DefaultKeyStatusColor = TextRender()->DefaultTextColor();
	// 彩虹色 HUD 开启时四项共用同一彩虹色；关闭时逐行按状态语义着色
	const auto KeyStatusLineColor = [&](EQmBindStatusTone Tone) {
		return g_Config.m_ClHudRainbowColors ? KeyRainbowColor : KeyStatusToneColor(Tone, DefaultKeyStatusColor);
	};

	if(Lines.m_ShowKey)
	{
		TextRender()->TextColor(KeyStatusLineColor(Lines.m_KeyTone));
		TextRender()->Text(TextX, TextY, Layout.m_FontSize, Lines.m_pKeyStatusText, -1.0f);
		TextY += Layout.m_LineHeight;
	}
	if(Lines.m_ShowHammer)
	{
		TextRender()->TextColor(KeyStatusLineColor(Lines.m_HammerTone));
		TextRender()->Text(TextX, TextY, Layout.m_FontSize, Lines.m_aHammerLine, -1.0f);
		TextY += Layout.m_LineHeight;
	}
	if(Lines.m_ShowControl)
	{
		TextRender()->TextColor(KeyStatusLineColor(Lines.m_ControlTone));
		TextRender()->Text(TextX, TextY, Layout.m_FontSize, Lines.m_aControlLine, -1.0f);
		TextY += Layout.m_LineHeight;
	}
	if(Lines.m_ShowSync)
	{
		TextRender()->TextColor(KeyStatusLineColor(Lines.m_SyncTone));
		TextRender()->Text(TextX, TextY, Layout.m_FontSize, Lines.m_aSyncLine, -1.0f);
	}
	TextRender()->TextColor(DefaultKeyStatusColor);
}

inline int CHud::GetDigitsIndex(int Value, int Max)
{
	if(Value < 0)
	{
		Value *= -1;
	}
	int DigitsIndex = std::log10((Value ? Value : 1));
	if(DigitsIndex > Max)
	{
		DigitsIndex = Max;
	}
	if(DigitsIndex < 0)
	{
		DigitsIndex = 0;
	}
	return DigitsIndex;
}

inline float CHud::GetMovementInformationBoxHeight()
{
	if(GameClient()->m_Snap.m_SpecInfo.m_Active && (GameClient()->m_Snap.m_SpecInfo.m_SpectatorId == SPEC_FREEVIEW || GameClient()->m_aClients[GameClient()->m_Snap.m_SpecInfo.m_SpectatorId].m_SpecCharPresent))
		return g_Config.m_ClShowhudPlayerPosition ? 3.0f * MOVEMENT_INFORMATION_LINE_HEIGHT + 2.0f : 0.0f;
	float BoxHeight = 3.0f * MOVEMENT_INFORMATION_LINE_HEIGHT * (g_Config.m_ClShowhudPlayerPosition + g_Config.m_ClShowhudPlayerSpeed) + MOVEMENT_INFORMATION_LINE_HEIGHT * g_Config.m_ClShowhudPlayerAngle;
	// 新增玩家统计显示行（3行：存活时长、救醒/落水、出钩比例）
	if(g_Config.m_QmPlayerStatsHud)
	{
		BoxHeight += 3.0f * MOVEMENT_INFORMATION_LINE_HEIGHT;
		if(MapProgressSurface() == QmHudMapProgress::ESurface::PLAYER_STATS)
			BoxHeight += 2.0f * MOVEMENT_INFORMATION_LINE_HEIGHT;
	}
	if(g_Config.m_ClShowhudPlayerPosition || g_Config.m_ClShowhudPlayerSpeed || g_Config.m_ClShowhudPlayerAngle)
	{
		BoxHeight += 2.0f;
	}
	return BoxHeight;
}

void CHud::UpdateMovementInformationTextContainer(STextContainerIndex &TextContainer, float FontSize, float Value, float &PrevValue)
{
	Value = std::round(Value * 100.0f) / 100.0f; // Round to 2dp
	if(TextContainer.Valid() && PrevValue == Value)
		return;
	PrevValue = Value;

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%.2f", Value);

	CTextCursor Cursor;
	Cursor.m_FontSize = FontSize;
	TextRender()->RecreateTextContainer(TextContainer, &Cursor, aBuf);
}

void CHud::RenderMovementInformationTextContainer(STextContainerIndex &TextContainer, const ColorRGBA &Color, float X, float Y)
{
	if(TextContainer.Valid())
	{
		TextRender()->RenderTextContainer(TextContainer, Color, TextRender()->DefaultTextOutlineColor(), X - TextRender()->GetBoundingBoxTextContainer(TextContainer).m_W, Y);
	}
}

CHud::CMovementInformation CHud::GetMovementInformation(int ClientId, int Conn) const
{
	CMovementInformation Out;
	if(ClientId == SPEC_FREEVIEW)
	{
		Out.m_Pos = GameClient()->m_Camera.m_Center / 32.0f;
	}
	else if(GameClient()->m_aClients[ClientId].m_SpecCharPresent)
	{
		Out.m_Pos = GameClient()->m_aClients[ClientId].m_SpecChar / 32.0f;
	}
	else
	{
		const CNetObj_Character *pPrevChar = &GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev;
		const CNetObj_Character *pCurChar = &GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
		const float IntraTick = Client()->IntraGameTick(Conn);

		// To make the player position relative to blocks we need to divide by the block size
		Out.m_Pos = mix(vec2(pPrevChar->m_X, pPrevChar->m_Y), vec2(pCurChar->m_X, pCurChar->m_Y), IntraTick) / 32.0f;

		const vec2 Vel = mix(vec2(pPrevChar->m_VelX, pPrevChar->m_VelY), vec2(pCurChar->m_VelX, pCurChar->m_VelY), IntraTick);

		float VelspeedX = Vel.x / 256.0f * Client()->GameTickSpeed();
		if(Vel.x >= -1.0f && Vel.x <= 1.0f)
		{
			VelspeedX = 0.0f;
		}
		float VelspeedY = Vel.y / 256.0f * Client()->GameTickSpeed();
		if(Vel.y >= -128.0f && Vel.y <= 128.0f)
		{
			VelspeedY = 0.0f;
		}
		// We show the speed in Blocks per Second (Bps) and therefore have to divide by the block size
		Out.m_Speed.x = VelspeedX / 32.0f;
		float VelspeedLength = length(vec2(Vel.x, Vel.y) / 256.0f) * Client()->GameTickSpeed();
		// Todo: Use Velramp tuning of each individual player
		// Since these tuning parameters are almost never changed, the default values are sufficient in most cases
		float Ramp = VelocityRamp(VelspeedLength, GameClient()->m_aTuning[Conn].m_VelrampStart, GameClient()->m_aTuning[Conn].m_VelrampRange, GameClient()->m_aTuning[Conn].m_VelrampCurvature);
		Out.m_Speed.x *= Ramp;
		Out.m_Speed.y = VelspeedY / 32.0f;

		float Angle = GameClient()->m_Players.GetPlayerTargetAngle(pPrevChar, pCurChar, ClientId, IntraTick);
		if(Angle < 0.0f)
		{
			Angle += 2.0f * pi;
		}
		Out.m_Angle = Angle * 180.0f / pi;
	}
	return Out;
}

void CHud::RenderMovementInformation()
{
	m_MovementInfoBoxValid = false;

	const int ClientId = GameClient()->m_Snap.m_SpecInfo.m_Active ? GameClient()->m_Snap.m_SpecInfo.m_SpectatorId : GameClient()->m_Snap.m_LocalClientId;
	const bool FastPracticeParticipant = GameClient()->m_FastPractice.IsPracticeParticipant(ClientId);
	const bool PosOnly = ClientId == SPEC_FREEVIEW || (GameClient()->m_aClients[ClientId].m_SpecCharPresent);
	const bool ShowPosition = g_Config.m_ClShowhudPlayerPosition;
	const bool ShowSpeed = !PosOnly && (g_Config.m_ClShowhudPlayerSpeed || FastPracticeParticipant);
	const bool ShowAngle = !PosOnly && g_Config.m_ClShowhudPlayerAngle;
	const bool ShowStats = !PosOnly && g_Config.m_QmPlayerStatsHud;
	const bool ShowMovementInfo = ShowPosition || ShowSpeed || ShowAngle || ShowStats;

	const float LineSpacer = 1.0f; // above and below each entry
	const float Fontsize = 6.0f;
	const float KeyStatusGap = 2.0f;

	const SKeyStatusLines KeyStatusLines = GetKeyStatusLines(GameClient());

	const SKeyStatusLayout KeyStatusLayout = GetKeyStatusLayout(TextRender(), KeyStatusLines, m_Width);
	const bool ShowKeyStatus = KeyStatusLayout.m_H > 0.0f;

	float MovementBoxHeight = ShowMovementInfo ? GetMovementInformationBoxHeight() : 0.0f;
	bool HasDummyInfo = false;
	CMovementInformation DummyInfo{};

	if(ShowMovementInfo && Client()->DummyConnected())
	{
		int DummyClientId = -1;

		if(GameClient()->m_Snap.m_SpecInfo.m_Active)
		{
			const int SpectId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;

			if(SpectId == GameClient()->m_aLocalIds[0])
			{
				DummyClientId = GameClient()->m_aLocalIds[1];
			}
			else if(SpectId == GameClient()->m_aLocalIds[1])
			{
				DummyClientId = GameClient()->m_aLocalIds[0];
			}
			else
			{
				DummyClientId = GameClient()->m_aLocalIds[1 - (g_Config.m_ClDummy ? 1 : 0)];
			}
		}
		else
		{
			DummyClientId = GameClient()->m_aLocalIds[1 - (g_Config.m_ClDummy ? 1 : 0)];
		}

		if(DummyClientId >= 0 && DummyClientId < MAX_CLIENTS &&
			GameClient()->m_aClients[DummyClientId].m_Active)
		{
			DummyInfo = GetMovementInformation(
				DummyClientId,
				DummyClientId == GameClient()->m_aLocalIds[1]);
			HasDummyInfo = true;
		}
	}

	const bool ShowDummyPos = HasDummyInfo && ShowPosition && g_Config.m_QmShowhudDummyPosition;
	const bool ShowDummySpeed = HasDummyInfo && ShowSpeed && g_Config.m_QmShowhudDummySpeed;
	const bool ShowDummyAngle = HasDummyInfo && ShowAngle && g_Config.m_QmShowhudDummyAngle;

	if(ShowDummyPos)
		MovementBoxHeight += 2.0f * MOVEMENT_INFORMATION_LINE_HEIGHT;
	if(ShowDummySpeed)
		MovementBoxHeight += 2.0f * MOVEMENT_INFORMATION_LINE_HEIGHT;
	if(ShowDummyAngle)
		MovementBoxHeight += 1.0f * MOVEMENT_INFORMATION_LINE_HEIGHT;

	float BoxWidth = 62.0f;
	BoxWidth = std::max(BoxWidth, KeyStatusLayout.m_W);

	float BoxHeight = 0.0f;
	if(ShowKeyStatus)
		BoxHeight += KeyStatusLayout.m_H;
	if(ShowMovementInfo && MovementBoxHeight > 0.0f)
	{
		if(ShowKeyStatus)
			BoxHeight += KeyStatusGap;
		BoxHeight += MovementBoxHeight;
	}
	if(BoxHeight <= 0.0f)
		return;

	const bool ShowDummyActionsHud = g_Config.m_ClShowhudDummyActions &&
					 !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) &&
					 Client()->DummyConnected();
	const float DummyActionsReserveY = ShowDummyActionsHud ? (29.0f + 4.0f) : 0.0f;

	const float MaxStartX = std::max(0.0f, m_Width - BoxWidth);
	float StartX = std::clamp(m_Width - BoxWidth - KEY_STATUS_RIGHT_MARGIN, 0.0f, MaxStartX);
	float StartY = 285.0f - BoxHeight - 4.0f;
	if(g_Config.m_ClShowhudScore)
	{
		StartY -= 56.0f;
	}
	StartY -= DummyActionsReserveY;
	if(StartY < 0.0f)
		StartY = 0.0f;

	m_MovementInfoBoxValid = true;
	m_MovementInfoBoxX = StartX;
	m_MovementInfoBoxY = StartY;
	m_MovementInfoBoxW = BoxWidth;
	m_MovementInfoBoxH = BoxHeight;
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::MovementInfo, {StartX, StartY, BoxWidth, BoxHeight});

	// 右侧 DDRace HUD Pro 岛（坐标 / 速度 / 角度 / 卡键状态）此前只有一层硬边半透明底，
	// 世界背景直接透过文字，和旁边已经模糊过的 HUD 面板不是同一种玻璃。整块先模糊再铺底：
	// 岛内所有行共用同一个矩形，避免上半模糊、下半清晰的分缝。
	Ui()->RenderGaussianBlur({StartX, StartY, BoxWidth, BoxHeight}, 1.0f, HudEditorScope.m_Corners, ui_token::radius::BASE);
	DrawRoundedSurface(Ui(), CUIRect{StartX, StartY, BoxWidth, BoxHeight}, ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), ColorRGBA(), ui_token::radius::BASE, 0.0f, HudEditorScope.m_Corners);

	// 标签和按键状态通常会连续多帧保持不变。拖动与彩虹变色时不缓存逐帧不同的文字。
	const ITextRender::CScopedDrawCache MovementTextCache(*TextRender(), !GameClient()->m_HudEditor.IsActive() && !(g_Config.m_ClHudRainbowColors && (ShowStats || ShowKeyStatus)));
	const bool HasMovementContent = ShowMovementInfo && MovementBoxHeight > 0.0f;
	if(HasMovementContent)
	{
		const CMovementInformation Info = GetMovementInformation(ClientId, g_Config.m_ClDummy);

		float y = StartY + LineSpacer * 2.0f;
		const float LeftX = StartX + 2.0f;
		const float RightX = StartX + BoxWidth - 2.0f;

		if(ShowPosition)
		{
			TextRender()->Text(LeftX, y, Fontsize, Localize("Position:"), -1.0f);
			y += MOVEMENT_INFORMATION_LINE_HEIGHT;

			TextRender()->Text(LeftX, y, Fontsize, "X:", -1.0f);
			UpdateMovementInformationTextContainer(m_aPlayerPositionContainers[0], Fontsize, Info.m_Pos.x, m_aPlayerPrevPosition[0]);

			ColorRGBA TextColor = TextRender()->DefaultTextColor();
			if(ShowDummyPos && fabsf(Info.m_Pos.x - DummyInfo.m_Pos.x) < 0.01f)
				TextColor = ColorRGBA(0.2f, 1.0f, 0.2f, 1.0f);

			RenderMovementInformationTextContainer(m_aPlayerPositionContainers[0], TextColor, RightX, y);
			y += MOVEMENT_INFORMATION_LINE_HEIGHT;

			TextRender()->Text(LeftX, y, Fontsize, "Y:", -1.0f);
			UpdateMovementInformationTextContainer(m_aPlayerPositionContainers[1], Fontsize, Info.m_Pos.y, m_aPlayerPrevPosition[1]);
			RenderMovementInformationTextContainer(m_aPlayerPositionContainers[1], TextRender()->DefaultTextColor(), RightX, y);
			y += MOVEMENT_INFORMATION_LINE_HEIGHT;

			if(ShowDummyPos)
			{
				char aBuf[32];

				TextRender()->Text(LeftX, y, Fontsize, "DX:", -1.0f);
				str_format(aBuf, sizeof(aBuf), "%.2f", DummyInfo.m_Pos.x);

				ColorRGBA DummyTextColor = TextRender()->DefaultTextColor();
				if(fabsf(Info.m_Pos.x - DummyInfo.m_Pos.x) < 0.01f)
					DummyTextColor = ColorRGBA(0.2f, 1.0f, 0.2f, 1.0f);

				TextRender()->TextColor(DummyTextColor);
				TextRender()->Text(RightX - TextRender()->TextWidth(Fontsize, aBuf), y, Fontsize, aBuf, -1.0f);
				TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				TextRender()->Text(LeftX, y, Fontsize, "DY:", -1.0f);
				str_format(aBuf, sizeof(aBuf), "%.2f", DummyInfo.m_Pos.y);
				TextRender()->Text(RightX - TextRender()->TextWidth(Fontsize, aBuf), y, Fontsize, aBuf, -1.0f);
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;
			}
		}

		if(!PosOnly)
		{
			if(ShowSpeed)
			{
				TextRender()->Text(LeftX, y, Fontsize, Localize("Speed:"), -1.0f);
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				const char aaCoordinates[][4] = {"X:", "Y:"};
				for(int i = 0; i < 2; i++)
				{
					ColorRGBA Color(1.0f, 1.0f, 1.0f, 1.0f);
					if(m_aLastPlayerSpeedChange[i] == ESpeedChange::INCREASE)
						Color = ColorRGBA(0.0f, 1.0f, 0.0f, 1.0f);
					if(m_aLastPlayerSpeedChange[i] == ESpeedChange::DECREASE)
						Color = ColorRGBA(1.0f, 0.5f, 0.5f, 1.0f);
					TextRender()->Text(LeftX, y, Fontsize, aaCoordinates[i], -1.0f);
					UpdateMovementInformationTextContainer(m_aPlayerSpeedTextContainers[i], Fontsize, i == 0 ? Info.m_Speed.x : Info.m_Speed.y, m_aPlayerPrevSpeed[i]);
					RenderMovementInformationTextContainer(m_aPlayerSpeedTextContainers[i], Color, RightX, y);
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;
				}

				if(ShowDummySpeed)
				{
					char aBuf[32];

					TextRender()->Text(LeftX, y, Fontsize, "DX:", -1.0f);
					str_format(aBuf, sizeof(aBuf), "%.2f", DummyInfo.m_Speed.x);
					TextRender()->Text(RightX - TextRender()->TextWidth(Fontsize, aBuf), y, Fontsize, aBuf, -1.0f);
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;

					TextRender()->Text(LeftX, y, Fontsize, "DY:", -1.0f);
					str_format(aBuf, sizeof(aBuf), "%.2f", DummyInfo.m_Speed.y);
					TextRender()->Text(RightX - TextRender()->TextWidth(Fontsize, aBuf), y, Fontsize, aBuf, -1.0f);
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;
				}

				TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
			}

			if(ShowAngle)
			{
				TextRender()->Text(LeftX, y, Fontsize, Localize("Angle:"), -1.0f);
				UpdateMovementInformationTextContainer(m_PlayerAngleTextContainerIndex, Fontsize, Info.m_Angle, m_PlayerPrevAngle);
				RenderMovementInformationTextContainer(m_PlayerAngleTextContainerIndex, TextRender()->DefaultTextColor(), RightX, y);
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				if(ShowDummyAngle)
				{
					char aBuf[32];

					TextRender()->Text(LeftX, y, Fontsize, "DA:", -1.0f);
					str_format(aBuf, sizeof(aBuf), "%.2f", DummyInfo.m_Angle);
					TextRender()->Text(RightX - TextRender()->TextWidth(Fontsize, aBuf), y, Fontsize, aBuf, -1.0f);
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;
				}
			}

			// 玩家统计HUD显示
			if(ShowStats)
			{
				const auto &Stats = GameClient()->m_QmPlayerStats.GetPlayerStats(g_Config.m_ClDummy);
				int TickSpeed = Client()->GameTickSpeed();
				char aBuf[128];

				// 彩虹动态颜色
				const float StatsTime = Client()->GlobalTime();
				const float StatsHue = std::fmod(StatsTime * 0.2f + 0.1f, 1.0f);
				ColorHSLA RainbowHsla(StatsHue, 0.75f, 0.6f, 1.0f);
				ColorRGBA RainbowColor = color_cast<ColorRGBA>(RainbowHsla);
				const ColorRGBA DefaultHudTextColor = TextRender()->DefaultTextColor();

				// 平均/最大存活时长
				float AvgAlive = Stats.GetAverageAliveTime(TickSpeed);
				float MaxAlive = Stats.GetMaxAliveTime(TickSpeed);
				str_format(aBuf, sizeof(aBuf), Localize("Alive: %.1fs/%.1fs"), AvgAlive, MaxAlive);
				TextRender()->TextColor(g_Config.m_ClHudRainbowColors ? RainbowColor : DefaultHudTextColor);
				TextRender()->Text(LeftX, y, Fontsize, aBuf, -1.0f);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				// 被救醒次数/落水次数
				const float Hue2 = std::fmod(StatsTime * 0.2f + 0.2f, 1.0f);
				ColorHSLA RainbowHsla2(Hue2, 0.75f, 0.6f, 1.0f);
				ColorRGBA RainbowColor2 = color_cast<ColorRGBA>(RainbowHsla2);
				str_format(aBuf, sizeof(aBuf), Localize("Rescue/Freeze: %d/%d"), Stats.m_RescueCount, Stats.m_FreezeCount);
				TextRender()->TextColor(g_Config.m_ClHudRainbowColors ? RainbowColor2 : DefaultHudTextColor);
				TextRender()->Text(LeftX, y, Fontsize, aBuf, -1.0f);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				// 左侧/右侧出钩比例
				const float Hue3 = std::fmod(StatsTime * 0.2f + 0.3f, 1.0f);
				ColorHSLA RainbowHsla3(Hue3, 0.75f, 0.6f, 1.0f);
				ColorRGBA RainbowColor3 = color_cast<ColorRGBA>(RainbowHsla3);
				float LeftRatio = Stats.GetHookLeftRatio() * 100.0f;
				float RightRatio = Stats.GetHookRightRatio() * 100.0f;
				str_format(aBuf, sizeof(aBuf), Localize("Hooking L/R: %.0f%%/%.0f%%"), LeftRatio, RightRatio);
				TextRender()->TextColor(g_Config.m_ClHudRainbowColors ? RainbowColor3 : DefaultHudTextColor);
				TextRender()->Text(LeftX, y, Fontsize, aBuf, -1.0f);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
				y += MOVEMENT_INFORMATION_LINE_HEIGHT;

				if(MapProgressSurface() == QmHudMapProgress::ESurface::PLAYER_STATS)
				{
					const int DummyIndex = g_Config.m_ClDummy ? 1 : 0;
					const bool HasProgress = GameClient()->m_QmGores.HasGoresMapProgress(DummyIndex);
					const float Progress = HasProgress ? GameClient()->m_QmGores.GetGoresMapProgress(DummyIndex) : 0.0f;

					if(HasProgress)
						str_format(aBuf, sizeof(aBuf), Localize("Map Progress: %.1f%%"), Progress * 100.0f);
					else
						str_copy(aBuf, Localize("Map Progress: --"));

					const float Hue4 = std::fmod(StatsTime * 0.2f + 0.4f, 1.0f);
					ColorHSLA RainbowHsla4(Hue4, 0.75f, 0.6f, 1.0f);
					ColorRGBA RainbowColor4 = color_cast<ColorRGBA>(RainbowHsla4);
					const ColorRGBA ProgressColor = g_Config.m_ClHudRainbowColors ? RainbowColor4 : color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmPlayerStatsMapProgressColor, true));
					TextRender()->TextColor(g_Config.m_ClHudRainbowColors ? RainbowColor4 : DefaultHudTextColor);
					TextRender()->Text(LeftX, y, Fontsize, aBuf, -1.0f);
					TextRender()->TextColor(TextRender()->DefaultTextColor());
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;

					const float BarWidth = 42.0f;
					const float BarHeight = 3.0f;
					const float BarX = RightX - BarWidth;
					const float BarY = y + (MOVEMENT_INFORMATION_LINE_HEIGHT - BarHeight) * 0.5f;
					Graphics()->DrawRect(BarX, BarY, BarWidth, BarHeight, ColorRGBA(1.0f, 1.0f, 1.0f, 0.18f), IGraphics::CORNER_ALL, 1.0f);
					if(HasProgress)
						Graphics()->DrawRect(BarX, BarY, BarWidth * std::clamp(Progress, 0.0f, 1.0f), BarHeight, ProgressColor.WithAlpha(0.85f), IGraphics::CORNER_ALL, 1.0f);
					y += MOVEMENT_INFORMATION_LINE_HEIGHT;
				}
			}
		}
	}

	if(ShowKeyStatus)
	{
		float KeyStatusY = StartY + BoxHeight - KeyStatusLayout.m_H;
		float KeyTextX = StartX + KeyStatusLayout.m_PaddingX;
		float KeyTextY = KeyStatusY + KeyStatusLayout.m_PaddingY;

		const float KeyTime = Client()->GlobalTime();
		const float KeyHue = std::fmod(KeyTime * 0.2f, 1.0f);
		ColorHSLA KeyRainbowHsla(KeyHue, 0.75f, 0.6f, 1.0f);
		ColorRGBA KeyRainbowColor = color_cast<ColorRGBA>(KeyRainbowHsla);

		const ColorRGBA DefaultKeyStatusColor = TextRender()->DefaultTextColor();
		// 彩虹色 HUD 开启时所有行共用同一彩虹色；关闭时内置行按状态语义着色。
		const auto KeyStatusLineColor = [&](EQmBindStatusTone Tone) {
			return g_Config.m_ClHudRainbowColors ? KeyRainbowColor : KeyStatusToneColor(Tone, DefaultKeyStatusColor);
		};

		if(KeyStatusLines.m_ShowKey)
		{
			TextRender()->TextColor(KeyStatusLineColor(KeyStatusLines.m_KeyTone));
			TextRender()->Text(KeyTextX, KeyTextY, KeyStatusLayout.m_FontSize, KeyStatusLines.m_pKeyStatusText, -1.0f);
			KeyTextY += KeyStatusLayout.m_LineHeight;
		}
		if(KeyStatusLines.m_ShowHammer)
		{
			TextRender()->TextColor(KeyStatusLineColor(KeyStatusLines.m_HammerTone));
			TextRender()->Text(KeyTextX, KeyTextY, KeyStatusLayout.m_FontSize, KeyStatusLines.m_aHammerLine, -1.0f);
			KeyTextY += KeyStatusLayout.m_LineHeight;
		}
		if(KeyStatusLines.m_ShowControl)
		{
			TextRender()->TextColor(KeyStatusLineColor(KeyStatusLines.m_ControlTone));
			TextRender()->Text(KeyTextX, KeyTextY, KeyStatusLayout.m_FontSize, KeyStatusLines.m_aControlLine, -1.0f);
			KeyTextY += KeyStatusLayout.m_LineHeight;
		}
		if(KeyStatusLines.m_ShowSync)
		{
			TextRender()->TextColor(KeyStatusLineColor(KeyStatusLines.m_SyncTone));
			TextRender()->Text(KeyTextX, KeyTextY, KeyStatusLayout.m_FontSize, KeyStatusLines.m_aSyncLine, -1.0f);
		}
		TextRender()->TextColor(DefaultKeyStatusColor);
	}

	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderJumpHint()
{
	if(!g_Config.m_QmJumpHint)
		return;

	char aText[sizeof(g_Config.m_QmJumpHintText)];
	DecodeEscapedNewlines(g_Config.m_QmJumpHintText[0] != '\0' ? g_Config.m_QmJumpHintText : JUMP_HINT_DEFAULT_TEXT, aText, sizeof(aText));
	if(aText[0] == '\0')
		return;

	constexpr float PaddingX = 4.0f;
	constexpr float PaddingY = 3.0f;
	constexpr float LineSpacing = 0.0f;
	const float FontSize = std::clamp((float)g_Config.m_QmJumpHintSize, 1.0f, 50.0f);
	const STextBoundingBox TextBox = TextRender()->TextBoundingBox(FontSize, aText, -1, -1.0f, LineSpacing);
	const float BoxWidth = std::max(24.0f, TextBox.m_W + PaddingX * 2.0f);
	const float BoxHeight = std::max(FontSize + PaddingY * 2.0f, TextBox.m_H + PaddingY * 2.0f);
	const float MaxX = std::max(0.0f, m_Width - BoxWidth);
	const float MaxY = std::max(0.0f, m_Height - BoxHeight);
	const float StartX = std::clamp(m_Width * std::clamp(g_Config.m_QmJumpHintX, 0, 100) / 100.0f, 0.0f, MaxX);
	const float StartY = std::clamp(m_Height * std::clamp(g_Config.m_QmJumpHintY, 0, 100) / 100.0f, 0.0f, MaxY);

	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::JumpHint, {StartX, StartY, BoxWidth, BoxHeight});
	Graphics()->DrawRect(StartX, StartY, BoxWidth, BoxHeight, ui_token::color::SURFACE_GLASS, HudEditorScope.m_Corners, ui_token::radius::BASE);

	CTextCursor Cursor;
	Cursor.SetPosition(vec2(StartX + PaddingX, StartY + PaddingY));
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineSpacing = LineSpacing;
	const int TextColorConfig = g_Config.m_QmJumpHintColor == JUMP_HINT_LEGACY_BLACK_COLOR ? JUMP_HINT_DEFAULT_COLOR : g_Config.m_QmJumpHintColor;
	TextRender()->TextColor(color_cast<ColorRGBA>(ColorHSLA(TextColorConfig)));
	TextRender()->TextEx(&Cursor, aText);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderProgressBar(const CUIRect &BarRect, float Progress, const ColorRGBA &FillColor, int Corners)
{
	Progress = std::clamp(Progress, 0.0f, 1.0f);
	const float BarRadius = BarRect.h * 0.5f;
	const ColorRGBA TrackColor = LerpColor(ColorRGBA(0.02f, 0.03f, 0.03f, 0.78f), FillColor.WithAlpha(0.26f), 0.32f);
	DrawSmoothRoundedRect(Graphics(), BarRect.x, BarRect.y, BarRect.w, BarRect.h, BarRadius, TrackColor, Corners);
	const float FillWidth = BarRect.w * Progress;
	if(FillWidth > 0.0f)
		DrawSmoothRoundedRect(Graphics(), BarRect.x, BarRect.y, FillWidth, BarRect.h, BarRadius, FillColor, Corners);
}

void CHud::RenderProgressBarWithTee(const CUIRect &BarRect, float Progress, const ColorRGBA &FillColor, int TeeClientId, bool AnimateTee, int Corners)
{
	RenderProgressBar(BarRect, Progress, FillColor, Corners);

	if(!QmHudHasClientTarget(TeeClientId) || !GameClient()->m_aClients[TeeClientId].m_Active)
		return;

	CTeeRenderInfo TeeInfo = GameClient()->m_aClients[TeeClientId].m_RenderInfo;
	TeeInfo.m_Size = std::clamp(BarRect.h * 1.7f, 14.0f, 30.0f);
	const float TeePadding = TeeInfo.m_Size * 0.28f;
	const float TeeX = std::clamp(BarRect.x + BarRect.w * Progress, BarRect.x + TeePadding, BarRect.x + BarRect.w - TeePadding);
	const float TeeAnchorY = BarRect.y + BarRect.h * 0.5f - std::clamp(BarRect.h * 0.15f, 1.0f, 3.0f);
	const CAnimState *pTeeState = CAnimState::GetIdle();
	CAnimState RunState;
	if(AnimateTee)
	{
		const float RunTime = std::fmod(time_get() / (float)time_freq() * 2.5f, 1.0f);
		RunState.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);
		RunState.Add(&g_pData->m_aAnimations[ANIM_RUN_RIGHT], RunTime, 1.0f);
		pTeeState = &RunState;
	}
	vec2 OffsetToMid;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(pTeeState, &TeeInfo, OffsetToMid);
	DrawSmoothCircle(Graphics(), vec2(TeeX, TeeAnchorY), std::clamp(BarRect.h * 0.48f, 4.0f, 10.0f), FillColor.WithAlpha(0.22f));
	RenderTools()->RenderTee(pTeeState, &TeeInfo, EMOTE_NORMAL, vec2(1.0f, 0.0f), vec2(TeeX, TeeAnchorY + OffsetToMid.y));
}

void CHud::RenderMapProgressBar()
{
	const bool Preview = GameClient()->m_HudEditor.IsActive();
	if(MapProgressSurface() != QmHudMapProgress::ESurface::STANDALONE)
		return;

	const int DummyIndex = g_Config.m_ClDummy ? 1 : 0;
	const bool HasProgress = Preview || GameClient()->m_QmGores.HasGoresMapProgress(DummyIndex);
	const float TargetProgress = Preview ? 0.426f : (HasProgress ? std::clamp(GameClient()->m_QmGores.GetGoresMapProgress(DummyIndex), 0.0f, 1.0f) : 0.0f);
	const int ProgressClientId = Preview ? -1 : GameClient()->m_QmGores.GetGoresMapProgressClientId(DummyIndex);
	auto &ProgressState = m_aMapProgress[DummyIndex];
	const bool ProgressWasInitialized = ProgressState.IsTracking(ProgressClientId);
	const float PreviousDisplayedProgress = ProgressState.Displayed();
	const float DisplayedProgress = ProgressState.Update(HasProgress, TargetProgress, GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt, ProgressClientId);
	const bool ProgressIncreased = ProgressWasInitialized && DisplayedProgress > PreviousDisplayedProgress + 0.000001f;
	const ColorRGBA ConfiguredColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmPlayerStatsMapProgressColor, true));
	const ColorRGBA FillColor = ColorRGBA(ConfiguredColor.r, ConfiguredColor.g, ConfiguredColor.b, std::clamp(std::max(ConfiguredColor.a, 0.65f), 0.0f, 1.0f));
	const ColorRGBA TextColor = LerpColor(ColorRGBA(0.92f, 0.97f, 1.0f, 1.0f), FillColor.WithAlpha(1.0f), 0.72f);

	const float WidthRatio = std::clamp(g_Config.m_QmPlayerStatsMapProgressWidth / 100.0f, 0.10f, 0.80f);
	const float BarWidth = std::clamp(m_Width * WidthRatio, 80.0f, std::max(80.0f, m_Width - 12.0f));
	const float BarHeight = (float)g_Config.m_QmPlayerStatsMapProgressHeight;
	const float RawBarX = m_Width * (g_Config.m_QmPlayerStatsMapProgressPosX / 100.0f) - BarWidth * 0.5f;
	const float RawBarY = m_Height * (g_Config.m_QmPlayerStatsMapProgressPosY / 100.0f);
	const float BarX = std::round(std::clamp(RawBarX, 6.0f, std::max(6.0f, m_Width - BarWidth - 6.0f)));
	const float BarY = std::round(std::clamp(RawBarY, 6.0f, std::max(6.0f, m_Height - BarHeight - 6.0f)));

	char aProgressText[32];
	if(HasProgress)
		str_format(aProgressText, sizeof(aProgressText), "%.1f%%", DisplayedProgress * 100.0f);
	else
		str_copy(aProgressText, "--");

	const float TextSize = std::clamp(BarHeight * 0.72f, 6.0f, 16.0f);
	const float TextWidth = TextRender()->TextWidth(TextSize, aProgressText, -1, -1.0f);
	const float TextGap = std::clamp(BarHeight * 0.35f, 2.0f, 8.0f);
	const float TextX = std::round(BarX + BarWidth * 0.5f - TextWidth * 0.5f);
	const float TextY = std::round(std::clamp(BarY - TextSize - TextGap, 2.0f, std::max(2.0f, m_Height - TextSize - 2.0f)));
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::MapProgressBar, {BarX, TextY, BarWidth, BarY + BarHeight - TextY});

	const int TeeClientId = QmHudMapProgressTeeTarget(ProgressClientId, GameClient()->m_aLocalIds[DummyIndex], GameClient()->m_Snap.m_LocalClientId);
	RenderProgressBarWithTee({BarX, BarY, BarWidth, BarHeight}, DisplayedProgress, FillColor, TeeClientId, ProgressIncreased, HudEditorScope.m_Corners);

	const unsigned int PrevTextFlags = TextRender()->GetRenderFlags();
	const ColorRGBA PrevTextColor = TextRender()->GetTextColor();
	const ColorRGBA PrevOutlineColor = TextRender()->GetTextOutlineColor();
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT);
	TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.45f);
	TextRender()->TextColor(TextColor);
	TextRender()->Text(TextX, TextY, TextSize, aProgressText, -1.0f);
	TextRender()->TextColor(PrevTextColor);
	TextRender()->TextOutlineColor(PrevOutlineColor);
	TextRender()->SetRenderFlags(PrevTextFlags);
	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::MapProgressBar, {BarX, TextY, BarWidth, BarY + BarHeight - TextY});

	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderSpectatorHud()
{
	if(!g_Config.m_ClShowhudSpectator)
		return;

	// 禅模式开启时旁观提示条彻底不画（连带不触发背景毛玻璃捕获）：判断放在绘制入口，
	// 覆盖主 HUD 路径与旁观兜底路径两个调用点。HUD 编辑器预览时豁免，与地图进度条一致。
	if(!GameClient()->m_HudEditor.IsActive() && GetQmFocusModeDecisions().m_FocusActive)
		return;

	// TClient
	float AdjustedHeight = m_Height - (g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f);
	// 手机：底部还有灵动岛和状态区，观战条往上抬、加高，别贴着屏幕边。
	// 高度给足，14 的卡片圆角才看得出来（太扁的条会被压成胶囊）。
	const float SpectatorHudHeight = QmUiMobilePlatform() ? 28.0f : 15.0f;
	float BoundsTop = AdjustedHeight - SpectatorHudHeight;
	float BoundsBottom = AdjustedHeight;
	const bool ShowAutoTag = !GameClient()->ReplaySessionStatus().ViewMode() && Client()->State() != IClient::STATE_DEMOPLAYBACK &&
				 GameClient()->m_Camera.SpectatingPlayer() &&
				 GameClient()->m_Camera.CanUseAutoSpecCamera() &&
				 g_Config.m_ClSpecAutoSync;
	if(ShowAutoTag)
	{
		BoundsTop = std::min(BoundsTop, m_Height - 12.0f);
		BoundsBottom = std::max(BoundsBottom, m_Height - 2.0f);
	}
	// draw the text
	char aBuf[128];
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		const auto &Replay = GameClient()->m_RankGhost;
		if(Replay.ViewCameraMode() == CRankGhost::EViewCameraMode::ALL_MEMBERS)
			str_copy(aBuf, Localize("Multi-View"));
		else if(Replay.ViewCameraMode() == CRankGhost::EViewCameraMode::FREE)
			str_copy(aBuf, Localize("Free-View"));
		else
		{
			char aName[MAX_NAME_LENGTH] = "";
			Replay.ViewMemberName(Replay.ViewSelectedMember(), aName, sizeof(aName));
			str_format(aBuf, sizeof(aBuf), Localize("Following %s", "Spectating"), aName);
		}
	}
	else if(GameClient()->m_MultiView.IsActivated())
	{
		str_copy(aBuf, Localize("Multi-View"));
	}
	else if(GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW)
	{
		const auto &Player = GameClient()->m_aClients[GameClient()->m_Snap.m_SpecInfo.m_SpectatorId];
		char aNameBuf[MAX_NAME_LENGTH];
		GameClient()->FormatStreamerName(Player.ClientId(), aNameBuf, sizeof(aNameBuf));
		const bool HideIdentity = GameClient()->ShouldHideStreamerIdentity(Player.ClientId());
		if(g_Config.m_ClShowIds && !HideIdentity)
			str_format(aBuf, sizeof(aBuf), Localize("Following %d: %s", "Spectating"), Player.ClientId(), aNameBuf);
		else
			str_format(aBuf, sizeof(aBuf), Localize("Following %s", "Spectating"), aNameBuf);
	}
	else
	{
		str_copy(aBuf, Localize("Free-View"));
	}
	const char *pAutoLabel = Localize("AUTO", "Spectating Camera Mode Icon");
	const float AutoLabelWidth = ShowAutoTag ? TextRender()->TextWidth(6.0f, pAutoLabel) : 0.0f;
	const float AutoTagWidth = ShowAutoTag ? 6.0f + AutoLabelWidth + 9.0f : 0.0f;
	const float SpectatorTextWidth = TextRender()->TextWidth(8.0f, aBuf);
	const auto Layout = QmSpectatorHudLayout(m_Width, SpectatorTextWidth, ShowAutoTag ? AutoTagWidth + 4.0f : 0.0f);
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::SpectatorHud, {Layout.m_Left, BoundsTop, Layout.m_Width, BoundsBottom - BoundsTop});
	const CUIRect BackgroundRect = {Layout.m_Left, AdjustedHeight - SpectatorHudHeight, Layout.m_Width, SpectatorHudHeight};
	ColorRGBA BackgroundColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiColor));
	BackgroundColor.a = std::clamp(g_Config.m_QmUiOpacity / 100.0f, 0.0f, 1.0f);
	// 手机：四角都要圆，跟计分板卡片同一档半径；编辑器里贴边时按编辑器给的角。
	const int SpectatorHudCorners = QmUiMobilePlatform() ? IGraphics::CORNER_ALL : HudEditorScope.m_Corners;
	Ui()->RenderGaussianBlur(BackgroundRect, 1.0f, SpectatorHudCorners, ui_token::radius::CARD);
	{
		SRoundedSurfaceParams SpectatorSurface;
		SpectatorSurface.m_Radius = ui_token::radius::CARD;
		SpectatorSurface.m_Corners = SpectatorHudCorners;
		DrawRoundedSurface(Ui(), BackgroundRect, BackgroundColor, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), SpectatorSurface);
	}
	if(Layout.m_TextWidth > 0.0f)
	{
		const CUIRect Label{Layout.m_Left + 6.0f, BackgroundRect.y, Layout.m_TextWidth, BackgroundRect.h};
		QmDrawSpectatorHudLabel(*Ui(), Label, aBuf, SpectatorTextWidth);
	}

	// draw the camera info
	if(ShowAutoTag && AutoTagWidth + 4.0f <= m_Width)
	{
		bool AutoSpecCameraEnabled = GameClient()->m_Camera.m_AutoSpecCamera;
		const char *pLabelText = pAutoLabel;
		const float TextWidth = AutoLabelWidth;

		constexpr float RightMargin = 4.0f;
		constexpr float IconWidth = 6.0f;
		constexpr float Padding = 3.0f;
		const float TagWidth = IconWidth + TextWidth + Padding * 3.0f;
		const float TagX = m_Width - RightMargin - TagWidth;
		Graphics()->DrawRect(TagX, m_Height - 12.0f, TagWidth, 10.0f, ColorRGBA(1.0f, 1.0f, 1.0f, AutoSpecCameraEnabled ? 0.50f : 0.10f), IGraphics::CORNER_ALL, 2.5f);
		TextRender()->TextColor(1, 1, 1, AutoSpecCameraEnabled ? 1.0f : 0.65f);
		Ui()->DrawQmIconAt(TagX + Padding, m_Height - 10.0f, 6.0f, EQmIcon::CAMERA, FontIcons::FONT_ICON_CAMERA, TextRender()->GetTextColor());
		TextRender()->Text(TagX + Padding + IconWidth + Padding, m_Height - 10.0f, 6.0f, pLabelText, -1.0f);
		TextRender()->TextColor(1, 1, 1, 1);
	}

	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
}

void CHud::RenderLocalTime(float x)
{
	if(!g_Config.m_ClShowLocalTimeAlways && !GameClient()->m_Scoreboard.IsActive())
	{
		m_LocalTimeV2AnimState.Reset();
		return;
	}

	if(!g_Config.m_QmHudIslandEnabled)
	{
		m_LocalTimeV2AnimState.Reset();

		char aTimeStr[16];
		QmFormatLocalTime(aTimeStr, sizeof(aTimeStr), g_Config.m_QmShowLocalTimeSeconds != 0);
		const float TextWidth = std::round(TextRender()->TextBoundingBox(5.0f, aTimeStr).m_W);
		const CUIRect LocalTimeRect{x - (TextWidth + 15.0f), 0.0f, TextWidth + 10.0f, 12.5f};
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::LocalTime, LocalTimeRect);
		Ui()->RenderGaussianBlur(LocalTimeRect, 1.0f, HudEditorScope.m_Corners, ui_token::radius::BASE);
		SRoundedSurfaceParams LocalTimeSurface;
		LocalTimeSurface.m_Radius = ui_token::radius::BASE;
		LocalTimeSurface.m_Corners = HudEditorScope.m_Corners;
		DrawRoundedSurface(Ui(), LocalTimeRect, ui_token::color::SURFACE_GLASS, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), LocalTimeSurface);
		TextRender()->Text(x - (TextWidth + 10.0f), (12.5f - 5.f) / 2.f, 5.0f, aTimeStr, -1.0f);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}

	const bool UseV2LocalTime = true;
	CUiV2AnimationRuntime *pAnimRuntime = nullptr;
	if(UseV2LocalTime)
		pAnimRuntime = &GameClient()->UiRuntimeV2()->AnimRuntime();
	else
		m_LocalTimeV2AnimState.Reset();

	char aTimeStr[16];
	QmFormatLocalTime(aTimeStr, sizeof(aTimeStr), g_Config.m_QmShowLocalTimeSeconds != 0);
	const float TextWidth = std::round(TextRender()->TextBoundingBox(5.0f, aTimeStr).m_W);

	if(!UseV2LocalTime)
	{
		const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::LocalTime, {x - (TextWidth + 15.0f), 0.0f, TextWidth + 10.0f, 12.5f});
		Graphics()->DrawRect(x - (TextWidth + 15.0f), 0.0f, TextWidth + 10.0f, 12.5f, ui_token::color::SURFACE_GLASS, HudEditorScope.m_Corners, ui_token::radius::BASE);
		TextRender()->Text(x - (TextWidth + 10.0f), (12.5f - 5.f) / 2.f, 5.0f, aTimeStr, -1.0f);
		GameClient()->m_HudEditor.EndTransform(HudEditorScope);
		return;
	}

	SUiLayoutBox TimeRootBox;
	TimeRootBox.m_X = x - (TextWidth + 15.0f);
	TimeRootBox.m_Y = 0.0f;
	TimeRootBox.m_W = TextWidth + 10.0f;
	TimeRootBox.m_H = 12.5f;

	CUiV2LayoutEngine LayoutEngine;
	SUiStyle TimeContainerStyle;
	TimeContainerStyle.m_Axis = EUiAxis::ROW;
	TimeContainerStyle.m_AlignItems = EUiAlign::START;
	TimeContainerStyle.m_JustifyContent = EUiAlign::START;
	TimeContainerStyle.m_Padding.m_Left = 5.0f;
	TimeContainerStyle.m_Padding.m_Right = 5.0f;
	TimeContainerStyle.m_Padding.m_Top = (12.5f - 5.0f) / 2.0f;
	TimeContainerStyle.m_Padding.m_Bottom = (12.5f - 5.0f) / 2.0f;

	std::vector<SUiLayoutChild> &vChildren = m_vLocalTimeLayoutChildrenScratch;
	if(vChildren.empty())
		vChildren.resize(1);
	vChildren[0] = SUiLayoutChild{};
	vChildren[0].m_Style.m_Width = SUiLength::Px(TextWidth);
	vChildren[0].m_Style.m_Height = SUiLength::Px(5.0f);
	LayoutEngine.ComputeChildren(TimeContainerStyle, TimeRootBox, vChildren);

	float BoxX = TimeRootBox.m_X;
	float BoxW = TimeRootBox.m_W;
	float TextX = vChildren[0].m_Box.m_X;
	const float TextY = vChildren[0].m_Box.m_Y;

	if(pAnimRuntime != nullptr)
	{
		const uint64_t BoxNode = HudLocalTimeNodeKey("box");
		const uint64_t TextNode = HudLocalTimeNodeKey("text");
		if(!m_LocalTimeV2AnimState.m_Initialized)
		{
			m_LocalTimeV2AnimState.m_TargetBoxX = BoxX;
			m_LocalTimeV2AnimState.m_TargetBoxW = BoxW;
			m_LocalTimeV2AnimState.m_TargetTextX = TextX;
			SetUiPresentationStateValue(*pAnimRuntime, BoxNode, EUiAnimProperty::POS_X, BoxX);
			SetUiPresentationStateValue(*pAnimRuntime, BoxNode, EUiAnimProperty::WIDTH, BoxW);
			SetUiPresentationStateValue(*pAnimRuntime, TextNode, EUiAnimProperty::POS_X, TextX);
			m_LocalTimeV2AnimState.m_Initialized = true;
		}

		BoxX = ResolveAnimatedLayoutValue(*pAnimRuntime, BoxNode, EUiAnimProperty::POS_X, BoxX, m_LocalTimeV2AnimState.m_TargetBoxX);
		BoxW = ResolveAnimatedLayoutValue(*pAnimRuntime, BoxNode, EUiAnimProperty::WIDTH, BoxW, m_LocalTimeV2AnimState.m_TargetBoxW);
		TextX = ResolveAnimatedLayoutValue(*pAnimRuntime, TextNode, EUiAnimProperty::POS_X, TextX, m_LocalTimeV2AnimState.m_TargetTextX);
	}

	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::LocalTime, {BoxX, 0.0f, BoxW, 12.5f});
	Graphics()->DrawRect(BoxX, 0.0f, BoxW, 12.5f, ui_token::color::SURFACE_GLASS, HudEditorScope.m_Corners, ui_token::radius::BASE);
	TextRender()->Text(TextX, TextY, 5.0f, aTimeStr, -1.0f);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);

	// Graphics()->DrawRect(x - 30.0f, 0.0f, 25.0f, 12.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), IGraphics::CORNER_B, 3.75f);
	// TextRender()->Text(x - 25.0f, (12.5f - 5.f) / 2.f, 5.0f, aTimeStr, -1.0f);
}

float CHud::RenderLegacyMediaInfoAt(float AnchorX, float CenterY)
{
	const bool Preview = GameClient()->m_HudEditor.IsActive();
	if(m_LegacyMediaInfoRendered)
		return CenterY;
	if(g_Config.m_QmHudIslandEnabled || !g_Config.m_QmSmtcShowHud)
	{
		return CenterY;
	}
	EnsureMediaIslandFrameCache();

	CSystemMediaControls::SState PreviewMediaState{};
	const CSystemMediaControls::SState *pMediaState = &PreviewMediaState;
	if(m_MediaIslandFrameCache.m_HasMediaState)
		pMediaState = &m_MediaIslandFrameCache.m_MediaState;
	else if(Preview)
	{
		str_copy(PreviewMediaState.m_aTitle, "Pure Music", sizeof(PreviewMediaState.m_aTitle));
		str_copy(PreviewMediaState.m_aArtist, "QmClient", sizeof(PreviewMediaState.m_aArtist));
		PreviewMediaState.m_PositionMs = 56 * 1000;
		PreviewMediaState.m_DurationMs = 3 * 60 * 1000;
	}
	const CSystemMediaControls::SState &MediaState = *pMediaState;
	const SQmLegacyMediaHudContent Content = QmLegacyMediaHudContent(
		MediaState.m_aTitle[0] != '\0', MediaState.m_aArtist[0] != '\0',
		!g_Config.m_QmLyricsSeparateIsland && m_MediaIslandFrameCache.m_ShowLyrics,
		!g_Config.m_QmLyricsSeparateIsland && m_MediaIslandFrameCache.m_LyricsActive, m_MediaIslandFrameCache.m_LyricsRowCount);
	if(!Content.m_Visible)
	{
		return CenterY;
	}
	m_LegacyMediaInfoRendered = true;

	const SQmLegacyMediaHudLayout Layout = QmLegacyMediaHudLayout(AnchorX, CenterY, m_Width, m_Height, Content);
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::LegacyMediaInfo, Layout.m_Panel);
	m_LyricsIslandAnchor = QmLyricsHudAnchor(Layout.m_Panel, Layout.m_Panel, HudEditorScope.m_TargetRect);
	m_LyricsIslandAnchorValid = true;
	const char *pLyrics = Content.m_ShowLyrics ? m_MediaIslandFrameCache.m_aLyrics : "";
	QmRenderLegacyMediaHud(*Ui(), *Graphics(), *TextRender(), MediaState, Content, Layout, pLyrics,
		m_MediaIslandFrameCache.m_LyricsColor, GameClient()->m_LyricsPresentation.Frame().m_Progress, HudEditorScope.m_Corners,
		m_MediaIslandFrameCache.m_aLyricsTranslation);
	GameClient()->m_HudEditor.EndTransform(HudEditorScope);
	return Layout.m_Panel.y + Layout.m_Panel.h;
}

bool CHud::GetLegacyMediaInfoAnchor(float &AnchorX, float &CenterY) const
{
	if(GameClient()->m_Snap.m_pGameInfoObj == nullptr)
		return false;

	int ClientId = -1;
	if(GameClient()->m_Snap.m_pLocalCharacter && !GameClient()->m_Snap.m_SpecInfo.m_Active && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
		ClientId = GameClient()->m_Snap.m_LocalClientId;
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active)
		ClientId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;

	if(ClientId < 0 || ClientId == SPEC_FREEVIEW || ClientId >= MAX_CLIENTS)
		return false;

	const CCharacterCore *pCharacter = &GameClient()->m_aClients[ClientId].m_Predicted;
	float x = 5.0f + 12.0f;
	float y = 5.0f + 12.0f +
		  (GameClient()->m_GameInfo.m_HudHealthArmor && g_Config.m_ClShowhudHealthAmmo ? 24.0f : 0.0f) +
		  (GameClient()->m_GameInfo.m_HudAmmo && g_Config.m_ClShowhudHealthAmmo ? 12.0f : 0.0f);

	constexpr float aWeaponWidth[NUM_WEAPONS] = {16.0f, 12.0f, 12.0f, 12.0f, 12.0f, 12.0f};
	constexpr float aWeaponInitialOffset[NUM_WEAPONS] = {-3.0f, -4.0f, -1.0f, -1.0f, -2.0f, -4.0f};
	bool InitialOffsetAdded = false;
	for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
	{
		if(!pCharacter->m_aWeapons[Weapon].m_Got)
			continue;

		if(!InitialOffsetAdded)
		{
			x += aWeaponInitialOffset[Weapon];
			InitialOffsetAdded = true;
		}
		x += aWeaponWidth[Weapon];
	}

	AnchorX = x + 4.0f;
	CenterY = y;
	return true;
}

void CHud::RenderLegacyMediaInfo()
{
	if(m_LegacyMediaInfoRendered)
		return;

	float AnchorX = 5.0f + 12.0f + 32.0f;
	float CenterY = 5.0f + 12.0f +
			(GameClient()->m_GameInfo.m_HudHealthArmor && g_Config.m_ClShowhudHealthAmmo ? 24.0f : 0.0f) +
			(GameClient()->m_GameInfo.m_HudAmmo && g_Config.m_ClShowhudHealthAmmo ? 12.0f : 0.0f);
	GetLegacyMediaInfoAnchor(AnchorX, CenterY);
	RenderLegacyMediaInfoAt(AnchorX, CenterY);
}

void CHud::OnNewSnapshot()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	if(!GameClient()->m_Snap.m_pGameInfoObj)
		return;

	int ClientId = -1;
	if(GameClient()->m_Snap.m_pLocalCharacter && !GameClient()->m_Snap.m_SpecInfo.m_Active && !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER))
		ClientId = GameClient()->m_Snap.m_LocalClientId;
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active)
		ClientId = GameClient()->m_Snap.m_SpecInfo.m_SpectatorId;

	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	const CNetObj_Character *pPrevChar = &GameClient()->m_Snap.m_aCharacters[ClientId].m_Prev;
	const CNetObj_Character *pCurChar = &GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur;
	const float IntraTick = Client()->IntraGameTick(g_Config.m_ClDummy);
	CCharacter *pChar = GameClient()->m_PredictedWorld.GetCharacterById(ClientId);
	const uint32_t aSpeeds[] = {
		QmHudSnapshotSpeed(pPrevChar->m_VelX, pCurChar->m_VelX, IntraTick),
		pChar && pChar->IsGrounded() ? 0u : QmHudSnapshotSpeed(pPrevChar->m_VelY, pCurChar->m_VelY, IntraTick),
	};

	for(int i = 0; i < 2; i++)
	{
		const uint32_t AbsVel = aSpeeds[i];
		if(AbsVel > m_aPlayerSpeed[i])
		{
			m_aLastPlayerSpeedChange[i] = ESpeedChange::INCREASE;
		}
		if(AbsVel < m_aPlayerSpeed[i])
		{
			m_aLastPlayerSpeedChange[i] = ESpeedChange::DECREASE;
		}
		if(AbsVel < 2)
		{
			m_aLastPlayerSpeedChange[i] = ESpeedChange::NONE;
		}
		m_aPlayerSpeed[i] = AbsVel;
	}
}

void CHud::OnRender()
{
	// 计分板、隐藏 HUD 和提前返回的帧都不能沿用上帧的列表占位。
	m_FrozenHudRect = {};
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(!GameClient()->m_Snap.m_pGameInfoObj)
		return;

	// 合影超采样静帧：抓帧那一帧整块 HUD 都不画，成片只留世界与名字牌。
	// 开关是 IClient::PoseCaptureActive（只在抓帧的几帧为真），状态栏与聊天
	// 在各自组件的 OnRender 里用同一个开关收掉。
	if(Client()->PoseCaptureActive())
		return;

	m_Width = 300.0f * Graphics()->ScreenAspect();
	m_Height = 300.0f;
	Graphics()->MapScreen(0.0f, 0.0f, m_Width, m_Height);
	m_MovementInfoBoxValid = false;
	m_LegacyMediaInfoRendered = false;
	m_LyricsIslandAnchorValid = false;
	UpdateSwitchCountdownTracker();
	UpdateHookCountdownTracker();
	const bool ShowMediaIsland = HasVisibleMediaIsland();
	if(!ShowMediaIsland)
	{
		for(auto &Progress : m_aIslandMapProgress)
			Progress.Reset();
		RelaxMediaIslandEntranceSprings(GameClient()->UiRuntimeV2()->AnimRuntime());
		m_MediaIslandAnimState.Reset();
		m_MediaIslandLastVisibleRectValid = false;
	}

#if defined(CONF_VIDEORECORDER)
	const bool VideoRendering = IVideo::Current() != nullptr;
#else
	const bool VideoRendering = false;
#endif
	// 回放/导出走独立显示选项；其余情况沿用 cl_showhud / cl_video_showhud。
	const auto DisplaySettings = qm_demo_display::Resolve(g_Config, Client()->State() == IClient::STATE_DEMOPLAYBACK || GameClient()->ReplaySessionStatus().ViewMode(), VideoRendering);
	const bool MainHudVisible = DisplaySettings.m_Hud;
	const bool RenderDemoOnly = DisplaySettings.m_RenderDemoOnly;
	const bool FocusSpectatorHudVisible = !RenderDemoOnly && ShouldRenderFocusSpectatorHud(
									 GameClient()->m_Snap.m_SpecInfo.m_Active,
									 g_Config.m_ClShowhudSpectator != 0,
									 MainHudVisible,
									 GetQmFocusModeDecisions().m_HideHud);
	const bool LocalCharacterHudVisible = !GameClient()->ReplaySessionStatus().ViewMode() && GameClient()->m_Snap.m_pLocalCharacter &&
					      !GameClient()->m_Snap.m_SpecInfo.m_Active &&
					      !(GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER);
	bool PlayerStateRendered = false;
	constexpr float HudMainX = 5.0f;
	constexpr float HudMainY = 5.0f;
	constexpr float HudMainWidth = 144.0f;
	constexpr float HudMainMinHeight = 12.0f;
	constexpr float HudMainHealthRowHeight = 24.0f;
	constexpr float HudMainAmmoWithHealthHeight = 36.0f;
	const auto RenderHudMain = [&](const CNetObj_Character *pCharacter) {
		if(!g_Config.m_ClShowhudHealthAmmo || pCharacter == nullptr)
			return;
		float HudMainHeight = 0.0f;
		if(GameClient()->m_GameInfo.m_HudHealthArmor)
			HudMainHeight = std::max(HudMainHeight, HudMainHealthRowHeight);
		if(GameClient()->m_GameInfo.m_HudAmmo)
			HudMainHeight = std::max(HudMainHeight, GameClient()->m_GameInfo.m_HudHealthArmor ? HudMainAmmoWithHealthHeight : HudMainMinHeight);
		const auto HudMainScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudMain, {HudMainX, HudMainY, HudMainWidth, std::max(HudMainHeight, HudMainMinHeight)});
		RenderAmmoHealthAndArmor(pCharacter);
		GameClient()->m_HudEditor.EndTransform(HudMainScope);
	};
	if(MainHudVisible)
	{
		if(LocalCharacterHudVisible)
		{
			RenderHudMain(GameClient()->m_Snap.m_pLocalCharacter);
			if(GameClient()->m_Snap.m_aCharacters[GameClient()->m_Snap.m_LocalClientId].m_HasExtendedData && g_Config.m_ClShowhudDDRace && GameClient()->m_GameInfo.m_HudDDRace)
			{
				const auto HudPlayerStateScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudPlayerState, {0.0f, 5.0f, 180.0f, 110.0f});
				RenderPlayerState(GameClient()->m_Snap.m_LocalClientId);
				PlayerStateRendered = true;
				GameClient()->m_HudEditor.EndTransform(HudPlayerStateScope);
			}
			if(!ShowMediaIsland && !g_Config.m_QmHudIslandEnabled)
			{
				RenderMovementInformation();
				RenderSpectatorCount();
			}
			else
			{
				if(!ShowMediaIsland)
					RenderSpectatorCount();
				RenderMovementInformation();
			}
			RenderJumpHint();
		}
		else if(GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->ReplaySessionStatus().ViewMode())
		{
			const int SpectatorId = !GameClient()->ReplaySessionStatus().ViewMode() && GameClient()->m_Snap.m_SpecInfo.m_Active ? GameClient()->m_Snap.m_SpecInfo.m_SpectatorId : SPEC_FREEVIEW;
			if(GameClient()->ReplaySessionStatus().ViewMode())
			{
				CRankGhost::SViewHudState ViewHud{};
				if(GameClient()->m_RankGhost.GetViewHudState(ViewHud))
				{
					CNetObj_Character ViewChar{};
					ViewChar.m_X = ViewHud.m_X;
					ViewChar.m_Y = ViewHud.m_Y;
					ViewChar.m_Health = ViewHud.m_Health;
					ViewChar.m_Armor = ViewHud.m_Armor;
					ViewChar.m_AmmoCount = ViewHud.m_Ammo;
					ViewChar.m_Weapon = ViewHud.m_Weapon;
					ViewChar.m_Jumped = ViewHud.m_Jumped;
					RenderHudMain(&ViewChar);
					CCharacterCore ViewCore{};
					CNetObj_DDNetCharacter ViewDDNet{};
					ViewDDNet.m_Flags = ViewHud.m_Flags;
					ViewDDNet.m_JumpedTotal = ViewHud.m_JumpedTotal;
					ViewDDNet.m_Jumps = ViewHud.m_Jumps;
					ViewDDNet.m_NinjaActivationTick = ViewHud.m_NinjaActivationTick;
					ViewDDNet.m_FreezeEnd = ViewHud.m_FreezeEnd;
					ViewCore.ReadDDNet(&ViewDDNet);
					if(ViewHud.m_HasExtendedData && g_Config.m_ClShowhudDDRace)
					{
						const bool ViewExtendedDisplay = ViewHud.m_JumpedTotal != -1;
						const auto HudPlayerStateScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudPlayerState, {0.0f, 5.0f, 180.0f, 110.0f});
						RenderPlayerStateCore(ViewCore, ViewChar, MAX_CLIENTS, false, ViewExtendedDisplay, ViewHud.m_Flags, ViewHud.m_Jumps, ViewHud.m_Tick);
						PlayerStateRendered = true;
						GameClient()->m_HudEditor.EndTransform(HudPlayerStateScope);
					}
				}
			}
			if(SpectatorId != SPEC_FREEVIEW)
				RenderHudMain(&GameClient()->m_Snap.m_aCharacters[SpectatorId].m_Cur);
			if(SpectatorId != SPEC_FREEVIEW &&
				GameClient()->m_Snap.m_aCharacters[SpectatorId].m_HasExtendedData &&
				g_Config.m_ClShowhudDDRace &&
				(!GameClient()->m_MultiView.IsActivated() || GameClient()->m_MultiView.ShowHud()) &&
				GameClient()->m_GameInfo.m_HudDDRace)
			{
				const auto HudPlayerStateScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::HudPlayerState, {0.0f, 5.0f, 180.0f, 110.0f});
				RenderPlayerState(SpectatorId);
				PlayerStateRendered = true;
				GameClient()->m_HudEditor.EndTransform(HudPlayerStateScope);
			}
			RenderMovementInformation();
			RenderJumpHint();
			RenderSpectatorHud();
		}

		RenderMapProgressBar();
		if(g_Config.m_ClShowhudTimer && !ShowMediaIsland)
			RenderGameTimer();
		RenderPauseNotification();
		RenderSuddenDeath();
		if(g_Config.m_ClShowhudScore)
			RenderScoreHud();
		RenderDummyActions();
		RenderWarmupTimer();
		RenderFrozenHud();
		RenderDummyMiniMap();
		RenderTextInfo();
		GameClient()->m_QmRenderHelpers.RenderCenterLines();
		RenderFollowSwitchCountdowns();
		RenderFollowHookCountdown();
		// 同一帧只读一次消息槽，让内嵌歌词、歌词附岛与通知同时切换。
		const auto &Message = GameClient()->m_IslandMessages.Current();
		const bool ShowMessage = Message.m_Kind != QmIslandMessages::EKind::NONE;
		m_MessageSurfaceDrawn = false;
		m_MessageMotion.Update(Message, time_get(), time_freq(), g_Config.m_QmUiMotionLevel);
		if(ShowMediaIsland)
			RenderMediaIsland(ShowMessage);
		else
		{
			RenderLocalTime((m_Width / 7) * 3);
			RenderLegacyMediaInfo();
		}
		if(!g_Config.m_QmHudIslandEnabled || (!m_MediaIslandLastVisibleRectValid && !ShowMessage))
			m_IslandGlow = {};
		RenderLyricsIsland(ShowMessage);
		RenderAttachedIslands(Message);
		if(LocalCharacterHudVisible || GameClient()->ReplaySessionStatus().ViewMode())
			RenderDDRaceEffects();
		RenderGoresDrownBoard();
		RenderGoresRelativeProgress();
		if(Client()->State() != IClient::STATE_DEMOPLAYBACK)
			RenderConnectionWarning();
		RenderTeambalanceWarning();
		GameClient()->m_Voting.Render();
		if(g_Config.m_ClShowRecord)
			RenderRecord();
	}
	else if(FocusSpectatorHudVisible)
	{
		RenderSpectatorHud();
	}
	if(!PlayerStateRendered)
		m_WeaponBarAnim.Reset();
	if(!RenderDemoOnly)
	{
		GameClient()->m_Voice.RenderOverlay();
		// 准星跟随瞄准位置。移动其余 HUD 后仍须保持瞄准与实际绘制一致。
		auto *pHud = Graphics()->HudCapture();
		if(pHud)
			Graphics()->SetHudCapture(nullptr);
		RenderCursor();
		if(pHud)
			Graphics()->SetHudCapture(pHud);
	}
}

void CHud::OnMessage(int MsgType, void *pRawMsg)
{
	if(MsgType == NETMSGTYPE_SV_DDRACETIME || MsgType == NETMSGTYPE_SV_DDRACETIMELEGACY)
	{
		CNetMsg_Sv_DDRaceTime *pMsg = (CNetMsg_Sv_DDRaceTime *)pRawMsg;

		m_DDRaceTime = pMsg->m_Time;

		m_ShowFinishTime = pMsg->m_Finish != 0;

		if(!m_ShowFinishTime)
		{
			m_TimeCpDiff = (float)pMsg->m_Check / 100;
			m_TimeCpLastReceivedTick = Client()->GameTick(g_Config.m_ClDummy);
		}
		else
		{
			m_FinishTimeDiff = (float)pMsg->m_Check / 100;
			m_FinishTimeLastReceivedTick = Client()->GameTick(g_Config.m_ClDummy);
		}
	}
	else if(MsgType == NETMSGTYPE_SV_RECORD || MsgType == NETMSGTYPE_SV_RECORDLEGACY)
	{
		CNetMsg_Sv_Record *pMsg = (CNetMsg_Sv_Record *)pRawMsg;

		// NETMSGTYPE_SV_RACETIME on old race servers
		if(MsgType == NETMSGTYPE_SV_RECORDLEGACY && GameClient()->m_GameInfo.m_DDRaceRecordMessage)
		{
			m_DDRaceTime = pMsg->m_ServerTimeBest; // First value: m_Time

			m_FinishTimeLastReceivedTick = Client()->GameTick(g_Config.m_ClDummy);

			if(pMsg->m_PlayerTimeBest) // Second value: m_Check
			{
				m_TimeCpDiff = (float)pMsg->m_PlayerTimeBest / 100;
				m_TimeCpLastReceivedTick = Client()->GameTick(g_Config.m_ClDummy);
			}
		}
		else if(MsgType == NETMSGTYPE_SV_RECORD || GameClient()->m_GameInfo.m_RaceRecordMessage)
		{
			// ignore m_ServerTimeBest, it's handled by the game client
			m_aPlayerRecord[g_Config.m_ClDummy] = (float)pMsg->m_PlayerTimeBest / 100;
		}
	}
}

void CHud::RenderDDRaceEffects()
{
	const auto Capture = GameClient()->m_HudEditor.Capture("race_effects");
	// Rank 1 查看模式没有在线服务器的 SV_DDRACETIME/SV_RACEFINISH 实时消息；
	// 用回放时间线里的成绩消息驱动同一套原生 Finish / 检查点差值表现，
	// 停留 4 秒 + 淡出 2 秒也随独立播放头推进。
	CRankGhost::SViewState ViewState;
	if(GameClient()->m_RankGhost.GetViewState(ViewState))
	{
		const float FinishAge = std::max(0.0f, ViewState.m_CurSeconds - ViewState.m_FinishSeconds);
		const bool FinishVisible = ViewState.m_Finished && FinishAge < 6.0f;
		const bool CpDiffVisible = !FinishVisible && ViewState.m_HasCpDiff &&
					   ViewState.m_CpDiffAgeSeconds < 6.0f && g_Config.m_ClShowhudTimeCpDiff != 0;
		if(!FinishVisible && !CpDiffVisible)
			return;

		char aBuf[64];
		char aTime[32];
		float Alpha = 0.0f;
		// 检查点差值是单行小字（10），终点成绩是 12，带差值时再占一行
		float EffectHeight = 10.0f;
		if(FinishVisible)
		{
			str_time((int64_t)std::llround(ViewState.m_FinishSeconds * 100.0f), TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			str_format(aBuf, sizeof(aBuf), "Finish time: %s", aTime);
			// 与原生一致：差值行存在时整体高度按两行算，避开媒体岛
			EffectHeight = ViewState.m_HasFinishDiff ? 24.0f : 12.0f;
		}
		else
		{
			// 与原生检查点差值同一格式：负值绿色、正值红色、零白色
			if(ViewState.m_CpDiffSeconds < 0.0f)
			{
				str_time_float(-ViewState.m_CpDiffSeconds, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "-%s", aTime);
			}
			else
			{
				str_time_float(ViewState.m_CpDiffSeconds, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "+%s", aTime);
			}
		}
		Alpha = FinishVisible ? (FinishAge <= 4.0f ? 1.0f : (6.0f - FinishAge) / 2.0f) :
					(ViewState.m_CpDiffAgeSeconds <= 4.0f ? 1.0f : (6.0f - ViewState.m_CpDiffAgeSeconds) / 2.0f);

		if(FinishVisible)
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);
		else if(ViewState.m_CpDiffSeconds > 0.0f)
			TextRender()->TextColor(1.0f, 0.5f, 0.5f, Alpha); // red
		else if(ViewState.m_CpDiffSeconds < 0.0f)
			TextRender()->TextColor(0.5f, 1.0f, 0.5f, Alpha); // green
		else
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);

		const float MainFontSize = FinishVisible ? 12.0f : 10.0f;
		const float EffectWidth = TextRender()->TextWidth(MainFontSize, aBuf);
		const float EffectX = 150 * Graphics()->ScreenAspect() - EffectWidth / 2;
		const float EffectY = QmHudTopEffectY(20.0f, EffectHeight, EffectX, EffectX + EffectWidth, m_MediaIslandLastVisibleRect, m_MediaIslandLastVisibleRectValid);
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(EffectX, EffectY));
		Cursor.m_FontSize = MainFontSize;
		TextRender()->RecreateTextContainer(m_DDRaceEffectsTextContainerIndex, &Cursor, aBuf);

		if(FinishVisible && ViewState.m_HasFinishDiff && m_DDRaceEffectsTextContainerIndex.Valid())
		{
			const float Diff = ViewState.m_FinishDiffSeconds;
			if(Diff < 0.0f)
			{
				str_time_float(-Diff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "-%s", aTime);
				TextRender()->TextColor(0.5f, 1.0f, 0.5f, Alpha); // green
			}
			else
			{
				str_time_float(Diff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "+%s", aTime);
				TextRender()->TextColor(1.0f, 0.5f, 0.5f, Alpha); // red
			}
			CTextCursor DiffCursor;
			DiffCursor.SetPosition(vec2(150 * Graphics()->ScreenAspect() - TextRender()->TextWidth(10, aBuf) / 2, EffectY + 14.0f));
			DiffCursor.m_FontSize = 10.0f;
			TextRender()->AppendTextContainer(m_DDRaceEffectsTextContainerIndex, &DiffCursor, aBuf);
		}

		if(m_DDRaceEffectsTextContainerIndex.Valid())
		{
			auto OutlineColor = TextRender()->DefaultTextOutlineColor();
			OutlineColor.a *= Alpha;
			TextRender()->RenderTextContainer(m_DDRaceEffectsTextContainerIndex, TextRender()->DefaultTextColor(), OutlineColor);
		}
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		return;
	}

	if(m_DDRaceTime)
	{
		char aBuf[64];
		char aTime[32];
		const int CurrentTick = Client()->GameTick(g_Config.m_ClDummy);
		const int ReceivedTick = m_ShowFinishTime ? m_FinishTimeLastReceivedTick : m_TimeCpLastReceivedTick;
		const float Alpha = QmHudRaceEffectAlpha(CurrentTick, ReceivedTick, Client()->GameTickSpeed());
		if(m_ShowFinishTime && Alpha > 0.0f)
		{
			if(g_Config.m_QmHudIslandEnabled && (GameClient()->m_FinishSummary.Visible() || m_MediaIslandAnimState.m_FinishSummaryProgress > 0.001f))
				return;
			str_time(m_DDRaceTime, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			str_format(aBuf, sizeof(aBuf), "Finish time: %s", aTime);

			TextRender()->TextColor(1, 1, 1, Alpha);
			const float EffectWidth = TextRender()->TextWidth(12, aBuf);
			const float EffectX = 150 * Graphics()->ScreenAspect() - EffectWidth / 2;
			const float EffectHeight = m_FinishTimeDiff != 0.0f ? 24.0f : 12.0f;
			const float EffectY = QmHudTopEffectY(20.0f, EffectHeight, EffectX, EffectX + EffectWidth, m_MediaIslandLastVisibleRect, m_MediaIslandLastVisibleRectValid);
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(EffectX, EffectY));
			Cursor.m_FontSize = 12.0f;
			TextRender()->RecreateTextContainer(m_DDRaceEffectsTextContainerIndex, &Cursor, aBuf);
			if(m_FinishTimeDiff != 0.0f && m_DDRaceEffectsTextContainerIndex.Valid())
			{
				if(m_FinishTimeDiff < 0)
				{
					str_time_float(-m_FinishTimeDiff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
					str_format(aBuf, sizeof(aBuf), "-%s", aTime);
					TextRender()->TextColor(0.5f, 1.0f, 0.5f, Alpha); // green
				}
				else
				{
					str_time_float(m_FinishTimeDiff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
					str_format(aBuf, sizeof(aBuf), "+%s", aTime);
					TextRender()->TextColor(1.0f, 0.5f, 0.5f, Alpha); // red
				}
				CTextCursor DiffCursor;
				DiffCursor.SetPosition(vec2(150 * Graphics()->ScreenAspect() - TextRender()->TextWidth(10, aBuf) / 2, EffectY + 14.0f));
				DiffCursor.m_FontSize = 10.0f;
				TextRender()->AppendTextContainer(m_DDRaceEffectsTextContainerIndex, &DiffCursor, aBuf);
			}
			if(m_DDRaceEffectsTextContainerIndex.Valid())
			{
				auto OutlineColor = TextRender()->DefaultTextOutlineColor();
				OutlineColor.a *= Alpha;
				TextRender()->RenderTextContainer(m_DDRaceEffectsTextContainerIndex, TextRender()->DefaultTextColor(), OutlineColor);
			}
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
		else if(g_Config.m_ClShowhudTimeCpDiff && !m_ShowFinishTime && Alpha > 0.0f)
		{
			if(m_TimeCpDiff < 0)
			{
				str_time_float(-m_TimeCpDiff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "-%s", aTime);
			}
			else
			{
				str_time_float(m_TimeCpDiff, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
				str_format(aBuf, sizeof(aBuf), "+%s", aTime);
			}

			if(m_TimeCpDiff > 0)
				TextRender()->TextColor(1.0f, 0.5f, 0.5f, Alpha); // red
			else if(m_TimeCpDiff < 0)
				TextRender()->TextColor(0.5f, 1.0f, 0.5f, Alpha); // green
			else if(!m_TimeCpDiff)
				TextRender()->TextColor(1, 1, 1, Alpha); // white

			const float EffectWidth = TextRender()->TextWidth(10, aBuf);
			const float EffectX = 150 * Graphics()->ScreenAspect() - EffectWidth / 2;
			const float EffectY = QmHudTopEffectY(20.0f, 10.0f, EffectX, EffectX + EffectWidth, m_MediaIslandLastVisibleRect, m_MediaIslandLastVisibleRectValid);
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(EffectX, EffectY));
			Cursor.m_FontSize = 10.0f;
			TextRender()->RecreateTextContainer(m_DDRaceEffectsTextContainerIndex, &Cursor, aBuf);

			if(m_DDRaceEffectsTextContainerIndex.Valid())
			{
				auto OutlineColor = TextRender()->DefaultTextOutlineColor();
				OutlineColor.a *= Alpha;
				TextRender()->RenderTextContainer(m_DDRaceEffectsTextContainerIndex, TextRender()->DefaultTextColor(), OutlineColor);
			}
			TextRender()->TextColor(TextRender()->DefaultTextColor());
		}
	}
}

void CHud::RenderGoresDrownBoard()
try
{
	if(!g_Config.m_QmGoresDrownBoard)
		return;
	const bool Gores = GameClient()->m_QmGores.IsGoresDrownBoardMode();
	if(!Gores)
		return;

	const bool Preview = GameClient()->m_HudEditor.IsActive();

	const float BoardAlpha = std::clamp(g_Config.m_QmGoresDrownBoardOpacity / 100.0f, 0.0f, 1.0f);
	if(BoardAlpha <= 0.0f && !Preview)
		return;
	// 编辑器中即使透明度被调到 0，也保留一个可选中的预览卡片。
	const float RenderAlpha = Preview ? std::max(BoardAlpha, 0.55f) : BoardAlpha;

	const int LocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy] >= 0 ? GameClient()->m_aLocalIds[g_Config.m_ClDummy] : GameClient()->m_Snap.m_LocalClientId;
	const bool HasLocalClient = LocalId >= 0 && LocalId < MAX_CLIENTS && GameClient()->m_aClients[LocalId].m_Active && GameClient()->m_Snap.m_apPlayerInfos[LocalId] != nullptr;
	const int LocalTeam = HasLocalClient ? GameClient()->m_Teams.Team(LocalId) : -1;
	const bool IncludeTeamZero = g_Config.m_QmGoresDrownBoardIncludeTeam0 != 0;
	if(!Preview && !CQmGoresDrownTracker::IsBoardVisible(Gores, HasLocalClient, LocalTeam, IncludeTeamZero))
		return;

	std::array<CQmGoresDrownTracker::SEntry, MAX_CLIENTS> aPlayers{};
	int EntriesCount = 0;
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
	{
		if(!GameClient()->m_aClients[ClientId].m_Active ||
			!GameClient()->m_Snap.m_apPlayerInfos[ClientId] ||
			!CQmGoresDrownTracker::IsSameTrackedTeam(LocalTeam, GameClient()->m_Teams.Team(ClientId), IncludeTeamZero))
			continue;
		aPlayers[EntriesCount++] = {ClientId, GameClient()->m_QmGores.GetGoresDrownCount(ClientId)};
	}
	if(EntriesCount == 0 && Preview)
		aPlayers[EntriesCount++] = {-1, 0};
	if(EntriesCount == 0)
		return;

	const auto aEntries = m_GoresBoardRanking.Visible({aPlayers.data(), (size_t)EntriesCount}, g_Config.m_QmGoresDrownBoardMaxPlayers);
	const int RowCount = (int)aEntries.size();
	const bool HasMoreRows = EntriesCount > RowCount;
	const bool ShowTee = g_Config.m_QmGoresDrownBoardShowTee != 0;
	const char *pTitle = Localize("Drown deaths");
	constexpr float TitleFontSize = ui_token::hud::font::BODY;
	constexpr float RowFontSize = ui_token::hud::font::CAPTION;
	constexpr float MoreFontSize = ui_token::hud::font::CAPTION;
	constexpr float PaddingX = 5.0f;
	constexpr float PaddingY = 4.0f;
	constexpr float TitleHeight = TitleFontSize + 2.0f;
	constexpr float RowHeight = RowFontSize + 3.0f;
	constexpr float MoreHeight = MoreFontSize + 2.0f;
	constexpr float TeeSize = 8.0f;
	constexpr float TeeGap = 2.0f;
	constexpr float CountGap = 4.0f;
	const float TeeColumnWidth = ShowTee ? TeeSize + TeeGap : 0.0f;

	struct SRow
	{
		char m_aCount[16];
		float m_CountWidth;
		const char *m_pName;
	};
	SRow aRows[CQmGoresDrownTracker::CBoardRanking::MAX_ROWS];
	const float TitleWidth = TextRender()->TextWidth(TitleFontSize, pTitle);
	float BoardWidth = TitleWidth;
	for(int Index = 0; Index < RowCount; ++Index)
	{
		auto &Row = aRows[Index];
		Row.m_pName = aEntries[Index].m_ClientId >= 0 ? GameClient()->m_aClients[aEntries[Index].m_ClientId].m_aName : Localize("Teammate");
		str_format(Row.m_aCount, sizeof(Row.m_aCount), "%d", aEntries[Index].m_Count);
		Row.m_CountWidth = TextRender()->TextWidth(RowFontSize, Row.m_aCount);
		BoardWidth = std::max(BoardWidth, TeeColumnWidth + TextRender()->TextWidth(RowFontSize, Row.m_pName) + CountGap + Row.m_CountWidth);
	}
	const char *pMore = HasMoreRows ? Localize("More teammates...") : "";
	const float MoreWidth = HasMoreRows ? TextRender()->TextWidth(MoreFontSize, pMore) : 0.0f;
	BoardWidth = std::max(BoardWidth, MoreWidth);

	BoardWidth = std::max(BoardWidth + PaddingX * 2.0f, 64.0f) + 2.0f;
	const float BoardHeight = PaddingY * 2.0f + TitleHeight + RowCount * RowHeight + (HasMoreRows ? MoreHeight : 0.0f);
	const float BoardX = std::clamp(8.0f, 0.0f, std::max(0.0f, m_Width - BoardWidth));
	const float BoardY = QmHudTopEffectY(35.0f, BoardHeight, BoardX, BoardX + BoardWidth, m_MediaIslandLastVisibleRect, m_MediaIslandLastVisibleRectValid);
	const CUIRect BoardRect{BoardX, BoardY, BoardWidth, BoardHeight};
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::GoresDrownBoard, BoardRect);
	const SRestoreHudTransform RestoreTransform{GameClient()->m_HudEditor, HudEditorScope};

	Ui()->RenderGaussianBlur(BoardRect, 1.0f, HudEditorScope.m_Corners, ui_token::radius::BASE);
	ColorRGBA BackgroundColor = ui_token::color::SURFACE_GLASS;
	BackgroundColor.a *= RenderAlpha;
	{
		SRoundedSurfaceParams BoardSurface;
		BoardSurface.m_Radius = ui_token::radius::BASE;
		BoardSurface.m_Corners = HudEditorScope.m_Corners;
		DrawRoundedSurface(Ui(), BoardRect, BackgroundColor, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), BoardSurface);
	}

	const CUiScopedTextRenderState TextState(*TextRender());
	// 榜内文字保持可读性：透明度只作用于榜面和 Tee，不能把排名信息一起淡掉。
	const ColorRGBA BoardTextColor = TextRender()->DefaultTextColor();
	const ColorRGBA BoardOutlineColor = TextRender()->DefaultTextOutlineColor();
	TextRender()->TextColor(BoardTextColor);
	TextRender()->TextOutlineColor(BoardOutlineColor);

	const float ContentCenterX = BoardX + BoardWidth / 2.0f;
	const float RowLeft = BoardX + PaddingX;
	const float RowRight = BoardX + BoardWidth - PaddingX;
	TextRender()->Text(ContentCenterX - TitleWidth / 2.0f, BoardY + PaddingY, TitleFontSize, pTitle);
	for(int Index = 0; Index < RowCount; ++Index)
	{
		const auto &Row = aRows[Index];
		const int ClientId = aEntries[Index].m_ClientId;
		const float Y = BoardY + PaddingY + TitleHeight + Index * RowHeight;
		CTextCursor NameCursor;
		NameCursor.SetPosition(vec2(RowLeft + TeeColumnWidth, Y));
		NameCursor.m_FontSize = RowFontSize;
		NameCursor.m_CalculateVisualBoundingBox = ShowTee && ClientId >= 0;
		TextRender()->TextEx(&NameCursor, Row.m_pName);
		if(ShowTee && ClientId >= 0)
		{
			CTeeRenderInfo TeeInfo = GameClient()->m_aClients[ClientId].m_RenderInfo;
			TeeInfo.m_Size = TeeSize;
			const CAnimState *pIdleState = CAnimState::GetIdle();
			float AnimScale, BaseSize;
			CRenderTools::GetRenderTeeAnimScaleAndBaseSize(&TeeInfo, AnimScale, BaseSize);
			float FeetBottom = BaseSize / 4.2f;
			if(!CTeeRenderInfo::IsLiveDrawableTexture(Graphics(), TeeInfo.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY)))
			{
				vec2 FeetOffset;
				float FeetWidth, FeetHeight;
				CRenderTools::GetRenderTeeFeetSize(pIdleState, &TeeInfo, FeetOffset, FeetWidth, FeetHeight);
				FeetBottom = -BaseSize * 0.25f + FeetOffset.y + FeetHeight;
				if(g_Config.m_QmTinyTees && (RenderTools()->m_LocalTeeRender || g_Config.m_QmTinyTeesOthers))
					FeetBottom *= 0.85f * (g_Config.m_QmTinyTeeSize / 100.0f);
			}
			FeetBottom += std::max(pIdleState->GetFrontFoot()->m_Y, pIdleState->GetBackFoot()->m_Y) * AnimScale;
			// 用名字的可见底边和脚部贴图边界确定落脚平面。
			const float TextBottom = NameCursor.m_HasVisualBoundingBox ? NameCursor.m_VisualBottom : Y + RowFontSize;
			RenderTools()->RenderTee(pIdleState, &TeeInfo, EMOTE_NORMAL, vec2(1.0f, 0.0f), vec2(RowLeft + TeeSize / 2.0f, TextBottom - FeetBottom), RenderAlpha);
		}
		TextRender()->Text(RowRight - Row.m_CountWidth, Y, RowFontSize, Row.m_aCount);
	}
	if(HasMoreRows)
	{
		TextRender()->TextColor(BoardTextColor.WithMultipliedAlpha(0.65f));
		TextRender()->Text(ContentCenterX - MoreWidth / 2.0f, BoardY + PaddingY + TitleHeight + RowCount * RowHeight, MoreFontSize, pMore);
	}
}
catch(const std::bad_alloc &)
{
	// 资源失败只跳过本榜当前帧，作用域已恢复文字与投影，下帧重新准备。
	return;
}
catch(const std::length_error &)
{
	return;
}

void CHud::RenderGoresRelativeProgress()
try
{
	if(!g_Config.m_QmGoresRelativeProgress)
		return;

	const bool Preview = GameClient()->m_HudEditor.IsActive();
	const bool IsGoresMode = GameClient()->m_QmGores.IsGoresDrownBoardMode();
	if(!Preview && !IsGoresMode)
		return;

	const float PanelAlpha = std::clamp(g_Config.m_QmGoresRelativeProgressOpacity / 100.0f, 0.0f, 1.0f);
	if(PanelAlpha <= 0.0f && !Preview)
		return;
	const float RenderAlpha = Preview ? std::max(PanelAlpha, 0.55f) : PanelAlpha;

	const int DummyIndex = g_Config.m_ClDummy ? 1 : 0;
	int RefId = GameClient()->m_QmGores.GetGoresMapProgressClientId(DummyIndex);
	if(RefId < 0 || RefId >= MAX_CLIENTS)
		RefId = GameClient()->m_aLocalIds[DummyIndex] >= 0 ? GameClient()->m_aLocalIds[DummyIndex] : GameClient()->m_Snap.m_LocalClientId;

	const bool HasRefClient = RefId >= 0 && RefId < MAX_CLIENTS && GameClient()->m_aClients[RefId].m_Active && GameClient()->m_Snap.m_apPlayerInfos[RefId] != nullptr;
	const int RefTeam = HasRefClient ? GameClient()->m_Teams.Team(RefId) : -1;
	const bool TeamOnly = g_Config.m_QmGoresRelativeProgressTeamOnly != 0;
	if(!Preview && !QmGoresRelativeProgress::IsPanelVisible(IsGoresMode, HasRefClient, RefTeam, TeamOnly))
		return;

	auto ResolveClientPosition = [&](int ClientId, bool AllowSpectatorFallback) -> std::optional<vec2> {
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return std::nullopt;
		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(Char.m_Active)
			return vec2((float)Char.m_Cur.m_X, (float)Char.m_Cur.m_Y);
		if(AllowSpectatorFallback)
		{
			const auto &Client = GameClient()->m_aClients[ClientId];
			if(Client.m_SpecCharPresent)
				return Client.m_SpecChar;
			const auto *pSpec = GameClient()->m_Snap.m_pSpectatorInfo;
			if(pSpec && pSpec->m_SpectatorId == ClientId)
				return vec2((float)pSpec->m_X, (float)pSpec->m_Y);
		}
		return std::nullopt;
	};

	const auto DisplayMode = QmGoresRelativeProgress::ResolveDisplayMode(g_Config.m_QmGoresRelativeProgressMode);
	const int MaxTees = std::clamp(g_Config.m_QmGoresRelativeProgressMaxTees, 1, 16);
	QmGoresRelativeProgress::SSummary Summary;
	bool HasLiveData = false;
	if(HasRefClient && IsGoresMode && GameClient()->m_QmGores.HasGoresDistanceField())
	{
		if(const auto RefPos = ResolveClientPosition(RefId, true))
		{
			const int RefDist = GameClient()->m_QmGores.QueryGoresDistanceToFinish(*RefPos);
			if(QmGoresRelativeProgress::IsValidDistance(RefDist))
			{
				QmGoresRelativeProgress::SFilter Filter;
				Filter.m_TeamOnly = TeamOnly;
				Filter.m_UnfrozenOnly = g_Config.m_QmGoresRelativeProgressUnfrozenOnly != 0;
				const bool ShowTees = DisplayMode == QmGoresRelativeProgress::EDisplayMode::TEES;
				std::array<QmGoresRelativeProgress::SPlayerSample, MAX_CLIENTS> aSamples{};
				int SampleCount = 0;
				for(int ClientId = 0; ClientId < MAX_CLIENTS; ++ClientId)
				{
					if(ClientId == RefId || !GameClient()->m_aClients[ClientId].m_Active)
						continue;
					const CNetObj_PlayerInfo *pInfo = GameClient()->m_Snap.m_apPlayerInfos[ClientId];
					if(!pInfo || pInfo->m_Team == TEAM_SPECTATORS || GameClient()->m_Teams.Team(ClientId) != RefTeam)
						continue;
					const auto &Player = GameClient()->m_aClients[ClientId];
					const bool Frozen = (Filter.m_UnfrozenOnly || ShowTees) &&
							    QmHudTeeIsFrozen(Player.m_HudFrozenTeeState, Player.m_FreezeEnd, Player.m_DeepFrozen);
					if(Filter.m_UnfrozenOnly && Frozen)
						continue;
					const auto Pos = ResolveClientPosition(ClientId, false);
					if(!Pos)
						continue;
					const int Dist = GameClient()->m_QmGores.QueryGoresDistanceToFinish(*Pos);
					if(!QmGoresRelativeProgress::IsValidDistance(Dist))
						continue;
					aSamples[SampleCount++] = {ClientId, RefTeam, Dist, Frozen};
				}
				Summary = QmGoresRelativeProgress::BuildSummary(RefId, RefTeam, RefDist, {aSamples.data(), (size_t)SampleCount}, Filter, ShowTees ? MaxTees : 0);
				HasLiveData = true;
			}
		}
	}

	if(!HasLiveData)
	{
		if(!Preview)
			return;
		// HUD 编辑器预览使用占位样本，方便在任意地图调整位置与缩放。
		Summary.m_aAhead[0] = {-1, 10, false};
		Summary.m_aAhead[1] = {-1, 20, false};
		Summary.m_AheadCount = 2;
		Summary.m_aBehind[0] = {-1, 10, false};
		Summary.m_aBehind[1] = {-1, 20, false};
		Summary.m_aBehind[2] = {-1, 30, g_Config.m_QmGoresRelativeProgressUnfrozenOnly == 0};
		Summary.m_BehindCount = 3;
	}

	const char *pAheadLabel = Localize("Ahead");
	const char *pBehindLabel = Localize("Behind");
	const ColorRGBA AheadAccent(0.45f, 0.94f, 0.72f, 1.0f);
	const ColorRGBA BehindAccent(1.0f, 0.74f, 0.42f, 1.0f);

	constexpr float PaddingX = 6.0f;
	constexpr float PaddingY = 4.0f;
	constexpr float LabelFontSize = ui_token::hud::font::CAPTION;
	constexpr float CountFontSize = ui_token::hud::font::BODY;

	float PanelWidth = 0.0f;
	float PanelHeight = 0.0f;
	char aAheadCount[16];
	char aBehindCount[16];
	str_format(aAheadCount, sizeof(aAheadCount), "%d", Summary.m_AheadCount);
	str_format(aBehindCount, sizeof(aBehindCount), "%d", Summary.m_BehindCount);

	constexpr float TeeSize = 10.0f;
	constexpr float TeeStep = 9.0f;
	constexpr float RowHeight = 12.0f;
	constexpr float RowGap = 2.5f;
	constexpr float LabelGap = 3.5f;
	constexpr float DividerGap = 6.0f;
	constexpr float DividerWidth = 1.0f;

	float LabelColWidth = 0.0f;
	char aAheadOverflow[16] = {};
	char aBehindOverflow[16] = {};
	const int AheadShown = std::min(Summary.m_AheadCount, MaxTees);
	const int BehindShown = std::min(Summary.m_BehindCount, MaxTees);
	if(Summary.m_AheadCount > AheadShown)
		str_format(aAheadOverflow, sizeof(aAheadOverflow), "+%d", Summary.m_AheadCount - AheadShown);
	if(Summary.m_BehindCount > BehindShown)
		str_format(aBehindOverflow, sizeof(aBehindOverflow), "+%d", Summary.m_BehindCount - BehindShown);

	if(DisplayMode == QmGoresRelativeProgress::EDisplayMode::COUNT)
	{
		const float AheadW = TextRender()->TextWidth(LabelFontSize, pAheadLabel) + LabelGap + TextRender()->TextWidth(CountFontSize, aAheadCount);
		const float BehindW = TextRender()->TextWidth(LabelFontSize, pBehindLabel) + LabelGap + TextRender()->TextWidth(CountFontSize, aBehindCount);
		PanelWidth = std::max(PaddingX * 2.0f + AheadW + DividerGap * 2.0f + DividerWidth + BehindW, 68.0f);
		PanelHeight = PaddingY * 2.0f + CountFontSize + 2.0f;
	}
	else
	{
		char aAheadHeader[48];
		char aBehindHeader[48];
		str_format(aAheadHeader, sizeof(aAheadHeader), "%s %d", pAheadLabel, Summary.m_AheadCount);
		str_format(aBehindHeader, sizeof(aBehindHeader), "%s %d", pBehindLabel, Summary.m_BehindCount);
		LabelColWidth = std::max(TextRender()->TextWidth(LabelFontSize, aAheadHeader), TextRender()->TextWidth(LabelFontSize, aBehindHeader));

		auto MeasureTeeStrip = [&](int Shown, const char *pOverflow) {
			float Width = Shown > 0 ? (TeeSize + (Shown - 1) * TeeStep) : 0.0f;
			if(pOverflow[0] != '\0')
				Width += 2.5f + TextRender()->TextWidth(LabelFontSize, pOverflow);
			return Width;
		};
		const float MaxStripWidth = std::max(MeasureTeeStrip(AheadShown, aAheadOverflow), MeasureTeeStrip(BehindShown, aBehindOverflow));
		PanelWidth = std::max(PaddingX * 2.0f + LabelColWidth + (MaxStripWidth > 0.0f ? LabelGap + MaxStripWidth : 0.0f), 72.0f);
		PanelHeight = PaddingY * 2.0f + RowHeight * 2.0f + RowGap;
	}

	const float PanelX = std::clamp(m_Width * 0.5f - PanelWidth * 0.5f, 6.0f, std::max(6.0f, m_Width - PanelWidth - 6.0f));
	const float PanelY = QmHudTopEffectY(35.0f, PanelHeight, PanelX, PanelX + PanelWidth, m_MediaIslandLastVisibleRect, m_MediaIslandLastVisibleRectValid);
	const CUIRect PanelRect{PanelX, PanelY, PanelWidth, PanelHeight};
	const auto HudEditorScope = GameClient()->m_HudEditor.BeginTransform(EHudEditorElement::GoresRelativeProgress, PanelRect);
	const SRestoreHudTransform RestoreTransform{GameClient()->m_HudEditor, HudEditorScope};

	Ui()->RenderGaussianBlur(PanelRect, 1.0f, HudEditorScope.m_Corners, ui_token::radius::BASE);
	ColorRGBA BackgroundColor = ui_token::color::SURFACE_GLASS;
	BackgroundColor.a *= RenderAlpha;
	{
		SRoundedSurfaceParams PanelSurface;
		PanelSurface.m_Radius = ui_token::radius::BASE;
		PanelSurface.m_Corners = HudEditorScope.m_Corners;
		DrawRoundedSurface(Ui(), PanelRect, BackgroundColor, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), PanelSurface);
	}

	const CUiScopedTextRenderState TextState(*TextRender());
	const ColorRGBA BaseTextColor = TextRender()->DefaultTextColor();
	TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());

	if(DisplayMode == QmGoresRelativeProgress::EDisplayMode::COUNT)
	{
		const float LabelY = PanelY + (PanelHeight - LabelFontSize) * 0.5f;
		const float CountY = PanelY + (PanelHeight - CountFontSize) * 0.5f;
		const float AheadLabelW = TextRender()->TextWidth(LabelFontSize, pAheadLabel);
		const float AheadCountW = TextRender()->TextWidth(CountFontSize, aAheadCount);
		const float BehindLabelW = TextRender()->TextWidth(LabelFontSize, pBehindLabel);
		const float BehindCountW = TextRender()->TextWidth(CountFontSize, aBehindCount);
		const float ContentW = AheadLabelW + LabelGap + AheadCountW + DividerGap * 2.0f + DividerWidth + BehindLabelW + LabelGap + BehindCountW;
		float CursorX = PanelX + (PanelWidth - ContentW) * 0.5f;

		TextRender()->TextColor(BaseTextColor.WithMultipliedAlpha(0.82f));
		TextRender()->Text(CursorX, LabelY, LabelFontSize, pAheadLabel);
		CursorX += AheadLabelW + LabelGap;

		TextRender()->TextColor(AheadAccent);
		TextRender()->Text(CursorX, CountY, CountFontSize, aAheadCount);
		CursorX += AheadCountW + DividerGap;

		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.22f * RenderAlpha);
		IGraphics::CQuadItem Divider(CursorX + DividerWidth * 0.5f, PanelY + PanelHeight * 0.5f, DividerWidth, PanelHeight - PaddingY * 2.0f);
		Graphics()->QuadsDraw(&Divider, 1);
		Graphics()->QuadsEnd();
		CursorX += DividerWidth + DividerGap;

		TextRender()->TextColor(BaseTextColor.WithMultipliedAlpha(0.82f));
		TextRender()->Text(CursorX, LabelY, LabelFontSize, pBehindLabel);
		CursorX += BehindLabelW + LabelGap;

		TextRender()->TextColor(BehindAccent);
		TextRender()->Text(CursorX, CountY, CountFontSize, aBehindCount);
	}
	else
	{
		const CTeeRenderInfo PreviewTeeInfo = HasRefClient ? GameClient()->m_aClients[RefId].m_RenderInfo : GameClient()->m_aClients[0].m_RenderInfo;
		const CAnimState *pIdleState = CAnimState::GetIdle();

		auto RenderTeeRow = [&](float RowY, const char *pLabel, const ColorRGBA &Accent, const QmGoresRelativeProgress::SPlayerEntry *pEntries, int TotalCount, int ShownCount, const char *pOverflow) {
			const float TextY = RowY + (RowHeight - LabelFontSize) * 0.5f;
			char aCountText[16];
			str_format(aCountText, sizeof(aCountText), "%d", TotalCount);
			const float LabelW = TextRender()->TextWidth(LabelFontSize, pLabel);

			TextRender()->TextColor(BaseTextColor.WithMultipliedAlpha(0.82f));
			TextRender()->Text(PanelX + PaddingX, TextY, LabelFontSize, pLabel);
			TextRender()->TextColor(Accent);
			TextRender()->Text(PanelX + PaddingX + LabelW + 2.5f, TextY, LabelFontSize, aCountText);

			float TeeX = PanelX + PaddingX + LabelColWidth + LabelGap + TeeSize * 0.5f;
			const float TeeCenterY = RowY + RowHeight * 0.52f;
			for(int Index = 0; Index < ShownCount; ++Index)
			{
				const auto &Entry = pEntries[Index];
				CTeeRenderInfo TeeInfo = (Entry.m_ClientId >= 0 && Entry.m_ClientId < MAX_CLIENTS) ? GameClient()->m_aClients[Entry.m_ClientId].m_RenderInfo : PreviewTeeInfo;
				TeeInfo.m_Size = TeeSize;
				vec2 OffsetToMid;
				CRenderTools::GetRenderTeeOffsetToRenderedTee(pIdleState, &TeeInfo, OffsetToMid);
				float Alpha = RenderAlpha;
				int Emote = (Entry.m_ClientId >= 0 && Entry.m_ClientId < MAX_CLIENTS) ? GameClient()->m_aClients[Entry.m_ClientId].m_RenderCur.m_Emote : EMOTE_NORMAL;
				if(Entry.m_Frozen)
				{
					Alpha *= 0.6f;
					TeeInfo.m_ColorBody.r *= 0.45f;
					TeeInfo.m_ColorBody.g *= 0.45f;
					TeeInfo.m_ColorBody.b *= 0.45f;
					TeeInfo.m_ColorFeet.r *= 0.45f;
					TeeInfo.m_ColorFeet.g *= 0.45f;
					TeeInfo.m_ColorFeet.b *= 0.45f;
					Emote = EMOTE_PAIN;
				}
				RenderTools()->RenderTee(pIdleState, &TeeInfo, Emote, vec2(1.0f, 0.0f), vec2(TeeX, TeeCenterY + OffsetToMid.y), Alpha);
				TeeX += TeeStep;
			}
			if(pOverflow[0] != '\0')
			{
				TextRender()->TextColor(BaseTextColor.WithMultipliedAlpha(0.75f));
				TextRender()->Text(TeeX - TeeStep + TeeSize * 0.5f + 2.5f, TextY, LabelFontSize, pOverflow);
			}
		};

		const float Row0Y = PanelY + PaddingY;
		const float Row1Y = Row0Y + RowHeight + RowGap;
		RenderTeeRow(Row0Y, pAheadLabel, AheadAccent, Summary.m_aAhead.data(), Summary.m_AheadCount, AheadShown, aAheadOverflow);
		RenderTeeRow(Row1Y, pBehindLabel, BehindAccent, Summary.m_aBehind.data(), Summary.m_BehindCount, BehindShown, aBehindOverflow);
	}

	GameClient()->m_HudEditor.UpdateVisibleRect(EHudEditorElement::GoresRelativeProgress, PanelRect);
}
catch(const std::bad_alloc &)
{
	return;
}
catch(const std::length_error &)
{
	return;
}

void CHud::RenderRecord()
{
	const auto Capture = GameClient()->m_HudEditor.Capture("record");
	if(GameClient()->m_MapBestTimeSeconds != FinishTime::UNSET && GameClient()->m_MapBestTimeSeconds != FinishTime::NOT_FINISHED_MILLIS)
	{
		char aBuf[64];
		TextRender()->Text(5, 75, 6, Localize("Server best:"), -1.0f);
		char aTime[32];
		int64_t TimeCentiseconds = static_cast<int64_t>(GameClient()->m_MapBestTimeSeconds) * 100 + static_cast<int64_t>(GameClient()->m_MapBestTimeMillis) / 10;
		str_time(TimeCentiseconds, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
		str_format(aBuf, sizeof(aBuf), "%s%s", GameClient()->m_MapBestTimeSeconds > 3600 ? "" : "   ", aTime);
		TextRender()->Text(53, 75, 6, aBuf, -1.0f);
	}

	if(GameClient()->m_ReceivedDDNetPlayerFinishTimes)
	{
		const int LocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
		if(!QmHudHasClientTarget(LocalId))
			return;

		const auto &LocalClient = GameClient()->m_aClients[LocalId];
		const int PlayerTimeSeconds = LocalClient.m_FinishTimeSeconds;
		if(PlayerTimeSeconds != FinishTime::NOT_FINISHED_MILLIS)
		{
			char aBuf[64];
			TextRender()->Text(5, 82, 6, Localize("Personal best:"), -1.0f);
			char aTime[32];
			const int PlayerTimeMillis = LocalClient.m_FinishTimeMillis;
			int64_t TimeCentiseconds = static_cast<int64_t>(PlayerTimeSeconds) * 100 + static_cast<int64_t>(PlayerTimeMillis) / 10;
			str_time(TimeCentiseconds, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			str_format(aBuf, sizeof(aBuf), "%s%s", PlayerTimeSeconds > 3600 ? "" : "   ", aTime);
			TextRender()->Text(53, 82, 6, aBuf, -1.0f);
		}
	}
	else
	{
		const float PlayerRecord = m_aPlayerRecord[g_Config.m_ClDummy];
		if(PlayerRecord > 0.0f)
		{
			char aBuf[64];
			TextRender()->Text(5, 82, 6, Localize("Personal best:"), -1.0f);
			char aTime[32];
			str_time_float(PlayerRecord, TIME_HOURS_CENTISECS, aTime, sizeof(aTime));
			str_format(aBuf, sizeof(aBuf), "%s%s", PlayerRecord > 3600 ? "" : "   ", aTime);
			TextRender()->Text(53, 82, 6, aBuf, -1.0f);
		}
	}
}

void CHud::RenderLyricsIsland(bool HideLyrics)
{
	const bool EditorActive = GameClient()->m_HudEditor.IsActive();
	const bool Attached = g_Config.m_QmLyricsIslandFollowWidth != 0;
	const bool Enabled = g_Config.m_QmLyricsEnable && g_Config.m_QmLyricsSeparateIsland && g_Config.m_QmLyricsInMediaIsland;
	auto &Visibility = m_LyricsVisibility;
	const bool CanShow = Enabled && (!Attached || m_LyricsIslandAnchorValid || EditorActive);
	const auto &Lyrics = GameClient()->m_LyricsPresentation.Frame();
	const bool HasLyrics = CanShow && Lyrics.m_RowCount > 0;
	if(!CanShow && Visibility.m_Position == 0.0f && !Visibility.m_TargetVisible)
		return;
	EnsureMediaIslandFrameCache();
	const float Dt = std::clamp(GameClient()->UiRuntimeV2()->FrameDt(), 0.0f, 0.1f);
	const int MotionLevel = g_Config.m_QmUiMotionLevel;
	const auto &MediaState = m_MediaIslandFrameCache.m_MediaState;
	const bool Playing = MediaState.m_Playing;
	Visibility.Update(HasLyrics, Playing, CanShow && EditorActive, Dt, MotionLevel);
	if(Visibility.m_Presence <= 0.005f && !Visibility.m_TargetVisible)
		return;

	const char *apRows[] = {Lyrics.m_aaRows[0], Lyrics.m_aaRows[1]};
	int Count = Lyrics.m_RowCount;
	float Progress = Lyrics.m_Progress;
	if(!HasLyrics && CanShow && EditorActive)
	{
		apRows[0] = g_Config.m_QmLyricsLanguage == 1 ? Localize("Lyrics translation") : Localize("Lyrics");
		apRows[1] = Localize("Lyrics translation");
		Count = g_Config.m_QmLyricsLanguage == 2 ? 2 : 1;
	}
	if(HasLyrics || (CanShow && EditorActive))
		Visibility.CacheRows(apRows, Count, Progress);
	else
	{
		Count = Visibility.m_CachedRowCount;
		for(int i = 0; i < Count; ++i)
			apRows[i] = Visibility.m_aaCachedRows[i];
		Progress = Visibility.m_CachedProgress;
	}
	// 通知占位期间仍更新歌词和暂停计时，收回后直接显示当前行。
	if(HideLyrics)
		return;
	// 主岛与歌词同时退场时，附岛仍沿最后一个有效锚点收起。
	const bool RetainAnchor = Attached && !Visibility.m_TargetVisible && m_LyricsIslandAnchor.w > 0.0f;
	const CUIRect Anchor = m_LyricsIslandAnchorValid || RetainAnchor ? m_LyricsIslandAnchor : CUIRect{m_Width * 0.5f - 52.5f, 5.0f, 105.0f, 11.2f};
	QmRenderLyricsIsland(*Graphics(), *TextRender(), GameClient()->m_HudEditor, Anchor, m_Width, m_Height,
		apRows, Count, Progress, MediaIslandBlurBackdrop(), Visibility.m_Position);
}

void CHud::RenderAttachedIslands(const QmIslandMessages::SMessage &Message)
{
	// 计时只跟着分支世界推进的 tick 走，不走墙钟：进入练习起算，
	// /r、传送、重开、死亡回退都不清零，显示的是整段练习会话的用时。
	const SHudPracticeIslandText Text = QmHudPracticeIslandText(
		GameClient()->m_FastPractice.Enabled(), g_Config.m_QmFastPracticeTimer != 0,
		GameClient()->m_FastPractice.PracticeRunCentiseconds(),
		Localize("Fast practice"), Localize("Available practice commands: "));
	const bool ShowMessage = Message.m_Kind != QmIslandMessages::EKind::NONE;
	if(Text.m_RowCount <= 0 && !ShowMessage)
		return;

	CUIRect Anchor = m_LyricsIslandAnchorValid ? m_LyricsIslandAnchor : CUIRect{m_Width * 0.5f - 52.5f, 5.0f, 105.0f, 11.2f};
	const bool FollowWidth = g_Config.m_QmLyricsIslandFollowWidth != 0;
	if(ShowMessage)
	{
		const auto Capture = GameClient()->m_HudEditor.Capture("island_message");
		const auto Capsule = m_MessageMotion.Layout(Anchor, m_Height);
		QmRenderIslandMessage(*Graphics(), *TextRender(), *Ui(), Capsule, m_MessageSurfaceDrawn, Message, m_QqIcon);
		// 关闭主岛的所有常驻内容后，通知仍能独立出现；有主岛时只绘制一次融合轮廓。
		if(g_Config.m_QmHudIslandEnabled && !m_MediaIslandLastVisibleRectValid)
		{
			auto Glow = UpdateIslandGlow(time_get(), false, 0);
			Glow.m_Alpha *= Capsule.m_ContentAlpha;
			Glow.m_RimOpacity *= Capsule.m_ContentAlpha;
			const float Pixel = QmHudMediaIslandScreenPixelSize(0.0f, 0.0f, m_Width, m_Height, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
			qm_island::DrawGlowGeometry(*Graphics(), Capsule.m_Rect, Capsule.m_Radius, Pixel, Glow, false);
		}
		if(Capsule.m_Rect.h > 0.0f)
			Anchor = QmIslandPracticeAnchor(Anchor, {Anchor.x, Capsule.m_Rect.y, Anchor.w, Capsule.m_Rect.h});
	}
	else if(g_Config.m_QmLyricsEnable && g_Config.m_QmLyricsSeparateIsland && g_Config.m_QmLyricsInMediaIsland &&
		m_LyricsVisibility.m_Presence > 0.005f)
	{
		const int LyricsRowCount = std::clamp(m_LyricsVisibility.m_CachedRowCount, 1, 2);
		const CUIRect LyricsAnchor = m_LyricsIslandAnchorValid || m_LyricsIslandAnchor.w > 0.0f ? m_LyricsIslandAnchor : Anchor;
		Anchor = QmIslandPracticeAnchor(LyricsAnchor, QmLyricsIslandLayout(LyricsAnchor, m_Width, m_Height, LyricsRowCount, FollowWidth));
	}
	if(Text.m_RowCount > 0)
		RenderPracticeIsland(Text, Anchor, FollowWidth);
}

void CHud::RenderPracticeIsland(const SHudPracticeIslandText &Text, const CUIRect &Anchor, bool FollowWidth)
{
	const auto Capture = GameClient()->m_HudEditor.Capture("practice_island");
	constexpr float FontSize = 4.368f;
	constexpr float PaddingX = 4.9f;
	constexpr float RowHeight = 4.9f;
	constexpr float VerticalPadding = 1.75f;
	const float PanelHeight = VerticalPadding * 2.0f + RowHeight * Text.m_RowCount;

	const auto PreviousPreset = TextRender()->GetFontPreset();
	const auto PreviousFlags = TextRender()->GetRenderFlags();
	const auto PreviousOutline = TextRender()->GetTextOutlineColor();
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender()->SetRenderFlags(0);
	TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f);

	const float RowsWidth = std::max(TextRender()->TextWidth(FontSize, Text.m_aPrimary),
		TextRender()->TextWidth(FontSize, Text.m_aSecondary));
	// 跟随主岛宽度时与歌词附岛同宽；关闭跟随时至少保留 105 单位，长译文按内容扩张。
	const float ContentWidth = std::max(FollowWidth ? Anchor.w : 105.0f, RowsWidth + PaddingX * 2.0f);
	const float PanelWidth = std::clamp(ContentWidth, 70.0f, std::max(70.0f, m_Width - 8.0f));
	const float PanelX = std::clamp(Anchor.x + (Anchor.w - PanelWidth) * 0.5f, 4.0f, std::max(4.0f, m_Width - 4.0f - PanelWidth));
	const float PanelY = QmIslandAttachmentY(Anchor, PanelHeight, m_Height);

	ColorRGBA Background = ResolveConfiguredHudIslandBackground();
	DrawSmoothRoundedRect(Graphics(), PanelX, PanelY, PanelWidth, PanelHeight,
		std::min(PanelHeight * 0.5f, 4.9f), Background);

	const char *apRows[] = {Text.m_aPrimary, Text.m_aSecondary};
	const CUIRect TextRect{PanelX + PaddingX, PanelY + VerticalPadding,
		std::max(0.0f, PanelWidth - PaddingX * 2.0f), std::max(0.0f, PanelHeight - VerticalPadding * 2.0f)};
	QmRenderLyricsRows(*Graphics(), *TextRender(), TextRect, apRows, Text.m_RowCount, FontSize,
		ui_token::color::ADAPTIVE_ON_DARK.WithAlpha(0.90f), 0.0f);

	TextRender()->SetFontPreset(PreviousPreset);
	TextRender()->SetRenderFlags(PreviousFlags);
	TextRender()->TextOutlineColor(PreviousOutline);
}
