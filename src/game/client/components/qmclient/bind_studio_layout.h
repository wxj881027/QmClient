#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_STUDIO_LAYOUT_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

namespace qm_bind_studio
{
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

	inline float ResolveBindStudioScale(float ScreenW)
	{
		// 虚拟屏高本身已按 qm_ui_scale 缩放，仅在超窄视口（例如 4:3 小窗口）时温和收敛宽度系数。
		if(!std::isfinite(ScreenW) || ScreenW <= 0.0f)
			return 1.0f;
		return std::clamp(ScreenW / 960.0f, 0.78f, 1.0f);
	}

	inline SSettingsContentMetrics ResolveBindStudioMetrics(float ScreenW)
	{
		const float Scale = ResolveBindStudioScale(ScreenW) * ui_token::bind_studio::CONTROL_SCALE_2D;
		SSettingsContentMetrics Metrics;
		Metrics.m_UiScale = Scale;
		Metrics.m_BodySize = ui_token::bind_studio::FONT_BODY * Scale;
		Metrics.m_SmallSize = ui_token::bind_studio::FONT_SMALL * Scale;
		Metrics.m_HeadlineSize = ui_token::bind_studio::FONT_TITLE * Scale;
		Metrics.m_LineHeight = ui_token::bind_studio::ROW_HEIGHT * Scale;
		Metrics.m_LineSpacing = ui_token::bind_studio::ROW_GAP * Scale;
		Metrics.m_RowStep = Metrics.m_LineHeight + Metrics.m_LineSpacing;
		Metrics.m_InputHeight = ui_token::bind_studio::INPUT_HEIGHT * Scale;
		Metrics.m_ButtonHeight = ui_token::bind_studio::BUTTON_HEIGHT * Scale;
		Metrics.m_SectionGap = 2.0f * Metrics.m_LineSpacing;
		Metrics.m_BadgeHeight = ui_token::bind_studio::BADGE_HEIGHT * Scale;
		Metrics.m_ListRowHeight = ui_token::bind_studio::LIST_ROW_HEIGHT * Scale;
		Metrics.m_LabelWidth = 84.0f * Scale;
		Metrics.m_CardGap = ui_token::bind_studio::PANEL_GAP * Scale;
		return Metrics;
	}

	struct SWorkspaceLayout2D
	{
		CUIRect m_Back{};
		CUIRect m_Models{};
		CUIRect m_Cfg{};
		CUIRect m_Canvas{};
		CUIRect m_KeyboardArea{};
		CUIRect m_Inspector{};

		CUIRect Grip(float Scale) const
		{
			const float Height = std::min(m_Inspector.h, ui_token::bind_studio::GRIP_HEIGHT * Scale);
			return {m_Inspector.x, m_Inspector.y, m_Inspector.w, Height};
		}
	};

	// 用可移动距离的比例保存浮窗位置。缩放窗口后仍能摸到拖动条，贴边时也不会滑出屏幕。
	struct SInspectorPosition
	{
		vec2 m_Relative{1.0f, 0.5f};
		vec2 m_GrabOffset{};

		void Place(SWorkspaceLayout2D &Layout) const
		{
			auto &Panel = Layout.m_Inspector;
			Panel.x = Layout.m_Canvas.x + (Layout.m_Canvas.w - Panel.w) * m_Relative.x;
			Panel.y = Layout.m_Canvas.y + (Layout.m_Canvas.h - Panel.h) * m_Relative.y;
		}

		void Begin(const SWorkspaceLayout2D &Layout, vec2 Mouse)
		{
			m_GrabOffset = Mouse - Layout.m_Inspector.TopLeft();
		}

		void Drag(SWorkspaceLayout2D &Layout, vec2 Mouse)
		{
			const vec2 Offset = Mouse - m_GrabOffset - Layout.m_Canvas.TopLeft();
			const vec2 Travel = Layout.m_Canvas.Size() - Layout.m_Inspector.Size();
			if(Travel.x > 0.0f)
				m_Relative.x = std::clamp(Offset.x / Travel.x, 0.0f, 1.0f);
			if(Travel.y > 0.0f)
				m_Relative.y = std::clamp(Offset.y / Travel.y, 0.0f, 1.0f);
			Place(Layout);
		}
	};

