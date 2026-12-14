#include "editor_workspace.h"

#include "editor.h"
#include "map_view.h"
#include "mapitems.h"

#include <base/str.h>

#include <engine/keys.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/editor/mapitems/layer_front.h>
#include <game/editor/mapitems/layer_game.h>
#include <game/editor/mapitems/layer_group.h>
#include <game/editor/mapitems/layer_speedup.h>
#include <game/editor/mapitems/layer_switch.h>
#include <game/editor/mapitems/layer_tele.h>
#include <game/editor/mapitems/layer_tune.h>
#include <game/editor/mapitems/sound.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <cmath>
#include <iterator>

using namespace EditorWorkspace;
using namespace FontIcons;

ColorRGBA EditorWorkspace::Accent()
{
	// 显式选择彩色主题时沿用用户偏好，灰白主题下给工作区独立的强调色。
	const ColorRGBA Color = ResolveConfiguredAccentColor();
	return Color.r == Color.g && Color.g == Color.b ? Style::APRICOT : Color;
}

ColorRGBA EditorWorkspace::OnAccent()
{
	const ColorRGBA Color = Accent();
	return Color.r * 0.299f + Color.g * 0.587f + Color.b * 0.114f > 0.55f ? Style::CANVAS : Style::PRIMARY;
}

void EditorWorkspace::LayerIcon(CEditor *pEditor, const CUIRect &Rect, const CLayer &Layer)
{
	const CQmIconSemanticColorScope KeepLayerColor;
	const CUIRect Icon{Rect.Center().x - 6.0f, Rect.Center().y - 6.0f, 12.0f, 12.0f};
	CUi *pUi = pEditor->Ui();
	if(Layer.m_Type == LAYERTYPE_QUADS)
		pUi->DrawQmIcon(Icon, EQmIcon::PEN_TO_SQUARE, FONT_ICON_PEN_TO_SQUARE, ColorRGBA(0xc0a2f6));
	else if(Layer.m_Type == LAYERTYPE_SOUNDS)
		pUi->DrawQmIcon(Icon, EQmIcon::MUSIC, FONT_ICON_MUSIC, ColorRGBA(0xf494b6));
	else if(!Layer.IsEntitiesLayer())
		pUi->DrawQmIcon(Icon, EQmIcon::IMAGE, FONT_ICON_IMAGE, ColorRGBA(0x8ed6af));
	else if(Layer.m_Type == LAYERTYPE_TILES && static_cast<const CLayerTiles &>(Layer).m_HasTele)
		pUi->DrawQmIcon(Icon, EQmIcon::ARROWS_OUT, FONT_ICON_ARROWS_LEFT_RIGHT, ColorRGBA(0x6ed4d7));
	else
		pUi->DrawQmIcon(Icon, EQmIcon::BORDER_ALL, FONT_ICON_BORDER_ALL, ColorRGBA(0x8fb9fe));
}

SPopupMenuProperties EditorWorkspace::PopupProperties()
{
	SPopupMenuProperties Props;
	Props.m_BackgroundColor = Style::SIDEBAR;
	Props.m_BorderColor = Style::EDGE;
	return Props;
}

void EditorWorkspace::Panel(CEditor *pEditor, const CUIRect &Rect, bool Elevated)
{
	Rect.Draw(Elevated ? Style::FRAME : Style::SIDEBAR, IGraphics::CORNER_NONE, 0);
}

void EditorWorkspace::Dock(CEditor *pEditor, const CUIRect &Rect)
{
	CUIRect Shadow = Rect;
	Shadow.y += GAP * 0.5f;
	Shadow.Draw(Style::CANVAS.WithAlpha(0.32f), IGraphics::CORNER_ALL, 6.0f);
	DrawRoundedSurface(pEditor->Ui(), Rect, Style::FRAME.WithAlpha(0.98f), Style::EDGE, 6.0f, 0.55f);
}

void EditorWorkspace::Title(CEditor *pEditor, const CUIRect &Rect, const char *pText)
{
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	Props.SetColor(Style::PRIMARY);
	pEditor->Ui()->DoLabel(&Rect, pText, ui_token::font::SMALL, TEXTALIGN_ML, Props);
}

void EditorWorkspace::Label(CEditor *pEditor, const CUIRect &Rect, const char *pText, bool Title, bool Secondary)
{
	if(Rect.w <= 0.0f)
		return;
	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	Props.SetColor(Secondary ? Style::SECONDARY : Style::PRIMARY);
	pEditor->Ui()->DoLabel(&Rect, pText, Title ? ui_token::font::BODY : ui_token::font::SMALL, TEXTALIGN_ML, Props);
}

