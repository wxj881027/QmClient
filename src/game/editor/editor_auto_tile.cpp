#include "auto_tile_editor.h"
#include "auto_tile_layer.h"
#include "editor.h"
#include "editor_workspace.h"
#include "mapitems/image.h"

#include <base/str.h>

#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <string>

using namespace EditorWorkspace;

namespace EditorAutoTile
{
	static_assert(TERRAIN_TILES.size() == std::size(AUTOMAP_REFERENCE_NAMES));

	struct SDialog
	{
		std::weak_ptr<CLayerTiles> m_pSource;
		std::weak_ptr<CEditorImage> m_pImage;
		IGraphics::CTextureHandle m_Texture;
		SAuthoring m_Edit;
		std::optional<SPlan> m_Preview;
		bool m_Game = false;
		bool m_Follow = false;
		bool m_ShowMap = false;
		bool m_PickingImage = false;
		bool m_RulesTab = false;
		int m_ImagePage = 0;
		int m_X = 0;
		int m_Y = 0;
		std::string m_Message;

		void Changed()
		{
			m_Preview.reset();
			m_Message.clear();
		}

		void SelectImage(const std::shared_ptr<CEditorImage> &pImage)
		{
			if(pImage && Ready(*pImage) && (pImage != m_pImage.lock() || pImage->m_Texture.Id() != m_Texture.Id() || pImage->m_Texture.Generation() != m_Texture.Generation()))
			{
				m_pImage = pImage;
				m_Texture = pImage->m_Texture;
				m_Edit.SelectImage(m_Game, (int)pImage->m_Width, (int)pImage->m_Height);
				Changed();
			}
			m_PickingImage = false;
		}

		const SPlan *Plan()
		{
			if(!m_Preview)
				m_Preview = Compile(m_Edit.Recipe(), m_Game);
			return m_Preview ? &*m_Preview : nullptr;
		}
	};

	static bool ImportImage(const char *pFilename, int StorageType, void *pUser)
	{
		auto *pEditor = static_cast<CEditor *>(pUser);
		if(!pEditor->m_pAutoTileDialog)
			return false;
		const auto pSource = pEditor->m_pAutoTileDialog->m_pSource.lock();
		if(!CEditor::AddImage(pFilename, StorageType, pEditor))
			return false;
		if(CanUse(*pEditor->Map(), pSource))
		{
			pEditor->m_pAutoTileDialog->SelectImage(pEditor->Map()->SelectedImage());
			pEditor->OpenAutoTile();
		}
		return true;
	}

	static bool Button(CEditor &Editor, const void *pId, CUIRect Rect, const char *pLabel, int Checked = 0, const char *pHint = nullptr)
	{
		return Editor.DoButton_Editor(pId, pLabel, Checked, &Rect, BUTTONFLAG_LEFT, pHint ? pHint : pLabel) && Checked >= 0;
	}

	static void Frame(CEditor &Editor, CUIRect Rect, bool Selected, bool Hover)
	{
		DrawRoundedSurface(Editor.Ui(), Rect, Selected ? Accent().WithAlpha(0.13f) : Hover ? Style::HOVER :
												     Style::FIELD,
			Selected ? Accent() : Style::DIVIDER, Style::RADIUS, Selected ? 1.0f : 0.5f);
	}

	static CUIRect Fit(CUIRect Area, float Aspect)
	{
		const float Width = std::min(Area.w, Area.h * Aspect);
		const float Height = Width / Aspect;
		return {Area.Center().x - Width / 2, Area.Center().y - Height / 2, Width, Height};
	}

	static void Subset(IGraphics &Graphics, const CEditorImage &Image, const SGrid &Grid, int Column, int RowIndex, int Columns, int Rows, CUIRect Rect)
	{
		const auto Uv = [](int Index, int Count, size_t Size) {
			return (float)((uint64_t)Index * Size / Count) / (float)Size;
		};
		Graphics.QuadsSetSubset(Uv(Column, Grid.m_Columns, Image.m_Width), Uv(RowIndex, Grid.m_Rows, Image.m_Height),
			Uv(Column + Columns, Grid.m_Columns, Image.m_Width), Uv(RowIndex + Rows, Grid.m_Rows, Image.m_Height));
		IGraphics::CQuadItem Quad(Rect.x, Rect.y, Rect.w, Rect.h);
		Graphics.QuadsDrawTL(&Quad, 1);
	}

	static void Tile(CEditor &Editor, const CEditorImage &Image, const SGrid &Grid, int Cell, CUIRect Rect)
	{
		if(!Grid.Contains(Cell))
			return;
		auto &Graphics = *Editor.Graphics();
		Graphics.TextureSet(Image.m_Texture);
		Graphics.QuadsBegin();
		Subset(Graphics, Image, Grid, Cell % Grid.m_Columns, Cell / Grid.m_Columns, 1, 1, Rect);
		Graphics.QuadsEnd();
	}

