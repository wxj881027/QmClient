#include "QmIslandVotePanel.h"

#include "UiTextRenderState.h"
#include "UiTokens.h"

#include <game/client/components/hud_media_island_logic.h>
#include <game/localization.h>

void qm_island_vote::Render(IGraphics &Graphics, ITextRender &TextRender, const CUIRect &SectionRect, const SVoteRenderInput &Input)
{
	using namespace ui_token::island_vote;
	const float S = Input.m_Scale;
	const float Left = SectionRect.x + PAD_X * S;
	const float Right = SectionRect.x + SectionRect.w - PAD_X * S;
	const float W = Right - Left;
	const float H = SectionRect.h;
	if(W <= 0 || H < COMPACT_FONT * S || S <= 0 || Input.m_Alpha <= 0)
		return;
	const CUiScopedTextRenderState TextState(TextRender);
	const float Alpha = std::clamp(Input.m_Alpha, 0.0f, 1.0f);
	const float ExpandedAlpha = Alpha * (1.0f - QmHudMediaIslandLiquidSmoothStep(Input.m_CompactProgress * 1.4f));
	const float CompactAlpha = Alpha * QmHudMediaIslandLiquidSmoothStep((Input.m_CompactProgress - 0.35f) / 0.65f);
	const float Gap = 1.6f * S;
	const auto Pill = [&](float X, float Y, float Width, float Height, ColorRGBA Color, float A) {
		if(Width > 0 && Height > 0)
			Graphics.DrawRect(X, Y - Height * 0.5f, Width, Height, Color.WithMultipliedAlpha(A), IGraphics::CORNER_ALL, std::min(Width, Height) * 0.5f);
	};
	const auto Label = [&](float X, float Y, float Font, float Width, const char *pText, ColorRGBA Color, float A) {
		if(Width <= 0 || !pText || !*pText)
			return;
		CTextCursor Cursor;
		Cursor.SetPosition(vec2(X, Y - Font * 0.5f));
		Cursor.m_FontSize = Font;
		Cursor.m_LineWidth = Width + 0.01f;
		Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
		TextRender.TextColor(Color.WithMultipliedAlpha(A));
		TextRender.TextOutlineColor(TEXT_OUTLINE.WithMultipliedAlpha(A));
		TextRender.TextEx(&Cursor, pText);
	};
	const auto Bar = [&](float X, float Y, float Width, float Height, float A, bool Tick) {
		const float YesFrac = std::clamp(Input.m_AnimatedYes, 0.0f, 1.0f);
		const float NoFrac = std::clamp(Input.m_AnimatedNo, 0.0f, 1.0f - YesFrac);
		Pill(X, Y, Width, Height, TRACK_BG, A);
		Pill(X, Y, Width * YesFrac, Height, ui_token::color::SUCCESS, A);
		Pill(X + Width * (1.0f - NoFrac), Y, Width * NoFrac, Height, ui_token::color::DANGER, A);
		if(Tick)
			Pill(X + Width * 0.5f - S * 0.3f, Y, S * 0.6f, Height + S, THRESHOLD_TICK, A);
	};
	if(Input.m_ShowTopDivider)
		Pill(Left, SectionRect.y, W, 0.6f * S, DIVIDER, Alpha);
	const float Sub = SUB_FONT * S;
	if(ExpandedAlpha > 0.001f)
	{
		const float TitleY = SectionRect.y + H * 0.24f;
		const float TitleFont = TITLE_FONT * S;
		const float Dot = 2.2f * S;
		const bool Urgent = Input.m_SecondsLeft <= 5;
		Pill(Left, TitleY, Dot, Dot, Urgent ? ui_token::color::DANGER : ui_token::color::SUCCESS, ExpandedAlpha);
		char aSeconds[24];
		str_format(aSeconds, sizeof(aSeconds), "%ds", Input.m_SecondsLeft);
		const float TimerW = std::min(W * 0.28f, TextRender.TextWidth(Sub, aSeconds) + Gap * 2);
		Pill(Right - TimerW, TitleY, TimerW, Sub + Gap, Urgent ? TIMER_PILL_URGENT_BG : TIMER_PILL_BG, ExpandedAlpha);
		Label(Right - TimerW + Gap, TitleY, Sub, TimerW - Gap * 2, aSeconds, Urgent ? TIMER_TEXT_URGENT : TIMER_TEXT, ExpandedAlpha);
		const float TitleX = Left + Dot + Gap;
		float TitleW = Right - TimerW - Gap - TitleX;
		if(QmHudIslandVoteHasReason(Input.m_pReason, Localize("No reason given")) && TitleW > 43.0f * S)
		{
			const float ReasonW = std::min(TitleW * 0.36f, TextRender.TextWidth(Sub, Input.m_pReason) + 2 * Gap);
			const float ReasonX = TitleX + TitleW - ReasonW;
			Pill(ReasonX, TitleY, ReasonW, Sub + Gap, REASON_PILL_BG, ExpandedAlpha);
			Label(ReasonX + Gap, TitleY, Sub, ReasonW - 2 * Gap, Input.m_pReason, REASON_TEXT, ExpandedAlpha);
			TitleW -= ReasonW + Gap;
		}
		Label(TitleX, TitleY, TitleFont, TitleW, Input.m_pDescription, ui_token::color::NEUTRAL_WHITE, ExpandedAlpha);
		Bar(Left, SectionRect.y + H * 0.52f, W, BAR_HEIGHT * S, ExpandedAlpha, true);

		const float Y = SectionRect.y + H * 0.81f;
		char aYes[128], aNo[128], aHint[32];
		str_format(aYes, sizeof(aYes), "%s %s %d", Input.m_pYesKey, Localize("Yes"), Input.m_Yes);
		str_format(aNo, sizeof(aNo), "%d %s %s", Input.m_No, Localize("No"), Input.m_pNoKey);
		str_format(aHint, sizeof(aHint), "%d/%d", Input.m_Yes, Input.m_Total / 2 + 1);
		const float YesW = std::min(W * 0.48f, TextRender.TextWidth(Sub, aYes) + 2 * Gap);
		const float NoW = std::min(W * 0.48f, TextRender.TextWidth(Sub, aNo) + 2 * Gap);
		Pill(Left, Y, YesW, Sub + 2 * Gap, YES_PILL_BG, ExpandedAlpha);
		Label(Left + Gap, Y, Sub, YesW - 2 * Gap, aYes, ui_token::color::SUCCESS, ExpandedAlpha);
		Pill(Right - NoW, Y, NoW, Sub + 2 * Gap, NO_PILL_BG, ExpandedAlpha);
		Label(Right - NoW + Gap, Y, Sub, NoW - 2 * Gap, aNo, ui_token::color::DANGER, ExpandedAlpha);
		const float HintW = TextRender.TextWidth(Sub, aHint);
		if(2 * std::max(YesW, NoW) + HintW + Gap * 2 <= W)
			Label(Left + (W - HintW) * 0.5f, Y, Sub, HintW, aHint, HINT_TEXT, ExpandedAlpha);
	}
	if(CompactAlpha > 0.001f)
	{
		const float Y = SectionRect.y + H * 0.5f;
		const float Font = COMPACT_FONT * S;
		const bool Yes = Input.m_TakenChoice > 0;
		char aBadge[64], aTitle[256], aTally[64];
		str_format(aBadge, sizeof(aBadge), "%s %s", Yes ? "✓" : "✕", Yes ? Localize("Yes") : Localize("No"));
		str_format(aTitle, sizeof(aTitle), "· %s", Input.m_pDescription);
		str_format(aTally, sizeof(aTally), "%d:%d · %ds", Input.m_Yes, Input.m_No, Input.m_SecondsLeft);
		const float BadgeW = std::min(W * 0.25f, TextRender.TextWidth(Font, aBadge) + 2 * Gap);
		const float TallyW = std::min(W * 0.38f, TextRender.TextWidth(Sub, aTally));
		Pill(Left, Y, BadgeW, Font + Gap, Yes ? YES_PILL_BG : NO_PILL_BG, CompactAlpha);
		Label(Left + Gap, Y, Font, BadgeW - 2 * Gap, aBadge, Yes ? ui_token::color::SUCCESS : ui_token::color::DANGER, CompactAlpha);
		Label(Right - TallyW, Y, Sub, TallyW, aTally, COMPACT_TALLY_TEXT, CompactAlpha);
		const float Available = W - BadgeW - TallyW - 3 * Gap;
		const float BarW = Available > 38 * S ? std::min(20 * S, Available * 0.35f) : 0;
		if(BarW > 0)
			Bar(Right - TallyW - Gap - BarW, Y, BarW, COMPACT_BAR_HEIGHT * S, CompactAlpha, false);
		Label(Left + BadgeW + Gap, Y, Font, Available - BarW, aTitle, ui_token::color::NEUTRAL_WHITE, CompactAlpha);
	}
}