CUIRect EditorWorkspace::Row(CUIRect &Area, float Height, float Spacing)
{
	CUIRect Result;
	Area.HSplitTop(Height, &Result, &Area);
	Area.HSplitTop(Spacing, nullptr, &Area);
	return Result;
}

CUIRect EditorWorkspace::Column(CUIRect Area, int Index, int Count)
{
	const float Width = std::max(0.0f, (Area.w - (Count - 1) * GAP) / Count);
	return {Area.x + Index * (Width + GAP), Area.y, Width, Area.h};
}

void CEditor::FitGameLayer()
{
	if(!Map()->m_pGameLayer)
		return;
	const CUIRect Screen = *Ui()->Screen();
	const bool Tools = m_Mode == MODE_LAYERS;
	const float Extra = m_ActiveExtraEditor == EXTRAEDITOR_NONE ? 0.0f : m_aExtraEditorSplits[(int)m_ActiveExtraEditor];
	const CUIRect View = m_GuiActive ? Layout(Screen, m_ToolBoxWidth, Tools, Extra).m_View : Screen;
	const auto &Game = *Map()->m_pGameLayer;
	float aWorld[4];
	Graphics()->MapScreenToWorld(0.0f, 0.0f, 100.0f, 100.0f, 100.0f, 0.0f, 0.0f, Graphics()->ScreenAspect(), 1.0f, aWorld);
	const SFrame Frame = FrameGameLayer(Screen, View, vec2(Game.m_Width, Game.m_Height) * 32.0f, vec2(aWorld[2] - aWorld[0], aWorld[3] - aWorld[1]));
	MapView()->SetWorldOffset(Frame.m_Center);
	MapView()->SetEditorOffset(vec2(0.0f, 0.0f));
	// 全图只临时放宽到恰好装下当前地图的比例，不改手动缩放配置。
	CSmoothValue *pZoom = MapView()->Zoom();
	const float Level = Frame.m_Zoom * 100.0f;
	pZoom->SetValueRange(pZoom->GetMinValue(), std::max(pZoom->GetMaxValue(), Level));
	pZoom->SetValueInstant(Level);
	MapView()->UpdateZoom();
}

void CEditor::OpenMapDialog()
{
	m_FileBrowser.ShowFileDialog(IStorage::TYPE_ALL, CFileBrowser::EFileType::MAP, Localize("Load map", "Editor"), Localize("Load", "Editor"), "maps", "", CallbackOpenMap, this);
}

void CEditor::SaveCurrentMap()
{
	if(Map()->m_aFilename[0] != '\0' && Map()->m_ValidSaveFilename)
		CallbackSaveMap(Map()->m_aFilename, IStorage::TYPE_SAVE, this);
	else
		m_FileBrowser.ShowFileDialog(IStorage::TYPE_SAVE, CFileBrowser::EFileType::MAP, Localize("Save map", "Editor"), Localize("Save", "Editor"), "maps", "", CallbackSaveMap, this);
}

