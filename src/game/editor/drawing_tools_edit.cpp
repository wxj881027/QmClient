#include "drawing_tools.h"
#include "editor.h"
#include "editor_workspace.h"
#include "mapitems.h"

#include <engine/keys.h>

#include <game/client/lineinput.h>
#include <game/editor/mapitems/layer_group.h>
#include <game/editor/mapitems/layer_quads.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/localization.h>
#include <game/mapitems.h>

using namespace EditorWorkspace;

bool CEditor::StudioPan()
{
	return m_Mode == MODE_LAYERS && !m_ShowPicker && m_Dialog == DIALOG_NONE && !CLineInput::GetActiveInput() &&
	       !Ui()->IsPopupOpen() && (Input()->KeyIsPressed(KEY_SPACE) || m_DrawingTools.Tool() == CEditorDrawingTools::ETool::PAN);
}

void CEditor::SelectQuadTool()
{
	const auto pGroup = Map()->SelectedGroup();
	if(!pGroup)
		return;
	m_DrawingTools.SetTool(CEditorDrawingTools::ETool::NONE);
	m_pBrush->Clear();
	if(Map()->SelectedLayerType(0, LAYERTYPE_QUADS))
		return;
	for(size_t Offset = 0; Offset < Map()->m_vpGroups.size(); ++Offset)
	{
		const size_t Group = (Map()->m_SelectedGroup + Offset) % Map()->m_vpGroups.size();
		const auto &vpLayers = Map()->m_vpGroups[Group]->m_vpLayers;
		for(size_t i = 0; i < vpLayers.size(); ++i)
		{
			if(vpLayers[i]->m_Type == LAYERTYPE_QUADS)
			{
				Map()->SelectLayer((int)i, (int)Group);
				m_LayerPanelState.m_ScrollToSelectionNext = true;
				return;
			}
		}
	}
	str_copy(m_aTooltip, Localize("Add a quad layer to edit quads.", "Editor"));
}

void CEditor::DuplicateSelectedQuads()
{
	const auto pLayer = std::static_pointer_cast<CLayerQuads>(Map()->SelectedLayerType(0, LAYERTYPE_QUADS));
	if(!pLayer || pLayer->m_Readonly || Map()->m_vSelectedQuads.empty())
		return;
	CLayerQuads Brush(Map());
	for(int Index : Map()->m_vSelectedQuads)
	{
		if(Index < 0 || (size_t)Index >= pLayer->m_vQuads.size())
			return;
		Brush.m_vQuads.push_back(pLayer->m_vQuads[Index]);
	}

	// 与粘贴共用撤销记录。副本偏移一格，避免遮住原来的控制点。
	const int First = (int)pLayer->m_vQuads.size();
	pLayer->BrushPlace(&Brush, vec2(32, 32), Map()->m_vSelectedLayers.front());
	Map()->DeselectQuads();
	for(size_t i = 0; i < Brush.m_vQuads.size(); ++i)
		Map()->m_vSelectedQuads.push_back(First + (int)i);
}

