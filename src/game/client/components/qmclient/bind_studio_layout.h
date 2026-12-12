#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

namespace qm_bind_studio
{
	enum class ECanvasMode
	{
		KEYBOARD_2D,
		KEYBOARD_3D,
		CFG_EDITOR,
		NUM_MODES,
	};

	inline ECanvasMode KeyboardMode(bool Use3D)
	{
		return Use3D ? ECanvasMode::KEYBOARD_3D : ECanvasMode::KEYBOARD_2D;
	}

	struct SChromeState
	{
		bool m_TopPinned = false;
		bool m_BottomPinned = false;
		bool m_DrawerPinned = false;
		bool m_DrawerHeldByKeyClick = false;
		bool m_TopHoverLatched = false;
		bool m_BottomHoverLatched = false;
		float m_TopEnterDwell = 0.0f;
		float m_TopLeaveGrace = 0.0f;
		float m_BottomEnterDwell = 0.0f;
		float m_BottomLeaveGrace = 0.0f;
	};

	struct SLayoutTargets
	{
		bool m_TopExpanded = false;
		bool m_BottomExpanded = false;
		bool m_DrawerVisible = false;
	};

	struct SLayoutRects
	{
		CUIRect m_TopLeftSubIsland{};
		CUIRect m_TopIsland{};
		CUIRect m_TopSubIsland{};
		CUIRect m_BottomIsland{};
		CUIRect m_RightCollapsedTab{};
		CUIRect m_RightDrawer{};
		float m_SubIslandAlpha = 0.0f;
		float m_DrawerAlpha = 0.0f;
		float m_CollapsedTabAlpha = 1.0f;
		bool m_PointerOccludes3D = false;
	};

	inline bool PointInRect(const CUIRect &Rect, float X, float Y)
	{
		return Rect.w > 0.0f && Rect.h > 0.0f &&
		       X >= Rect.x && X <= Rect.x + Rect.w &&
		       Y >= Rect.y && Y <= Rect.y + Rect.h;
	}

	inline CUIRect PadRect(const CUIRect &Rect, float PadX, float PadY)
	{
		if(Rect.w <= 0.0f || Rect.h <= 0.0f)
			return Rect;
		return {Rect.x - PadX, Rect.y - PadY, Rect.w + 2.0f * PadX, Rect.h + 2.0f * PadY};
	}

	inline float LerpFloat(float A, float B, float T)
	{
		return A + (B - A) * std::clamp(T, 0.0f, 1.0f);
	}

	inline float ResolveBindStudioScale(float ScreenW)
	{
		// 虚拟屏高本身已按 qm_ui_scale 缩放，仅在超窄视口（例如 4:3 小窗口）时温和收敛宽度系数。
		if(!std::isfinite(ScreenW) || ScreenW <= 0.0f)
			return 1.0f;
		return std::clamp(ScreenW / 960.0f, 0.78f, 1.0f);
	}

	inline SSettingsContentMetrics ResolveBindStudioMetrics(float ScreenW, ECanvasMode Mode = ECanvasMode::KEYBOARD_3D)
	{
		const float Scale = ResolveBindStudioScale(ScreenW) * (Mode == ECanvasMode::KEYBOARD_2D ? ui_token::bind_studio::CONTROL_SCALE_2D : 1.0f);
		SSettingsContentMetrics Metrics;
		Metrics.m_UiScale = Scale;
		Metrics.m_BodySize = ui_token::bind_studio::FONT_BODY * Scale;
		Metrics.m_SmallSize = ui_token::bind_studio::FONT_SMALL * Scale;
		Metrics.m_HeadlineSize = ui_token::bind_studio::FONT_TITLE * Scale;
		Metrics.m_LineHeight = ui_token::bind_studio::ROW_HEIGHT * Scale;
		Metrics.m_LineSpacing = ui_token::bind_studio::ROW_GAP * Scale;
		Metrics.m_RowStep = Metrics.m_LineHeight + Metrics.m_LineSpacing;
		Metrics.m_InputHeight = ui_token::bind_studio::ROW_HEIGHT * Scale;
		Metrics.m_ButtonHeight = ui_token::bind_studio::BUTTON_HEIGHT * Scale;
		Metrics.m_SectionGap = 2.0f * Metrics.m_LineSpacing;
		Metrics.m_BadgeHeight = ui_token::bind_studio::BADGE_HEIGHT * Scale;
		Metrics.m_ListRowHeight = ui_token::bind_studio::ROW_HEIGHT * Scale;
		Metrics.m_LabelWidth = 84.0f * Scale;
		Metrics.m_CardGap = ui_token::bind_studio::ISLAND_GAP * Scale;
		return Metrics;
	}