CUIRect CEditor::RenderWorkspaceHeader(CUIRect &MenuBar)
{
	Panel(this, MenuBar, true);
	const bool Wrapped = MenuBar.h > HEADER;
	const bool Brand = MenuBar.w >= 34 * ROW;
	const bool Inline = MenuBar.w >= INLINE_WIDTH;
	MenuBar.VMargin(INSET, &MenuBar);
	MenuBar.HMargin((HEADER - TAB) / 2, &MenuBar);
	CUIRect Documents;
	if(Wrapped)
		MenuBar.HSplitBottom(TAB, &MenuBar, &Documents);
	else
		MenuBar.VSplitLeft((Brand ? 4.5f * ROW : 0.0f) + 11 * ROW, &MenuBar, &Documents);

	if(Brand)
	{
		CUIRect Logo, Name;
		MenuBar.VSplitLeft(4.5f * ROW, &Name, &MenuBar);
		Name.VSplitLeft(TAB, &Logo, &Name);
		Name.VSplitLeft(GAP, nullptr, &Name);
		// 三张错层的等距图块，与图层树共用视觉符号。
		const vec2 Center = Logo.Center();
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		for(int i = 1; i >= -1; --i)
		{
			const float Y = Center.y + 4.75f * i;
			IGraphics::CFreeformItem Tile(Center.x - 10, Y, Center.x, Y - 5, Center.x, Y + 5, Center.x + 10, Y);
			Graphics()->SetColor(i < 0 ? Accent() : i == 0 ? ColorRGBA(0xd9673f) :
									 ColorRGBA(0x8f4433));
			Graphics()->QuadsDrawFreeform(&Tile, 1);
		}
		Graphics()->QuadsEnd();
		CUIRect Subtitle;
		Name.HSplitBottom(ui_token::font::TIP, &Name, &Subtitle);
		Label(this, Name, Localize("Map studio", "Editor"), true);
		SLabelProperties Props;
		Props.SetColor(Style::SECONDARY);
		Ui()->DoLabel(&Subtitle, "QM STUDIO", ui_token::font::TIP, TEXTALIGN_ML, Props);
	}

	CUIRect NewTab, Open, Save, Play, Command;
	const float ActionWidth = std::min(3 * ROW, Documents.w * 0.18f);
	Documents.VSplitRight(ActionWidth, &Documents, &Play);
	Documents.VSplitRight(GAP, &Documents, nullptr);
	Documents.VSplitRight(ActionWidth, &Documents, &Save);
	Documents.VSplitRight(GAP, &Documents, nullptr);
	Documents.VSplitRight(Documents.w > 10 * ROW ? 2 * ROW : TAB, &Documents, &Command);
	Documents.VSplitRight(GAP, &Documents, nullptr);
	CUIRect Toolbar{};
	if(Inline)
	{
		Documents.VSplitRight(COMMAND_WIDTH, &Documents, &Toolbar);
		Documents.VSplitRight(GAP, &Documents, nullptr);
	}
	Documents.VSplitLeft(GAP, nullptr, &Documents);
	Documents.VSplitLeft(TAB, &NewTab, &Documents);
	Documents.VSplitLeft(GAP, nullptr, &Documents);
	Documents.VSplitLeft(TAB, &Open, &Documents);
	Documents.VSplitLeft(GAP, nullptr, &Documents);
	DoMapTabs(Documents);

	static int s_Command;
	if(DoButton_Editor(&s_Command, Command.w >= 2 * ROW ? "Ctrl+K" : "K", 0, &Command, BUTTONFLAG_LEFT, Localize("Find an editor command.", "Editor")))
		m_Prompt.SetActive();

	static int s_New, s_Open, s_Save, s_Play;
	if(DoButton_QmIcon(&s_New, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &NewTab, BUTTONFLAG_LEFT, m_QuickActionNewMap.Description(), IGraphics::CORNER_ALL))
		m_QuickActionNewMap.Call();
	if(DoButton_QmIcon(&s_Open, EQmIcon::FOLDER_OPEN, FONT_ICON_FOLDER_OPEN, 0, &Open, BUTTONFLAG_LEFT, Localize("[Ctrl+O / Ctrl+L] Open a map for editing.", "Editor"), IGraphics::CORNER_ALL))
		OpenMapDialog();
	const bool Saving = IsSaving(Map());
	const bool CanTest = !Saving && !Map()->m_Modified && str_startswith(Map()->m_aFilename, "maps/");
	const auto Action = [&](const void *pId, CUIRect Button, const char *pLabel, const char *pTip, bool Enabled, bool Primary) {
		const bool Hot = Enabled && Ui()->HotItem() == pId;
		const ColorRGBA Fill = Primary ? Accent() : Hot ? Style::HOVER :
								  Style::CONTROL;
		Button.Draw(Primary && Hot ? CompositeUiSurface(OnAccent().WithAlpha(0.10f), Fill) : Fill, IGraphics::CORNER_ALL, Style::RADIUS);
		SLabelProperties Props;
		Props.m_MaxWidth = Button.w - GAP;
		Props.m_EllipsisAtEnd = true;
		Props.SetColor(Primary ? OnAccent() : Enabled ? Style::PRIMARY :
								Style::DISABLED);
		const CUiScopedTextRenderState TextState(*TextRender());
		TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
		Ui()->DoLabel(&Button, pLabel, ui_token::font::SMALL, TEXTALIGN_MC, Props);
		return DoButtonLogic(pId, Enabled ? 0 : -1, &Button, BUTTONFLAG_LEFT, pTip) && Enabled;
	};
	if(Action(&s_Save, Save, Localize("Save", "Editor"), Localize("[Ctrl+S] Save the current map.", "Editor"), !Saving, !Saving && !CanTest))
		SaveCurrentMap();
	if(Action(&s_Play, Play, Localize("Playtest", "Editor"), CanTest ? m_QuickActionTestMapLocally.Description() : Localize("Save the map in maps/ before playtesting.", "Editor"), CanTest, CanTest))
		m_QuickActionTestMapLocally.Call();
	return Toolbar;
}

