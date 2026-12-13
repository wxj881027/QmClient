#include "editor_palette.h"

#include "editor.h"
#include "editor_workspace.h"
#include "explanations.h"

#include <engine/graphics.h>
#include <engine/keys.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <iterator>

using namespace EditorPalette;
using namespace EditorWorkspace;

namespace
{
	// 图层复制接口复制格子和图块属性，特殊画笔还要保留拾取时使用的编号、速度等参照值。
	std::shared_ptr<CLayerGroup> CopyBrush(const CLayerGroup &Brush)
	{
		auto pCopy = std::make_shared<CLayerGroup>(Brush);
		for(auto &pLayer : pCopy->m_vpLayers)
		{
			const auto pSource = pLayer;
			pLayer = pSource->Duplicate();
			if(pSource->m_Type != LAYERTYPE_TILES)
				continue;
			const auto &Tiles = static_cast<const CLayerTiles &>(*pSource);
			if(Tiles.m_HasTele)
			{
				const auto &From = static_cast<const CLayerTele &>(Tiles);
				auto &To = static_cast<CLayerTele &>(*pLayer);
				To.m_TeleNumber = From.m_TeleNumber;
				To.m_TeleCheckpointNumber = From.m_TeleCheckpointNumber;
			}
			else if(Tiles.m_HasSpeedup)
			{
				const auto &From = static_cast<const CLayerSpeedup &>(Tiles);
				auto &To = static_cast<CLayerSpeedup &>(*pLayer);
				To.m_SpeedupForce = From.m_SpeedupForce;
				To.m_SpeedupAngle = From.m_SpeedupAngle;
				To.m_SpeedupMaxSpeed = From.m_SpeedupMaxSpeed;
			}
			else if(Tiles.m_HasSwitch)
			{
				const auto &From = static_cast<const CLayerSwitch &>(Tiles);
				auto &To = static_cast<CLayerSwitch &>(*pLayer);
				To.m_SwitchNumber = From.m_SwitchNumber;
				To.m_SwitchDelay = From.m_SwitchDelay;
			}
			else if(Tiles.m_HasTune)
				static_cast<CLayerTune &>(*pLayer).m_TuningNumber = static_cast<const CLayerTune &>(Tiles).m_TuningNumber;
		}
		return pCopy;
	}

	const CLayerTiles *BrushTiles(const CLayerGroup &Brush)
	{
		if(Brush.m_vpLayers.empty() || Brush.m_vpLayers.front()->m_Type != LAYERTYPE_TILES)
			return nullptr;
		return static_cast<const CLayerTiles *>(Brush.m_vpLayers.front().get());
	}

	void DrawThumbnail(CEditor *pEditor, const CLayerTiles &Tiles, CUIRect Box)
	{
		// 大块地图取样不在每帧逐格重绘，显示实际尺寸。
		const int W = Tiles.m_Width, H = Tiles.m_Height;
		const auto Texture = pEditor->TileTexture(Tiles);
		if(!Texture.IsValid() || W < 1 || W > SRegion::SIDE || H < 1 || H > SRegion::SIDE)
		{
			char aSize[32];
			str_format(aSize, sizeof(aSize), "%d×%d", W, H);
			Label(pEditor, Box, aSize, false, true);
			return;
		}

		const float Unit = std::min(Box.w / W, Box.h / H);
		const vec2 Start = Box.Center() - vec2(W, H) * Unit / 2;
		IGraphics *pGraphics = pEditor->Graphics();
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		for(int y = 0; y < H; ++y)
		{
			for(int x = 0; x < W; ++x)
			{
				const CTile &Tile = Tiles.m_pTiles[y * W + x];
				if(Tile.m_Index == TILE_AIR)
					continue;
				const float U = (Tile.m_Index % 16) / 16.0f;
				const float V = (Tile.m_Index / 16) / 16.0f;
				float Left = U, Right = U + 1.0f / 16;
				float Top = V, Bottom = V + 1.0f / 16;
				if(Tile.m_Flags & TILEFLAG_XFLIP)
					std::swap(Left, Right);
				if(Tile.m_Flags & TILEFLAG_YFLIP)
					std::swap(Top, Bottom);
				if(Tile.m_Flags & TILEFLAG_ROTATE)
					pGraphics->QuadsSetSubsetFree(Left, Bottom, Left, Top, Right, Top, Right, Bottom);
				else
					pGraphics->QuadsSetSubset(Left, Top, Right, Bottom);
				IGraphics::CQuadItem TileQuad(Start.x + x * Unit, Start.y + y * Unit, Unit, Unit);
				pGraphics->QuadsDrawTL(&TileQuad, 1);
			}
		}
		pGraphics->QuadsEnd();
	}
}

