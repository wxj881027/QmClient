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
	inline constexpr float RAIL = HEADER;
	inline constexpr float MIN_TREE = 7 * ROW;
	inline constexpr float DEFAULT_TREE = 8 * ROW;
	inline constexpr float TOOL_WIDTH = 11 * ROW;
	inline constexpr float COMMAND_WIDTH = 18 * ROW;
	inline constexpr float INLINE_WIDTH = 53 * ROW;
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
		vec2 m_Center;
		float m_Zoom;
	};

	// 地图按全屏坐标投影，但构图要以两侧面板之间的可见区域为准。
	inline SFrame FrameGameLayer(CUIRect Screen, CUIRect View, vec2 MapSize, vec2 WorldAtNormalZoom)
	{
		const float UnitX = WorldAtNormalZoom.x / Screen.w;
		const float UnitY = WorldAtNormalZoom.y / Screen.h;
		const float FitX = MapSize.x / (std::max(1.0f, View.w - 4 * INSET) * UnitX);
		const float FitY = MapSize.y / (std::max(1.0f, View.h - 4 * INSET) * UnitY);
		const float Zoom = std::max({FitX, FitY, 0.1f});
		const vec2 Delta = Screen.Center() - View.Center();
		return {MapSize * 0.5f + vec2(Delta.x * UnitX, Delta.y * UnitY) * Zoom, Zoom};
	}

	struct SLayout
	{
		CUIRect m_Menu{};
		CUIRect m_Toolbar{};
		CUIRect m_Rail{};
		CUIRect m_Tree{};
		CUIRect m_Tools{};
		CUIRect m_View{};
		CUIRect m_Extra{};
		CUIRect m_Status{};
		float m_MinTree = 0.0f;
		float m_MaxTree = 0.0f;
	};

	// 窄屏的命令另起一行。包络和服务器设置的工具栏较长，底部面板横跨整个窗口。
	inline SLayout Layout(CUIRect Screen, float TreeWidth, bool LayerMode, float ExtraHeight)
	{
		SLayout Result;
		const bool Wrap = Screen.w < INLINE_WIDTH;
		const float HeaderHeight = Screen.w < 27 * ROW ? HEADER + TAB : HEADER;
		const float ToolbarHeight = Wrap ? TAB + GAP : 0.0f;
		const float Top = Screen.y + HeaderHeight + ToolbarHeight;
		const float Height = std::max(0.0f, Screen.h - HeaderHeight - ToolbarHeight - FOOTER);
		const float Rail = std::min(RAIL, Screen.w * 0.08f);
		const float RailWidth = LayerMode ? Rail : 0.0f;
		const float RightWidth = LayerMode ? std::min(TOOL_WIDTH, Screen.w * 0.29f) : 0.0f;
		Result.m_MaxTree = std::min(18 * ROW, Screen.w * (LayerMode ? 0.65f : 0.50f) - Rail - RightWidth);
		Result.m_MinTree = std::min(MIN_TREE, Result.m_MaxTree);
		// 切换图片和声音页时把工具条占用的宽度还给资源列表，标签不跟着移动。
		const float LeftWidth = std::clamp(TreeWidth, Result.m_MinTree, Result.m_MaxTree) + (Rail - RailWidth);
		const float CenterWidth = Screen.w - RailWidth - LeftWidth - RightWidth;
		const float Split = std::clamp(ExtraHeight, 0.0f, Height * 0.7f);
		const float WorkHeight = Height - Split;
		Result.m_Menu = {Screen.x, Screen.y, Screen.w, HeaderHeight};
		Result.m_Toolbar = {Screen.x, Screen.y + HeaderHeight, Screen.w, ToolbarHeight};
		Result.m_Rail = {Screen.x, Top, RailWidth, WorkHeight};
		Result.m_Tree = {Screen.x + RailWidth, Top, LeftWidth, WorkHeight};
		Result.m_Tools = {Screen.x + Screen.w - RightWidth, Top, RightWidth, WorkHeight};
		Result.m_View = {Result.m_Tree.x + LeftWidth, Top, CenterWidth, WorkHeight};
		Result.m_Extra = {Screen.x, Top + WorkHeight, Screen.w, Split};
		Result.m_Status = {Screen.x, Top + Height, Screen.w, FOOTER};
		return Result;
	}

	// 先计算浮层区域再派发画布输入，防止按下按钮时给下方的地图盖印。
	struct SCanvas
	{
		CUIRect m_Zoom{};
		CUIRect m_Navigator{};
		CUIRect m_Context{};

		bool Contains(vec2 Point) const
		{
			const auto Hit = [&](CUIRect Rect) {
				return Rect.w > 0 && Rect.h > 0 && Point.x >= Rect.x && Point.x < Rect.x + Rect.w &&
				       Point.y >= Rect.y && Point.y < Rect.y + Rect.h;
			};
			return Hit(m_Zoom) || Hit(m_Navigator) || Hit(m_Context);
		}
	};

	inline SCanvas Canvas(CUIRect View, bool ShowNavigator)
	{
		SCanvas Result;
		const float Width = View.w - 2 * INSET;
		const float Height = View.h - 2 * INSET;
		if(Height < TAB || Width < ZOOM_WIDTH)
			return Result;
		Result.m_Zoom = {View.x + INSET, View.y + View.h - INSET - TAB, ZOOM_WIDTH, TAB};
		if(Height >= 3 * HEADER)
		{
			const float ContextWidth = std::min(15 * ROW, Width);
			Result.m_Context = {View.Center().x - ContextWidth / 2, View.y + INSET, ContextWidth, TAB + GAP};
		}
		if(ShowNavigator && Width >= ZOOM_WIDTH + 7 * ROW && Height >= 10 * ROW)
		{
			const float W = std::min(6 * ROW, Width * 0.25f);
			const float H = W * 0.625f;
			Result.m_Navigator = {View.x + View.w - INSET - W, View.y + View.h - INSET - H, W, H};
		}
		return Result;
	}

	struct SCommands
	{
		CUIRect m_Top{-2000, -2000, COMMAND_WIDTH, ROW};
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
