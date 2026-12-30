// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_UIFORMS_H
#define GAME_CLIENT_QMUI_UIFORMS_H

#include "QmScroll.h"
#include "UiContext.h"
#include "UiTokens.h"

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/ui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

class CLineInput;
class CLineInputNumber;
class CUIRect;
class IScrollbarScale;

namespace ui_widget
{
	struct SBooleanControlLayout
	{
		CUIRect m_LabelRect;
		CUIRect m_ControlRect;
	};

	// 开关/复选框的横向分配只认一个正文字号：轨道按「行高 × SwitchTrackAspect」
	// 取宽，但不小于 SwitchMinWidth(正文)，窄行里开关仍保持可点尺寸；标签与控件
	// 之间只留 LabelControlGap(正文)。三处都随字号缩放，不再写死 1.65 / 30 / 8。
	inline SBooleanControlLayout ResolveBooleanControlLayout(const CUIRect &Rect, bool HasLabel, float BodySize = ui_token::font::BODY)
	{
		SBooleanControlLayout Layout{};
		const float RowHeight = std::max(0.0f, Rect.h);
		const float TrackWidth = std::max(ui_token::control::SwitchMinWidth(BodySize), RowHeight * ui_token::control::SwitchTrackAspect());
		const float Width = std::min(std::max(0.0f, Rect.w), TrackWidth);
		Layout.m_ControlRect = {HasLabel ? Rect.x + Rect.w - Width : Rect.x + (Rect.w - Width) * 0.5f, Rect.y, Width, RowHeight};
		Layout.m_LabelRect = {Rect.x, Rect.y, HasLabel ? std::max(0.0f, Rect.w - Width - ui_token::control::LabelControlGap(BodySize)) : 0.0f, RowHeight};
		return Layout;
	}

	// 开关行的标签列：行尾说明（约定 B）要贴这一列的右端，才会停在开关左侧；
	// 直接传整行会把提示推到行右缘，正好压在开关上。这里与 ResolveBooleanControlLayout
	// 同源，开关宽度或间距令牌改了，提示位置自动跟着走，不用在调用点猜控件宽度。
	inline CUIRect ResolveSwitchRowLabelColumn(const CUIRect &Rect, float BodySize = ui_token::font::BODY)
	{
		return ResolveBooleanControlLayout(Rect, true, BodySize).m_LabelRect;
	}

	struct SToggleLayout
	{
		CUIRect m_Track;
		CUIRect m_Knob;
		CUIRect m_Halo;
	};

	inline SToggleLayout ResolveToggleLayout(const CUIRect &Rect, float Progress, float Press = 0.0f)
	{
		SToggleLayout Layout{};
		const float Width = std::max(0.0f, Rect.w);
		const float Height = std::min(std::max(0.0f, Rect.h), Width / ui_token::control::SwitchTrackAspect());
		Layout.m_Track = {Rect.x, Rect.y + (Rect.h - Height) * 0.5f, Width, Height};
		const float RestRatio = std::lerp(ui_token::control::SWITCH_KNOB_OFF_RATIO, ui_token::control::SWITCH_KNOB_ON_RATIO, std::clamp(Progress, 0.0f, 1.0f));
		const float KnobSize = Height * std::lerp(RestRatio, ui_token::control::SWITCH_KNOB_PRESS_RATIO, std::clamp(Press, 0.0f, 1.0f));
		const float KnobRadius = KnobSize * 0.5f;
		const float HaloSize = Height * ui_token::control::SWITCH_HALO_RATIO;
		// 滑块绕自身圆心缩放。位移保留小幅过冲，尺寸钳制在轨道内。
		const float CenterX = Rect.x + std::clamp(std::lerp(Height * 0.5f, Width - Height * 0.5f, Progress), KnobRadius, Width - KnobRadius);
		const float CenterY = Layout.m_Track.y + Height * 0.5f;
		Layout.m_Knob = {CenterX - KnobRadius, CenterY - KnobRadius, KnobSize, KnobSize};
		Layout.m_Halo = {CenterX - HaloSize * 0.5f, CenterY - HaloSize * 0.5f, HaloSize, HaloSize};
		return Layout;
	}

	// 指针横向位置换算成滑块进度：两端以滑块圆心的可移动范围为准，和
	// ResolveToggleLayout 的 CenterX 使用同一段行程，拖拽时不会在端点贴边跳变。
	inline float ResolveToggleDragProgress(const CUIRect &Rect, float MouseX)
	{
		const SToggleLayout Layout = ResolveToggleLayout(Rect, 0.0f);
		const float Travel = Layout.m_Track.w - Layout.m_Track.h;
		if(Travel <= 0.0f)
			return 0.0f;
		const float Start = Layout.m_Track.x + Layout.m_Track.h * 0.5f;
		return std::clamp((MouseX - Start) / Travel, 0.0f, 1.0f);
	}