void CEditor::RenderWorkspaceToolbar(const SLayout &Layout, CUIRect Toolbar)
{
	if(Layout.m_Toolbar.h > 0.0f)
	{
		Panel(this, Layout.m_Toolbar, true);
		Layout.m_Toolbar.VMargin(INSET, &Toolbar);
		Toolbar.HMargin(GAP / 2, &Toolbar);
	}
	if(m_Mode == MODE_IMAGES)
	{
		DoToolbarImages(Toolbar);
		return;
	}
	if(m_Mode == MODE_SOUNDS)
	{
		DoToolbarSounds(Toolbar);
		return;
	}

	SCommands Commands;
	Commands.m_Top = Toolbar;
	if(m_Canvas.m_Zoom.w > 0.0f)
	{
		Dock(this, m_Canvas.m_Zoom);
		m_Canvas.m_Zoom.Margin(GAP / 2, &Commands.m_Zoom);
	}
	CUIRect Lower;
	Layout.m_Tree.Margin(INSET, &Lower);
	Lower.HSplitBottom(SWATCHES, nullptr, &Lower);
	CUIRect Rule{Lower.x, Lower.y - GAP, Lower.w, 0.6f};
	Rule.Draw(Style::EDGE, IGraphics::CORNER_NONE, 0);
	Commands.m_Transform = Row(Lower);
	Commands.m_Colors = Row(Lower);
	Layout.m_Tools.VMargin(INSET, &Commands.m_Options);
	Commands.m_Options.HSplitTop(HEADER, nullptr, &Commands.m_Options);
	Commands.m_Options.HSplitTop(ROW, &Commands.m_Options, nullptr);
	DoToolbarLayers(Commands);

	if(m_Canvas.m_Navigator.w > 0.0f)
		RenderNavigator(Layout.m_View, m_Canvas.m_Navigator);
	if(m_Canvas.m_Context.w > 0.0f)
		m_DrawingTools.RenderContext(this, m_Canvas.m_Context);
	m_DrawingTools.RenderRail(this, Layout.m_Rail);
	RenderInspector(Layout.m_Tools);
}

void CEditor::RenderModebar(CUIRect View)
{
	const char *apNames[] = {Localize("Layers", "Editor"), Localize("Images", "Editor"), Localize("Sounds", "Editor")};
	const char *apTips[] = {Localize("Go to layers management.", "Editor"), Localize("Go to images management.", "Editor"), Localize("Go to sounds management.", "Editor")};
	const EQmIcon aIcons[] = {EQmIcon::LAYER_GROUP, EQmIcon::IMAGE, EQmIcon::MUSIC};
	const char *apIcons[] = {FONT_ICON_LAYER_GROUP, FONT_ICON_IMAGE, FONT_ICON_MUSIC};
	static int s_aIds[NUM_MODES];
	for(int i = 0; i < NUM_MODES; ++i)
	{
		const CUIRect Button = Column(View, i, NUM_MODES);
		const bool Active = m_Mode == i;
		const bool Hot = Ui()->HotItem() == &s_aIds[i];
		if(Hot)
			Button.Draw(Style::CONTROL, IGraphics::CORNER_ALL, Style::RADIUS);
		SLabelProperties Props;
		Props.SetColor(Active || Hot ? Style::PRIMARY : Style::SECONDARY);
		Props.m_MaxWidth = Button.w;
		Props.m_EllipsisAtEnd = true;
		if(Button.w < 2 * ROW)
			Ui()->DoLabel_QmIcon(&Button, aIcons[i], apIcons[i], ui_token::font::BODY, TEXTALIGN_MC, Props);
		else
			Ui()->DoLabel(&Button, apNames[i], ui_token::font::SMALL, TEXTALIGN_MC, Props);
		if(Active)
		{
			CUIRect Bar{Button.x + GAP, Button.y + Button.h + 1, Button.w - 2 * GAP, 1.5f};
			Bar.Draw(Accent(), IGraphics::CORNER_ALL, 0.75f);
		}
		if(DoButtonLogic(&s_aIds[i], Active, &Button, BUTTONFLAG_LEFT, apTips[i]))
			m_Mode = i;
	}
	if(m_Dialog == DIALOG_NONE && !CLineInput::GetActiveInput())
	{
		if(Input()->KeyPress(KEY_LEFT))
			m_Mode = (m_Mode + NUM_MODES - 1) % NUM_MODES;
		else if(Input()->KeyPress(KEY_RIGHT))
			m_Mode = (m_Mode + 1) % NUM_MODES;
	}
}