	static void Pages(CEditor &Editor, CUIRect Area, int Count, int &Page)
	{
		static int s_Prev, s_Next;
		CUIRect Prev, Next;
		Area.VSplitLeft(Area.h, &Prev, &Area);
		Area.VSplitRight(Area.h, &Area, &Next);
		if(Button(Editor, &s_Prev, Prev, "<", Page > 0 ? 0 : -1))
			--Page;
		if(Button(Editor, &s_Next, Next, ">", Page + 1 < Count ? 0 : -1))
			++Page;
		char aPage[24];
		str_format(aPage, sizeof(aPage), "%d / %d", Page + 1, Count);
		Editor.Ui()->DoLabel(&Area, aPage, ui_token::font::SMALL, TEXTALIGN_MC);
	}

	static void RenderImages(CEditor &Editor, SDialog &State, CUIRect Area)
	{
		const auto &vpImages = Editor.Map()->m_vpImages;
		constexpr int IMAGES_PER_PAGE = 12;
		const int Count = std::max(1, ((int)vpImages.size() + IMAGES_PER_PAGE - 1) / IMAGES_PER_PAGE);
		State.m_ImagePage = std::clamp(State.m_ImagePage, 0, Count - 1);
		CUIRect Foot;
		Area.HSplitBottom(ROW, &Area, &Foot);
		Pages(Editor, Foot, Count, State.m_ImagePage);
		const float Height = Area.h / 4 - GAP;
		const auto pCurrent = State.m_pImage.lock();
		static int s_aImages[IMAGES_PER_PAGE];
		for(int i = 0; i < IMAGES_PER_PAGE; ++i)
		{
			const size_t Index = (size_t)State.m_ImagePage * IMAGES_PER_PAGE + i;
			if(Index >= vpImages.size())
				break;
			const auto &pImage = vpImages[Index];
			const CUIRect Box = Column({Area.x, Area.y + i / 3 * (Height + GAP), Area.w, Height}, i % 3, 3);
			Frame(Editor, Box, pImage == pCurrent, Editor.Ui()->MouseHovered(&Box));
			CUIRect Preview, Caption;
			Box.Margin(GAP, &Preview);
			Preview.HSplitBottom(ROW, &Preview, &Caption);
			Label(&Editor, Caption, pImage->m_aName);
			if(!Ready(*pImage))
				continue;
			Tile(Editor, *pImage, {1, 1, false}, 0, Fit(Preview, (float)pImage->m_Width / pImage->m_Height));
			if(Editor.DoButtonLogic(&s_aImages[i], 0, &Box, BUTTONFLAG_LEFT, pImage->m_aName))
				State.SelectImage(pImage);
		}
	}