	// 按住滑块才进入拖拽；命中区按轨道高度外扩一档，视觉尺寸不变。
	inline CUIRect ResolveToggleKnobHitRect(const CUIRect &Rect, float Progress)
	{
		const SToggleLayout Layout = ResolveToggleLayout(Rect, Progress);
		CUIRect Hit = Layout.m_Knob;
		Hit.Margin(-ui_token::control::SwitchKnobHitGrow(Layout.m_Track.h), &Hit);
		return Hit;
	}

	struct SCircleCheckLayout
	{
		CUIRect m_Ring;
		CUIRect m_Inner;
	};

	// 圆形多选指示器：方形行内按行高派生直径并垂直居中，选中态在内圈画实心圆。
	inline SCircleCheckLayout ResolveCircleCheckLayout(const CUIRect &Rect)
	{
		SCircleCheckLayout Layout{};
		const float Side = std::min(std::max(0.0f, Rect.h) * ui_token::control::CIRCLE_CHECK_DIAMETER_RATIO, std::max(0.0f, Rect.w));
		Layout.m_Ring = {Rect.x, Rect.y + (Rect.h - Side) * 0.5f, Side, Side};
		const float Inner = Side * ui_token::control::CIRCLE_CHECK_INNER_RATIO;
		Layout.m_Inner = {Layout.m_Ring.x + (Side - Inner) * 0.5f, Layout.m_Ring.y + (Side - Inner) * 0.5f, Inner, Inner};
		return Layout;
	}

	struct SHorizontalSliderLayout
	{
		CUIRect m_Handle;
		CUIRect m_HandleArea;
		CUIRect m_Track;
		CUIRect m_Fill;
	};

	inline SHorizontalSliderLayout ResolveHorizontalSliderLayout(const CUIRect &Rect, float Current)
	{
		SHorizontalSliderLayout Layout{};
		const float Width = std::max(0.0f, Rect.w);
		const float Height = std::max(0.0f, Rect.h);
		const float HandleSize = std::min({Width, Height, std::clamp(Height * 0.75f, 8.0f, 16.0f)});
		const float Progress = std::clamp(Current, 0.0f, 1.0f);
		Layout.m_Handle = {Rect.x + (Width - HandleSize) * Progress, Rect.y + (Height - HandleSize) * 0.5f, HandleSize, HandleSize};
		Layout.m_HandleArea = {Layout.m_Handle.x - 3.0f, Rect.y + Height * 0.05f, HandleSize + 6.0f, Height * 0.9f};
		const float TrackHeight = std::min(Height, std::clamp(Height * 0.12f, 2.0f, 3.0f));
		Layout.m_Track = {Rect.x + HandleSize * 0.5f, Rect.y + (Height - TrackHeight) * 0.5f, Width - HandleSize, TrackHeight};
		Layout.m_Fill = Layout.m_Track;
		Layout.m_Fill.w *= Progress;
		return Layout;
	}

	void DrawToggle(const IUiContext &Ctx, const void *pId, bool Value, const CUIRect &Rect, bool Enabled = true, bool Animate = true, const CUIRect *pHitRect = nullptr);
	// 圆形多选：外圈描边常驻，选中时内圈实心并带弹簧过渡；只负责绘制，输入由调用方决定。
	void DrawCircleCheck(const IUiContext &Ctx, const void *pId, bool Selected, const CUIRect &Rect, bool Enabled = true, bool Animate = true, const CUIRect *pHitRect = nullptr);
	void DrawMarkedControl(const IUiContext &Ctx, const void *pId, const char *pMark, const CUIRect &Rect, const CUIRect *pHitRect = nullptr);

	enum class EDividerShape
	{
		STRAIGHT,
		TAPERED,
	};
	// 面板内分组用的渐隐分隔线，收尖样式还会从中间向两端变细。
	void DrawFadeDivider(CUi *pUi, const CUIRect &Rect, EDividerShape Shape = EDividerShape::STRAIGHT);
	// 单行文本的公共入口：超宽时按省略号收尾，并自动登记完整内容悬浮提示。
	// pId 必须是稳定地址（控件状态、静态 ID），不要传栈上临时对象；传 nullptr 时只省略不提示。
	// 调用方仍可通过 Props 控制颜色、最小字号等排版属性，本入口只补「省略 + 提示」语义。
	CLabelResult TruncatedLabel(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pText, float FontSize, int Align, SLabelProperties Props = {});
	// 多选筛选胶囊：选中态由调用方传入，返回是否被点击。标签按控件宽度省略，不换行。
	// FontSize 缺省取胶囊档，但调用点应传正文档：按钮文字与正文同号才是同一条排版逻辑。
	bool FilterChip(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pLabel, bool Selected, bool Enabled = true, float FontSize = ui_token::server_filter::CHIP_FONT_SIZE);
	// 三态筛选胶囊：左键切换包含/未选，右键切换排除/未选。返回本次点击的键位，由调用点写回状态。
	enum class ETriStateChipAction
	{
		NONE = 0,
		PRIMARY = 1,
		SECONDARY = 2,
	};
	ETriStateChipAction TriStateFilterChip(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, const char *pLabel, bool Included, bool Excluded, bool Enabled = true, float FontSize = ui_token::server_filter::CHIP_FONT_SIZE);
	void DrawScrollbarHandle(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, bool Enabled = true, const ColorRGBA *pColorInner = nullptr, const ColorRGBA *pHandleColorOverride = nullptr);