	inline SLayoutRects ComputeBindStudioLayout(
		const CUIRect &Screen,
		float Scale,
		float TopProgress,
		float BottomProgress,
		float DrawerProgress,
		float MouseX,
		float MouseY,
		float SubIslandProgress = 0.0f)
	{
		SLayoutRects Out;
		if(Screen.w <= 1.0f || Screen.h <= 1.0f)
			return Out;

		const float ClampedScale = std::clamp(Scale, 0.5f, 2.0f);
		const float TopT = std::clamp(TopProgress, 0.0f, 1.0f);
		const float BottomT = std::clamp(BottomProgress, 0.0f, 1.0f);
		const float DrawerT = std::clamp(DrawerProgress, 0.0f, 1.0f);
		const float SubT = std::clamp(SubIslandProgress, 0.0f, 1.0f);

		const float Margin = std::min(ui_token::bind_studio::EDGE_MARGIN * ClampedScale, std::min(Screen.w, Screen.h) * 0.08f);
		const float Gap = ui_token::bind_studio::ISLAND_GAP * ClampedScale;

		// 右侧抽屉：从画布右缘滑出，始终夹紧在安全区内。
		const float MaxDrawerW = std::max(140.0f, Screen.w - 2.0f * Margin);
		const float TargetDrawerW = std::min(MaxDrawerW, std::clamp(Screen.w * ui_token::bind_studio::DRAWER_WIDTH_RATIO, ui_token::bind_studio::DRAWER_WIDTH * ClampedScale, ui_token::bind_studio::DRAWER_MAX_WIDTH * ClampedScale));
		const float DrawerH = std::max(80.0f, Screen.h - 2.0f * Margin);
		const float ClosedDrawerX = Screen.x + Screen.w + Margin;
		const float OpenDrawerX = Screen.x + Screen.w - Margin - TargetDrawerW;
		Out.m_RightDrawer = {
			LerpFloat(ClosedDrawerX, OpenDrawerX, DrawerT),
			Screen.y + Margin,
			TargetDrawerW,
			DrawerH,
		};
		Out.m_DrawerAlpha = DrawerT;

		// 折叠态右缘胶囊页签：仅占用屏幕最右侧一条窄边，键盘独占整个画布 C 位。
		const float TabW = std::min(ui_token::bind_studio::DRAWER_COLLAPSED_TAB_WIDTH * ClampedScale, Screen.w * 0.1f);
		const float TabH = std::min(ui_token::bind_studio::DRAWER_COLLAPSED_TAB_HEIGHT * ClampedScale, std::max(40.0f, Screen.h - 2.0f * Margin));
		Out.m_RightCollapsedTab = {
			Screen.x + Screen.w - Margin - TabW,
			Screen.y + (Screen.h - TabH) * 0.5f,
			TabW,
			TabH,
		};
		Out.m_CollapsedTabAlpha = 1.0f - std::clamp(DrawerT * 1.4f, 0.0f, 1.0f);

		// 顶部与底部灵动岛：优先屏幕水平正中；仅当抽屉展开并与窄屏冲突时向左平稳避让，绝不重叠越界。
		const float LeftBound = Screen.x + Margin;
		const float DrawerBarrierX = DrawerT > 0.02f ? Out.m_RightDrawer.x : Out.m_RightCollapsedTab.x;
		const float RightBound = std::clamp(DrawerBarrierX - Gap, LeftBound + 80.0f, Screen.x + Screen.w - Margin);
		const float AvailHorizontalW = std::max(80.0f, RightBound - LeftBound);

		const float TopH = std::min(std::max(18.0f, Screen.h * 0.25f), LerpFloat(ui_token::bind_studio::ISLAND_HEIGHT_COMPACT * ClampedScale, ui_token::bind_studio::TOP_ISLAND_HEIGHT_EXPANDED * ClampedScale, TopT));
		const float LeftSubGap = 5.0f * ClampedScale;
		const float LeftSubW = TopH;
		const float SubGap = SubT > 0.01f ? (5.0f * ClampedScale) : 0.0f;
		const float SubW = SubT > 0.01f ? (TopH * SubT) : 0.0f;
		const float SideTotalW = LeftSubW + LeftSubGap + (SubW > 0.0f ? (SubW + SubGap) : 0.0f);
		const float TopAvailW = std::max(60.0f, AvailHorizontalW - SideTotalW);
		const float TopCompactW = ui_token::bind_studio::TOP_ISLAND_WIDTH_COMPACT * ClampedScale;
		const float TopExpandedW = ui_token::bind_studio::TOP_ISLAND_WIDTH_EXPANDED * ClampedScale;
		const float TopW = std::min(TopAvailW, LerpFloat(TopCompactW, TopExpandedW, TopT));
		const float MinTopX = LeftBound + LeftSubW + LeftSubGap;
		const float MaxTopX = std::max(MinTopX, RightBound - TopW - (SubW > 0.5f ? (SubW + SubGap) : 0.0f));
		const float TopX = std::clamp(Screen.x + (Screen.w - TopW) * 0.5f, MinTopX, MaxTopX);
		Out.m_TopLeftSubIsland = {TopX - LeftSubGap - LeftSubW, Screen.y + Margin, LeftSubW, TopH};
		if(SubW > 0.5f)
			Out.m_TopSubIsland = {TopX + TopW + SubGap, Screen.y + Margin, SubW, TopH};
		Out.m_SubIslandAlpha = SubT;
		Out.m_TopIsland = {TopX, Screen.y + Margin, TopW, TopH};

		const float BotCompactW = ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_COMPACT * ClampedScale;
		const float BotExpandedW = ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_EXPANDED * ClampedScale;
		const float BotW = std::min(AvailHorizontalW, LerpFloat(BotCompactW, BotExpandedW, BottomT));
		const float MaxBotH = std::max(20.0f, Screen.h - 2.0f * Margin - TopH - Gap);
		const float BotH = std::min(MaxBotH, LerpFloat(ui_token::bind_studio::ISLAND_HEIGHT_COMPACT * ClampedScale, ui_token::bind_studio::BOTTOM_ISLAND_HEIGHT_EXPANDED * ClampedScale, BottomT));
		const float BotX = std::clamp(Screen.x + (Screen.w - BotW) * 0.5f, LeftBound, std::max(LeftBound, RightBound - BotW));
		const float BotY = std::max(Out.m_TopIsland.y + Out.m_TopIsland.h + Gap, Screen.y + Screen.h - Margin - BotH);
		Out.m_BottomIsland = {BotX, BotY, BotW, BotH};

		const bool OverLeftSub = PointInRect(Out.m_TopLeftSubIsland, MouseX, MouseY);
		const bool OverTop = PointInRect(Out.m_TopIsland, MouseX, MouseY);
		const bool OverSub = Out.m_SubIslandAlpha > 0.05f && PointInRect(Out.m_TopSubIsland, MouseX, MouseY);
		const bool OverBottom = PointInRect(Out.m_BottomIsland, MouseX, MouseY);
		const bool OverTab = Out.m_CollapsedTabAlpha > 0.05f && PointInRect(Out.m_RightCollapsedTab, MouseX, MouseY);
		const bool OverDrawer = DrawerT > 0.05f && PointInRect(Out.m_RightDrawer, MouseX, MouseY);
		Out.m_PointerOccludes3D = OverLeftSub || OverTop || OverSub || OverBottom || OverTab || OverDrawer;
		return Out;
	}