	static void RenderPicker(CEditor &Editor, SDialog &State, const CEditorImage &Image, CUIRect Area)
	{
		auto &Edit = State.m_Edit;
		const auto &Grid = Edit.Recipe().m_Grid;
		const SPage Page = SPage::For(Grid, Edit.m_Page);
		CUIRect Foot;
		Area.HSplitBottom(TAB, &Area, &Foot);
		Area.HSplitBottom(GAP, &Area, nullptr);
		Area.Draw(Style::CANVAS, IGraphics::CORNER_ALL, Style::RADIUS);
		const CUIRect Board = Fit(Area, (float)Page.m_Width / Page.m_Height);
		const float Step = Board.w / Page.m_Width;
		auto &Graphics = *Editor.Graphics();
		Graphics.TextureSet(Image.m_Texture);
		Graphics.QuadsBegin();
		Subset(Graphics, Image, Grid, Page.m_Column, Page.m_Row, Page.m_Width, Page.m_Height, Board);
		Graphics.QuadsEnd();

		for(int i = 1; i < Page.m_Width; ++i)
			CUIRect{Board.x + i * Step, Board.y, 0.5f, Board.h}.Draw(Style::SECONDARY.WithAlpha(0.42f), IGraphics::CORNER_NONE, 0);
		for(int i = 1; i < Page.m_Height; ++i)
			CUIRect{Board.x, Board.y + i * Step, Board.w, 0.5f}.Draw(Style::SECONDARY.WithAlpha(0.42f), IGraphics::CORNER_NONE, 0);

		const auto Highlight = [&](int Cell, bool Hover, int Size) {
			if(!Grid.Contains(Cell))
				return;
			const int X = Cell % Grid.m_Columns - Page.m_Column;
			const int Y = Cell / Grid.m_Columns - Page.m_Row;
			if(X < 0 || Y < 0 || X >= Page.m_Width || Y >= Page.m_Height)
				return;
			const CUIRect Rect{Board.x + X * Step, Board.y + Y * Step, std::min(Page.m_Width - X, Size) * Step, std::min(Page.m_Height - Y, Size) * Step};
			DrawRoundedSurface(Editor.Ui(), Rect, Hover ? Style::PRIMARY.WithAlpha(0.12f) : Accent().WithAlpha(0.12f), Hover ? Style::PRIMARY : Accent(), 0.0f, Hover ? 1.0f : 1.6f);
		};
		const vec2 Mouse = Editor.Ui()->MousePos();
		const int Hovered = Editor.Ui()->MouseHovered(&Board) ? Page.Hit(Grid, (Mouse.x - Board.x) / Board.w, (Mouse.y - Board.y) / Board.h) : EMPTY;
		Highlight(Edit.Cell(), false, 1);
		Highlight(Hovered, true, Edit.m_Block ? 3 : 1);
		static int s_Atlas;
		if(Editor.DoButtonLogic(&s_Atlas, 0, &Board, BUTTONFLAG_LEFT, Localize("Pick a tile for the highlighted slot.", "Editor")) && Hovered != EMPTY)
		{
			if(Edit.Assign(Hovered))
				State.Changed();
			else
				State.m_Message = Localize("Pick the top left of a complete 3 × 3 block.", "Editor");
		}
		if(Page.m_Count > 1)
		{
			CUIRect Pager;
			Foot.VSplitRight(std::min(6 * ROW, Foot.w * 0.5f), &Foot, &Pager);
			Pages(Editor, Pager, Page.m_Count, Edit.m_Page);
		}
		const int Focus = Hovered == EMPTY ? Edit.Cell() : Hovered;
		if(Focus != EMPTY)
		{
			CUIRect Icon;
			Foot.VSplitLeft(Foot.h, &Icon, &Foot);
			Foot.VSplitLeft(GAP, nullptr, &Foot);
			Tile(Editor, Image, Grid, Focus, Icon);
			char aInfo[80];
			const int Width = (int)Image.m_Width;
			const int Height = (int)Image.m_Height;
			const int Packed = PackedSize(Grid, Width, Height) / 16;
			if(Packed > 0)
				str_format(aInfo, sizeof(aInfo), "#%d   ·   %d × %d → %d × %d px", Focus, Width / Grid.m_Columns, Height / Grid.m_Rows, Packed, Packed);
			else
				str_format(aInfo, sizeof(aInfo), "#%d   ·   %d × %d px", Focus, Width / Grid.m_Columns, Height / Grid.m_Rows);
			Label(&Editor, Foot, aInfo, false, true);
		}
		else
			Label(&Editor, Foot, Localize("Pick a tile for the highlighted slot.", "Editor"), false, true);
	}

	static int Number(CEditor &Editor, CUIRect Area, int &Value, int Min, int Max, const char *pLabel)
	{
		return Editor.UiDoValueSelector(&Value, &Area, pLabel, Value, Min, Max, 1, 3.0f,
				     Localize("Drag to adjust. Double click or right click to type a number.", "Editor"))
			.m_Value;
	}

	static void RenderInput(CEditor &Editor, SDialog &State, const CEditorImage &Image, CUIRect Area)
	{
		auto &Edit = State.m_Edit;
		const CUIRect Modes = Row(Area, TAB);
		const char *apModes[] = {"16 × 16", Localize("Slice grid", "Editor"), Localize("Repeat image", "Editor")};
		static int s_aModes[SAuthoring::NUM_MODES];
		for(int i = 0; i < SAuthoring::NUM_MODES; ++i)
		{
			const bool Available = i != SAuthoring::ATLAS || SGrid{}.Fits((int)Image.m_Width, (int)Image.m_Height);
			if(Button(Editor, &s_aModes[i], Column(Modes, i, SAuthoring::NUM_MODES), apModes[i], Available ? Edit.m_Mode == i : -1))
			{
				Edit.SelectMode(i);
				State.Changed();
			}
		}
		CUIRect Size = Row(Area, ROW, INSET);
		if(Edit.m_Mode == SAuthoring::GRID)
		{
			auto &Grid = Edit.Recipe().m_Grid;
			const int Columns = Number(Editor, Column(Size, 0, 2), Grid.m_Columns, 1, std::min(MAX_GRID, (int)Image.m_Width), Localize("Columns", "Editor"));
			const int Rows = Number(Editor, Column(Size, 1, 2), Grid.m_Rows, 1, std::min(MAX_GRID, (int)Image.m_Height), Localize("Rows", "Editor"));
			if(Grid.m_Columns != Columns || Grid.m_Rows != Rows)
			{
				Edit.SetGrid(Columns, Rows);
				State.Changed();
			}
		}
		else
			Label(&Editor, Size, Edit.m_Mode == SAuthoring::ATLAS ? Localize("Tile 0 is reserved for empty space.", "Editor") : Localize("Repeat the entire image on each matching tile.", "Editor"), false, true);
		RenderPicker(Editor, State, Image, Area);
	}