	// 覆盖式滚动条几何（列表、聊天历史、控制台日志共用同一条算法）：
	// 轨道沿宿主视口铺开并在两端内缩一档，滑块长度按「视口 / 内容」求，夹在最小滑块与轨道之间，
	// 纵向位置由进度决定（0 = 顶部/最旧）。调用点只提供「视口多高、内容多高、滚到哪」。
	struct SOverlayScrollbarFrame
	{
		CUIRect m_Rail{};
		CUIRect m_Thumb{};
		float m_TrackRange = 0.0f;
		bool m_Visible = false;
	};
	inline SOverlayScrollbarFrame ResolveOverlayScrollbarFrame(const CUIRect &Owner, float Top, float Height, float ContentHeight, float Progress,
		bool OnRight, float Width, float Margin, float MinThumb)
	{
		SOverlayScrollbarFrame Result;
		const float ViewHeight = std::max(0.0f, Height);
		const float Content = std::max(0.0f, ContentHeight);
		// 内容装得下就不出现滚动条：与列表一致，不留一根占满轨道却动不了的滑块。
		if(Owner.w <= 0.0f || ViewHeight <= 0.0f || Content <= ViewHeight || Width <= 0.0f)
			return Result;
		SQmScrollContainerStyle Style;
		Style.m_Axis = EQmScrollAxis::VERTICAL;
		Style.m_ScrollbarWidth = Width + Margin * 2.0f;
		Style.m_ScrollbarMargin = Margin;
		Style.m_MinThumbHeight = std::max(0.0f, MinThumb);
		Style.m_ReserveScrollbarSpace = false;

		const CUIRect View{Owner.x, Top, Owner.w, ViewHeight};
		SQmScrollMetrics Metrics;
		Metrics.m_ViewportSize = ViewHeight;
		Metrics.m_ContentSize = Content;
		CQmScrollState ThumbState;
		ThumbState.SetOffset(std::clamp(Progress, 0.0f, 1.0f) * Metrics.MaxOffset(), Metrics);
		const CQmScrollController Controller;
		const SQmScrollContainerFrame Frame = Controller.PreviewFrame(ThumbState, View, Content, Style);
		if(!Frame.m_ScrollbarVisible)
			return Result;
		Result.m_Visible = true;
		Result.m_Rail = Frame.m_ScrollbarTrackRect;
		Result.m_Thumb = Frame.m_ScrollbarThumbRect;
		if(!OnRight)
		{
			// 公共容器只画右侧轨道；靠左时把整条轨道镜像到宿主左缘，内缩量同档。
			Result.m_Rail.x = Owner.x + (Owner.w - (Result.m_Rail.x - Owner.x) - Result.m_Rail.w);
			Result.m_Thumb.x = Result.m_Rail.x;
		}
		Result.m_TrackRange = std::max(0.0f, Result.m_Rail.h - Result.m_Thumb.h);
		return Result;
	}
	void RenderHorizontalSlider(const IUiContext &Ctx, const void *pId, const CUIRect &Rect, float Current, const ColorRGBA *pColorInner = nullptr, bool DrawTrack = true);
	enum class EInputFieldCapability : unsigned
	{
		DOUBLE_CLICK_SELECT_ALL = 1u << 0,
		CLICK_AWAY_COMMIT = 1u << 1,
		CURSOR_INSERTION = 1u << 2,
		MOUSE_DRAG_SELECTION = 1u << 3,
		CLEAR_BUTTON = 1u << 4,
		SEARCH_HOTKEY = 1u << 5,
	};

	constexpr unsigned InputFieldCapabilities()
	{
		return static_cast<unsigned>(EInputFieldCapability::DOUBLE_CLICK_SELECT_ALL) |
		       static_cast<unsigned>(EInputFieldCapability::CLICK_AWAY_COMMIT) |
		       static_cast<unsigned>(EInputFieldCapability::CURSOR_INSERTION) |
		       static_cast<unsigned>(EInputFieldCapability::MOUSE_DRAG_SELECTION);
	}

	constexpr unsigned ClearableInputFieldCapabilities()
	{
		return InputFieldCapabilities() |
		       static_cast<unsigned>(EInputFieldCapability::CLEAR_BUTTON);
	}

	constexpr unsigned SearchFieldCapabilities()
	{
		return ClearableInputFieldCapabilities() |
		       static_cast<unsigned>(EInputFieldCapability::SEARCH_HOTKEY);
	}

	struct SInputFieldResult
	{
		bool m_Changed = false;
		bool m_Committed = false;
		bool m_Submitted = false;
		bool m_Deactivated = false;
		bool m_Cleared = false;
		bool m_TrailingAction = false;
	};