void CEditor::RenderWorkspaceSidebar(CUIRect Tree, CUIRect View)
{
	Tree.Margin(INSET, &Tree);
	CUIRect ModeBar = Row(Tree, TAB, INSET);
	if(m_Mode != MODE_LAYERS)
	{
		CUIRect Type;
		ModeBar.VSplitLeft(std::min(RAIL, Ui()->Screen()->w * 0.08f), &Type, &ModeBar);
		Title(this, Type, m_Mode == MODE_IMAGES ? "PNG" : "Opus");
	}
	if(m_Mentions || m_IngameMoved)
	{
		char aWarning[96];
		if(m_Mentions == 1)
			str_copy(aWarning, Localize("1 new mention", "Editor"));
		else if(m_Mentions > 9)
			str_copy(aWarning, Localize("9+ new mentions", "Editor"));
		else if(m_Mentions > 1)
			str_format(aWarning, sizeof(aWarning), Localize("%d new mentions", "Editor"), m_Mentions);
		else
			str_copy(aWarning, Localize("Moved ingame", "Editor"));
		Label(this, Row(Tree), aWarning);
		if(m_Mentions && m_IngameMoved)
			Label(this, Row(Tree), Localize("Moved ingame", "Editor"));
	}

	if(m_Mode != MODE_LAYERS && m_LayerPanelState.m_Search.IsActive())
		Ui()->ReleaseActiveTextInput(&m_LayerPanelState.m_Search);
	if(m_Mode == MODE_LAYERS)
	{
		Tree.HSplitBottom(SWATCHES + GAP, &Tree, nullptr);
		if(Tree.h > 5 * ROW)
		{
			const CUIRect New = Row(Tree);
			CQuickAction *apActions[] = {&m_QuickActionAddGroup, &m_QuickActionAddTileLayer, &m_QuickActionAddQuadsLayer};
			const char *apLabels[] = {Localize("+ Group", "Editor"), Localize("+ Tiles", "Editor"), Localize("+ Quad", "Editor")};
			static int s_aButtons[3];
			for(int i = 0; i < 3; i++)
			{
				CQuickAction &Action = *apActions[i];
				const CUIRect Button = Column(New, i, 3);
				if(DoButton_Ex(&s_aButtons[i], apLabels[i], 0, &Button, BUTTONFLAG_LEFT, Action.Description(), IGraphics::CORNER_ALL))
					Action.Call();
			}
			// 把特殊图层固定在树下方，切换分组时不移动光标下的图层行。
			if(Tree.h >= 10 * ROW && Map()->SelectedGroup() == Map()->m_pGameGroup)
			{
				CUIRect Actions;
				Tree.HSplitBottom(3 * TAB + GAP, &Tree, &Actions);
				Row(Actions, 0.6f, GAP - 0.6f).Draw(Style::EDGE, IGraphics::CORNER_NONE, 0);
				Title(this, Row(Actions), Localize("Special layers", "Editor"));
				RenderPhysicsLayers(Row(Actions, 2 * ROW + GAP));
			}
			Row(Tree, 0.6f, GAP - 0.6f).Draw(Style::DIVIDER, IGraphics::CORNER_NONE, 0);
		}
		RenderLayers(Tree);
	}
	else if(m_Mode == MODE_IMAGES)
	{
		RenderImagesList(Tree);
		RenderSelectedImage(View);
	}
	else if(m_Mode == MODE_SOUNDS)
		RenderSounds(Tree);

	const bool Image = m_Mode == MODE_IMAGES;
	if((Image && !Map()->SelectedImage()) || m_Mode == MODE_SOUNDS)
	{
		const auto pSound = m_Mode == MODE_SOUNDS ? Map()->SelectedSound() : nullptr;
		const float Width = std::min(16 * ROW, View.w - 2 * INSET);
		const float Height = 5 * ROW;
		if(Width > 6 * ROW && Height <= View.h)
		{
			CUIRect Card{View.Center().x - Width / 2, View.Center().y - Height / 2, Width, Height};
			Dock(this, Card);
			Card.Margin(INSET, &Card);
			Title(this, Row(Card), Image ? Localize("Images", "Editor") : Localize("Sounds", "Editor"));
			if(pSound)
			{
				Label(this, Row(Card), pSound->m_aName, true);
				Label(this, Row(Card), Localize("Use the playback controls above to preview the sound.", "Editor"), false, true);
			}
			else
			{
				Label(this, Row(Card), Image ? Localize("Load a PNG to use on a tile or quad layer.", "Editor") : Localize("Load an Opus file to use on a sound layer.", "Editor"), false, true);
				static int s_Add;
				const CUIRect Add = Row(Card, TAB);
				if(DoButton_Editor(&s_Add, Image ? Localize("Add image", "Editor") : Localize("Add sound", "Editor"), 1, &Add, BUTTONFLAG_LEFT, nullptr))
				{
					if(Image)
						m_QuickActionAddImage.Call();
					else
						m_FileBrowser.ShowFileDialog(IStorage::TYPE_ALL, CFileBrowser::EFileType::SOUND, Localize("Add sound", "Editor"), Localize("Add", "Editor"), "mapres", "", AddSound, this);
				}
			}
		}
	}
	RenderModebar(ModeBar);
}

