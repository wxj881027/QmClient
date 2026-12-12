#include "drawing_tools.h"
#include "editor.h"
#include "editor_workspace.h"
#include "mapitems.h"

#include <base/str.h>

#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/qm_icon.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <iterator>

using namespace EditorWorkspace;
using namespace FontIcons;

void CEditorDrawingTools::RenderStampSample(CEditor *pEditor, CUIRect Rect)
{
	DrawRoundedSurface(pEditor->Ui(), Rect, ui_token::color::SURFACE_OVERLAY, ui_token::color::BORDER_SUBTLE, ui_token::radius::BASE, 0.5f);
	Rect.Margin(GAP, &Rect);
	CUIRect Caption;
	Rect.HSplitBottom(ROW, &Rect, &Caption);
	const float Size = std::min(Rect.w / m_Stamp.Width(), Rect.h / m_Stamp.Height());
	const float X = Rect.Center().x - Size * m_Stamp.Width() * 0.5f;
	const float Y = Rect.Center().y - Size * m_Stamp.Height() * 0.5f;
	IGraphics *pGraphics = pEditor->Graphics();
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	pGraphics->SetColor(Accent());
	m_Stamp.ForEachSpan(m_Stamp.Width() / 2, m_Stamp.Height() / 2, m_Stamp.Width(), m_Stamp.Height(), [&](int RowY, int First, int Last) {
		const float Gutter = Size >= GAP ? 0.5f : 0.0f;
		if(Gutter > 0.0f)
		{
			for(int i = First; i <= Last; ++i)
			{
				IGraphics::CQuadItem Tile(X + i * Size, Y + RowY * Size, Size - Gutter, Size - Gutter);
				pGraphics->QuadsDrawTL(&Tile, 1);
			}
		}
		else
		{
			IGraphics::CQuadItem Span(X + First * Size, Y + RowY * Size, (Last - First + 1) * Size, Size);
			pGraphics->QuadsDrawTL(&Span, 1);
		}
	});
	pGraphics->QuadsEnd();
	char aInfo[96];
	str_format(aInfo, sizeof(aInfo), Localize("%d × %d · %d tiles", "Editor"), m_Stamp.Width(), m_Stamp.Height(), m_Stamp.NumTiles());
	pEditor->Ui()->DoLabel(&Caption, aInfo, ui_token::font::SMALL, TEXTALIGN_MC);
}

namespace
{
	// 图标库未包含框选、橡皮擦和油漆桶。使用相同的线宽绘制轮廓。
	void DrawToolGlyph(CEditor *pEditor, const CUIRect &Rect, CEditorDrawingTools::ETool Tool, ColorRGBA Color)
	{
		using ETool = CEditorDrawingTools::ETool;
		IGraphics *pGraphics = pEditor->Graphics();
		const vec2 Origin = Rect.Center() - vec2(7.0f, 7.0f);
		const auto Line = [&](float X, float Y, float U, float V) {
			IGraphics::CLineItem Segment(Origin.x + X, Origin.y + Y, Origin.x + U, Origin.y + V);
			pGraphics->LinesDraw(&Segment, 1);
		};
		pGraphics->TextureClear();
		pGraphics->LinesBegin();
		pGraphics->SetColor(Color);
		if(Tool == ETool::SELECT)
		{
			for(int i = 1; i < 13; i += 4)
			{
				Line(i, 1, i + 2.5f, 1);
				Line(i, 13, i + 2.5f, 13);
				Line(1, i, 1, i + 2.5f);
				Line(13, i, 13, i + 2.5f);
			}
		}
		else if(Tool == ETool::ERASE)
		{
			Line(1, 8, 8, 1);
			Line(8, 1, 13, 6);
			Line(13, 6, 6, 13);
			Line(6, 13, 1, 8);
			Line(4, 5, 9, 10);
			Line(6, 13, 14, 13);
		}
		else
		{
			Line(1, 7, 6, 2);
			Line(6, 2, 11, 7);
			Line(11, 7, 6, 12);
			Line(6, 12, 1, 7);
			Line(1, 7, 11, 7);
			Line(3, 0, 7, 4);
			Line(12, 9, 11, 12);
			Line(12, 9, 13, 12);
			Line(11, 12, 13, 12);
		}
		pGraphics->LinesEnd();
	}
}