	inline SInputFieldResult BuildInputFieldResult(bool WasActive, bool IsActive, bool Changed, bool SubmitPressed, bool WasEmpty, bool IsEmpty, bool Clearable)
	{
		SInputFieldResult Result;
		Result.m_Changed = Changed;
		Result.m_Deactivated = WasActive && !IsActive;
		Result.m_Committed = Result.m_Deactivated;
		Result.m_Submitted = Result.m_Deactivated && SubmitPressed;
		Result.m_Cleared = Clearable && Changed && !WasEmpty && IsEmpty;
		return Result;
	}

	struct SInputFieldLayout
	{
		CUIRect m_ShellRect;
		// 内容框：外壳按 control::PadX 左右内退后的整块可用区域。多行输入直接用它，
		// 因为多行从顶部起排，再上下退让会让首行错位。
		CUIRect m_ContentRect;
		// 单行正文框：内容框上下各退 control::PadY，剩余高度正好等于正文字号，
		// 即 LineHeight = Body + 2 × PadY。DoEditBox 在矩形内垂直居中，对称退让
		// 不移动文字视觉中心，只是把「可排正文」显式收成正文高度。
		CUIRect m_TextRect;
		CUIRect m_IconRect;
		CUIRect m_ClearRect;
		CUIRect m_TrailingRect;
	};

	// 用实际文本宽度将数值和单位作为一个整体居中；编辑矩形保留最小宽度，
	// 但其右边界仍贴合数值末尾，避免固定单位槽制造视觉空白。
	struct SInlineTrailingTextLayout
	{
		CUIRect m_TextRect;
		CUIRect m_TrailingRect;
		CUIRect m_VisualGroupRect;
	};

	inline SInlineTrailingTextLayout ResolveInlineTrailingTextLayout(const CUIRect &ContentRect, float TextWidth, float TrailingTextWidth, float UiScale = 1.0f)
	{
		SInlineTrailingTextLayout Layout{};
		const float Scale = std::max(UiScale, 0.1f);
		const float AvailableWidth = std::max(0.0f, ContentRect.w);
		const float ResolvedTextWidth = std::min(std::max(0.0f, TextWidth), AvailableWidth);
		const float ResolvedTrailingWidth = std::min(std::max(0.0f, TrailingTextWidth), std::max(0.0f, AvailableWidth - ResolvedTextWidth));
		const float Gap = std::min(3.0f * Scale, std::max(0.0f, AvailableWidth - ResolvedTextWidth - ResolvedTrailingWidth));
		const float GroupWidth = ResolvedTextWidth + Gap + ResolvedTrailingWidth;
		Layout.m_VisualGroupRect = {ContentRect.x + (AvailableWidth - GroupWidth) * 0.5f, ContentRect.y, GroupWidth, ContentRect.h};

		const float TextRight = Layout.m_VisualGroupRect.x + ResolvedTextWidth;
		const float MinimumEditWidth = 52.0f * Scale;
		const float EditWidth = std::min(AvailableWidth, std::max(MinimumEditWidth, ResolvedTextWidth));
		Layout.m_TextRect = {std::max(ContentRect.x, TextRight - EditWidth), ContentRect.y, std::min(EditWidth, TextRight - ContentRect.x), ContentRect.h};
		Layout.m_TrailingRect = {TextRight + Gap, ContentRect.y, ResolvedTrailingWidth, ContentRect.h};
		return Layout;
	}

	// 清除按钮只在有内容时出现；刚清空的那一帧仍保留旧状态，让 × 随内容
	// 淡出，而不是在空态常显成一个“关闭输入框”的按钮。
	inline bool QmInputFieldClearVisible(bool Empty, bool Active, bool WasEmpty)
	{
		return !Empty || (Active && !WasEmpty);
	}