void CEditor::ChooseAtlasRegion(const CLayerTiles &Layer, int First, int Last)
{
	const auto Region = SRegion::Between(First, Last);
	ConfigureTilePicker(Layer);
	const CUIRect Picker{0, 0, 16 * 32, 16 * 32};
	m_pBrush->Clear();
	m_pTilesetPicker->BrushGrab(m_pBrush.get(), Region.Rect(Picker));
	m_DrawingTools.OnChooseTile();
}

void CEditor::RenderAtlas(CUIRect Area, const std::shared_ptr<CLayerTiles> &pLayer, IGraphics::CTextureHandle Texture, CUIRect Foot, int EntityLayer)
{
	const float Size = std::min(Area.w, Area.h);
	if(Size <= 0.0f)
		return;
	const CUIRect Grid{Area.Center().x - Size / 2, Area.y, Size, Size};
	Grid.Draw(Style::FIELD, IGraphics::CORNER_NONE, 0);
	Graphics()->TextureSet(Texture);
	Graphics()->QuadsBegin();
	IGraphics::CQuadItem Atlas(Grid.x, Grid.y, Grid.w, Grid.h);
	Graphics()->QuadsDrawTL(&Atlas, 1);
	Graphics()->QuadsEnd();

	int &Anchor = m_Inspector.m_AtlasAnchor;
	const bool Available = !Ui()->IsPopupOpen() && m_Dialog == DIALOG_NONE && !m_ShowPicker;
	const int Hover = Available && Ui()->MouseHovered(&Grid) ? SRegion::TileAt(Grid, Ui()->MousePos()) : -1;
	if(Hover >= 0)
	{
		Ui()->SetHotItem(&Anchor);
		if(Ui()->CheckActiveItem(nullptr) && Ui()->MouseButtonClicked(0))
		{
			Anchor = Hover;
			Ui()->SetActiveItem(&Anchor);
		}
	}

	const bool Drag = Ui()->CheckActiveItem(&Anchor) && Anchor >= 0;
	if(Drag && (!Available || Ui()->MouseButtonClicked(1) || Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
	{
		Ui()->SetActiveItem(nullptr);
		Anchor = -1;
		return;
	}

	std::optional<SRegion> Preview;
	bool Valid = true;
	if(Hover >= 0)
	{
		Preview = SRegion::Between(Drag ? Anchor : Hover, Hover);
		const SRegion &Rect = *Preview;
		for(int y = 0; y < Rect.m_Height && Valid; ++y)
			for(int x = 0; x < Rect.m_Width && Valid; ++x)
				Valid = m_DrawingTools.IsValidTileForLayer(this, pLayer, (Rect.m_Y + y) * SRegion::SIDE + Rect.m_X + x);
		const char *pTip = Valid ? Localize("Drag over the atlas to pick a brush. Release outside to cancel.", "Editor") :
					   Localize("This tile cannot be used on the selected layer.", "Editor");
		if(Valid && !Drag && EntityLayer != NUM_LAYERS)
		{
			if(const char *pInfo = CExplanations::Explain(CExplanations::EGametype::DDNET, Hover, EntityLayer))
				pTip = pInfo;
		}
		str_copy(m_aTooltip, pTip);
	}
	if(Drag && !Ui()->MouseButton(0))
	{
		if(Hover >= 0 && Valid)
			ChooseAtlasRegion(*pLayer, Anchor, Hover);
		Ui()->SetActiveItem(nullptr);
		Anchor = -1;
	}

	std::optional<SRegion> Selected;
	const auto *pTiles = BrushTiles(*m_pBrush);
	if(pTiles && m_pBrush->m_vpLayers.size() == 1 && pTiles->m_Image == pLayer->m_Image && TileTexture(*pTiles).Id() == Texture.Id())
		Selected = SRegion::FromBrush(pTiles->m_pTiles, pTiles->m_Width, pTiles->m_Height);
	if(Selected && !Drag)
	{
		const CUIRect Rect = Selected->Rect(Grid);
		Rect.Draw(Accent().WithAlpha(0.15f), IGraphics::CORNER_NONE, 0);
		Rect.DrawOutline(Accent());
	}
	if(Preview)
	{
		const CUIRect Rect = Preview->Rect(Grid);
		const ColorRGBA Color = !Valid ? ui_token::color::DANGER : Drag ? Accent() :
										  ui_token::color::TEXT_PRIMARY;
		Rect.Draw(Color.WithAlpha(Drag ? 0.22f : 0.1f), IGraphics::CORNER_NONE, 0);
		Rect.DrawOutline(Color);
	}
	if(Foot.h <= 0)
		return;

	CUIRect Hint;
	Foot.VSplitRight(std::min(4 * ROW, Foot.w / 2), &Foot, &Hint);
	Label(this, Hint, Localize("P · Full atlas", "Editor"), false, true);
	if(Preview || Selected)
	{
		const SRegion &Rect = Preview ? *Preview : *Selected;
		char aInfo[48];
		str_format(aInfo, sizeof(aInfo), "#%d   %d × %d", Rect.m_Y * SRegion::SIDE + Rect.m_X, Rect.m_Width, Rect.m_Height);
		Title(this, Foot, aInfo);
	}
	else
		Label(this, Foot, Localize("Drag to pick tiles", "Editor"));
}

void CEditor::UseBrushSlot(int Slot, bool Store)
{
	if(Slot < 0 || (size_t)Slot >= std::size(m_apSavedBrushes) || m_DrawingTools.IsDrawing())
		return;
	auto &pSaved = m_apSavedBrushes[Slot];
	const int Key = (Slot + 1) % 10;
	if(Store && !m_pBrush->IsEmpty())
	{
		dbg_msg("editor", Localize("saving current brush to %d", "Editor"), Key);
		pSaved = CopyBrush(*m_pBrush);
	}
	else if(pSaved)
	{
		dbg_msg("editor", Localize("loading brush from slot %d", "Editor"), Key);
		m_pBrush = CopyBrush(*pSaved);
		m_DrawingTools.OnChooseTile();
	}
}

void CEditor::RenderBrushSlots(CUIRect &Area, bool ShowEmpty)
{
	if(Area.w < 7 * ROW || Area.h < 14 * ROW)
		return;
	if(!ShowEmpty && std::none_of(std::begin(m_apSavedBrushes), std::end(m_apSavedBrushes), [](const auto &pBrush) { return pBrush != nullptr; }))
		return;
	CUIRect Bank;
	Area.HSplitBottom(5 * ROW, &Area, &Bank);
	Area.HSplitBottom(GAP, &Area, nullptr);
	CUIRect Header = Row(Bank);
	CUIRect Hint;
	Header.VSplitRight(Header.w * 0.60f, &Header, &Hint);
	Title(this, Header, Localize("Brush slots", "Editor"));
	Label(this, Hint, Localize("Ctrl + click to store", "Editor"), false, true);

	const float Height = (Bank.h - GAP) * 0.5f;
	const CUIRect Top = Row(Bank, Height);
	for(int i = 0; i < (int)std::size(m_apSavedBrushes); ++i)
	{
		auto &pBrush = m_apSavedBrushes[i];
		const CUIRect Slot = Column(i < 5 ? Top : Bank, i % 5, 5);
		const bool Hover = Ui()->MouseHovered(&Slot) && !Ui()->IsPopupOpen();
		const char *pTip = pBrush ? Localize("Click to recall. Ctrl+click to overwrite. Right click to clear this slot.", "Editor") :
					    Localize("Pick a brush, then click an empty slot to keep it for this session.", "Editor");
		const int Result = DoButtonLogic(&pBrush, 0, &Slot, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, pTip);
		if(Result == 1)
			UseBrushSlot(i, !pBrush || Input()->ModifierIsPressed());
		else if(Result == 2)
			pBrush.reset();
		DrawRoundedSurface(Ui(), Slot, Hover ? Style::HOVER : Style::FIELD,
			Hover ? Accent() : Style::DIVIDER, Style::RADIUS, 0.5f);
		CUIRect Content;
		Slot.Margin(GAP, &Content);
		if(pBrush)
		{
			const CLayerTiles *pTiles = BrushTiles(*pBrush);
			if(pTiles)
				DrawThumbnail(this, *pTiles, Content);
			else if(!pBrush->m_vpLayers.empty())
				Label(this, Content, pBrush->m_vpLayers.front()->m_Type == LAYERTYPE_QUADS ? Localize("Quads", "Editor") : Localize("Sound", "Editor"));
		}
		CUIRect Key = Slot;
		if(pBrush)
		{
			Key.w = Key.h = ui_token::font::TIP + GAP;
			Key.Draw(Style::CANVAS.WithAlpha(0.92f), IGraphics::CORNER_ALL, Style::RADIUS);
		}
		char aKey[4];
		str_format(aKey, sizeof(aKey), "%d", (i + 1) % 10);
		SLabelProperties Props;
		Props.SetColor(pBrush ? Accent() : Style::SECONDARY);
		Ui()->DoLabel(&Key, aKey, pBrush ? ui_token::font::TIP : ui_token::font::SMALL, TEXTALIGN_MC, Props);
	}
}
