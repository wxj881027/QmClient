#include "QmToast.h"
#include "UiSurface.h"
#include "UiTheme.h"
#include "UiTokens.h"

#include <base/math.h>
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/qm_icon.h>
#include <game/client/ui.h>

#include <algorithm>

namespace qm_ui
{
	namespace
	{
		constexpr float TOAST_HEIGHT = ui_token::toast::HEIGHT;
		constexpr float TOAST_PADDING_X = ui_token::toast::PADDING_X;
		constexpr float TOAST_GAP = ui_token::toast::GAP;
		constexpr float TOAST_BOTTOM_MARGIN = ui_token::toast::BOTTOM_MARGIN;
		constexpr float TOAST_ACTION_HEIGHT = ui_token::toast::ACTION_HEIGHT;
		constexpr float TOAST_ICON_SIZE = ui_token::toast::ICON_SIZE;
		constexpr float TOAST_ICON_GAP = ui_token::toast::ICON_GAP;

		ColorRGBA ToastAccent(EQmToastKind Kind)
		{
			switch(Kind)
			{
			case EQmToastKind::SUCCESS: return ui_token::color::SUCCESS;
			case EQmToastKind::WARNING: return ui_token::color::WARNING;
			case EQmToastKind::FAILED: return ui_token::color::DANGER;
			case EQmToastKind::INFO:
			default: return ui_token::color::ACCENT_PRIMARY;
			}
		}
	} // namespace

	void RenderToasts(CUi *pUi)
	{
		if(pUi == nullptr)
			return;
		const CUIRect Screen = *pUi->Screen();
		CToastQueue &Queue = Toasts();
		const double NowSec = static_cast<double>(time_get()) / static_cast<double>(time_freq());
		Queue.Expire(NowSec);
		if(Queue.Size() == 0 || Screen.w <= 0.0f)
			return;

		const int MotionLevel = g_Config.m_QmUiMotionLevel;
		// 底边留出安全距离：toast 自下而上堆叠，最新的在最下面。
		float Bottom = Screen.y + Screen.h - TOAST_BOTTOM_MARGIN;
		CUiScopedGaussianBlurSuppression BlurSuppression(pUi);
		ITextRender *pTextRender = pUi->TextRender();

		// 从新到旧绘制：最新一条贴底，较早的向上堆叠。
		for(size_t Index = Queue.Size(); Index-- > 0;)
		{
			CToastQueue::SEntry &Entry = Queue.At(Index);
			const float Alpha = Queue.EntryAlpha(Entry, NowSec, MotionLevel);
			if(Alpha <= 0.01f)
			{
				// 退场结束但还没被清理：跳过绘制，等下一帧 Expire。
				Bottom -= TOAST_HEIGHT + TOAST_GAP;
				continue;
			}

			const float TextWidth = pTextRender->TextWidth(ui_token::font::BODY, Entry.m_Text.c_str(), -1, -1.0f);
			const float ActionWidth = Entry.m_ActionLabel.empty() ? 0.0f : pTextRender->TextWidth(ui_token::font::BODY, Entry.m_ActionLabel.c_str(), -1, -1.0f) + 16.0f;
			const bool ShowIcon = ToastShowsCheck(Entry.m_Kind);
			const float Width = ToastWidth(TextWidth, ActionWidth, ShowIcon, Screen.w);

			CUIRect Rect;
			const float Scale = Queue.EntryScale(Entry, NowSec, MotionLevel);
			Rect.w = Width * Scale;
			Rect.h = TOAST_HEIGHT * Scale;
			Rect.x = Screen.x + (Screen.w - Rect.w) * 0.5f;
			Rect.y = Bottom - (TOAST_HEIGHT + Rect.h) * 0.5f + Queue.EntryOffset(Entry, NowSec, MotionLevel);

			const ColorRGBA Accent = ToastAccent(Entry.m_Kind);
			const ColorRGBA InterfaceSurface = ResolveConfiguredInterfaceSurface(1.0f, ui_token::toast::SURFACE_DARKEN);
			ColorRGBA Surface = ui_token::color::UiColorMix(InterfaceSurface, Accent, ui_token::toast::KIND_TINT);
			Surface.a = ui_token::toast::SURFACE_ALPHA * Alpha;
			ColorRGBA Border = ui_token::color::UiColorMix(Surface, Accent, ui_token::toast::BORDER_TINT);
			Border.a = ui_token::toast::BORDER_ALPHA * Alpha;
			// 胶囊：圆角取短边一半，不再用普通卡片圆角；语义色只做背景轻微偏转，
			// 去掉左侧高亮条后整体仍是一个完整的轻提示。
			DrawRoundedSurface(pUi, Rect, Surface, Border, ui_token::radius::PILL);

			CUIRect Inner = Rect;
			Inner.Margin(TOAST_PADDING_X, &Inner);

			CUIRect Label = Inner;
			if(ShowIcon)
			{
				const CUIRect IconRect{Inner.x, Rect.y + (Rect.h - TOAST_ICON_SIZE) * 0.5f, TOAST_ICON_SIZE, TOAST_ICON_SIZE};
				pUi->DrawQmIcon(IconRect, EQmIcon::CHECK, FontIcons::FONT_ICON_CHECK, Accent.WithAlpha(Alpha));
				Label.x += TOAST_ICON_SIZE + TOAST_ICON_GAP;
				Label.w = std::max(0.0f, Label.w - (TOAST_ICON_SIZE + TOAST_ICON_GAP));
			}
			const float ActionSlotWidth = std::min(ActionWidth, Label.w);
			if(ActionSlotWidth > 0.0f)
			{
				CUIRect ActionRect;
				Label.VSplitRight(ActionSlotWidth, &Label, &ActionRect);
				ActionRect.y = Rect.y + (Rect.h - TOAST_ACTION_HEIGHT) * 0.5f;
				ActionRect.h = TOAST_ACTION_HEIGHT;

				const ColorRGBA PreviousColor = pTextRender->GetTextColor();
				pTextRender->TextColor(Accent.WithAlpha(Alpha));
				SLabelProperties ActionProps;
				ActionProps.m_MaxWidth = ActionRect.w;
				ActionProps.m_EllipsisAtEnd = true;
				pUi->DoLabel(&ActionRect, Entry.m_ActionLabel.c_str(), ui_token::font::BODY, TEXTALIGN_MC, ActionProps);
				pTextRender->TextColor(PreviousColor);
				// 只有动作按钮参与命中测试，toast 本体永不接管输入。
				const bool Clicked = pUi->DoButtonLogic(&Entry.m_ButtonToken, 0, &ActionRect, BUTTONFLAG_LEFT) != 0;
				if(Clicked)
				{
					std::function<void()> Action = Entry.m_Action;
					Queue.Erase(Index);
					if(Action)
						Action();
					return;
				}
			}

			Bottom -= TOAST_HEIGHT + TOAST_GAP;
			if(Label.w <= 0.0f)
				continue;

			SLabelProperties Props;
			Props.m_MaxWidth = Label.w;
			Props.m_EllipsisAtEnd = true;
			const ColorRGBA PreviousColor = pTextRender->GetTextColor();
			pTextRender->TextColor(ui_token::color::TEXT_PRIMARY.WithAlpha(Alpha));
			pUi->DoLabel(&Label, Entry.m_Text.c_str(), ui_token::font::BODY, TEXTALIGN_ML, Props);
			pTextRender->TextColor(PreviousColor);
		}
	}
} // namespace qm_ui