	static void RenderTerrain(CEditor &Editor, SDialog &State, CUIRect &Area)
	{
		if(!State.m_Game)
		{
			Label(&Editor, Row(Area, ROW, INSET), Localize("Outline · All non-empty tiles connect.", "Editor"), true);
			return;
		}
		constexpr int aOrder[] = {1, 3, 4, 2, 5, 6, 7, 8, 9};
		static int s_aTerrain[std::size(aOrder)];
		const auto *pPlan = State.Plan();
		for(int Y = 0; Y < 3; ++Y)
		{
			const CUIRect Line = Row(Area);
			for(int X = 0; X < 3; ++X)
			{
				const int Index = Y * 3 + X;
				const int Type = aOrder[Index];
				const CUIRect Box = Column(Line, X, 3);
				if(Button(Editor, &s_aTerrain[Index], Box, Localize(AUTOMAP_REFERENCE_NAMES[Type], "Editor"), State.m_Edit.m_Terrain == Type))
				{
					State.m_Edit.m_Terrain = Type;
					State.m_Message.clear();
				}
				if(pPlan && pPlan->m_aTerrain[TERRAIN_TILES[Type]])
					CUIRect{Box.x + GAP, Box.Center().y - GAP / 2, GAP, GAP}.Draw(Accent(), IGraphics::CORNER_ALL, GAP / 2);
			}
		}
		Area.HSplitTop(GAP, nullptr, &Area);
	}

	static CUIRect SlotRect(CUIRect Area, int Slot, int Count)
	{
		const float Size = (Area.w - (Count - 1) * GAP) / Count;
		return {Area.x + Slot % Count * (Size + GAP), Area.y + Slot / Count * (Size + GAP), Size, Size};
	}

