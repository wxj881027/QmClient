#include "UiTag.h"

#include "QmTextSwap.h"
#include "UiSurface.h"
#include "UiTextRenderState.h"

#include <engine/textrender.h>

#include <game/client/ui.h>

#include <algorithm>
#include <new>
#include <stdexcept>

namespace ui_tag
{
	float MeasureWidth(ITextRender *pTextRender, const char *pText, float UiScale)
	{
		const float Scale = std::max(UiScale, 0.01f);
		if(pTextRender == nullptr || pText == nullptr)
			return 2.0f * PADDING_X * Scale;
		const float TextWidth = pTextRender->TextWidth(FONT_SIZE * Scale, pText, -1, -1.0f);
		return std::max(TextWidth, 0.0f) + 2.0f * PADDING_X * Scale;
	}

	CUIRect FitRect(const CUIRect &Slot, float Width, float UiScale)
	{
		const float Scale = std::max(UiScale, 0.01f);
		CUIRect Rect = Slot;
		Rect.w = std::clamp(Width, 2.0f * PADDING_X * Scale, std::max(Slot.w, 2.0f * PADDING_X * Scale));
		Rect.h = std::min(HEIGHT * Scale, std::max(Slot.h, 0.0f));
		Rect.y += (Slot.h - Rect.h) * 0.5f;
		return Rect;
	}

	void DrawInRect(CUi *pUi, const CUIRect &Rect, const char *pText, EColorMode Mode, const ColorRGBA &Base, const char *pKey, float Alpha, float UiScale)
	{
		if(pUi == nullptr || pText == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const float Scale = std::max(UiScale, 0.01f);
		const SColors Colors = Resolve(Mode, Base, pKey, Alpha);
		// 标签是列表/卡片内的子件：父层显隐（列表入场淡入、弹层淡出）必须同时
		// 作用于胶囊底与文字，否则相邻文字在淡入时标签会满不透明度先跳出来。
		const ColorRGBA Fill = pUi->ScaleControlAlpha(Colors.m_Fill);
		const ColorRGBA TextColor = pUi->ScaleControlAlpha(Colors.m_Text);
		// 只画填充：胶囊没有描边（描边会让它读成一张小卡片，抢列表卡片的层级）。
		DrawRoundedSurface(pUi, Rect, Fill, ColorRGBA(), std::min(RADIUS * Scale, Rect.h * 0.5f));
		SLabelProperties Props;
		Props.m_MaxWidth = (int)std::max(Rect.w - 2.0f * PADDING_X * Scale, 0.0f);
		Props.m_DisallowNewline = true;
		Props.m_EllipsisAtEnd = true;
		try
		{
			ITextRender &TextRender = *pUi->TextRender();
			const CUiScopedTextRenderState TextState(TextRender);
			TextRender.TextColor(TextColor);
			pUi->DoLabel(&Rect, pText, FONT_SIZE * Scale, TEXTALIGN_MC, Props);
		}
		catch(const std::bad_alloc &)
		{
			// 保留已画的标签底，下帧重新绘制文字。
			return;
		}
		catch(const std::length_error &)
		{
			return;
		}
	}

	CUIRect Draw(CUi *pUi, const CUIRect &Slot, const char *pText, EColorMode Mode, const ColorRGBA &Base, const char *pKey, float Alpha, float UiScale)
	{
		const float Width = MeasureWidth(pUi != nullptr ? pUi->TextRender() : nullptr, pText, UiScale);
		const CUIRect Rect = FitRect(Slot, Width, UiScale);
		DrawInRect(pUi, Rect, pText, Mode, Base, pKey, Alpha, UiScale);
		return Rect;
	}

	namespace
	{
		ColorRGBA LerpColor(const ColorRGBA &From, const ColorRGBA &To, float Progress)
		{
			const float T = std::clamp(Progress, 0.0f, 1.0f);
			return ColorRGBA(
				From.r + (To.r - From.r) * T,
				From.g + (To.g - From.g) * T,
				From.b + (To.b - From.b) * T,
				From.a + (To.a - From.a) * T);
		}
	} // namespace

	void DrawSwapInRect(CUi *pUi, const CUIRect &Rect, const qm_text_swap::SBinding &Binding, EColorMode Mode,
		const ColorRGBA &FromBase, const ColorRGBA &ToBase, const char *pKey, float Alpha, float UiScale)
	{
		if(pUi == nullptr || Binding.m_pToText == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		if(!Binding.m_Active || Binding.m_pFromText == nullptr || Binding.m_pFromText[0] == '\0' || Binding.m_Progress >= 0.999f)
		{
			DrawInRect(pUi, Rect, Binding.m_pToText, Mode, ToBase, pKey, Alpha, UiScale);
			return;
		}

		const float Scale = std::max(UiScale, 0.01f);
		const float Progress = std::clamp(Binding.m_Progress, 0.0f, 1.0f);
		const SColors FromColors = Resolve(Mode, FromBase, pKey, Alpha);
		const SColors ToColors = Resolve(Mode, ToBase, pKey, Alpha);
		const float FromWidth = MeasureWidth(pUi->TextRender(), Binding.m_pFromText, UiScale);
		const float ToWidth = MeasureWidth(pUi->TextRender(), Binding.m_pToText, UiScale);
		// 槽位按当前（目标）词宽给出；切词时胶囊右缘对齐槽位右缘，宽度从旧词
		// 平滑长/缩到新词，避免整块胶囊直接跳成另一宽度。
		const float CurrentWidth = std::max(2.0f * PADDING_X * Scale, FromWidth + (ToWidth - FromWidth) * Progress);
		const float CurrentHeight = std::min(HEIGHT * Scale, Rect.h);
		CUIRect CapsuleRect = Rect;
		CapsuleRect.w = CurrentWidth;
		CapsuleRect.x = Rect.x + Rect.w - CapsuleRect.w;
		CapsuleRect.h = CurrentHeight;
		CapsuleRect.y = Rect.y + (Rect.h - CurrentHeight) * 0.5f;

		const ColorRGBA Fill = pUi->ScaleControlAlpha(LerpColor(FromColors.m_Fill, ToColors.m_Fill, Progress));
		DrawRoundedSurface(pUi, CapsuleRect, Fill, ColorRGBA(), std::min(RADIUS * Scale, CapsuleRect.h * 0.5f));

		SLabelProperties Props;
		Props.m_MaxWidth = (int)std::max(CapsuleRect.w - 2.0f * PADDING_X * Scale, 0.0f);
		Props.m_DisallowNewline = true;
		Props.m_EllipsisAtEnd = true;
		const float Slide = CapsuleRect.h;
		CUIRect FromRect = CapsuleRect;
		FromRect.y -= Slide * Progress;
		CUIRect ToRect = CapsuleRect;
		ToRect.y += Slide * (1.0f - Progress);

		pUi->ClipEnable(&CapsuleRect);
		try
		{
			ITextRender &TextRender = *pUi->TextRender();
			const CUiScopedTextRenderState TextState(TextRender);
			TextRender.TextColor(pUi->ScaleControlAlpha(FromColors.m_Text));
			pUi->DoLabel(&FromRect, Binding.m_pFromText, FONT_SIZE * Scale, TEXTALIGN_MC, Props);
			pUi->DoLabel(&ToRect, Binding.m_pToText, FONT_SIZE * Scale, TEXTALIGN_MC, Props);
		}
		catch(const std::bad_alloc &)
		{
			pUi->ClipDisable();
			return;
		}
		catch(const std::length_error &)
		{
			pUi->ClipDisable();
			return;
		}
		pUi->ClipDisable();
	}
} // namespace ui_tag