void CEditor::RenderPhysicsLayers(CUIRect Area)
{
	struct SPhysics
	{
		CLayer *m_pLayer;
		CQuickAction *m_pCreate;
		const char *m_pLabel;
	};
	SPhysics aPhysics[] = {
		{Map()->m_pFrontLayer.get(), &m_QuickActionAddFrontLayer, Localize("Front", "Editor")},
		{Map()->m_pTeleLayer.get(), &m_QuickActionAddTeleLayer, Localize("Tele", "Editor")},
		{Map()->m_pSpeedupLayer.get(), &m_QuickActionAddSpeedupLayer, Localize("Speedup", "Editor")},
		{Map()->m_pSwitchLayer.get(), &m_QuickActionAddSwitchLayer, Localize("Switch", "Editor layer type")},
		{Map()->m_pTuneLayer.get(), &m_QuickActionAddTuneLayer, Localize("Tune", "Editor")},
	};
	static int s_aIds[std::size(aPhysics)];
	const CUIRect First = Row(Area);
	for(int i = 0; i < (int)std::size(aPhysics); ++i)
	{
		const auto &Entry = aPhysics[i];
		const CUIRect Button = i < 3 ? Column(First, i, 3) : Column(Area, i - 3, 2);
		char aTitle[64];
		str_format(aTitle, sizeof(aTitle), "%s %s", Entry.m_pLayer ? "•" : "+", Entry.m_pLabel);
		const bool Selected = Entry.m_pLayer && Map()->SelectedLayer(0).get() == Entry.m_pLayer;
		if(!DoButton_Editor(&s_aIds[i], aTitle, Selected, &Button, BUTTONFLAG_LEFT, Entry.m_pLayer ? Entry.m_pLabel : Entry.m_pCreate->Description()))
			continue;
		if(!Entry.m_pLayer)
		{
			if(!Entry.m_pCreate->Disabled())
				Entry.m_pCreate->Call();
			return;
		}
		const auto &vpLayers = Map()->m_pGameGroup->m_vpLayers;
		for(size_t Index = 0; Index < vpLayers.size(); ++Index)
		{
			if(vpLayers[Index].get() == Entry.m_pLayer)
			{
				Map()->SelectLayer((int)Index);
				m_LayerPanelState.m_ScrollToSelectionNext = true;
				return;
			}
		}
	}
}

