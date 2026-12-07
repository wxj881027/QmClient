#include "UiInlineEdit.h"

#include "UiSurface.h"

#include <engine/textrender.h>

#include <game/client/ui.h>

#include <algorithm>

namespace ui_widget
{
	void BeginInlineEdit(SInlineEditState *pState, const char *pText)
	{
		if(pState == nullptr)
			return;
		pState->m_Input.Set(pText != nullptr ? pText : "");
		pState->m_Editing = true;
		pState->m_JustEntered = true;
		pState->m_OpeningPress = false;
		str_copy(pState->m_aOriginal, pText != nullptr ? pText : "");
	}

	EInlineEditResult InlineEditableLabel(const IUiContext &Ctx, SInlineEditState *pState, const char *pText, const CUIRect &Row, const SInlineEditOptions &Options)
	{
		if(Ctx.m_pUi == nullptr || pState == nullptr || pText == nullptr)
			return EInlineEditResult::NONE;
		CUi *pUi = Ctx.m_pUi;
		const bool RenderOnly = pUi->RenderOnly();

		if(!pState->m_Editing)
		{
			// 空闲态：就是一串文字。没有外框、没有常驻宽度。
			// 命中区默认只包住文字本身 —— 只有这样「双击名字」才和 VSCode 一致，
			// 而不是双击整条空白都能改名。
			const float TextWidth = pUi->TextRender()->TextWidth(Options.m_FontSize, pText);
			CUIRect Hit = Row;
			if(Options.m_HitOnlyText)
			{
				Hit.w = std::min(Row.w, TextWidth + Options.m_Padding * 2.0f);
				Hit.h = std::min(Row.h, Options.m_FontSize * 1.9f);
				Hit.y = Row.y + (Row.h - Hit.h) * 0.5f;
			}
			const bool Hovered = pUi->MouseInside(&Hit);
			if(Hovered && !RenderOnly)
				DrawRoundedSurface(pUi, Hit, ui_token::color::SURFACE_HIGHLIGHT.WithMultipliedAlpha(0.5f), ColorRGBA(), ui_token::radius::TIGHT);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, Hit.w - Options.m_Padding);
			Props.m_EllipsisAtEnd = true;
			CUIRect Label = Hit;
			Label.x += Options.m_Padding * 0.5f;
			Label.w = std::max(1.0f, Label.w - Options.m_Padding);
			pUi->DoLabel(&Label, pText, Options.m_FontSize, TEXTALIGN_ML, Props);

			if(!RenderOnly && Hovered && pUi->MouseButtonClicked(0) && pUi->DoDoubleClickLogic(&pState->m_Input))
			{
				BeginInlineEdit(pState, pText);
				pUi->SetActiveItem(&pState->m_Input);
				return EInlineEditResult::NONE;
			}
			return EInlineEditResult::NONE;
		}

		// 编辑态：输入框宽度跟着文字走（有最小值、有上限），不铺满整行。
		// 外壳矩形含左右内边距，另用一个内退过的矩形交给 DoEditBox：
		// DoEditBox 自身只做纵向留白，不再缩一次，否则第一个字符会贴在
		// 胶囊边框上（实机反馈「输入框左侧边距呢」）。
		const float TextWidth = pUi->TextRender()->TextWidth(Options.m_FontSize, pState->m_Input.GetString());
		const float MaxWidth = std::max(Options.m_MinWidth, Row.w * Options.m_MaxWidthRatio);
		float Width = std::clamp(TextWidth + Options.m_Padding * 2.0f, Options.m_MinWidth, MaxWidth);
		Width = std::min(Width, Row.w);
		const float FieldHeight = std::min(Row.h, Options.m_FontSize * 2.0f);
		const CUIRect Field{Row.x, Row.y + (Row.h - FieldHeight) * 0.5f, Width, FieldHeight};
		const float TextPadX = std::min(Options.m_Padding, std::max(0.0f, Field.w * 0.35f));
		CUIRect TextRect = Field;
		TextRect.VMargin(TextPadX, &TextRect);

		CUi::SEditBoxRenderOptions RenderOptions;
		RenderOptions.m_DrawBackground = false;
		RenderOptions.m_ProcessInput = !RenderOnly;
		// 回车由组件自己判定：DoEditBox 直接吃掉回车会让「提交」和「失焦」走两条
		// 不同路径，取消（Esc）就再也对不上了。
		RenderOptions.m_ReleaseFocusOnEnter = false;
		RenderOptions.m_pHitRect = &Field;
		const ColorRGBA Ring = Ctx.m_pTheme != nullptr ? Ctx.m_pTheme->m_FocusRing : ui_token::color::ACCENT_PRIMARY;
		const float RingWidth = Ctx.m_pTheme != nullptr ? Ctx.m_pTheme->m_FocusRingWidth : 1.0f;
		const bool HoveredField = pUi->MouseInside(&Field);
		// 编辑态常驻外壳：上一版只在悬停时画，编辑中反而是「裸文本框」。
		if(!RenderOnly)
			DrawRoundedSurface(pUi, Field, ResolveConfiguredInputSurface(), Ring, Field.h * 0.5f, RingWidth);
		const bool Entering = pState->m_JustEntered && !RenderOnly;
		if(!RenderOnly)
		{
			const bool PointerPressed = pUi->MouseButton(0) || pUi->MouseButtonClicked(0);
			pState->m_OpeningPress = (Entering || pState->m_OpeningPress) && PointerPressed;
			if(Entering)
			{
				pState->m_JustEntered = false;
				pUi->SetActiveItem(&pState->m_Input);
				pState->m_Input.SelectAll();
			}
		}
		{
			const CUiScopedPointerInputSuppression SuppressOpeningClick(pUi, pState->m_OpeningPress);
			pUi->DoEditBox(&pState->m_Input, &TextRect, Options.m_FontSize, IGraphics::CORNER_ALL, {}, TEXTALIGN_ML, RenderOptions);
		}

		if(RenderOnly || Entering)
			return EInlineEditResult::NONE;

		const bool EnterPressed = pUi->HotkeyPressed(CUi::HOTKEY_ENTER);
		const bool EscapePressed = pUi->HotkeyPressed(CUi::HOTKEY_ESCAPE);
		const bool ClickedOutside = !pState->m_OpeningPress && (pUi->MouseButtonClicked(0) || pUi->MouseButtonClicked(1)) && !HoveredField;
		const bool StillActive = pUi->IsActiveItem(&pState->m_Input) || pState->m_Input.IsActive();

		if(EscapePressed)
		{
			pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
			pState->m_Input.Set(pState->m_aOriginal);
			pState->m_Editing = false;
			pUi->ReleaseActiveTextInput(&pState->m_Input);
			return EInlineEditResult::CANCELED;
		}
		if(EnterPressed || ClickedOutside || !StillActive)
		{
			if(EnterPressed)
				pUi->ConsumeHotkey(CUi::HOTKEY_ENTER);
			pState->m_Editing = false;
			pUi->ReleaseActiveTextInput(&pState->m_Input);
			return str_comp(pState->m_Input.GetString(), pState->m_aOriginal) != 0 ? EInlineEditResult::COMMITTED : EInlineEditResult::CANCELED;
		}
		return EInlineEditResult::NONE;
	}
} // namespace ui_widget