	// 输入框的内边距只有两个来源：外壳左右内退 control::PadX，图标（前导图标、
	// 清除叉、尾部动作）与文字之间留 control::IconTextGap，都按该输入框实际使用的
	// 正文字号计算；调用方没给字号时按 UiScale 走与其他控件同一条夹取。
	inline SInputFieldLayout ResolveInputFieldLayout(const CUIRect &Rect, bool HasIcon, bool Clearable, float UiScale = 1.0f, float TrailingWidth = 0.0f, float BodySize = 0.0f, float MinTextWidth = 0.0f, float ActionSlotHeight = 0.0f)
	{
		SInputFieldLayout Layout{};
		Layout.m_ShellRect = Rect;
		const float Scale = std::max(UiScale, 0.1f);
		const float Body = BodySize > 0.0f ? BodySize : ui_token::control::BodySizeFromScale(Scale);
		const float InsetX = ui_token::control::PadX(Body);
		const float IconGapX = ui_token::control::IconTextGap(Body);
		Layout.m_ContentRect = Rect;
		// 多行输入框的总高度随行数增长，但右侧动作槽必须保持单行高度；
		// 否则每换一行槽位变宽、正文变窄，正在编辑的文字会被重新折行。
		const float SlotSide = ActionSlotHeight > 0.0f ? ActionSlotHeight : Rect.h;
		const float SlotWidth = std::max(SlotSide, 18.0f * Scale);
		Layout.m_ContentRect.x += InsetX;
		Layout.m_ContentRect.w = std::max(0.0f, Layout.m_ContentRect.w - InsetX * 2.0f);
		if(MinTextWidth > 0.0f)
		{
			// 先给正文和尾部动作留位，剩余宽度优先放清空叉，最后放前导图标。
			// 清空叉与尾部动作相接时属于同一条动作带，只计一次正文级 gap；
			// 再按槽位各扣一次会把正文额外推远一格。
			float Available = Layout.m_ContentRect.w - MinTextWidth;
			if(TrailingWidth > 0.0f)
				Available -= TrailingWidth + IconGapX;
			Clearable = Clearable && Available >= SlotWidth + (TrailingWidth > 0.0f ? 0.0f : IconGapX);
			if(Clearable)
				Available -= SlotWidth + (TrailingWidth > 0.0f ? 0.0f : IconGapX);
			HasIcon = HasIcon && Available >= SlotWidth + IconGapX;
		}
		if(HasIcon)
		{
			Layout.m_IconRect = Layout.m_ContentRect;
			Layout.m_IconRect.w = std::min(SlotWidth, Layout.m_ContentRect.w);
			const float Consumed = std::min(Layout.m_ContentRect.w, SlotWidth + IconGapX);
			Layout.m_ContentRect.x += Consumed;
			Layout.m_ContentRect.w = std::max(0.0f, Layout.m_ContentRect.w - Consumed);
		}
		// 尾部动作固定贴外壳右端，清除叉放在它左边：搜索框可以同时显示
		// 「正文 × 搜索」，且两个点击槽都不与正文重叠。没有尾部动作时，
		// 清除叉仍贴右端，保持原有单按钮输入框的外观。
		const float RightEdge = Rect.x + Rect.w;
		if(TrailingWidth > 0.0f)
		{
			Layout.m_TrailingRect = Rect;
			Layout.m_TrailingRect.w = std::min(TrailingWidth, std::max(0.0f, Rect.w));
			Layout.m_TrailingRect.x = std::max(Rect.x, RightEdge - Layout.m_TrailingRect.w);
			Layout.m_TrailingRect.w = std::max(0.0f, RightEdge - Layout.m_TrailingRect.x);
		}
		if(Clearable)
		{
			// 清除叉与尾部动作共存时两个槽位直接相接，合成输入框内部的一条
			// 动作带；不再在它们之间留正文级 gap，否则看起来像两颗独立按钮。
			const float ClearRight = TrailingWidth > 0.0f ? Layout.m_TrailingRect.x : RightEdge;
			Layout.m_ClearRect = Rect;
			Layout.m_ClearRect.w = std::min(SlotWidth, std::max(0.0f, ClearRight - Rect.x));
			Layout.m_ClearRect.x = std::max(Rect.x, ClearRight - Layout.m_ClearRect.w);
		}
		// 正文右边界由整条动作带的左边界决定：正文与动作带之间只留一次
		// IconTextGap。动作带内部槽位直接相接，不再各扣一次 gap；没有动作时
		// 保持外壳左右对称的 PadX 内退。
		float ActionLeft = RightEdge;
		if(TrailingWidth > 0.0f)
			ActionLeft = std::min(ActionLeft, Layout.m_TrailingRect.x);
		if(Clearable)
			ActionLeft = std::min(ActionLeft, Layout.m_ClearRect.x);
		if(ActionLeft < RightEdge)
		{
			const float ContentRight = ActionLeft - IconGapX;
			Layout.m_ContentRect.w = std::max(0.0f,
				std::min(Layout.m_ContentRect.w, ContentRight - Layout.m_ContentRect.x));
		}
		// 正文框沿用内容框的横向范围，只在纵向退让：行高不变 → 文字视觉中心不变。
		Layout.m_TextRect = Layout.m_ContentRect;
		const float PadY = ui_token::control::PadY(Layout.m_TextRect.h, Body);
		Layout.m_TextRect.y += PadY;
		Layout.m_TextRect.h = std::max(0.0f, Layout.m_TextRect.h - PadY * 2.0f);
		return Layout;
	}

	// 单行输入框的外壳圆角：常规行取行高一半并夹在 radius::CARD，避免高表单行拉成体育场；
	// FullPill 为 true 时（悬浮搜索栏等主搜索胶囊）取完整半高，保留饱满全胶囊端头。
	// 只有外壳走这里：内容框不跟着缩，光标/选区仍用原内容框，否则会出现「光标上沿被裁」。
	// 多行编辑器（EInputFieldMode::MULTILINE）不走这一档，保持 radius::BASE 方角。
	inline float ResolveInputCapsuleRadius(const CUIRect &Rect, const bool FullPill = false)
	{
		const float HalfHeight = std::max(0.0f, Rect.h) * 0.5f;
		return FullPill ? HalfHeight : std::min(HalfHeight, ui_token::radius::CARD);
	}