void CEditor::HandleStudioShortcuts()
{
	if(m_Dialog != DIALOG_NONE || CLineInput::GetActiveInput() || Ui()->IsPopupOpen() || !Ui()->CheckActiveItem(nullptr) || m_ShowPicker || m_DrawingTools.IsDrawing())
		return;
	if(Input()->ModifierIsPressed())
	{
		if(Input()->KeyPress(KEY_K))
			m_Prompt.SetActive();
		else if(Input()->KeyPress(KEY_D) && !Input()->ShiftIsPressed())
			DuplicateSelectedQuads();
		else if(Input()->KeyPress(KEY_C) && !Input()->ShiftIsPressed() && m_DrawingTools.HasSelection(this))
			m_DrawingTools.GrabSelection(this, false);
		return;
	}
	if(Input()->AltIsPressed())
		return;
	if(Input()->KeyPress(KEY_0))
		FitGameLayer();
	if(Input()->KeyPress(KEY_MINUS))
		m_QuickActionZoomOut.Call();
	if(Input()->KeyPress(KEY_EQUALS))
		m_QuickActionZoomIn.Call();
	if(Input()->ShiftIsPressed())
	{
		if(Input()->KeyPress(KEY_3))
			m_QuickActionToggleGrid.Call();
		else if(Input()->KeyPress(KEY_I))
			m_QuickActionIsolateLayers.Call();
		else if(Input()->KeyPress(KEY_SLASH))
			OpenWorkspaceGuide();
		return;
	}
	using ETool = CEditorDrawingTools::ETool;
	if(Input()->KeyPress(KEY_Q))
		SelectQuadTool();
	if(Input()->KeyPress(KEY_H))
		m_DrawingTools.SetTool(ETool::PAN);
	if(Input()->KeyPress(KEY_B))
		m_DrawingTools.SetTool(ETool::NONE);
	if(!Map()->SelectedLayerType(0, LAYERTYPE_TILES))
		return;
	if(m_DrawingTools.HasSelection(this))
	{
		if(Input()->KeyPress(KEY_RETURN))
			m_DrawingTools.GrabSelection(this, false);
		else if(Input()->KeyPress(KEY_DELETE) || Input()->KeyPress(KEY_BACKSPACE))
			m_DrawingTools.GrabSelection(this, true);
	}
	if(Input()->KeyPress(KEY_J))
		m_QuickActionToolStamp.Call();
	constexpr std::pair<int, ETool> aKeys[] = {
		{KEY_E, ETool::ERASE}, {KEY_M, ETool::SELECT}, {KEY_G, ETool::BUCKET},
		{KEY_F, ETool::FILL}, {KEY_L, ETool::LINE}, {KEY_U, ETool::SHAPE},
		{KEY_I, ETool::PICK}, {KEY_V, ETool::FADE}};
	for(const auto &[Key, Tool] : aKeys)
		if(Input()->KeyPress(Key))
			m_DrawingTools.SetTool(Tool);
}

void CEditorDrawingTools::OnChooseTile()
{
	if(m_Tool == ETool::ERASE || m_Tool == ETool::PICK || m_Tool == ETool::SELECT || m_Tool == ETool::PAN)
		SetTool(ETool::NONE);
}

bool CEditorDrawingTools::HasSelection(const CEditor *pEditor) const
{
	const auto pLayer = m_Selection.m_pLayer.lock();
	return pLayer && pLayer == pEditor->Map()->SelectedLayer(0) &&
	       m_Selection.m_First.x >= 0 && m_Selection.m_First.y >= 0 &&
	       m_Selection.m_Last.x < pLayer->m_Width && m_Selection.m_Last.y < pLayer->m_Height;
}

void CEditorDrawingTools::GrabSelection(CEditor *pEditor, bool Erase)
{
	if(!HasSelection(pEditor))
		return;
	const auto pLayer = m_Selection.m_pLayer.lock();
	const ivec2 Start = m_Selection.m_First;
	const ivec2 End = m_Selection.m_Last;
	const int Width = End.x - Start.x + 1;
	const int Height = End.y - Start.y + 1;
	if((int64_t)Width * Height > MAX_CELLS)
	{
		pEditor->ShowFileDialogError("%s", Localize("The drawing is too large. Split it into smaller strokes.", "Editor"));
		return;
	}

	if(Erase)
	{
		if(pLayer->m_Readonly)
			return;
		const std::pair<int, std::shared_ptr<CLayer>> Target{pEditor->Map()->m_vSelectedLayers.front(), pLayer};
		m_Drag.m_Tool = ETool::ERASE;
		m_Drag.m_Start = Start;
		m_Drag.m_Current = End;
		m_Drag.m_vPreviewCells.clear();
		BuildFillCells(m_Drag.m_vPreviewCells);
		if(SubmitCells(pEditor, &Target, 1, m_Drag.m_vPreviewCells))
			RecordDrawing(pEditor, Localize("Erase selection", "Editor"));
	}
	else
	{
		const CUIRect Region{Start.x * 32.0f, Start.y * 32.0f, Width * 32.0f, Height * 32.0f};
		pEditor->m_pBrush->Clear();
		pLayer->BrushGrab(pEditor->m_pBrush.get(), Region);
	}
	SetTool(ETool::NONE);
}