void CEditorDrawingTools::RenderRail(CEditor *pEditor, CUIRect Panel)
{
	struct STool
	{
		ETool m_Tool;
		EQmIcon m_Icon;
		const char *m_pFallback;
		const char *m_pKey;
		const char *m_pTip;
	};
	const STool aTools[] = {
		{ETool::NONE, EQmIcon::PENCIL, FONT_ICON_PENCIL, "B", Localize("Brush · Draw with the selected tile or region.", "Editor")},
		{ETool::ERASE, EQmIcon::TRASH, nullptr, "E", Localize("Eraser · Drag to remove tiles without losing your brush.", "Editor")},
		{ETool::SELECT, EQmIcon::BORDER_ALL, nullptr, "M", Localize("Select · Drag an area. Enter copies it to the brush. Delete clears it.", "Editor")},
		{ETool::BUCKET, EQmIcon::BORDER_ALL, nullptr, "G", Localize("Paint bucket · Fill connected tiles. Hold Shift to replace all matching tiles.", "Editor")},
		{ETool::FILL, EQmIcon::BORDER_ALL, FONT_ICON_BORDER_ALL, "F", Localize("Drawing tool: Drag a rectangle to fill it with the current tile. An empty brush erases to air.", "Editor")},
		{ETool::LINE, EQmIcon::SLASH, FONT_ICON_SLASH, "L", Localize("Line · Drag to draw. Hold Shift to snap to 45 degrees.", "Editor")},
		{ETool::SHAPE, EQmIcon::CIRCLE, FONT_ICON_CIRCLE, "U", Localize("Drawing tool: Drag to create a rectangle, ellipse, triangle or N-gon.", "Editor")},
		{ETool::STAMP, EQmIcon::COPY, FONT_ICON_COPY, "J", Localize("Set the size of a shape, then click to place copies.", "Editor")},
		{ETool::FADE, EQmIcon::DICE_FIVE, FONT_ICON_DICE_FIVE, "V", Localize("Drawing tool: Probabilistically scatter tiles with a fade inside the dragged rectangle.", "Editor")},
		{ETool::PICK, EQmIcon::EYE_DROPPER, FONT_ICON_EYE_DROPPER, "I", Localize("Eyedropper · Pick a tile from the active layer.", "Editor")},
		{ETool::PAN, EQmIcon::ARROWS_OUT, FONT_ICON_ARROWS_LEFT_RIGHT, "H", Localize("Hand · Drag to pan. Hold Space to pan with any tool.", "Editor")},
	};
	const bool Tiles = pEditor->Map()->SelectedLayerType(0, LAYERTYPE_TILES) != nullptr;
	const bool Quads = pEditor->Map()->SelectedLayerType(0, LAYERTYPE_QUADS) != nullptr;
	CUi *pUi = pEditor->Ui();
	Panel.Margin(GAP, &Panel);
	CScrollRegionParams Params;
	Params.m_ScrollbarThickness = GAP;
	Params.m_ScrollbarMargin = 0;
	Params.m_ScrollUnit = TAB * 2;
	vec2 Offset;
	m_RailScroll.Begin(&Panel, &Offset, &Params);
	Panel.y += Offset.y;
	static int s_aIds[std::size(aTools) + 1];
	for(size_t i = 0; i <= std::size(aTools); ++i)
	{
		if(i == 3 || i == 9)
		{
			Panel.HSplitTop(GAP, nullptr, &Panel);
			Row(Panel, 0.75f, INSET).Draw(ui_token::color::BORDER_SUBTLE, IGraphics::CORNER_NONE, 0);
		}
		const bool Quad = i == std::size(aTools);
		const STool Tool = Quad ? STool{ETool::NONE, EQmIcon::PEN_TO_SQUARE, FONT_ICON_PEN_TO_SQUARE, "Q", Localize("Select a quad layer to edit vertices and colors.", "Editor")} : aTools[i];
		const CUIRect Button = Row(Panel, TAB + GAP);
		if(!m_RailScroll.AddRect(Button))
			continue;
		const bool Enabled = Tiles || Quad || Tool.m_Tool == ETool::PAN || Tool.m_Tool == ETool::NONE;
		const bool Active = Quad ? Quads && !pEditor->StudioPan() : (pEditor->StudioPan() ? Tool.m_Tool == ETool::PAN : m_Tool == Tool.m_Tool && Tiles);
		const void *pId = &s_aIds[i];
		const bool Hot = pUi->HotItem() == pId;
		const ColorRGBA Text = Active ? Accent() : ResolveConfiguredTextColor().WithAlpha(!Enabled ? ui_token::color::TEXT_DISABLED.a : Hot ? 1.0f :
																		      ui_token::color::TEXT_SECONDARY.a);
		if(Active || Hot)
			DrawRoundedSurface(pUi, Button, Active ? Accent().WithAlpha(0.16f) : ui_token::color::SURFACE_HIGHLIGHT, Active ? Accent().WithAlpha(0.6f) : ui_token::color::BORDER_SUBTLE, ui_token::radius::SMALL_MENU, 0.65f);
		char aHint[384];
		str_format(aHint, sizeof(aHint), "[%s] %s", Tool.m_pKey, Enabled ? Tool.m_pTip : Localize("Select a tile layer to use this tool.", "Editor"));
		if(pEditor->DoButtonLogic(pId, Enabled ? 0 : -1, &Button, BUTTONFLAG_LEFT, aHint) && Enabled)
		{
			if(Quad)
				pEditor->SelectQuadTool();
			else if(Tool.m_Tool == ETool::STAMP)
				pEditor->m_QuickActionToolStamp.Call();
			else
				SetTool(Tool.m_Tool);
		}
		CUIRect Icon = Button;
		Icon.y -= GAP / 2;
		Icon.x -= 1.0f;
		SLabelProperties Props;
		Props.SetColor(Text);
		if(Tool.m_pFallback)
			pUi->DoLabel_QmIcon(&Icon, Tool.m_Icon, Tool.m_pFallback, ui_token::font::TITLE, TEXTALIGN_MC, Props);
		else
			DrawToolGlyph(pEditor, Icon, Tool.m_Tool, Text);
		CUIRect Letter;
		Button.Margin(1.5f, &Letter);
		pUi->DoLabel(&Letter, Tool.m_pKey, ui_token::font::TIP - 2.0f, TEXTALIGN_BR, Props);
	}
	m_RailScroll.End();
}