	// 全胶囊输入框右侧内嵌动作按钮（清空叉 / 尾部提交键）的同心正圆矩形：
	// 按短边向内均匀收缩，与外胶囊圆弧同心且不压住外圈聚焦描边；非全胶囊保持原槽位不变。
	inline CUIRect ResolveInputInlineActionRect(const CUIRect &SlotRect, const float UiScale, const bool FullPill)
	{
		if(!FullPill || SlotRect.w <= 0.0f || SlotRect.h <= 0.0f)
			return SlotRect;
		const float ShortSide = std::min(SlotRect.w, SlotRect.h);
		const float Inset = std::min(ui_token::search_bar::INLINE_BUTTON_INSET * std::max(UiScale, 0.1f), ShortSide * ui_token::search_bar::INLINE_BUTTON_MAX_INSET_RATIO);
		const float Side = std::max(0.0f, ShortSide - Inset * 2.0f);
		return {SlotRect.x + (SlotRect.w - Side) * 0.5f, SlotRect.y + (SlotRect.h - Side) * 0.5f, Side, Side};
	}

	// 输入框聚焦光晕的一层：宽度、衰减指数与外壳边缘处的强度。
	struct SInputFocusGlowLayer
	{
		float m_Spread = 0.0f;
		float m_Falloff = 1.0f;
		float m_Alpha = 0.0f;
	};

	// 输入框聚焦光晕的层表（外层在前、内层在后，按这个顺序绘制）。
	// FocusAlpha 是外壳聚焦描边那条淡入轨道的当前进度：光晕不另开动画，
	// 聚焦淡入多少，光晕就亮多少；进度为 0 时返回两层全零，调用点直接跳过绘制。
	// 宽度按外壳高度取比例并夹取，非法矩形（宽或高 <= 0）不产生任何层。
	// 与输入框模式无关：文本、搜索、多行三种模式共用同一份层表，
	// 「哪个框亮」只由焦点决定，不由控件类型决定。
	// Enabled 来自 qm_ui_focus_glow：关掉时返回两层全零，绘制路径与未聚焦完全一致，
	// 不会留下「描边还在、光晕没了」之外的多余分支。
	inline std::array<SInputFocusGlowLayer, 2> ResolveInputFocusGlowLayers(const CUIRect &ShellRect, const float FocusAlpha, const bool Enabled = true)
	{
		std::array<SInputFocusGlowLayer, 2> aLayers{};
		if(!Enabled || ShellRect.w <= 0.0f || ShellRect.h <= 0.0f || FocusAlpha <= 0.001f)
			return aLayers;
		const float Intensity = std::clamp(FocusAlpha, 0.0f, 1.0f);
		const float Spread = ui_token::glow::InputFocusSpread(ShellRect.h);
		aLayers[0] = {Spread, ui_token::glow::INPUT_FOCUS_OUTER_FALLOFF, Intensity * ui_token::glow::INPUT_FOCUS_OUTER_ALPHA};
		aLayers[1] = {Spread * ui_token::glow::INPUT_FOCUS_INNER_RATIO, ui_token::glow::INPUT_FOCUS_INNER_FALLOFF, Intensity * ui_token::glow::INPUT_FOCUS_INNER_ALPHA};
		return aLayers;
	}

	struct STextFieldOptions
	{
		const char *m_pPlaceholder = nullptr;
		float m_FontSize = ui_token::font::BODY;
		float m_LineSpacing = 1.0f;
		int m_Corners = IGraphics::CORNER_ALL;
		float m_CornerRadius = ui_token::radius::BASE;
		int m_TextAlign = TEXTALIGN_ML;
	};

	enum class EInputFieldMode
	{
		TEXT,
		SEARCH,
		MULTILINE,
	};

	enum class EInputTextStyle
	{
		SMALL,
		BODY,
	};