	// 折叠时也能直接切换画布。悬停在这段按钮上不展开顶栏，避免按下和抬起时按钮移位。
	inline CUIRect CompactCanvasSelector(CUIRect Top, float Scale)
	{
		const float Pad = ui_token::bind_studio::ISLAND_PADDING * Scale;
		if(Top.w <= 2.0f * Pad || Top.h <= 2.0f * Pad)
			return {};
		const float Width = std::min(108.0f * Scale, (Top.w - 2.0f * Pad) * 0.45f);
		return {Top.x + Top.w - Pad - Width, Top.y + Pad, Width, Top.h - 2.0f * Pad};
	}

	struct SWorkspaceLayout2D
	{
		CUIRect m_Back{};
		CUIRect m_Models{};
		CUIRect m_Modes{};
		CUIRect m_Canvas{};
		CUIRect m_Inspector{};
	};

	// 2D 的可用画布只由窗口和缩放决定，悬停、切换页签和编辑都不会移动键位。
	inline SWorkspaceLayout2D LayoutWorkspace2D(const CUIRect &Screen, float Scale)
	{
		using namespace ui_token::bind_studio;
		const float Margin = MARGIN_2D * Scale;
		const float Header = HEADER_HEIGHT_2D * Scale;
		const float Body = Screen.h - Header - 3.0f * Margin;
		const float Width = Screen.w - 3.0f * Margin;
		if(Scale <= 0.0f || Width <= 3.0f * Header || Body <= 0.0f)
			return {};

		const float Left = Screen.x + Margin;
		const float Top = Screen.y + Margin;
		const float Inspector = std::min(INSPECTOR_WIDTH_2D * Scale, Width * 0.39f);
		const float Canvas = Width - Inspector;
		const float Right = Left + Canvas + Margin;
		const float Models = std::min(MODEL_WIDTH_2D * Scale, Canvas - Header - Margin);
		const float ModelsX = Left + std::max(Header + Margin, (Canvas - Models) * 0.5f);
		return {
			{Left, Top, Header, Header},
			{ModelsX, Top, Models, Header},
			{Right, Top, Inspector, Header},
			{Left, Top + Header + Margin, Canvas, Body},
			{Right, Top + Header + Margin, Inspector, Body},
		};
	}

