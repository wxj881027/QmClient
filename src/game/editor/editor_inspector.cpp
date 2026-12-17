#include "auto_tile_layer.h"
#include "editor.h"
#include "editor_actions.h"
#include "editor_workspace.h"
#include "explanations.h"
#include "mapitems.h"

#include <base/str.h>

#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/editor/mapitems/image.h>
#include <game/editor/mapitems/layer_game.h>
#include <game/editor/mapitems/layer_group.h>
#include <game/editor/mapitems/layer_quads.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>

using namespace EditorWorkspace;

namespace
{
	int EntityType(const CLayerTiles &Layer)
	{
		if(Layer.m_HasGame)
			return LAYER_GAME;
		if(Layer.m_HasFront)
			return LAYER_FRONT;
		if(Layer.m_HasTele)
			return LAYER_TELE;
		if(Layer.m_HasSwitch)
			return LAYER_SWITCH;
		if(Layer.m_HasSpeedup)
			return LAYER_SPEEDUP;
		if(Layer.m_HasTune)
			return LAYER_TUNE;
		return NUM_LAYERS;
	}

	void DrawTile(CEditor *pEditor, IGraphics::CTextureHandle Texture, const CUIRect &Rect, int Index)
	{
		IGraphics *pGraphics = pEditor->Graphics();
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		const float U = (Index % 16) / 16.0f;
		const float V = (Index / 16) / 16.0f;
		pGraphics->QuadsSetSubset(U, V, U + 1.0f / 16, V + 1.0f / 16);
		IGraphics::CQuadItem Quad(Rect.x, Rect.y, Rect.w, Rect.h);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
	}

	const char *LayerTitle(const CLayer &Layer)
	{
		if(Layer.m_aName[0])
			return Layer.m_aName;
		if(Layer.m_Type == LAYERTYPE_TILES)
			return Localize("Tiles", "Editor");
		if(Layer.m_Type == LAYERTYPE_QUADS)
			return Localize("Quads", "Editor");
		return Localize("Sounds", "Editor");
	}

	struct STileCard
	{
		int m_Index;
		const char *m_pLabel;
		const char *m_pSection;
	};
}

IGraphics::CTextureHandle CEditor::TileTexture(const CLayerTiles &Layer)
{
	switch(EntityType(Layer))
	{
	case LAYER_GAME: return GetEntitiesTexture();
	case LAYER_FRONT: return GetFrontTexture();
	case LAYER_TELE: return GetTeleTexture();
	case LAYER_SPEEDUP: return GetSpeedupTexture();
	case LAYER_SWITCH: return GetSwitchTexture();
	case LAYER_TUNE: return GetTuneTexture();
	default:
		if(Layer.m_Image >= 0 && (size_t)Layer.m_Image < Map()->m_vpImages.size())
			return Map()->m_vpImages[Layer.m_Image]->m_Texture;
		return {};
	}
}

void CEditor::ChooseTile(const CLayerTiles &Layer, int Index)
{
	ChooseAtlasRegion(Layer, Index, Index);
}

