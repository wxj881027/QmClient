#include "freezebars.h"

#include "freeze_overlay.h"

#include <game/client/gameclient.h>

namespace
{
	constexpr float FREEZE_BAR_WIDTH = 64.0f;
	constexpr float FREEZE_BAR_HEIGHT = 16.0f;
	// 与实机冻结条一致的挂点：Tee 中心下方 32 单位（屏幕坐标向下为正）。
	constexpr float FREEZE_BAR_OFFSET_Y = 32.0f;
}

void CFreezeBars::RenderBarAt(const vec2 TeePos, const float Progress, const float Alpha, const float Scale)
{
	if(!g_Config.m_ClShowFreezeBars || Scale <= 0.0f || Alpha <= 0.0f)
		return;
	const float BarWidth = FREEZE_BAR_WIDTH * Scale;
	RenderFreezeBarPos(TeePos.x - BarWidth * 0.5f, TeePos.y + FREEZE_BAR_OFFSET_Y * Scale, BarWidth, FREEZE_BAR_HEIGHT * Scale, Progress, Alpha);
}

void CFreezeBars::RenderFreezeBar(const int ClientId)
{
	// 练习参与者（本体/分身）的冻结状态在分支世界里：服务器快照只描述另一条
	// 世界线，快照的 FreezeEnd 门槛与扩展显示门控都不能拿来判断练习冻结。
	const CCharacterCore *pPracticeCharacter = nullptr;
	int PracticeTick = 0;
	const bool InPractice = GameClient()->m_FastPractice.ResolvePracticeCharacterCore(ClientId, &pPracticeCharacter, PracticeTick);

	// pCharacter contains the predicted character for local players or the last snap for players who are spectated
	const CCharacterCore *pCharacter = InPractice ? pPracticeCharacter : &GameClient()->m_aClients[ClientId].m_Predicted;

	if(!FreezeOverlay(pCharacter->m_FreezeEnd, g_Config.m_ClShowFreezeBars, g_Config.m_ClFreezeStars).m_Bar || pCharacter->m_FreezeStart == 0 || pCharacter->m_FreezeEnd <= pCharacter->m_FreezeStart)
	{
		return;
	}

	if(!InPractice)
	{
		if(!GameClient()->m_Snap.m_aCharacters[ClientId].m_HasExtendedDisplayInfo)
			return;
		// 服务端还没确认冻结时不画，避免误预测的冻结条闪现。
		if(GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData.m_FreezeEnd <= 0)
			return;
	}

	// 预测角色的冻结 tick 位于预测时间轴，要和它被预测到的 tick 比较。
	int Tick = Client()->GameTick(g_Config.m_ClDummy);
	if(InPractice)
	{
		// 分支世界有自己的时钟，服务器暂停时两者会分叉。
		Tick = PracticeTick;
	}
	else if(GameClient()->m_aClients[ClientId].m_IsPredictedLocal)
	{
		Tick = Client()->PredGameTick(g_Config.m_ClDummy);
	}
	else if(GameClient()->m_aClients[ClientId].m_IsPredicted)
	{
		Tick = Client()->GetPredictionTick();
	}

	const int64_t Max = (int64_t)pCharacter->m_FreezeEnd - pCharacter->m_FreezeStart;
	float FreezeProgress = std::clamp<int64_t>(Max - ((int64_t)Tick - pCharacter->m_FreezeStart), 0, Max) / (float)Max;
	if(FreezeProgress <= 0.0f)
	{
		return;
	}

	const bool InFreezeArea = pCharacter->m_IsInFreeze || (!InPractice &&
								      (GameClient()->m_Snap.m_aCharacters[ClientId].m_ExtendedData.m_Flags & CHARACTERFLAG_IN_FREEZE) != 0);
	const float Alpha = FreezeOverlayAlpha(GameClient()->OtherTeamAlpha(ClientId), InFreezeArea, g_Config.m_ClFreezeBarsAlphaInsideFreeze);
	RenderBarAt(GameClient()->m_aClients[ClientId].m_RenderPos, FreezeProgress, Alpha);
}