	struct SKeyboardLayout2D
	{
		CUIRect m_Board{};
		CUIRect m_Mouse{};
		float m_Pitch = 0.0f;

		CUIRect KeyRect(float X, float Y, float Width, float Height) const
		{
			const float Gap = m_Pitch * 0.14f;
			return {m_Board.x + X * m_Pitch + Gap * 0.5f, m_Board.y + Y * m_Pitch + Gap * 0.5f,
				Width * m_Pitch - Gap, Height * m_Pitch - Gap};
		}

		CUIRect MouseRect(int Index) const
		{
			return {m_Mouse.x + Index * m_Pitch * 1.25f, m_Mouse.y, m_Mouse.h, m_Mouse.h};
		}
	};

	// 鼠标单独居中，即使切到窄数字区也不挤压两侧的鼠标键。
	inline SKeyboardLayout2D LayoutKeyboard2D(const CUIRect &Canvas, vec2 GridSize, int MouseCount)
	{
		if(Canvas.w <= 0.0f || Canvas.h <= 0.0f || GridSize.x <= 0.0f || GridSize.y <= 0.0f || MouseCount <= 0)
			return {};
		const float MouseWidth = 1.0f + (MouseCount - 1) * 1.25f;
		const float UnitsX = std::max(GridSize.x, MouseWidth);
		const float UnitsY = GridSize.y + 2.1f;
		const float Pitch = std::min(Canvas.w / (UnitsX + 1.15f), Canvas.h / (UnitsY + 1.15f));
		const vec2 Center = Canvas.Center();
		const vec2 Origin = Center - vec2(GridSize.x, UnitsY) * (Pitch * 0.5f);
		return {
			{Origin.x, Origin.y, GridSize.x * Pitch, GridSize.y * Pitch},
			{Center.x - MouseWidth * Pitch * 0.5f, Origin.y + (UnitsY - 1.0f) * Pitch, MouseWidth * Pitch, Pitch},
			Pitch,
		};
	}