	static void RenderSlots(CEditor &Editor, SDialog &State, const CEditorImage &Image, CUIRect Area)
	{
		auto &Edit = State.m_Edit;
		auto &Pattern = Edit.Pattern();
		const auto &Grid = Edit.Recipe().m_Grid;
		const float Side = std::min(Area.h, Area.w * 0.33f);
		CUIRect Main, Inner, Actions;
		Area.VSplitLeft(Side, &Main, &Area);
		Main.h = Main.w;
		Area.VSplitLeft(INSET, nullptr, &Area);
		Area.VSplitLeft((Side * 2 - GAP) / 3, &Inner, &Actions);
		Actions.VSplitLeft(INSET, nullptr, &Actions);
		CUIRect Caption;
		Inner.HSplitBottom(Side - Inner.w - GAP, &Inner, &Caption);
		Label(&Editor, Caption, Localize("Inner corners", "Editor"), false, true);

		constexpr const char *apSymbols[] = {"↖", "↑", "↗", "←", "●", "→", "↙", "↓", "↘", "↖", "↗", "↙", "↘"};
		static_assert(std::size(apSymbols) == NUM_SLOTS);
		static int s_aSlots[NUM_SLOTS];
		for(int i = 0; i < NUM_SLOTS; ++i)
		{
			const CUIRect Rect = i < INNER_TOP_LEFT ? SlotRect(Main, i, 3) : SlotRect(Inner, i - INNER_TOP_LEFT, 2);
			const bool Selected = Edit.m_Slot == i && !Edit.m_Block;
			Frame(Editor, Rect, Selected, Editor.Ui()->MouseHovered(&Rect));
			int &Cell = Pattern.m_aSlots[i];
			if(Cell != EMPTY)
			{
				CUIRect Icon;
				Rect.Margin(GAP / 2, &Icon);
				Tile(Editor, Image, Grid, Cell, Icon);
			}
			else
			{
				SLabelProperties Props;
				Props.SetColor(Selected ? Accent() : Style::SECONDARY);
				Editor.Ui()->DoLabel(&Rect, apSymbols[i], ui_token::font::BODY, TEXTALIGN_MC, Props);
			}
			const int Click = Editor.DoButtonLogic(&s_aSlots[i], 0, &Rect, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Select a slot, then pick a tile. Right click to clear.", "Editor"));
			if(Click)
			{
				Edit.m_Slot = i;
				Edit.m_Block = false;
				State.m_Message.clear();
				if(Click == 2)
				{
					Cell = EMPTY;
					State.Changed();
				}
			}
		}

		const char *pGroup = Edit.m_Slot == CENTER         ? Localize("Fill tile", "Editor") :
				     Edit.m_Slot >= INNER_TOP_LEFT ? Localize("Inner corners", "Editor") :
				     Edit.m_Slot % 2               ? Localize("Edge", "Editor") :
								     Localize("Outer corners", "Editor");
		Label(&Editor, Row(Actions), pGroup, true);
		static int s_Block, s_Clear;
		const bool CanBlock = Grid.m_Columns >= 3 && Grid.m_Rows >= 3;
		if(Button(Editor, &s_Block, Row(Actions), Localize("Pick 3 × 3", "Editor"), CanBlock ? (int)Edit.m_Block : -1, Localize("Click the top left tile to assign all nine slots.", "Editor")))
		{
			Edit.m_Block = !Edit.m_Block;
			State.m_Message.clear();
		}
		if(Button(Editor, &s_Clear, Row(Actions), Localize("Clear slot", "Editor"), Edit.Cell() == EMPTY ? -1 : 0))
		{
			Edit.Cell() = EMPTY;
			Edit.m_Block = false;
			State.Changed();
		}
		if(Actions.h >= ROW && Edit.Cell() >= 0)
		{
			char aCell[32];
			str_format(aCell, sizeof(aCell), "#%d", Edit.Cell());
			Label(&Editor, Row(Actions), aCell, false, true);
		}
	}

	static void RenderRule(CEditor &Editor, SDialog &State, const CEditorImage &Image, CUIRect Area)
	{
		auto &Edit = State.m_Edit;
		static int s_aRule[MAX_RULES], s_aNeighbors[9], s_Clear;
		const CUIRect Numbers = Row(Area, ROW, INSET);
		for(int i = 0; i < MAX_RULES; ++i)
		{
			const CUIRect Box = Column(Numbers, i, MAX_RULES);
			char aIndex[8];
			str_format(aIndex, sizeof(aIndex), "%d", i + 1);
			if(Button(Editor, &s_aRule[i], Box, aIndex, Edit.m_Rule == i))
			{
				Edit.m_Rule = i;
				State.m_Message.clear();
			}
			if(Edit.Pattern().m_aRules[i].m_Cell != EMPTY)
				CUIRect{Box.x + GAP, Box.y + Box.h - 2.0f, Box.w - GAP * 2, 1.0f}.Draw(Accent(), IGraphics::CORNER_NONE, 0);
		}
		auto &Rule = Edit.Rule();
		CUIRect Mask;
		Area.VSplitLeft(std::min(Area.h, Area.w * 0.4f), &Mask, &Area);
		Area.VSplitLeft(INSET, nullptr, &Area);
		for(int i = 0; i < 9; ++i)
		{
			const CUIRect Box = SlotRect(Mask, i, 3);
			if(i == CENTER)
			{
				Frame(Editor, Box, true, false);
				CUIRect Icon;
				Box.Margin(GAP / 2, &Icon);
				Tile(Editor, Image, Edit.Recipe().m_Grid, Rule.m_Cell, Icon);
				continue;
			}
			const int Bit = NeighborBit(i);
			const bool Same = (Rule.m_Same & Bit) != 0;
			const bool Different = (Rule.m_Different & Bit) != 0;
			if(Button(Editor, &s_aNeighbors[i], Box, Same ? "+" : Different ? "×" :
											  "·",
				   Same, Localize("Cycle through same terrain, different or empty, and any.", "Editor")))
			{
				Rule.Cycle(i);
				State.Changed();
			}
		}
		const float H = std::min(ROW, (Area.h - ROW - 2 * GAP) / 2);
		Label(&Editor, Row(Area, H, 0), Localize("+ Same    × Other or empty    · Any", "Editor"));
		Label(&Editor, Row(Area, H, GAP), Localize("First matching rule wins.", "Editor"), false, true);
		if(Button(Editor, &s_Clear, Row(Area), Localize("Clear rule", "Editor")))
		{
			Rule = {};
			State.Changed();
		}
	}

	static void RenderPreview(CEditor &Editor, SDialog &State, const CLayerTiles &Source, const CEditorImage &Image, CUIRect Area)
	{
		const CUIRect Bar = Row(Area);
		static int s_Example, s_Map;
		const CUIRect Tabs = Column(Bar, 0, 2);
		if(Button(Editor, &s_Example, Column(Tabs, 0, 2), Localize("Example", "Editor"), !State.m_ShowMap))
			State.m_ShowMap = false;
		if(Button(Editor, &s_Map, Column(Tabs, 1, 2), Localize("Map preview", "Editor"), State.m_ShowMap))
			State.m_ShowMap = true;
		const CUIRect Position = Column(Bar, 1, 2);
		if(State.m_ShowMap)
		{
			State.m_X = Number(Editor, Column(Position, 0, 2), State.m_X, 0, Source.m_Width - 1, "X");
			State.m_Y = Number(Editor, Column(Position, 1, 2), State.m_Y, 0, Source.m_Height - 1, "Y");
		}
		else
			Label(&Editor, Position, Localize("Live preview", "Editor"), false, true);

		Area.Draw(Style::CANVAS, IGraphics::CORNER_ALL, Style::RADIUS);
		const auto *pPlan = State.Plan();
		if(!pPlan)
			return;
		const auto &Edit = State.m_Edit;
		const auto &Grid = State.m_Edit.Recipe().m_Grid;
		const auto Sample = [&](int X, int Y) -> uint8_t {
			if(X < 0 || Y < 0 || X >= 13 || Y >= 6)
				return 0;
			const bool Filled = (X <= 7 && (Y >= 2 || X <= 3) && (X != 2 || Y != 3)) || (X >= 9 && (Y == 1 || (Y >= 3 && X <= 11)));
			return Filled ? (uint8_t)(State.m_Game ? TERRAIN_TILES[Edit.m_Terrain] : 1) : 0;
		};
		const STiles Tiles{Source.m_pTiles, Source.m_Width, Source.m_Height};
		const int Columns = State.m_ShowMap ? 25 : 13;
		const int Rows = State.m_ShowMap ? 11 : 6;
		Area.Margin(GAP, &Area);
		const float Step = std::min(Area.w / Columns, Area.h / Rows);
		const vec2 Origin = Area.Center() - vec2(Step * Columns, Step * Rows) * 0.5f;
		auto &Graphics = *Editor.Graphics();
		Graphics.TextureSet(Image.m_Texture);
		Graphics.QuadsBegin();
		bool Any = false;
		for(int Y = 0; Y < Rows; ++Y)
			for(int X = 0; X < Columns; ++X)
			{
				const int Index = State.m_ShowMap ? pPlan->At(Tiles, X + State.m_X - Columns / 2, Y + State.m_Y - Rows / 2) : pPlan->Resolve(X, Y, Sample);
				if(Index == 0)
					continue;
				Any = true;
				const int Cell = pPlan->m_aCells[Index];
				Subset(Graphics, Image, Grid, Cell % Grid.m_Columns, Cell / Grid.m_Columns, 1, 1, {Origin.x + X * Step, Origin.y + Y * Step, Step, Step});
			}
		Graphics.QuadsEnd();
		if(!Any)
		{
			Area.VMargin(INSET, &Area);
			Label(&Editor, Area, State.m_ShowMap ? Localize("No matches in this part of the map.", "Editor") : Localize("Pick a fill tile to start.", "Editor"), false, true);
		}
	}

	static void RenderRules(CEditor &Editor, SDialog &State, const CLayerTiles &Source, const CEditorImage &Image, CUIRect Area)
	{
		RenderTerrain(Editor, State, Area);
		static int s_Base, s_Custom;
		const CUIRect Tabs = Row(Area, TAB, INSET);
		if(Button(Editor, &s_Base, Column(Tabs, 0, 2), Localize("Edges and corners", "Editor"), !State.m_Edit.m_Custom))
			State.m_Edit.m_Custom = false;
		if(Button(Editor, &s_Custom, Column(Tabs, 1, 2), Localize("Custom rules", "Editor"), State.m_Edit.m_Custom))
		{
			State.m_Edit.m_Custom = true;
			State.m_Edit.m_Block = false;
		}
		const CUIRect Fields = Row(Area, std::min(8 * ROW, Area.h * 0.47f), INSET);
		if(State.m_Edit.m_Custom)
			RenderRule(Editor, State, Image, Fields);
		else
			RenderSlots(Editor, State, Image, Fields);
		RenderPreview(Editor, State, Source, Image, Area);
	}
}

void CEditor::AddAutoTileImage()
{
	m_FileBrowser.ShowFileDialog(IStorage::TYPE_ALL, CFileBrowser::EFileType::IMAGE, Localize("Add image", "Editor"), Localize("Add", "Editor"), "mapres", "", EditorAutoTile::ImportImage, this);
}

void CEditor::OpenAutoTile()
{
	const auto pSource = std::static_pointer_cast<CLayerTiles>(Map()->SelectedLayerType(0, LAYERTYPE_TILES));
	if(m_Mode != MODE_LAYERS || !EditorAutoTile::CanUse(*Map(), pSource))
		return;

	if(!m_pAutoTileDialog || m_pAutoTileDialog->m_pSource.lock() != pSource)
	{
		m_pAutoTileDialog = std::make_shared<EditorAutoTile::SDialog>();
		m_pAutoTileDialog->m_pSource = pSource;
		m_pAutoTileDialog->m_Game = pSource == Map()->m_pGameLayer;
	}
	auto &State = *m_pAutoTileDialog;
	State.m_PickingImage = false;
	State.m_RulesTab = false;
	State.m_Message.clear();
	const auto &vpImages = Map()->m_vpImages;
	if(vpImages.empty())
	{
		AddAutoTileImage();
		return;
	}
	if(std::find(vpImages.begin(), vpImages.end(), State.m_pImage.lock()) == vpImages.end())
	{
		State.m_pImage.reset();
		if(pSource->m_Image >= 0 && (size_t)pSource->m_Image < vpImages.size())
			State.SelectImage(vpImages[pSource->m_Image]);
		if(State.m_pImage.expired())
			State.SelectImage(Map()->SelectedImage());
		if(State.m_pImage.expired())
			State.SelectImage(vpImages.front());
	}
	else
		State.SelectImage(State.m_pImage.lock());
	const vec2 World = MapView()->GetWorldOffset();
	State.m_X = (int)std::clamp(World.x / 32, 0.0f, (float)(pSource->m_Width - 1));
	State.m_Y = (int)std::clamp(World.y / 32, 0.0f, (float)(pSource->m_Height - 1));

	const CUIRect Screen = *Ui()->Screen();
	const float Width = std::min(47 * ROW, Screen.w - 2 * INSET);
	const float Height = std::min(27 * ROW, Screen.h - 2 * INSET);
	auto Props = PopupProperties();
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = true;
	Ui()->DoPopupMenu(&m_AutoTilePopup, Screen.Center().x - Width / 2, Screen.Center().y - Height / 2, Width, Height, this, PopupAutoTile, Props);
}

CUi::EPopupMenuFunctionResult CEditor::PopupAutoTile(void *pContext, CUIRect View, bool Active)
{
	using namespace EditorAutoTile;
	auto &Editor = *static_cast<CEditor *>(pContext);
	if(!Editor.m_pAutoTileDialog)
		return CUi::POPUP_CLOSE_CURRENT;
	auto &State = *Editor.m_pAutoTileDialog;
	const auto pSource = State.m_pSource.lock();
	if(!CanUse(*Editor.Map(), pSource))
		return CUi::POPUP_CLOSE_CURRENT;
	const auto &vpImages = Editor.Map()->m_vpImages;
	const auto pImage = State.m_pImage.lock();
	const bool HasImage = pImage && Ready(*pImage) && std::find(vpImages.begin(), vpImages.end(), pImage) != vpImages.end();
	View.Margin(INSET, &View);
	CUIRect Header = Row(View, TAB, INSET);
	CUIRect Close, Presets;
	Header.VSplitRight(TAB, &Header, &Close);
	Header.VSplitRight(INSET, &Header, nullptr);
	Header.VSplitRight(std::min(13 * ROW, Header.w * 0.56f), &Header, &Presets);
	static int s_Close, s_Load, s_Save;
	if(Button(Editor, &s_Close, Close, "×", 0, Localize("Close", "Editor")))
		return CUi::POPUP_CLOSE_CURRENT;
	Label(&Editor, Header, Localize("Auto tile", "Editor"), true);
	if(Button(Editor, &s_Load, Column(Presets, 0, 2), Localize("Load rules", "Editor"), HasImage ? 0 : -1) && HasImage)
	{
		const auto Saved = LoadPreset(*Editor.Storage(), pImage->m_aName, State.m_Game);
		if(Saved && State.m_Edit.Restore(*Saved, (int)pImage->m_Width, (int)pImage->m_Height))
		{
			State.Changed();
			State.m_Message = Localize("Rules loaded for this image.", "Editor");
		}
		else
			State.m_Message = Localize("No compatible rules saved for this image.", "Editor");
	}
	const auto *pCurrentPlan = State.Plan();
	const bool CanSave = HasImage && !State.m_PickingImage && pCurrentPlan && pCurrentPlan->m_NumCells > 0;
	if(Button(Editor, &s_Save, Column(Presets, 1, 2), Localize("Save rules", "Editor"), CanSave ? 0 : -1,
		   Localize("Replace the local preset for this image and source type.", "Editor")) &&
		CanSave)
	{
		State.m_Message = SavePreset(*Editor.Storage(), pImage->m_aName, State.m_Game, State.m_Edit.Recipe()) ?
					  Localize("Rules saved on this computer.", "Editor") :
					  Localize("Could not save rules.", "Editor");
	}

	CUIRect Footer, Note;
	View.HSplitBottom(TAB, &View, &Footer);
	View.HSplitBottom(TAB + GAP, &View, &Note);
	static int s_ImageTab, s_RulesTab;
	CUIRect Left, Right;
	const bool Narrow = View.w < 31 * ROW;
	if(Narrow)
	{
		const CUIRect Tabs = Row(View, ROW, INSET);
		if(Button(Editor, &s_ImageTab, Column(Tabs, 0, 2), Localize("Image", "Editor"), !State.m_RulesTab))
			State.m_RulesTab = false;
		if(Button(Editor, &s_RulesTab, Column(Tabs, 1, 2), Localize("Custom rules", "Editor"), HasImage ? (int)State.m_RulesTab : -1))
			State.m_RulesTab = true;
		Left = Right = View;
	}
	else
	{
		View.VSplitLeft(View.w * 0.47f, &Left, &Right);
		Right.VSplitLeft(2 * INSET, nullptr, &Right);
	}
	if(!Narrow || !State.m_RulesTab || !HasImage)
	{
		CUIRect Images = Row(Left, TAB, INSET);
		CUIRect Add;
		Images.VSplitRight(std::min(6 * ROW, Images.w * 0.4f), &Images, &Add);
		Images.VSplitRight(GAP, &Images, nullptr);
		static int s_Image, s_Add;
		if(Button(Editor, &s_Image, Images, HasImage ? pImage->m_aName : Localize("Choose image", "Editor"), State.m_PickingImage, Localize("Choose image", "Editor")))
			State.m_PickingImage = !State.m_PickingImage;
		if(Button(Editor, &s_Add, Add, Localize("Add image", "Editor")))
		{
			Editor.AddAutoTileImage();
			return CUi::POPUP_CLOSE_CURRENT;
		}
		if(State.m_PickingImage || !HasImage)
			RenderImages(Editor, State, Left);
		else
			RenderInput(Editor, State, *pImage, Left);
	}
	if(pImage != State.m_pImage.lock())
		return CUi::POPUP_KEEP_OPEN;
	if(HasImage && (!Narrow || State.m_RulesTab))
		RenderRules(Editor, State, *pSource, *pImage, Right);
	else if(!HasImage && !Narrow)
		Label(&Editor, Right, Localize("Choose image", "Editor"), true);

	const char *pHint = State.m_Edit.m_Block  ? Localize("Click the top left tile to assign all nine slots.", "Editor") :
			    State.m_Edit.m_Custom ? Localize("Choose a result tile, then click its neighbors to set conditions.", "Editor") :
						    Localize("Select a slot, then pick a tile. Right click to clear.", "Editor");
	Label(&Editor, Note, State.m_Message.empty() ? pHint : State.m_Message.c_str(), false, State.m_Message.empty());
	CUIRect Create, Follow;
	Footer.VSplitRight(std::min(10 * ROW, Footer.w * 0.42f), &Footer, &Create);
	Footer.VSplitRight(GAP, &Footer, nullptr);
	Footer.VSplitRight(std::min(8 * ROW, Footer.w * 0.65f), &Footer, &Follow);
	Label(&Editor, Footer, pSource->m_aName[0] ? pSource->m_aName : State.m_Game ? Localize("Game Layer", "Editor") :
										       Localize("Source layer", "Editor"),
		false, true);
	static int s_Follow, s_Create;
	if(Button(Editor, &s_Follow, Follow, Localize("Follow drawing", "Editor"), State.m_Follow,
		   Localize("Update nearby tiles after each stroke on the source layer in this session.", "Editor")))
		State.m_Follow = !State.m_Follow;
	const auto *pPlan = State.Plan();
	const bool Enabled = HasImage && pPlan && pPlan->m_NumCells > 0 && !State.m_PickingImage;
	if(Button(Editor, &s_Create, Create, Localize("Create decoration layer", "Editor"), Enabled ? 1 : -1) && Enabled && Active)
	{
		if(const char *pError = Generate(*Editor.Map(), pSource, pImage, State.m_Edit.Recipe(), State.m_Follow))
			State.m_Message = pError;
		else
		{
			Editor.m_pBrush->Clear();
			Editor.m_DrawingTools.SetTool(CEditorDrawingTools::ETool::NONE);
			Editor.m_LayerPanelState.m_ScrollToSelectionNext = true;
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}
	return CUi::POPUP_KEEP_OPEN;
}
