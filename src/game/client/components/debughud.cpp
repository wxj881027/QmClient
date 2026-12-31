/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "debughud.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/collision_position.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/localization.h>

static constexpr int64_t GRAPH_MAX_VALUES = 128;

namespace
{
	void DrawDebugHudRow(ITextRender &TextRender, float ScreenWidth, float Y, float FontSize, const char *pLabel, const char *pValue)
	{
		const float Right = ScreenWidth - ui_token::spacing::SM;
		const float Left = ScreenWidth - std::min(100.0f, ScreenWidth * 0.45f);
		const float ValueWidth = TextRender.TextWidth(FontSize, pValue);
		const float LabelWidth = TextRender.TextWidth(FontSize, pLabel);
		const float Available = std::max(1.0f, Right - Left - ui_token::spacing::XS);
		const float FittedSize = FontSize * std::min(1.0f, Available / std::max(1.0f, ValueWidth + LabelWidth));
		TextRender.Text(Left, Y, FittedSize, pLabel);
		TextRender.Text(Right - TextRender.TextWidth(FittedSize, pValue), Y, FittedSize, pValue);
	}
}

CDebugHud::CDebugHud() :
	m_RampGraph(GRAPH_MAX_VALUES, 2, false),
	m_ZoomedInGraph(GRAPH_MAX_VALUES, 2, false)
{
}