void CEditor::RenderTileLibrary(CUIRect Area, const std::shared_ptr<CLayerTiles> &pLayer)
{
	auto &State = m_Inspector;
	const auto Texture = TileTexture(*pLayer);
	const int Type = EntityType(*pLayer);
	const bool Cards = Type != NUM_LAYERS && m_SelectEntitiesImage == "DDNet";
	const bool Searchable = Cards && !State.m_Atlas;
	CUIRect Heading = Row(Area);
	if(Cards)
	{
		CUIRect Toggle;
		Heading.VSplitRight(std::min(Area.w * 0.54f, 5 * ROW), &Heading, &Toggle);
		static int s_aTabs[2];
		const char *apLabels[] = {Localize("Categories", "Editor"), "16 × 16"};
		for(int i = 0; i < 2; ++i)
		{
			const CUIRect Button = Column(Toggle, i, 2);
			if(DoButton_Editor(&s_aTabs[i], apLabels[i], State.m_Atlas == (i != 0), &Button, BUTTONFLAG_LEFT, apLabels[i]))
			{
				State.m_Atlas = i != 0;
				State.m_LibraryScroll.Reset();
				Ui()->ReleaseActiveTextInput(&State.m_Search);
			}
		}
	}
	Title(this, Heading, Localize("Tile library", "Editor"));
	if(!pLayer->IsEntitiesLayer() && Map()->m_vSelectedLayers.size() == 1 && !pLayer->m_Readonly)
	{
		const bool Assigned = pLayer->m_Image >= 0 && (size_t)pLayer->m_Image < Map()->m_vpImages.size();
		const char *pImage = Assigned ? Map()->m_vpImages[pLayer->m_Image]->m_aName : Localize("Choose image", "Editor");
		const CUIRect Choose = Row(Area);
		static int s_Image;
		if(DoButton_Editor(&s_Image, pImage, Assigned ? 0 : 1, &Choose, BUTTONFLAG_LEFT, m_QuickActionLayerPropAddImage.Description()))
		{
			if(Map()->m_vpImages.empty())
				m_QuickActionAddImage.Call();
			else
				m_QuickActionLayerPropAddImage.Call();
		}
	}
	if(!Texture.IsValid())
		return;

	RenderBrushSlots(Area, !Searchable);
	int Selected = -1;
	if(m_pBrush->m_vpLayers.size() == 1 && m_pBrush->m_vpLayers.front()->m_Type == LAYERTYPE_TILES)
	{
		const auto &Brush = static_cast<const CLayerTiles &>(*m_pBrush->m_vpLayers.front());
		if(Brush.m_Width == 1 && Brush.m_Height == 1 && EntityType(Brush) == Type)
			Selected = Brush.m_pTiles[0].m_Index;
	}

	bool SelectFirst = false;
	if(Searchable && Area.h >= 4 * ROW)
	{
		State.m_Search.SetEmptyText(Localize("Search by name or tile number", "Editor"));
		const CUIRect InputRect = Row(Area);
		CUi::SEditBoxRenderOptions Options;
		Options.m_ReleaseFocusOnEnter = false;
		if(Ui()->DoClearableEditBox(&State.m_Search, &InputRect, ui_token::font::SMALL, IGraphics::CORNER_ALL, {}, Options))
			State.m_LibraryScroll.Reset();
		if(State.m_Search.IsActive() && !Ui()->IsPopupOpen() && m_Dialog == DIALOG_NONE)
		{
			if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
			{
				Ui()->ReleaseActiveTextInput(&State.m_Search);
				State.m_Search.Clear();
				State.m_LibraryScroll.Reset();
			}
			else if(Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
				SelectFirst = !State.m_Search.IsEmpty();
		}
	}
	else if(State.m_Search.IsActive())
		Ui()->ReleaseActiveTextInput(&State.m_Search);
	if(Area.h < ROW)
		return;

	static int s_aTileIds[256];
	const auto Choose = [&](int Index) {
		if(m_DrawingTools.IsValidTileForLayer(this, pLayer, Index))
			ChooseTile(*pLayer, Index);
	};
	const auto Explain = [Type, Cards](int Index) -> const char * {
		return Cards ? CExplanations::Explain(CExplanations::EGametype::DDNET, Index, Type) : nullptr;
	};
	CUIRect Foot{};
	if(Area.h > 4 * ROW)
	{
		Area.HSplitBottom(TAB + GAP, &Area, &Foot);
		Area.HSplitBottom(GAP, &Area, nullptr);
	}
	int Focused = Selected;
	const char *pFocusedLabel = nullptr;
	if(!Searchable)
	{
		RenderAtlas(Area, pLayer, Texture, Foot, Cards ? Type : NUM_LAYERS);
		return;
	}

	{
		const char *pTerrain = Localize("Terrain", "Editor");
		const char *pCourse = Localize("Course", "Editor");
		const char *pStatus = Localize("Effects", "Editor");
		const char *pOther = Localize("More tiles", "Editor");
		const STileCard aCommon[] = {
			{TILE_SOLID, Localize("Hookable", "Editor"), pTerrain},
			{TILE_NOHOOK, Localize("Unhookable", "Editor"), pTerrain},
			{TILE_AIR, Localize("Air", "Editor"), pTerrain},
			{TILE_DEATH, Localize("Death", "Editor"), pTerrain},
			{TILE_THROUGH, Localize("Through", "Editor"), pTerrain},
			{TILE_THROUGH_DIR, Localize("One way", "Editor"), pTerrain},
			{ENTITY_OFFSET + ENTITY_SPAWN, Localize("Spawn", "Editor"), pCourse},
			{TILE_START, Localize("Start", "Editor"), pCourse},
			{TILE_FINISH, Localize("Finish", "Editor"), pCourse},
			{TILE_WALLJUMP, Localize("Wall jump", "Editor"), pCourse},
			{TILE_FREEZE, Localize("Freeze", "Editor"), pStatus},
			{TILE_UNFREEZE, Localize("Unfreeze", "Editor"), pStatus},
			{TILE_DFREEZE, Localize("Deep freeze", "Editor"), pStatus},
			{TILE_DUNFREEZE, Localize("Deep unfreeze", "Editor"), pStatus},
			{TILE_SOLO_ENABLE, Localize("Solo on", "Editor"), pStatus},
			{TILE_SOLO_DISABLE, Localize("Solo off", "Editor"), pStatus},
		};
		const STileCard aTele[] = {
			{TILE_TELEIN, Localize("Tele in", "Editor"), pCourse},
			{TILE_TELEOUT, Localize("Tele out", "Editor"), pCourse},
			{TILE_TELEINEVIL, Localize("Evil tele", "Editor"), pCourse},
			{TILE_TELECHECK, Localize("Tele checkpoint", "Editor"), pCourse},
		};
		const STileCard aSwitch[] = {
			{TILE_SWITCHOPEN, Localize("Switch on", "Editor"), pCourse},
			{TILE_SWITCHCLOSE, Localize("Switch off", "Editor"), pCourse},
			{TILE_SWITCHTIMEDOPEN, Localize("Timed on", "Editor"), pCourse},
			{TILE_SWITCHTIMEDCLOSE, Localize("Timed off", "Editor"), pCourse},
		};

		CScrollRegionParams Params;
		Params.m_ScrollbarThickness = 3.0f;
		Params.m_RailBgColor = Style::SIDEBAR;
		Params.m_SliderColor = Style::EDGE;
		Params.m_SliderColorHover = Style::SECONDARY;
		Params.m_ScrollbarMargin = 0;
		Params.m_ScrollUnit = 4 * ROW;
		vec2 Offset;
		const CUIRect Clip = Area;
		State.m_LibraryScroll.Begin(&Area, &Offset, &Params);
		Area.y += Offset.y;
		const char *pSearch = State.m_Search.GetString();
		if(*pSearch == '#')
			pSearch++;
		const int Columns = Area.w >= 7 * ROW ? 2 : 1;
		int Count = 0;
		int Col = 0;
		CUIRect Strip{};
		const char *pSection = nullptr;
		std::array<bool, 256> aShown{};
		const auto Card = [&](const STileCard &Item) {
			const int Index = Item.m_Index;
			if(aShown[Index] || !m_DrawingTools.IsValidTileForLayer(this, pLayer, Index))
				return;
			aShown[Index] = true;
			char aNumber[12];
			str_format(aNumber, sizeof(aNumber), "#%d", Index);
			const char *pDescription = *pSearch ? Explain(Index) : nullptr;
			const char *pName = Item.m_pLabel ? Item.m_pLabel : pDescription;
			if(*pSearch && !(str_isallnum(pSearch) ? str_comp(aNumber + 1, pSearch) == 0 :
								 ((pName && str_utf8_find_nocase(pName, pSearch)) || (pDescription && str_utf8_find_nocase(pDescription, pSearch)))))
				return;
			if(SelectFirst && Count == 0)
			{
				Choose(Index);
				Ui()->ReleaseActiveTextInput(&State.m_Search);
			}
			if(Selected == Index)
				pFocusedLabel = Item.m_pLabel;
			if(pSection != Item.m_pSection)
			{
				pSection = Item.m_pSection;
				const CUIRect Section = Row(Area, ROW - GAP);
				if(State.m_LibraryScroll.AddRect(Section))
					Label(this, Section, pSection, false, true);
				Col = 0;
			}
			if(Col == 0)
				Strip = Row(Area, TAB + GAP);
			const CUIRect Button = Column(Strip, Col, Columns);
			Col = (Col + 1) % Columns;
			++Count;
			if(!State.m_LibraryScroll.AddRect(Button))
				return;
			if(!*pSearch)
			{
				pDescription = Explain(Index);
				if(!pName)
					pName = pDescription;
			}
			const bool Active = Selected == Index;
			const void *pId = &s_aTileIds[Index];
			const bool Hover = Ui()->MouseInside(&Clip) && Ui()->MouseHovered(&Button);
			DrawRoundedSurface(Ui(), Button, Active ? Accent().WithAlpha(0.12f) : Hover ? Style::HOVER :
												      Style::CONTROL,
				Active ? Accent() : Style::DIVIDER, Style::RADIUS, Active ? 0.8f : 0.0f);
			if(Hover)
			{
				Focused = Index;
				pFocusedLabel = Item.m_pLabel;
			}
			if(DoButtonLogic(pId, 0, &Button, BUTTONFLAG_LEFT, pDescription ? pDescription : pName))
				Choose(Index);
			CUIRect Icon, Text;
			Button.VSplitLeft(Button.h, &Icon, &Text);
			Icon.Margin(GAP, &Icon);
			DrawTile(this, Texture, Icon, Index);
			Text.VSplitRight(GAP, &Text, nullptr);
			CUIRect Number;
			Text.HSplitBottom(ui_token::font::TIP + GAP, &Text, &Number);
			Label(this, Text, pName ? pName : Localize("Tile", "Editor"));
			SLabelProperties Props;
			Props.SetColor(Style::SECONDARY);
			Ui()->DoLabel(&Number, aNumber, ui_token::font::TIP, TEXTALIGN_ML, Props);
		};
		if(Type == LAYER_GAME || Type == LAYER_FRONT)
		{
			for(const auto &Item : aCommon)
				Card(Item);
		}
		else if(Type == LAYER_TELE)
		{
			for(const auto &Item : aTele)
				Card(Item);
		}
		else if(Type == LAYER_SWITCH)
		{
			for(const auto &Item : aSwitch)
				Card(Item);
		}
		else if(Type == LAYER_SPEEDUP)
			Card({TILE_SPEED_BOOST, Localize("Speedup", "Editor"), pCourse});
		else if(Type == LAYER_TUNE)
			Card({TILE_TUNE, Localize("Tune", "Editor"), pCourse});

		for(int Index = 0; Index < 256; ++Index)
			Card({Index, nullptr, pOther});
		if(!Count)
			Label(this, Row(Area), Localize("No matching tiles", "Editor"), false, true);
		State.m_LibraryScroll.End();
	}
	if(Foot.h <= 0)
		return;
	if(Focused >= 0)
	{
		CUIRect Icon, Number;
		Foot.VSplitLeft(Foot.h, &Icon, &Foot);
		Icon.Margin(GAP / 2, &Icon);
		DrawTile(this, Texture, Icon, Focused);
		Foot.VSplitLeft(2 * ROW, &Number, &Foot);
		char aTile[16];
		str_format(aTile, sizeof(aTile), "#%d", Focused);
		Title(this, Number, aTile);
		const char *pDescription = Explain(Focused);
		Label(this, Foot, pFocusedLabel ? pFocusedLabel : pDescription ? pDescription :
										 Localize("Tile", "Editor"));
	}
	else
		Label(this, Foot, Localize("Hold P · Full tile picker", "Editor"), false, true);
}

void CEditor::CreateGrassLayer()
{
	const auto &pGame = Map()->m_pGameLayer;
	if(!pGame || Map()->SelectedLayer(0) != pGame || Map()->SelectedGroup() != Map()->m_pGameGroup)
		return;
	if(std::none_of(pGame->m_pTiles, pGame->m_pTiles + (size_t)pGame->m_Width * pGame->m_Height, [](CTile Tile) { return Tile.m_Index == TILE_SOLID; }))
	{
		ShowFileDialogError("%s", Localize("Draw hookable tiles on the game layer first.", "Editor"));
		return;
	}

	const auto &vpImages = Map()->m_vpImages;
	const auto FindGrass = [&]() {
		return std::find_if(vpImages.begin(), vpImages.end(), [](const auto &pImage) { return !str_comp(pImage->m_aName, "grass_main"); });
	};
	if(FindGrass() == vpImages.end() && !AddImage("mapres/grass_main.png", IStorage::TYPE_ALL, this))
		return;
	const auto It = FindGrass();
	if(It == vpImages.end() || !(*It)->m_Automapper.IsLoaded() || (*It)->m_Automapper.ConfigNamesNum() == 0)
	{
		ShowFileDialogError("%s", Localize("Could not load the grass_main automapper rules.", "Editor"));
		return;
	}
	const int Image = (int)(It - vpImages.begin());
	const auto &vpLayers = Map()->m_pGameGroup->m_vpLayers;
	// 重复点击只定位已生成的图层。手工修过的地面要在该层明确点击重新铺砖。
	for(size_t i = 0; i < vpLayers.size(); ++i)
	{
		if(vpLayers[i]->m_Type == LAYERTYPE_TILES && str_comp(vpLayers[i]->m_aName, "Grass Auto") == 0 && static_cast<const CLayerTiles &>(*vpLayers[i]).m_Image == Image)
		{
			Map()->SelectLayer((int)i);
			m_LayerPanelState.m_ScrollToSelectionNext = true;
			return;
		}
	}

	auto pArt = std::make_shared<CLayerTiles>(Map(), pGame->m_Width, pGame->m_Height);
	str_copy(pArt->m_aName, "Grass Auto");
	pArt->m_Image = Image;
	pArt->m_AutomapperConfig = 0;
	pArt->m_AutomapperReference = 1; // 原生自动铺砖参考项中的可钩墙。
	(*It)->m_Automapper.Proceed(pArt.get(), pGame.get(), pArt->m_AutomapperReference, pArt->m_AutomapperConfig);
	if(pArt->m_TilesHistory.empty())
	{
		ShowFileDialogError("%s", Localize("No grass tiles were generated. Check the map and the grass_main rules.", "Editor"));
		return;
	}
	pArt->ClearHistory();
	Map()->m_pGameGroup->AddLayer(pArt);
	const int Index = (int)vpLayers.size() - 1;
	Map()->SelectLayer(Index);
	m_pBrush->Clear();
	m_DrawingTools.SetTool(CEditorDrawingTools::ETool::NONE);
	m_LayerPanelState.m_ScrollToSelectionNext = true;
	Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionAddLayer>(Map(), Map()->m_SelectedGroup, Index), Localize("Generate grass", "Editor"));
}

