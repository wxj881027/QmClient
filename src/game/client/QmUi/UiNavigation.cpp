// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "UiNavigation.h"

#include "QmAnimResolve.h"
#include "UiMotion.h"
#include "UiSurface.h"
#include "UiTokens.h"

#include <engine/graphics.h>

#include <game/client/components/menus.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

namespace
{
	// 每组胶囊只保留最近一次滑块几何，容量上限防止调用点用了不稳定 GroupId 时无限增长。
	constexpr size_t MAX_CAPSULE_TAB_INDICATOR_GROUPS = 64;

	std::vector<ui_widget::SCapsuleTabBarIndicator> &CapsuleTabBarIndicatorStore()
	{
		static std::vector<ui_widget::SCapsuleTabBarIndicator> s_Store;
		return s_Store;
	}

	void StoreCapsuleTabBarIndicator(const uint64_t GroupId, const CUIRect *pRect, const float Alpha)
	{
		ui_widget::SCapsuleTabBarIndicator Entry;
		Entry.m_GroupId = GroupId;
		if(pRect != nullptr && pRect->w > 0.0f && pRect->h > 0.0f && Alpha > 0.004f)
		{
			Entry.m_Rect = *pRect;
			Entry.m_Alpha = std::clamp(Alpha, 0.0f, 1.0f);
			Entry.m_Valid = true;
		}
		auto &Store = CapsuleTabBarIndicatorStore();
		Store.erase(std::remove_if(Store.begin(), Store.end(), [GroupId](const auto &Existing) { return Existing.m_GroupId == GroupId; }), Store.end());
		if(Store.size() >= MAX_CAPSULE_TAB_INDICATOR_GROUPS)
			Store.erase(Store.begin());
		Store.push_back(Entry);
	}
}

namespace ui_widget
{

	SCapsuleTabBarIndicator CapsuleTabBarLastIndicator()
	{
		const auto &Store = CapsuleTabBarIndicatorStore();
		return Store.empty() ? SCapsuleTabBarIndicator() : Store.back();
	}

	SCapsuleTabBarIndicator CapsuleTabBarIndicatorFor(const uint64_t GroupId)
	{
		const auto &Store = CapsuleTabBarIndicatorStore();
		const auto It = std::find_if(Store.rbegin(), Store.rend(), [GroupId](const auto &Entry) { return Entry.m_GroupId == GroupId; });
		return It != Store.rend() ? *It : SCapsuleTabBarIndicator();
	}

