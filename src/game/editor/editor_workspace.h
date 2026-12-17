#ifndef GAME_EDITOR_EDITOR_WORKSPACE_H
#define GAME_EDITOR_EDITOR_WORKSPACE_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <vector>

class CEditor;
class CLayer;
struct SPopupMenuProperties;

namespace EditorWorkspace
{
	// 画布和工具使用不透明的中性底，选中的工具与下一步操作共用一个强调色。
	namespace Style
	{
		inline constexpr ColorRGBA FRAME{0x18181b};
		inline constexpr ColorRGBA SIDEBAR{0x232326};
		inline constexpr ColorRGBA CANVAS{0x101013};
		inline constexpr ColorRGBA FIELD{0x19191c};
		inline constexpr ColorRGBA CONTROL{0x303034};
		inline constexpr ColorRGBA HOVER{0x3c3c41};
		inline constexpr ColorRGBA EDGE{0x454549};
		inline constexpr ColorRGBA DIVIDER{0x343437};
		inline constexpr ColorRGBA PRIMARY{0xf4f2ef};
		inline constexpr ColorRGBA SECONDARY{0xbab9bd};
		inline constexpr ColorRGBA DISABLED{0x828188};
		inline constexpr ColorRGBA APRICOT{0xff975c};
		inline constexpr float RADIUS = 4.0f;
	}

	inline constexpr float GAP = ui_token::spacing::XS;
	inline constexpr float INSET = ui_token::spacing::SM;
	inline constexpr float ROW = ui_token::settings::ROW_HEIGHT;
	inline constexpr float TAB = ROW + GAP;
	inline constexpr float HEADER = TAB + 3 * GAP;
	inline constexpr float FOOTER = ROW + GAP;
	inline constexpr float MIN_TREE = 10 * ROW;
	inline constexpr float DEFAULT_TREE = 12 * ROW;
	inline constexpr float TOOL_WIDTH = DEFAULT_TREE;
	inline constexpr float COMMAND_WIDTH = 18 * ROW;
	inline constexpr float WRAP_WIDTH = 35 * ROW;
	inline constexpr float ZOOM_WIDTH = 7 * ROW;
	inline constexpr float SWATCHES = 2 * (ROW + GAP);

	// 只过滤当前画布的绘制。选区为空时恢复正常视图，不改动眼睛开关。
	class CLayerFilter
	{
		const std::vector<int> *m_pSelection;
		int m_Group;

	public:
		CLayerFilter(bool Solo, int Group, const std::vector<int> &vSelection) :
			m_pSelection(Solo && Group >= 0 && !vSelection.empty() ? &vSelection : nullptr),
			m_Group(Group) {}

		bool ShowGroup(int Group) const { return !m_pSelection || m_Group == Group; }
		bool ShowLayer(int Index) const
		{
			return !m_pSelection || std::find(m_pSelection->begin(), m_pSelection->end(), Index) != m_pSelection->end();
		}
	};

	struct SFrame
	{
		vec2 m_WorldOffset;
		vec2 m_EditorOffset;
		float m_Zoom;
	};

	// 地图按全屏坐标投影，构图以实际可见的画布为准。
	inline SFrame FrameGameLayer(CUIRect Screen, CUIRect View, vec2 MapSize, vec2 WorldAtNormalZoom, CUIRect Palette = {})
	{
		const float UnitX = WorldAtNormalZoom.x / Screen.w;
		const float UnitY = WorldAtNormalZoom.y / Screen.h;
		const float FitY = MapSize.y / (std::max(1.0f, View.h - 4 * INSET) * UnitY);
		// 宽图适配全图时避开贴边工具条。中间的浮窗跟随用户放置，不参与取景。
		const float MapWidth = MapSize.x / (std::max(0.1f, FitY) * UnitX);
		if(Palette.w > 0 && View.w > Palette.w + 4 * INSET && (View.w - MapWidth) / 2 < Palette.w + 2 * INSET)
		{
			if(Palette.x <= View.x + INSET + GAP)
				View.VSplitLeft(Palette.w, nullptr, &View);
			else if(Palette.x + Palette.w >= View.x + View.w - INSET - GAP)
				View.VSplitRight(Palette.w, &View, nullptr);
		}
		const float FitX = MapSize.x / (std::max(1.0f, View.w - 4 * INSET) * UnitX);
		const float Zoom = std::max({FitX, FitY, 0.1f});
		const vec2 Delta = Screen.Center() - View.Center();
		// 面板造成的偏移对所有图层相同，不能被各组的视差系数再缩放一次。
		return {MapSize * 0.5f, vec2(Delta.x * UnitX, Delta.y * UnitY) * Zoom, Zoom};
	}