	struct SInputFieldOptions
	{
		const char *m_pPlaceholder = nullptr;
		const char *m_pLeadingIcon = nullptr;
		// -1 时按 SEARCH 模式取放大镜；>= 0 时用指定的图集图标（例如排除框用 BAN）。
		int m_LeadingQmIcon = -1;
		const char *m_pTrailingText = nullptr;
		const void *m_pTrailingActionId = nullptr;
		const char *m_pTrailingActionIcon = nullptr;
		// -1 使用字体字形回退；Qm 图集图标使用统一的方形视图框。
		int m_TrailingActionQmIcon = -1;
		// 尾部动作按钮常态底色；未指定时默认透明（仅悬停/按下显现反馈）。
		std::optional<ColorRGBA> m_TrailingActionFill;
		// 尾部动作作为开关时，启用态使用公共按钮的选中底色和描边。
		bool m_TrailingActionSelected = false;
		float m_TrailingWidth = 0.0f;
		EInputFieldMode m_Mode = EInputFieldMode::TEXT;
		EInputTextStyle m_TextStyle = EInputTextStyle::BODY;
		// 清空叉按需开启：只有搜索、名称、地址等明确需要「一键清空」的输入框
		// 由调用点显式打开。取色通道这类短输入框不显示，避免挤掉正文。
		bool m_Clearable = false;
		// 清空叉与尾部动作共存需要显式开启：开启后尾部动作占最右端，
		// 清除叉在它左侧，两者都保留独立点击槽。
		bool m_AllowClearWithTrailingAction = false;
		bool m_SearchHotkeyEnabled = false;
		bool m_InlineTrailingText = false;
		// 单行主搜索胶囊：取完整半高圆角并将右端动作槽收为同心内嵌正圆。
		bool m_FullPill = false;
		// 聚焦光晕开关：大号搜索胶囊不叠加外发光，避免与背景模糊糊成一片。
		bool m_FocusGlow = true;
		// 回车默认释放输入焦点；嵌入弹层搜索框时由调用方保留焦点，
		// 让外层继续处理候选提交或空结果提示。
		bool m_ReleaseFocusOnEnter = true;
		// 复合控件拖拽期间可保留外层的鼠标捕获，同时显示输入框。
		bool m_ProcessInput = true;
		int m_Corners = IGraphics::CORNER_ALL;
		int m_TextAlign = -1;
		float m_FontSize = ui_token::font::BODY;
		float m_LineSpacing = 1.0f;
		float m_MinTextWidth = 0.0f;
		// 右侧动作槽高度；多行输入框传入单行行高，避免槽宽随总高度变化而挤压正文。
		float m_ActionSlotHeight = 0.0f;
		// 文本切换过渡：只作用于输入文字与光标；外壳、图标和动作按钮保持原样。
		float m_TextAlpha = 1.0f;
		float m_TextOffsetY = 0.0f;
		// 默认在空/非空切换（占位符 ↔ 输入文本）时淡入淡出；调用方自行管理换字过渡时关闭。
		bool m_DefaultTextTransition = true;
		// 非空文本的显示变体：内容不变而显示形态切换（如密码显隐）时改该值，
		// 复用 qm_text_swap 让旧形态退场、新形态入场；0 表示默认非空状态。
		uint64_t m_TextSwapVariant = 0;
		// <0 保持单行输入框的默认胶囊半径；大号搜索条可显式传 PILL。
		float m_ShellRadius = -1.0f;
	};

	inline int ResolveInputFieldTextAlign(const SInputFieldOptions &Options)
	{
		if(Options.m_TextAlign >= 0)
			return Options.m_TextAlign;
		return Options.m_Mode == EInputFieldMode::MULTILINE ? TEXTALIGN_TL : TEXTALIGN_ML;
	}

