#include "editor_tool_wheel.h"

#include "editor.h"

#include <engine/keys.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmPieMenuRender.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

using namespace EditorWorkspace;
using namespace FontIcons;

void CEditor::OpenToolWheel(bool Held, bool Commands)
{
	if(m_Mode != MODE_LAYERS || m_Dialog != DIALOG_NONE || Ui()->IsPopupOpen() || CLineInput::GetActiveInput() ||
		m_ShowPicker || m_DrawingTools.IsDrawing() || m_ColorPipetteActive || m_pContainerPanned || QuadKnife()->IsActive() ||
		Map()->m_MapViewState.m_ActiveOp != CMapView::EActiveOp::NONE)
		return;
	const vec2 Anchor = Ui()->MousePos();
	const CUIRect Box = SWheel::Bounds(*Ui()->Screen(), Anchor);
	if(Box.w < 8 * ROW)
		return;

	m_ToolWheel = {};
	m_ToolWheel.m_Held = Held;
	m_ToolWheel.m_Commands = Commands || !Map()->SelectedLayerType(0, LAYERTYPE_TILES);
	m_ToolWheel.m_Origin = Anchor;
	auto Props = PopupProperties();
	Props.m_AutoReposition = false;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = true;
	Props.m_PressInsideGoesToContent = true;
	Props.m_IgnoreOpeningClick = true;
	Props.m_BackgroundColor = Props.m_BorderColor = ui_token::color::COLOR_TRANSPARENT;
	Props.m_ContentInset = 0.0f;
	// 按住滑选时第一帧就能松键。轮盘的中心和扇区在整个手势中保持固定。
	Props.m_Animate = false;
	Ui()->DoPopupMenu(&m_ToolWheelPopup, Box.x, Box.y, Box.w, Box.h, this, PopupToolWheel, Props);
}