void CEditorDrawingTools::HandleSelection(CEditor *pEditor, const std::shared_ptr<CLayerTiles> &pLayer, ivec2 Tile, bool Quick)
{
	CUi *pUi = pEditor->Ui();
	if(!m_Drawing)
	{
		if(!pUi->CheckActiveItem(nullptr) || (!Quick && !pUi->MouseButtonClicked(0)))
			return;
		if(Tile.x < 0 || Tile.y < 0 || Tile.x >= pLayer->m_Width || Tile.y >= pLayer->m_Height)
			return;
		m_Selection = {};
		m_Drag.m_Start = m_Drag.m_Current = Tile;
		m_Drag.m_Tool = ETool::SELECT;
		m_Drawing = true;
		m_RightGrab = Quick;
		pUi->SetActiveItem(this);
	}

	m_Drag.m_Current = ivec2(std::clamp(Tile.x, 0, pLayer->m_Width - 1), std::clamp(Tile.y, 0, pLayer->m_Height - 1));
	if(pUi->MouseButton(m_RightGrab ? 1 : 0))
		return;

	m_Selection.m_First = ivec2(std::min(m_Drag.m_Start.x, m_Drag.m_Current.x), std::min(m_Drag.m_Start.y, m_Drag.m_Current.y));
	m_Selection.m_Last = ivec2(std::max(m_Drag.m_Start.x, m_Drag.m_Current.x), std::max(m_Drag.m_Start.y, m_Drag.m_Current.y));
	m_Selection.m_pLayer = pLayer;
	pUi->SetActiveItem(nullptr);
	const bool Grab = m_RightGrab;
	CancelDrawing();
	if(Grab)
		GrabSelection(pEditor, false);
}

void CEditorDrawingTools::HandleBucket(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers, ivec2 Tile)
{
	if(!pEditor->Ui()->MouseButtonClicked(0) || !pEditor->Ui()->CheckActiveItem(nullptr))
		return;
	if(pEditor->m_pBrush->IsEmpty())
	{
		str_copy(pEditor->m_aTooltip, Localize("Choose a tile before filling.", "Editor"));
		return;
	}
	const auto &Layer = static_cast<const CLayerTiles &>(*pEditLayers[0].second);
	m_Drag.m_Tool = ETool::BUCKET;
	m_Drag.m_Start = Tile;
	const bool All = pEditor->Input()->ShiftIsPressed();
	if(!EditorTileRegion::Collect(Layer.m_Width, Layer.m_Height, Tile, All, MAX_CELLS / NumEditLayers, [&](int X, int Y) { return Layer.GetTile(X, Y).m_Index; }, m_Drag.m_vPreviewCells))
	{
		pEditor->ShowFileDialogError("%s", Localize("The drawing is too large. Split it into smaller strokes.", "Editor"));
		return;
	}
	if(SubmitCells(pEditor, pEditLayers, NumEditLayers, m_Drag.m_vPreviewCells))
		RecordDrawing(pEditor, All ? Localize("Replace matching tiles", "Editor") : ToolName(ETool::BUCKET));
	m_Drag.m_vPreviewCells.clear();
}

void CEditorDrawingTools::RenderSelection(CEditor *pEditor) const
{
	const bool Selecting = m_Drawing && m_Drag.m_Tool == ETool::SELECT;
	if(!Selecting && !HasSelection(pEditor))
		return;
	const auto pGroup = pEditor->Map()->SelectedGroup();
	if(!pGroup)
		return;
	const ivec2 Start = Selecting ? m_Drag.m_Start : m_Selection.m_First;
	const ivec2 End = Selecting ? m_Drag.m_Current : m_Selection.m_Last;
	const CUIRect Rect{
		std::min(Start.x, End.x) * 32.0f, std::min(Start.y, End.y) * 32.0f,
		(std::abs(End.x - Start.x) + 1) * 32.0f, (std::abs(End.y - Start.y) + 1) * 32.0f};
	pGroup->MapScreen();
	Rect.Draw(Accent().WithAlpha(0.27f), IGraphics::CORNER_NONE, 0.0f);
	Rect.DrawOutline(Accent());
}