void CEditor::RenderInspector(CUIRect Area)
{
	auto &State = m_Inspector;
	const auto pLayer = Map()->SelectedLayer(0);
	if(pLayer != State.m_pLayer.lock())
	{
		Ui()->ReleaseActiveTextInput(&State.m_Search);
		State.m_Search.Clear();
		State.m_LibraryScroll.Reset();
		if(Ui()->IsActiveItem(&State.m_AtlasAnchor))
			Ui()->SetActiveItem(nullptr);
		State.m_AtlasAnchor = -1;
		State.m_pLayer = pLayer;
		State.m_LastSize = {};
	}
	Area.VMargin(INSET, &Area);
	CUIRect Heading, Properties;
	Area.HSplitTop(HEADER, &Heading, &Area);
	CUIRect OptionsBar;
	Area.HSplitTop(ROW, &OptionsBar, &Area);
	Area.HSplitTop(INSET, nullptr, &Area);
	Heading.VSplitRight(std::min(3 * ROW, Heading.w * 0.36f), &Heading, &Properties);
	Properties.HMargin(INSET, &Properties);
	CUIRect Solo;
	Heading.VSplitRight(GAP, &Heading, nullptr);
	Heading.VSplitRight(std::min(2 * ROW, Heading.w * 0.48f), &Heading, &Solo);
	Solo.HMargin(INSET, &Solo);
	static int s_Solo;
	if(DoButton_Editor(&s_Solo, Localize("Solo", "Editor layer view"), m_QuickActionIsolateLayers.Active(), &Solo, BUTTONFLAG_LEFT, m_QuickActionIsolateLayers.Description()))
		m_QuickActionIsolateLayers.Call();
	if(!pLayer)
	{
		Title(this, Heading, Localize("No layer selected", "Editor"));
		return;
	}
	CUIRect Marker;
	Heading.VSplitLeft(ui_token::font::BODY, &Marker, &Heading);
	LayerIcon(this, Marker, *pLayer);
	Heading.VMargin(GAP, &Heading);
	Label(this, Heading, LayerTitle(*pLayer), true);
	static int s_Properties;
	if(DoButton_Editor(&s_Properties, Localize("Properties", "Editor"), 0, &Properties, BUTTONFLAG_LEFT, Localize("Edit the selected layer.", "Editor")))
		OpenLayerProperties(Map()->m_vSelectedLayers.front(), vec2(Properties.x, Properties.y + Properties.h));

	const auto pTiles = std::static_pointer_cast<CLayerTiles>(Map()->SelectedLayerType(0, LAYERTYPE_TILES));
	if(!pTiles)
	{
		Title(this, Row(Area), Localize("Layer properties", "Editor"));
		if(pLayer->m_Type == LAYERTYPE_QUADS)
		{
			const auto &Quads = static_cast<const CLayerQuads &>(*pLayer);
			char aInfo[128];
			str_format(aInfo, sizeof(aInfo), Localize("Quads · %d", "Editor"), (int)Quads.m_vQuads.size());
			Label(this, Row(Area), aInfo);
			if(Quads.m_Image >= 0 && (size_t)Quads.m_Image < Map()->m_vpImages.size())
				Label(this, Row(Area), Map()->m_vpImages[Quads.m_Image]->m_aName);
			Label(this, Row(Area), Localize("Ctrl+Q · Add quad", "Editor"), false, true);
			Label(this, Row(Area), Localize("R · Rotate selected quads", "Editor"), false, true);
			static int s_Duplicate;
			const CUIRect Duplicate = Row(Area);
			const bool CanDuplicate = !Quads.m_Readonly && !Map()->m_vSelectedQuads.empty();
			if(DoButton_Editor(&s_Duplicate, Localize("Duplicate quads", "Editor"), CanDuplicate ? 1 : -1, &Duplicate, BUTTONFLAG_LEFT, Localize("[Ctrl+D] Duplicate selected quads one tile down and right.", "Editor")) && CanDuplicate)
				DuplicateSelectedQuads();
		}
		else
			Label(this, Row(Area), Localize("Ctrl+Q · Add sound source", "Editor"), false, true);
		Label(this, Row(Area), Localize("Space + drag · Pan", "Editor"), false, true);
		Label(this, Row(Area), Localize("0 · Fit map", "Editor"), false, true);
		return;
	}

	if((pTiles->m_HasGame || pTiles->m_HasFront || !pTiles->IsEntitiesLayer()) && OptionsBar.w >= 9 * ROW)
	{
		CUIRect Opacity;
		OptionsBar.VSplitRight(OptionsBar.w - 125.0f, nullptr, &Opacity);
		char aLabel[96];
		str_format(aLabel, sizeof(aLabel), Localize("Physics %d%%", "Editor"), m_EntityOpacity);
		m_EntityOpacity = UiDoValueSelector(&m_EntityOpacity, &Opacity, aLabel, m_EntityOpacity, 0, 100, 1, 1.0f, Localize("Physics overlay opacity. Zero shows the artwork only.", "Editor"), false, false, IGraphics::CORNER_ALL, nullptr, false).m_Value;
		CUIRect Meter = Opacity;
		Meter.VMargin(GAP, &Meter);
		Meter.HSplitBottom(1.0f, nullptr, &Meter);
		Meter.w *= m_EntityOpacity / 100.0f;
		Meter.Draw(Accent(), IGraphics::CORNER_NONE, 0.0f);
	}
	const float Options = m_DrawingTools.OptionsHeight();
	if(Options > 0.0f && Area.h > 5 * ROW)
		m_DrawingTools.RenderPanel(this, Row(Area, std::min(Options, Area.h - 5 * ROW), INSET));
	else if(Area.h > 8 * ROW && Map()->m_vSelectedLayers.size() == 1)
	{
		const ivec2 Size(pTiles->m_Width, pTiles->m_Height);
		if(State.m_LastSize != Size)
		{
			State.m_LastSize = Size;
			State.m_DraftSize = Size;
		}
		CUIRect Card = Row(Area, 3 * ROW + 4 * GAP, INSET);
		CUIRect Separator = Card;
		Separator.h = 0.6f;
		Separator.Draw(Style::EDGE, IGraphics::CORNER_NONE, 0);
		Card.Margin(GAP, &Card);
		Title(this, Row(Card), pTiles->IsEntitiesLayer() ? Localize("Physics layers · tiles", "Editor") : Localize("Layer size · tiles", "Editor"));
		const CUIRect Fields = Row(Card);
		const auto SizeField = [&](int Index, const char *pLabel, int &Value) {
			CUIRect LabelRect, ValueRect;
			const CUIRect Field = Column(Fields, Index, 2);
			Field.VSplitLeft(Field.w * 0.36f, &LabelRect, &ValueRect);
			Label(this, LabelRect, pLabel, false, true);
			Value = UiDoValueSelector(&Value, &ValueRect, "", Value, 2, 100000, 1, 3.0f, Localize("Drag to adjust. Double click or right click to type a number.", "Editor")).m_Value;
		};
		SizeField(0, Localize("Width", "Editor"), State.m_DraftSize.x);
		SizeField(1, Localize("Height", "Editor"), State.m_DraftSize.y);
		static int s_Apply, s_Reset;
		const CUIRect Apply = Column(Card, 0, 2);
		const CUIRect Reset = Column(Card, 1, 2);
		const bool Changed = Size != State.m_DraftSize && !pTiles->m_Readonly;
		if(DoButton_Editor(&s_Apply, Localize("Resize", "Editor"), Changed ? 1 : -1, &Apply, BUTTONFLAG_LEFT, Localize("Apply both dimensions. Tiles outside the new size will be cropped.", "Editor")) && Changed)
		{
			if((State.m_DraftSize.x > 1000 || State.m_DraftSize.y > 1000) && !m_LargeLayerWasWarned)
			{
				m_PopupEventType = POPEVENT_LARGELAYER;
				m_PopupEventActivated = true;
				m_LargeLayerWasWarned = true;
			}
			else
			{
				CLayerTiles::SCommonPropState Draft;
				Draft.m_Width = State.m_DraftSize.x;
				Draft.m_Height = State.m_DraftSize.y;
				Draft.m_Modified = CLayerTiles::SCommonPropState::MODIFIED_SIZE;
				if(CLayerTiles::ApplyCommonProperties(Draft, Map(), {pTiles}, Map()->m_vSelectedLayers) && pTiles->IsEntitiesLayer())
					FitGameLayer();
			}
		}
		if(DoButton_Editor(&s_Reset, Localize("Reset", "Editor"), Changed ? 0 : -1, &Reset, BUTTONFLAG_LEFT, Localize("Discard the pending dimensions.", "Editor")))
			State.m_DraftSize = Size;
	}
	if(Area.h > 7 * ROW && Map()->m_vSelectedLayers.size() == 1)
	{
		static int s_Generate, s_Map, s_AutoTile, s_Follow, s_Source;
		const bool Grass = pTiles == Map()->m_pGameLayer && Options == 0;
		if(EditorAutoTile::CanUse(*Map(), pTiles))
		{
			const CUIRect Buttons = Row(Area, ROW, GAP);
			const CUIRect Auto = Grass ? Column(Buttons, 0, 2) : Buttons;
			if(DoButton_Editor(&s_AutoTile, Localize("Auto tile", "Editor"), 1, &Auto, BUTTONFLAG_LEFT, m_QuickActionAutoTile.Description()))
			{
				OpenAutoTile();
				return;
			}
			if(Grass)
			{
				const CUIRect Button = Column(Buttons, 1, 2);
				if(DoButton_Editor(&s_Generate, Localize("Generate grass", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Create a grass_main layer from hookable tiles. Select it again to edit the result.", "Editor")))
				{
					CreateGrassLayer();
					return;
				}
			}
			if(const auto &pLink = pTiles->m_pAutoTileLink)
			{
				const auto pGroup = Map()->SelectedGroup();
				const bool Available = pLink->Usable(*pGroup, *pTiles);
				const CUIRect Bar = Row(Area);
				const CUIRect Follow = Column(Bar, 0, 2);
				const CUIRect Source = Column(Bar, 1, 2);
				if(DoButton_Editor(&s_Follow, Localize("Follow drawing", "Editor"), Available ? (int)pLink->m_Follow : -1, &Follow, BUTTONFLAG_LEFT,
					   Available ? Localize("Update nearby tiles after each stroke on the source layer in this session.", "Editor") : Localize("Keep both layers in the same group with matching dimensions and the original atlas.", "Editor")) &&
					Available)
					pLink->m_Follow = !pLink->m_Follow;
				const auto It = std::find(pGroup->m_vpLayers.begin(), pGroup->m_vpLayers.end(), pLink->m_pSource.lock());
				const bool Found = It != pGroup->m_vpLayers.end();
				if(DoButton_Editor(&s_Source, Localize("Source layer", "Editor"), Found ? 0 : -1, &Source, BUTTONFLAG_LEFT, Localize("Select the layer used to generate these tiles.", "Editor")) && Found)
				{
					Map()->SelectLayer((int)(It - pGroup->m_vpLayers.begin()));
					m_pBrush->Clear();
					m_LayerPanelState.m_ScrollToSelectionNext = true;
					return;
				}
			}
		}
		if(!pTiles->IsEntitiesLayer() && pTiles->m_Image >= 0 && (size_t)pTiles->m_Image < Map()->m_vpImages.size() && !pTiles->m_Readonly)
		{
			auto &Mapper = Map()->m_vpImages[pTiles->m_Image]->m_Automapper;
			if(Mapper.IsLoaded() && pTiles->m_AutomapperConfig >= 0 && pTiles->m_AutomapperConfig < Mapper.ConfigNamesNum())
			{
				const CUIRect Button = Row(Area, ROW, INSET);
				if(DoButton_Editor(&s_Map, Localize("Automap", "Editor"), 1, &Button, BUTTONFLAG_LEFT, Localize("Run the automapper.", "Editor")))
				{
					Mapper.Proceed(pTiles.get(), Map()->m_pGameLayer.get(), pTiles->m_AutomapperReference, pTiles->m_AutomapperConfig, pTiles->m_Seed);
					if(!pTiles->m_TilesHistory.empty())
					{
						Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionTileChanges>(Map(), Map()->m_SelectedGroup, Map()->m_vSelectedLayers[0], Localize("Automap", "Editor"), pTiles->m_TilesHistory));
						pTiles->ClearHistory();
					}
				}
			}
		}
	}
	Area.HSplitBottom(GAP, &Area, nullptr);
	if(Area.h >= 2 * ROW)
		RenderTileLibrary(Area, pTiles);
}