void CEditorDrawingTools::RenderContext(CEditor *pEditor, CUIRect Panel)
{
	Dock(pEditor, Panel);
	Panel.Margin(GAP, &Panel);
	CUIRect TitleRect;
	Panel.VSplitLeft(std::min(4 * ROW, Panel.w * 0.28f), &TitleRect, &Panel);
	TitleRect.VMargin(GAP, &TitleRect);
	if(pEditor->StudioPan())
	{
		Title(pEditor, TitleRect, ToolName(ETool::PAN));
		Label(pEditor, Panel, Localize("Drag to move the canvas.", "Editor"), false, true);
		return;
	}
	if(!pEditor->Map()->SelectedLayerType(0, LAYERTYPE_TILES))
	{
		Title(pEditor, TitleRect, Localize("Layer", "Editor"));
		Label(pEditor, Panel, Localize("Right click a layer to edit its properties.", "Editor"), false, true);
		return;
	}
	Title(pEditor, TitleRect, ToolName());
	if(HasSelection(pEditor))
	{
		static int s_Grab, s_Delete;
		const CUIRect Grab = Column(Panel, 0, 2);
		const CUIRect Erase = Column(Panel, 1, 2);
		if(pEditor->DoButton_Editor(&s_Grab, Localize("Enter · Copy to brush", "Editor"), 0, &Grab, BUTTONFLAG_LEFT, nullptr))
			GrabSelection(pEditor, false);
		if(pEditor->DoButton_Editor(&s_Delete, Localize("Del · Erase", "Editor"), 0, &Erase, BUTTONFLAG_LEFT, nullptr))
			GrabSelection(pEditor, true);
		return;
	}
	if(m_Tool == ETool::STAMP)
	{
		m_Stamp.Update(m_StampSettings);
		char aText[160];
		str_format(aText, sizeof(aText), Localize("%d × %d · Click to place · Esc to exit", "Editor"), m_Stamp.Width(), m_Stamp.Height());
		Label(pEditor, Panel, aText);
		return;
	}
	if(m_Tool == ETool::BUCKET || m_Tool == ETool::PICK || m_Tool == ETool::SELECT)
	{
		const char *pText = m_Tool == ETool::BUCKET ? Localize("Click to fill · Shift to replace all", "Editor") :
				    m_Tool == ETool::PICK   ? Localize("Click a tile to use it as a brush.", "Editor") :
							      Localize("Drag to select · Enter to copy", "Editor");
		Label(pEditor, Panel, pText, false, true);
		return;
	}
	CUIRect Caption;
	Panel.VSplitLeft(Panel.w * 0.30f, &Caption, &Panel);
	Panel.VSplitLeft(GAP, nullptr, &Panel);
	if(pEditor->DoButton_Editor(&m_MirrorAtStart, m_MirrorAtStart ? Localize("Stroke axis", "Editor") : Localize("Layer axis", "Editor"), m_MirrorAtStart, &Caption, BUTTONFLAG_LEFT, Localize("Mirror around the layer center or the first tile of each stroke.", "Editor")))
		m_MirrorAtStart = !m_MirrorAtStart;
	const char *apLabels[] = {Localize("Off", "Editor"), "X", "Y", "XY"};
	static int s_aIds[4];
	for(int i = 0; i < 4; ++i)
	{
		const CUIRect Button = Column(Panel, i, 4);
		if(pEditor->DoButton_Editor(&s_aIds[i], apLabels[i], (int)m_Symmetry == i, &Button, BUTTONFLAG_LEFT, Localize("Choose the mirror axes for drawing.", "Editor")))
			m_Symmetry = (ESymmetry)i;
	}
}

