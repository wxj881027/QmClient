#ifndef GAME_EDITOR_DRAWING_TOOLS_H
#define GAME_EDITOR_DRAWING_TOOLS_H

#include "tile_region.h"
#include "tile_stamp.h"

#include <base/vmath.h>

#include <game/client/ui_rect.h>
#include <game/client/ui_scrollregion.h>

#include <memory>
#include <utility>
#include <vector>

class CEditor;
class CLayer;
class CLayerTiles;

class CEditorDrawingTools
{
public:
	enum class ETool
	{
		NONE,
		FILL,
		SHAPE,
		LINE,
		FADE,
		STAMP,
		ERASE,
		SELECT,
		PICK,
		BUCKET,
		PAN,
		MIRROR_BRUSH,
	};

	enum class EShape
	{
		RECT,
		ELLIPSE,
		TRIANGLE,
		NGON,
	};

	enum class ELineMode
	{
		STRAIGHT,
		SHARP,
		SMOOTH,
	};

	enum class ESymmetry
	{
		OFF,
		X,
		Y,
		XY,
	};

	CEditorDrawingTools();

	[[nodiscard]] bool HasActiveTool() const { return m_Tool != ETool::NONE; }
	[[nodiscard]] bool IsDrawing() const { return m_Drawing; }
	void CancelDrawing();
	void Reset();

	void RenderPalette(CEditor *pEditor, CUIRect View);
	static void DrawGlyph(CEditor *pEditor, const CUIRect &Rect, ETool Tool, ColorRGBA Color);
	void RenderSymmetry(CEditor *pEditor, CUIRect Panel);
	void RenderContext(CEditor *pEditor, CUIRect Panel);
	float OptionsHeight() const;
	void RenderPanel(CEditor *pEditor, CUIRect Panel);
	void SetTool(ETool Tool);
	ETool Tool() const { return m_Tool; }
	const char *ToolName() const;
	bool IsValidTileForLayer(CEditor *pEditor, const std::shared_ptr<CLayerTiles> &pLayer, int Index) const;
	void OnChooseTile();
	bool CancelTool();
	void GrabSelection(CEditor *pEditor, bool Erase);
	bool HasSelection(const CEditor *pEditor) const;
	bool HandleMapEditorInput(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers, bool Inside);
	bool HandleWheelInput(CEditor *pEditor, CUIRect View);
	bool WantsQuickFill(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers) const;
	void RenderPreview(CEditor *pEditor);
	void RenderSelection(CEditor *pEditor) const;

private:
	static constexpr int64_t MAX_CELLS = 1024 * 1024;
	using SCell = EditorTileRegion::SCell;

	struct SSelection
	{
		std::weak_ptr<CLayerTiles> m_pLayer;
		ivec2 m_First{};
		ivec2 m_Last{};
	};

	SSelection m_Selection;
	bool m_RightGrab = false;
	bool m_AltGrab = false;

	struct SDragState
	{
		ivec2 m_Start;
		ivec2 m_Current;
		ivec2 m_Size;
		ETool m_Tool;
		std::vector<ivec2> m_vPath;
		std::vector<SCell> m_vPreviewCells;
		bool m_PreviewCellsClipped;
	};

	ETool m_Tool;
	EShape m_Shape;
	ELineMode m_LineMode;
	ESymmetry m_Symmetry;
	bool m_MirrorAtStart = false;

	bool m_ShapeOutline;
	int m_ShapeThickness;
	int m_ShapeNgonSides;
	int m_LineThickness;
	int m_FadeAngle;
	int m_FadeStart;
	int m_FadeEnd;
	int m_FadeSoftness;
	int m_FadeRandomness;
	bool m_FadeAir;

	CEditorTileStamp::SSettings m_StampSettings;
	CEditorTileStamp m_Stamp;
	CScrollRegion m_PanelScroll;
	bool m_Drawing;
	SDragState m_Drag;

	const char *ToolName(ETool Tool) const;
	const char *ActionName() const;
	bool IsTileToolTarget(const CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers) const;

	void BeginDrag(CEditor *pEditor, int TileX, int TileY, ETool Tool);
	void UpdateDrag(CEditor *pEditor, int TileX, int TileY);
	void FinishDrag(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers);
	void RebuildPreview(CEditor *pEditor, bool Commit);
	void HandleStamp(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers, ivec2 Center, const float (&aPoints)[4]);
	void RecordDrawing(CEditor *pEditor, const char *pActionName);

	void HandleBucket(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers, ivec2 Tile);
	void HandleSelection(CEditor *pEditor, const std::shared_ptr<CLayerTiles> &pLayer, ivec2 Tile, bool Quick);
	void BuildFillCells(std::vector<SCell> &vCells) const;
	void BuildShapeCells(std::vector<SCell> &vCells) const;
	void BuildLineCells(std::vector<SCell> &vCells) const;
	void BuildFadeCells(std::vector<SCell> &vCells) const;

	void AddCell(std::vector<SCell> &vCells, int x, int y) const;
	void AddThickCell(std::vector<SCell> &vCells, int x, int y, int Thickness) const;
	void AddLine(std::vector<SCell> &vCells, ivec2 From, ivec2 To, int Thickness) const;
	void ApplySymmetry(std::vector<SCell> &vCells) const;
	void SortUniqueCells(std::vector<SCell> &vCells) const;

	std::shared_ptr<CLayerTiles> MakeTileBrush(CEditor *pEditor, const std::shared_ptr<CLayerTiles> &pTargetLayer, int BrushTileX, int BrushTileY, bool Empty, bool *pSourceAir = nullptr) const;
	void StampCell(CEditor *pEditor, const std::shared_ptr<CLayerTiles> &pLayer, int x, int y, bool Empty) const;
	bool SubmitCells(CEditor *pEditor, const std::pair<int, std::shared_ptr<CLayer>> *pEditLayers, size_t NumEditLayers, const std::vector<SCell> &vCells);

	void RenderStampSample(CEditor *pEditor, CUIRect Rect);
};

#endif