	ColorRGBA CapsuleTabBarLabelColor(const IUiContext &Ctx, const SCapsuleTabBarIndicator &Indicator, const void *pLabelId, const CUIRect &SlotRect, const bool Selected, const ColorRGBA &ActiveColor, const ColorRGBA &InactiveColor, const float IndicatorInset)
	{
		// 拿不到滑块几何时回退到选中态；正常路径只看滑块实际接触权重。
		float Mix = Indicator.m_Valid ? CapsuleTabBarLabelCoverage(Indicator, SlotRect, IndicatorInset) : (Selected ? 1.0f : 0.0f);
		if(Ctx.m_pAnim != nullptr && pLabelId != nullptr && Indicator.m_GroupId != 0 && !(Ctx.m_pUi != nullptr && (Ctx.m_pUi->AnimationsBlocked() || Ctx.m_pUi->MeasurementOnly())))
		{
			const uint64_t NodeKey = BuildUiAnimNodeKey(Indicator.m_GroupId, reinterpret_cast<uint64_t>(pLabelId));
			if(Ctx.m_pUi != nullptr && Ctx.m_pUi->RenderOnly())
				Mix = Ctx.m_pAnim->GetValue(NodeKey, EUiAnimProperty::COLOR_MIX, Mix);
			else
				Mix = ResolveUiAnimValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::COLOR_MIX, Mix, ui_token::motion::HOVER_FADE.m_DurationSec, ui_token::motion::HOVER_FADE.m_Easing);
		}
		return ResolveUiAnimInterpolatedColor(InactiveColor, ActiveColor, std::clamp(Mix, 0.0f, 1.0f));
	}

	ColorRGBA CapsuleTabBarLabelColor(const IUiContext &Ctx, const uint64_t GroupId, const void *pLabelId, const CUIRect &SlotRect, const bool Selected, const ColorRGBA &ActiveColor, const ColorRGBA &InactiveColor, const float IndicatorInset)
	{
		return CapsuleTabBarLabelColor(Ctx, CapsuleTabBarIndicatorFor(GroupId), pLabelId, SlotRect, Selected, ActiveColor, InactiveColor, IndicatorInset);
	}

	ColorRGBA CapsuleTabBarLabelColor(const IUiContext &Ctx, const void *pLabelId, const CUIRect &SlotRect, const bool Selected, const ColorRGBA &ActiveColor, const ColorRGBA &InactiveColor, const float IndicatorInset)
	{
		return CapsuleTabBarLabelColor(Ctx, CapsuleTabBarLastIndicator(), pLabelId, SlotRect, Selected, ActiveColor, InactiveColor, IndicatorInset);
	}

	int CapsuleTabBarPressedIndex(const IUiContext &Ctx, const CUIRect *pSlots, int Count, float HitSlop)
	{
		if(Ctx.m_pUi == nullptr || pSlots == nullptr || Count <= 0)
			return -1;
		if(Ctx.m_pUi->IsPopupOpen() || !Ctx.m_pUi->MouseButtonClicked(0))
			return -1;

		// 先确认整排（含容差）真的可见可点：RenderOnly 帧、被裁剪、被阻断弹窗压住时整排都不响应。
		const float Slop = std::max(0.0f, HitSlop);
		CUIRect Row = CapsuleTabBarRowRect(pSlots, Count);
		Row.y -= Slop;
		Row.h += Slop * 2.0f;
		if(!Ctx.m_pUi->MouseHovered(&Row))
			return -1;
		return CapsuleTabBarSlotAtPoint(pSlots, Count, Ctx.m_pUi->MouseX(), Ctx.m_pUi->MouseY(), Slop);
	}

	int CapsuleTabBar(const IUiContext &Ctx, const uint64_t GroupId, const CUIRect *pSlots, const int Count, int ActiveIndex, const SCapsuleTabBarStyle &Style, const ColorRGBA *pSlotTints)
	{
		const int Pressed = CapsuleTabBarPressedIndex(Ctx, pSlots, Count);
		if(Pressed >= 0)
			ActiveIndex = Pressed;
		CapsuleTabBarChrome(Ctx, GroupId, pSlots, Count, ActiveIndex, Style, pSlotTints);
		return ActiveIndex;
	}

	void CapsuleTabBarChrome(const IUiContext &Ctx, const uint64_t GroupId, const CUIRect &RowRect, const CUIRect *pActiveSlot, const SCapsuleTabBarStyle &Style, const SCapsuleTabBarTints &Tints)
	{
		if(Ctx.m_pUi == nullptr)
			return;
		if(RowRect.w <= 0.0f || RowRect.h <= 0.0f)
		{
			StoreCapsuleTabBarIndicator(GroupId, nullptr, 0.0f);
			return;
		}
		// 预热 / 文字计划收集帧只跑逻辑不落绘制，也不推进滑块弹簧，否则预热帧会把滑块
		// 直接推到目标位置，下一帧切换就看不到滑动。
		if(Ctx.m_pUi->MeasurementOnly())
			return;

		CUIRect Capsule;
		RowRect.Margin(-Style.m_CapsulePadding, &Capsule);
		// 圆角表面直绘不自动模糊；只给容器补背景，避免滑块与槽位底色重复覆盖。
		if(Style.m_CapsuleColor.a > 0.0f && Style.m_CapsuleColor.a < 1.0f && Ctx.m_pUi->GaussianBlurScopeActive())
		{
			const float BlurAlpha = Ctx.m_pUi->GaussianBlurScopeAlpha() * Ctx.m_pUi->ControlAlphaScale();
			if(BlurAlpha > 0.004f)
				Ctx.m_pUi->RenderGaussianBlur(Capsule, BlurAlpha, IGraphics::CORNER_ALL, ui_token::radius::PILL);
		}
		// 胶囊底色与滑块同样属于控件外观：父层（从属行/页面）淡入淡出时必须一起变透明，
		// 否则外层在播显隐动画时，这块表面会提前以满不透明度出现，看起来像「没动画」。
		DrawRoundedSurface(Ctx, Capsule, Ctx.m_pUi->ScaleControlAlpha(Style.m_CapsuleColor), ColorRGBA(), ui_token::radius::PILL);

		// 单槽位自定义底色：压在容器上、藏在滑块下，几何与滑块一致（同内缩的胶囊形），
		// alpha 为 0 视为该槽位无底色。
		for(int i = 0; i < Tints.m_Count; ++i)
		{
			if(Tints.m_pColors[i].a <= 0.0f || Tints.m_pSlots[i].w <= 0.0f || Tints.m_pSlots[i].h <= 0.0f)
				continue;
			CUIRect TintRect;
			Tints.m_pSlots[i].Margin(Style.m_IndicatorInset, &TintRect);
			if(TintRect.w <= 0.0f || TintRect.h <= 0.0f)
				continue;
			DrawRoundedSurface(Ctx, TintRect, Ctx.m_pUi->ScaleControlAlpha(Tints.m_pColors[i]), ColorRGBA(), ui_token::radius::PILL);
		}

		// 选中块从无到有、从有到无都走淡入淡出：没有选中槽位时按上一次记录的
		// 位置与尺寸停在原地淡出，重新选中时再淡回来，滑块不再瞬间闪现。
		const bool Animating = Ctx.m_pAnim != nullptr && !Ctx.m_pUi->AnimationsBlocked() && g_Config.m_QmUiMotionLevel != 0;
		const uint64_t NodeKey = BuildUiAnimNodeKey(GroupId, 0);
		const uint64_t FadeKey = BuildUiAnimNodeKey(GroupId, 2);
		CUIRect Indicator = {0.0f, 0.0f, 0.0f, 0.0f};
		bool HasIndicator = false;
		if(pActiveSlot != nullptr)
		{
			CUIRect Target;
			pActiveSlot->Margin(Style.m_IndicatorInset, &Target);
			if(Target.w > 0.0f && Target.h > 0.0f)
			{
				Indicator = Target;
				HasIndicator = true;
				if(Animating)
				{
					// 胶囊与嵌套分段共用导航弹簧，切换时保留当前速度；选中块固定在同一条竖向轨道。
					Indicator.x = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::POS_X, Target.x, ui_token::motion::NAVIGATION_SPRING, 2);
					Indicator.w = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::WIDTH, Target.w, ui_token::motion::NAVIGATION_SPRING, 2);
					// 竖向位置与高度不参与弹簧，但要记到节点上，淡出时才能停在原地。
					Ctx.m_pAnim->SetValue(NodeKey, EUiAnimProperty::POS_Y, Target.y);
					Ctx.m_pAnim->SetValue(NodeKey, EUiAnimProperty::HEIGHT, Target.h);
				}
			}
		}

		const float TargetAlpha = HasIndicator ? 1.0f : 0.0f;
		float Alpha = TargetAlpha;
		// 出现时从略小一号长到目标尺寸，消失时缩回去 —— 单靠透明度在整页切换那一帧
		// 几乎看不出变化，配上缩放才读得出「长出来」。
		float AppearScale = 1.0f;
		if(Animating)
		{
			const float Stored = Ctx.m_pAnim->GetValue(FadeKey, EUiAnimProperty::ALPHA, std::numeric_limits<float>::quiet_NaN());
			if(std::isnan(Stored))
			{
				// 首次出现直接就位：页面刚打开时不该补一段入场。
				Ctx.m_pAnim->SetValue(FadeKey, EUiAnimProperty::ALPHA, TargetAlpha);
				Ctx.m_pAnim->SetValue(FadeKey, EUiAnimProperty::SCALE, 1.0f);
			}
			else if(std::abs(Stored - TargetAlpha) > 1e-4f || Ctx.m_pAnim->HasActiveAnimation(FadeKey, EUiAnimProperty::ALPHA))
			{
				// 只有状态真的翻转才起过渡轨道，静止时不留动画轨道。
				const SUiAnimTransition &Appear = ui_token::motion::NAVIGATION_APPEAR;
				Alpha = std::clamp(ResolveUiAnimValue(*Ctx.m_pAnim, FadeKey, EUiAnimProperty::ALPHA, TargetAlpha, Appear.m_DurationSec, Appear.m_Easing), 0.0f, 1.0f);
				const float Scale = ResolveUiAnimValue(*Ctx.m_pAnim, FadeKey, EUiAnimProperty::SCALE, TargetAlpha, Appear.m_DurationSec, Appear.m_Easing);
				AppearScale = 1.0f - (1.0f - std::clamp(Scale, 0.0f, 1.0f)) * 0.18f;
			}
		}
		if(!HasIndicator)
		{
			if(Alpha <= 0.004f || !Animating)
			{
				StoreCapsuleTabBarIndicator(GroupId, nullptr, 0.0f);
				return;
			}
			// 淡出阶段沿用最后一次记录的几何继续画。
			const float X = Ctx.m_pAnim->GetValue(NodeKey, EUiAnimProperty::POS_X, std::numeric_limits<float>::quiet_NaN());
			const float Y = Ctx.m_pAnim->GetValue(NodeKey, EUiAnimProperty::POS_Y, std::numeric_limits<float>::quiet_NaN());
			const float W = Ctx.m_pAnim->GetValue(NodeKey, EUiAnimProperty::WIDTH, std::numeric_limits<float>::quiet_NaN());
			const float H = Ctx.m_pAnim->GetValue(NodeKey, EUiAnimProperty::HEIGHT, std::numeric_limits<float>::quiet_NaN());
			if(std::isnan(X) || std::isnan(Y) || std::isnan(W) || std::isnan(H) || W <= 0.0f || H <= 0.0f)
			{
				StoreCapsuleTabBarIndicator(GroupId, nullptr, 0.0f);
				return;
			}
			Indicator = {X, Y, W, H};
		}

		// 缩放围绕滑块中心，避免出现／消失时向一侧偏移。
		if(std::abs(AppearScale - 1.0f) > 1e-4f)
		{
			const float CenterX = Indicator.x + Indicator.w * 0.5f;
			const float CenterY = Indicator.y + Indicator.h * 0.5f;
			Indicator.w *= AppearScale;
			Indicator.h *= AppearScale;
			Indicator.x = CenterX - Indicator.w * 0.5f;
			Indicator.y = CenterY - Indicator.h * 0.5f;
		}

		// 文字着色以滑块真实绘制几何为准，必须在当前帧画完滑块后立刻更新。
		StoreCapsuleTabBarIndicator(GroupId, &Indicator, Alpha);

		ColorRGBA IndicatorColor = Style.m_IndicatorColor;
		IndicatorColor.a *= Alpha;
		DrawRoundedSurface(Ctx, Indicator, Ctx.m_pUi->ScaleControlAlpha(IndicatorColor), ColorRGBA(), ui_token::radius::PILL);
	}

	void NestedSegmentChrome(const IUiContext &Ctx, const uint64_t GroupId, const CUIRect &ContainerRect, const CUIRect *pMainSlot, const CUIRect *pSubSlot, const SNestedSegmentStyle &Style)
	{
		if(Ctx.m_pUi == nullptr || ContainerRect.w <= 0.0f || ContainerRect.h <= 0.0f)
			return;
		// 预热 / 文字计划收集帧只跑逻辑不落绘制，也不推进滑块弹簧，否则预热帧会把滑块
		// 直接推到目标位置，下一帧切换就看不到滑动。
		if(Ctx.m_pUi->MeasurementOnly())
			return;

		DrawRoundedSurface(Ctx, ContainerRect, Ctx.m_pUi->ScaleControlAlpha(Style.m_ContainerColor), ColorRGBA(), ui_token::radius::PILL);

		// 主滑块与次级滑块各占一条弹簧轨道（节点索引 0 / 1），互不干扰。
		const auto DrawIndicator = [&](const CUIRect *pSlot, const float Inset, const ColorRGBA &Fill, const ColorRGBA &Border, const int TrackIndex) {
			if(pSlot == nullptr)
				return;
			CUIRect Target;
			pSlot->Margin(Inset, &Target);
			if(Target.w <= 0.0f || Target.h <= 0.0f)
				return;

			CUIRect Indicator = Target;
			if(Ctx.m_pAnim != nullptr && !Ctx.m_pUi->AnimationsBlocked())
			{
				// 主级与次级导航沿用同一节奏，各自保留当前速度。
				const uint64_t NodeKey = BuildUiAnimNodeKey(GroupId, TrackIndex);
				Indicator.x = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::POS_X, Target.x, ui_token::motion::NAVIGATION_SPRING, 2);
				Indicator.y = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::POS_Y, Target.y, ui_token::motion::NAVIGATION_SPRING, 2);
				Indicator.w = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::WIDTH, Target.w, ui_token::motion::NAVIGATION_SPRING, 2);
				Indicator.h = ResolveUiAnimSpringValue(*Ctx.m_pAnim, NodeKey, EUiAnimProperty::HEIGHT, Target.h, ui_token::motion::NAVIGATION_SPRING, 2);
			}
			const bool HasBorder = Border.a > 0.0f;
			DrawRoundedSurface(Ctx, Indicator, Ctx.m_pUi->ScaleControlAlpha(Fill), Ctx.m_pUi->ScaleControlAlpha(Border), ui_token::radius::PILL, HasBorder ? Ctx.m_pUi->PixelSize() : 0.0f);
		};
		DrawIndicator(pMainSlot, Style.m_IndicatorInset, Style.m_MainIndicatorColor, ColorRGBA(), 0);
		DrawIndicator(pSubSlot, Style.m_SubIndicatorInset, Style.m_SubIndicatorColor, Style.m_SubIndicatorBorderColor, 1);
	}

	bool ListItem(const IUiContext &Ctx, const void *pId, const char *pText, const CUIRect &Rect, const SListItemProps &Props)
	{
		if(Ctx.m_pUi == nullptr)
			return false;
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ctx.m_pUi);
		const bool RenderOnly = Ctx.m_pUi->RenderOnly();

		// Background: selected first, then hover blend on top.
		if(Props.m_Selected && !Ctx.m_pUi->MeasurementOnly())
			Rect.Draw(Ctx.m_pTheme != nullptr ? Ctx.m_pTheme->m_Selected : ui_token::color::ACCENT_PRIMARY_DIM, IGraphics::CORNER_ALL, ui_token::radius::TIGHT);

		if(Ctx.m_pAnim != nullptr && !Props.m_Disabled && !RenderOnly)
		{
			const bool HoverPrev = Ctx.m_pUi->HotItem() == pId;
			const float TargetAlpha = HoverPrev ? 1.0f : 0.0f;
			const float Alpha = AnimateStateValue(Ctx, pId, EUiAnimProperty::ALPHA, TargetAlpha, ui_token::motion::HOVER_FADE);
			if(Alpha > 0.01f)
			{
				ColorRGBA HoverBg = ui_token::color::SURFACE_HIGHLIGHT;
				HoverBg.a *= Alpha;
				Rect.Draw(HoverBg, IGraphics::CORNER_ALL, ui_token::radius::TIGHT);
			}
		}

		const int Result = Props.m_Disabled || RenderOnly ? 0 : Ctx.m_pUi->DoButtonLogic(pId, 0, &Rect, BUTTONFLAG_LEFT);

		// Content layout
		// 上下内退必须小于字号的余量：只用 VMargin(spacing::SM) 时，26 高的行会被
		// 压成 10 高的内容框，而正文是 12 号，文字和图标都会溢出自己的框，
		// 于是图标与文字看起来「各对一处、彼此不对齐」。这里横向给一档内边距、
		// 纵向只退 XS，内容框始终高过字号。
		CUIRect Content;
		Rect.Margin(vec2(ui_token::spacing::SM, ui_token::spacing::XS), &Content);
		// 树形层级：每层缩进半行高，超过可用宽度时收到 0，避免窄栏把文字挤没。
		if(Props.m_Depth > 0)
		{
			const float Indent = std::min(Rect.h * 0.5f * static_cast<float>(Props.m_Depth), std::max(0.0f, Content.w * 0.4f));
			Content.VSplitLeft(Indent, nullptr, &Content);
		}

		if(Props.m_pLeadingIcon != nullptr)
		{
			// 图标格宽取内容框高度而不是整行高度：行高包含外退的留白，
			// 按整行高取宽会让图标比文字高出一截、把文件名挤到右边。
			CUIRect Icon;
			Content.VSplitLeft(Content.h, &Icon, &Content);
			Ctx.m_pUi->DoLabel(&Icon, Props.m_pLeadingIcon, ui_token::font::BODY, TEXTALIGN_MC);
			Content.VSplitLeft(ui_token::spacing::XS, nullptr, &Content);
		}

		if(Props.m_pTrailingText != nullptr)
		{
			// 尾列按实测文字宽 + 一档内边距收，而不是写死 64：
			// 写死值在窄栏里会吃掉半个文件名的宽度。
			CUIRect Trailing;
			const float TrailingWidth = std::min(Content.w * 0.5f, Ctx.m_pUi->TextRender()->TextWidth(ui_token::font::CAPTION, Props.m_pTrailingText) + ui_token::spacing::SM);
			Content.VSplitRight(std::max(0.0f, TrailingWidth), &Content, &Trailing);
			CUIRect TrailingLabel = Trailing;
			TrailingLabel.VMargin(0.0f, &TrailingLabel);
			SLabelProperties TrailingProps;
			TrailingProps.m_MaxWidth = std::max(1.0f, TrailingLabel.w);
			TrailingProps.m_EllipsisAtEnd = true;
			Ctx.m_pUi->DoLabel(&TrailingLabel, Props.m_pTrailingText, ui_token::font::CAPTION, TEXTALIGN_MR, TrailingProps);
		}

		// 列表行必须自己收省略号：调用方给的是「相对路径/文件名」，窄栏里
		// 溢出到相邻栏会让两段文字叠在一起（右侧 exec 栏曾经就是这样）。
		// 对齐取 ML 而不是 TL：图标用 MC 居中，两者只有在同一套垂直基准上
		// 才会落在一条线上；内容框已经比字号高，居中不会裁到字形。
		SLabelProperties TextProps;
		TextProps.m_MaxWidth = std::max(0.0f, Content.w - 2.0f);
		TextProps.m_EllipsisAtEnd = true;
		Ctx.m_pUi->DoLabel(&Content, pText, ui_token::font::BODY, TEXTALIGN_ML, TextProps);

		return Result != 0;
	}

} // namespace ui_widget