float CDebugHud::RenderNetCorrections(float StartY)
{
	if(!g_Config.m_Debug || g_Config.m_ClShowPerf || !GameClient()->m_Snap.m_pLocalCharacter || !GameClient()->m_Snap.m_pLocalPrevCharacter)
		return StartY;

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	const float Velspeed = length(vec2(GameClient()->m_Snap.m_pLocalCharacter->m_VelX / 256.0f, GameClient()->m_Snap.m_pLocalCharacter->m_VelY / 256.0f)) * Client()->GameTickSpeed();
	const float VelspeedX = GameClient()->m_Snap.m_pLocalCharacter->m_VelX / 256.0f * Client()->GameTickSpeed();
	const float VelspeedY = GameClient()->m_Snap.m_pLocalCharacter->m_VelY / 256.0f * Client()->GameTickSpeed();
	const float Ramp = VelocityRamp(Velspeed, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampStart, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampRange, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampCurvature);
	const CCharacter *pCharacter = GameClient()->m_GameWorld.GetCharacterById(GameClient()->m_Snap.m_LocalClientId);

	const float FontSize = ui_token::hud::font::DebugSize(Width, Height);
	const float LineHeight = FontSize + 1.0f;

	float y = StartY;
	char aBuf[128];
	const auto &&RenderRow = [&](const char *pLabel, const char *pValue) {
		DrawDebugHudRow(*TextRender(), Width, y, FontSize, pLabel, pValue);
		y += LineHeight;
	};

	TextRender()->TextColor(TextRender()->DefaultTextColor());

	str_format(aBuf, sizeof(aBuf), Localize("%.0f Bps"), Velspeed / 32);
	RenderRow(Localize("Speed"), aBuf);

	str_format(aBuf, sizeof(aBuf), Localize("%.0f Bps"), VelspeedX / 32 * Ramp);
	RenderRow(Localize("Horizontal speed × ramp"), aBuf);

	str_format(aBuf, sizeof(aBuf), Localize("%.0f Bps"), VelspeedY / 32);
	RenderRow(Localize("Vertical speed"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%.2f", Ramp);
	RenderRow(Localize("Velocity ramp"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%d", pCharacter == nullptr ? -1 : pCharacter->m_TeleCheckpoint);
	RenderRow(Localize("Teleport checkpoint"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%d / %d", pCharacter == nullptr ? -1 : pCharacter->GetPureTuneZone(), pCharacter == nullptr ? -1 : pCharacter->GetOverriddenTuneZone());
	RenderRow(Localize("Tune zone (map / override)"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%.2f", GameClient()->m_Snap.m_pLocalCharacter->m_X / 32.0f);
	RenderRow(Localize("Position X"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%.2f", GameClient()->m_Snap.m_pLocalCharacter->m_Y / 32.0f);
	RenderRow(Localize("Position Y"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_Snap.m_pLocalCharacter->m_Angle);
	RenderRow(Localize("Angle"), aBuf);

	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->NetobjNumCorrections());
	RenderRow(Localize("Network object corrections"), aBuf);
	RenderRow(Localize("Last corrected field"), GameClient()->NetobjCorrectedOn());

	return y;
}

float CDebugHud::RenderParticleDiagnostics(float StartY)
{
	if(!g_Config.m_Debug || g_Config.m_ClShowPerf)
		return StartY;

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	const float FontSize = ui_token::hud::font::DebugSize(Width, Height);
	float y = StartY;
	char aBuf[128];
	const auto &&RenderRow = [&](const char *pLabel, const char *pValue) {
		DrawDebugHudRow(*TextRender(), Width, y, FontSize, pLabel, pValue);
		y += FontSize + 1.0f;
	};

	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_SpawnEventsProcessed);
	RenderRow(Localize("Spawn events received"), aBuf);
	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_SpawnEffectsDispatched);
	RenderRow(Localize("Spawn particles dispatched"), aBuf);
	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_SpawnEffectsFiltered);
	RenderRow(Localize("Spawn effects filtered"), aBuf);
	str_format(aBuf, sizeof(aBuf), "%d", GameClient()->m_SpawnParticleAddFailures);
	RenderRow(Localize("Spawn particle failures"), aBuf);
	RenderRow(Localize("Particle skin"), GameClient()->m_ParticlesSkin.m_Loaded ? Localize("Valid") : Localize("Invalid"));

	return y;
}

void CDebugHud::RenderTuning()
{
	enum
	{
		DBG_TUNING_OFF = 0,
		DBG_TUNING_SHOW_CHANGED,
		DBG_TUNING_SHOW_ALL,
	};

	if(g_Config.m_DbgTuning == DBG_TUNING_OFF)
		return;

	const CCharacter *pCharacter = GameClient()->m_GameWorld.GetCharacterById(GameClient()->m_Snap.m_LocalClientId);

	const CTuningParams *pGlobalTuning = GameClient()->GetTuning(0);
	const CTuningParams *pZoneTuning = !GameClient()->m_GameWorld.m_WorldConfig.m_UseTuneZones || pCharacter == nullptr ? nullptr : GameClient()->GetTuning(pCharacter->GetOverriddenTuneZone());
	const CTuningParams *pActiveTuning = pZoneTuning == nullptr ? pGlobalTuning : pZoneTuning;

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	const float FontSize = ui_token::hud::font::DebugSize(Width, Height);

	const float StartY = 50.0f;
	float y = StartY;
	float StartX = 30.0f;
	const auto &&RenderRow = [&](const char *pCol1, const char *pCol2, const char *pCol3) {
		float x = StartX;
		TextRender()->Text(x - TextRender()->TextWidth(FontSize, pCol1), y, FontSize, pCol1);

		x += 30.0f;
		TextRender()->Text(x - TextRender()->TextWidth(FontSize, pCol2), y, FontSize, pCol2);

		x += 10.0f;
		TextRender()->Text(x, y, FontSize, pCol3);

		y += FontSize + 1.0f;

		if(y >= Height - 80.0f)
		{
			y = StartY;
			StartX += 130.0f;
		}
	};

	for(int i = 0; i < CTuningParams::Num(); i++)
	{
		float CurrentGlobal, CurrentZone, Standard;
		pGlobalTuning->Get(i, &CurrentGlobal);
		if(pZoneTuning == nullptr)
			CurrentZone = 0.0f;
		else
			pZoneTuning->Get(i, &CurrentZone);
		CTuningParams::DEFAULT.Get(i, &Standard);

		if(g_Config.m_DbgTuning == DBG_TUNING_SHOW_CHANGED && Standard == CurrentGlobal && (pZoneTuning == nullptr || Standard == CurrentZone))
			continue; // skip unchanged params

		if(y == StartY)
		{
			TextRender()->TextColor(TextRender()->DefaultTextColor());
			RenderRow(Localize("Standard"), Localize("Current"), Localize("Tuning parameter"));
		}

		ColorRGBA TextColor;
		if(g_Config.m_DbgTuning == DBG_TUNING_SHOW_ALL && Standard == CurrentGlobal && (pZoneTuning == nullptr || Standard == CurrentZone))
			TextColor = ColorRGBA(0.75f, 0.75f, 0.75f, 1.0f); // grey: value unchanged globally and in current zone
		else if(Standard == CurrentGlobal && pZoneTuning != nullptr && Standard != CurrentZone)
			TextColor = ColorRGBA(0.6f, 0.6f, 1.0f, 1.0f); // blue: value changed only in current zone
		else if(Standard != CurrentGlobal && pZoneTuning != nullptr && Standard == CurrentZone)
			TextColor = ColorRGBA(0.4f, 1.0f, 0.4f, 1.0f); // green: value changed globally but reset to default by tune zone
		else
			TextColor = ColorRGBA(1.0f, 0.5f, 0.5f, 1.0f); // red: value changed globally
		TextRender()->TextColor(TextColor);

		char aBufStandard[32];
		str_format(aBufStandard, sizeof(aBufStandard), "%.2f", Standard);
		char aBufCurrent[32];
		str_format(aBufCurrent, sizeof(aBufCurrent), "%.2f", pZoneTuning == nullptr ? CurrentGlobal : CurrentZone);
		RenderRow(aBufStandard, aBufCurrent, CTuningParams::Name(i));
	}

	TextRender()->TextColor(TextRender()->DefaultTextColor());
	if(g_Config.m_DbgTuning == DBG_TUNING_SHOW_CHANGED)
		return;

	// Render Velspeed.X * Ramp Graphs
	Graphics()->MapScreen(0.0f, 0.0f, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	// Make sure graph positions and sizes are aligned with pixels to avoid lines overlapping graph edges
	const float GraphSpacing = std::round(Graphics()->ScreenWidth() / 100.0f);
	const float GraphW = std::round(Graphics()->ScreenWidth() / 4.0f);
	const float GraphH = std::round(Graphics()->ScreenHeight() / 6.0f);
	const float GraphX = GraphW;
	const float GraphY = Graphics()->ScreenHeight() - GraphH - GraphSpacing;

	const int StepSizeRampGraph = 270;
	const int StepSizeZoomedInGraph = 14;
	if(m_OldVelrampStart != pActiveTuning->m_VelrampStart || m_OldVelrampRange != pActiveTuning->m_VelrampRange || m_OldVelrampCurvature != pActiveTuning->m_VelrampCurvature)
	{
		m_OldVelrampStart = pActiveTuning->m_VelrampStart;
		m_OldVelrampRange = pActiveTuning->m_VelrampRange;
		m_OldVelrampCurvature = pActiveTuning->m_VelrampCurvature;

		m_RampGraph.Init(0.0f, 0.0f);
		m_SpeedTurningPoint = 0;
		float PreviousRampedSpeed = 1.0f;
		for(int64_t i = 0; i < GRAPH_MAX_VALUES; i++)
		{
			// This is a calculation of the speed values per second on the X axis, from 270 to 34560 in steps of 270
			const float Speed = (i + 1) * StepSizeRampGraph;
			const float Ramp = VelocityRamp(Speed, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampStart, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampRange, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampCurvature);
			const float RampedSpeed = Speed * Ramp;
			if(RampedSpeed >= PreviousRampedSpeed)
			{
				m_RampGraph.InsertAt(i, RampedSpeed / 32, ColorRGBA(0.0f, 1.0f, 0.0f, 0.75f));
				m_SpeedTurningPoint = Speed;
			}
			else
			{
				m_RampGraph.InsertAt(i, RampedSpeed / 32, ColorRGBA(1.0f, 0.0f, 0.0f, 0.75f));
			}
			PreviousRampedSpeed = RampedSpeed;
		}
		m_RampGraph.Scale(GRAPH_MAX_VALUES - 1);

		m_ZoomedInGraph.Init(0.0f, 0.0f);
		PreviousRampedSpeed = 1.0f;
		m_MiddleOfZoomedInGraph = m_SpeedTurningPoint;
		for(int64_t i = 0; i < GRAPH_MAX_VALUES; i++)
		{
			// This is a calculation of the speed values per second on the X axis, from (MiddleOfZoomedInGraph - 64 * StepSize) to (MiddleOfZoomedInGraph + 64 * StepSize)
			const float Speed = m_MiddleOfZoomedInGraph - 64 * StepSizeZoomedInGraph + i * StepSizeZoomedInGraph;
			const float Ramp = VelocityRamp(Speed, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampStart, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampRange, GameClient()->m_aTuning[g_Config.m_ClDummy].m_VelrampCurvature);
			const float RampedSpeed = Speed * Ramp;
			if(RampedSpeed >= PreviousRampedSpeed)
			{
				m_ZoomedInGraph.InsertAt(i, RampedSpeed / 32, ColorRGBA(0.0f, 1.0f, 0.0f, 0.75f));
				m_SpeedTurningPoint = Speed;
			}
			else
			{
				m_ZoomedInGraph.InsertAt(i, RampedSpeed / 32, ColorRGBA(1.0f, 0.0f, 0.0f, 0.75f));
			}
			if(i == 0)
			{
				m_ZoomedInGraph.SetMin(RampedSpeed / 32);
			}
			PreviousRampedSpeed = RampedSpeed;
		}
		m_ZoomedInGraph.Scale(GRAPH_MAX_VALUES - 1);
	}

	const float GraphFontSize = ui_token::hud::font::DebugSize(Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), Localize("Horizontal speed × ramp (%d to %d blocks/s)"), StepSizeRampGraph / 32, 128 * StepSizeRampGraph / 32);
	char aPeak[128];
	str_format(aPeak, sizeof(aPeak), Localize("Peak speed: %.2f blocks/s"), m_SpeedTurningPoint / 32);
	m_RampGraph.Render(Graphics(), TextRender(), GraphX, GraphY, GraphW, GraphH, GraphFontSize, aBuf, aPeak);
	str_format(aBuf, sizeof(aBuf), Localize("Turning point (%d to %d blocks/s)"), ((int)m_MiddleOfZoomedInGraph - 64 * StepSizeZoomedInGraph) / 32, ((int)m_MiddleOfZoomedInGraph + 64 * StepSizeZoomedInGraph) / 32);
	m_ZoomedInGraph.Render(Graphics(), TextRender(), GraphX + GraphW + GraphSpacing, GraphY, GraphW, GraphH, GraphFontSize, aBuf);
}

void CDebugHud::RenderHint()
{
	if(!g_Config.m_Debug)
		return;

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	const float FontSize = ui_token::hud::font::DebugSize(Width, Height);
	const float Spacing = 5.0f;
	// TClient：状态栏渲染在屏幕最底部，底部提示文本需要向上避让
	const float StatusBarHeight = g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f;

	TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->Text(Spacing, Height - FontSize - Spacing - StatusBarHeight, FontSize, Localize("Debug mode enabled. Press Ctrl+Shift+D to disable debug mode."));
}

void CDebugHud::RenderSwitchTileInfo()
{
	if(!g_Config.m_Debug)
		return;

	const CCollision *pCollision = GameClient()->Collision();
	if(!pCollision)
		return;

	const vec2 TargetPos = GameClient()->m_Controls.DisplayCursorWorldPos();
	if(!QmCollision::CanRoundPosition(TargetPos))
		return;
	const int MapIndex = pCollision->GetMapIndex(TargetPos);
	if(MapIndex < 0)
		return;

	const int Width = pCollision->GetWidth();
	if(Width <= 0)
		return;

	const int TileX = MapIndex % Width;
	const int TileY = MapIndex / Width;
	const int SwitchType = pCollision->GetSwitchType(MapIndex);
	const int SwitchDelay = pCollision->GetSwitchDelay(MapIndex);
	const int SwitchNumber = pCollision->GetSwitchNumber(MapIndex);

	const float Height = 300.0f;
	const float WidthScreen = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, WidthScreen, Height);

	const float FontSize = ui_token::hud::font::DebugSize(WidthScreen, Height);
	const float Spacing = 5.0f;
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), Localize("Switch tile: type=%d delay=%d number=%d (x=%d y=%d)"), SwitchType, SwitchDelay, SwitchNumber, TileX, TileY);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	const float TextWidth = TextRender()->TextWidth(FontSize, aBuf);
	const float X = std::max(Spacing, WidthScreen - Spacing - TextWidth);
	// TClient：状态栏渲染在屏幕最底部，底部文本需要向上避让
	const float StatusBarHeight = g_Config.m_QmStatusBar ? g_Config.m_QmStatusBarHeight : 0.0f;
	const float Y = Height - FontSize - Spacing - StatusBarHeight;
	TextRender()->Text(X, Y, FontSize, aBuf);
}

void CDebugHud::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetFontPreset(ui_token::hud::font::DEBUG_PRESET);
	RenderTuning();
	// 右侧诊断文本按段落依次向下排列，避免各行互相覆盖
	float DebugTextY = 50.0f;
	DebugTextY = RenderNetCorrections(DebugTextY);
	RenderParticleDiagnostics(DebugTextY);
	RenderHint();
	RenderSwitchTileInfo();
}