void CFreezeBars::RenderFreezeBarPos(float x, const float y, const float Width, const float Height, float Progress, const float Alpha)
{
	Progress = std::clamp(Progress, 0.0f, 1.0f);

	// what percentage of the end pieces is used for the progress indicator and how much is the rest
	// half of the ends are used for the progress display
	const float RestPct = 0.5f;
	const float ProgPct = 0.5f;

	const float EndWidth = Height; // to keep the correct scale - the height of the sprite is as long as the width
	const float BarHeight = Height;
	const float WholeBarWidth = Width;
	const float MiddleBarWidth = WholeBarWidth - (EndWidth * 2.0f);
	const float EndProgressWidth = EndWidth * ProgPct;
	const float EndRestWidth = EndWidth * RestPct;
	const float ProgressBarWidth = WholeBarWidth - (EndProgressWidth * 2.0f);
	const float EndProgressProportion = EndProgressWidth / ProgressBarWidth;
	const float MiddleProgressProportion = MiddleBarWidth / ProgressBarWidth;

	// beginning piece
	float BeginningPieceProgress = 1;
	if(Progress <= EndProgressProportion)
	{
		BeginningPieceProgress = Progress / EndProgressProportion;
	}

	IGraphics *pGraphics = Graphics();
	const auto &Skin = GameClient()->m_HudSkin;
	const auto DrawPiece = [&](IGraphics::CTextureHandle Texture, float Left, float PieceWidth, float U0, float U1) {
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(1.f, 1.f, 1.f, Alpha);
		pGraphics->QuadsSetSubsetFree(U0, 0, U1, 0, U1, 1, U0, 1);
		const IGraphics::CQuadItem Quad(Left, y, PieceWidth, BarHeight);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
	};

	pGraphics->WrapClamp();
	DrawPiece(Skin.m_SpriteHudFreezeBarFullLeft, x, EndRestWidth + EndProgressWidth * BeginningPieceProgress, 0, RestPct + ProgPct * BeginningPieceProgress);
	if(BeginningPieceProgress < 1.0f)
	{
		DrawPiece(Skin.m_SpriteHudFreezeBarEmptyRight, x + EndRestWidth + EndProgressWidth * BeginningPieceProgress,
			EndProgressWidth * (1.0f - BeginningPieceProgress), ProgPct - ProgPct * BeginningPieceProgress, 0);
	}

	// middle piece
	x += EndWidth;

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

	DrawFreezeBarMiddle(x, MiddleBarWidth, EndWidth, MiddlePieceProgress, [&](bool Full, float Left, float PieceWidth, float U0, float U1) {
		DrawPiece(Full ? Skin.m_SpriteHudFreezeBarFull : Skin.m_SpriteHudFreezeBarEmpty, Left, PieceWidth, U0, U1);
	});

	// end piece
	x += MiddleBarWidth;
	float EndingPieceProgress = 1;
	if(Progress <= 1)
	{
		if(Progress <= (EndProgressProportion + MiddleProgressProportion))
		{
			EndingPieceProgress = 0;
		}
		else
		{
			EndingPieceProgress = (Progress - EndProgressProportion - MiddleProgressProportion) / EndProgressProportion;
		}
	}
	if(EndingPieceProgress > 0.0f)
	{
		DrawPiece(Skin.m_SpriteHudFreezeBarFullLeft, x, EndProgressWidth * EndingPieceProgress, 1, 1.0f - ProgPct * EndingPieceProgress);
	}
	DrawPiece(Skin.m_SpriteHudFreezeBarEmptyRight, x + EndProgressWidth * EndingPieceProgress,
		EndProgressWidth * (1.0f - EndingPieceProgress) + EndRestWidth, ProgPct - ProgPct * (1.0f - EndingPieceProgress), 1);

	pGraphics->QuadsSetSubset(0, 0, 1, 1);
	pGraphics->SetColor(1.f, 1.f, 1.f, 1.f);
	pGraphics->WrapNormal();
}

inline bool CFreezeBars::IsPlayerInfoAvailable(int ClientId) const
{
	return GameClient()->m_Snap.m_aCharacters[ClientId].m_Active &&
	       !GameClient()->m_aClients[ClientId].m_PredictedDead &&
	       GameClient()->m_Snap.m_apPrevPlayerInfos[ClientId] != nullptr &&
	       GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
}

void CFreezeBars::OnRender()
{
	if(GameClient()->ReplaySessionStatus().ViewMode())
	{
		if(g_Config.m_ClShowFreezeBars)
			GameClient()->m_Ghost.RenderManualFreezeBars();
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(!g_Config.m_ClShowFreezeBars)
	{
		return;
	}
	// get screen edges to avoid rendering offscreen
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	// expand the edges to prevent popping in/out onscreen
	//
	// it is assumed that the tee with the freeze bar fit into a 240x240 box centered on the tee
	// this may need to be changed or calculated differently in the future
	float BorderBuffer = 120;
	ScreenX0 -= BorderBuffer;
	ScreenX1 += BorderBuffer;
	ScreenY0 -= BorderBuffer;
	ScreenY1 += BorderBuffer;

	int LocalClientId = GameClient()->m_Snap.m_LocalClientId;

	// render everyone else's freeze bar, then our own
	for(int ClientId = 0; ClientId < MAX_CLIENTS; ClientId++)
	{
		if(ClientId == LocalClientId || !IsPlayerInfoAvailable(ClientId))
		{
			continue;
		}

		//don't render if the tee is offscreen
		vec2 *pRenderPos = &GameClient()->m_aClients[ClientId].m_RenderPos;
		if(pRenderPos->x < ScreenX0 || pRenderPos->x > ScreenX1 || pRenderPos->y < ScreenY0 || pRenderPos->y > ScreenY1)
		{
			continue;
		}

		RenderFreezeBar(ClientId);
	}
	if(LocalClientId != -1 && IsPlayerInfoAvailable(LocalClientId))
	{
		RenderFreezeBar(LocalClientId);
	}
}
