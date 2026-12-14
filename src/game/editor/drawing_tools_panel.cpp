#include "drawing_tools.h"
#include "editor.h"
#include "editor_workspace.h"
#include "mapitems.h"

#include <base/math.h>
#include <base/str.h>

#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/qm_icon.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <iterator>

using namespace EditorWorkspace;
using namespace FontIcons;

void CEditorDrawingTools::RenderStampSample(CEditor *pEditor, CUIRect Rect)
{
	DrawRoundedSurface(pEditor->Ui(), Rect, Style::FIELD, Style::DIVIDER, Style::RADIUS, 0.5f);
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
	// 用四边形画等粗的线段，让窄屏与高分辨率下的轮廓都可辨。
	void Stroke(IGraphics *pGraphics, vec2 A, vec2 B)
	{
		const vec2 Direction = normalize(B - A);
		const vec2 Offset = vec2(-Direction.y, Direction.x) * 0.62f;
		IGraphics::CFreeformItem Item(A + Offset, B + Offset, A - Offset, B - Offset);
		pGraphics->QuadsDrawFreeform(&Item, 1);
	}

	void DrawShapeIcon(IGraphics *pGraphics, const CUIRect &Rect, CEditorTileStamp::EShape Shape, ColorRGBA Color)
	{
		using EShape = CEditorTileStamp::EShape;
		const float Radius = std::min(8.0f, Rect.w * 0.32f);
		const vec2 Center = Rect.Center();
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Color);
		if(Shape == EShape::RECT)
		{
			const vec2 A(Radius, Radius * 0.76f);
			const vec2 B(Radius, -A.y);
			Stroke(pGraphics, Center - A, Center + B);
			Stroke(pGraphics, Center + B, Center + A);
			Stroke(pGraphics, Center + A, Center - B);
			Stroke(pGraphics, Center - B, Center - A);
		}
		else
		{
			const int Sides = Shape == EShape::TRIANGLE ? 3 : Shape == EShape::NGON ? 6 :
												  24;
			const vec2 Scale(Radius, Shape == EShape::ELLIPSE ? Radius * 0.65f : Radius);
			vec2 Prev = Center - vec2(0, Scale.y);
			for(int i = 1; i <= Sides; ++i)
			{
				const float Angle = 2 * pi * i / Sides;
				const vec2 Next = Center + Scale * vec2(std::sin(Angle), -std::cos(Angle));
				Stroke(pGraphics, Prev, Next);
				Prev = Next;
			}
		}
		pGraphics->QuadsEnd();
	}

	// 图标库未包含框选、橡皮擦和油漆桶。使用相同的线宽绘制轮廓。
	void DrawToolGlyph(CEditor *pEditor, const CUIRect &Rect, CEditorDrawingTools::ETool Tool, ColorRGBA Color)
	{
		using ETool = CEditorDrawingTools::ETool;
		IGraphics *pGraphics = pEditor->Graphics();
		const vec2 Origin = Rect.Center() - vec2(7.0f, 7.0f);
		const auto Line = [&](float X, float Y, float U, float V) {
			Stroke(pGraphics, Origin + vec2(X, Y), Origin + vec2(U, V));
		};
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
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
		pGraphics->QuadsEnd();
	}
}

namespace
{
	using ETool = CEditorDrawingTools::ETool;
	struct STool
	{
		ETool m_Tool;
		EQmIcon m_Icon;
		const char *m_pFallback;
		const char *m_pKey;
		const char *m_pTip;
	};
	const STool s_aTools[] = {
		{ETool::NONE, EQmIcon::PENCIL, FONT_ICON_PENCIL, "B", Localizable("Brush · Draw with the selected tile or region.", "Editor")},
		{ETool::ERASE, EQmIcon::TRASH, nullptr, "E", Localizable("Eraser · Drag to remove tiles without losing your brush.", "Editor")},
		{ETool::SELECT, EQmIcon::BORDER_ALL, nullptr, "M", Localizable("Select · Drag an area. Enter copies it to the brush. Delete clears it.", "Editor")},
		{ETool::BUCKET, EQmIcon::BORDER_ALL, nullptr, "G", Localizable("Paint bucket · Fill connected tiles. Hold Shift to replace all matching tiles.", "Editor")},
		{ETool::FILL, EQmIcon::BORDER_ALL, FONT_ICON_BORDER_ALL, "F", Localizable("Drawing tool: Drag a rectangle to fill it with the current tile. An empty brush erases to air.", "Editor")},
		{ETool::LINE, EQmIcon::SLASH, FONT_ICON_SLASH, "L", Localizable("Line · Drag to draw. Hold Shift to snap to 45 degrees.", "Editor")},
		{ETool::SHAPE, EQmIcon::CIRCLE, FONT_ICON_CIRCLE, "U", Localizable("Drawing tool: Drag to create a rectangle, ellipse, triangle or N-gon.", "Editor")},
		{ETool::STAMP, EQmIcon::COPY, FONT_ICON_COPY, "J", Localizable("Set the size of a shape, then click to place copies.", "Editor")},
		{ETool::FADE, EQmIcon::DICE_FIVE, FONT_ICON_DICE_FIVE, "V", Localizable("Drawing tool: Probabilistically scatter tiles with a fade inside the dragged rectangle.", "Editor")},
		{ETool::PICK, EQmIcon::EYE_DROPPER, FONT_ICON_EYE_DROPPER, "I", Localizable("Eyedropper · Pick a tile from the active layer.", "Editor")},
		{ETool::PAN, EQmIcon::ARROWS_OUT, FONT_ICON_ARROWS_LEFT_RIGHT, "H", Localizable("Hand · Drag to pan. Hold Space to pan with any tool.", "Editor")},
		{ETool::NONE, EQmIcon::PEN_TO_SQUARE, FONT_ICON_PEN_TO_SQUARE, "Q", Localizable("Select a quad layer to edit vertices and colors.", "Editor")},
	};
	static_assert(std::size(s_aTools) == SPalette::NUM_TOOLS);