	inline SLayoutTargets EvaluateBindStudioTargets(
		const CUIRect &Screen,
		float Scale,
		const SChromeState &State,
		const SLayoutRects &PrevLayout,
		float MouseX,
		float MouseY,
		bool TextInputActive,
		bool KeyBinderActive,
		bool PopupOpen,
		float FrameDt = 0.25f,
		SChromeState *pMutableState = nullptr)
	{
		SLayoutTargets Targets;
		if(Screen.w <= 1.0f || Screen.h <= 1.0f)
			return Targets;

		const float ClampedScale = std::clamp(Scale, 0.5f, 2.0f);
		const float Margin = std::min(ui_token::bind_studio::EDGE_MARGIN * ClampedScale, std::min(Screen.w, Screen.h) * 0.08f);
		const float Dt = std::clamp(FrameDt, 0.0f, 0.25f);
		const float EnterPad = 4.0f * ClampedScale;
		const float LeavePad = 7.0f * ClampedScale;
		constexpr float ENTER_DWELL_SECONDS = 0.11f;
		constexpr float LEAVE_GRACE_SECONDS = 0.24f;

		// 顶部灵动岛触发区：
		// - 未展开态仅响应紧凑主岛自身（加 4px 缓冲 + 悬停防抖），不抢左/右副岛也不被空白顶部误触；
		// - 已展开态扩大为覆盖「左副岛 <-> 主岛 <-> 右副岛」的连续桥接集群，并保留离开缓冲，
		//   确保指针在主岛与副岛之间滑动时不会突然回缩移位。
		const bool OverSelector = PointInRect(CompactCanvasSelector(PrevLayout.m_TopIsland, ClampedScale), MouseX, MouseY);
		const bool InTopMain = !OverSelector && PointInRect(PadRect(PrevLayout.m_TopIsland, EnterPad, EnterPad), MouseX, MouseY);
		CUIRect TopClusterRect = PadRect(PrevLayout.m_TopIsland, LeavePad, LeavePad);
		if(PrevLayout.m_TopLeftSubIsland.w > 0.0f)
		{
			const float NewX0 = std::min(TopClusterRect.x, PrevLayout.m_TopLeftSubIsland.x - LeavePad);
			const float NewX1 = std::max(TopClusterRect.x + TopClusterRect.w, PrevLayout.m_TopLeftSubIsland.x + PrevLayout.m_TopLeftSubIsland.w + LeavePad);
			TopClusterRect.x = NewX0;
			TopClusterRect.w = NewX1 - NewX0;
		}
		if(PrevLayout.m_SubIslandAlpha > 0.02f && PrevLayout.m_TopSubIsland.w > 0.0f)
		{
			const float NewX0 = std::min(TopClusterRect.x, PrevLayout.m_TopSubIsland.x - LeavePad);
			const float NewX1 = std::max(TopClusterRect.x + TopClusterRect.w, PrevLayout.m_TopSubIsland.x + PrevLayout.m_TopSubIsland.w + LeavePad);
			TopClusterRect.x = NewX0;
			TopClusterRect.w = NewX1 - NewX0;
		}
		const bool InTopCluster = PointInRect(TopClusterRect, MouseX, MouseY);

		if(pMutableState != nullptr)
		{
			if(pMutableState->m_TopPinned)
			{
				pMutableState->m_TopHoverLatched = true;
				pMutableState->m_TopEnterDwell = ENTER_DWELL_SECONDS;
				pMutableState->m_TopLeaveGrace = LEAVE_GRACE_SECONDS;
			}
			else if(!pMutableState->m_TopHoverLatched)
			{
				pMutableState->m_TopEnterDwell = InTopMain ? (pMutableState->m_TopEnterDwell + Dt) : 0.0f;
				if(pMutableState->m_TopEnterDwell >= ENTER_DWELL_SECONDS)
				{
					pMutableState->m_TopHoverLatched = true;
					pMutableState->m_TopLeaveGrace = LEAVE_GRACE_SECONDS;
				}
			}
			else
			{
				if(InTopCluster)
					pMutableState->m_TopLeaveGrace = LEAVE_GRACE_SECONDS;
				else
					pMutableState->m_TopLeaveGrace = std::max(0.0f, pMutableState->m_TopLeaveGrace - Dt);
				if(pMutableState->m_TopLeaveGrace <= 0.0f)
				{
					pMutableState->m_TopHoverLatched = false;
					pMutableState->m_TopEnterDwell = 0.0f;
				}
			}
			Targets.m_TopExpanded = pMutableState->m_TopPinned || pMutableState->m_TopHoverLatched;
		}
		else
		{
			Targets.m_TopExpanded = State.m_TopPinned || (State.m_TopHoverLatched ? InTopCluster : InTopMain);
		}

		// 底部灵动岛：同样仅在紧凑主岛边缘悬停防抖后展开，展开后保留离开宽限。
		const bool InBotEnter = PointInRect(PadRect(PrevLayout.m_BottomIsland, EnterPad, EnterPad), MouseX, MouseY);
		const bool InBotLeave = PointInRect(PadRect(PrevLayout.m_BottomIsland, LeavePad, LeavePad), MouseX, MouseY);
		if(pMutableState != nullptr)
		{
			if(pMutableState->m_BottomPinned)
			{
				pMutableState->m_BottomHoverLatched = true;
				pMutableState->m_BottomEnterDwell = ENTER_DWELL_SECONDS;
				pMutableState->m_BottomLeaveGrace = LEAVE_GRACE_SECONDS;
			}
			else if(!pMutableState->m_BottomHoverLatched)
			{
				pMutableState->m_BottomEnterDwell = InBotEnter ? (pMutableState->m_BottomEnterDwell + Dt) : 0.0f;
				if(pMutableState->m_BottomEnterDwell >= ENTER_DWELL_SECONDS)
				{
					pMutableState->m_BottomHoverLatched = true;
					pMutableState->m_BottomLeaveGrace = LEAVE_GRACE_SECONDS;
				}
			}
			else
			{
				if(InBotLeave)
					pMutableState->m_BottomLeaveGrace = LEAVE_GRACE_SECONDS;
				else
					pMutableState->m_BottomLeaveGrace = std::max(0.0f, pMutableState->m_BottomLeaveGrace - Dt);
				if(pMutableState->m_BottomLeaveGrace <= 0.0f)
				{
					pMutableState->m_BottomHoverLatched = false;
					pMutableState->m_BottomEnterDwell = 0.0f;
				}
			}
			Targets.m_BottomExpanded = pMutableState->m_BottomPinned || pMutableState->m_BottomHoverLatched;
		}
		else
		{
			Targets.m_BottomExpanded = State.m_BottomPinned || (State.m_BottomHoverLatched ? InBotLeave : InBotEnter);
		}

		// 右侧悬停抽屉触发区：图钉固定 / 点击键帽持有 / 输入弹窗保活 / 指针停在右边缘或抽屉内部。
		const float RightEdgeW = std::min(Screen.w, ui_token::bind_studio::HOVER_ZONE_RIGHT * ClampedScale);
		const CUIRect RightEdgeZone{
			Screen.x + Screen.w - RightEdgeW,
			Screen.y + Margin,
			RightEdgeW,
			std::max(0.0f, Screen.h - 2.0f * Margin),
		};
		const bool PointerInDrawerOrEdge = PointInRect(RightEdgeZone, MouseX, MouseY) ||
						   PointInRect(PrevLayout.m_RightCollapsedTab, MouseX, MouseY) ||
						   (PrevLayout.m_DrawerAlpha > 0.05f && PointInRect(PrevLayout.m_RightDrawer, MouseX, MouseY));
		Targets.m_DrawerVisible = State.m_DrawerPinned ||
					  State.m_DrawerHeldByKeyClick ||
					  TextInputActive ||
					  KeyBinderActive ||
					  PopupOpen ||
					  PointerInDrawerOrEdge;

		return Targets;
	}
} // namespace qm_bind_studio

#endif