float CEditorDrawingTools::OptionsHeight() const
{
	switch(m_Tool)
	{
	case ETool::STAMP: return 9 * TAB + 4 * ROW + GAP;
	case ETool::SHAPE: return 6 * TAB;
	case ETool::LINE: return 3 * TAB;
	case ETool::FADE: return 7 * TAB;
	default: return 0.0f;
	}
}

void CEditorDrawingTools::RenderPanel(CEditor *pEditor, CUIRect Panel)
{
	CUIRect Strip{};
	vec2 Offset(0.0f, 0.0f);
	CScrollRegionParams Params;
	Params.m_ScrollbarThickness = GAP;
	Params.m_ScrollbarMargin = GAP / 2;
	Params.m_ScrollUnit = 3 * ROW;
	m_PanelScroll.Begin(&Panel, &Offset, &Params);
	Panel.y += Offset.y;
	const auto Next = [&](float Height = ROW) {
		const CUIRect Rect = Row(Panel, Height);
		m_PanelScroll.AddRect(Rect);
		return Rect;
	};
	const auto Choose = [&](const void *pId, const CUIRect &Button, const char *pLabel, bool Active, const char *pTip = nullptr) {
		return pEditor->DoButton_Editor(pId, pLabel, Active, &Button, BUTTONFLAG_LEFT, pTip ? pTip : pLabel);
	};
	const auto Number = [&](const char *pLabel, int &Value, int Min, int Max, const char *pTip, bool Degrees = false) {
		CUIRect Name, Field;
		const CUIRect Line = Next();
		Line.VSplitRight(Line.w * 0.43f, &Name, &Field);
		Name.VSplitRight(GAP, &Name, nullptr);
		Label(pEditor, Name, pLabel);
		Value = pEditor->UiDoValueSelector(&Value, &Field, "", Value, Min, Max, 1, 2.0f, pTip, Degrees).m_Value;
	};

	if(m_Tool == ETool::STAMP || m_Tool == ETool::SHAPE)
	{
		const bool Stamp = m_Tool == ETool::STAMP;
		using EStamp = CEditorTileStamp::EShape;
		static int s_aShapes[5], s_aStyles[2];
		const char *apLabels[] = {Localize("Rectangle", "Editor"), Localize("Ellipse", "Editor"), Localize("Triangle", "Editor"), Localize("N-gon", "Editor")};
		const EShape aDrag[] = {EShape::RECT, EShape::ELLIPSE, EShape::TRIANGLE, EShape::NGON};
		const EStamp aStamp[] = {EStamp::RECT, EStamp::ELLIPSE, EStamp::TRIANGLE, EStamp::NGON};
		Title(pEditor, Next(), Stamp ? Localize("Shape stamp", "Editor") : Localize("Drag a shape", "Editor"));
		if(Stamp && Choose(&s_aShapes[4], Next(), Localize("Circle", "Editor"), m_StampSettings.m_Shape == EStamp::CIRCLE))
			m_StampSettings.m_Shape = EStamp::CIRCLE;
		for(size_t i = 0; i < std::size(aDrag); ++i)
		{
			if(i % 2 == 0)
				Strip = Next();
			const bool Selected = Stamp ? m_StampSettings.m_Shape == aStamp[i] : m_Shape == aDrag[i];
			if(Choose(&s_aShapes[i], Column(Strip, i % 2, 2), apLabels[i], Selected))
			{
				if(Stamp)
					m_StampSettings.m_Shape = aStamp[i];
				else
					m_Shape = aDrag[i];
			}
		}
		Strip = Next();
		bool &Outline = Stamp ? m_StampSettings.m_Outline : m_ShapeOutline;
		if(Choose(&s_aStyles[0], Column(Strip, 0, 2), Localize("Solid", "Editor"), !Outline))
			Outline = false;
		if(Choose(&s_aStyles[1], Column(Strip, 1, 2), Localize("Outline", "Editor"), Outline))
			Outline = true;
		if(Stamp)
		{
			const char *pEdit = Localize("Drag to adjust. Double click or right click to type a number.", "Editor");
			if(m_StampSettings.m_Shape == EStamp::CIRCLE)
				Number(Localize("Radius", "Editor"), m_StampSettings.m_Radius, 1, CEditorTileStamp::MAX_RADIUS, pEdit);
			else
			{
				Number(Localize("Width", "Editor"), m_StampSettings.m_Width, 1, CEditorTileStamp::MAX_SIZE, pEdit);
				Number(Localize("Height", "Editor"), m_StampSettings.m_Height, 1, CEditorTileStamp::MAX_SIZE, pEdit);
			}
		}
		if(Stamp ? m_StampSettings.m_Shape == EStamp::NGON : m_Shape == EShape::NGON)
			Number(Localize("Sides", "Editor"), Stamp ? m_StampSettings.m_Sides : m_ShapeNgonSides, 3, CEditorTileStamp::MAX_SIDES, Localize("Number of sides for the N-gon.", "Editor"));
		if(Outline)
			Number(Localize("Thickness ", "Editor"), Stamp ? m_StampSettings.m_Thickness : m_ShapeThickness, 1, CEditorTileStamp::MAX_THICKNESS, Localize("Outline thickness.", "Editor"));
		if(Stamp)
		{
			m_Stamp.Update(m_StampSettings);
			RenderStampSample(pEditor, Next(4 * ROW));
			Label(pEditor, Next(), Localize("Right click a value to type.", "Editor"), false, true);
		}
	}
	else if(m_Tool == ETool::LINE)
	{
		static int s_Smooth, s_Polyline, s_Straight;
		Title(pEditor, Next(), ToolName());
		Strip = Next();
		if(Choose(&s_Straight, Column(Strip, 0, 3), Localize("Straight", "Editor"), m_LineMode == ELineMode::STRAIGHT))
			m_LineMode = ELineMode::STRAIGHT;
		if(Choose(&s_Smooth, Column(Strip, 1, 3), Localize("Smooth", "Editor"), m_LineMode == ELineMode::SMOOTH, Localize("Draw after lightly smoothing the mouse path.", "Editor")))
			m_LineMode = ELineMode::SMOOTH;
		if(Choose(&s_Polyline, Column(Strip, 2, 3), Localize("Polyline", "Editor"), m_LineMode == ELineMode::SHARP, Localize("Keep the mouse path as a polyline.", "Editor")))
			m_LineMode = ELineMode::SHARP;
		Number(Localize("Thickness ", "Editor"), m_LineThickness, 1, 16, Localize("Line thickness.", "Editor"));
	}
	else if(m_Tool == ETool::FADE)
	{
		Title(pEditor, Next(), ToolName());
		Number(Localize("Angle ", "Editor"), m_FadeAngle, 0, 359, Localize("Fade angle.", "Editor"), true);
		Number(Localize("Start% ", "Editor"), m_FadeStart, 0, 100, Localize("Start probability strength.", "Editor"));
		Number(Localize("End% ", "Editor"), m_FadeEnd, 0, 100, Localize("End probability strength.", "Editor"));
		Number(Localize("Softness ", "Editor"), m_FadeSoftness, 0, 100, Localize("Edge softness strength.", "Editor"));
		Number(Localize("Randomness ", "Editor"), m_FadeRandomness, 0, 100, Localize("Random perturbation strength.", "Editor"));
		if(Choose(&m_FadeAir, Next(), Localize("Air", "Editor"), m_FadeAir, Localize("Allow the fade tool to randomly erase to air.", "Editor")))
			m_FadeAir = !m_FadeAir;
	}
	m_PanelScroll.End();
}