	void Glyph(CEditor *pEditor, const CUIRect &Button, const STool &Tool, ColorRGBA Text)
	{
		if(!Tool.m_pFallback)
		{
			DrawToolGlyph(pEditor, Button, Tool.m_Tool, Text);
			return;
		}
		const CQmIconSemanticColorScope KeepColor;
		const CUIRect Icon{Button.Center().x - 7.5f, Button.Center().y - 7.5f, 15.0f, 15.0f};
		pEditor->Ui()->DrawQmIcon(Icon, Tool.m_Icon, Tool.m_pFallback, Text);
	}
}

void CEditorDrawingTools::DrawGlyph(CEditor *pEditor, const CUIRect &Rect, ETool Tool, ColorRGBA Color)
{
	for(const auto &Item : s_aTools)
		if(Item.m_Tool == Tool)
		{
			Glyph(pEditor, Rect, Item, Color);
			break;
		}
}

void CEditorDrawingTools::RenderPalette(CEditor *pEditor, CUIRect View)
{
	const auto &Frame = pEditor->m_Canvas.m_Palette;
	if(Frame.m_Box.w <= 0)
		return;
	const bool Tiles = pEditor->Map()->SelectedLayerType(0, LAYERTYPE_TILES) != nullptr;
	const bool Quads = pEditor->Map()->SelectedLayerType(0, LAYERTYPE_QUADS) != nullptr;
	const int Count = Tiles ? SPalette::NUM_TOOLS : 2;
	auto &Palette = pEditor->m_Palette;
	CUi *pUi = pEditor->Ui();
	Dock(pEditor, Frame.m_Box);
	const bool Dragging = pUi->CheckActiveItem(&Palette);
	const bool GripHot = pUi->MouseHovered(&Frame.m_Grip);
	if(GripHot || Dragging)
	{
		pUi->SetHotItem(&Palette);
		str_copy(pEditor->m_aTooltip, Localize("Drag to move the toolbar. Click to fold it, right click to reset.", "Editor"));
		const vec2 Cursor = pUi->MousePos();
		if(Dragging)
		{
			if(pUi->MouseButton(0))
			{
				if(length(Cursor - Palette.m_Press) > GAP)
					Palette.m_Dragging = true;
				if(Palette.m_Dragging)
					Palette.Drag(View, Frame.m_Box, Cursor);
			}
			else
			{
				if(!Palette.m_Dragging && GripHot)
					Palette.ToggleFold(View, Count);
				pUi->SetActiveItem(nullptr);
			}
		}
		else if(pUi->CheckActiveItem(nullptr))
		{
			if(pUi->MouseButtonClicked(1))
				Palette = {};
			else if(pUi->MouseButtonClicked(0))
			{
				Palette.m_Press = Cursor;
				Palette.m_Grab = Cursor - vec2(Frame.m_Box.x, Frame.m_Box.y);
				Palette.m_Dragging = false;
				pUi->SetActiveItem(&Palette);
			}
		}
	}
	for(int i = -1; i <= 1; ++i)
		for(int j = 0; j < 2; ++j)
			CUIRect{Frame.m_Grip.Center().x + i * GAP - 1, Frame.m_Grip.Center().y + j * GAP - 2, 2, 2}.Draw(Dragging ? Accent() : GripHot ? Style::PRIMARY :
																			 Style::DISABLED,
				IGraphics::CORNER_ALL, 1);

	const bool Panning = pEditor->StudioPan();
	for(int i = 0; i < Count; ++i)
	{
		const CUIRect Button = Frame.Tool(i);
		if(Button.y + Button.h > Frame.m_Wheel.y)
			break;
		const int Index = Tiles ? i : SPalette::NUM_TOOLS - 2 + i;
		const auto &Tool = s_aTools[Index];
		const bool Quad = Index == SPalette::NUM_TOOLS - 1;
		const bool Active = Panning ? Tool.m_Tool == ETool::PAN : Quad ? Quads :
										 m_Tool == Tool.m_Tool && Tiles;
		const bool Hot = pUi->HotItem() == &Tool;
		if(Active || Hot)
			Button.Draw(Active ? Accent() : Style::HOVER, IGraphics::CORNER_ALL, Style::RADIUS);
		Glyph(pEditor, Button, Tool, Active ? OnAccent() : Hot ? Style::PRIMARY :
									 Style::SECONDARY);
		char aHint[384];
		str_format(aHint, sizeof(aHint), "[%s] %s", Tool.m_pKey, Localize(Tool.m_pTip, "Editor"));
		if(!pEditor->DoButtonLogic(&Tool, 0, &Button, BUTTONFLAG_LEFT, aHint))
			continue;
		if(Quad)
			pEditor->SelectQuadTool();
		else if(Tool.m_Tool == ETool::STAMP)
			pEditor->m_QuickActionToolStamp.Call();
		else
			SetTool(Tool.m_Tool);
	}

	static int s_Wheel;
	const int Button = pEditor->DoButton_Editor(&s_Wheel, "Z", pUi->IsPopupOpen(&pEditor->m_ToolWheelPopup), &Frame.m_Wheel, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT,
		Localize("[Z] Tool wheel. Right click or hold Shift+Z for commands.", "Editor"));
	if(Button)
		pEditor->OpenToolWheel(false, Button == 2);
}