	// 三个工作页和两个资源页共用右侧面板。参数工具临时借用面板，退出时恢复手动选择。
	enum class EPanel
	{
		CLOSED,
		LAYERS,
		INSPECTOR,
		VIEW,
		IMAGES,
		SOUNDS,
	};

	class CPanels
	{
		EPanel m_Page = EPanel::CLOSED;
		EPanel m_Last = EPanel::LAYERS;
		int m_OptionsTool = -1;
		bool m_Automatic = false;

	public:
		EPanel Page() const { return m_Automatic ? EPanel::INSPECTOR : m_Page; }
		EPanel Last() const { return m_Last; }
		bool Open() const { return Page() != EPanel::CLOSED; }
		bool Automatic() const { return m_Automatic; }

		void Show(EPanel Page)
		{
			m_Page = Page;
			m_Automatic = false;
			if(Page != EPanel::CLOSED && Page != EPanel::IMAGES && Page != EPanel::SOUNDS)
				m_Last = Page;
		}

		void OnTool(int OptionsTool)
		{
			if(m_OptionsTool == OptionsTool)
				return;
			m_OptionsTool = OptionsTool;
			m_Automatic = OptionsTool >= 0 && m_Page != EPanel::INSPECTOR && m_Page != EPanel::IMAGES && m_Page != EPanel::SOUNDS;
		}
	};

	struct SLayout
	{
		EPanel m_Page = EPanel::CLOSED;
		CUIRect m_Menu{};
		CUIRect m_Tree{};
		CUIRect m_Tabs{};
		CUIRect m_Content{};
		CUIRect m_View{};
		CUIRect m_Extra{};
		CUIRect m_Status{};
		CUIRect m_Zoom{};
		float m_MinTree = 0.0f;
		float m_MaxTree = 0.0f;
	};

	inline SLayout Layout(CUIRect Screen, float TreeWidth, EPanel Page, float ExtraHeight)
	{
		SLayout Result;
		Result.m_Page = Page;
		const float Top = Screen.w < WRAP_WIDTH ? HEADER + TAB + GAP : HEADER;
		const float Height = std::max(0.0f, Screen.h - Top - FOOTER);
		const float Split = std::clamp(ExtraHeight, 0.0f, std::min(Height * 0.70f, std::max(0.0f, Height - 8 * ROW)));
		const float Body = Height - Split;
		Result.m_MaxTree = std::min(18 * ROW, Screen.w * 0.54f);
		Result.m_MinTree = std::min(MIN_TREE, Result.m_MaxTree);
		const float Width = Page == EPanel::CLOSED ? 0.0f : std::clamp(TreeWidth, Result.m_MinTree, Result.m_MaxTree);
		const float Right = Screen.x + Screen.w;
		Result.m_Menu = {Screen.x, Screen.y, Screen.w, Top};
		Result.m_View = {Screen.x, Screen.y + Top, Screen.w - Width, Body};
		Result.m_Tree = {Right - Width, Screen.y + Top, Width, Body};
		Result.m_Tabs = {Right - Width, Screen.y + Top, Width, std::min(HEADER, Body)};
		Result.m_Content = {Right - Width, Screen.y + Top + Result.m_Tabs.h, Width, Body - Result.m_Tabs.h};
		Result.m_Extra = {Screen.x, Screen.y + Top + Body, Screen.w, Split};
		Result.m_Status = {Screen.x, Screen.y + Top + Height, Screen.w, FOOTER};
		if(Page != EPanel::IMAGES && Page != EPanel::SOUNDS && Screen.w >= 24 * ROW)
		{
			Result.m_Zoom = {Screen.x + INSET, Result.m_Status.y + (FOOTER - ROW) / 2, ZOOM_WIDTH, ROW};
			Result.m_Status.x += ZOOM_WIDTH + INSET;
			Result.m_Status.w -= ZOOM_WIDTH + INSET;
		}
		return Result;
	}

