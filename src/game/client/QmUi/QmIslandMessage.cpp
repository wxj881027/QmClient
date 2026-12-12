#include "QmIslandMessage.h"

#include "QmBadgeGeometry.h"
#include "UiTextRenderState.h"
#include "UiTokens.h"

#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/qmclient/streamer_word_filter.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

namespace
{
	using QmIslandMessages::EKind;

	struct SPresentation
	{
		EQmIcon m_Icon = EQmIcon::BOOKMARK;
		const char *m_pFallback = FontIcons::FONT_ICON_BOOKMARK;
		ColorRGBA m_Color = ui_token::finish_summary::NUMBER_ACCENT_DEEP;
		char m_aText[640] = {};
	};

	SPresentation Present(const QmIslandMessages::SMessage &Message)
	{
		SPresentation Result;
		auto &aText = Result.m_aText;
		switch(Message.m_Kind)
		{
		case EKind::SAVED:
			if(Message.m_aDetail[0])
				str_format(aText, sizeof(aText), Localize("Team saved · /load %s"), Message.m_aDetail);
			else
				str_copy(aText, Localize("Team saved"));
			Result.m_Color = ui_token::color::SUCCESS;
			break;
		case EKind::MAP_SAVES:
			str_format(aText, sizeof(aText), Localize("Saves on this map · %d"), Message.m_Number);
			break;
		case EKind::RESTORABLE:
			str_format(aText, sizeof(aText), Localize("Saves on this map · %d · /qm yes to restore"), Message.m_Number);
			break;
		case EKind::RESTORING:
			str_format(aText, sizeof(aText), Localize("Restoring save %d…"), Message.m_Number);
			break;
		case EKind::DISMISSED:
			str_copy(aText, Localize("Save restore dismissed."));
			break;
		case EKind::RESTORED:
			str_copy(aText, Localize("Save loaded"));
			Result.m_Color = ui_token::color::SUCCESS;
			break;
		case EKind::HIGHLIGHT_SAVED:
			str_copy(aText, Localize("Highlight saved"));
			Result.m_Icon = EQmIcon::VIDEO;
			Result.m_pFallback = FontIcons::FONT_ICON_VIDEO;
			Result.m_Color = ui_token::color::SUCCESS;
			break;
		case EKind::SAVE_FAILED:
		case EKind::RESTORE_FAILED:
		case EKind::HIGHLIGHT_FAILED:
			if(Message.m_Kind == EKind::RESTORE_FAILED)
				str_copy(aText, Localize("Save restore not confirmed"));
			else if(Message.m_Kind == EKind::HIGHLIGHT_FAILED)
				str_copy(aText, Localize("Failed to save highlight"));
			else
				str_copy(aText, Localize("Save failed!"));
			Result.m_Icon = EQmIcon::TRIANGLE_EXCLAMATION;
			Result.m_pFallback = FontIcons::FONT_ICON_TRIANGLE_EXCLAMATION;
			Result.m_Color = ui_token::color::DANGER;
			break;
		case EKind::LAST:
		{
			const char *pCustom = g_Config.m_QmNotifyWhenLastText;
			str_copy(aText, pCustom[0] ? pCustom : Localize("You're the last unfrozen player!"));
			Result.m_Icon = EQmIcon::TRIANGLE_EXCLAMATION;
			Result.m_pFallback = FontIcons::FONT_ICON_TRIANGLE_EXCLAMATION;
			Result.m_Color = ui_token::color::WARNING;
			break;
		}
		case EKind::QQ:
			str_copy(aText, Message.m_aDetail[0] ? Message.m_aDetail : Localize("QQ received a new message"));
			Result.m_Icon = EQmIcon::COMMENT;
			Result.m_pFallback = FontIcons::FONT_ICON_COMMENT;
			break;
		case EKind::NONE: break;
		}
		if(Message.m_aDetail[0] || (Message.m_Kind == EKind::LAST && g_Config.m_QmNotifyWhenLastText[0]))
		{
			str_sanitize_cc(aText);
			QmStreamerWordFilter::Filter(aText, g_Config.m_QmStreamerFilterWords != 0);
		}
		return Result;
	}
}

void QmRenderIslandMessage(IGraphics &Graphics, ITextRender &TextRender, CUi &Ui, CUIRect Panel,
	bool Above, const QmIslandMessages::SMessage &Message, const CQmBadgeGeometry &QqIcon)
{
	if(Message.m_Kind == EKind::NONE || Panel.w <= 0.0f || Panel.h <= 0.0f)
		return;

	// 进退场都计入七秒，替换只重置退场时间，不让新消息从全透明重新闪入。
	const int64_t Now = time_get();
	const double Duration = ui_token::motion::TOAST_SLIDE.m_DurationSec;
	const double SinceEntry = (Now - Message.m_VisibleSince) / (double)time_freq();
	const double UntilExit = QmIslandMessages::CSlot::DURATION_SECONDS - (Now - Message.m_Start) / (double)time_freq();
	const float Alpha = g_Config.m_QmUiMotionLevel > 0 ? QmHudMediaIslandLiquidSmoothStep((float)(std::min(SinceEntry, UntilExit) / Duration)) : 1.0f;
	if(Alpha <= 0.0f)
		return;

	const SPresentation View = Present(Message);
	constexpr float FontSize = 5.2f;
	const float IconSize = std::min({6.4f, Panel.w, Panel.h});
	constexpr float Padding = 5.0f;
	constexpr float IconGap = 2.6f;
	const float TextSpace = Panel.w - 2.0f * Padding - IconSize - IconGap;
	const bool ShowText = TextSpace >= FontSize && Panel.h >= FontSize;
	const CUiScopedTextRenderState TextState(TextRender);
	TextRender.SetFontPreset(EFontPreset::DEFAULT_FONT);
	TextRender.SetRenderFlags(Alpha < 1.0f ? TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT : 0);
	if(g_Config.m_QmUiMotionLevel >= 2)
		Panel.y += (Above ? 1.0f : -1.0f) * (1.0f - Alpha) * 3.5f;

	ColorRGBA Background = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmHudIslandBgColor));
	Background.a = g_Config.m_QmHudIslandBgOpacity / 100.0f * Alpha;
	Graphics.DrawRect(Panel.x, Panel.y, Panel.w, Panel.h, Background, IGraphics::CORNER_ALL, std::min(Panel.w, Panel.h) * 0.5f);
	const float TextWidth = ShowText ? std::min(TextSpace, TextRender.TextWidth(FontSize, View.m_aText)) : 0.0f;
	const float Left = Panel.x + (Panel.w - IconSize - (ShowText ? IconGap + TextWidth : 0.0f)) * 0.5f;
	const CUIRect Icon{Left, Panel.y + (Panel.h - IconSize) * 0.5f, IconSize, IconSize};
	if(Message.m_Kind == EKind::QQ && QqIcon.Available())
		QqIcon.Render(&Graphics, Icon, View.m_Color.WithAlpha(Alpha));
	else
		Ui.DrawQmIcon(Icon, View.m_Icon, View.m_pFallback, View.m_Color.WithAlpha(Alpha));
	if(!ShowText)
		return;

	CTextCursor Cursor;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = TextSpace;
	Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
	Cursor.SetPosition(vec2(Left + IconSize + IconGap, Panel.y + (Panel.h - FontSize) * 0.5f));
	TextRender.TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * Alpha);
	TextRender.TextColor(ui_token::color::ADAPTIVE_ON_DARK.WithAlpha(Alpha));
	TextRender.TextEx(&Cursor, View.m_aText);
}