void CEditorDrawingTools::RenderContext(CEditor *pEditor, CUIRect Panel)
{
	Dock(pEditor, Panel);
	Panel.Margin(GAP, &Panel);
	CUIRect TitleRect;
	Panel.VSplitLeft(std::min(4 * ROW, Panel.w * 0.28f), &TitleRect, &Panel);
	TitleRect.VMargin(GAP, &TitleRect);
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
}

void CEditorDrawingTools::RenderSymmetry(CEditor *pEditor, CUIRect Panel)
{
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
		struct SShapeButton
		{
			const char *m_pLabel;
			EStamp m_Stamp;
			EShape m_Drag;
		};
		const SShapeButton aShapes[] = {
			{Localize("Circle", "Editor"), EStamp::CIRCLE, EShape::ELLIPSE},
			{Localize("Rectangle", "Editor"), EStamp::RECT, EShape::RECT},
			{Localize("Ellipse", "Editor"), EStamp::ELLIPSE, EShape::ELLIPSE},
			{Localize("Triangle", "Editor"), EStamp::TRIANGLE, EShape::TRIANGLE},
			{Localize("N-gon", "Editor"), EStamp::NGON, EShape::NGON},
		};
		static int s_aShapes[std::size(aShapes)], s_aStyles[2];
		Title(pEditor, Next(), Stamp ? Localize("Shape stamp", "Editor") : Localize("Drag a shape", "Editor"));
		const int First = Stamp ? 0 : 1;
		Strip = Next((Stamp ? 3 : 2) * TAB - GAP);
		if(Stamp)
			Strip.HMargin(INSET, &Strip);
		for(int i = First; i < (int)std::size(aShapes); ++i)
		{
			const auto &Shape = aShapes[i];
			const bool Active = Stamp ? m_StampSettings.m_Shape == Shape.m_Stamp : m_Shape == Shape.m_Drag;
			const CUIRect Button = Column(Strip, i - First, std::size(aShapes) - First);
			const bool Hot = pEditor->Ui()->HotItem() == &s_aShapes[i];
			const ColorRGBA Color = Active ? Accent() : Hot ? Style::PRIMARY :
									  Style::SECONDARY;
			DrawRoundedSurface(pEditor->Ui(), Button, Active ? Accent().WithAlpha(0.13f) : Hot ? Style::HOVER :
													     Style::CONTROL,
				Active ? Accent() : Style::EDGE, Style::RADIUS, Active ? 0.8f : 0.0f);
			CUIRect Icon, Caption;
			Button.HSplitBottom(ROW, &Icon, &Caption);
			Icon.y += GAP * 0.5f;
			DrawShapeIcon(pEditor->Graphics(), Icon, Shape.m_Stamp, Color);
			SLabelProperties Props;
			Props.m_MaxWidth = Caption.w - 2.0f;
			Props.m_EllipsisAtEnd = true;
			Props.SetColor(Color);
			pEditor->Ui()->DoLabel(&Caption, Shape.m_pLabel, ui_token::font::SMALL, TEXTALIGN_MC, Props);
			if(pEditor->DoButtonLogic(&s_aShapes[i], Active, &Button, BUTTONFLAG_LEFT, Shape.m_pLabel))
			{
				if(Stamp)
					m_StampSettings.m_Shape = Shape.m_Stamp;
				else
					m_Shape = Shape.m_Drag;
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