void CEditor::RenderNavigator(CUIRect View, CUIRect Frame)
{
	if(!Map()->m_pGameLayer)
		return;
	const CLayerGame &Game = *Map()->m_pGameLayer;
	if(Game.m_Width < 1 || Game.m_Height < 1)
		return;
	Dock(this, Frame);
	CUIRect Area;
	Frame.Margin(GAP, &Area);
	const float Scale = std::min(Area.w / Game.m_Width, Area.h / Game.m_Height);
	const vec2 Size = vec2(Game.m_Width, Game.m_Height) * Scale;
	const vec2 Start = Area.Center() - Size / 2.0f;
	const CUIRect MapRect{Start.x, Start.y, Size.x, Size.y};
	MapRect.Draw(Style::CONTROL, IGraphics::CORNER_NONE, 0.0f);

	// 大图只采样缩略图分辨率内的格子。将连续地形合为一段，不按地图大小分配内存。
	const int Step = std::max(1, (int)std::ceil(1.0f / Scale));
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(ui_token::color::TEXT_SECONDARY);
	for(int Y = 0; Y < Game.m_Height; Y += Step)
	{
		int First = -1;
		for(int X = 0; X < Game.m_Width + Step; X += Step)
		{
			const bool Solid = X < Game.m_Width && Game.m_pTiles[Y * Game.m_Width + X].m_Index != TILE_AIR;
			if(Solid && First < 0)
				First = X;
			if(Solid || First < 0)
				continue;
			IGraphics::CQuadItem Span(Start.x + First * Scale, Start.y + Y * Scale, (std::min(Game.m_Width, X) - First) * Scale, std::min(Step, Game.m_Height - Y) * Scale);
			Graphics()->QuadsDrawTL(&Span, 1);
			First = -1;
		}
	}
	Graphics()->QuadsEnd();

	float aBounds[4];
	Map()->m_pGameGroup->Mapping(aBounds);
	const CUIRect &Screen = *Ui()->Screen();
	const vec2 WorldPerUnit = vec2((aBounds[2] - aBounds[0]) / Screen.w, (aBounds[3] - aBounds[1]) / Screen.h);
	const vec2 Origin(aBounds[0], aBounds[1]);
	const vec2 TopLeft = (Origin + View.TopLeft() * WorldPerUnit) * (Scale / 32.0f);
	const vec2 BottomRight = TopLeft + View.Size() * WorldPerUnit * (Scale / 32.0f);
	const float X0 = Start.x + std::clamp(TopLeft.x, 0.0f, Size.x);
	const float Y0 = Start.y + std::clamp(TopLeft.y, 0.0f, Size.y);
	const float X1 = Start.x + std::clamp(BottomRight.x, 0.0f, Size.x);
	const float Y1 = Start.y + std::clamp(BottomRight.y, 0.0f, Size.y);
	if(X1 > X0 && Y1 > Y0)
	{
		Graphics()->TextureClear();
		Graphics()->LinesBegin();
		Graphics()->SetColor(Accent());
		IGraphics::CLineItem aEdges[] = {{X0, Y0, X1, Y0}, {X1, Y0, X1, Y1}, {X1, Y1, X0, Y1}, {X0, Y1, X0, Y0}};
		Graphics()->LinesDraw(aEdges, std::size(aEdges));
		Graphics()->LinesEnd();
	}

	const void *pId = &m_ShowNavigator;
	if(Ui()->MouseHovered(&Frame) && !Ui()->IsPopupOpen() && m_Dialog == DIALOG_NONE)
	{
		Ui()->SetHotItem(pId);
		UpdateTooltip(pId, &Frame, Localize("Drag to navigate the game layer.", "Editor"));
		if(Ui()->CheckActiveItem(nullptr) && Ui()->MouseButtonClicked(0))
			Ui()->SetActiveItem(pId);
	}
	if(Ui()->CheckActiveItem(pId))
	{
		if(!Ui()->MouseButton(0))
			Ui()->SetActiveItem(nullptr);
		else
		{
			const vec2 Point = Ui()->MousePos() - Start;
			const vec2 Target(std::clamp(Point.x, 0.0f, Size.x), std::clamp(Point.y, 0.0f, Size.y));
			MapView()->OffsetWorld(Target * (32.0f / Scale) - Origin - View.Center() * WorldPerUnit);
		}
	}
}

void CEditor::OpenWorkspaceGuide()
{
	static SPopupMenuId s_Guide;
	CUIRect Panel = *Ui()->Screen();
	const float Width = std::min(32 * ROW, Panel.w - 2 * INSET);
	const float Height = std::min(21 * ROW, Panel.h - 2 * INSET);
	auto Props = PopupProperties();
	Props.m_BlockUnderlyingScroll = true;
	Props.m_BlockUnderlyingPointerInput = true;
	Ui()->DoPopupMenu(&s_Guide, Panel.Center().x - Width / 2, Panel.Center().y - Height / 2, Width, Height, this, PopupWorkspaceGuide, Props);
}