	// 全景按默认浮窗左侧的空间排键，放大后的绘制和拾取允许延伸到整张画布。
	inline SWorkspaceLayout2D LayoutWorkspace2D(const CUIRect &Screen, float Scale, const SInspectorPosition &Position = {})
	{
		using namespace ui_token::bind_studio;
		const float Margin = MARGIN_2D * Scale;
		const float Header = HEADER_HEIGHT_2D * Scale;
		const float Body = Screen.h - Header - 3.0f * Margin;
		const float Width = Screen.w - 2.0f * Margin;
		if(Scale <= 0.0f || Width <= 4.0f * Header || Body <= 0.0f)
			return {};

		const float Left = Screen.x + Margin;
		const float Top = Screen.y + Margin;
		const float Inspector = std::min(INSPECTOR_WIDTH_2D * Scale, Width * 0.39f);
		const float Cfg = std::min(CFG_WIDTH * Scale, Width * 0.18f);
		const float Models = std::min(MODEL_WIDTH_2D * Scale, Width - 2.0f * (Cfg + Margin));
		SWorkspaceLayout2D Layout;
		Layout.m_Back = {Left, Top, Header, Header};
		Layout.m_Models = {Left + (Width - Models) * 0.5f, Top, Models, Header};
		Layout.m_Cfg = {Left + Width - Cfg, Top, Cfg, Header};
		Layout.m_Canvas = {Left, Top + Header + Margin, Width, Body};
		Layout.m_KeyboardArea = Layout.m_Canvas;
		Layout.m_KeyboardArea.w -= Inspector + Margin;
		Layout.m_Inspector = {0.0f, 0.0f, Inspector, std::min(INSPECTOR_HEIGHT_2D * Scale, Body * 0.90f)};
		Position.Place(Layout);
		return Layout;
	}

	struct SInspectorLayout
	{
		CUIRect m_Icon{};
		CUIRect m_Capture{};
		CUIRect m_Undo{};
		CUIRect m_Modifiers{};
		CUIRect m_Tabs{};
		CUIRect m_Content{};
	};

	// 拖动条和键位操作固定在浮窗上方，只有页签下的内容参与滚动。
	inline SInspectorLayout LayoutInspector(const SWorkspaceLayout2D &Workspace, const SSettingsContentMetrics &Metrics)
	{
		using namespace ui_token::bind_studio;
		const float Scale = Metrics.m_UiScale;
		const float Gap = Metrics.m_CardGap;
		const float Margin = MARGIN_2D * Scale;
		const float HeaderHeight = HEADER_HEIGHT_2D * Scale;
		const float Grip = Workspace.Grip(Scale).h;
		CUIRect Inner = Workspace.m_Inspector;
		SInspectorLayout Layout;
		Inner.HSplitTop(Grip, nullptr, &Inner);
		Inner.VMargin(Margin, &Inner);
		Inner.HSplitBottom(Margin, &Inner, nullptr);
		CUIRect Header;
		Inner.HSplitTop(HeaderHeight, &Header, &Inner);
		Header.VSplitLeft(HeaderHeight, &Layout.m_Icon, &Header);
		Header.VSplitRight(HeaderHeight, &Header, &Layout.m_Undo);
		Header.VMargin(Gap, &Layout.m_Capture);
		Inner.HSplitTop(Gap, nullptr, &Inner);
		Inner.HSplitTop(Metrics.m_ButtonHeight, &Layout.m_Modifiers, &Inner);
		Inner.HSplitTop(Metrics.m_SectionGap, nullptr, &Inner);
		Inner.HSplitTop(TAB_HEIGHT * Scale, &Layout.m_Tabs, &Inner);
		Inner.HSplitTop(Gap, nullptr, &Layout.m_Content);
		if(Layout.m_Capture.w <= 0.0f || Layout.m_Content.h <= 0.0f)
			return {};
		return Layout;
	}

	// 给命令正文和清空按钮留足空间。窗口过窄或译文过长时，添加按钮换到下一行。
	inline bool SplitCommandRow(CUIRect &Input, CUIRect &Add, float LabelWidth, const SSettingsContentMetrics &Metrics)
	{
		const float Gap = Metrics.m_CardGap;
		const float Padding = ui_token::control::PadX(ui_token::control::BodySizeFromScale(Metrics.m_UiScale));
		const float ButtonWidth = std::max(3.0f * Input.h, LabelWidth + 2.0f * Padding);
		if(Input.w < 5.0f * Input.h + Gap + ButtonWidth)
			return false;
		Input.VSplitRight(ButtonWidth, &Input, &Add);
		Input.VSplitRight(Gap, &Input, nullptr);
		return true;
	}

	struct SOverviewRow
	{
		CUIRect m_Key{};
		CUIRect m_Command{};
		CUIRect m_Badge{};
	};

	inline SOverviewRow LayoutOverviewRow(const CUIRect &Row, const SSettingsContentMetrics &Metrics)
	{
		SOverviewRow Layout;
		CUIRect Main, Details;
		Row.HSplitTop(Metrics.m_ListRowHeight, &Main, &Details);
		const float KeyWidth = std::min(Main.w * 0.34f, Metrics.m_LabelWidth);
		Main.VSplitLeft(KeyWidth, &Layout.m_Key, &Layout.m_Command);
		Layout.m_Key.VSplitRight(Metrics.m_CardGap, &Layout.m_Key, nullptr);
		Layout.m_Key.HMargin((Main.h - Metrics.m_ButtonHeight) * 0.5f, &Layout.m_Key);
		if(Details.h > 0.0f)
		{
			Details.VSplitLeft(KeyWidth, nullptr, &Layout.m_Badge);
			Layout.m_Badge.h = std::min(Details.h, Metrics.m_BadgeHeight);
		}
		return Layout;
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
}

#endif
