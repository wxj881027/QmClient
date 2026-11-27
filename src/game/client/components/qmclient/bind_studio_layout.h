#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

namespace qm_bind_studio
{
	struct SChromeState
	{
		bool m_TopPinned = false;
		bool m_BottomPinned = false;
		bool m_DrawerPinned = false;
		bool m_DrawerHeldByKeyClick = false;
	};

	struct SLayoutTargets
	{
		bool m_TopExpanded = false;
		bool m_BottomExpanded = false;
		bool m_DrawerVisible = false;
	};

	struct SLayoutRects
	{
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

	inline SSettingsContentMetrics ResolveBindStudioMetrics(float ScreenW)
	{
		const float Scale = ResolveBindStudioScale(ScreenW);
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
		const float SubGap = SubT > 0.01f ? (5.0f * ClampedScale) : 0.0f;
		const float SubW = SubT > 0.01f ? (TopH * SubT) : 0.0f;
		const float TopAvailW = std::max(60.0f, AvailHorizontalW - (SubW > 0.0f ? (SubW + SubGap) : 0.0f));
		const float TopCompactW = ui_token::bind_studio::TOP_ISLAND_WIDTH_COMPACT * ClampedScale;
		const float TopExpandedW = ui_token::bind_studio::TOP_ISLAND_WIDTH_EXPANDED * ClampedScale;
		const float TopW = std::min(TopAvailW, LerpFloat(TopCompactW, TopExpandedW, TopT));
		float TopX = std::clamp(Screen.x + (Screen.w - TopW) * 0.5f, LeftBound, std::max(LeftBound, RightBound - TopW));
		if(SubW > 0.5f)
		{
			// 优先右侧分裂副灵动岛；右侧接近抽屉边界时自动顺移主岛或改落左侧，严禁重叠或出屏。
			if(TopX + TopW + SubGap + SubW <= RightBound + 0.01f)
			{
				Out.m_TopSubIsland = {TopX + TopW + SubGap, Screen.y + Margin, SubW, TopH};
			}
			else if(TopX - SubGap - SubW >= LeftBound - 0.01f)
			{
				Out.m_TopSubIsland = {TopX - SubGap - SubW, Screen.y + Margin, SubW, TopH};
			}
			else
			{
				TopX = std::clamp(RightBound - SubW - SubGap - TopW, LeftBound, std::max(LeftBound, RightBound - SubW - SubGap - TopW));
				Out.m_TopSubIsland = {TopX + TopW + SubGap, Screen.y + Margin, SubW, TopH};
			}
		}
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

		const bool OverTop = PointInRect(Out.m_TopIsland, MouseX, MouseY);
		const bool OverSub = Out.m_SubIslandAlpha > 0.05f && PointInRect(Out.m_TopSubIsland, MouseX, MouseY);
		const bool OverBottom = PointInRect(Out.m_BottomIsland, MouseX, MouseY);
		const bool OverTab = Out.m_CollapsedTabAlpha > 0.05f && PointInRect(Out.m_RightCollapsedTab, MouseX, MouseY);
		const bool OverDrawer = DrawerT > 0.05f && PointInRect(Out.m_RightDrawer, MouseX, MouseY);
		Out.m_PointerOccludes3D = OverTop || OverSub || OverBottom || OverTab || OverDrawer;
		return Out;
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
		bool PopupOpen)
	{
		SLayoutTargets Targets;
		if(Screen.w <= 1.0f || Screen.h <= 1.0f)
			return Targets;

		const float ClampedScale = std::clamp(Scale, 0.5f, 2.0f);
		const float Margin = std::min(ui_token::bind_studio::EDGE_MARGIN * ClampedScale, std::min(Screen.w, Screen.h) * 0.08f);

		// 顶部灵动岛触发区：现有灵动岛矩形或顶部中央悬停唤醒带。
		const float TopZoneW = std::min(Screen.w - 2.0f * Margin, ui_token::bind_studio::TOP_ISLAND_WIDTH_EXPANDED * ClampedScale);
		const CUIRect TopZone{
			Screen.x + (Screen.w - TopZoneW) * 0.5f,
			Screen.y,
			TopZoneW,
			std::min(Screen.h, ui_token::bind_studio::HOVER_ZONE_TOP * ClampedScale),
		};
		Targets.m_TopExpanded = State.m_TopPinned ||
					PointInRect(PrevLayout.m_TopIsland, MouseX, MouseY) ||
					PointInRect(TopZone, MouseX, MouseY);

		// 底部灵动岛触发区：现有灵动岛矩形或底部中央悬停唤醒带。
		const float BotZoneW = std::min(Screen.w - 2.0f * Margin, ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_EXPANDED * ClampedScale);
		const float BotZoneH = std::min(Screen.h, ui_token::bind_studio::HOVER_ZONE_BOTTOM * ClampedScale);
		const CUIRect BottomZone{
			Screen.x + (Screen.w - BotZoneW) * 0.5f,
			Screen.y + Screen.h - BotZoneH,
			BotZoneW,
			BotZoneH,
		};
		Targets.m_BottomExpanded = State.m_BottomPinned ||
					   PointInRect(PrevLayout.m_BottomIsland, MouseX, MouseY) ||
					   PointInRect(BottomZone, MouseX, MouseY);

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