CUi::EPopupMenuFunctionResult CEditor::PopupToolWheel(void *pContext, CUIRect View, bool Active)
{
	using ETool = CEditorDrawingTools::ETool;
	auto &Editor = *static_cast<CEditor *>(pContext);
	auto &Wheel = Editor.m_ToolWheel;
	CUi *pUi = Editor.Ui();
	IGraphics *pGraphics = Editor.Graphics();
	auto *pEngineGraphics = dynamic_cast<IEngineGraphics *>(pGraphics);
	if(!Active || pGraphics == nullptr || (pEngineGraphics && !pEngineGraphics->WindowActive()) || Editor.m_Dialog != DIALOG_NONE || Editor.m_Mode != MODE_LAYERS || Editor.m_ShowPicker || CLineInput::GetActiveInput())
		return CUi::POPUP_CLOSE_CURRENT;

	const bool Cancel = pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE) || pUi->MouseButtonClicked(1) || Editor.Input()->ModifierIsPressed() || Editor.Input()->AltIsPressed();
	const int Hovered = Wheel.Hover(View, pUi->MousePos(), qm_pie_menu_ui::PixelSize(pGraphics));
	const int Choice = Wheel.Decide(Hovered, Cancel, Editor.Input()->KeyIsPressed(KEY_Z), pUi->MouseButtonClicked(0), pUi->MouseButton(0));
	if(Choice == SWheel::CANCEL)
		return CUi::POPUP_CLOSE_CURRENT;

	struct SItem
	{
		CQuickAction *m_pAction;
		const char *m_pLabel;
		const char *m_pKey;
		ETool m_Tool = ETool::NONE;
		EQmIcon m_Icon = EQmIcon::PENCIL;
		const char *m_pGlyph = nullptr;
	};
	const SItem aTools[] = {
		{&Editor.m_QuickActionToolBrush, Localize("Brush", "Editor"), "B"},
		{&Editor.m_QuickActionToolErase, Localize("Eraser", "Editor"), "E", ETool::ERASE},
		{&Editor.m_QuickActionToolBucket, Localize("Paint bucket", "Editor"), "G", ETool::BUCKET},
		{&Editor.m_QuickActionToolFill, Localize("Fill", "Editor"), "F", ETool::FILL},
		{&Editor.m_QuickActionToolStamp, Localize("Stamp", "Editor"), "J", ETool::STAMP},
		{&Editor.m_QuickActionToolShape, Localize("Shape", "Editor"), "U", ETool::SHAPE},
		{&Editor.m_QuickActionToolLine, Localize("Line", "Editor"), "L", ETool::LINE},
		{&Editor.m_QuickActionToolSelect, Localize("Selection", "Editor"), "M", ETool::SELECT},
	};
	const bool Quads = Editor.Map()->SelectedLayerType(0, LAYERTYPE_QUADS) != nullptr;
	const bool Sounds = Editor.Map()->SelectedLayerType(0, LAYERTYPE_SOUNDS) != nullptr;
	CQuickAction *pAdd = Quads ? &Editor.m_QuickActionAddQuad : Sounds ? &Editor.m_QuickActionAddSoundSource :
									     &Editor.m_QuickActionAutoTile;
	const SItem aCommands[] = {
		{&Editor.m_QuickActionLayerPanel, Localize("Layers", "Editor"), "N", ETool::NONE, EQmIcon::LAYER_GROUP, FONT_ICON_LAYER_GROUP},
		{&Editor.m_QuickActionInspectorPanel, Localize("Inspector", "Editor"), "Shift+N", ETool::NONE, EQmIcon::GEAR, FONT_ICON_GEAR},
		{pAdd, pAdd->Label(), Quads || Sounds ? "Ctrl+Q" : "", ETool::NONE, Quads || Sounds ? EQmIcon::PLUS : EQmIcon::IMAGE, Quads || Sounds ? FONT_ICON_PLUS : FONT_ICON_IMAGE},
		{&Editor.m_QuickActionToggleGrid, Localize("Grid", "Editor"), "Ctrl+G", ETool::NONE, EQmIcon::BORDER_ALL, FONT_ICON_BORDER_ALL},
		{&Editor.m_QuickActionFitMap, Localize("Fit", "Editor"), "0", ETool::NONE, EQmIcon::ARROWS_OUT, FONT_ICON_ARROWS_LEFT_RIGHT},
		{&Editor.m_QuickActionIsolateLayers, Localize("Solo", "Editor layer view"), "Shift+I", ETool::NONE, EQmIcon::EYE, FONT_ICON_EYE},
		{&Editor.m_QuickActionUndo, Localize("Undo", "Editor"), "Ctrl+Z", ETool::NONE, EQmIcon::UNDO, FONT_ICON_UNDO},
		{&Editor.m_QuickActionRedo, Localize("Redo", "Editor"), "Ctrl+Y", ETool::NONE, EQmIcon::REDO, FONT_ICON_REDO},
	};
	static_assert(std::size(aTools) == SWheel::COUNT && std::size(aCommands) == SWheel::COUNT);
	const auto &aItems = Wheel.m_Commands ? aCommands : aTools;
	if(Choice >= 0)
	{
		Editor.m_pWheelAction = aItems[Choice].m_pAction;
		return CUi::POPUP_CLOSE_CURRENT;
	}

	const CUiScopedTextRenderState State(*Editor.TextRender());
	Editor.TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
	const vec2 Center = View.Center();
	const float Outer = SWheel::Outer(View);
	const float Inner = SWheel::Inner(View);
	const auto Caption = [&](vec2 Point, const char *pText, float Width, float FontSize, ColorRGBA Color) {
		const CUIRect Rect{Point.x - Width / 2, Point.y - FontSize, Width, FontSize * 2};
		SLabelProperties Props;
		Props.SetColor(Color);
		Props.m_MaxWidth = Width;
		Props.m_EllipsisAtEnd = true;
		pUi->DoLabel(&Rect, pText, FontSize, TEXTALIGN_MC, Props);
	};
	qm_pie_menu_ui::DrawDisc(pGraphics, Center, Outer + GAP, Style::CANVAS.WithAlpha(0.90f));
	const auto Tint = Accent();
	for(int i = 0; i < SWheel::COUNT; ++i)
	{
		const auto &Item = aItems[i];
		const bool Disabled = Item.m_pAction->Disabled();
		const bool Hot = i == Hovered && !Disabled;
		const bool Selected = !Disabled && Item.m_pAction->Active();
		const float Start = SWheel::START + SWheel::STEP * i;
		const auto Sector = [&](float In, float Out, ColorRGBA Fill) {
			qm_pie_menu_ui::DrawSector(pGraphics, Center, In, Out, Start + SWheel::SEAM / 2, Start + SWheel::STEP - SWheel::SEAM / 2, SWheel::SEAM, Fill);
		};
		Sector(Inner, Outer, Hot ? Tint : Selected ? Style::EDGE :
							     Style::SIDEBAR);
		if(Selected && !Hot)
			Sector(Outer - GAP, Outer, Tint);
		const ColorRGBA Text = Hot ? OnAccent() : Disabled ? Style::DISABLED :
								     Style::PRIMARY;
		const vec2 Point = Center + SWheel::Direction(i) * (Outer * 0.70f);
		const CUIRect Icon{Point.x - 8, Point.y - 15, 16, 16};
		if(Item.m_pGlyph)
		{
			const CQmIconSemanticColorScope KeepColor;
			pUi->DrawQmIcon(Icon, Item.m_Icon, Item.m_pGlyph, Text);
		}
		else
			CEditorDrawingTools::DrawGlyph(&Editor, Icon, Item.m_Tool, Text);
		Caption(Point + vec2(0, 10), Item.m_pLabel, Outer * 0.45f, ui_token::font::SMALL, Text);
	}
	qm_pie_menu_ui::DrawDisc(pGraphics, Center, Inner - GAP, Style::FRAME);
	const char *pTitle = Wheel.m_Commands ? Localize("Commands", "Editor") : Localize("Tool wheel", "Editor");
	const char *pKey = Wheel.m_Held ? Localize("Release to cancel", "Editor") : Localize("Click to select", "Editor");
	if(Hovered >= 0)
	{
		const auto &Item = aItems[Hovered];
		pTitle = Item.m_pLabel;
		pKey = Item.m_pAction->Disabled() ? Localize("Unavailable", "Editor") : Item.m_pKey;
	}
	Caption(Center - vec2(0, *pKey ? 7.0f : 0.0f), pTitle, Inner * 1.7f, ui_token::font::BODY, Style::PRIMARY);
	Caption(Center + vec2(0, 9), pKey, Inner * 1.65f, ui_token::font::SMALL, Hovered >= 0 ? Tint : Style::SECONDARY);
	return CUi::POPUP_KEEP_OPEN;
}