	inline bool Hit(const CUIRect &Rect, vec2 Point)
	{
		return Rect.w > 0 && Rect.h > 0 && Point.x >= Rect.x && Point.x < Rect.x + Rect.w &&
		       Point.y >= Rect.y && Point.y < Rect.y + Rect.h;
	}

	inline bool Intersects(const CUIRect &A, const CUIRect &B)
	{
		return A.w > 0 && B.w > 0 && A.h > 0 && B.h > 0 && A.x < B.x + B.w && A.x + A.w > B.x &&
		       A.y < B.y + B.h && A.y + A.h > B.y;
	}

	// 存相对位置，在调整窗口、缩放、打开右栏时仍能抓到浮动工具条。
	struct SPalette
	{
		static constexpr float GRIP = 3 * GAP;
		static constexpr float STEP = TAB + GAP * 0.5f;
		static constexpr int NUM_TOOLS = 12;
		vec2 m_Position{0.0f, 0.5f};
		vec2 m_Grab{};
		vec2 m_Press{};
		bool m_Dragging = false;
		bool m_Folded = false;

		struct SFrame
		{
			CUIRect m_Box{};
			CUIRect m_Grip{};
			CUIRect m_Wheel{};
			int m_Columns = 1;

			CUIRect Tool(int Index) const
			{
				return {m_Box.x + GAP + STEP * (Index % m_Columns), m_Grip.y + GRIP + STEP * (Index / m_Columns), TAB, TAB};
			}
		};

		SFrame Place(CUIRect View, int Count) const
		{
			SFrame Frame;
			const float Width = View.w - 2 * INSET;
			const float Height = View.h - 2 * INSET;
			const float Base = GRIP + TAB + 2 * GAP;
			if(Width < TAB + 2 * GAP || Height < Base)
				return Frame;
			const int Rows = std::max(1, (int)((Height - Base - GAP) / STEP));
			const int Columns = (Count + Rows - 1) / Rows;
			const bool Folded = m_Folded || Count <= 0 || Height < Base + GAP + STEP || Columns * STEP + GAP * 1.5f > Width;
			Frame.m_Columns = Folded ? 1 : Columns;
			const float W = Frame.m_Columns * STEP + 1.5f * GAP;
			const float H = Base + (Folded ? 0.0f : ((Count + Columns - 1) / Columns) * STEP + GAP);
			Frame.m_Box = {View.x + INSET + m_Position.x * (Width - W), View.y + INSET + m_Position.y * (Height - H), W, H};
			Frame.m_Grip = {Frame.m_Box.x, Frame.m_Box.y, W, GRIP};
			Frame.m_Wheel = {Frame.m_Box.x + GAP, Frame.m_Box.y + H - GAP - TAB, W - 2 * GAP, TAB};
			return Frame;
		}

		void Drag(CUIRect View, CUIRect Box, vec2 Cursor)
		{
			PositionAt(View, Box, Cursor - m_Grab);
		}