	SInputFieldResult InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const SInputFieldOptions &Options, SInputFieldLayout *pLayout = nullptr);
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder, float FontSize);
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, float FontSize, bool SearchHotkeyEnabled);
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder, float FontSize, const char *pIcon, bool Clearable);
	bool InputField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const STextFieldOptions &Options);
	// 只读输入框（不接收输入，仅渲染文本）。
	void ReadOnlyTextField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, const char *pPlaceholder = nullptr, float FontSize = ui_token::font::BODY);

	// 密码输入框：统一封装「内容隐藏 + 尾部眼睛按钮 + 显隐状态」。
	// 所有密码类输入框都走这里，显隐图标外观与显隐时的正文换字过渡只在 UiForms 一处定义。
	struct SPasswordFieldOptions
	{
		const char *m_pPlaceholder = nullptr;
		float m_FontSize = ui_token::font::BODY;
		int m_Corners = IGraphics::CORNER_ALL;
		// 尾部按钮的方形槽位宽度；<= 0 时按输入框高度取。
		float m_TrailingWidth = 0.0f;
		bool m_Clearable = false;
	};

	// 调用点持有：显隐状态与尾部按钮 id 必须跨帧稳定。
	struct SPasswordFieldState
	{
		CButtonContainer m_Toggle;
		bool m_Visible = false;
	};

	SInputFieldResult PasswordField(const IUiContext &Ctx, CLineInput *pInput, const CUIRect &Rect, SPasswordFieldState *pState, const SPasswordFieldOptions &Options = {});

	// 整数输入框，自动与外部 int 同步。
	SInputFieldResult IntegerField(const IUiContext &Ctx, CLineInputNumber *pInput, int *pValue, int Min, int Max, const CUIRect &Rect, const STextFieldOptions &Options);

	inline int SliderInputStoredMinimum(int DisplayMin, int ValueMultiplier) { return DisplayMin / std::max(1, ValueMultiplier); }
	inline int SliderInputStoredMaximum(int DisplayMax, int ValueMultiplier) { return DisplayMax / std::max(1, ValueMultiplier); }
	inline int SliderInputDisplayValue(int StoredValue, int ValueMultiplier) { return StoredValue * std::max(1, ValueMultiplier); }
	inline int SliderInputStoredValue(int DisplayValue, int ValueMultiplier)
	{
		// 保留 int 上界的精度，避免转换回 int 前被舍入到范围外。
		return static_cast<int>(std::round(static_cast<double>(DisplayValue) / std::max(1, ValueMultiplier)));
	}
	inline int QuantizeNumericFieldStoredValue(int Value, int Minimum, int Maximum, int Step)
	{
		const int ClampedValue = std::clamp(Value, Minimum, Maximum);
		const int ValueStep = std::max(1, Step);
		return std::clamp(Minimum + (int)std::round((ClampedValue - Minimum) / (float)ValueStep) * ValueStep, Minimum, Maximum);
	}
	// 文本输入可拥有与滑条不同的上限；无限值始终使用 0 这个存储哨兵。
	inline int NumericFieldTextInputStoredValue(int DisplayValue, int ValueMultiplier, int InputMin, int SliderMax, int InputMax, bool ParsedInfinite)
	{
		if(ParsedInfinite)
			return 0;
		const int TextInputMax = InputMax >= 0 ? std::max(InputMin, InputMax) : SliderMax;
		return std::clamp(SliderInputStoredValue(DisplayValue, ValueMultiplier), InputMin, TextInputMax);
	}
	inline bool SliderInputIsInfiniteValue(int StoredValue, bool Infinite) { return Infinite && StoredValue == 0; }
	// 将无限值留出稳定的拖拽区域，避免它与有限最大值挤在不足一个像素的末端。
	inline float NumericFieldInfiniteEndpointStart(float SliderWidth, float UiScale)
	{
		const float EndpointWidth = std::clamp(12.0f * std::max(UiScale, 0.1f) / std::max(SliderWidth, 1.0f), 0.04f, 0.20f);
		return 1.0f - EndpointWidth;
	}
	inline int SliderInputWheelStoredValue(int StoredValue, int SliderMin, int SliderMax, bool Infinite, int Increment)
	{
		const int SliderValue = SliderInputIsInfiniteValue(StoredValue, Infinite) ? SliderMax : std::clamp(StoredValue, SliderMin, SliderMax);
		const int NewSliderValue = std::clamp(SliderValue + Increment, SliderMin, SliderMax);
		return Infinite && NewSliderValue == SliderMax ? 0 : NewSliderValue;
	}
	CUIRect SliderInputFieldLabelRect(const CUIRect &Rect, bool HasLabel, unsigned Flags = 0u);

	enum class EInputCommitPolicy
	{
		LIVE,
		ON_RELEASE_OR_SUBMIT,
	};

	struct SNumericFieldCommitState
	{
		int m_PendingStoredValue = 0;
		bool m_HasPendingValue = false;
		bool m_SliderWasActive = false;
	};

	struct SNumericFieldState : public SNumericFieldCommitState
	{
		CLineInputNumber m_Input;
		int m_LastSyncedStoredValue = 0;
		bool m_HasSyncedValue = false;
	};

	// 横向滚动条 + 输入框 + 单位组合。支持整数/浮点、线性/对数刻度、
	// ♾️ 无限符号和最大值文本。
	struct SNumericFieldOptions
	{
		const char *m_pLabel = nullptr;
		const char *m_pSuffix = nullptr;
		const IScrollbarScale *m_pScale = nullptr; // nullptr = 线性
		unsigned m_Flags = 0; // CUi::SCROLLBAR_OPTION_* 标志
		const char *m_pMaxText = nullptr; // 当值为 Max 且非 Infinite 时显示
		float m_FontSize = ui_token::font::BODY;
		float m_LineSpacing = 1.0f;
		int m_LabelAlign = TEXTALIGN_ML;
		int m_ValueMultiplier = 1; // 滑动条以 Min/Multiplier..Max/Multiplier 为单位，显示/编辑真实值
		int m_ValueStep = 1; // 滑动条、滚轮和提交值按该 stored-value 步进量化
		int m_InputMin = -1; // -1 沿用滑动条下限；其他值为文本输入的 stored-value 下限
		int m_InputMax = -1; // -1 沿用滑动条上限；其他值为文本输入的 stored-value 上限
		EInputCommitPolicy m_CommitPolicy = EInputCommitPolicy::LIVE;
		CUIElement *m_pLabelElement = nullptr;
	};
	bool NumericField(const IUiContext &Ctx, SNumericFieldState *pState, const void *pId, int *pValue, int Min, int Max, const CUIRect &Rect, const SNumericFieldOptions &Options);

	// Boolean switch input shared by full-row settings switches and standalone
	// controls. Dragging starts only from the knob; the click rect can be larger
	// than the track. Returns whether the visible binary value changed.
	struct SToggleInputResult
	{
		bool m_Changed = false;
		bool m_Dragging = false;
		float m_DragProgress = 0.0f;
	};
	SToggleInputResult ToggleInput(const IUiContext &Ctx, const void *pId, bool *pValue, const CUIRect &Rect, const CUIRect &HitRect, bool ProcessInput = true);

	// Boolean switch. Slider position animates with a spring driver between left
	// (off) 与右侧 (on) 之间；按住滑块拖动时直接跟手，松开后越过中点才提交。
	// 调用者拥有更大的点击区域时可关闭内部输入；预布局时可同时关闭动画。
	// 点击或拖拽改变值后返回 true。
	bool Toggle(const IUiContext &Ctx, const void *pId, bool *pValue, const CUIRect &Rect, bool ProcessInput = true, bool Animate = true);

	// Horizontal slider with a numeric label on the right. Wraps DoScrollbarH.
	// Returns true when the value changed this frame.
	bool Slider(const IUiContext &Ctx, const void *pId, float *pValue, float Min, float Max, const CUIRect &Rect, const char *pSuffix = "");

} // namespace ui_widget

#endif