CUi::EPopupMenuFunctionResult CEditor::PopupWorkspaceGuide(void *pContext, CUIRect View, bool Active)
{
	auto *pEditor = static_cast<CEditor *>(pContext);
	View.Margin(INSET, &View);
	CUIRect Header = Row(View, TAB, INSET);
	CUIRect Close;
	Header.VSplitRight(TAB, &Header, &Close);
	static int s_Close;
	if(pEditor->DoButton_Editor(&s_Close, "×", 0, &Close, BUTTONFLAG_LEFT, Localize("Close", "Editor")))
		return CUi::POPUP_CLOSE_CURRENT;
	CUIRect Mark;
	Header.VSplitLeft(GAP, &Mark, &Header);
	Mark.HMargin(GAP, &Mark);
	Mark.Draw(Accent(), IGraphics::CORNER_ALL, GAP * 0.5f);
	Header.VSplitLeft(INSET, nullptr, &Header);
	Label(pEditor, Header, Localize("First map and shortcuts", "Editor"), true);

	const char *apSteps[] = {
		Localize("1. On Game, pick a hookable tile. Drag with F to draw the ground.", "Editor"),
		Localize("2. Put a spawn above the ground. Place start and finish lines across the route.", "Editor"),
		Localize("3. Generate grass, save in maps/ and choose Playtest.", "Editor")};
	const float LineHeight = std::min(TAB, (View.h - INSET * 2) / 14);
	for(const char *pStep : apSteps)
		Label(pEditor, Row(View, LineHeight, 0), pStep);
	View.HSplitTop(INSET, nullptr, &View);
	Row(View, 0.5f, INSET).Draw(Style::EDGE, IGraphics::CORNER_NONE, 0);
	struct SShortcut
	{
		const char *m_pKeys;
		const char *m_pLabel;
	};
	const SShortcut aShortcuts[] = {
		{"B / E", Localize("Brush / eraser", "Editor")},
		{"M", Localize("Select · Enter copies, Delete clears", "Editor")},
		{"I", Localize("Pick a tile · right drag grabs a region", "Editor")},
		{"G", Localize("Bucket · Shift replaces all matches", "Editor")},
		{"F / L", Localize("Fill rectangle / line", "Editor")},
		{"U / J", Localize("Drag shape / stamp by size", "Editor")},
		{"V", Localize("Fade", "Editor")},
		{"P", Localize("Hold for the full tile picker", "Editor")},
		{"Shift+I", Localize("Solo selected layers", "Editor")},
		{"Ctrl+1 / 1", Localize("Store / recall brush 1", "Editor")},
		{"X / Y", Localize("Flip brush horizontally / vertically", "Editor")},
		{"R / Shift+R", Localize("Rotate brush right / left", "Editor")},
		{"Q / Ctrl+Q", Localize("Edit / add quad", "Editor")},
		{"Ctrl+D", Localize("Duplicate quads or toggle tile overwrite", "Editor")},
		{"Space / H", Localize("Drag to pan", "Editor")},
		{"0 / Tab", Localize("Fit map / hide panels", "Editor")},
		{"Ctrl+G", Localize("Toggle grid", "Editor")},
		{"Ctrl+Z / Ctrl+Y", Localize("Undo / redo", "Editor")},
		{"Ctrl+K / Ctrl+P", Localize("Find an editor command.", "Editor")},
		{"Ctrl+O / Ctrl+S", Localize("Open / save map", "Editor")},
		{"Esc", Localize("Cancel tool / clear brush / exit", "Editor")},
		{"F1", Localize("Open the mapping wiki in your browser", "Editor")}};
	constexpr size_t Rows = std::size(aShortcuts) / 2;
	for(size_t i = 0; i < Rows; ++i)
	{
		CUIRect Line = Row(View, LineHeight, 0);
		if(i % 2 == 0)
			Line.Draw(Style::CONTROL, IGraphics::CORNER_ALL, Style::RADIUS);
		for(int Col = 0; Col < 2; ++Col)
		{
			const auto &Shortcut = aShortcuts[Col * Rows + i];
			CUIRect Item = Column(Line, Col, 2);
			Item.VMargin(GAP, &Item);
			CUIRect Key;
			Item.VSplitLeft(std::min(4 * ROW, Item.w * 0.34f), &Key, &Item);
			SLabelProperties Props;
			Props.m_MaxWidth = Key.w - GAP;
			Props.SetColor(Accent());
			pEditor->Ui()->DoLabel(&Key, Shortcut.m_pKeys, ui_token::font::SMALL, TEXTALIGN_ML, Props);
			Label(pEditor, Item, Shortcut.m_pLabel);
		}
	}
	return CUi::POPUP_KEEP_OPEN;
}