		void ToggleFold(CUIRect View, int Count)
		{
			// 收起时保留手柄中心，方便在同一位置再次单击展开。
			const vec2 Grip = Place(View, Count).m_Grip.Center();
			m_Folded = !m_Folded;
			const auto Box = Place(View, Count).m_Box;
			PositionAt(View, Box, Grip - vec2(Box.w, GRIP) * 0.5f);
		}

	private:
		void PositionAt(CUIRect View, CUIRect Box, vec2 Origin)
		{
			const auto Position = [](float Offset, float Space) { return Space > 0 ? std::clamp(Offset / Space, 0.0f, 1.0f) : 0.0f; };
			m_Position.x = Position(Origin.x - View.x - INSET, View.w - Box.w - 2 * INSET);
			m_Position.y = Position(Origin.y - View.y - INSET, View.h - Box.h - 2 * INSET);
		}
	};

	// 浮动区域在派发地图输入之前确定，拖动和点击均使用实际绘制位置。
	struct SCanvas
	{
		SPalette::SFrame m_Palette{};
		CUIRect m_Navigator{};
		CUIRect m_Context{};
		bool Contains(vec2 Point) const
		{
			return Hit(m_Palette.m_Box, Point) || Hit(m_Navigator, Point) || Hit(m_Context, Point);
		}
	};

	inline SCanvas Canvas(CUIRect View, const SPalette &Palette, int Count, bool ShowNavigator, bool Context)
	{
		SCanvas Result;
		Result.m_Palette = Palette.Place(View, Count);
		const float Width = View.w - 2 * INSET;
		const float Height = View.h - 2 * INSET;
		if(Context && Height >= 3 * HEADER && Width >= 10 * ROW)
		{
			const float W = std::min(15 * ROW, Width);
			Result.m_Context = {View.Center().x - W / 2, View.y + View.h - INSET - TAB - GAP, W, TAB + GAP};
			if(Intersects(Result.m_Context, Result.m_Palette.m_Box))
				Result.m_Context.y = View.y + INSET;
			if(Intersects(Result.m_Context, Result.m_Palette.m_Box))
				Result.m_Context = {};
		}
		if(ShowNavigator && Width >= 12 * ROW && Height >= 10 * ROW)
		{
			const float W = std::min(6 * ROW, Width * 0.25f);
			const float H = W * 0.625f;
			Result.m_Navigator = {View.x + View.w - INSET - W, View.y + View.h - INSET - H, W, H};
			if(Intersects(Result.m_Navigator, Result.m_Palette.m_Box) || Intersects(Result.m_Navigator, Result.m_Context))
				Result.m_Navigator = {};
		}
		return Result;
	}

	struct SCommands
	{
		CUIRect m_Top{-2000, -2000, COMMAND_WIDTH, ROW};
		CUIRect m_Display{-2000, -2000, TOOL_WIDTH, ROW};
		CUIRect m_Undo{-2000, -2000, 2 * TAB, ROW};
		CUIRect m_Zoom{-2000, -2000, ZOOM_WIDTH, ROW};
		CUIRect m_Transform{-2000, -2000, MIN_TREE, ROW};
		CUIRect m_Colors{-2000, -2000, MIN_TREE, ROW};
		CUIRect m_Options{-2000, -2000, TOOL_WIDTH, ROW};
	};

	ColorRGBA Accent();
	ColorRGBA OnAccent();
	void LayerIcon(CEditor *pEditor, const CUIRect &Rect, const CLayer &Layer);
	SPopupMenuProperties PopupProperties();
	void Panel(CEditor *pEditor, const CUIRect &Rect, bool Elevated = false);
	void Dock(CEditor *pEditor, const CUIRect &Rect);
	void Title(CEditor *pEditor, const CUIRect &Rect, const char *pText);
	void Label(CEditor *pEditor, const CUIRect &Rect, const char *pText, bool Title = false, bool Secondary = false);
	CUIRect Row(CUIRect &Area, float Height = ROW, float Spacing = GAP);
	CUIRect Column(CUIRect Area, int Index, int Count);
}

#endif
