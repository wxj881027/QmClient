/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "editor.h"

#include "auto_map.h"
#include "collab_camera.h"
#include "collab_join.h"
#include "editor_actions.h"
#include "entity_bg_export.h"

#include <base/color.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/filecollection.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/UiProgressRing.h>
#include <game/client/components/camera.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/editor/editor_history.h>
#include <game/editor/mapitems/image.h>
#include <game/editor/mapitems/sound.h>
#include <game/localization.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace FontIcons;

static constexpr const char *QM_EDITOR_COLLAB_WS_URL = "wss://qmclient.icu/ws/editor";
static constexpr const char *QM_EDITOR_COLLAB_SNAPSHOT_PATH = qm_storage::EDITOR_COLLAB_SNAPSHOT_FILE;
static constexpr const char *QM_EDITOR_COLLAB_INCOMING_PATH = qm_storage::EDITOR_COLLAB_INCOMING_FILE;
static constexpr int QM_EDITOR_COLLAB_MAX_MEMBERS = 4;
static constexpr int QM_EDITOR_COLLAB_PUSH_DELAY_MS = 1000;
static constexpr int QM_EDITOR_COLLAB_MAX_MAP_BYTES = 18 * 1024 * 1024;
static constexpr int QM_EDITOR_COLLAB_MAX_RESPONSE_BYTES = 32 * 1024 * 1024;

CEditor::CEditor() :
#define REGISTER_QUICK_ACTION(name, text, callback, disabled, active, button_color, description) m_QuickAction##name(text, description, callback, disabled, active, button_color),
#include <game/editor/quick_actions.h>
#undef REGISTER_QUICK_ACTION
	m_MapSettingsBackend()
{
	m_EntitiesTexture.Invalidate();
	m_FrontTexture.Invalidate();
	m_TeleTexture.Invalidate();
	m_SpeedupTexture.Invalidate();
	m_SwitchTexture.Invalidate();
	m_TuneTexture.Invalidate();

	m_Mode = MODE_LAYERS;
	m_Dialog = 0;

	m_BrushColorEnabled = true;

	m_aFilenamePendingLoad[0] = '\0';

	m_PopupEventActivated = false;
	m_PopupEventWasActivated = false;

	m_ToolbarPreviewSound = -1;

	m_SelectEntitiesImage = "DDNet";

	m_ShowMousePointer = true;

	m_GuiActive = true;

	m_ShowTileInfo = SHOW_TILE_OFF;

	for(size_t i = 0; i < std::size(m_aSavedColors); ++i)
	{
		m_aSavedColors[i] = color_cast<ColorRGBA>(ColorHSLA(i / (float)std::size(m_aSavedColors), 1.0f, 0.5f));
	}

	m_CheckerTexture.Invalidate();
	for(auto &CursorTexture : m_aCursorTextures)
		CursorTexture.Invalidate();

	m_CursorType = CURSOR_NORMAL;

	// DDRace

	m_TeleNumber = 1;
	m_TeleCheckpointNumber = 1;
	m_ViewTeleNumber = 0;

	m_TuningNumber = 1;
	m_ViewTuning = 0;

	m_SwitchNumber = 1;
	m_SwitchDelay = 0;
	m_ViewSwitch = 0;
	m_SpeedupForce = 50;
	m_SpeedupMaxSpeed = 0;
	m_SpeedupAngle = 0;
	m_LargeLayerWasWarned = false;
	m_PreventUnusedTilesWasWarned = false;
	m_AllowPlaceUnusedTiles = EUnusedEntities::NOT_ALLOWED;
	m_BrushDrawDestructive = true;
}

CEditor::~CEditor()
{
	Ui()->OnReset();
	// 界面只借用这些消息弹窗上下文。
	for(const auto &Entry : m_PopupMessageContexts)
		delete Entry.second;
	m_TileartImageInfo.Free();
	m_QuadArtImageInfo.Free();
}

static const char *const CURVE_TYPE_NAMES_SHORT[] = {
	Localizable("N", "Editor"),
	Localizable("L", "Editor"),
	Localizable("S", "Editor"),
	Localizable("F", "Editor"),
	Localizable("M", "Editor"),
	Localizable("B", "Editor bezier curve abbreviation")};
static_assert(std::size(CURVE_TYPE_NAMES_SHORT) == NUM_CURVETYPES);

static const char *CurveTypeNameShort(int CurveType)
{
	if(0 <= CurveType && CurveType < (int)std::size(CURVE_TYPE_NAMES_SHORT))
		return Localize(CURVE_TYPE_NAMES_SHORT[CurveType], CurveType == CURVETYPE_BEZIER ? "Editor bezier curve abbreviation" : "Editor");
	return "!?";
}

static const json_value *EditorCollabJsonField(const json_value *pObject, const char *pName)
{
	if(!pObject || pObject->type != json_object)
		return &json_value_none;
	return json_object_get(pObject, pName);
}

static const char *EditorCollabJsonString(const json_value *pObject, const char *pName)
{
	const json_value *pValue = EditorCollabJsonField(pObject, pName);
	return pValue->type == json_string ? json_string_get(pValue) : "";
}

static int EditorCollabJsonInt(const json_value *pObject, const char *pName, int Default)
{
	const json_value *pValue = EditorCollabJsonField(pObject, pName);
	return pValue->type == json_integer ? json_int_get(pValue) : Default;
}

static bool EditorCollabJsonOk(const json_value *pObject)
{
	const json_value *pValue = EditorCollabJsonField(pObject, "ok");
	return pValue->type != json_boolean || json_boolean_get(pValue);
}

static const char *VANILLA_IMAGES[] = {
	"bg_cloud1",
	"bg_cloud2",
	"bg_cloud3",
	"desert_doodads",
	"desert_main",
	"desert_mountains",
	"desert_mountains2",
	"desert_sun",
	"generic_deathtiles",
	"generic_unhookable",
	"grass_doodads",
	"grass_main",
	"jungle_background",
	"jungle_deathtiles",
	"jungle_doodads",
	"jungle_main",
	"jungle_midground",
	"jungle_unhookables",
	"moon",
	"mountains",
	"snow",
	"stars",
	"sun",
	"winter_doodads",
	"winter_main",
	"winter_mountains",
	"winter_mountains2",
	"winter_mountains3"};

bool CEditor::IsVanillaImage(const char *pImage)
{
	return std::any_of(std::begin(VANILLA_IMAGES), std::end(VANILLA_IMAGES), [pImage](const char *pVanillaImage) { return str_comp(pImage, pVanillaImage) == 0; });
}

bool CEditor::CallbackOpenMap(const char *pFilename, int StorageType, void *pUser)
{
	CEditor *pEditor = (CEditor *)pUser;
	if(pEditor->Load(pFilename, StorageType))
	{
		pEditor->Map()->m_ValidSaveFilename = StorageType == IStorage::TYPE_SAVE && pEditor->m_FileBrowser.IsValidSaveFilename();
		if(pEditor->m_Dialog == DIALOG_FILE)
		{
			pEditor->OnDialogClose();
		}
		return true;
	}
	else
	{
		pEditor->ShowFileDialogError(Localize("Failed to load map from file '%s'.", "Editor"), pFilename);
		return false;
	}
}

bool CEditor::CallbackAppendMap(const char *pFilename, int StorageType, void *pUser)
{
	CEditor *pEditor = (CEditor *)pUser;
	const auto &&ErrorHandler = [pEditor](const char *pErrorMessage) {
		pEditor->ShowFileDialogError("%s", pErrorMessage);
		log_error("editor/append", "%s", pErrorMessage);
	};
	if(pEditor->Map()->Append(pFilename, StorageType, false, ErrorHandler))
	{
		pEditor->OnDialogClose();
		return true;
	}
	else
	{
		pEditor->ShowFileDialogError(Localize("Failed to load map from file '%s'.", "Editor"), pFilename);
		return false;
	}
}

bool CEditor::CallbackSaveMap(const char *pFilename, int StorageType, void *pUser)
{
	dbg_assert(StorageType == IStorage::TYPE_SAVE, "Saving only allowed for IStorage::TYPE_SAVE");

	CEditor *pEditor = static_cast<CEditor *>(pUser);

	CEditorMap *pCloseMap = pEditor->m_pCloseMapAfterSave;
	pEditor->m_pCloseMapAfterSave = nullptr;
	if(pCloseMap != nullptr && pCloseMap != pEditor->Map())
	{
		log_error("editor/save", "close-after-save target map changed, aborting save");
		pEditor->OnDialogClose();
		return false;
	}

	// Save map to specified file
	if(pEditor->Save(pFilename))
	{
		if(pEditor->Map()->m_aFilename != pFilename)
		{
			str_copy(pEditor->Map()->m_aFilename, pFilename);
		}
		pEditor->Map()->m_ValidSaveFilename = true;
		pEditor->Map()->m_Modified = false;
		pEditor->UpdateMapDisplayNames();
	}
	else
	{
		pEditor->ShowFileDialogError(Localize("Failed to save map to file '%s'.", "Editor"), pFilename);
		return false;
	}

	// Also update autosave if it's older than half the configured autosave interval, so we also have periodic backups.
	const float Time = pEditor->Client()->GlobalTime();
	if(g_Config.m_EdAutosaveInterval > 0 && pEditor->Map()->m_LastSaveTime < Time && Time - pEditor->Map()->m_LastSaveTime > 30 * g_Config.m_EdAutosaveInterval)
	{
		const auto &&ErrorHandler = [pEditor](const char *pErrorMessage) {
			pEditor->ShowFileDialogError("%s", pErrorMessage);
			log_error("editor/autosave", "%s", pErrorMessage);
		};
		if(!pEditor->Map()->PerformAutosave(ErrorHandler))
			return false;
	}

	if(pCloseMap != nullptr)
		pCloseMap->m_CloseOnSave = true;

	pEditor->OnDialogClose();
	return true;
}

bool CEditor::CallbackSaveCopyMap(const char *pFilename, int StorageType, void *pUser)
{
	dbg_assert(StorageType == IStorage::TYPE_SAVE, "Saving only allowed for IStorage::TYPE_SAVE");

	CEditor *pEditor = static_cast<CEditor *>(pUser);

	if(pEditor->Save(pFilename))
	{
		pEditor->OnDialogClose();
		return true;
	}
	else
	{
		pEditor->ShowFileDialogError(Localize("Failed to save map to file '%s'.", "Editor"), pFilename);
		return false;
	}
}

bool CEditor::CallbackExportEntityBg(const char *pFilename, int StorageType, void *pUser)
{
	dbg_assert(StorageType == IStorage::TYPE_SAVE, "Exporting only allowed for IStorage::TYPE_SAVE");

	CEditor *pEditor = static_cast<CEditor *>(pUser);
	pEditor->OnDialogClose();
	pEditor->StartEntityBgExport(pFilename);
	return true;
}

bool CEditor::CallbackSaveImage(const char *pFilename, int StorageType, void *pUser)
{
	dbg_assert(StorageType == IStorage::TYPE_SAVE, "Saving only allowed for IStorage::TYPE_SAVE");

	CEditor *pEditor = static_cast<CEditor *>(pUser);

	const auto pImg = pEditor->Map()->SelectedImage();
	if(!pImg || !pImg->m_pData)
	{
		pEditor->ShowFileDialogError(Localize("Exporting is not possible because the image could not be loaded.", "Editor"));
		return false;
	}

	if(CImageLoader::SavePng(pEditor->Storage()->OpenFile(pFilename, IOFLAG_WRITE, StorageType), pFilename, *pImg))
	{
		pEditor->OnDialogClose();
		return true;
	}
	else
	{
		pEditor->ShowFileDialogError(Localize("Failed to write image to file '%s'.", "Editor"), pFilename);
		return false;
	}
}

bool CEditor::CallbackSaveSound(const char *pFilename, int StorageType, void *pUser)
{
	dbg_assert(StorageType == IStorage::TYPE_SAVE, "Saving only allowed for IStorage::TYPE_SAVE");

	CEditor *pEditor = static_cast<CEditor *>(pUser);

	const auto pSound = pEditor->Map()->SelectedSound();
	if(!pSound || !pSound->m_pData || pSound->m_DataSize == 0)
	{
		pEditor->ShowFileDialogError(Localize("Exporting is not possible because the sound could not be loaded.", "Editor"));
		return false;
	}

	IOHANDLE File = pEditor->Storage()->OpenFile(pFilename, IOFLAG_WRITE, StorageType);
	if(!File)
	{
		pEditor->ShowFileDialogError(Localize("Failed to open file '%s'.", "Editor"), pFilename);
		return false;
	}
	const bool WroteAll = io_write(File, pSound->m_pData, pSound->m_DataSize) == pSound->m_DataSize;
	const bool Closed = io_close(File) == 0;
	if(!WroteAll || !Closed)
	{
		pEditor->ShowFileDialogError(Localize("Failed to write sound to file '%s'.", "Editor"), pFilename);
		return false;
	}
	pEditor->OnDialogClose();
	return true;
}

bool CEditor::CallbackCustomEntities(const char *pFilename, int StorageType, void *pUser)
{
	CEditor *pEditor = (CEditor *)pUser;

	char aBuf[IO_MAX_PATH_LENGTH];
	IStorage::StripPathAndExtension(pFilename, aBuf, sizeof(aBuf));

	if(std::find(pEditor->m_vSelectEntitiesFiles.begin(), pEditor->m_vSelectEntitiesFiles.end(), std::string(aBuf)) != pEditor->m_vSelectEntitiesFiles.end())
	{
		pEditor->ShowFileDialogError(Localize("Custom entities cannot have the same name as default entities.", "Editor"));
		return false;
	}

	CImageInfo ImgInfo;
	if(!pEditor->Graphics()->LoadPng(ImgInfo, pFilename, StorageType))
	{
		pEditor->ShowFileDialogError(Localize("Failed to load image from file '%s'.", "Editor"), pFilename);
		return false;
	}

	const auto Texture = pEditor->Graphics()->LoadTextureRawMove(ImgInfo, pEditor->GetTextureUsageFlag(), pFilename);
	if(!Texture.IsValid())
	{
		pEditor->ShowFileDialogError(Localize("Failed to load image from file '%s'.", "Editor"), pFilename);
		return false;
	}

	pEditor->m_SelectEntitiesImage = aBuf;
	pEditor->m_AllowPlaceUnusedTiles = EUnusedEntities::ALLOWED_IMPLICIT;
	pEditor->m_PreventUnusedTilesWasWarned = false;

	pEditor->Graphics()->UnloadTexture(&pEditor->m_EntitiesTexture);
	pEditor->m_EntitiesTexture = Texture;

	pEditor->OnDialogClose();
	return true;
}

void CEditor::DoAudioPreview(CUIRect View, const void *pPlayPauseButtonId, const void *pStopButtonId, const void *pSeekBarId, int SampleId)
{
	CUIRect Button, SeekBar;
	// play/pause button
	{
		View.VSplitLeft(View.h, &Button, &View);
		if(DoButton_QmIcon(pPlayPauseButtonId, Sound()->IsPlaying(SampleId) ? EQmIcon::PAUSE : EQmIcon::PLAY, Sound()->IsPlaying(SampleId) ? FONT_ICON_PAUSE : FONT_ICON_PLAY, 0, &Button, BUTTONFLAG_LEFT, Localize("Play/pause audio preview.", "Editor"), IGraphics::CORNER_ALL) ||
			(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_SPACE)))
		{
			if(Sound()->IsPlaying(SampleId))
			{
				Sound()->Pause(SampleId);
			}
			else
			{
				if(SampleId != m_ToolbarPreviewSound && m_ToolbarPreviewSound >= 0 && Sound()->IsPlaying(m_ToolbarPreviewSound))
					Sound()->Pause(m_ToolbarPreviewSound);

				Sound()->Play(CSounds::CHN_GUI, SampleId, ISound::FLAG_PREVIEW, 1.0f);
			}
		}
	}
	// stop button
	{
		View.VSplitLeft(2.0f, nullptr, &View);
		View.VSplitLeft(View.h, &Button, &View);
		if(DoButton_QmIcon(pStopButtonId, EQmIcon::STOP, FONT_ICON_STOP, 0, &Button, BUTTONFLAG_LEFT, Localize("Stop audio preview.", "Editor"), IGraphics::CORNER_ALL))
		{
			Sound()->Stop(SampleId);
		}
	}
	// do seekbar
	{
		View.VSplitLeft(5.0f, nullptr, &View);
		const float Cut = std::min(View.w, 200.0f);
		View.VSplitLeft(Cut, &SeekBar, &View);
		SeekBar.HMargin(2.5f, &SeekBar);

		const float Rounding = 5.0f;

		char aBuffer[64];
		const float CurrentTime = Sound()->GetSampleCurrentTime(SampleId);
		const float TotalTime = Sound()->GetSampleTotalTime(SampleId);

		// draw seek bar
		SeekBar.Draw(ColorRGBA(0, 0, 0, 0.5f), IGraphics::CORNER_ALL, Rounding);

		// draw filled bar
		const float Amount = CurrentTime / TotalTime;
		CUIRect FilledBar = SeekBar;
		FilledBar.w = 2 * Rounding + (FilledBar.w - 2 * Rounding) * Amount;
		FilledBar.Draw(ColorRGBA(1, 1, 1, 0.5f), IGraphics::CORNER_ALL, Rounding);

		// draw time
		char aCurrentTime[32];
		str_time_float(CurrentTime, TIME_HOURS, aCurrentTime, sizeof(aCurrentTime));
		char aTotalTime[32];
		str_time_float(TotalTime, TIME_HOURS, aTotalTime, sizeof(aTotalTime));
		str_format(aBuffer, sizeof(aBuffer), "%s / %s", aCurrentTime, aTotalTime);
		Ui()->DoLabel(&SeekBar, aBuffer, SeekBar.h * 0.70f, TEXTALIGN_MC);

		// do the logic
		const bool Inside = Ui()->MouseInside(&SeekBar);

		if(Ui()->CheckActiveItem(pSeekBarId))
		{
			if(!Ui()->MouseButton(0))
			{
				Ui()->SetActiveItem(nullptr);
			}
			else
			{
				const float AmountSeek = std::clamp((Ui()->MouseX() - SeekBar.x - Rounding) / (SeekBar.w - 2 * Rounding), 0.0f, 1.0f);
				Sound()->SetSampleCurrentTime(SampleId, AmountSeek);
			}
		}
		else if(Ui()->HotItem() == pSeekBarId)
		{
			if(Ui()->MouseButton(0))
				Ui()->SetActiveItem(pSeekBarId);
		}

		if(Inside && !Ui()->MouseButton(0))
			Ui()->SetHotItem(pSeekBarId);
	}
}

void CEditor::DoMapTabs(CUIRect MapTabs)
{
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollbarThickness = 3.0f;
	ScrollParams.m_ScrollbarMargin = 0.0f;
	ScrollParams.m_SliderColor = EditorWorkspace::Style::EDGE;
	ScrollParams.m_SliderColorHover = EditorWorkspace::Style::SECONDARY;
	ScrollParams.m_RailBgColor = EditorWorkspace::Style::FRAME;
	ScrollParams.m_ScrollbarNoOuterMargin = true;
	ScrollParams.m_ScrollUnit = 140.0f;
	ScrollParams.m_ScrollHorizontal = true;
	m_MapTabsScrollRegion.Begin(&MapTabs, &ScrollParams);

	const float TabMax = std::clamp(MapTabs.w / (m_vpMaps.size() == 2 ? 2.0f : 1.0f) - 18.0f, 44.0f, 120.0f);
	std::optional<size_t> CloseIndex;
	for(size_t Index = 0; Index < m_vpMaps.size(); ++Index)
	{
		CEditorMap &Map = *m_vpMaps[Index];
		const float ButtonWidth = std::clamp(TextRender()->TextWidth(10.0f, Map.m_aDisplayName) + 10.0f, std::min(54.0f, TabMax), TabMax);
		CUIRect Tab;
		MapTabs.VSplitLeft(ButtonWidth + 16.0f, &Tab, &MapTabs);
		MapTabs.VSplitLeft(2.0f, nullptr, &MapTabs);
		if(!m_MapTabsScrollRegion.AddRect(Tab, m_MapTabsRevealSelected && m_SelectedMap == Index))
			continue;

		CUIRect CloseButton;
		if(m_SelectedMap == Index)
			Tab.Draw(EditorWorkspace::Style::CONTROL, IGraphics::CORNER_ALL, EditorWorkspace::Style::RADIUS);
		Tab.VSplitRight(16.0f, &Tab, &CloseButton);
		const bool Saving = IsSaving(&Map);
		char aTooltip[256];
		str_format(aTooltip, sizeof(aTooltip), Localize("File: %s", "Editor"), Map.m_aFilename[0] == '\0' ? Map.m_aDisplayName : Map.m_aFilename);
		const int TabResult = DoButton_Ex(&Map.m_TabSelectButtonId, Map.m_aDisplayName, 0, &Tab, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT | (Saving ? 0 : (int)BUTTONFLAG_MIDDLE), aTooltip, IGraphics::CORNER_L);
		int CloseResult;
		if(Saving)
		{
			CloseResult = DoButton_Ex(&Map.m_TabCloseButtonId, "", 0, &CloseButton, BUTTONFLAG_RIGHT, Localize("This map is being saved.", "Editor"), IGraphics::CORNER_R);
			ui_widget::DrawProgressRing(Ui(), CloseButton.Center(), CloseButton.h * 0.25f);
		}
		else
		{
			const bool ShowCloseIcon = !Map.m_Modified || Ui()->HotItem() == &Map.m_TabCloseButtonId;
			CloseResult = DoButton_QmIcon(&Map.m_TabCloseButtonId, ShowCloseIcon ? EQmIcon::CLOSE : EQmIcon::CIRCLE, ShowCloseIcon ? FONT_ICON_XMARK : FONT_ICON_CIRCLE, 0, &CloseButton, BUTTONFLAG_ALL, Map.m_Modified ? Localize("Close the selected map. This map has unsaved changes.", "Editor") : Localize("Close the selected map.", "Editor"), IGraphics::CORNER_R, ShowCloseIcon ? 9.0f : 6.0f);
		}
		if(TabResult == 1)
		{
			m_SelectedMap = Index;
			m_MapTabsScrollRegion.ScrollHere();
			Reset(false);
		}
		else if(TabResult == 2 || CloseResult == 2)
		{
			m_PopupMapTab.m_pEditor = this;
			m_PopupMapTab.m_pSelectedMap = &Map;
			Ui()->DoPopupMenu(&m_PopupMapTab, Ui()->MouseX(), Ui()->MouseY(), 150.0f, CPopupMapTab::PanelHeight(), &m_PopupMapTab, CPopupMapTab::Render, EditorWorkspace::PopupProperties());
		}
		else if(TabResult == 3 || CloseResult == 1 || CloseResult == 3)
		{
			CloseIndex = Index;
		}
	}

	m_MapTabsRevealSelected = false;
	m_MapTabsScrollRegion.End();
	if(CloseIndex.has_value())
		CloseMap(CloseIndex.value(), true);

	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Ui()->CheckActiveItem(nullptr))
	{
		if(!CloseIndex.has_value() && Input()->ModifierIsPressed() && Input()->KeyPress(KEY_F4))
			CloseMap(m_SelectedMap, true);
		if(m_vpMaps.size() > 1 && Input()->ModifierIsPressed() && Input()->KeyPress(KEY_TAB))
		{
			m_SelectedMap = Input()->ShiftIsPressed() ? (m_SelectedMap == 0 ? m_vpMaps.size() - 1 : m_SelectedMap - 1) : (m_SelectedMap + 1) % m_vpMaps.size();
			m_MapTabsRevealSelected = true;
			Reset(false);
		}
	}
}

void CEditor::DoToolbarLayers(const EditorWorkspace::SCommands &Commands)
{
	const bool ModPressed = Input()->ModifierIsPressed();
	const bool ShiftPressed = Input()->ShiftIsPressed();

	// handle shortcut for info button
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_I) && ModPressed && !ShiftPressed)
	{
		if(m_ShowTileInfo == SHOW_TILE_HEXADECIMAL)
			m_ShowTileInfo = SHOW_TILE_DECIMAL;
		else if(m_ShowTileInfo != SHOW_TILE_OFF)
			m_ShowTileInfo = SHOW_TILE_OFF;
		else
			m_ShowTileInfo = SHOW_TILE_DECIMAL;
	}

	// handle shortcut for hex button
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_I) && ModPressed && ShiftPressed)
	{
		m_ShowTileInfo = m_ShowTileInfo == SHOW_TILE_HEXADECIMAL ? SHOW_TILE_OFF : SHOW_TILE_HEXADECIMAL;
	}

	// handle shortcut for unused button
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_U) && ModPressed && m_AllowPlaceUnusedTiles != EUnusedEntities::ALLOWED_IMPLICIT)
	{
		if(m_AllowPlaceUnusedTiles == EUnusedEntities::ALLOWED_EXPLICIT)
		{
			m_AllowPlaceUnusedTiles = EUnusedEntities::NOT_ALLOWED;
		}
		else
		{
			m_AllowPlaceUnusedTiles = EUnusedEntities::ALLOWED_EXPLICIT;
		}
	}

	CUIRect ToolbarTop = Commands.m_Top;
	CUIRect ToolbarBottom = Commands.m_Options;
	CUIRect Button;
	const auto pSelected = Map()->SelectedLayer(0);
	const bool Asset = pSelected && pSelected->m_Type == LAYERTYPE_SOUNDS;
	const bool ExtraOptions = pSelected && (pSelected == Map()->m_pTeleLayer || pSelected == Map()->m_pSwitchLayer || pSelected == Map()->m_pSpeedupLayer || pSelected == Map()->m_pTuneLayer || pSelected->m_Type == LAYERTYPE_QUADS || Asset);
	const float OptionScale = std::min(1.0f, ToolbarBottom.w / (125.0f + (ExtraOptions ? (Asset ? 105.0f : 65.0f) : 0.0f)));

	const float TopScale = std::min(1.0f, ToolbarTop.w / 234.0f);
	// top line buttons
	{
		// detail button
		ToolbarTop.VSplitLeft(40.0f * TopScale, &Button, &ToolbarTop);
		static int s_HqButton = 0;
		if(DoButton_Editor(&s_HqButton, Localize("HD", "Editor"), Map()->m_ShowDetail, &Button, BUTTONFLAG_LEFT, Localize("[Ctrl+H] Toggle high detail.", "Editor")) ||
			(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_H) && ModPressed))
		{
			Map()->m_ShowDetail = !Map()->m_ShowDetail;
		}

		ToolbarTop.VSplitLeft(5.0f * TopScale, nullptr, &ToolbarTop);

		// animation buttons
		ToolbarTop.VSplitLeft(25.0f * TopScale, &Button, &ToolbarTop);
		static char s_JumpStartButton = 0;
		if(DoButton_QmIcon(&s_JumpStartButton, EQmIcon::BACKWARD_STEP, FONT_ICON_BACKWARD_STEP, false, &Button, BUTTONFLAG_LEFT, Localize("Jump to beginning of animation.", "Editor"), IGraphics::CORNER_L))
		{
			Map()->m_EnvelopeEvaluator.m_AnimateTime = 0;
			Map()->m_EnvelopeEvaluator.m_Animate = false;
		}

		ToolbarTop.VSplitLeft(25.0f * TopScale, &Button, &ToolbarTop);
		static char s_AnimateButton = 0;
		if(DoButton_QmIcon(&s_AnimateButton, Map()->m_EnvelopeEvaluator.m_Animate ? EQmIcon::PAUSE : EQmIcon::PLAY, Map()->m_EnvelopeEvaluator.m_Animate ? FONT_ICON_PAUSE : FONT_ICON_PLAY, Map()->m_EnvelopeEvaluator.m_Animate, &Button, BUTTONFLAG_LEFT, Localize("[Ctrl+M] Toggle animation.", "Editor"), IGraphics::CORNER_NONE) ||
			(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_M) && ModPressed))
		{
			Map()->m_EnvelopeEvaluator.m_AnimateStart = Client()->GlobalTime() - Map()->m_EnvelopeEvaluator.m_AnimateTime;
			Map()->m_EnvelopeEvaluator.m_Animate = !Map()->m_EnvelopeEvaluator.m_Animate;
		}

		// animation settings button
		ToolbarTop.VSplitLeft(14.0f * TopScale, &Button, &ToolbarTop);
		static char s_AnimateSettingsButton;
		if(DoButton_QmIcon(&s_AnimateSettingsButton, EQmIcon::CIRCLE_CHEVRON_DOWN, FONT_ICON_CIRCLE_CHEVRON_DOWN, 0, &Button, BUTTONFLAG_LEFT, Localize("Change the animation settings.", "Editor"), IGraphics::CORNER_R, 8.0f))
		{
			Map()->m_EnvelopeEvaluator.m_AnimateUpdatePopup = true;
			static SPopupMenuId s_PopupAnimateSettingsId;
			Ui()->DoPopupMenu(&s_PopupAnimateSettingsId, Button.x, Button.y + Button.h, 150.0f, 37.0f, this, PopupAnimateSettings, EditorWorkspace::PopupProperties());
		}

		ToolbarTop.VSplitLeft(5.0f * TopScale, nullptr, &ToolbarTop);

		// proof button
		ToolbarTop.VSplitLeft(55.0f * TopScale, &Button, &ToolbarTop);
		if(DoButton_Ex(&m_QuickActionProof, m_QuickActionProof.Label(), m_QuickActionProof.Active(), &Button, BUTTONFLAG_LEFT, m_QuickActionProof.Description(), IGraphics::CORNER_L))
		{
			m_QuickActionProof.Call();
		}

		ToolbarTop.VSplitLeft(14.0f * TopScale, &Button, &ToolbarTop);
		static int s_ProofModeButton = 0;
		if(DoButton_QmIcon(&s_ProofModeButton, EQmIcon::CIRCLE_CHEVRON_DOWN, FONT_ICON_CIRCLE_CHEVRON_DOWN, 0, &Button, BUTTONFLAG_LEFT, Localize("Select proof mode.", "Editor"), IGraphics::CORNER_R, 8.0f))
		{
			static SPopupMenuId s_PopupProofModeId;
			Ui()->DoPopupMenu(&s_PopupProofModeId, Button.x, Button.y + Button.h, 60.0f, 36.0f, this, PopupProofMode, EditorWorkspace::PopupProperties());
		}

		ToolbarTop.VSplitLeft(5.0f * TopScale, nullptr, &ToolbarTop);

		// zoom button
		ToolbarTop.VSplitLeft(40.0f * TopScale, &Button, &ToolbarTop);
		static int s_ZoomButton = 0;
		if(DoButton_Editor(&s_ZoomButton, Localize("Zoom", "Editor"), Map()->m_PreviewZoom, &Button, BUTTONFLAG_LEFT, Localize("Toggle preview of how layers will be zoomed ingame.", "Editor")))
		{
			Map()->m_PreviewZoom = !Map()->m_PreviewZoom;
		}

		ToolbarTop.VSplitLeft(5.0f * TopScale, nullptr, &ToolbarTop);

		// 网格和导航单独占一行，撤销与重做留在文档栏。
		ToolbarTop = Commands.m_Display;
		ToolbarTop.VSplitLeft(25.0f, &Button, &ToolbarTop);
		static int s_GridButton = 0;
		if(DoButton_QmIcon(&s_GridButton, EQmIcon::BORDER_ALL, FONT_ICON_BORDER_ALL, m_QuickActionToggleGrid.Active(), &Button, BUTTONFLAG_LEFT, m_QuickActionToggleGrid.Description(), IGraphics::CORNER_L) ||
			(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_G) && ModPressed && !ShiftPressed))
		{
			m_QuickActionToggleGrid.Call();
		}

		// grid settings button
		ToolbarTop.VSplitLeft(14.0f * TopScale, &Button, &ToolbarTop);
		static char s_GridSettingsButton;
		if(DoButton_QmIcon(&s_GridSettingsButton, EQmIcon::CIRCLE_CHEVRON_DOWN, FONT_ICON_CIRCLE_CHEVRON_DOWN, 0, &Button, BUTTONFLAG_LEFT, Localize("Change the grid settings.", "Editor"), IGraphics::CORNER_R, 8.0f))
		{
			MapView()->MapGrid()->DoSettingsPopup(vec2(Button.x, Button.y + Button.h));
		}

		ToolbarTop.VSplitLeft(5.0f * TopScale, nullptr, &ToolbarTop);

		const CUIRect Display = ToolbarTop;
		ToolbarTop = Commands.m_Zoom;
		// zoom group
		ToolbarTop.VSplitLeft(20.0f, &Button, &ToolbarTop);
		static int s_ZoomOutButton = 0;
		if(DoButton_QmIcon(&s_ZoomOutButton, EQmIcon::MINUS, FONT_ICON_MINUS, 0, &Button, BUTTONFLAG_LEFT, m_QuickActionZoomOut.Description(), IGraphics::CORNER_L))
		{
			m_QuickActionZoomOut.Call();
		}

		ToolbarTop.VSplitLeft(43.0f, &Button, &ToolbarTop);
		static int s_ZoomNormalButton = 0;
		char aZoom[32];
		const float Percent = 10000.0f / MapView()->Zoom()->GetValue();
		if(Percent < 0.01f)
			str_copy(aZoom, "<0.01%");
		else if(Percent < 5.0f)
			str_format(aZoom, sizeof(aZoom), "%.2f%%", Percent);
		else
			str_format(aZoom, sizeof(aZoom), "%.0f%%", Percent);
		if(DoButton_Ex(&s_ZoomNormalButton, aZoom, 0, &Button, BUTTONFLAG_LEFT, m_QuickActionResetZoom.Description(), IGraphics::CORNER_NONE))
		{
			m_QuickActionResetZoom.Call();
		}

		ToolbarTop.VSplitLeft(20.0f, &Button, &ToolbarTop);
		static int s_ZoomInButton = 0;
		if(DoButton_QmIcon(&s_ZoomInButton, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &Button, BUTTONFLAG_LEFT, m_QuickActionZoomIn.Description(), IGraphics::CORNER_R))
		{
			m_QuickActionZoomIn.Call();
		}

		ToolbarTop.VSplitLeft(5.0f, nullptr, &ToolbarTop);

		static int s_FitGameLayer;
		ToolbarTop.VSplitLeft(2 * EditorWorkspace::ROW, &Button, &ToolbarTop);
		if(DoButton_Editor(&s_FitGameLayer, Localize("Fit", "Editor"), 0, &Button, BUTTONFLAG_LEFT, m_QuickActionFitMap.Description()))
			m_QuickActionFitMap.Call();
		ToolbarTop = Commands.m_Undo;

		// undo/redo group
		ToolbarTop.VSplitLeft(Commands.m_Undo.w / 2, &Button, &ToolbarTop);
		static int s_UndoButton = 0;
		if(DoButton_QmIcon(&s_UndoButton, EQmIcon::UNDO, FONT_ICON_UNDO, m_QuickActionUndo.Disabled() ? -1 : 0, &Button, BUTTONFLAG_LEFT, m_QuickActionUndo.Description(), IGraphics::CORNER_L))
		{
			m_QuickActionUndo.Call();
		}

		Button = ToolbarTop;
		static int s_RedoButton = 0;
		if(DoButton_QmIcon(&s_RedoButton, EQmIcon::REDO, FONT_ICON_REDO, m_QuickActionRedo.Disabled() ? -1 : 0, &Button, BUTTONFLAG_LEFT, m_QuickActionRedo.Description(), IGraphics::CORNER_R))
		{
			m_QuickActionRedo.Call();
		}

		static int s_Navigator;
		Button = Display;
		if(DoButton_Editor(&s_Navigator, Localize("Minimap", "Editor"), m_ShowNavigator, &Button, BUTTONFLAG_LEFT, Localize("Show the minimap. Click or drag it to move the view.", "Editor")))
			m_ShowNavigator = !m_ShowNavigator;

		ToolbarTop = Commands.m_Transform;
		const float TransformScale = std::min(1.0f, ToolbarTop.w / 135.0f);
		// brush manipulation
		{
			int Enabled = m_pBrush->IsEmpty() ? -1 : 0;

			// flip buttons
			ToolbarTop.VSplitLeft(25.0f * TransformScale, &Button, &ToolbarTop);
			static int s_FlipXButton = 0;
			if(DoButton_QmIcon(&s_FlipXButton, EQmIcon::ARROWS_LEFT_RIGHT, FONT_ICON_ARROWS_LEFT_RIGHT, Enabled, &Button, BUTTONFLAG_LEFT, Localize("[X] Flip the brush horizontally.", "Editor"), IGraphics::CORNER_L) || (Input()->KeyPress(KEY_X) && !ModPressed && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen()))
			{
				for(auto &pLayer : m_pBrush->m_vpLayers)
					pLayer->BrushFlipX();
			}

			ToolbarTop.VSplitLeft(25.0f * TransformScale, &Button, &ToolbarTop);
			static int s_FlipyButton = 0;
			if(DoButton_QmIcon(&s_FlipyButton, EQmIcon::ARROWS_UP_DOWN, FONT_ICON_ARROWS_UP_DOWN, Enabled, &Button, BUTTONFLAG_LEFT, Localize("[Y] Flip the brush vertically.", "Editor"), IGraphics::CORNER_R) || (Input()->KeyPress(KEY_Y) && !ModPressed && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen()))
			{
				for(auto &pLayer : m_pBrush->m_vpLayers)
					pLayer->BrushFlipY();
			}
			ToolbarTop.VSplitLeft(5.0f * TransformScale, nullptr, &ToolbarTop);

			// rotate buttons
			ToolbarTop.VSplitLeft(25.0f * TransformScale, &Button, &ToolbarTop);
			static int s_RotationAmount = 90;
			bool TileLayer = false;
			// check for tile layers in brush selection
			for(auto &pLayer : m_pBrush->m_vpLayers)
				if(pLayer->m_Type == LAYERTYPE_TILES)
				{
					TileLayer = true;
					s_RotationAmount = std::max(90, (s_RotationAmount / 90) * 90);
					break;
				}

			static int s_CcwButton = 0;
			if(DoButton_QmIcon(&s_CcwButton, EQmIcon::ARROW_ROTATE_LEFT, FONT_ICON_ARROW_ROTATE_LEFT, Enabled, &Button, BUTTONFLAG_LEFT, Localize("[Shift+R] Rotate the brush counter-clockwise.", "Editor"), IGraphics::CORNER_L) || (Input()->KeyPress(KEY_R) && ShiftPressed && !ModPressed && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen()))
			{
				for(auto &pLayer : m_pBrush->m_vpLayers)
					pLayer->BrushRotate(-s_RotationAmount / 360.0f * pi * 2);
			}

			ToolbarTop.VSplitLeft(30.0f * TransformScale, &Button, &ToolbarTop);
			auto RotationAmountRes = UiDoValueSelector(&s_RotationAmount, &Button, "", s_RotationAmount, TileLayer ? 90 : 1, 359, TileLayer ? 90 : 1, TileLayer ? 10.0f : 2.0f, Localize("Rotation of the brush in degrees. Use left mouse button to drag and change the value. Hold shift to be more precise.", "Editor"), true, false, IGraphics::CORNER_NONE);
			s_RotationAmount = RotationAmountRes.m_Value;

			ToolbarTop.VSplitLeft(25.0f * TransformScale, &Button, &ToolbarTop);
			static int s_CwButton = 0;
			if(DoButton_QmIcon(&s_CwButton, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, Enabled, &Button, BUTTONFLAG_LEFT, Localize("[R] Rotate the brush clockwise.", "Editor"), IGraphics::CORNER_R) || ((Input()->KeyPress(KEY_T) || (Input()->KeyPress(KEY_R) && !ShiftPressed)) && !ModPressed && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen()))
			{
				for(auto &pLayer : m_pBrush->m_vpLayers)
					pLayer->BrushRotate(s_RotationAmount / 360.0f * pi * 2);
			}
		}

		ToolbarTop = Commands.m_Colors;
		// Color pipette and palette
		{
			const float PipetteButtonWidth = EditorWorkspace::ROW;
			const float Spacing = 1.0f;
			const size_t NumColorsShown = std::size(m_aSavedColors);
			const float ColorPickerButtonWidth = (ToolbarTop.w - PipetteButtonWidth - Spacing) / NumColorsShown - Spacing;
			CUIRect ColorPalette = ToolbarTop;

			// Pipette button
			static char s_PipetteButton;
			ColorPalette.VSplitLeft(PipetteButtonWidth, &Button, &ColorPalette);
			ColorPalette.VSplitLeft(Spacing, nullptr, &ColorPalette);
			if(DoButton_QmIcon(&s_PipetteButton, EQmIcon::EYE_DROPPER, FONT_ICON_EYE_DROPPER, m_QuickActionPipette.Active(), &Button, BUTTONFLAG_LEFT, m_QuickActionPipette.Description(), IGraphics::CORNER_ALL) ||
				(CLineInput::GetActiveInput() == nullptr && ModPressed && ShiftPressed && Input()->KeyPress(KEY_C)))
			{
				m_QuickActionPipette.Call();
			}

			// Palette color pickers
			for(size_t i = 0; i < NumColorsShown; ++i)
			{
				ColorPalette.VSplitLeft(ColorPickerButtonWidth, &Button, &ColorPalette);
				ColorPalette.VSplitLeft(Spacing, nullptr, &ColorPalette);
				const auto &&SetColor = [&](ColorRGBA NewColor) {
					m_aSavedColors[i] = NewColor;
				};
				DoColorPickerButton(&m_aSavedColors[i], &Button, m_aSavedColors[i], SetColor, true);
			}
		}
	}

	// Bottom line buttons
	{
		// refocus button
		{
			ToolbarBottom.VSplitLeft(50.0f * OptionScale, &Button, &ToolbarBottom);
			int FocusButtonChecked = MapView()->IsFocused() ? -1 : 1;
			if(DoButton_Editor(&m_QuickActionRefocus, m_QuickActionRefocus.Label(), FocusButtonChecked, &Button, BUTTONFLAG_LEFT, m_QuickActionRefocus.Description()) || (m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_HOME)))
				m_QuickActionRefocus.Call();
			ToolbarBottom.VSplitLeft(5.0f * OptionScale, nullptr, &ToolbarBottom);
		}

		// tile manipulation
		{
			// do tele/tune/switch/speedup button
			{
				std::shared_ptr<CLayerTiles> pS = std::static_pointer_cast<CLayerTiles>(Map()->SelectedLayerType(0, LAYERTYPE_TILES));
				if(pS)
				{
					const char *pButtonName = nullptr;
					CUi::FPopupMenuFunction pfnPopupFunc = nullptr;
					int Rows = 0;
					int ExtraWidth = 0;
					if(pS == Map()->m_pSwitchLayer)
					{
						pButtonName = Localize("Switch", "Editor layer type");
						pfnPopupFunc = PopupSwitch;
						Rows = 3;
					}
					else if(pS == Map()->m_pSpeedupLayer)
					{
						pButtonName = Localize("Speedup", "Editor");
						pfnPopupFunc = PopupSpeedup;
						Rows = 3;
					}
					else if(pS == Map()->m_pTuneLayer)
					{
						pButtonName = Localize("Tune", "Editor");
						pfnPopupFunc = PopupTune;
						Rows = 2;
					}
					else if(pS == Map()->m_pTeleLayer)
					{
						pButtonName = Localize("Tele", "Editor layer type");
						pfnPopupFunc = PopupTele;
						Rows = 3;
						ExtraWidth = 50;
					}

					if(pButtonName != nullptr)
					{
						static char s_aButtonTooltip[64];
						str_format(s_aButtonTooltip, sizeof(s_aButtonTooltip), "[Ctrl+T] %s", pButtonName);

						ToolbarBottom.VSplitLeft(60.0f * OptionScale, &Button, &ToolbarBottom);
						static int s_ModifierButton = 0;
						if(DoButton_Ex(&s_ModifierButton, pButtonName, 0, &Button, BUTTONFLAG_LEFT, s_aButtonTooltip, IGraphics::CORNER_ALL) || (m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && ModPressed && Input()->KeyPress(KEY_T)))
						{
							static SPopupMenuId s_PopupModifierId;
							if(!Ui()->IsPopupOpen(&s_PopupModifierId))
							{
								const vec2 Anchor = Button.x < 0.0f ? Ui()->MousePos() : vec2(Button.x, Button.y + Button.h);
								Ui()->DoPopupMenu(&s_PopupModifierId, Anchor.x, Anchor.y, 120 + ExtraWidth, 10.0f + Rows * 13.0f, this, pfnPopupFunc, EditorWorkspace::PopupProperties());
							}
						}
						ToolbarBottom.VSplitLeft(5.0f * OptionScale, nullptr, &ToolbarBottom);
					}
				}
			}
		}

		// do add quad/sound button
		std::shared_ptr<CLayer> pLayer = Map()->SelectedLayer(0);
		if(pLayer && (pLayer->m_Type == LAYERTYPE_QUADS || pLayer->m_Type == LAYERTYPE_SOUNDS))
		{
			// "Add sound source" button needs more space or the font size will be scaled down
			ToolbarBottom.VSplitLeft((pLayer->m_Type == LAYERTYPE_QUADS ? 60.0f : 100.0f) * OptionScale, &Button, &ToolbarBottom);

			if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				if(DoButton_Editor(&m_QuickActionAddQuad, m_QuickActionAddQuad.Label(), 0, &Button, BUTTONFLAG_LEFT, m_QuickActionAddQuad.Description()) ||
					(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_Q) && ModPressed))
				{
					m_QuickActionAddQuad.Call();
				}
			}
			else if(pLayer->m_Type == LAYERTYPE_SOUNDS)
			{
				if(DoButton_Editor(&m_QuickActionAddSoundSource, m_QuickActionAddSoundSource.Label(), 0, &Button, BUTTONFLAG_LEFT, m_QuickActionAddSoundSource.Description()) ||
					(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_Q) && ModPressed))
				{
					m_QuickActionAddSoundSource.Call();
				}
			}

			ToolbarBottom.VSplitLeft(5.0f * OptionScale, &Button, &ToolbarBottom);
		}

		// Brush draw mode button
		{
			ToolbarBottom.VSplitLeft(65.0f * OptionScale, &Button, &ToolbarBottom);
			static int s_BrushDrawModeButton = 0;
			if(DoButton_Editor(&s_BrushDrawModeButton, Localize("Destructive", "Editor"), m_BrushDrawDestructive, &Button, BUTTONFLAG_LEFT, Localize("[Ctrl+D] Toggle brush draw mode: preserve or override existing tiles.", "Editor")) ||
				(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && Input()->KeyPress(KEY_D) && ModPressed && !ShiftPressed && !Map()->SelectedLayerType(0, LAYERTYPE_QUADS)))
				m_BrushDrawDestructive = !m_BrushDrawDestructive;
			ToolbarBottom.VSplitLeft(5.0f * OptionScale, &Button, &ToolbarBottom);
		}
	}
}

void CEditor::DoToolbarImages(CUIRect ToolBar)
{
	CUIRect ToolBarBottom = ToolBar;

	std::shared_ptr<CEditorImage> pSelectedImage = Map()->SelectedImage();
	if(pSelectedImage != nullptr)
	{
		char aLabel[64];
		str_format(aLabel, sizeof(aLabel), Localize("Size: %zu × %zu", "Editor"), pSelectedImage->m_Width, pSelectedImage->m_Height);
		Ui()->DoLabel(&ToolBarBottom, aLabel, 12.0f, TEXTALIGN_ML);
	}
}

void CEditor::DoToolbarSounds(CUIRect ToolBar)
{
	CUIRect ToolBarBottom = ToolBar;

	std::shared_ptr<CEditorSound> pSelectedSound = Map()->SelectedSound();
	if(pSelectedSound != nullptr)
	{
		if(pSelectedSound->m_SoundId != m_ToolbarPreviewSound && m_ToolbarPreviewSound >= 0 && Sound()->IsPlaying(m_ToolbarPreviewSound))
			Sound()->Stop(m_ToolbarPreviewSound);
		m_ToolbarPreviewSound = pSelectedSound->m_SoundId;
	}
	else
	{
		m_ToolbarPreviewSound = -1;
	}

	if(m_ToolbarPreviewSound >= 0)
	{
		static int s_PlayPauseButton, s_StopButton, s_SeekBar = 0;
		DoAudioPreview(ToolBarBottom, &s_PlayPauseButton, &s_StopButton, &s_SeekBar, m_ToolbarPreviewSound);
	}
}

void CEditor::DoSoundSource(int LayerIndex, CSoundSource *pSource, int Index)
{
	static ESoundSourceOp s_Operation = ESoundSourceOp::OP_NONE;

	float CenterX = fx2f(pSource->m_Position.x);
	float CenterY = fx2f(pSource->m_Position.y);

	const bool IgnoreGrid = Input()->AltIsPressed();

	if(s_Operation == ESoundSourceOp::OP_NONE)
	{
		if(!Ui()->MouseButton(0))
			Map()->m_SoundSourceOperationTracker.End();
	}

	if(Ui()->CheckActiveItem(pSource))
	{
		if(s_Operation != ESoundSourceOp::OP_NONE)
		{
			Map()->m_SoundSourceOperationTracker.Begin(pSource, s_Operation, LayerIndex);
		}

		if(MapView()->MouseDeltaWorld() != vec2(0.0f, 0.0f))
		{
			if(s_Operation == ESoundSourceOp::OP_MOVE)
			{
				vec2 Pos = MapView()->MouseWorldPos();
				if(MapView()->MapGrid()->IsEnabled() && !IgnoreGrid)
				{
					MapView()->MapGrid()->SnapToGrid(Pos);
				}
				pSource->m_Position.x = f2fx(Pos.x);
				pSource->m_Position.y = f2fx(Pos.y);
			}
		}

		if(s_Operation == ESoundSourceOp::OP_CONTEXT_MENU)
		{
			if(!Ui()->MouseButton(1))
			{
				if(Map()->m_vSelectedLayers.size() == 1)
				{
					static SPopupMenuId s_PopupSourceId;
					Ui()->DoPopupMenu(&s_PopupSourceId, Ui()->MouseX(), Ui()->MouseY(), 120, 200, this, PopupSource, EditorWorkspace::PopupProperties());
					Ui()->DisableMouseLock();
				}
				s_Operation = ESoundSourceOp::OP_NONE;
				Ui()->SetActiveItem(nullptr);
			}
		}
		else
		{
			if(!Ui()->MouseButton(0))
			{
				Ui()->DisableMouseLock();
				s_Operation = ESoundSourceOp::OP_NONE;
				Ui()->SetActiveItem(nullptr);
			}
		}

		Graphics()->SetColor(1, 1, 1, 1);
	}
	else if(Ui()->HotItem() == pSource)
	{
		m_pUiGotContext = pSource;

		Graphics()->SetColor(1, 1, 1, 1);
		str_copy(m_aTooltip, Localize("Left mouse button to move. Hold alt to ignore grid.", "Editor"));

		if(Ui()->MouseButton(0))
		{
			s_Operation = ESoundSourceOp::OP_MOVE;

			Ui()->SetActiveItem(pSource);
			Map()->m_SelectedSoundSource = Index;
		}

		if(Ui()->MouseButton(1))
		{
			Map()->m_SelectedSoundSource = Index;
			s_Operation = ESoundSourceOp::OP_CONTEXT_MENU;
			Ui()->SetActiveItem(pSource);
		}
	}
	else
	{
		Graphics()->SetColor(0, 1, 0, 1);
	}

	IGraphics::CQuadItem QuadItem(CenterX, CenterY, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
	Graphics()->QuadsDraw(&QuadItem, 1);
}

void CEditor::UpdateHotSoundSource(const CLayerSounds *pLayer)
{
	const vec2 MouseWorld = MapView()->MouseWorldPos();

	float MinDist = 500.0f;
	const void *pMinSourceId = nullptr;

	const auto UpdateMinimum = [&](vec2 Position, const void *pId) {
		const float CurrDist = distance_squared(Position, MouseWorld) / (MapView()->MouseWorldScale() * MapView()->MouseWorldScale());
		if(CurrDist < MinDist)
		{
			MinDist = CurrDist;
			pMinSourceId = pId;
		}
	};

	for(const CSoundSource &Source : pLayer->m_vSources)
	{
		UpdateMinimum(vec2(fx2f(Source.m_Position.x), fx2f(Source.m_Position.y)), &Source);
	}

	if(pMinSourceId != nullptr)
	{
		Ui()->SetHotItem(pMinSourceId);
	}
}

void CEditor::PreparePointDrag(const CQuad *pQuad, int QuadIndex, int PointIndex)
{
	m_QuadDragOriginalPoints[QuadIndex][PointIndex] = pQuad->m_aPoints[PointIndex];
}

void CEditor::DoPointDrag(CQuad *pQuad, int QuadIndex, int PointIndex, ivec2 Offset)
{
	pQuad->m_aPoints[PointIndex] = m_QuadDragOriginalPoints[QuadIndex][PointIndex] + Offset;
}

CEditor::EAxis CEditor::GetDragAxis(ivec2 Offset) const
{
	if(Input()->ShiftIsPressed())
		if(absolute(Offset.x) < absolute(Offset.y))
			return EAxis::AXIS_Y;
		else
			return EAxis::AXIS_X;
	else
		return EAxis::AXIS_NONE;
}

void CEditor::DrawAxis(EAxis Axis, CPoint &OriginalPoint, CPoint &Point) const
{
	if(Axis == EAxis::AXIS_NONE)
		return;

	Graphics()->SetColor(1, 0, 0.1f, 1);
	if(Axis == EAxis::AXIS_X)
	{
		IGraphics::CQuadItem Line(fx2f(OriginalPoint.x + Point.x) / 2.0f, fx2f(OriginalPoint.y), fx2f(Point.x - OriginalPoint.x), 1.0f * MapView()->MouseWorldScale());
		Graphics()->QuadsDraw(&Line, 1);
	}
	else if(Axis == EAxis::AXIS_Y)
	{
		IGraphics::CQuadItem Line(fx2f(OriginalPoint.x), fx2f(OriginalPoint.y + Point.y) / 2.0f, 1.0f * MapView()->MouseWorldScale(), fx2f(Point.y - OriginalPoint.y));
		Graphics()->QuadsDraw(&Line, 1);
	}

	// Draw ghost of original point
	IGraphics::CQuadItem QuadItem(fx2f(OriginalPoint.x), fx2f(OriginalPoint.y), 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
	Graphics()->QuadsDraw(&QuadItem, 1);
}

void CEditor::ComputePointAlignments(const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int QuadIndex, int PointIndex, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments, bool Append) const
{
	if(!Append)
		vAlignments.clear();
	if(!g_Config.m_EdAlignQuads)
		return;

	bool GridEnabled = MapView()->MapGrid()->IsEnabled() && !Input()->AltIsPressed();

	// Perform computation from the original position of this point
	int Threshold = f2fx(std::max(5.0f, 10.0f * MapView()->MouseWorldScale()));
	CPoint OrigPoint = m_QuadDragOriginalPoints.at(QuadIndex)[PointIndex];
	// Get the "current" point by applying the offset
	CPoint Point = OrigPoint + Offset;

	// Save smallest diff on both axis to only keep closest alignments
	ivec2 SmallestDiff = ivec2(Threshold + 1, Threshold + 1);
	// Store both axis alignments in separate vectors
	std::vector<SAlignmentInfo> vAlignmentsX, vAlignmentsY;

	// Check if we can align/snap to a specific point
	auto &&CheckAlignment = [&](CPoint *pQuadPoint) {
		ivec2 DirectedDiff = *pQuadPoint - Point;
		ivec2 Diff = ivec2(absolute(DirectedDiff.x), absolute(DirectedDiff.y));

		if(Diff.x <= Threshold && (!GridEnabled || Diff.x == 0))
		{
			// Only store alignments that have the smallest difference
			if(Diff.x < SmallestDiff.x)
			{
				vAlignmentsX.clear();
				SmallestDiff.x = Diff.x;
			}

			// We can have multiple alignments having the same difference/distance
			if(Diff.x == SmallestDiff.x)
			{
				vAlignmentsX.push_back(SAlignmentInfo{
					*pQuadPoint, // Aligned point
					{OrigPoint.y}, // Value that can change (which is not snapped), original position
					EAxis::AXIS_Y, // The alignment axis
					PointIndex, // The index of the point
					DirectedDiff.x,
				});
			}
		}

		if(Diff.y <= Threshold && (!GridEnabled || Diff.y == 0))
		{
			// Only store alignments that have the smallest difference
			if(Diff.y < SmallestDiff.y)
			{
				vAlignmentsY.clear();
				SmallestDiff.y = Diff.y;
			}

			if(Diff.y == SmallestDiff.y)
			{
				vAlignmentsY.push_back(SAlignmentInfo{
					*pQuadPoint,
					{OrigPoint.x},
					EAxis::AXIS_X,
					PointIndex,
					DirectedDiff.y,
				});
			}
		}
	};

	// Iterate through all the quads of the current layer
	// Check alignment with each point of the quad (corners & pivot)
	// Compute an AABB (Axis Aligned Bounding Box) to get the center of the quad
	// Check alignment with the center of the quad
	for(size_t i = 0; i < pLayer->m_vQuads.size(); i++)
	{
		auto *pCurrentQuad = &pLayer->m_vQuads[i];
		CPoint Min = pCurrentQuad->m_aPoints[0];
		CPoint Max = pCurrentQuad->m_aPoints[0];
		const bool QuadSelected = Map()->IsQuadSelected(i);

		for(int v = 0; v < 5; v++)
		{
			CPoint *pQuadPoint = &pCurrentQuad->m_aPoints[v];

			if(v != 4)
			{ // Don't use pivot to compute AABB
				if(pQuadPoint->x < Min.x)
					Min.x = pQuadPoint->x;
				if(pQuadPoint->y < Min.y)
					Min.y = pQuadPoint->y;
				if(pQuadPoint->x > Max.x)
					Max.x = pQuadPoint->x;
				if(pQuadPoint->y > Max.y)
					Max.y = pQuadPoint->y;
			}

			// Don't check alignment with current point
			if(pQuadPoint == &pQuad->m_aPoints[PointIndex])
				continue;

			// Don't check alignment with other selected points
			bool IsCurrentPointSelected = QuadSelected && (Map()->IsQuadCornerSelected(v) || (v == PointIndex && PointIndex == 4));
			if(IsCurrentPointSelected)
				continue;

			CheckAlignment(pQuadPoint);
		}

		// Don't check alignment with center of selected quads
		if(!QuadSelected)
		{
			CPoint Center = (Min + Max) / 2.0f;
			CheckAlignment(&Center);
		}
	}

	// Finally concatenate both alignment vectors into the output
	vAlignments.reserve(vAlignmentsX.size() + vAlignmentsY.size());
	vAlignments.insert(vAlignments.end(), vAlignmentsX.begin(), vAlignmentsX.end());
	vAlignments.insert(vAlignments.end(), vAlignmentsY.begin(), vAlignmentsY.end());
}

void CEditor::ComputePointsAlignments(const std::shared_ptr<CLayerQuads> &pLayer, bool Pivot, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments) const
{
	// This method is used to compute alignments from selected points
	// and only apply the closest alignment on X and Y to the offset.

	vAlignments.clear();
	std::vector<SAlignmentInfo> vAllAlignments;

	for(int Selected : Map()->m_vSelectedQuads)
	{
		CQuad *pQuad = &pLayer->m_vQuads[Selected];

		if(!Pivot)
		{
			for(int m = 0; m < 4; m++)
			{
				if(Map()->IsQuadCornerSelected(m))
				{
					ComputePointAlignments(pLayer, pQuad, Selected, m, Offset, vAllAlignments, true);
				}
			}
		}
		else
		{
			ComputePointAlignments(pLayer, pQuad, Selected, 4, Offset, vAllAlignments, true);
		}
	}

	ivec2 SmallestDiff = ivec2(std::numeric_limits<int>::max(), std::numeric_limits<int>::max());
	std::vector<SAlignmentInfo> vAlignmentsX, vAlignmentsY;

	for(const auto &Alignment : vAllAlignments)
	{
		int AbsDiff = absolute(Alignment.m_Diff);
		if(Alignment.m_Axis == EAxis::AXIS_X)
		{
			if(AbsDiff < SmallestDiff.y)
			{
				SmallestDiff.y = AbsDiff;
				vAlignmentsY.clear();
			}
			if(AbsDiff == SmallestDiff.y)
				vAlignmentsY.emplace_back(Alignment);
		}
		else if(Alignment.m_Axis == EAxis::AXIS_Y)
		{
			if(AbsDiff < SmallestDiff.x)
			{
				SmallestDiff.x = AbsDiff;
				vAlignmentsX.clear();
			}
			if(AbsDiff == SmallestDiff.x)
				vAlignmentsX.emplace_back(Alignment);
		}
	}

	vAlignments.reserve(vAlignmentsX.size() + vAlignmentsY.size());
	vAlignments.insert(vAlignments.end(), vAlignmentsX.begin(), vAlignmentsX.end());
	vAlignments.insert(vAlignments.end(), vAlignmentsY.begin(), vAlignmentsY.end());
}

void CEditor::ComputeAABBAlignments(const std::shared_ptr<CLayerQuads> &pLayer, const SAxisAlignedBoundingBox &AABB, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments) const
{
	vAlignments.clear();
	if(!g_Config.m_EdAlignQuads)
		return;

	// This method is a bit different than the point alignment in the way where instead of trying to align 1 point to all quads,
	// we try to align 5 points to all quads, these 5 points being 5 points of an AABB.
	// Otherwise, the concept is the same, we use the original position of the AABB to make the computations.
	int Threshold = f2fx(std::max(5.0f, 10.0f * MapView()->MouseWorldScale()));
	ivec2 SmallestDiff = ivec2(Threshold + 1, Threshold + 1);
	std::vector<SAlignmentInfo> vAlignmentsX, vAlignmentsY;

	bool GridEnabled = MapView()->MapGrid()->IsEnabled() && !Input()->AltIsPressed();

	auto &&CheckAlignment = [&](CPoint &Aligned, int Point) {
		CPoint ToCheck = AABB.m_aPoints[Point] + Offset;
		ivec2 DirectedDiff = Aligned - ToCheck;
		ivec2 Diff = ivec2(absolute(DirectedDiff.x), absolute(DirectedDiff.y));

		if(Diff.x <= Threshold && (!GridEnabled || Diff.x == 0))
		{
			if(Diff.x < SmallestDiff.x)
			{
				SmallestDiff.x = Diff.x;
				vAlignmentsX.clear();
			}

			if(Diff.x == SmallestDiff.x)
			{
				vAlignmentsX.push_back(SAlignmentInfo{
					Aligned,
					{AABB.m_aPoints[Point].y},
					EAxis::AXIS_Y,
					Point,
					DirectedDiff.x,
				});
			}
		}

		if(Diff.y <= Threshold && (!GridEnabled || Diff.y == 0))
		{
			if(Diff.y < SmallestDiff.y)
			{
				SmallestDiff.y = Diff.y;
				vAlignmentsY.clear();
			}

			if(Diff.y == SmallestDiff.y)
			{
				vAlignmentsY.push_back(SAlignmentInfo{
					Aligned,
					{AABB.m_aPoints[Point].x},
					EAxis::AXIS_X,
					Point,
					DirectedDiff.y,
				});
			}
		}
	};

	auto &&CheckAABBAlignment = [&](CPoint &QuadMin, CPoint &QuadMax) {
		CPoint QuadCenter = (QuadMin + QuadMax) / 2.0f;
		CPoint aQuadPoints[5] = {
			QuadMin, // Top left
			{QuadMax.x, QuadMin.y}, // Top right
			{QuadMin.x, QuadMax.y}, // Bottom left
			QuadMax, // Bottom right
			QuadCenter,
		};

		// Check all points with all the other points
		for(auto &QuadPoint : aQuadPoints)
		{
			// i is the quad point which is "aligned" and that we want to compare with
			for(int j = 0; j < 5; j++)
			{
				// j is the point we try to align
				CheckAlignment(QuadPoint, j);
			}
		}
	};

	// Iterate through all quads of the current layer
	// Compute AABB of all quads and check if the dragged AABB can be aligned to this AABB.
	for(size_t i = 0; i < pLayer->m_vQuads.size(); i++)
	{
		auto *pCurrentQuad = &pLayer->m_vQuads[i];
		if(Map()->IsQuadSelected(i)) // Don't check with other selected quads
			continue;

		// Get AABB of this quad
		CPoint QuadMin = pCurrentQuad->m_aPoints[0], QuadMax = pCurrentQuad->m_aPoints[0];
		for(int v = 1; v < 4; v++)
		{
			QuadMin.x = std::min(QuadMin.x, pCurrentQuad->m_aPoints[v].x);
			QuadMin.y = std::min(QuadMin.y, pCurrentQuad->m_aPoints[v].y);
			QuadMax.x = std::max(QuadMax.x, pCurrentQuad->m_aPoints[v].x);
			QuadMax.y = std::max(QuadMax.y, pCurrentQuad->m_aPoints[v].y);
		}

		CheckAABBAlignment(QuadMin, QuadMax);
	}

	// Finally, concatenate both alignment vectors into the output
	vAlignments.reserve(vAlignmentsX.size() + vAlignmentsY.size());
	vAlignments.insert(vAlignments.end(), vAlignmentsX.begin(), vAlignmentsX.end());
	vAlignments.insert(vAlignments.end(), vAlignmentsY.begin(), vAlignmentsY.end());
}

void CEditor::DrawPointAlignments(const std::vector<SAlignmentInfo> &vAlignments, ivec2 Offset) const
{
	if(!g_Config.m_EdAlignQuads)
		return;

	// Drawing an alignment is easy, we convert fixed to float for the aligned point coords
	// and we also convert the "changing" value after applying the offset (which might be edited to actually align the value with the alignment).
	Graphics()->SetColor(1, 0, 0.1f, 1);
	for(const SAlignmentInfo &Alignment : vAlignments)
	{
		// We don't use IGraphics::CLineItem to draw because we don't want to stop QuadsBegin(), quads work just fine.
		if(Alignment.m_Axis == EAxis::AXIS_X)
		{ // Alignment on X axis is same Y values but different X values
			IGraphics::CQuadItem Line(fx2f(Alignment.m_AlignedPoint.x), fx2f(Alignment.m_AlignedPoint.y), fx2f(Alignment.m_X + Offset.x - Alignment.m_AlignedPoint.x), 1.0f * MapView()->MouseWorldScale());
			Graphics()->QuadsDrawTL(&Line, 1);
		}
		else if(Alignment.m_Axis == EAxis::AXIS_Y)
		{ // Alignment on Y axis is same X values but different Y values
			IGraphics::CQuadItem Line(fx2f(Alignment.m_AlignedPoint.x), fx2f(Alignment.m_AlignedPoint.y), 1.0f * MapView()->MouseWorldScale(), fx2f(Alignment.m_Y + Offset.y - Alignment.m_AlignedPoint.y));
			Graphics()->QuadsDrawTL(&Line, 1);
		}
	}
}

void CEditor::DrawAABB(const SAxisAlignedBoundingBox &AABB, ivec2 Offset) const
{
	// Drawing an AABB is simply converting the points from fixed to float
	// Then making lines out of quads and drawing them
	vec2 TL = {fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_TL].x + Offset.x), fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_TL].y + Offset.y)};
	vec2 TR = {fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_TR].x + Offset.x), fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_TR].y + Offset.y)};
	vec2 BL = {fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_BL].x + Offset.x), fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_BL].y + Offset.y)};
	vec2 BR = {fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_BR].x + Offset.x), fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_BR].y + Offset.y)};
	vec2 Center = {fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_CENTER].x + Offset.x), fx2f(AABB.m_aPoints[SAxisAlignedBoundingBox::POINT_CENTER].y + Offset.y)};

	// We don't use IGraphics::CLineItem to draw because we don't want to stop QuadsBegin(), quads work just fine.
	IGraphics::CQuadItem Lines[4] = {
		{TL.x, TL.y, TR.x - TL.x, 1.0f * MapView()->MouseWorldScale()},
		{TL.x, TL.y, 1.0f * MapView()->MouseWorldScale(), BL.y - TL.y},
		{TR.x, TR.y, 1.0f * MapView()->MouseWorldScale(), BR.y - TR.y},
		{BL.x, BL.y, BR.x - BL.x, 1.0f * MapView()->MouseWorldScale()},
	};
	Graphics()->SetColor(1, 0, 1, 1);
	Graphics()->QuadsDrawTL(Lines, 4);

	IGraphics::CQuadItem CenterQuad(Center.x, Center.y, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
	Graphics()->QuadsDraw(&CenterQuad, 1);
}

void CEditor::QuadSelectionAABB(const std::shared_ptr<CLayerQuads> &pLayer, SAxisAlignedBoundingBox &OutAABB)
{
	// Compute an englobing AABB of the current selection of quads
	CPoint Min{
		std::numeric_limits<int>::max(),
		std::numeric_limits<int>::max(),
	};
	CPoint Max{
		std::numeric_limits<int>::min(),
		std::numeric_limits<int>::min(),
	};
	for(int Selected : Map()->m_vSelectedQuads)
	{
		CQuad *pQuad = &pLayer->m_vQuads[Selected];
		for(int i = 0; i < 4; i++)
		{
			auto *pPoint = &pQuad->m_aPoints[i];
			Min.x = std::min(Min.x, pPoint->x);
			Min.y = std::min(Min.y, pPoint->y);
			Max.x = std::max(Max.x, pPoint->x);
			Max.y = std::max(Max.y, pPoint->y);
		}
	}
	CPoint Center = (Min + Max) / 2.0f;
	CPoint aPoints[SAxisAlignedBoundingBox::NUM_POINTS] = {
		Min, // Top left
		{Max.x, Min.y}, // Top right
		{Min.x, Max.y}, // Bottom left
		Max, // Bottom right
		Center,
	};
	mem_copy(OutAABB.m_aPoints, aPoints, sizeof(CPoint) * SAxisAlignedBoundingBox::NUM_POINTS);
}

void CEditor::ApplyAlignments(const std::vector<SAlignmentInfo> &vAlignments, ivec2 &Offset)
{
	if(vAlignments.empty())
		return;

	// To find the alignments we simply iterate through the vector of alignments and find the first
	// X and Y alignments.
	// Then, we use the saved m_Diff to adjust the offset
	bvec2 GotAdjust = bvec2(false, false);
	ivec2 Adjust = ivec2(0, 0);
	for(const SAlignmentInfo &Alignment : vAlignments)
	{
		if(Alignment.m_Axis == EAxis::AXIS_X && !GotAdjust.y)
		{
			GotAdjust.y = true;
			Adjust.y = Alignment.m_Diff;
		}
		else if(Alignment.m_Axis == EAxis::AXIS_Y && !GotAdjust.x)
		{
			GotAdjust.x = true;
			Adjust.x = Alignment.m_Diff;
		}
	}

	Offset += Adjust;
}

void CEditor::ApplyAxisAlignment(ivec2 &Offset) const
{
	// This is used to preserve axis alignment when pressing `Shift`
	// Should be called before any other computation
	EAxis Axis = GetDragAxis(Offset);
	Offset.x = ((Axis == EAxis::AXIS_NONE || Axis == EAxis::AXIS_X) ? Offset.x : 0);
	Offset.y = ((Axis == EAxis::AXIS_NONE || Axis == EAxis::AXIS_Y) ? Offset.y : 0);
}

static CColor AverageColor(const std::vector<CQuad *> &vpQuads)
{
	CColor Average = {0, 0, 0, 0};
	for(CQuad *pQuad : vpQuads)
	{
		for(CColor Color : pQuad->m_aColors)
		{
			Average += Color;
		}
	}
	return Average / std::size(CQuad{}.m_aColors) / vpQuads.size();
}

void CEditor::DrawQuadPivotHandle(const CQuad *pQuad, bool Selected)
{
	const void *pId = &pQuad->m_aPoints[4]; // use pivot addr as id
	const vec2 Center = vec2(fx2f(pQuad->m_aPoints[4].x), fx2f(pQuad->m_aPoints[4].y));

	// draw selection background
	if(Selected)
	{
		Graphics()->SetColor(0, 0, 0, 1);
		IGraphics::CQuadItem QuadItem(Center.x, Center.y, 7.0f * MapView()->MouseWorldScale(), 7.0f * MapView()->MouseWorldScale());
		Graphics()->QuadsDraw(&QuadItem, 1);
	}

	if(Ui()->CheckActiveItem(pId) || Ui()->HotItem() == pId)
	{
		Graphics()->SetColor(1, 1, 1, 1);
	}
	else
	{
		Graphics()->SetColor(Selected ? ColorRGBA(1.0f, 0.0f, 1.0f, 1.0f) : ColorRGBA(0.0f, 1.0f, 0.0f, 1.0f));
	}

	IGraphics::CQuadItem QuadItem(Center.x, Center.y, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
	Graphics()->QuadsDraw(&QuadItem, 1);
}

void CEditor::DrawQuadPointHandles(const CQuad *pQuad, bool Selected)
{
	int ActiveItemCorner = -1;
	int HotItemCorner = -1;
	for(int CornerIndex = 0; CornerIndex < 4; CornerIndex++)
	{
		const void *pId = &pQuad->m_aPoints[CornerIndex];
		if(Ui()->CheckActiveItem(pId))
			ActiveItemCorner = CornerIndex;
		else if(Ui()->HotItem() == pId)
			HotItemCorner = CornerIndex;
	}
	const bool IsActive = (Selected && Map()->IsAnyQuadCornerSelected()) || ActiveItemCorner != -1 || HotItemCorner != -1;

	// draw all quad points at once
	if(!IsActive)
	{
		IGraphics::CQuadItem aQuadItems[4];
		for(int CornerIndex = 0; CornerIndex < 4; CornerIndex++)
		{
			const vec2 Center = vec2(fx2f(pQuad->m_aPoints[CornerIndex].x), fx2f(pQuad->m_aPoints[CornerIndex].y));
			aQuadItems[CornerIndex] = IGraphics::CQuadItem(Center.x, Center.y, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
		}
		Graphics()->SetColor(ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
		Graphics()->QuadsDraw(aQuadItems, 4);
		return;
	}

	// quad gets actively modified not just drawn
	for(int CornerIndex = 0; CornerIndex < 4; CornerIndex++)
	{
		const vec2 Center = vec2(fx2f(pQuad->m_aPoints[CornerIndex].x), fx2f(pQuad->m_aPoints[CornerIndex].y));
		const bool PointSelected = Selected && Map()->IsQuadCornerSelected(CornerIndex);

		// draw selection background
		if(PointSelected)
		{
			Graphics()->SetColor(0, 0, 0, 1);
			IGraphics::CQuadItem QuadItem(Center.x, Center.y, 7.0f * MapView()->MouseWorldScale(), 7.0f * MapView()->MouseWorldScale());
			Graphics()->QuadsDraw(&QuadItem, 1);
		}

		if(ActiveItemCorner == CornerIndex || HotItemCorner == CornerIndex)
		{
			Graphics()->SetColor(1, 1, 1, 1);
		}
		else
		{
			Graphics()->SetColor(PointSelected ? ColorRGBA(0.0f, 1.0f, 1.0f, 1.0f) : ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
		}

		IGraphics::CQuadItem QuadItem(Center.x, Center.y, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
		Graphics()->QuadsDraw(&QuadItem, 1);
	}
}

void CEditor::DoQuadPivotInteraction(int LayerIndex, const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int Index)
{
	enum
	{
		OP_NONE = 0,
		OP_SELECT,
		OP_MOVE_ALL,
		OP_MOVE_PIVOT,
		OP_ROTATE,
		OP_CONTEXT_MENU,
		OP_DELETE,
	};

	// some basic values
	const void *pId = &pQuad->m_aPoints[4]; // use pivot addr as id
	static std::vector<std::vector<CPoint>> s_vvRotatePoints;
	static int s_Operation = OP_NONE;
	static vec2 s_MouseStart = vec2(0.0f, 0.0f);
	static float s_RotateAngle = 0;
	static CPoint s_OriginalPosition;
	static std::vector<SAlignmentInfo> s_PivotAlignments; // Alignments per pivot per quad
	static std::vector<SAlignmentInfo> s_vAABBAlignments; // Alignments for one AABB (single quad or selection of multiple quads)
	static SAxisAlignedBoundingBox s_SelectionAABB; // Selection AABB
	static ivec2 s_LastOffset; // Last offset, stored as static so we can use it to draw every frame

	// get pivot
	const bool IgnoreGrid = Input()->AltIsPressed();

	auto &&GetDragOffset = [&]() -> ivec2 {
		vec2 Pos = MapView()->MouseWorldPos();
		if(MapView()->MapGrid()->IsEnabled() && !IgnoreGrid)
		{
			MapView()->MapGrid()->SnapToGrid(Pos);
		}
		return ivec2(f2fx(Pos.x) - s_OriginalPosition.x, f2fx(Pos.y) - s_OriginalPosition.y);
	};

	if(Ui()->CheckActiveItem(pId))
	{
		if(MapView()->MouseDeltaWorld() != vec2(0.0f, 0.0f))
		{
			if(s_Operation == OP_SELECT)
			{
				if(length_squared(s_MouseStart - Ui()->MousePos()) > 20.0f)
				{
					if(!Map()->IsQuadSelected(Index))
						Map()->SelectQuad(Index);

					s_OriginalPosition = pQuad->m_aPoints[4];

					if(Input()->ShiftIsPressed())
					{
						s_Operation = OP_MOVE_PIVOT;
						// When moving, we need to save the original position of all selected pivots
						for(int Selected : Map()->m_vSelectedQuads)
						{
							const CQuad *pCurrentQuad = &pLayer->m_vQuads[Selected];
							PreparePointDrag(pCurrentQuad, Selected, 4);
						}
					}
					else
					{
						s_Operation = OP_MOVE_ALL;
						// When moving, we need to save the original position of all selected quads points
						for(int Selected : Map()->m_vSelectedQuads)
						{
							const CQuad *pCurrentQuad = &pLayer->m_vQuads[Selected];
							for(size_t v = 0; v < 5; v++)
								PreparePointDrag(pCurrentQuad, Selected, v);
						}
						// And precompute AABB of selection since it will not change during drag
						if(g_Config.m_EdAlignQuads)
							QuadSelectionAABB(pLayer, s_SelectionAABB);
					}
				}
			}

			// check if we only should move pivot
			if(s_Operation == OP_MOVE_PIVOT)
			{
				Map()->m_QuadTracker.BeginQuadTrack(pLayer, Map()->m_vSelectedQuads, -1, LayerIndex);

				s_LastOffset = GetDragOffset(); // Update offset
				ApplyAxisAlignment(s_LastOffset); // Apply axis alignment to the offset

				ComputePointsAlignments(pLayer, true, s_LastOffset, s_PivotAlignments);
				ApplyAlignments(s_PivotAlignments, s_LastOffset);

				for(auto &Selected : Map()->m_vSelectedQuads)
				{
					CQuad *pCurrentQuad = &pLayer->m_vQuads[Selected];
					DoPointDrag(pCurrentQuad, Selected, 4, s_LastOffset);
				}
			}
			else if(s_Operation == OP_MOVE_ALL)
			{
				Map()->m_QuadTracker.BeginQuadTrack(pLayer, Map()->m_vSelectedQuads, -1, LayerIndex);

				// Compute drag offset
				s_LastOffset = GetDragOffset();
				ApplyAxisAlignment(s_LastOffset);

				// Then compute possible alignments with the selection AABB
				ComputeAABBAlignments(pLayer, s_SelectionAABB, s_LastOffset, s_vAABBAlignments);
				// Apply alignments before drag
				ApplyAlignments(s_vAABBAlignments, s_LastOffset);
				// Then do the drag
				for(int Selected : Map()->m_vSelectedQuads)
				{
					CQuad *pCurrentQuad = &pLayer->m_vQuads[Selected];
					for(int v = 0; v < 5; v++)
						DoPointDrag(pCurrentQuad, Selected, v, s_LastOffset);
				}
			}
			else if(s_Operation == OP_ROTATE)
			{
				Map()->m_QuadTracker.BeginQuadTrack(pLayer, Map()->m_vSelectedQuads, -1, LayerIndex);

				for(size_t i = 0; i < Map()->m_vSelectedQuads.size(); ++i)
				{
					CQuad *pCurrentQuad = &pLayer->m_vQuads[Map()->m_vSelectedQuads[i]];
					for(int v = 0; v < 4; v++)
					{
						pCurrentQuad->m_aPoints[v] = s_vvRotatePoints[i][v];
					}
					RotatePoints(pCurrentQuad->m_aPoints[4], pCurrentQuad->m_aPoints, 4, s_RotateAngle);
				}

				s_RotateAngle += Ui()->MouseDeltaX() * (Input()->ShiftIsPressed() ? 0.0001f : 0.002f);
			}
		}

		// Draw axis and alignments when moving
		if(s_Operation == OP_MOVE_PIVOT || s_Operation == OP_MOVE_ALL)
		{
			EAxis Axis = GetDragAxis(s_LastOffset);
			DrawAxis(Axis, s_OriginalPosition, pQuad->m_aPoints[4]);

			str_copy(m_aTooltip, Localize("Hold shift to keep alignment on one axis.", "Editor"));
		}

		if(s_Operation == OP_MOVE_PIVOT)
			DrawPointAlignments(s_PivotAlignments, s_LastOffset);

		if(s_Operation == OP_MOVE_ALL)
		{
			DrawPointAlignments(s_vAABBAlignments, s_LastOffset);

			if(g_Config.m_EdShowQuadsRect)
				DrawAABB(s_SelectionAABB, s_LastOffset);
		}

		if(s_Operation == OP_CONTEXT_MENU)
		{
			if(!Ui()->MouseButton(1))
			{
				if(Map()->m_vSelectedLayers.size() == 1)
				{
					m_QuadPopupContext.m_pEditor = this;
					m_QuadPopupContext.m_SelectedQuadIndex = Map()->FindSelectedQuadIndex(Index);
					dbg_assert(m_QuadPopupContext.m_SelectedQuadIndex >= 0, "Selected quad index not found for quad popup");
					m_QuadPopupContext.m_Color = PackColor(AverageColor(Map()->SelectedQuads()));
					Ui()->DoPopupMenu(&m_QuadPopupContext, Ui()->MouseX(), Ui()->MouseY(), 120, 269, &m_QuadPopupContext, PopupQuad, EditorWorkspace::PopupProperties());
					Ui()->DisableMouseLock();
				}
				s_Operation = OP_NONE;
				Ui()->SetActiveItem(nullptr);
			}
		}
		else if(s_Operation == OP_DELETE)
		{
			if(!Ui()->MouseButton(1))
			{
				if(Map()->m_vSelectedLayers.size() == 1)
				{
					Ui()->DisableMouseLock();
					Map()->OnModify();
					Map()->DeleteSelectedQuads();
				}
				s_Operation = OP_NONE;
				Ui()->SetActiveItem(nullptr);
			}
		}
		else if(s_Operation == OP_ROTATE)
		{
			if(Ui()->MouseButton(0))
			{
				Ui()->DisableMouseLock();
				s_Operation = OP_NONE;
				Ui()->SetActiveItem(nullptr);
				Map()->m_QuadTracker.EndQuadTrack();
			}
			else if(Ui()->MouseButton(1))
			{
				Ui()->DisableMouseLock();
				s_Operation = OP_NONE;
				Ui()->SetActiveItem(nullptr);

				// Reset points to old position
				for(size_t i = 0; i < Map()->m_vSelectedQuads.size(); ++i)
				{
					CQuad *pCurrentQuad = &pLayer->m_vQuads[Map()->m_vSelectedQuads[i]];
					for(int v = 0; v < 4; v++)
						pCurrentQuad->m_aPoints[v] = s_vvRotatePoints[i][v];
				}
			}
		}
		else
		{
			if(!Ui()->MouseButton(0))
			{
				if(s_Operation == OP_SELECT)
				{
					if(Input()->ShiftIsPressed())
						Map()->ToggleSelectQuad(Index);
					else
						Map()->SelectQuad(Index);
				}
				else if(s_Operation == OP_MOVE_PIVOT || s_Operation == OP_MOVE_ALL)
				{
					Map()->m_QuadTracker.EndQuadTrack();
				}

				Ui()->DisableMouseLock();
				s_Operation = OP_NONE;
				Ui()->SetActiveItem(nullptr);

				s_LastOffset = ivec2();
				s_OriginalPosition = ivec2();
				s_vAABBAlignments.clear();
				s_PivotAlignments.clear();
			}
		}
	}
	else if(Input()->KeyPress(KEY_R) && !Map()->m_vSelectedQuads.empty() && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen())
	{
		Ui()->EnableMouseLock(pId);
		Ui()->SetActiveItem(pId);
		s_Operation = OP_ROTATE;
		s_RotateAngle = 0;

		s_vvRotatePoints.clear();
		s_vvRotatePoints.resize(Map()->m_vSelectedQuads.size());
		for(size_t i = 0; i < Map()->m_vSelectedQuads.size(); ++i)
		{
			CQuad *pCurrentQuad = &pLayer->m_vQuads[Map()->m_vSelectedQuads[i]];

			s_vvRotatePoints[i].resize(4);
			s_vvRotatePoints[i][0] = pCurrentQuad->m_aPoints[0];
			s_vvRotatePoints[i][1] = pCurrentQuad->m_aPoints[1];
			s_vvRotatePoints[i][2] = pCurrentQuad->m_aPoints[2];
			s_vvRotatePoints[i][3] = pCurrentQuad->m_aPoints[3];
		}
	}
	else if(Ui()->HotItem() == pId)
	{
		m_pUiGotContext = pId;

		Graphics()->SetColor(1, 1, 1, 1);
		str_copy(m_aTooltip, Localize("Left mouse button to move. Hold shift to move pivot. Hold alt to ignore grid. Shift+right click to delete.", "Editor"));

		if(Ui()->MouseButton(0))
		{
			Ui()->SetActiveItem(pId);

			s_MouseStart = Ui()->MousePos();
			s_Operation = OP_SELECT;
		}
		else if(Ui()->MouseButtonClicked(1))
		{
			if(Input()->ShiftIsPressed())
			{
				s_Operation = OP_DELETE;

				if(!Map()->IsQuadSelected(Index))
					Map()->SelectQuad(Index);

				Ui()->SetActiveItem(pId);
			}
			else
			{
				s_Operation = OP_CONTEXT_MENU;

				if(!Map()->IsQuadSelected(Index))
					Map()->SelectQuad(Index);

				Ui()->SetActiveItem(pId);
			}
		}
	}
}

void CEditor::DoQuadPointInteraction(int LayerIndex, const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int QuadIndex, int PointIndex)
{
	const void *pId = &pQuad->m_aPoints[PointIndex];
	const bool IgnoreGrid = Input()->AltIsPressed();

	enum
	{
		OP_NONE = 0,
		OP_SELECT,
		OP_MOVEPOINT,
		OP_MOVEUV,
		OP_CONTEXT_MENU
	};

	static int s_Operation = OP_NONE;
	static vec2 s_MouseStart = vec2(0.0f, 0.0f);
	static CPoint s_OriginalPoint;
	static std::vector<SAlignmentInfo> s_Alignments; // Alignments
	static ivec2 s_LastOffset;

	auto &&GetDragOffset = [&]() -> ivec2 {
		vec2 Pos = MapView()->MouseWorldPos();
		if(MapView()->MapGrid()->IsEnabled() && !IgnoreGrid)
		{
			MapView()->MapGrid()->SnapToGrid(Pos);
		}
		return ivec2(f2fx(Pos.x) - s_OriginalPoint.x, f2fx(Pos.y) - s_OriginalPoint.y);
	};

	if(Ui()->CheckActiveItem(pId))
	{
		if(MapView()->MouseDeltaWorld() != vec2(0.0f, 0.0f))
		{
			if(s_Operation == OP_SELECT)
			{
				if(length_squared(s_MouseStart - Ui()->MousePos()) > 20.0f)
				{
					if(!Map()->IsQuadPointSelected(QuadIndex, PointIndex))
						Map()->SelectQuadPoint(QuadIndex, PointIndex);

					if(Input()->ShiftIsPressed())
					{
						s_Operation = OP_MOVEUV;
						Ui()->EnableMouseLock(pId);
					}
					else
					{
						s_Operation = OP_MOVEPOINT;
						// Save original positions before moving
						s_OriginalPoint = pQuad->m_aPoints[PointIndex];
						for(int Selected : Map()->m_vSelectedQuads)
						{
							for(int m = 0; m < 4; m++)
								if(Map()->IsQuadCornerSelected(m))
									PreparePointDrag(&pLayer->m_vQuads[Selected], Selected, m);
						}
					}
				}
			}

			if(s_Operation == OP_MOVEPOINT)
			{
				Map()->m_QuadTracker.BeginQuadTrack(pLayer, Map()->m_vSelectedQuads, -1, LayerIndex);

				s_LastOffset = GetDragOffset(); // Update offset
				ApplyAxisAlignment(s_LastOffset); // Apply axis alignment to offset

				ComputePointsAlignments(pLayer, false, s_LastOffset, s_Alignments);
				ApplyAlignments(s_Alignments, s_LastOffset);

				for(int Selected : Map()->m_vSelectedQuads)
				{
					for(int m = 0; m < 4; m++)
					{
						if(Map()->IsQuadCornerSelected(m))
						{
							DoPointDrag(&pLayer->m_vQuads[Selected], Selected, m, s_LastOffset);
						}
					}
				}
			}
			else if(s_Operation == OP_MOVEUV)
			{
				int SelectedPoints = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3);

				Map()->m_QuadTracker.BeginQuadPointPropTrack(pLayer, Map()->m_vSelectedQuads, SelectedPoints, -1, LayerIndex);
				Map()->m_QuadTracker.AddQuadPointPropTrack(EQuadPointProp::PROP_TEX_U);
				Map()->m_QuadTracker.AddQuadPointPropTrack(EQuadPointProp::PROP_TEX_V);

				for(int Selected : Map()->m_vSelectedQuads)
				{
					CQuad *pSelectedQuad = &pLayer->m_vQuads[Selected];
					for(int m = 0; m < 4; m++)
					{
						if(Map()->IsQuadCornerSelected(m))
						{
							// 0,2;1,3 - line x
							// 0,1;2,3 - line y

							pSelectedQuad->m_aTexcoords[m].x += f2fx(MapView()->MouseDeltaWorld().x * 0.001f);
							pSelectedQuad->m_aTexcoords[(m + 2) % 4].x += f2fx(MapView()->MouseDeltaWorld().x * 0.001f);

							pSelectedQuad->m_aTexcoords[m].y += f2fx(MapView()->MouseDeltaWorld().y * 0.001f);
							pSelectedQuad->m_aTexcoords[m ^ 1].y += f2fx(MapView()->MouseDeltaWorld().y * 0.001f);
						}
					}
				}
			}
		}

		// Draw axis and alignments when dragging
		if(s_Operation == OP_MOVEPOINT)
		{
			Graphics()->SetColor(1, 0, 0.1f, 1);

			// Axis
			EAxis Axis = GetDragAxis(s_LastOffset);
			DrawAxis(Axis, s_OriginalPoint, pQuad->m_aPoints[PointIndex]);

			// Alignments
			DrawPointAlignments(s_Alignments, s_LastOffset);

			str_copy(m_aTooltip, Localize("Hold shift to keep alignment on one axis.", "Editor"));
		}

		if(s_Operation == OP_CONTEXT_MENU)
		{
			if(!Ui()->MouseButton(1))
			{
				if(Map()->m_vSelectedLayers.size() == 1)
				{
					if(!Map()->IsQuadSelected(QuadIndex))
						Map()->SelectQuad(QuadIndex);

					m_PointPopupContext.m_pEditor = this;
					m_PointPopupContext.m_SelectedQuadPoint = PointIndex;
					m_PointPopupContext.m_SelectedQuadIndex = Map()->FindSelectedQuadIndex(QuadIndex);
					dbg_assert(m_PointPopupContext.m_SelectedQuadIndex >= 0, "Selected quad index not found for quad point popup");
					Ui()->DoPopupMenu(&m_PointPopupContext, Ui()->MouseX(), Ui()->MouseY(), 120, 75, &m_PointPopupContext, PopupPoint, EditorWorkspace::PopupProperties());
				}
				Ui()->SetActiveItem(nullptr);
			}
		}
		else
		{
			if(!Ui()->MouseButton(0))
			{
				if(s_Operation == OP_SELECT)
				{
					if(Input()->ShiftIsPressed())
						Map()->ToggleSelectQuadPoint(QuadIndex, PointIndex);
					else
						Map()->SelectQuadPoint(QuadIndex, PointIndex);
				}

				if(s_Operation == OP_MOVEPOINT)
				{
					Map()->m_QuadTracker.EndQuadTrack();
				}
				else if(s_Operation == OP_MOVEUV)
				{
					Map()->m_QuadTracker.EndQuadPointPropTrackAll();
				}

				Ui()->DisableMouseLock();
				Ui()->SetActiveItem(nullptr);
			}
		}

		Graphics()->SetColor(1, 1, 1, 1);
	}
	else if(Ui()->HotItem() == pId)
	{
		m_pUiGotContext = pId;

		Graphics()->SetColor(1, 1, 1, 1);
		str_copy(m_aTooltip, Localize("Left mouse button to move. Hold shift to move the texture. Hold alt to ignore grid.", "Editor"));

		if(Ui()->MouseButton(0))
		{
			Ui()->SetActiveItem(pId);

			s_MouseStart = Ui()->MousePos();
			s_Operation = OP_SELECT;
		}
		else if(Ui()->MouseButtonClicked(1))
		{
			s_Operation = OP_CONTEXT_MENU;

			Ui()->SetActiveItem(pId);

			if(!Map()->IsQuadPointSelected(QuadIndex, PointIndex))
				Map()->SelectQuadPoint(QuadIndex, PointIndex);
		}
	}
}

void CEditor::DoQuadEnvelopes(const CLayerQuads *pLayerQuads)
{
	const std::vector<CQuad> &vQuads = pLayerQuads->m_vQuads;
	if(vQuads.empty())
	{
		return;
	}

	std::vector<std::pair<const CQuad *, CEnvelope *>> vQuadsWithEnvelopes;
	vQuadsWithEnvelopes.reserve(vQuads.size());
	for(const auto &Quad : vQuads)
	{
		if(m_ActiveEnvelopePreview != EEnvelopePreview::ALL &&
			!(m_ActiveEnvelopePreview == EEnvelopePreview::SELECTED && Quad.m_PosEnv == Map()->m_SelectedEnvelope))
		{
			continue;
		}
		if(Quad.m_PosEnv < 0 ||
			Quad.m_PosEnv >= (int)Map()->m_vpEnvelopes.size() ||
			Map()->m_vpEnvelopes[Quad.m_PosEnv]->m_vPoints.empty())
		{
			continue;
		}
		vQuadsWithEnvelopes.emplace_back(&Quad, Map()->m_vpEnvelopes[Quad.m_PosEnv].get());
	}
	if(vQuadsWithEnvelopes.empty())
	{
		return;
	}

	Map()->SelectedGroup()->MapScreen();

	// Draw lines between points
	Graphics()->TextureClear();
	IGraphics::CLineItemBatch LineItemBatch;
	Graphics()->LinesBatchBegin(&LineItemBatch);
	Graphics()->SetColor(ColorRGBA(0.0f, 1.0f, 1.0f, 0.75f));
	for(const auto &[pQuad, pEnvelope] : vQuadsWithEnvelopes)
	{
		if(pEnvelope->m_vPoints.size() < 2)
		{
			continue;
		}

		const CPoint *pPivotPoint = &pQuad->m_aPoints[4];
		const vec2 PivotPoint = vec2(fx2f(pPivotPoint->x), fx2f(pPivotPoint->y));

		std::vector<CFixedTime> vTimes;
		for(const auto &Point : pEnvelope->m_vPoints)
			if(Point.HasChannel(0) || Point.HasChannel(1))
				vTimes.push_back(Point.m_Time);
		std::sort(vTimes.begin(), vTimes.end());
		vTimes.erase(std::unique(vTimes.begin(), vTimes.end()), vTimes.end());
		for(size_t i = 0; i + 1 < vTimes.size(); ++i)
		{
			const float Begin = vTimes[i].AsSeconds(), End = vTimes[i + 1].AsSeconds();
			const CEnvelope::CPoint *apPrevious[2] = {};
			for(const auto &Point : pEnvelope->m_vPoints)
				for(int c = 0; c < 2; ++c)
					if(Point.HasChannel(c) && Point.m_Time <= vTimes[i] && (!apPrevious[c] || Point.m_Time >= apPrevious[c]->m_Time))
						apPrevious[c] = &Point;
			const bool Curved = (apPrevious[0] && apPrevious[0]->m_Curvetype != CURVETYPE_LINEAR) || (apPrevious[1] && apPrevious[1]->m_Curvetype != CURVETYPE_LINEAR);
			const int Steps = Curved ? std::clamp(round_to_int((End - Begin) * 10.0f), 50, 150) : 1;
			ColorRGBA StartPosition(0, 0, 0, 0);
			pEnvelope->Eval(Begin, StartPosition, 2, false);
			for(int Step = 1; Step <= Steps; ++Step)
			{
				ColorRGBA EndPosition(0, 0, 0, 0);
				pEnvelope->Eval(Begin + (End - Begin) * Step / Steps, EndPosition, 2, false);
				const IGraphics::CLineItem Item(PivotPoint + vec2(StartPosition.r, StartPosition.g), PivotPoint + vec2(EndPosition.r, EndPosition.g));
				Graphics()->LinesBatchDraw(&LineItemBatch, &Item, 1);
				StartPosition = EndPosition;
			}
		}
	}
	Graphics()->LinesBatchEnd(&LineItemBatch);

	// Draw quads at points
	if(pLayerQuads->m_Image >= 0 && pLayerQuads->m_Image < (int)Map()->m_vpImages.size())
	{
		Graphics()->TextureSet(Map()->m_vpImages[pLayerQuads->m_Image]->m_Texture);
	}
	else
	{
		Graphics()->TextureClear();
	}
	Graphics()->QuadsBegin();
	for(const auto &[pQuad, pEnvelope] : vQuadsWithEnvelopes)
	{
		for(size_t PointIndex = 0; PointIndex < pEnvelope->m_vPoints.size(); PointIndex++)
		{
			const CEnvPoint_runtime &EnvPoint = pEnvelope->m_vPoints[PointIndex];
			ColorRGBA Position(0, 0, 0, 0);
			pEnvelope->Eval(EnvPoint.m_Time.AsSeconds(), Position, 3, false);
			const vec2 Offset(Position.r, Position.g);
			const float Rotation = Position.b / 180.0f * pi;

			const float Alpha =
				((Map()->m_SelectedQuadEnvelope == pQuad->m_PosEnv && Map()->m_SelectedQuadEnvelopePoint == (int)PointIndex) ||
					(m_EnvelopeEditor.IsPointOperationActive() && Map()->m_SelectedEnvelope == pQuad->m_PosEnv && Map()->IsEnvPointSelected(PointIndex))) ?
					0.65f :
					0.35f;
			Graphics()->SetColor4(
				ColorRGBA(pQuad->m_aColors[0].r, pQuad->m_aColors[0].g, pQuad->m_aColors[0].b, pQuad->m_aColors[0].a).Multiply(1.0f / 255.0f).WithMultipliedAlpha(Alpha),
				ColorRGBA(pQuad->m_aColors[1].r, pQuad->m_aColors[1].g, pQuad->m_aColors[1].b, pQuad->m_aColors[1].a).Multiply(1.0f / 255.0f).WithMultipliedAlpha(Alpha),
				ColorRGBA(pQuad->m_aColors[3].r, pQuad->m_aColors[3].g, pQuad->m_aColors[3].b, pQuad->m_aColors[3].a).Multiply(1.0f / 255.0f).WithMultipliedAlpha(Alpha),
				ColorRGBA(pQuad->m_aColors[2].r, pQuad->m_aColors[2].g, pQuad->m_aColors[2].b, pQuad->m_aColors[2].a).Multiply(1.0f / 255.0f).WithMultipliedAlpha(Alpha));

			const CPoint *pPoints;
			CPoint aRotated[4];
			if(Rotation == 0.0f)
			{
				pPoints = pQuad->m_aPoints;
			}
			else
			{
				std::copy_n(pQuad->m_aPoints, std::size(aRotated), aRotated);
				RotatePoints(pQuad->m_aPoints[4], aRotated, std::size(aRotated), Rotation);
				pPoints = aRotated;
			}
			Graphics()->QuadsSetSubsetFree(
				fx2f(pQuad->m_aTexcoords[0].x), fx2f(pQuad->m_aTexcoords[0].y),
				fx2f(pQuad->m_aTexcoords[1].x), fx2f(pQuad->m_aTexcoords[1].y),
				fx2f(pQuad->m_aTexcoords[2].x), fx2f(pQuad->m_aTexcoords[2].y),
				fx2f(pQuad->m_aTexcoords[3].x), fx2f(pQuad->m_aTexcoords[3].y));

			const IGraphics::CFreeformItem Freeform(
				fx2f(pPoints[0].x) + Offset.x, fx2f(pPoints[0].y) + Offset.y,
				fx2f(pPoints[1].x) + Offset.x, fx2f(pPoints[1].y) + Offset.y,
				fx2f(pPoints[2].x) + Offset.x, fx2f(pPoints[2].y) + Offset.y,
				fx2f(pPoints[3].x) + Offset.x, fx2f(pPoints[3].y) + Offset.y);
			Graphics()->QuadsDrawFreeform(&Freeform, 1);
		}
	}
	Graphics()->QuadsEnd();

	// Draw quad envelope point handles
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	for(const auto &[pQuad, pEnvelope] : vQuadsWithEnvelopes)
	{
		for(size_t PointIndex = 0; PointIndex < pEnvelope->m_vPoints.size(); PointIndex++)
		{
			DoQuadEnvPoint(pQuad, pEnvelope, pQuad - vQuads.data(), PointIndex);
		}
	}
	Graphics()->QuadsEnd();
}

void CEditor::DoQuadEnvPoint(const CQuad *pQuad, CEnvelope *pEnvelope, int QuadIndex, int PointIndex)
{
	CEnvelope::CPoint *pPoint = &pEnvelope->m_vPoints[PointIndex];
	const int Channel = pPoint->m_Channel;
	if(Channel < 0 || Channel >= CEnvPoint::MAX_CHANNELS || !(Map()->m_EnvelopeEditorState.m_ActiveChannels & (1 << Channel)))
		return;
	ColorRGBA Position(0, 0, 0, 0);
	pEnvelope->Eval(pPoint->m_Time.AsSeconds(), Position, 3, false);
	const vec2 Center(fx2f(pQuad->m_aPoints[4].x) + Position.r, fx2f(pQuad->m_aPoints[4].y) + Position.g);
	const bool IgnoreGrid = Input()->AltIsPressed();

	if(Ui()->CheckActiveItem(pPoint) && Map()->m_CurrentQuadIndex == QuadIndex)
	{
		if(MapView()->MouseDeltaWorld() != vec2(0.0f, 0.0f))
		{
			const int PreviousValue = pPoint->m_aValues[Channel];
			if(m_QuadEnvelopePointOperation == EQuadEnvelopePointOperation::MOVE)
			{
				vec2 Pos = MapView()->MouseWorldPos();
				if(MapView()->MapGrid()->IsEnabled() && !IgnoreGrid)
				{
					MapView()->MapGrid()->SnapToGrid(Pos);
				}
				if(Channel == 0)
					pPoint->m_aValues[0] = f2fx(Pos.x) - pQuad->m_aPoints[4].x;
				if(Channel == 1)
					pPoint->m_aValues[1] = f2fx(Pos.y) - pQuad->m_aPoints[4].y;
			}
			else if(m_QuadEnvelopePointOperation == EQuadEnvelopePointOperation::ROTATE && Channel == 2)
			{
				pPoint->m_aValues[2] += 10 * Ui()->MouseDeltaX();
			}
			if(pPoint->m_aValues[Channel] != PreviousValue)
				Map()->OnModify();
		}

		if(!Ui()->MouseButton(0))
		{
			Ui()->DisableMouseLock();
			m_QuadEnvelopePointOperation = EQuadEnvelopePointOperation::NONE;
			Ui()->SetActiveItem(nullptr);
			Map()->m_SelectedQuadEnvelope = -1;
			Map()->m_SelectedQuadEnvelopePoint = -1;
		}

		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
	}
	else if(Ui()->HotItem() == pPoint && Map()->m_CurrentQuadIndex == QuadIndex)
	{
		Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		str_copy(m_aTooltip, Localize("Left mouse button to move. Hold ctrl to rotate. Hold alt to ignore grid.", "Editor"));

		if(Ui()->MouseButton(0))
		{
			if(Input()->ModifierIsPressed())
			{
				Ui()->EnableMouseLock(pPoint);
				m_QuadEnvelopePointOperation = EQuadEnvelopePointOperation::ROTATE;
			}
			else
			{
				m_QuadEnvelopePointOperation = EQuadEnvelopePointOperation::MOVE;
			}
			Map()->SelectQuad(QuadIndex);
			if(Map()->m_SelectedEnvelope != pQuad->m_PosEnv)
			{
				Map()->m_SelectedEnvelope = pQuad->m_PosEnv;
				Map()->SelectEnvPoint(PointIndex);
			}
			Map()->m_SelectedQuadEnvelope = pQuad->m_PosEnv;
			Map()->m_SelectedQuadEnvelopePoint = PointIndex;
			Ui()->SetActiveItem(pPoint);
		}
		else
		{
			Map()->m_SelectedQuadEnvelope = -1;
			Map()->m_SelectedQuadEnvelopePoint = -1;
		}
	}
	else
	{
		Graphics()->SetColor(ColorRGBA(0.0f, 1.0f, 1.0f, 1.0f));
	}

	IGraphics::CQuadItem QuadItem(Center.x, Center.y, 5.0f * MapView()->MouseWorldScale(), 5.0f * MapView()->MouseWorldScale());
	Graphics()->QuadsDraw(&QuadItem, 1);
}

void CEditor::UpdateHotQuadPoint(const CLayerQuads *pLayer, const std::vector<bool> &vQuadSelected)
{
	if(Map()->SelectedLayer(0).get() != pLayer)
		return;

	const vec2 MouseWorld = MapView()->MouseWorldPos();

	const float Scale = MapView()->MouseWorldScale();
	bool MinSelected = false;
	float MinDist = 500.0f;
	const void *pMinPointId = nullptr;

	const auto UpdateMinimum = [&](vec2 Position, const void *pId, bool Selected) {
		const float CurrDist = distance_squared(Position, MouseWorld) / (Scale * Scale);
		if(CurrDist < MinDist || (pMinPointId && CurrDist == MinDist && Selected && !MinSelected))
		{
			MinSelected = Selected;
			MinDist = CurrDist;
			pMinPointId = pId;
			return true;
		}
		return false;
	};

	for(const CQuad &Quad : pLayer->m_vQuads)
	{
		const size_t QuadIndex = &Quad - pLayer->m_vQuads.data();
		const bool QuadSelected = QuadIndex < vQuadSelected.size() && vQuadSelected[QuadIndex];

		if(m_ShowEnvelopePreview &&
			m_ActiveEnvelopePreview != EEnvelopePreview::NONE &&
			Quad.m_PosEnv >= 0 &&
			Quad.m_PosEnv < (int)Map()->m_vpEnvelopes.size())
		{
			for(const auto &EnvPoint : Map()->m_vpEnvelopes[Quad.m_PosEnv]->m_vPoints)
			{
				const int Channel = EnvPoint.m_Channel;
				if(Channel < 0 || Channel >= CEnvPoint::MAX_CHANNELS || !(Map()->m_EnvelopeEditorState.m_ActiveChannels & (1 << Channel)))
					continue;
				ColorRGBA Value(0, 0, 0, 0);
				Map()->m_vpEnvelopes[Quad.m_PosEnv]->Eval(EnvPoint.m_Time.AsSeconds(), Value, 2, false);
				const vec2 Position(fx2f(Quad.m_aPoints[4].x) + Value.r, fx2f(Quad.m_aPoints[4].y) + Value.g);
				if(UpdateMinimum(Position, &EnvPoint, QuadSelected) && Ui()->ActiveItem() == nullptr)
				{
					Map()->m_CurrentQuadIndex = (int)QuadIndex;
				}
			}
		}

		for(const auto &Point : Quad.m_aPoints)
		{
			UpdateMinimum(vec2(fx2f(Point.x), fx2f(Point.y)), &Point, QuadSelected);
		}
	}

	if(pMinPointId != nullptr)
	{
		Ui()->SetHotItem(pMinPointId);
	}
}

void CEditor::DoColorPickerButton(const void *pId, const CUIRect *pRect, ColorRGBA Color, const std::function<void(ColorRGBA Color)> &SetColor, bool Swatch)
{
	CUIRect ColorRect = *pRect;
	if(Swatch)
	{
		const float Size = std::max(3.0f, Ui()->HotItem() == pId ? ColorRect.w : ColorRect.w - EditorWorkspace::GAP);
		ColorRect = {pRect->Center().x - Size / 2, pRect->Center().y - Size / 2, Size, Size};
	}
	const float Radius = Swatch ? EditorWorkspace::Style::RADIUS : ui_token::radius::SMALL_MENU;
	ColorRect.Draw(ui_token::color::TEXT_PRIMARY.WithAlpha((Swatch ? 0.18f : 0.5f) * Ui()->ButtonColorMul(pId)), IGraphics::CORNER_ALL, Radius);
	ColorRect.Margin(1.0f, &ColorRect);
	ColorRect.Draw(Color, IGraphics::CORNER_ALL, Radius - 1.0f);

	const int ButtonResult = DoButtonLogic(pId, 0, pRect, BUTTONFLAG_ALL, Localize("Click to show the color picker. Shift+right click to copy color to clipboard. Shift+left click to paste color from clipboard.", "Editor"));
	if(Input()->ShiftIsPressed())
	{
		if(ButtonResult == 1)
		{
			std::string Clipboard = Input()->GetClipboardText();
			if(Clipboard[0] == '#' || Clipboard[0] == '$') // ignore leading # (web color format) and $ (console color format)
				Clipboard = Clipboard.substr(1);
			if(str_isallnum_hex(Clipboard.c_str()))
			{
				std::optional<ColorRGBA> ParsedColor = color_parse<ColorRGBA>(Clipboard.c_str());
				if(ParsedColor)
				{
					m_ColorPickerPopupContext.m_State = EEditState::ONE_GO;
					SetColor(ParsedColor.value());
				}
			}
		}
		else if(ButtonResult == 2)
		{
			char aClipboard[9];
			str_format(aClipboard, sizeof(aClipboard), "%08X", Color.PackAlphaLast());
			Input()->SetClipboardText(aClipboard);
		}
	}
	else if(ButtonResult > 0)
	{
		if(m_ColorPickerPopupContext.m_ColorMode == CUi::SColorPickerPopupContext::MODE_UNSET)
			m_ColorPickerPopupContext.m_ColorMode = CUi::SColorPickerPopupContext::MODE_RGBA;
		m_ColorPickerPopupContext.m_RgbaColor = Color;
		m_ColorPickerPopupContext.m_HslaColor = color_cast<ColorHSLA>(Color);
		m_ColorPickerPopupContext.m_HsvaColor = color_cast<ColorHSVA>(m_ColorPickerPopupContext.m_HslaColor);
		m_ColorPickerPopupContext.m_Alpha = true;
		m_ColorPickerPopupContext.m_State = EEditState::NONE;
		m_pColorPickerPopupActiveId = pId;
		Ui()->ShowPopupColorPicker(Ui()->MouseX(), Ui()->MouseY(), &m_ColorPickerPopupContext);
	}

	if(m_pColorPickerPopupActiveId != pId)
		return;

	const ColorRGBA PickerColor = m_ColorPickerPopupContext.m_RgbaColor;
	if(Ui()->IsPopupOpen(&m_ColorPickerPopupContext))
	{
		SetColor(PickerColor);
		return;
	}

	m_pColorPickerPopupActiveId = nullptr;
	EEditState &State = m_ColorPickerPopupContext.m_State;
	if(State == EEditState::EDITING)
		State = EEditState::END;
	else if(State == EEditState::START || (State == EEditState::NONE && PickerColor.PackAlphaLast() != Color.PackAlphaLast()))
		State = EEditState::ONE_GO;

	if(State != EEditState::NONE)
		SetColor(PickerColor);
	State = EEditState::NONE;
}

bool CEditor::IsAllowPlaceUnusedTiles() const
{
	// explicit allow and implicit allow
	return m_AllowPlaceUnusedTiles != EUnusedEntities::NOT_ALLOWED;
}

static bool EditorSavePathsEqual(const char *pFirst, const char *pSecond)
{
#if defined(CONF_FAMILY_WINDOWS)
	return str_utf8_comp_nocase(pFirst, pSecond) == 0;
#else
	return str_comp(pFirst, pSecond) == 0;
#endif
}

bool CEditor::HasUnsavedData() const
{
	return std::any_of(m_vpMaps.begin(), m_vpMaps.end(), [&](const auto &pMap) {
		if(pMap->m_Modified)
			return true;
		if(!pMap->m_ValidSaveFilename || pMap->m_aFilename[0] == '\0')
			return false;

		return std::any_of(m_WriterFinishJobs.begin(), m_WriterFinishJobs.end(), [&](const auto &pJob) {
			return pJob->Map() == pMap.get() && EditorSavePathsEqual(pMap->m_aFilename, pJob->RealFilename()) &&
			       (pJob->State() != IJob::STATE_DONE || pJob->ErrorMessage()[0] != '\0');
		});
	});
}

void CEditor::SLayerPanelState::Reset()
{
	m_Operation = ELayerOperation::NONE;
	m_PreviousOperation = ELayerOperation::NONE;
	m_pDraggedButton = nullptr;
	m_InitialMouseY = 0.0f;
	m_InitialCutHeight = 0.0f;
	m_ScrollToSelectionNext = false;
	m_PopupGroupId = {};
	m_LayerPopupContext = {};
}

void CEditor::OpenLayerProperties(int Index, vec2 Position)
{
	auto &Context = m_LayerPanelState.m_LayerPopupContext;
	Context.m_pEditor = this;
	Context.m_vpLayers.clear();
	Context.m_vLayerIndices.clear();
	auto &vSelection = Map()->m_vSelectedLayers;
	if(vSelection.size() > 1)
	{
		// 原生多选属性弹窗由第一个图层决定类型。混合类型保留单层菜单。
		const auto It = std::find(vSelection.begin(), vSelection.end(), Index);
		if(It == vSelection.end())
			return;
		std::iter_swap(vSelection.begin(), It);
		for(size_t i = 0; i < vSelection.size(); ++i)
		{
			const auto pLayer = Map()->SelectedLayerType((int)i, LAYERTYPE_TILES);
			if(!pLayer)
			{
				Context.m_vpLayers.clear();
				Context.m_vLayerIndices.clear();
				break;
			}
			Context.m_vpLayers.push_back(std::static_pointer_cast<CLayerTiles>(pLayer));
			Context.m_vLayerIndices.push_back(vSelection[i]);
		}
	}
	Ui()->DoPopupMenu(&Context, Position.x, Position.y, 150, 300, &Context, PopupLayer, EditorWorkspace::PopupProperties());
}

void CEditor::RenderLayers(CUIRect LayersBox)
{
	const float RowHeight = EditorWorkspace::TAB + EditorWorkspace::GAP;
	char aBuf[64];
	SLayerPanelState &State = m_LayerPanelState;

	const auto GroupName = [&](int g, char (&aName)[64]) {
		const auto &Group = *Map()->m_vpGroups[g];
		if(Group.m_aName[0])
			str_format(aName, sizeof(aName), "%d   %s", g, Group.m_aName);
		else
			str_format(aName, sizeof(aName), Localize("Group %d", "Editor"), g);
	};
	const auto LayerName = [&](int g, int i, char (&aName)[64]) {
		aName[0] = 0;
		if(Map()->m_vpGroups[g]->m_vpLayers[i]->m_aName[0])
		{
			str_copy(aName, Map()->m_vpGroups[g]->m_vpLayers[i]->m_aName);
		}
		else
		{
			if(Map()->m_vpGroups[g]->m_vpLayers[i]->m_Type == LAYERTYPE_TILES)
			{
				std::shared_ptr<CLayerTiles> pTiles = std::static_pointer_cast<CLayerTiles>(Map()->m_vpGroups[g]->m_vpLayers[i]);
				str_copy(aName, pTiles->m_Image >= 0 && (size_t)pTiles->m_Image < Map()->m_vpImages.size() ? Map()->m_vpImages[pTiles->m_Image]->m_aName : Localize("Tiles", "Editor"));
			}
			else if(Map()->m_vpGroups[g]->m_vpLayers[i]->m_Type == LAYERTYPE_QUADS)
			{
				std::shared_ptr<CLayerQuads> pQuads = std::static_pointer_cast<CLayerQuads>(Map()->m_vpGroups[g]->m_vpLayers[i]);
				str_copy(aName, pQuads->m_Image >= 0 && (size_t)pQuads->m_Image < Map()->m_vpImages.size() ? Map()->m_vpImages[pQuads->m_Image]->m_aName : Localize("Quads", "Editor"));
			}
			else if(Map()->m_vpGroups[g]->m_vpLayers[i]->m_Type == LAYERTYPE_SOUNDS)
			{
				std::shared_ptr<CLayerSounds> pSounds = std::static_pointer_cast<CLayerSounds>(Map()->m_vpGroups[g]->m_vpLayers[i]);
				str_copy(aName, pSounds->m_Sound >= 0 && (size_t)pSounds->m_Sound < Map()->m_vpSounds.size() ? Map()->m_vpSounds[pSounds->m_Sound]->m_aName : Localize("Sound", "Editor"));
			}
		}
	};
	if(LayersBox.h >= 3 * RowHeight)
	{
		CUIRect Search;
		LayersBox.HSplitTop(RowHeight, &Search, &LayersBox);
		LayersBox.HSplitTop(EditorWorkspace::GAP, nullptr, &LayersBox);
		State.m_Search.SetEmptyText(Localize("Search groups and layers", "Editor"));
		const bool Changed = DoClearableEditBox(&State.m_Search, &Search, 10.0f);
		const bool Navigate = State.m_Search.IsActive() && !Ui()->IsPopupOpen() && m_Dialog == DIALOG_NONE;
		const bool Previous = Navigate && Input()->KeyPress(KEY_UP);
		const bool Next = Navigate && Input()->KeyPress(KEY_DOWN);
		if((Changed || Previous || Next) && !State.m_Search.IsEmpty() && State.m_Operation == ELayerOperation::NONE)
		{
			const char *pQuery = State.m_Search.GetString();
			const int Step = Previous ? -1 : 1;
			const bool First = Changed || Map()->m_vSelectedLayers.empty();
			int g = First ? 0 : Map()->m_SelectedGroup;
			const int StartGroup = g;
			for(; g >= 0 && g < (int)Map()->m_vpGroups.size(); g += Step)
			{
				auto &Group = *Map()->m_vpGroups[g];
				GroupName(g, aBuf);
				const bool GroupMatches = str_utf8_find_nocase(aBuf, pQuery) != nullptr;
				int i = Previous ? (int)Group.m_vpLayers.size() - 1 : 0;
				if(!First && g == StartGroup)
					i = (Previous ? *std::min_element(Map()->m_vSelectedLayers.begin(), Map()->m_vSelectedLayers.end()) :
							*std::max_element(Map()->m_vSelectedLayers.begin(), Map()->m_vSelectedLayers.end())) +
					    Step;
				for(; i >= 0 && i < (int)Group.m_vpLayers.size(); i += Step)
				{
					LayerName(g, i, aBuf);
					if(GroupMatches || str_utf8_find_nocase(aBuf, pQuery))
					{
						Group.m_Collapse = false;
						Map()->SelectLayer(i, g);
						State.m_ScrollToSelectionNext = true;
						break;
					}
				}
				if(i >= 0 && i < (int)Group.m_vpLayers.size())
					break;
			}
		}
	}
	else if(State.m_Search.IsActive())
		Ui()->ReleaseActiveTextInput(&State.m_Search);

	CUIRect UnscrolledLayersBox = LayersBox;

	CScrollRegion &ScrollRegion = Map()->m_EditorUiElements.m_LayersScrollRegion;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollbarThickness = 10.0f;
	ScrollParams.m_ScrollbarMargin = 3.0f;
	ScrollParams.m_ScrollUnit = RowHeight * 5.0f;
	ScrollRegion.Begin(&LayersBox, &ScrollParams);

	constexpr float MinDragDistance = 5.0f;
	int GroupAfterDraggedLayer = -1;
	int LayerAfterDraggedLayer = -1;
	bool DraggedPositionFound = false;
	bool MoveLayers = false;
	bool MoveGroup = false;
	bool StartDragLayer = false;
	bool StartDragGroup = false;
	std::vector<int> vButtonsPerGroup;

	auto SetOperation = [&](ELayerOperation Operation) {
		if(Operation != State.m_Operation)
		{
			State.m_PreviousOperation = State.m_Operation;
			State.m_Operation = Operation;
			if(Operation == ELayerOperation::NONE)
			{
				State.m_pDraggedButton = nullptr;
			}
		}
	};

	vButtonsPerGroup.reserve(Map()->m_vpGroups.size());
	for(const std::shared_ptr<CLayerGroup> &pGroup : Map()->m_vpGroups)
	{
		vButtonsPerGroup.push_back(pGroup->m_vpLayers.size() + 1);
	}

	if(State.m_pDraggedButton != nullptr && Ui()->ActiveItem() != State.m_pDraggedButton)
	{
		SetOperation(ELayerOperation::NONE);
	}

	if(State.m_Operation == ELayerOperation::LAYER_DRAG || State.m_Operation == ELayerOperation::GROUP_DRAG)
	{
		float MinDraggableValue = UnscrolledLayersBox.y;
		float MaxDraggableValue = MinDraggableValue;
		for(int NumButtons : vButtonsPerGroup)
		{
			MaxDraggableValue += NumButtons * (RowHeight + 2.0f) + 5.0f;
		}
		MaxDraggableValue += ScrollRegion.ContentScrollOffsetY();

		if(State.m_Operation == ELayerOperation::GROUP_DRAG)
		{
			MaxDraggableValue -= vButtonsPerGroup[Map()->m_SelectedGroup] * (RowHeight + 2.0f) + 5.0f;
		}
		else if(State.m_Operation == ELayerOperation::LAYER_DRAG)
		{
			MinDraggableValue += RowHeight + 2.0f;
			MaxDraggableValue -= Map()->m_vSelectedLayers.size() * (RowHeight + 2.0f) + 5.0f;
		}

		UnscrolledLayersBox.HSplitTop(State.m_InitialCutHeight, nullptr, &UnscrolledLayersBox);
		UnscrolledLayersBox.y -= State.m_InitialMouseY - Ui()->MouseY();

		UnscrolledLayersBox.y = std::clamp(UnscrolledLayersBox.y, MinDraggableValue, std::max(MinDraggableValue, MaxDraggableValue));

		UnscrolledLayersBox.w = LayersBox.w;
	}

	const bool ScrollToSelection = LayerSelector()->SelectByTile() || State.m_ScrollToSelectionNext;
	State.m_ScrollToSelectionNext = false;

	// render layers
	for(int g = 0; g < (int)Map()->m_vpGroups.size(); g++)
	{
		if(State.m_Operation == ELayerOperation::LAYER_DRAG && g > 0 && !DraggedPositionFound && Ui()->MouseY() < LayersBox.y + RowHeight / 2)
		{
			DraggedPositionFound = true;
			GroupAfterDraggedLayer = g;

			LayerAfterDraggedLayer = Map()->m_vpGroups[g - 1]->m_vpLayers.size();

			CUIRect Slot;
			LayersBox.HSplitTop(Map()->m_vSelectedLayers.size() * (RowHeight + 2.0f), &Slot, &LayersBox);
			ScrollRegion.AddRect(Slot);
		}

		CUIRect Slot, VisibleToggle;
		if(State.m_Operation == ELayerOperation::GROUP_DRAG)
		{
			if(g == Map()->m_SelectedGroup)
			{
				UnscrolledLayersBox.HSplitTop(RowHeight, &Slot, &UnscrolledLayersBox);
				UnscrolledLayersBox.HSplitTop(2.0f, nullptr, &UnscrolledLayersBox);
			}
			else if(!DraggedPositionFound && Ui()->MouseY() < LayersBox.y + RowHeight * vButtonsPerGroup[g] / 2 + 3.0f)
			{
				DraggedPositionFound = true;
				GroupAfterDraggedLayer = g;

				CUIRect TmpSlot;
				if(Map()->m_vpGroups[Map()->m_SelectedGroup]->m_Collapse)
					LayersBox.HSplitTop(RowHeight + 7.0f, &TmpSlot, &LayersBox);
				else
					LayersBox.HSplitTop(vButtonsPerGroup[Map()->m_SelectedGroup] * (RowHeight + 2.0f) + 5.0f, &TmpSlot, &LayersBox);
				ScrollRegion.AddRect(TmpSlot, false);
			}
		}
		if(State.m_Operation != ELayerOperation::GROUP_DRAG || g != Map()->m_SelectedGroup)
		{
			LayersBox.HSplitTop(RowHeight, &Slot, &LayersBox);

			CUIRect TmpRect;
			LayersBox.HSplitTop(2.0f, &TmpRect, &LayersBox);
			ScrollRegion.AddRect(TmpRect);
		}

		if(ScrollRegion.AddRect(Slot))
		{
			Slot.VSplitLeft(EditorWorkspace::ROW, &VisibleToggle, &Slot);

			const int MouseClick = DoButton_QmIcon(&Map()->m_vpGroups[g]->m_Visible, Map()->m_vpGroups[g]->m_Visible ? EQmIcon::EYE : EQmIcon::EYE_OFF, Map()->m_vpGroups[g]->m_Visible ? FONT_ICON_EYE : FONT_ICON_EYE_SLASH, 0, &VisibleToggle, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Left click to toggle visibility. Right click to show this group only.", "Editor"), IGraphics::CORNER_L, 11.0f);
			if(MouseClick == 1)
			{
				Map()->m_vpGroups[g]->m_Visible = !Map()->m_vpGroups[g]->m_Visible;
			}
			else if(MouseClick == 2)
			{
				if(Input()->ShiftIsPressed())
				{
					if(g != Map()->m_SelectedGroup)
						Map()->SelectLayer(0, g);
				}

				int NumActive = 0;
				for(auto &Group : Map()->m_vpGroups)
				{
					if(Group == Map()->m_vpGroups[g])
					{
						Group->m_Visible = true;
						continue;
					}

					if(Group->m_Visible)
					{
						Group->m_Visible = false;
						NumActive++;
					}
				}
				if(NumActive == 0)
				{
					for(auto &Group : Map()->m_vpGroups)
					{
						Group->m_Visible = true;
					}
				}
			}

			const auto &Group = *Map()->m_vpGroups[g];
			GroupName(g, aBuf);
			CUIRect Fold;
			Slot.VSplitLeft(EditorWorkspace::ROW, &Fold, &Slot);
			if(DoButton_QmIcon(&Group.m_Collapse, Group.m_Collapse ? EQmIcon::CHEVRON_RIGHT : EQmIcon::CHEVRON_DOWN, Group.m_Collapse ? FONT_ICON_CHEVRON_RIGHT : FONT_ICON_CHEVRON_DOWN, 0, &Fold, BUTTONFLAG_LEFT, Localize("Expand or collapse the group.", "Editor"), IGraphics::CORNER_NONE))
				Map()->m_vpGroups[g]->m_Collapse = !Group.m_Collapse;
			bool Clicked;
			bool Abrupted;
			if(int Result = DoButton_DraggableEx(Map()->m_vpGroups[g].get(), aBuf, 0, &Slot, &Clicked, &Abrupted,
				   BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Map()->m_vpGroups[g]->m_Collapse ? Localize("Select group. Shift+left click to select all layers. Double click to expand.", "Editor") : Localize("Select group. Shift+left click to select all layers. Double click to collapse.", "Editor"), IGraphics::CORNER_R))
			{
				if(State.m_Operation == ELayerOperation::NONE)
				{
					State.m_InitialMouseY = Ui()->MouseY();
					State.m_InitialCutHeight = State.m_InitialMouseY - UnscrolledLayersBox.y;
					SetOperation(ELayerOperation::CLICK);

					if(g != Map()->m_SelectedGroup)
						Map()->SelectLayer(0, g);
				}

				if(Abrupted)
				{
					SetOperation(ELayerOperation::NONE);
				}

				if(State.m_Operation == ELayerOperation::CLICK && absolute(Ui()->MouseY() - State.m_InitialMouseY) > MinDragDistance)
				{
					StartDragGroup = true;
					State.m_pDraggedButton = Map()->m_vpGroups[g].get();
				}

				if(State.m_Operation == ELayerOperation::CLICK && Clicked)
				{
					if(g != Map()->m_SelectedGroup)
						Map()->SelectLayer(0, g);

					if(Input()->ShiftIsPressed() && Map()->m_SelectedGroup == g)
					{
						Map()->m_vSelectedLayers.clear();
						for(size_t i = 0; i < Map()->m_vpGroups[g]->m_vpLayers.size(); i++)
						{
							Map()->AddSelectedLayer(i);
						}
					}

					if(Result == 2)
					{
						Ui()->DoPopupMenu(&State.m_PopupGroupId, Ui()->MouseX(), Ui()->MouseY(), 145, 256, this, PopupGroup, EditorWorkspace::PopupProperties());
					}

					if(!Map()->m_vpGroups[g]->m_vpLayers.empty() && Ui()->DoDoubleClickLogic(Map()->m_vpGroups[g].get()))
						Map()->m_vpGroups[g]->m_Collapse ^= 1;

					SetOperation(ELayerOperation::NONE);
				}

				if(State.m_Operation == ELayerOperation::GROUP_DRAG && Clicked)
					MoveGroup = true;
			}
			else if(State.m_pDraggedButton == Map()->m_vpGroups[g].get())
			{
				SetOperation(ELayerOperation::NONE);
			}
		}

		for(int i = 0; i < (int)Map()->m_vpGroups[g]->m_vpLayers.size(); i++)
		{
			if(Map()->m_vpGroups[g]->m_Collapse)
				continue;

			bool IsLayerSelected = false;
			if(Map()->m_SelectedGroup == g)
			{
				for(const auto &Selected : Map()->m_vSelectedLayers)
				{
					if(Selected == i)
					{
						IsLayerSelected = true;
						break;
					}
				}
			}

			if(State.m_Operation == ELayerOperation::GROUP_DRAG && g == Map()->m_SelectedGroup)
			{
				UnscrolledLayersBox.HSplitTop(RowHeight + 2.0f, &Slot, &UnscrolledLayersBox);
			}
			else if(State.m_Operation == ELayerOperation::LAYER_DRAG)
			{
				if(IsLayerSelected)
				{
					UnscrolledLayersBox.HSplitTop(RowHeight + 2.0f, &Slot, &UnscrolledLayersBox);
				}
				else
				{
					if(!DraggedPositionFound && Ui()->MouseY() < LayersBox.y + RowHeight / 2)
					{
						DraggedPositionFound = true;
						GroupAfterDraggedLayer = g + 1;
						LayerAfterDraggedLayer = i;
						for(size_t j = 0; j < Map()->m_vSelectedLayers.size(); j++)
						{
							LayersBox.HSplitTop(RowHeight + 2.0f, nullptr, &LayersBox);
							ScrollRegion.AddRect(Slot);
						}
					}
					LayersBox.HSplitTop(RowHeight + 2.0f, &Slot, &LayersBox);
					if(!ScrollRegion.AddRect(Slot, ScrollToSelection && IsLayerSelected))
						continue;
				}
			}
			else
			{
				LayersBox.HSplitTop(RowHeight + 2.0f, &Slot, &LayersBox);
				if(!ScrollRegion.AddRect(Slot, ScrollToSelection && IsLayerSelected))
					continue;
			}

			Slot.HSplitTop(RowHeight, &Slot, nullptr);

			CUIRect Button;
			Slot.VSplitLeft(12.0f, nullptr, &Slot);
			Slot.VSplitLeft(EditorWorkspace::ROW, &VisibleToggle, &Button);

			const int MouseClick = DoButton_QmIcon(&Map()->m_vpGroups[g]->m_vpLayers[i]->m_Visible, Map()->m_vpGroups[g]->m_vpLayers[i]->m_Visible ? EQmIcon::EYE : EQmIcon::EYE_OFF, Map()->m_vpGroups[g]->m_vpLayers[i]->m_Visible ? FONT_ICON_EYE : FONT_ICON_EYE_SLASH, IsLayerSelected, &VisibleToggle, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Left click to toggle visibility. Right click to show only this layer within its group.", "Editor"), IGraphics::CORNER_L, 11.0f);
			if(MouseClick == 1)
			{
				Map()->m_vpGroups[g]->m_vpLayers[i]->m_Visible = !Map()->m_vpGroups[g]->m_vpLayers[i]->m_Visible;
			}
			else if(MouseClick == 2)
			{
				if(Input()->ShiftIsPressed())
				{
					if(!IsLayerSelected)
						Map()->SelectLayer(i, g);
				}

				int NumActive = 0;
				for(auto &Layer : Map()->m_vpGroups[g]->m_vpLayers)
				{
					if(Layer == Map()->m_vpGroups[g]->m_vpLayers[i])
					{
						Layer->m_Visible = true;
						continue;
					}

					if(Layer->m_Visible)
					{
						Layer->m_Visible = false;
						NumActive++;
					}
				}
				if(NumActive == 0)
				{
					for(auto &Layer : Map()->m_vpGroups[g]->m_vpLayers)
					{
						Layer->m_Visible = true;
					}
				}
			}

			LayerName(g, i, aBuf);
			const CLayer &Layer = *Map()->m_vpGroups[g]->m_vpLayers[i];
			char aDetail[128] = "";
			if(Layer.m_Type == LAYERTYPE_TILES)
			{
				const auto &Tiles = static_cast<const CLayerTiles &>(Layer);
				const bool HasImage = Tiles.m_Image >= 0 && (size_t)Tiles.m_Image < Map()->m_vpImages.size();
				const char *pImage = HasImage && Layer.m_aName[0] ? Map()->m_vpImages[Tiles.m_Image]->m_aName : "";
				str_format(aDetail, sizeof(aDetail), "%d × %d  %s", Tiles.m_Width, Tiles.m_Height, pImage);
			}
			else if(Layer.m_Type == LAYERTYPE_QUADS)
				str_format(aDetail, sizeof(aDetail), "%s  ·  %d", Localize("Quads", "Editor"), (int)static_cast<const CLayerQuads &>(Layer).m_vQuads.size());
			else if(Layer.m_Type == LAYERTYPE_SOUNDS)
				str_format(aDetail, sizeof(aDetail), "%s  ·  %d", Localize("Sounds", "Editor"), (int)static_cast<const CLayerSounds &>(Layer).m_vSources.size());

			int Checked = IsLayerSelected ? 1 : 0;
			if(Layer.IsEntitiesLayer())
			{
				Checked += 6;
			}

			bool Clicked;
			bool Abrupted;
			if(int Result = DoButton_DraggableEx(Map()->m_vpGroups[g]->m_vpLayers[i].get(), aBuf, Checked, &Button, &Clicked, &Abrupted,
				   BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Select layer. Hold shift to select multiple.", "Editor"), IGraphics::CORNER_R, ui_token::font::SMALL, aDetail, &Layer))
			{
				if(State.m_Operation == ELayerOperation::NONE)
				{
					State.m_InitialMouseY = Ui()->MouseY();
					State.m_InitialCutHeight = State.m_InitialMouseY - UnscrolledLayersBox.y;

					SetOperation(ELayerOperation::CLICK);

					if(!Input()->ShiftIsPressed() && !IsLayerSelected)
					{
						Map()->SelectLayer(i, g);
					}
				}

				if(Abrupted)
				{
					SetOperation(ELayerOperation::NONE);
				}

				if(State.m_Operation == ELayerOperation::CLICK && absolute(Ui()->MouseY() - State.m_InitialMouseY) > MinDragDistance)
				{
					bool EntitiesLayerSelected = false;
					for(int k : Map()->m_vSelectedLayers)
					{
						if(Map()->m_vpGroups[Map()->m_SelectedGroup]->m_vpLayers[k]->IsEntitiesLayer())
							EntitiesLayerSelected = true;
					}

					if(!EntitiesLayerSelected)
						StartDragLayer = true;

					State.m_pDraggedButton = Map()->m_vpGroups[g]->m_vpLayers[i].get();
				}

				if(State.m_Operation == ELayerOperation::CLICK && Clicked)
				{
					if(Result == 1)
					{
						if(Input()->ShiftIsPressed() && Map()->m_SelectedGroup == g)
						{
							auto Position = std::find(Map()->m_vSelectedLayers.begin(), Map()->m_vSelectedLayers.end(), i);
							if(Position != Map()->m_vSelectedLayers.end())
								Map()->m_vSelectedLayers.erase(Position);
							else
								Map()->AddSelectedLayer(i);
						}
						else if(!Input()->ShiftIsPressed())
						{
							Map()->SelectLayer(i, g);
						}
					}
					else if(Result == 2)
					{
						if(!IsLayerSelected)
							Map()->SelectLayer(i, g);
						OpenLayerProperties(i, Ui()->MousePos());
					}

					SetOperation(ELayerOperation::NONE);
				}

				if(State.m_Operation == ELayerOperation::LAYER_DRAG && Clicked)
				{
					MoveLayers = true;
				}
			}
			else if(State.m_pDraggedButton == Map()->m_vpGroups[g]->m_vpLayers[i].get())
			{
				SetOperation(ELayerOperation::NONE);
			}
		}

		if(State.m_Operation != ELayerOperation::GROUP_DRAG || g != Map()->m_SelectedGroup)
		{
			LayersBox.HSplitTop(5.0f, &Slot, &LayersBox);
			ScrollRegion.AddRect(Slot);
		}
	}

	if(!DraggedPositionFound && State.m_Operation == ELayerOperation::LAYER_DRAG)
	{
		GroupAfterDraggedLayer = Map()->m_vpGroups.size();
		LayerAfterDraggedLayer = Map()->m_vpGroups[GroupAfterDraggedLayer - 1]->m_vpLayers.size();

		CUIRect TmpSlot;
		LayersBox.HSplitTop(Map()->m_vSelectedLayers.size() * (RowHeight + 2.0f), &TmpSlot, &LayersBox);
		ScrollRegion.AddRect(TmpSlot);
	}

	if(!DraggedPositionFound && State.m_Operation == ELayerOperation::GROUP_DRAG)
	{
		GroupAfterDraggedLayer = Map()->m_vpGroups.size();

		CUIRect TmpSlot;
		if(Map()->m_vpGroups[Map()->m_SelectedGroup]->m_Collapse)
			LayersBox.HSplitTop(RowHeight + 7.0f, &TmpSlot, &LayersBox);
		else
			LayersBox.HSplitTop(vButtonsPerGroup[Map()->m_SelectedGroup] * (RowHeight + 2.0f) + 5.0f, &TmpSlot, &LayersBox);
		ScrollRegion.AddRect(TmpSlot, false);
	}

	if(MoveLayers && 1 <= GroupAfterDraggedLayer && GroupAfterDraggedLayer <= (int)Map()->m_vpGroups.size())
	{
		std::vector<std::shared_ptr<CLayer>> &vpNewGroupLayers = Map()->m_vpGroups[GroupAfterDraggedLayer - 1]->m_vpLayers;
		if(0 <= LayerAfterDraggedLayer && LayerAfterDraggedLayer <= (int)vpNewGroupLayers.size())
		{
			std::vector<std::shared_ptr<CLayer>> vpSelectedLayers;
			std::vector<std::shared_ptr<CLayer>> &vpSelectedGroupLayers = Map()->m_vpGroups[Map()->m_SelectedGroup]->m_vpLayers;
			std::shared_ptr<CLayer> pNextLayer = nullptr;
			if(LayerAfterDraggedLayer < (int)vpNewGroupLayers.size())
				pNextLayer = vpNewGroupLayers[LayerAfterDraggedLayer];

			std::sort(Map()->m_vSelectedLayers.begin(), Map()->m_vSelectedLayers.end(), std::greater<>());
			for(int k : Map()->m_vSelectedLayers)
			{
				vpSelectedLayers.insert(vpSelectedLayers.begin(), vpSelectedGroupLayers[k]);
			}
			for(int k : Map()->m_vSelectedLayers)
			{
				vpSelectedGroupLayers.erase(vpSelectedGroupLayers.begin() + k);
			}

			auto InsertPosition = std::find(vpNewGroupLayers.begin(), vpNewGroupLayers.end(), pNextLayer);
			int InsertPositionIndex = InsertPosition - vpNewGroupLayers.begin();
			vpNewGroupLayers.insert(InsertPosition, vpSelectedLayers.begin(), vpSelectedLayers.end());

			int NumSelectedLayers = Map()->m_vSelectedLayers.size();
			Map()->m_vSelectedLayers.clear();
			for(int i = 0; i < NumSelectedLayers; i++)
				Map()->m_vSelectedLayers.push_back(InsertPositionIndex + i);

			Map()->m_SelectedGroup = GroupAfterDraggedLayer - 1;
			Map()->OnModify();
		}
	}

	if(MoveGroup && 0 <= GroupAfterDraggedLayer && GroupAfterDraggedLayer <= (int)Map()->m_vpGroups.size())
	{
		std::shared_ptr<CLayerGroup> pSelectedGroup = Map()->m_vpGroups[Map()->m_SelectedGroup];
		std::shared_ptr<CLayerGroup> pNextGroup = nullptr;
		if(GroupAfterDraggedLayer < (int)Map()->m_vpGroups.size())
			pNextGroup = Map()->m_vpGroups[GroupAfterDraggedLayer];

		Map()->m_vpGroups.erase(Map()->m_vpGroups.begin() + Map()->m_SelectedGroup);

		auto InsertPosition = std::find(Map()->m_vpGroups.begin(), Map()->m_vpGroups.end(), pNextGroup);
		Map()->m_vpGroups.insert(InsertPosition, pSelectedGroup);

		auto Pos = std::find(Map()->m_vpGroups.begin(), Map()->m_vpGroups.end(), pSelectedGroup);
		Map()->m_SelectedGroup = Pos - Map()->m_vpGroups.begin();

		Map()->OnModify();
	}

	static int s_InitialGroupIndex;
	static std::vector<int> s_vInitialLayerIndices;

	if(MoveLayers || MoveGroup)
	{
		SetOperation(ELayerOperation::NONE);
	}
	if(StartDragLayer)
	{
		SetOperation(ELayerOperation::LAYER_DRAG);
		s_InitialGroupIndex = Map()->m_SelectedGroup;
		s_vInitialLayerIndices = std::vector(Map()->m_vSelectedLayers);
	}
	if(StartDragGroup)
	{
		s_InitialGroupIndex = Map()->m_SelectedGroup;
		SetOperation(ELayerOperation::GROUP_DRAG);
	}

	if(State.m_Operation == ELayerOperation::LAYER_DRAG || State.m_Operation == ELayerOperation::GROUP_DRAG)
	{
		if(State.m_pDraggedButton == nullptr)
		{
			SetOperation(ELayerOperation::NONE);
		}
		else
		{
			ScrollRegion.DoEdgeScrolling();
			Ui()->SetActiveItem(State.m_pDraggedButton);
		}
	}

	const auto ExtendLayerSelection = [&](int Direction) {
		const auto pGroup = Map()->SelectedGroup();
		const auto &vSelected = Map()->m_vSelectedLayers;
		if(!pGroup || vSelected.empty() || vSelected.back() < 0 || (size_t)vSelected.back() >= pGroup->m_vpLayers.size())
			return;

		const int Index = vSelected.back() + Direction;
		if(Index >= 0 && (size_t)Index < pGroup->m_vpLayers.size() && std::find(vSelected.begin(), vSelected.end(), Index) == vSelected.end())
			Map()->AddSelectedLayer(Index);
	};
	if(Input()->KeyPress(KEY_DOWN) && m_Dialog == DIALOG_NONE && !Ui()->IsPopupOpen() && CLineInput::GetActiveInput() == nullptr && State.m_Operation == ELayerOperation::NONE)
	{
		if(Input()->ShiftIsPressed())
		{
			ExtendLayerSelection(1);
		}
		else
		{
			Map()->SelectNextLayer();
		}
		State.m_ScrollToSelectionNext = true;
	}
	if(Input()->KeyPress(KEY_UP) && m_Dialog == DIALOG_NONE && !Ui()->IsPopupOpen() && CLineInput::GetActiveInput() == nullptr && State.m_Operation == ELayerOperation::NONE)
	{
		if(Input()->ShiftIsPressed())
		{
			ExtendLayerSelection(-1);
		}
		else
		{
			Map()->SelectPreviousLayer();
		}

		State.m_ScrollToSelectionNext = true;
	}

	CUIRect CollapseAllButton;
	LayersBox.HSplitTop(EditorWorkspace::GAP, nullptr, &LayersBox);
	LayersBox.HSplitTop(RowHeight + 1.0f, &CollapseAllButton, &LayersBox);
	if(ScrollRegion.AddRect(CollapseAllButton))
	{
		size_t TotalCollapsed = 0;
		for(const auto &pGroup : Map()->m_vpGroups)
		{
			if(pGroup->m_vpLayers.empty() || pGroup->m_Collapse)
			{
				TotalCollapsed++;
			}
		}

		const char *pActionText = TotalCollapsed == Map()->m_vpGroups.size() ? Localize("Expand all", "Editor") : Localize("Collapse all", "Editor");

		CollapseAllButton.HSplitTop(RowHeight, &CollapseAllButton, nullptr);
		static int s_CollapseAllButton = 0;
		if(DoButton_Ex(&s_CollapseAllButton, pActionText, 0, &CollapseAllButton, BUTTONFLAG_LEFT, Localize("Expand or collapse all groups.", "Editor"), IGraphics::CORNER_ALL, ui_token::font::TIP + 1.0f))
		{
			for(const auto &pGroup : Map()->m_vpGroups)
			{
				if(TotalCollapsed == Map()->m_vpGroups.size())
					pGroup->m_Collapse = false;
				else if(!pGroup->m_vpLayers.empty())
					pGroup->m_Collapse = true;
			}
		}
	}

	ScrollRegion.End();

	if(State.m_Operation == ELayerOperation::NONE)
	{
		if(State.m_PreviousOperation == ELayerOperation::GROUP_DRAG)
		{
			State.m_PreviousOperation = ELayerOperation::NONE;
			Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionEditGroupProp>(Map(), Map()->m_SelectedGroup, EGroupProp::PROP_ORDER, s_InitialGroupIndex, Map()->m_SelectedGroup));
		}
		else if(State.m_PreviousOperation == ELayerOperation::LAYER_DRAG)
		{
			if(s_InitialGroupIndex != Map()->m_SelectedGroup)
			{
				Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionEditLayersGroupAndOrder>(Map(), s_InitialGroupIndex, s_vInitialLayerIndices, Map()->m_SelectedGroup, Map()->m_vSelectedLayers));
			}
			else
			{
				std::vector<std::shared_ptr<IEditorAction>> vpActions;
				std::vector<int> vLayerIndices = Map()->m_vSelectedLayers;
				std::sort(vLayerIndices.begin(), vLayerIndices.end());
				std::sort(s_vInitialLayerIndices.begin(), s_vInitialLayerIndices.end());
				for(int k = 0; k < (int)vLayerIndices.size(); k++)
				{
					int LayerIndex = vLayerIndices[k];
					vpActions.push_back(std::make_shared<CEditorActionEditLayerProp>(Map(), Map()->m_SelectedGroup, LayerIndex, ELayerProp::PROP_ORDER, s_vInitialLayerIndices[k], LayerIndex));
				}
				Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionBulk>(Map(), vpActions, nullptr, true));
			}
			State.m_PreviousOperation = ELayerOperation::NONE;
		}
	}
}

static bool LoadEditorMapImage(CEditor &Editor, CEditorImage &Image, const char *pFilename, int StorageType, const char *pName)
{
	if(!Editor.Graphics()->LoadPng(Image, pFilename, StorageType))
	{
		Editor.ShowFileDialogError(Localize("Failed to load image from file '%s'.", "Editor"), pFilename);
		return false;
	}

	ConvertToRgba(Image);
	if(Image.m_pData == nullptr || Image.m_Format != CImageInfo::FORMAT_RGBA)
	{
		Editor.ShowFileDialogError(Localize("Failed to convert image from file \"%s\".", "Editor"), pFilename);
		return false;
	}
	DilateImage(Image);

	const int Flags = Image.m_Width % 16 == 0 && Image.m_Height % 16 == 0 ? Editor.Graphics()->TextureLoadFlags() : 0;
	Image.m_Texture = Editor.Graphics()->LoadTextureRaw(Image, Flags, pFilename);
	if(!Image.m_Texture.IsValid())
	{
		Editor.ShowFileDialogError(Localize("Failed to load image from file '%s'.", "Editor"), pFilename);
		return false;
	}

	str_copy(Image.m_aName, pName);
	Image.m_External = CEditor::IsVanillaImage(Image.m_aName);
	Image.m_Automapper.Load(Image.m_aName);
	return true;
}

bool CEditor::ReplaceImage(const char *pFilename, int StorageType, bool CheckDuplicate)
{
	const auto pImg = Map()->SelectedImage();
	if(!pImg)
	{
		ShowFileDialogError(Localize("No image selected.", "Editor"));
		return false;
	}

	// check if we have that image already
	char aBuf[IO_MAX_PATH_LENGTH];
	IStorage::StripPathAndExtension(pFilename, aBuf, sizeof(aBuf));
	if(CheckDuplicate)
	{
		for(const auto &pImage : Map()->m_vpImages)
		{
			if(!str_comp(pImage->m_aName, aBuf))
			{
				ShowFileDialogError(Localize("Image named '%s' was already added.", "Editor"), pImage->m_aName);
				return false;
			}
		}
	}

	CEditorImage Replacement(Map());
	if(!LoadEditorMapImage(*this, Replacement, pFilename, StorageType, aBuf))
		return false;

	pImg->CEditorImage::Free();
	static_cast<CImageInfo &>(*pImg) = std::move(Replacement);
	pImg->m_Texture = std::exchange(Replacement.m_Texture, IGraphics::CTextureHandle());
	str_copy(pImg->m_aName, Replacement.m_aName);
	pImg->m_External = Replacement.m_External;
	pImg->m_Automapper = std::move(Replacement.m_Automapper);

	Map()->SortImages();
	Map()->SelectImage(pImg);
	Map()->OnModify();
	OnDialogClose();
	return true;
}

bool CEditor::ReplaceImageCallback(const char *pFilename, int StorageType, void *pUser)
{
	return static_cast<CEditor *>(pUser)->ReplaceImage(pFilename, StorageType, true);
}

bool CEditor::AddImage(const char *pFilename, int StorageType, void *pUser)
{
	CEditor *pEditor = (CEditor *)pUser;

	// check if we have that image already
	char aBuf[IO_MAX_PATH_LENGTH];
	IStorage::StripPathAndExtension(pFilename, aBuf, sizeof(aBuf));
	for(const auto &pImage : pEditor->Map()->m_vpImages)
	{
		if(!str_comp(pImage->m_aName, aBuf))
		{
			pEditor->ShowFileDialogError(Localize("Image named '%s' was already added.", "Editor"), pImage->m_aName);
			return false;
		}
	}

	if(pEditor->Map()->m_vpImages.size() >= MAX_MAPIMAGES)
	{
		pEditor->m_PopupEventType = POPEVENT_IMAGE_MAX;
		pEditor->m_PopupEventActivated = true;
		return false;
	}

	const auto pImg = std::make_shared<CEditorImage>(pEditor->Map());
	if(!LoadEditorMapImage(*pEditor, *pImg, pFilename, StorageType, aBuf))
		return false;

	pEditor->Map()->m_vpImages.push_back(pImg);
	pEditor->Map()->SortImages();
	pEditor->Map()->SelectImage(pImg);
	pEditor->Map()->OnModify();
	pEditor->OnDialogClose();
	return true;
}

static bool LoadEditorMapSound(CEditor &Editor, CEditorSound &Sound, const char *pFilename, int StorageType)
{
	if(!Editor.Storage()->ReadFile(pFilename, StorageType, &Sound.m_pData, &Sound.m_DataSize))
	{
		Editor.ShowFileDialogError(Localize("Failed to open sound file '%s'.", "Editor"), pFilename);
		return false;
	}
	Sound.m_SoundId = Editor.Sound()->LoadOpusFromMem(Sound.m_pData, Sound.m_DataSize, true, pFilename);
	if(Sound.m_SoundId < 0)
	{
		Editor.ShowFileDialogError(Localize("Failed to load sound from file '%s'.", "Editor"), pFilename);
		return false;
	}
	return true;
}

bool CEditor::AddSound(const char *pFilename, int StorageType, void *pUser)
{
	CEditor *pEditor = (CEditor *)pUser;

	// check if we have that sound already
	char aBuf[IO_MAX_PATH_LENGTH];
	IStorage::StripPathAndExtension(pFilename, aBuf, sizeof(aBuf));
	for(const auto &pSound : pEditor->Map()->m_vpSounds)
	{
		if(!str_comp(pSound->m_aName, aBuf))
		{
			pEditor->ShowFileDialogError(Localize("Sound named '%s' was already added.", "Editor"), pSound->m_aName);
			return false;
		}
	}

	if(pEditor->Map()->m_vpSounds.size() >= MAX_MAPSOUNDS)
	{
		pEditor->m_PopupEventType = POPEVENT_SOUND_MAX;
		pEditor->m_PopupEventActivated = true;
		return false;
	}

	const auto pSound = std::make_shared<CEditorSound>(pEditor->Map());
	if(!LoadEditorMapSound(*pEditor, *pSound, pFilename, StorageType))
		return false;

	str_copy(pSound->m_aName, aBuf);
	pEditor->Map()->m_vpSounds.push_back(pSound);
	pEditor->Map()->SelectSound(pSound);
	pEditor->Map()->OnModify();
	pEditor->OnDialogClose();
	return true;
}

bool CEditor::ReplaceSound(const char *pFilename, int StorageType, bool CheckDuplicate)
{
	const auto pSound = Map()->SelectedSound();
	if(!pSound)
	{
		ShowFileDialogError(Localize("No sound selected.", "Editor"));
		return false;
	}

	// check if we have that sound already
	char aBuf[IO_MAX_PATH_LENGTH];
	IStorage::StripPathAndExtension(pFilename, aBuf, sizeof(aBuf));
	if(CheckDuplicate)
	{
		for(const auto &pSound : Map()->m_vpSounds)
		{
			if(!str_comp(pSound->m_aName, aBuf))
			{
				ShowFileDialogError(Localize("Sound named '%s' was already added.", "Editor"), pSound->m_aName);
				return false;
			}
		}
	}

	CEditorSound Replacement(Map());
	if(!LoadEditorMapSound(*this, Replacement, pFilename, StorageType))
		return false;

	if(m_ToolbarPreviewSound == pSound->m_SoundId)
		m_ToolbarPreviewSound = Replacement.m_SoundId;

	str_copy(pSound->m_aName, aBuf);
	std::swap(pSound->m_SoundId, Replacement.m_SoundId);
	std::swap(pSound->m_pData, Replacement.m_pData);
	std::swap(pSound->m_DataSize, Replacement.m_DataSize);

	Map()->SelectSound(pSound);
	Map()->OnModify();
	OnDialogClose();
	return true;
}

bool CEditor::ReplaceSoundCallback(const char *pFilename, int StorageType, void *pUser)
{
	return static_cast<CEditor *>(pUser)->ReplaceSound(pFilename, StorageType, true);
}

void CEditor::RenderImagesList(CUIRect ToolBox)
{
	const float RowHeight = EditorWorkspace::TAB;

	CScrollRegion &ScrollRegion = Map()->m_EditorUiElements.m_ImagesScrollRegion;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollbarThickness = 10.0f;
	ScrollParams.m_ScrollbarMargin = 3.0f;
	ScrollParams.m_ScrollUnit = RowHeight * 5;
	ScrollRegion.Begin(&ToolBox, &ScrollParams);

	// Precompute image usage once instead of scanning all groups/layers for each visible row.
	std::vector<bool> vImageUsed(Map()->m_vpImages.size(), false);
	for(const auto &pGroup : Map()->m_vpGroups)
	{
		for(const auto &pLayer : pGroup->m_vpLayers)
		{
			if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				const int ImageIndex = std::static_pointer_cast<CLayerQuads>(pLayer)->m_Image;
				if(ImageIndex >= 0 && (size_t)ImageIndex < vImageUsed.size())
					vImageUsed[ImageIndex] = true;
			}
			else if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				const int ImageIndex = std::static_pointer_cast<CLayerTiles>(pLayer)->m_Image;
				if(ImageIndex >= 0 && (size_t)ImageIndex < vImageUsed.size())
					vImageUsed[ImageIndex] = true;
			}
		}
	}

	bool ScrollToSelection = false;
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Map()->m_vpImages.empty())
	{
		if(Input()->KeyPress(KEY_DOWN))
		{
			const int OldImage = Map()->m_SelectedImage;
			Map()->SelectNextImage();
			ScrollToSelection = OldImage != Map()->m_SelectedImage;
		}
		else if(Input()->KeyPress(KEY_UP))
		{
			const int OldImage = Map()->m_SelectedImage;
			Map()->SelectPreviousImage();
			ScrollToSelection = OldImage != Map()->m_SelectedImage;
		}
	}

	for(int e = 0; e < 2; e++) // two passes, first embedded, then external
	{
		CUIRect Slot;
		ToolBox.HSplitTop(RowHeight + 3.0f, &Slot, &ToolBox);
		if(ScrollRegion.AddRect(Slot))
			EditorWorkspace::Title(this, Slot, e == 0 ? Localize("Embed", "Editor") : Localize("External", "Editor"));

		for(int i = 0; i < (int)Map()->m_vpImages.size(); i++)
		{
			if((e && !Map()->m_vpImages[i]->m_External) ||
				(!e && Map()->m_vpImages[i]->m_External))
			{
				continue;
			}

			ToolBox.HSplitTop(RowHeight + 2.0f, &Slot, &ToolBox);
			int Selected = Map()->m_SelectedImage == i;
			if(!ScrollRegion.AddRect(Slot, Selected && ScrollToSelection))
				continue;
			Slot.HSplitTop(RowHeight, &Slot, nullptr);

			const bool ImageUsed = vImageUsed[i];

			if(!ImageUsed)
				Selected += 2; // Image is unused

			if(Selected < 2 && e == 1)
			{
				if(!IsVanillaImage(Map()->m_vpImages[i]->m_aName))
				{
					Selected += 4; // Image should be embedded
				}
			}

			if(int Result = DoButton_Ex(&Map()->m_vpImages[i], Map()->m_vpImages[i]->m_aName, Selected, &Slot,
				   BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Select image.", "Editor"), IGraphics::CORNER_ALL))
			{
				Map()->m_SelectedImage = i;

				if(Result == 2)
				{
					const int Height = Map()->SelectedImage()->m_External ? 73 : 107;
					static SPopupMenuId s_PopupImageId;
					Ui()->DoPopupMenu(&s_PopupImageId, Ui()->MouseX(), Ui()->MouseY(), 140, Height, this, PopupImage, EditorWorkspace::PopupProperties());
				}
			}
		}

		// separator
		ToolBox.HSplitTop(5.0f, &Slot, &ToolBox);
		if(ScrollRegion.AddRect(Slot))
		{
			IGraphics::CLineItem LineItem(Slot.x, Slot.y + Slot.h / 2, Slot.x + Slot.w, Slot.y + Slot.h / 2);
			Graphics()->TextureClear();
			Graphics()->LinesBegin();
			Graphics()->LinesDraw(&LineItem, 1);
			Graphics()->LinesEnd();
		}
	}

	// new image
	static int s_AddImageButton = 0;
	CUIRect AddImageButton;
	ToolBox.HSplitTop(5.0f + RowHeight + 1.0f, &AddImageButton, &ToolBox);
	if(ScrollRegion.AddRect(AddImageButton))
	{
		AddImageButton.HSplitTop(5.0f, nullptr, &AddImageButton);
		AddImageButton.HSplitTop(RowHeight, &AddImageButton, nullptr);
		if(DoButton_Editor(&s_AddImageButton, m_QuickActionAddImage.Label(), 1, &AddImageButton, BUTTONFLAG_LEFT, m_QuickActionAddImage.Description()))
			m_QuickActionAddImage.Call();
	}
	ScrollRegion.End();
}

void CEditor::RenderSelectedImage(CUIRect View) const
{
	std::shared_ptr<CEditorImage> pSelectedImage = Map()->SelectedImage();
	if(!pSelectedImage || !pSelectedImage->m_Texture.IsValid() || pSelectedImage->m_Width == 0 || pSelectedImage->m_Height == 0)
		return;

	const vec2 Center = View.Center();
	View.Margin(2 * EditorWorkspace::INSET, &View);
	if(View.h < View.w)
		View.w = View.h;
	else
		View.h = View.w;
	float Max = std::max<float>(pSelectedImage->m_Width, pSelectedImage->m_Height);
	View.w *= pSelectedImage->m_Width / Max;
	View.h *= pSelectedImage->m_Height / Max;
	View.x = Center.x - View.w / 2;
	View.y = Center.y - View.h / 2;
	View.DrawOutline(ui_token::color::BORDER_SUBTLE);
	Graphics()->TextureSet(pSelectedImage->m_Texture);
	Graphics()->WrapClamp();
	Graphics()->QuadsBegin();
	IGraphics::CQuadItem QuadItem(View.x, View.y, View.w, View.h);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
	Graphics()->WrapNormal();
}

void CEditor::RenderSounds(CUIRect ToolBox)
{
	const float RowHeight = EditorWorkspace::TAB;

	CScrollRegion &ScrollRegion = Map()->m_EditorUiElements.m_SoundsScrollRegion;
	CScrollRegionParams ScrollParams;
	ScrollParams.m_ScrollbarThickness = 10.0f;
	ScrollParams.m_ScrollbarMargin = 3.0f;
	ScrollParams.m_ScrollUnit = RowHeight * 5;
	ScrollRegion.Begin(&ToolBox, &ScrollParams);

	bool ScrollToSelection = false;
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Map()->m_vpSounds.empty())
	{
		if(Input()->KeyPress(KEY_DOWN))
		{
			Map()->SelectNextSound();
			ScrollToSelection = true;
		}
		else if(Input()->KeyPress(KEY_UP))
		{
			Map()->SelectPreviousSound();
			ScrollToSelection = true;
		}
	}

	CUIRect Slot;
	ToolBox.HSplitTop(RowHeight + 3.0f, &Slot, &ToolBox);
	if(ScrollRegion.AddRect(Slot))
		EditorWorkspace::Title(this, Slot, Localize("Embed", "Editor"));

	for(int i = 0; i < (int)Map()->m_vpSounds.size(); i++)
	{
		ToolBox.HSplitTop(RowHeight + 2.0f, &Slot, &ToolBox);
		int Selected = Map()->m_SelectedSound == i;
		if(!ScrollRegion.AddRect(Slot, Selected && ScrollToSelection))
			continue;
		Slot.HSplitTop(RowHeight, &Slot, nullptr);

		const bool SoundUsed = std::any_of(Map()->m_vpGroups.cbegin(), Map()->m_vpGroups.cend(), [i](const auto &pGroup) {
			return std::any_of(pGroup->m_vpLayers.cbegin(), pGroup->m_vpLayers.cend(), [i](const auto &pLayer) {
				if(pLayer->m_Type == LAYERTYPE_SOUNDS)
					return std::static_pointer_cast<CLayerSounds>(pLayer)->m_Sound == i;
				return false;
			});
		});

		if(!SoundUsed)
			Selected += 2; // Sound is unused

		if(int Result = DoButton_Ex(&Map()->m_vpSounds[i], Map()->m_vpSounds[i]->m_aName, Selected, &Slot,
			   BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT, Localize("Select sound.", "Editor"), IGraphics::CORNER_ALL))
		{
			Map()->m_SelectedSound = i;

			if(Result == 2)
			{
				static SPopupMenuId s_PopupSoundId;
				Ui()->DoPopupMenu(&s_PopupSoundId, Ui()->MouseX(), Ui()->MouseY(), 140, 90, this, PopupSound, EditorWorkspace::PopupProperties());
			}
		}
	}

	// separator
	ToolBox.HSplitTop(5.0f, &Slot, &ToolBox);
	if(ScrollRegion.AddRect(Slot))
	{
		IGraphics::CLineItem LineItem(Slot.x, Slot.y + Slot.h / 2, Slot.x + Slot.w, Slot.y + Slot.h / 2);
		Graphics()->TextureClear();
		Graphics()->LinesBegin();
		Graphics()->LinesDraw(&LineItem, 1);
		Graphics()->LinesEnd();
	}

	// new sound
	static int s_AddSoundButton = 0;
	CUIRect AddSoundButton;
	ToolBox.HSplitTop(5.0f + RowHeight + 1.0f, &AddSoundButton, &ToolBox);
	if(ScrollRegion.AddRect(AddSoundButton))
	{
		AddSoundButton.HSplitTop(5.0f, nullptr, &AddSoundButton);
		AddSoundButton.HSplitTop(RowHeight, &AddSoundButton, nullptr);
		if(DoButton_Editor(&s_AddSoundButton, Localize("Add sound", "Editor"), 1, &AddSoundButton, BUTTONFLAG_LEFT, Localize("Load a new sound to use in the map.", "Editor")))
			m_FileBrowser.ShowFileDialog(IStorage::TYPE_ALL, CFileBrowser::EFileType::SOUND, Localize("Add sound", "Editor"), Localize("Add", "Editor"), "mapres", "", AddSound, this);
	}
	ScrollRegion.End();
}

bool CEditor::CStringKeyComparator::operator()(const char *pLhs, const char *pRhs) const
{
	return str_comp(pLhs, pRhs) < 0;
}

void CEditor::ShowFileDialogError(const char *pFormat, ...)
{
	char aMessage[1024];
	va_list VarArgs;
	va_start(VarArgs, pFormat);
	str_format_v(aMessage, sizeof(aMessage), pFormat, VarArgs);
	va_end(VarArgs);

	auto ContextIterator = m_PopupMessageContexts.find(aMessage);
	CUi::SMessagePopupContext *pContext;
	if(ContextIterator != m_PopupMessageContexts.end())
	{
		pContext = ContextIterator->second;
		Ui()->ClosePopupMenu(pContext);
	}
	else
	{
		pContext = new CUi::SMessagePopupContext();
		pContext->ErrorColor();
		str_copy(pContext->m_aMessage, aMessage);
		m_PopupMessageContexts[pContext->m_aMessage] = pContext;
	}
	Ui()->ShowPopupMessage(Ui()->MouseX(), Ui()->MouseY(), pContext);
}

void CEditor::ShowMessage(const char *pFormat, ...)
{
	char aMessage[1024];
	va_list VarArgs;
	va_start(VarArgs, pFormat);
	str_format_v(aMessage, sizeof(aMessage), pFormat, VarArgs);
	va_end(VarArgs);

	auto ContextIterator = m_PopupMessageContexts.find(aMessage);
	CUi::SMessagePopupContext *pContext;
	if(ContextIterator != m_PopupMessageContexts.end())
	{
		pContext = ContextIterator->second;
		Ui()->ClosePopupMenu(pContext);
	}
	else
	{
		pContext = new CUi::SMessagePopupContext();
		pContext->DefaultColor(TextRender());
		str_copy(pContext->m_aMessage, aMessage);
		m_PopupMessageContexts[pContext->m_aMessage] = pContext;
	}
	Ui()->ShowPopupMessage(Ui()->MouseX(), Ui()->MouseY(), pContext);
}

void CEditor::EnsureCollabClientId()
{
	if(m_aCollabClientId[0] != '\0')
		return;
	secure_random_password(m_aCollabClientId, sizeof(m_aCollabClientId), 32);
}

void CEditor::SetCollabStatus(const char *pFormat, ...)
{
	va_list VarArgs;
	va_start(VarArgs, pFormat);
	str_format_v(m_aCollabStatus, sizeof(m_aCollabStatus), Localize(pFormat, "Editor"), VarArgs);
	va_end(VarArgs);
}

bool CEditor::IsCollabMapValid() const
{
	return m_pCollabMap && std::any_of(m_vpMaps.begin(), m_vpMaps.end(), [this](const auto &pMap) { return pMap.get() == m_pCollabMap; });
}

bool CEditor::IsCollabMapActive() const
{
	return IsCollabMapValid() && Map() == m_pCollabMap;
}

void CEditor::ResetCollabSession()
{
	m_pCollabRealtime.reset();
	m_CollabRequests.clear();
	m_pCollabCreateTask.reset();
	m_pCollabJoinTask.reset();
	m_pCollabLeaveTask.reset();
	m_pCollabPushTask.reset();
	m_pCollabPullTask.reset();
	m_pCollabBroadcastTask.reset();
	m_pCollabSnapshotJob.reset();
	m_CollabSnapshotSavePending = false;
	m_CollabSnapshotReady = false;
	m_CollabSnapshotRevision = 0;
	m_CollabPendingUploadedModifiedTime = -1.0f;
	m_CollabApplyingRemoteSnapshot = false;
	m_CollabConnectedTick = 0;
	m_CollabJoinedTransport = false;
	m_pCollabMap = nullptr;
	m_CollabState = ECollabState::DISCONNECTED;
	m_aCollabRoomCode[0] = '\0';
	m_CollabRevision = 0;
	m_CollabMemberCount = 0;
	m_CollabNextPushTime = 0;
	m_CollabLastUploadedModifiedTime = -1.0f;
}

json_value *CEditor::SCollabRequest::ResultJson() const
{
	return m_Response.empty() ? nullptr : json_parse(m_Response.data(), m_Response.size());
}

bool CEditor::EnsureCollabRealtime()
{
	if(m_pCollabRealtime)
		return true;
	SQmWebSocketConnectConfig Config;
	std::string Error = ParseQmWebSocketUrl(QM_EDITOR_COLLAB_WS_URL, Config);
	Config.m_Protocol = "qmclient-json";
	Config.m_MaxMessageSize = QM_EDITOR_COLLAB_MAX_RESPONSE_BYTES;
	auto pClient = CreateQmWebSocketClient({});
	if(!Error.empty() || !pClient->Connect(Config, Error))
	{
		SetCollabStatus("%s", Error.c_str());
		return false;
	}
	m_pCollabRealtime = std::move(pClient);
	m_CollabConnectedTick = 0;
	m_CollabJoinedTransport = false;
	return true;
}

std::shared_ptr<CEditor::SCollabRequest> CEditor::MakeCollabJsonRequest(const char *pPath, const std::string &Body)
{
	if(!IsCollabMapActive() || !EnsureCollabRealtime())
		return nullptr;
	auto pTask = std::make_shared<SCollabRequest>();
	pTask->m_pMap = m_pCollabMap;
	pTask->m_Id = m_CollabNextRequestId++;
	pTask->m_Deadline = time_get_impl() + 15 * time_freq();
	pTask->m_JoinTransport = str_comp(pPath, "/join") == 0 || str_comp(pPath, "join") == 0;
	CJsonStringWriter Writer;
	Writer.BeginObject();
	Writer.WriteAttribute("type");
	Writer.WriteStrValue("collab");
	Writer.WriteAttribute("request_id");
	Writer.WriteIntValue(pTask->m_Id);
	Writer.WriteAttribute("action");
	Writer.WriteStrValue(pPath[0] == '/' ? pPath + 1 : pPath);
	Writer.EndObject();
	pTask->m_Body = Writer.GetOutputString();
	pTask->m_Body.resize(pTask->m_Body.rfind('}'));
	pTask->m_Body += ",\"data\":" + Body + "}";
	m_CollabRequests.emplace(pTask->m_Id, pTask);
	return pTask;
}

void CEditor::UpdateCollabRealtime()
{
	if(m_CollabState == ECollabState::DISCONNECTED)
	{
		m_pCollabRealtime.reset();
		m_CollabRequests.clear();
		m_CollabConnectedTick = 0;
		m_CollabJoinedTransport = false;
		return;
	}
	if(!IsCollabMapActive() || !EnsureCollabRealtime())
		return;
	const bool Connected = m_pCollabRealtime->State() == EQmWebSocketState::CONNECTED;
	const int64_t ConnectedTick = Connected ? m_pCollabRealtime->LastConnectedTick() : 0;
	if(m_CollabConnectedTick != ConnectedTick)
	{
		const bool HadConnectedTransport = m_CollabConnectedTick != 0;
		if(HadConnectedTransport)
		{
			for(auto &[Id, pRequest] : m_CollabRequests)
				pRequest->Abort();
			m_CollabRequests.clear();
			m_pCollabCreateTask.reset();
			m_pCollabJoinTask.reset();
			m_pCollabLeaveTask.reset();
			m_pCollabPushTask.reset();
			m_pCollabPullTask.reset();
			m_pCollabBroadcastTask.reset();
			if(m_CollabState == ECollabState::LEAVING)
			{
				ResetCollabSession();
				SetCollabStatus(Localizable("Left the collaboration room", "Editor"));
				return;
			}
		}
		m_CollabConnectedTick = ConnectedTick;
		m_CollabJoinedTransport = false;
		if(HadConnectedTransport && (m_CollabState == ECollabState::CREATING || m_CollabState == ECollabState::JOINING))
		{
			m_CollabState = ECollabState::DISCONNECTED;
			m_pCollabMap = nullptr;
			SetCollabStatus(Localizable("Collaboration connection lost; please try again", "Editor"));
		}
	}
	const int64_t Now = time_get_impl();
	for(auto It = m_CollabRequests.begin(); It != m_CollabRequests.end();)
	{
		auto &pRequest = It->second;
		if(pRequest->m_pMap != m_pCollabMap || Now >= pRequest->m_Deadline)
			pRequest->Abort();
		if(pRequest->Done())
		{
			It = m_CollabRequests.erase(It);
			continue;
		}
		if(Connected && (m_CollabJoinedTransport || pRequest->m_JoinTransport || pRequest == m_pCollabCreateTask || pRequest == m_pCollabJoinTask || pRequest == m_pCollabLeaveTask) && !pRequest->m_Sent)
		{
			pRequest->m_Sent = m_pCollabRealtime->SendText(pRequest->m_Body.data(), pRequest->m_Body.size());
			if(pRequest->m_Sent)
				pRequest->m_Body.clear();
		}
		++It;
	}
	SQmWebSocketMessage Message;
	while(Connected && m_pCollabRealtime && m_pCollabRealtime->PollMessage(Message))
	{
		if(Message.m_Type != EQmWebSocketMessageType::TEXT)
			continue;
		json_value *pRoot = json_parse(Message.m_Data.data(), Message.m_Data.size());
		if(!pRoot)
			continue;
		const int Id = EditorCollabJsonInt(pRoot, "request_id", -1);
		const int Status = EditorCollabJsonInt(pRoot, "status", 0);
		const bool Valid = str_comp(EditorCollabJsonString(pRoot, "type"), "collab") == 0;
		json_value_free(pRoot);
		if(!Valid)
			continue;
		std::shared_ptr<SCollabRequest> pRequest;
		if(Id == 0 && m_CollabState == ECollabState::CONNECTED && m_CollabJoinedTransport)
		{
			pRequest = std::make_shared<SCollabRequest>();
			pRequest->m_pMap = m_pCollabMap;
			if(m_pCollabPullTask)
				m_pCollabBroadcastTask = pRequest;
			else
				m_pCollabPullTask = pRequest;
		}
		else
		{
			auto It = m_CollabRequests.find(Id);
			if(It == m_CollabRequests.end() || It->second->Done() || It->second->m_pMap != m_pCollabMap)
				continue;
			pRequest = It->second;
			m_CollabRequests.erase(It);
		}
		pRequest->m_Response = std::move(Message.m_Data);
		pRequest->m_Status = Status;
		pRequest->m_Done = true;
		// 按收到的帧顺序更新 revision，避免推送与上传确认互相覆盖。
		FinishCollabCreateJoin(m_pCollabCreateTask, false);
		FinishCollabCreateJoin(m_pCollabJoinTask, true);
		FinishCollabLeave();
		FinishCollabPush();
		FinishCollabPull();
		if(m_CollabState == ECollabState::DISCONNECTED)
			break;
	}
	if(!m_pCollabPullTask && m_pCollabBroadcastTask)
	{
		m_pCollabPullTask = std::move(m_pCollabBroadcastTask);
	}
	if(Connected && !m_CollabJoinedTransport && m_CollabState == ECollabState::CONNECTED && !m_pCollabPullTask)
	{
		CJsonStringWriter Writer;
		Writer.BeginObject();
		Writer.WriteAttribute("room_code");
		Writer.WriteStrValue(m_aCollabRoomCode);
		Writer.WriteAttribute("client_id");
		Writer.WriteStrValue(m_aCollabClientId);
		Writer.WriteAttribute("player_name");
		Writer.WriteStrValue(g_Config.m_PlayerName);
		Writer.EndObject();
		m_pCollabPullTask = MakeCollabJsonRequest("/join", Writer.GetOutputString());
	}
}

void CEditor::CreateCollabRoom()
{
	if(m_CollabState != ECollabState::DISCONNECTED)
		return;

	m_pCollabMap = Map();
	EnsureCollabClientId();
	CJsonStringWriter JsonWriter;
	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("client_id");
	JsonWriter.WriteStrValue(m_aCollabClientId);
	JsonWriter.WriteAttribute("player_name");
	JsonWriter.WriteStrValue(g_Config.m_PlayerName);
	JsonWriter.EndObject();

	m_pCollabCreateTask = MakeCollabJsonRequest("/create", JsonWriter.GetOutputString());
	if(m_pCollabCreateTask)
	{
		m_CollabState = ECollabState::CREATING;
		SetCollabStatus(Localizable("Creating collaboration room...", "Editor"));
	}
	else
		m_pCollabMap = nullptr;
}

void CEditor::JoinCollabRoom()
{
	if(m_CollabState != ECollabState::DISCONNECTED)
		return;

	const char *pRoomCode = m_CollabRoomInput.GetString();
	if(!pRoomCode || pRoomCode[0] == '\0')
	{
		SetCollabStatus(Localizable("Enter the room code", "Editor"));
		return;
	}

	m_pCollabMap = Map();
	EnsureCollabClientId();
	CJsonStringWriter JsonWriter;
	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("room_code");
	JsonWriter.WriteStrValue(pRoomCode);
	JsonWriter.WriteAttribute("client_id");
	JsonWriter.WriteStrValue(m_aCollabClientId);
	JsonWriter.WriteAttribute("player_name");
	JsonWriter.WriteStrValue(g_Config.m_PlayerName);
	JsonWriter.EndObject();

	m_pCollabJoinTask = MakeCollabJsonRequest("/join", JsonWriter.GetOutputString());
	if(m_pCollabJoinTask)
	{
		m_CollabState = ECollabState::JOINING;
		SetCollabStatus(Localizable("Joining collaboration room...", "Editor"));
	}
	else
		m_pCollabMap = nullptr;
}

void CEditor::LeaveCollabRoom()
{
	if(m_CollabState == ECollabState::DISCONNECTED)
		return;

	if(m_CollabState == ECollabState::CREATING || m_CollabState == ECollabState::JOINING)
	{
		if(m_pCollabCreateTask)
			m_pCollabCreateTask->Abort();
		if(m_pCollabJoinTask)
			m_pCollabJoinTask->Abort();
		m_pCollabCreateTask = nullptr;
		m_pCollabJoinTask = nullptr;
		ResetCollabSession();
		SetCollabStatus(Localizable("Collaboration connection cancelled", "Editor"));
		return;
	}

	if(!IsCollabMapActive())
	{
		ResetCollabSession();
		SetCollabStatus(Localizable("Left the collaboration room", "Editor"));
		return;
	}
	if(m_pCollabPullTask)
		m_pCollabPullTask->Abort();
	if(m_pCollabPushTask)
		m_pCollabPushTask->Abort();
	m_pCollabPullTask = nullptr;
	m_pCollabPushTask = nullptr;
	m_CollabSnapshotSavePending = false;
	m_CollabSnapshotReady = false;
	m_pCollabSnapshotJob.reset();

	CJsonStringWriter JsonWriter;
	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("room_code");
	JsonWriter.WriteStrValue(m_aCollabRoomCode);
	JsonWriter.WriteAttribute("client_id");
	JsonWriter.WriteStrValue(m_aCollabClientId);
	JsonWriter.EndObject();

	m_pCollabLeaveTask = MakeCollabJsonRequest("/leave", JsonWriter.GetOutputString());
	if(!m_pCollabLeaveTask)
	{
		ResetCollabSession();
		SetCollabStatus(Localizable("Left the collaboration room, but could not notify the collaboration service", "Editor"));
		return;
	}
	m_CollabState = ECollabState::LEAVING;
	SetCollabStatus(Localizable("Leaving collaboration room...", "Editor"));
}

void CEditor::StartCollabSnapshotSave(bool Force)
{
	if(m_CollabState != ECollabState::CONNECTED || !IsCollabMapActive() || m_pCollabPushTask || m_CollabSnapshotSavePending || m_CollabSnapshotReady || m_CollabApplyingRemoteSnapshot)
		return;
	if(!Force && (Map()->m_LastModifiedTime < 0.0f || Map()->m_LastModifiedTime <= m_CollabLastUploadedModifiedTime))
		return;

	qm_storage::EnsureFolder(Storage(), qm_storage::RUNTIME_EDITOR_DIR);
	m_CollabSnapshotSavePending = Save(QM_EDITOR_COLLAB_SNAPSHOT_PATH);
	if(m_CollabSnapshotSavePending)
	{
		m_pCollabSnapshotJob = m_WriterFinishJobs.back();
		m_CollabSnapshotRevision = m_CollabRevision;
		m_CollabPendingUploadedModifiedTime = Map()->m_LastModifiedTime;
		SetCollabStatus(Localizable("Syncing map snapshot...", "Editor"));
	}
	else
	{
		SetCollabStatus(Localizable("Sync failed: could not save the map snapshot", "Editor"));
	}
}

void CEditor::UploadCollabSnapshot()
{
	if(m_CollabState != ECollabState::CONNECTED || !IsCollabMapActive() || m_pCollabPushTask)
		return;

	void *pData = nullptr;
	unsigned DataSize = 0;
	if(!Storage()->ReadFile(QM_EDITOR_COLLAB_SNAPSHOT_PATH, IStorage::TYPE_SAVE, &pData, &DataSize))
	{
		SetCollabStatus(Localizable("Sync failed: could not read the map snapshot", "Editor"));
		return;
	}

	if(DataSize > QM_EDITOR_COLLAB_MAX_MAP_BYTES)
	{
		free(pData);
		SetCollabStatus(Localizable("Sync failed: the map is too large to sync in real time", "Editor"));
		return;
	}

	const int Base64Size = ((int)DataSize + 2) / 3 * 4 + 1;
	std::string MapBase64(Base64Size, '\0');
	str_base64(MapBase64.data(), Base64Size, pData, (int)DataSize);
	free(pData);
	MapBase64.resize(str_length(MapBase64.c_str()));

	CJsonStringWriter JsonWriter;
	JsonWriter.BeginObject();
	JsonWriter.WriteAttribute("room_code");
	JsonWriter.WriteStrValue(m_aCollabRoomCode);
	JsonWriter.WriteAttribute("client_id");
	JsonWriter.WriteStrValue(m_aCollabClientId);
	JsonWriter.WriteAttribute("player_name");
	JsonWriter.WriteStrValue(g_Config.m_PlayerName);
	JsonWriter.WriteAttribute("revision");
	JsonWriter.WriteIntValue(m_CollabRevision);
	JsonWriter.WriteAttribute("map_base64");
	JsonWriter.WriteStrValue(MapBase64.c_str());
	JsonWriter.EndObject();

	m_pCollabPushTask = MakeCollabJsonRequest("/push", JsonWriter.GetOutputString());
	if(!m_pCollabPushTask)
		SetCollabStatus(Localizable("Sync failed: could not connect to the collaboration service", "Editor"));
}

void CEditor::FinishCollabCreateJoin(std::shared_ptr<SCollabRequest> &pTask, bool Joining)
{
	if(!pTask || !pTask->Done())
		return;
	if(!IsCollabMapActive() || pTask->m_pMap != m_pCollabMap)
	{
		pTask.reset();
		return;
	}

	const int StatusCode = pTask->StatusCode();
	json_value *pRoot = pTask->ResultJson();
	const char *pMessage = pRoot ? EditorCollabJsonString(pRoot, "message") : "";
	if(!pTask->Succeeded())
	{
		SetCollabStatus(Joining ? Localizable("Failed to join: connection failed", "Editor") : Localizable("Failed to create room: connection failed", "Editor"));
	}
	else if(StatusCode == 409)
	{
		SetCollabStatus("%s", pMessage[0] ? pMessage : Localizable("The room is full; up to 4 people can collaborate", "Editor"));
	}
	else if(StatusCode == 404)
	{
		SetCollabStatus(Localizable("Failed to join: the room code is invalid or the room has expired", "Editor"));
	}
	else if(StatusCode != 200 || !pRoot || !EditorCollabJsonOk(pRoot))
	{
		SetCollabStatus("%s", pMessage[0] ? pMessage : (Joining ? Localize("Failed to join: the collaboration service returned an error", "Editor") : Localize("Failed to create room: the collaboration service returned an error", "Editor")));
	}
	else
	{
		const char *pSnapshot = Joining ? EditorCollabJsonString(pRoot, "map_base64") : "";
		const int Revision = EditorCollabJsonInt(pRoot, "revision", 0);
		if(!AcceptCollabJoinSnapshot(pSnapshot, Revision, false))
		{
			json_value_free(pRoot);
			return;
		}
		const char *pRoomCode = EditorCollabJsonString(pRoot, "room_code");
		if(pRoomCode[0] != '\0')
		{
			str_copy(m_aCollabRoomCode, pRoomCode);
			m_CollabRoomInput.Set(pRoomCode);
		}
		m_CollabMemberCount = EditorCollabJsonInt(pRoot, "member_count", 1);
		m_CollabMaxMembers = EditorCollabJsonInt(pRoot, "max_members", QM_EDITOR_COLLAB_MAX_MEMBERS);
		m_CollabState = ECollabState::CONNECTED;
		m_CollabNextPushTime = 0;
		if(pSnapshot[0] == '\0')
			m_CollabLastUploadedModifiedTime = -1.0f;
		if(!Joining)
			StartCollabSnapshotSave(true);

		SetCollabStatus(Localizable("Joined room %s (%d/%d people)", "Editor"), m_aCollabRoomCode, m_CollabMemberCount, m_CollabMaxMembers);
	}

	if(pRoot)
		json_value_free(pRoot);
	pTask = nullptr;
	if(m_CollabState != ECollabState::CONNECTED)
	{
		m_CollabState = ECollabState::DISCONNECTED;
		m_pCollabMap = nullptr;
	}
}

void CEditor::FinishCollabLeave()
{
	if(!m_pCollabLeaveTask || !m_pCollabLeaveTask->Done())
		return;

	ResetCollabSession();
	SetCollabStatus(Localizable("Left the collaboration room", "Editor"));
}

void CEditor::FinishCollabPush()
{
	if(!m_pCollabPushTask || !m_pCollabPushTask->Done())
		return;
	if(m_CollabState != ECollabState::CONNECTED)
	{
		m_pCollabPushTask.reset();
		return;
	}
	if(!IsCollabMapActive() || m_pCollabPushTask->m_pMap != m_pCollabMap)
	{
		m_pCollabPushTask.reset();
		return;
	}

	const int StatusCode = m_pCollabPushTask->StatusCode();
	json_value *pRoot = m_pCollabPushTask->ResultJson();
	const char *pMessage = pRoot ? EditorCollabJsonString(pRoot, "message") : "";
	if(!m_pCollabPushTask->Succeeded())
	{
		SetCollabStatus(Localizable("Sync interrupted: connection failed", "Editor"));
	}
	else if(StatusCode == 404)
	{
		SetCollabStatus(Localizable("Sync interrupted: the room does not exist or has expired", "Editor"));
		m_CollabState = ECollabState::DISCONNECTED;
		m_aCollabRoomCode[0] = '\0';
		m_CollabRevision = 0;
		m_CollabMemberCount = 0;
	}
	else if(StatusCode == 403)
	{
		SetCollabStatus(Localizable("Sync interrupted: you are no longer in this room", "Editor"));
		m_CollabState = ECollabState::DISCONNECTED;
		m_aCollabRoomCode[0] = '\0';
		m_CollabRevision = 0;
		m_CollabMemberCount = 0;
	}
	else if(StatusCode != 200 || !pRoot || !EditorCollabJsonOk(pRoot))
	{
		SetCollabStatus("%s", pMessage[0] ? pMessage : Localizable("Sync failed: the collaboration service returned an error", "Editor"));
	}
	else
	{
		m_CollabRevision = std::max(m_CollabRevision, EditorCollabJsonInt(pRoot, "revision", m_CollabRevision));
		m_CollabMemberCount = EditorCollabJsonInt(pRoot, "member_count", m_CollabMemberCount);
		m_CollabMaxMembers = EditorCollabJsonInt(pRoot, "max_members", m_CollabMaxMembers);
		m_CollabLastUploadedModifiedTime = std::max(m_CollabLastUploadedModifiedTime, m_CollabPendingUploadedModifiedTime);
		SetCollabStatus(Localizable("Synced to room %s (%d/%d people)", "Editor"), m_aCollabRoomCode, m_CollabMemberCount, m_CollabMaxMembers);
	}

	if(pRoot)
		json_value_free(pRoot);
	m_pCollabPushTask = nullptr;
}

void CEditor::FinishCollabPull()
{
	if(!m_pCollabPullTask || !m_pCollabPullTask->Done())
		return;
	if(m_CollabState != ECollabState::CONNECTED)
	{
		m_pCollabPullTask.reset();
		return;
	}
	if(!IsCollabMapActive() || m_pCollabPullTask->m_pMap != m_pCollabMap)
	{
		m_pCollabPullTask.reset();
		return;
	}

	const int StatusCode = m_pCollabPullTask->StatusCode();
	json_value *pRoot = m_pCollabPullTask->ResultJson();
	const char *pMessage = pRoot ? EditorCollabJsonString(pRoot, "message") : "";
	if(!m_pCollabPullTask->Succeeded())
	{
		SetCollabStatus(Localizable("Sync interrupted: connection failed", "Editor"));
	}
	else if(StatusCode == 404)
	{
		SetCollabStatus(Localizable("Sync interrupted: the room does not exist or has expired", "Editor"));
		m_CollabState = ECollabState::DISCONNECTED;
		m_aCollabRoomCode[0] = '\0';
		m_CollabRevision = 0;
		m_CollabMemberCount = 0;
	}
	else if(StatusCode == 403)
	{
		SetCollabStatus(Localizable("Sync interrupted: you are no longer in this room", "Editor"));
		m_CollabState = ECollabState::DISCONNECTED;
		m_aCollabRoomCode[0] = '\0';
		m_CollabRevision = 0;
		m_CollabMemberCount = 0;
	}
	else if(StatusCode != 200 || !pRoot || !EditorCollabJsonOk(pRoot))
	{
		SetCollabStatus("%s", pMessage[0] ? pMessage : Localizable("Sync failed: the collaboration service returned an error", "Editor"));
	}
	else
	{
		const int Revision = EditorCollabJsonInt(pRoot, "revision", m_CollabRevision);
		m_CollabMemberCount = EditorCollabJsonInt(pRoot, "member_count", m_CollabMemberCount);
		m_CollabMaxMembers = EditorCollabJsonInt(pRoot, "max_members", m_CollabMaxMembers);

		const char *pMapBase64 = EditorCollabJsonString(pRoot, "map_base64");
		const bool NewSnapshot = Revision > m_CollabRevision && pMapBase64[0] != '\0';
		const bool Rejoining = m_pCollabPullTask->m_JoinTransport;
		if(Rejoining && !AcceptCollabJoinSnapshot(pMapBase64, Revision, true))
		{
			json_value_free(pRoot);
			return;
		}
		if(NewSnapshot)
		{
			if(Rejoining || ApplyCollabSnapshotBase64(pMapBase64, Revision, true))
				SetCollabStatus(Localizable("Received a sync update from room %s (%d/%d people)", "Editor"), m_aCollabRoomCode, m_CollabMemberCount, m_CollabMaxMembers);
		}
		else
		{
			m_CollabRevision = std::max(m_CollabRevision, Revision);
			SetCollabStatus(Localizable("Room %s is in sync (%d/%d people)", "Editor"), m_aCollabRoomCode, m_CollabMemberCount, m_CollabMaxMembers);
		}
	}

	if(pRoot)
		json_value_free(pRoot);
	m_pCollabPullTask = nullptr;
}

bool CEditor::AcceptCollabJoinSnapshot(const char *pSnapshot, int Revision, bool Rejoining)
{
	const auto Load = [this](const char *pData, int RoomRevision) { return ApplyCollabSnapshotBase64(pData, RoomRevision); };
	if(EditorCollab::AcceptJoinSnapshot(pSnapshot, Revision, Rejoining, m_CollabRevision, m_CollabJoinedTransport, Load))
		return true;

	// 快照失败时保留具体错误，并清除会话、旧请求和待上传状态，以便重新加入。
	ResetCollabSession();
	return false;
}

bool CEditor::ApplyCollabSnapshotBase64(const char *pMapBase64, int Revision, bool RemoteUpdate)
{
	if(!IsCollabMapActive())
		return false;
	const int Base64Length = str_length(pMapBase64);
	const int MaxDecodedSize = Base64Length / 4 * 3 + 4;
	if(MaxDecodedSize <= 0 || MaxDecodedSize > QM_EDITOR_COLLAB_MAX_MAP_BYTES)
	{
		SetCollabStatus(Localizable("Sync failed: the received map snapshot is too large", "Editor"));
		return false;
	}

	std::vector<unsigned char> vDecoded(MaxDecodedSize);
	const int DecodedSize = str_base64_decode(vDecoded.data(), MaxDecodedSize, pMapBase64);
	if(DecodedSize <= 0)
	{
		SetCollabStatus(Localizable("Sync failed: the map snapshot data is invalid", "Editor"));
		return false;
	}
	vDecoded.resize(DecodedSize);

	qm_storage::EnsureFolder(Storage(), qm_storage::RUNTIME_EDITOR_DIR);
	IOHANDLE File = Storage()->OpenFile(QM_EDITOR_COLLAB_INCOMING_PATH, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
	{
		SetCollabStatus(Localizable("Sync failed: could not write the remote map snapshot", "Editor"));
		return false;
	}
	if(io_write(File, vDecoded.data(), (unsigned)vDecoded.size()) != vDecoded.size())
	{
		io_close(File);
		SetCollabStatus(Localizable("Sync failed: could not write the complete remote map snapshot", "Editor"));
		return false;
	}
	io_close(File);

	const bool FollowPlacement = ShouldFollowEditorCollabPlacement(g_Config.m_QmEditorCollabFollowPlacement != 0, RemoteUpdate, m_CollabRevision, Revision);
	if(!LoadCollabSnapshot(QM_EDITOR_COLLAB_INCOMING_PATH, IStorage::TYPE_SAVE, FollowPlacement))
		return false;

	m_CollabSnapshotReady = false;
	m_CollabRevision = Revision;
	m_CollabLastUploadedModifiedTime = Map()->m_LastModifiedTime;
	log_info("editor/collab", Localize("Loaded the collaboration room's map snapshot", "Editor"));
	return true;
}

bool CEditor::LoadCollabSnapshot(const char *pFilename, int StorageType, bool FollowPlacement)
{
	if(!IsCollabMapActive())
		return false;
	char aPreviousFilename[IO_MAX_PATH_LENGTH];
	str_copy(aPreviousFilename, Map()->m_aFilename);
	const bool ValidSaveFilename = Map()->m_ValidSaveFilename;
	const auto Capture = [this] { return CEditorCollabPlacementSnapshot::Capture(*Map()); };

	const auto &&ErrorHandler = [this](const char *pErrorMessage) {
		SetCollabStatus("%s", pErrorMessage);
		log_error("editor/collab", "%s", pErrorMessage);
	};

	bool MapCommitted = false;
	const auto Load = [&] {
		{
			const EditorCollab::CRestoreOnExit RestoreFilename([&] {
				str_copy(Map()->m_aFilename, aPreviousFilename);
				Map()->m_ValidSaveFilename = ValidSaveFilename;
			});
			if(!Map()->Load(pFilename, StorageType, ErrorHandler, false))
				return false;
		}

		MapCommitted = true;
		Reset(false);
		for(CEditorComponent &Component : m_vComponents)
			Component.OnMapLoad();
		return true;
	};
	if(EditorCollab::TryApplyingSnapshot(m_CollabApplyingRemoteSnapshot, [&] {
		   return ReloadEditorCollabSnapshot(Map()->m_MapViewState, FollowPlacement, Capture, Load);
	   }))
		return true;

	if(MapCommitted)
		SetCollabStatus(Localizable("Sync interrupted: the map was loaded, but the editor could not refresh it", "Editor"));
	else
		SetCollabStatus(Localizable("Sync failed: could not load the remote map snapshot", "Editor"));
	return false;
}

void CEditor::UpdateCollab()
{
	if(m_CollabState != ECollabState::DISCONNECTED && !IsCollabMapValid())
	{
		ResetCollabSession();
		return;
	}
	if(m_CollabState != ECollabState::DISCONNECTED && !IsCollabMapActive())
	{
		// 其他标签不消费协作帧；回来时重新加入并获取当前 revision。
		for(auto &[Id, pRequest] : m_CollabRequests)
			pRequest->Abort();
		m_CollabRequests.clear();
		m_pCollabCreateTask.reset();
		m_pCollabJoinTask.reset();
		m_pCollabLeaveTask.reset();
		m_pCollabPushTask.reset();
		m_pCollabPullTask.reset();
		m_pCollabBroadcastTask.reset();
		if(m_CollabState == ECollabState::CREATING || m_CollabState == ECollabState::JOINING || m_CollabState == ECollabState::LEAVING)
		{
			ResetCollabSession();
			return;
		}
		m_pCollabRealtime.reset();
		m_CollabConnectedTick = 0;
		m_CollabJoinedTransport = false;
		m_CollabSnapshotReady = false;
		m_CollabNextPushTime = 0;
		return;
	}
	UpdateCollabRealtime();
	FinishCollabCreateJoin(m_pCollabCreateTask, false);
	FinishCollabCreateJoin(m_pCollabJoinTask, true);
	FinishCollabLeave();
	FinishCollabPush();
	FinishCollabPull();

	if(m_CollabState != ECollabState::CONNECTED || !IsCollabMapActive())
		return;

	if(m_CollabSnapshotReady && m_CollabJoinedTransport)
	{
		m_CollabSnapshotReady = false;
		if(m_CollabSnapshotRevision == m_CollabRevision && m_pCollabMap->m_LastModifiedTime == m_CollabPendingUploadedModifiedTime)
			UploadCollabSnapshot();
	}
	const int64_t Now = time_get();
	if(!m_CollabJoinedTransport)
		return;

	if(Map()->m_LastModifiedTime >= 0.0f && Map()->m_LastModifiedTime > m_CollabLastUploadedModifiedTime && !m_CollabSnapshotSavePending && !m_pCollabPushTask && m_CollabNextPushTime == 0)
		m_CollabNextPushTime = Now + time_freq() * QM_EDITOR_COLLAB_PUSH_DELAY_MS / 1000;

	if(m_CollabNextPushTime != 0 && Now >= m_CollabNextPushTime)
	{
		m_CollabNextPushTime = 0;
		StartCollabSnapshotSave();
	}
}

void CEditor::RenderStatusbar(CUIRect View, CUIRect *pTooltipRect)
{
	using namespace EditorWorkspace;
	View.HMargin(GAP, &View);
	View.VMargin(INSET, &View);
	CUIRect Buttons;
	View.VSplitRight(std::min(14 * ROW, View.w * 0.5f), &View, &Buttons);
	CQuickAction *apActions[] = {&m_QuickActionHistory, &m_QuickActionServerSettings, &m_QuickActionEnvelopes};
	for(int i = 0; i < 3; ++i)
	{
		CQuickAction &Action = *apActions[i];
		const CUIRect Button = Column(Buttons, i, 3);
		if(DoButton_Ex(&Action, Action.Label(), Action.Color(), &Button, BUTTONFLAG_LEFT, Action.Description(), IGraphics::CORNER_ALL))
			Action.Call();
	}

	if(m_Mode != MODE_LAYERS)
	{
		*pTooltipRect = View;
		return;
	}
	View.VSplitRight(INSET, &View, nullptr);
	const bool Animation = Map()->m_EnvelopeEvaluator.m_Animate || m_ActiveExtraEditor == EXTRAEDITOR_ENVELOPES;
	const float InfoWidth = Animation || View.w >= 28 * ROW ? 15 * ROW : 6 * ROW;
	CUIRect Info;
	View.VSplitRight(std::min(InfoWidth, View.w * 0.45f), &View, &Info);
	View.VSplitRight(GAP, pTooltipRect, nullptr);
	char aBuf[256];
	char aTimeStr[6];
	str_timestamp_format(aTimeStr, sizeof(aTimeStr), "%H:%M");

	str_format(aBuf, sizeof(aBuf), Localize("X: %.1f, Y: %.1f, Z: %.1f, T: %.1f, A: %.1f, G: %i  %s", "Editor"), MapView()->MouseWorldPos().x / 32.0f, MapView()->MouseWorldPos().y / 32.0f, MapView()->Zoom()->GetValue(), Map()->m_EnvelopeEvaluator.m_AnimateTime * Map()->m_EnvelopeEvaluator.m_AnimateSpeed, Map()->m_EnvelopeEvaluator.m_AnimateSpeed, MapView()->MapGrid()->Factor(), aTimeStr);
	if(Ui()->MouseInside(&Info))
		str_copy(m_aTooltip, aBuf);
	const vec2 Tile = MapView()->MouseWorldPos() / 32.0f;
	if(Animation)
		str_format(aBuf, sizeof(aBuf), "X %.1f   Y %.1f   T %.2f   ×%.1f   G %d", Tile.x, Tile.y, Map()->m_EnvelopeEvaluator.m_AnimateTime * Map()->m_EnvelopeEvaluator.m_AnimateSpeed, Map()->m_EnvelopeEvaluator.m_AnimateSpeed, MapView()->MapGrid()->Factor());
	else
	{
		str_format(aBuf, sizeof(aBuf), "X %.1f   Y %.1f", Tile.x, Tile.y);
		if(Info.w >= 12 * ROW)
		{
			CUIRect Keys;
			Info.VSplitRight(6 * ROW, &Info, &Keys);
			Label(this, Keys, Localize("Z  Wheel     N  Panel", "Editor"), false, true);
		}
	}
	Label(this, Info, aBuf, false, true);
}

void CEditor::RenderTooltip(CUIRect TooltipRect)
{
	if(str_comp(m_aTooltip, "") == 0)
		return;

	char aBuf[256];
	if(m_pUiGotContext && m_pUiGotContext == Ui()->HotItem())
		str_format(aBuf, sizeof(aBuf), Localize("%s Right click for context menu.", "Editor"), m_aTooltip);
	else
		str_copy(aBuf, m_aTooltip);

	SLabelProperties Props;
	Props.m_MaxWidth = TooltipRect.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	Ui()->DoLabel(&TooltipRect, aBuf, ui_token::font::SMALL, TEXTALIGN_ML, Props);
}

void CEditor::RenderEditorHistory(CUIRect View)
{
	CEditorHistoryUiState &State = Map()->m_EditorHistoryUiState;
	CListBox &ListBox = State.m_aListBoxes[(int)State.m_HistoryType];
	int &SelectedActionIndex = State.m_aSelectedActionIndices[(int)State.m_HistoryType];

	ListBox.SetActive(m_Dialog == DIALOG_NONE && !Ui()->IsPopupOpen());

	const bool GotSelection = ListBox.Active() && SelectedActionIndex >= 0 && (size_t)SelectedActionIndex < Map()->m_vSettings.size();

	CUIRect ToolBar, Button, Label, List, DragBar;
	View.HSplitTop(22.0f, &DragBar, nullptr);
	DragBar.y -= 2.0f;
	DragBar.w += 2.0f;
	DragBar.h += 4.0f;
	DoEditorDragBar(View, &DragBar, EDragSide::SIDE_TOP, &m_aExtraEditorSplits[EXTRAEDITOR_HISTORY]);
	View.HSplitTop(20.0f, &ToolBar, &View);
	View.HSplitTop(2.0f, nullptr, &List);
	ToolBar.HMargin(2.0f, &ToolBar);

	CUIRect TypeButtons, HistoryTypeButton;
	const int HistoryTypeBtnSize = 70.0f;
	ToolBar.VSplitLeft(3 * HistoryTypeBtnSize, &TypeButtons, &Label);

	// history type buttons
	{
		TypeButtons.VSplitLeft(HistoryTypeBtnSize, &HistoryTypeButton, &TypeButtons);
		if(DoButton_Ex(&State.m_aHistoryTypeButtonIds[(int)EHistoryType::EDITOR], Localize("Editor", "Editor"), State.m_HistoryType == EHistoryType::EDITOR, &HistoryTypeButton, BUTTONFLAG_LEFT, Localize("Show map editor history.", "Editor"), IGraphics::CORNER_L))
		{
			State.m_HistoryType = EHistoryType::EDITOR;
		}

		TypeButtons.VSplitLeft(HistoryTypeBtnSize, &HistoryTypeButton, &TypeButtons);
		if(DoButton_Ex(&State.m_aHistoryTypeButtonIds[(int)EHistoryType::ENVELOPE], Localize("Envelope", "Editor"), State.m_HistoryType == EHistoryType::ENVELOPE, &HistoryTypeButton, BUTTONFLAG_LEFT, Localize("Show envelope editor history.", "Editor"), IGraphics::CORNER_NONE))
		{
			State.m_HistoryType = EHistoryType::ENVELOPE;
		}

		TypeButtons.VSplitLeft(HistoryTypeBtnSize, &HistoryTypeButton, &TypeButtons);
		if(DoButton_Ex(&State.m_aHistoryTypeButtonIds[(int)EHistoryType::SERVER_SETTINGS], Localize("Settings", "Editor"), State.m_HistoryType == EHistoryType::SERVER_SETTINGS, &HistoryTypeButton, BUTTONFLAG_LEFT, Localize("Show server settings editor history.", "Editor"), IGraphics::CORNER_R))
		{
			State.m_HistoryType = EHistoryType::SERVER_SETTINGS;
		}
	}

	SLabelProperties InfoProps;
	InfoProps.m_MaxWidth = std::max(0.0f, Label.w - 2 * EditorWorkspace::ROW);
	InfoProps.m_EllipsisAtEnd = true;
	Label.VSplitLeft(8.0f, nullptr, &Label);
	Ui()->DoLabel(&Label, Localize("Editor history. Click on an action to undo all actions above.", "Editor"), 10.0f, TEXTALIGN_ML, InfoProps);

	CEditorHistory *pCurrentHistory;
	if(State.m_HistoryType == EHistoryType::EDITOR)
		pCurrentHistory = &Map()->m_EditorHistory;
	else if(State.m_HistoryType == EHistoryType::ENVELOPE)
		pCurrentHistory = &Map()->m_EnvelopeEditorHistory;
	else if(State.m_HistoryType == EHistoryType::SERVER_SETTINGS)
		pCurrentHistory = &Map()->m_ServerSettingsHistory;
	else
		return;

	// delete button
	ToolBar.VSplitRight(25.0f, &ToolBar, &Button);
	ToolBar.VSplitRight(5.0f, &ToolBar, nullptr);
	if(DoButton_QmIcon(&State.m_DeleteButtonId, EQmIcon::TRASH, FONT_ICON_TRASH, (!pCurrentHistory->m_vpUndoActions.empty() || !pCurrentHistory->m_vpRedoActions.empty()) ? 0 : -1, &Button, BUTTONFLAG_LEFT, Localize("Clear the history.", "Editor"), IGraphics::CORNER_ALL, 9.0f) || (GotSelection && CLineInput::GetActiveInput() == nullptr && m_Dialog == DIALOG_NONE && Ui()->ConsumeHotkey(CUi::HOTKEY_DELETE)))
	{
		pCurrentHistory->Clear();
		SelectedActionIndex = 0;
	}

	// actions list
	int RedoSize = (int)pCurrentHistory->m_vpRedoActions.size();
	int UndoSize = (int)pCurrentHistory->m_vpUndoActions.size();
	SelectedActionIndex = RedoSize;
	ListBox.DoStart(15.0f, RedoSize + UndoSize, 1, 3, SelectedActionIndex, &List);

	for(int i = 0; i < RedoSize; i++)
	{
		const CListboxItem Item = ListBox.DoNextItem(&pCurrentHistory->m_vpRedoActions[i], SelectedActionIndex >= 0 && SelectedActionIndex == i);
		if(!Item.m_Visible)
			continue;

		Item.m_Rect.VMargin(5.0f, &Label);

		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		TextRender()->TextColor({.5f, .5f, .5f});
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());
		Ui()->DoLabel(&Label, pCurrentHistory->m_vpRedoActions[i]->DisplayText(), 10.0f, TEXTALIGN_ML, Props);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}

	for(int i = 0; i < UndoSize; i++)
	{
		const CListboxItem Item = ListBox.DoNextItem(&pCurrentHistory->m_vpUndoActions[UndoSize - i - 1], SelectedActionIndex >= RedoSize && SelectedActionIndex == (i + RedoSize));
		if(!Item.m_Visible)
			continue;

		Item.m_Rect.VMargin(5.0f, &Label);

		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, pCurrentHistory->m_vpUndoActions[UndoSize - i - 1]->DisplayText(), 10.0f, TEXTALIGN_ML, Props);
	}

	{ // Base action "已加载地图" that cannot be undone
		const CListboxItem Item = ListBox.DoNextItem(&State.m_BaseActionButtonId, SelectedActionIndex == RedoSize + UndoSize);
		if(Item.m_Visible)
		{
			Item.m_Rect.VMargin(5.0f, &Label);

			Ui()->DoLabel(&Label, Localize("Loaded map", "Editor"), 10.0f, TEXTALIGN_ML);
		}
	}

	const int NewSelected = ListBox.DoEnd();
	if(SelectedActionIndex != NewSelected)
	{
		// Figure out if we should undo or redo some actions
		// Undo everything until the selected index
		if(NewSelected > SelectedActionIndex)
		{
			for(int i = 0; i < (NewSelected - SelectedActionIndex); i++)
			{
				pCurrentHistory->Undo();
			}
		}
		else
		{
			for(int i = 0; i < (SelectedActionIndex - NewSelected); i++)
			{
				if(!pCurrentHistory->Redo())
					break;
			}
		}
		SelectedActionIndex = static_cast<int>(pCurrentHistory->m_vpRedoActions.size());
	}
}

void CEditor::DoEditorDragBar(CUIRect View, CUIRect *pDragBar, EDragSide Side, float *pValue, float MinValue, float MaxValue)
{
	enum EDragOperation
	{
		OP_NONE,
		OP_DRAGGING,
		OP_CLICKED
	};
	static EDragOperation s_Operation = OP_NONE;
	static float s_InitialMouseY = 0.0f;
	static float s_InitialMouseOffsetY = 0.0f;
	static float s_InitialMouseX = 0.0f;
	static float s_InitialMouseOffsetX = 0.0f;

	bool IsVertical = Side == EDragSide::SIDE_TOP || Side == EDragSide::SIDE_BOTTOM;

	if(Ui()->MouseInside(pDragBar) && Ui()->HotItem() == pDragBar)
		m_CursorType = IsVertical ? CURSOR_RESIZE_V : CURSOR_RESIZE_H;

	bool Clicked;
	bool Abrupted;
	if(int Result = DoButton_DraggableEx(pDragBar, "", 8, pDragBar, &Clicked, &Abrupted, 0, Localize("Change the size of the editor by dragging.", "Editor")))
	{
		if(s_Operation == OP_NONE && Result == 1)
		{
			s_InitialMouseY = Ui()->MouseY();
			s_InitialMouseOffsetY = Ui()->MouseY() - pDragBar->y;
			s_InitialMouseX = Ui()->MouseX();
			s_InitialMouseOffsetX = Ui()->MouseX() - pDragBar->x;
			s_Operation = OP_CLICKED;
		}

		if(Clicked || Abrupted)
			s_Operation = OP_NONE;

		if(s_Operation == OP_CLICKED && absolute(IsVertical ? Ui()->MouseY() - s_InitialMouseY : Ui()->MouseX() - s_InitialMouseX) > 5.0f)
			s_Operation = OP_DRAGGING;

		if(s_Operation == OP_DRAGGING)
		{
			if(Side == EDragSide::SIDE_TOP)
				*pValue = std::clamp(s_InitialMouseOffsetY + View.y + View.h - Ui()->MouseY(), MinValue, MaxValue);
			else if(Side == EDragSide::SIDE_RIGHT)
				*pValue = std::clamp(Ui()->MouseX() - s_InitialMouseOffsetX - View.x + pDragBar->w, MinValue, MaxValue);
			else if(Side == EDragSide::SIDE_BOTTOM)
				*pValue = std::clamp(Ui()->MouseY() - s_InitialMouseOffsetY - View.y + pDragBar->h, MinValue, MaxValue);
			else if(Side == EDragSide::SIDE_LEFT)
				*pValue = std::clamp(s_InitialMouseOffsetX + View.x + View.w - Ui()->MouseX(), MinValue, MaxValue);

			m_CursorType = IsVertical ? CURSOR_RESIZE_V : CURSOR_RESIZE_H;
		}
	}
}

void CEditor::RenderMenubar(CUIRect MenuBar)
{
	using namespace EditorMenubarPopup;
	struct SMenu
	{
		const char *m_pLabel;
		const char *m_pTooltip;
		CUi::FPopupMenuFunction m_pfnPopup;
		float m_ContentWidth;
		float m_ContentHeight;
		float m_ButtonWidth = 0.0f;
	};
	SMenu aMenus[] = {
		{Localize("File", "Editor"), nullptr, PopupMenuFile, 200.0f, RowsHeight(12, 5)},
		{Localize("Tools", "Editor"), nullptr, PopupMenuTools, 240.0f, RowsHeight(5)},
		{Localize("Settings", "Editor"), nullptr, PopupMenuSettings, 300.0f, RowsHeight(10)},
		{Localize("Collaboration", "Editor"), Localize("Create or join an editor collaboration room for up to 4 people.", "Editor"), PopupCollab, 380.0f, COLLAB_HEIGHT},
	};
	static int s_aButtonIds[std::size(aMenus)];
	constexpr float UtilityButtonWidth = EditorWorkspace::ROW;
	constexpr float UtilityGap = ui_token::spacing::XS;
	float PreferredButtonWidth = UtilityGap * (std::size(aMenus) - 1);
	for(auto &Menu : aMenus)
	{
		Menu.m_ButtonWidth = TextRender()->TextWidth(EditorFontSizes::MENU, Menu.m_pLabel) + 4 * UtilityGap;
		PreferredButtonWidth += Menu.m_ButtonWidth;
	}
	const bool PopupOpen = Ui()->IsPopupOpen(&m_MenubarPopupId);
	const bool CanSwitch = PopupOpen && !Ui()->MouseButton(0) && !Ui()->LastMouseButton(0) && !Ui()->MouseInsideOpenPopupMenu();
	const float AvailableButtonWidth = std::max(0.0f, MenuBar.w - 2.0f * UtilityButtonWidth - 2.0f * UtilityGap);
	const float ButtonScale = std::min(1.0f, AvailableButtonWidth / PreferredButtonWidth);
	for(size_t i = 0; i < std::size(aMenus); ++i)
	{
		const auto &Menu = aMenus[i];
		CUIRect Button;
		MenuBar.VSplitLeft(Menu.m_ButtonWidth * ButtonScale, &Button, &MenuBar);
		if(i + 1 < std::size(aMenus))
			MenuBar.VSplitLeft(UtilityGap * ButtonScale, nullptr, &MenuBar);
		const bool Selected = PopupOpen && m_pfnMenubarPopup == Menu.m_pfnPopup;
		const bool ConnectedCollab = Menu.m_pfnPopup == PopupCollab && m_CollabState == ECollabState::CONNECTED;
		const bool Clicked = DoButton_Ex(&s_aButtonIds[i], Menu.m_pLabel, Selected || ConnectedCollab, &Button,
			PopupOpen ? BUTTONFLAG_NONE : BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT, Menu.m_pTooltip, IGraphics::CORNER_ALL, EditorFontSizes::MENU, TEXTALIGN_MC);
		if(m_Dialog != DIALOG_NONE || (!Clicked && !(CanSwitch && !Selected && Ui()->MouseHovered(&Button))))
			continue;

		const CUIRect &Screen = *Ui()->Screen();
		const float Inset = CUi::PopupMenuContentInset();
		const float Y = Button.y + Button.h;
		const float Width = std::min(Menu.m_ContentWidth + Inset, Screen.w);
		const float Height = std::min(Menu.m_ContentHeight + Inset, Screen.y + Screen.h - Y);
		if(Width <= Inset || Height <= Inset)
			continue;

		Ui()->ClosePopupMenu(&m_MenubarPopupId, true, false);
		m_MenubarPopupScroll.Reset();
		m_pfnMenubarPopup = Menu.m_pfnPopup;
		m_MenubarPopupContentHeight = Menu.m_ContentHeight;
		auto Props = EditorWorkspace::PopupProperties();
		Props.m_Corners = IGraphics::CORNER_R | IGraphics::CORNER_B;
		Props.m_AutoReposition = false;
		Props.m_BlockUnderlyingScroll = true;
		Props.m_PressInsideGoesToContent = true;
		Ui()->DoPopupMenu(&m_MenubarPopupId, std::min(Button.x, Screen.x + Screen.w - Width), Y, Width, Height, this, PopupMenubar, Props);
	}

	CUIRect Help, Close;
	MenuBar.VSplitRight(UtilityButtonWidth, &MenuBar, &Close);
	MenuBar.VSplitRight(UtilityGap, &MenuBar, nullptr);
	MenuBar.VSplitRight(UtilityButtonWidth, &MenuBar, &Help);

	static int s_HelpButton = 0;
	if(DoButton_Editor(&s_HelpButton, "?", 0, &Help, BUTTONFLAG_LEFT, m_QuickActionWorkspaceGuide.Description()))
	{
		m_QuickActionWorkspaceGuide.Call();
	}

	static int s_CloseButton = 0;
	if(DoButton_Editor(&s_CloseButton, "×", 0, &Close, BUTTONFLAG_LEFT | BUTTONFLAG_CURRENT_HIT, Localize("[Escape] Exit from the editor.", "Editor")))
	{
		OnClose();
		g_Config.m_ClEditor = 0;
	}
}

void CEditor::ShowHelp()
{
	const char *pLink = Localize("https://wiki.ddnet.org/wiki/Mapping", "Editor");
	if(!Client()->ViewLink(pLink))
	{
		ShowFileDialogError(Localize("Failed to open the link '%s' in the default web browser.", "Editor"), pLink);
	}
}

void CEditor::Render()
{
	// basic start
	Graphics()->Clear(0.0f, 0.0f, 0.0f);
	CUIRect View = *Ui()->Screen();
	Ui()->MapScreen();
	m_CursorType = CURSOR_NORMAL;

	float Width = View.w;
	float Height = View.h;

	// reset tip
	str_copy(m_aTooltip, "");

	// render checker
	RenderBackground(View, m_CheckerTexture, 24.0f, 0.35f);
	View.Draw(EditorWorkspace::Style::CANVAS.WithAlpha(0.88f), IGraphics::CORNER_NONE, 0.0f);

	using namespace EditorWorkspace;
	m_ShowPicker = m_Mode == MODE_LAYERS &&
		       m_Dialog == DIALOG_NONE &&
		       CLineInput::GetActiveInput() == nullptr &&
		       Map()->m_vSelectedLayers.size() == 1 &&
		       Map()->SelectedLayer(0) != nullptr &&
		       (Map()->SelectedLayer(0)->m_Type == LAYERTYPE_TILES || Map()->SelectedLayer(0)->m_Type == LAYERTYPE_QUADS) &&
		       Input()->KeyIsPressed(KEY_P) && !Input()->ModifierIsPressed() && !Ui()->IsPopupOpen();

	HandleWorkspaceKeys();
	if(m_Mode == MODE_LAYERS)
		HandleStudioShortcuts();
	const bool ShowTools = m_Mode == MODE_LAYERS && Map()->SelectedLayerType(0, LAYERTYPE_TILES) != nullptr;
	if(m_Mode == MODE_LAYERS)
		m_Panels.OnTool(ShowTools && m_DrawingTools.OptionsHeight() > 0.0f ? (int)m_DrawingTools.Tool() : -1);

	const float ExtraHeight = !m_ShowPicker && m_ActiveExtraEditor != EXTRAEDITOR_NONE ? m_aExtraEditorSplits[(int)m_ActiveExtraEditor] : 0.0f;
	const SLayout Workspace = Layout(View, m_ToolBoxWidth, m_Panels.Page(), ExtraHeight);
	CUIRect MenuBar = Workspace.m_Menu;
	CUIRect ExtraEditor = Workspace.m_Extra;
	if(m_GuiActive)
		View = Workspace.m_View;

	m_Canvas = m_GuiActive && !m_ShowPicker && m_Mode == MODE_LAYERS ?
			   Canvas(View, m_Palette, ShowTools ? SPalette::NUM_TOOLS : 2, m_ShowNavigator, m_DrawingTools.HasSelection(this)) :
			   SCanvas{};
	const bool Wheel = Ui()->IsPopupOpen(&m_ToolWheelPopup);
	if(m_Mode == MODE_LAYERS)
		DoMapEditor(View);
	else if(!m_GuiActive)
	{
		if(m_Mode == MODE_IMAGES && Map()->SelectedImage())
			RenderSelectedImage(View);
		else
		{
			MapView()->RenderEditorMap();
			Ui()->MapScreen();
		}
	}

	if(!Wheel && m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr)
	{
		// handle undo/redo hotkeys
		if(Ui()->CheckActiveItem(nullptr))
		{
			if(Input()->KeyPress(KEY_Z) && Input()->ModifierIsPressed() && !Input()->ShiftIsPressed())
				ActiveHistory().Undo();
			if((Input()->KeyPress(KEY_Y) && Input()->ModifierIsPressed()) || (Input()->KeyPress(KEY_Z) && Input()->ModifierIsPressed() && Input()->ShiftIsPressed()))
				ActiveHistory().Redo();
		}

		// handle brush save/load hotkeys
		for(int i = KEY_1; i <= KEY_0; i++)
		{
			if(Input()->KeyPress(i) && !Ui()->IsPopupOpen() && (i != KEY_0 || Input()->AltIsPressed() || Input()->ModifierIsPressed()) && !(i == KEY_3 && Input()->ShiftIsPressed()))
			{
				UseBrushSlot(i - KEY_1, Input()->ModifierIsPressed());
			}
		}
	}

	if(m_GuiActive)
	{
		Panel(this, Workspace.m_Status, true);
		if(Workspace.m_Zoom.w > 0.0f)
			Panel(this, CUIRect{0, Workspace.m_Status.y, Workspace.m_Status.x, Workspace.m_Status.h}, true);
		if(Workspace.m_Page != EPanel::CLOSED)
		{
			Panel(this, Workspace.m_Tree);
			Panel(this, Workspace.m_Tabs, true);
			CUIRect{Workspace.m_Tree.x, Workspace.m_Tree.y, 0.65f, Workspace.m_Tree.h}.Draw(Style::EDGE, IGraphics::CORNER_NONE, 0);
		}
		const CUIRect Toolbar = RenderWorkspaceHeader(MenuBar);
		if(Workspace.m_Page == m_Panels.Page())
			RenderWorkspaceToolbar(Workspace, Toolbar);
	}
	else
	{
		// 隐藏界面仍处理地图标签和工具条快捷键，控件全部放在可视区以外。
		const SCommands Hidden{};
		DoMapTabs(Hidden.m_Top);
		if(m_Mode == MODE_LAYERS)
			DoToolbarLayers(Hidden);
	}

	if(!Wheel && m_Dialog == DIALOG_NONE)
	{
		const bool ModPressed = Input()->ModifierIsPressed();
		const bool ShiftPressed = Input()->ShiftIsPressed();
		const bool AltPressed = Input()->AltIsPressed();

		if(CLineInput::GetActiveInput() == nullptr)
		{
			// ctrl+a to append map
			if(Input()->KeyPress(KEY_A) && ModPressed)
			{
				m_FileBrowser.ShowFileDialog(IStorage::TYPE_ALL, CFileBrowser::EFileType::MAP, Localize("Append map", "Editor"), Localize("Append", "Editor"), "maps", "", CallbackAppendMap, this);
			}
		}

		// ctrl+n to create new map
		if(Input()->KeyPress(KEY_N) && ModPressed)
		{
			AddDefaultMap();
			Reset(false);
		}
		// ctrl+o or ctrl+l to open
		if((Input()->KeyPress(KEY_O) || Input()->KeyPress(KEY_L)) && ModPressed)
		{
			if(ShiftPressed)
			{
				if(!m_QuickActionLoadCurrentMap.Disabled())
				{
					m_QuickActionLoadCurrentMap.Call();
				}
			}
			else
			{
				OpenMapDialog();
			}
		}

		// ctrl+shift+alt+s to save copy
		if(Input()->KeyPress(KEY_S) && ModPressed && ShiftPressed && AltPressed)
		{
			char aDefaultName[IO_MAX_PATH_LENGTH];
			fs_split_file_extension(fs_filename(Map()->m_aFilename), aDefaultName, sizeof(aDefaultName));
			m_FileBrowser.ShowFileDialog(IStorage::TYPE_SAVE, CFileBrowser::EFileType::MAP, Localize("Save map", "Editor"), Localize("Save copy", "Editor"), "maps", aDefaultName, CallbackSaveCopyMap, this);
		}
		// ctrl+shift+s to save as
		else if(Input()->KeyPress(KEY_S) && ModPressed && ShiftPressed)
		{
			m_QuickActionSaveAs.Call();
		}
		// ctrl+s to save
		else if(Input()->KeyPress(KEY_S) && ModPressed)
		{
			SaveCurrentMap();
		}
	}

	if(m_GuiActive && Workspace.m_Page != EPanel::CLOSED)
	{
		const CUIRect &Tree = Workspace.m_Tree;
		CUIRect DragBar{Tree.x, Tree.y, GAP, Tree.h};
		DoEditorDragBar(Tree, &DragBar, EDragSide::SIDE_LEFT, &m_ToolBoxWidth, Workspace.m_MinTree, Workspace.m_MaxTree);
		if(Workspace.m_Page == m_Panels.Page())
			RenderWorkspaceSidebar(Workspace);
	}

	// 编辑器不经过 GameClient 的背景层边界：在地图与工具栏画完后、
	// 菜单/弹窗之前冻结本帧背景，让二级菜单的玻璃模糊有可用的模糊源。
	if(!Ui()->BackgroundFrameBegun())
		Ui()->BeginBackgroundFrame();

	Ui()->MapScreen();

	CUIRect TooltipRect;
	if(m_GuiActive)
	{
		RenderMenubar(MenuBar);
		if(!m_ShowPicker)
		{
			if(m_ActiveExtraEditor != EXTRAEDITOR_NONE)
			{
				Panel(this, ExtraEditor, true);
				ExtraEditor.HMargin(2.0f, &ExtraEditor);
				ExtraEditor.VSplitRight(2.0f, &ExtraEditor, nullptr);
			}

			static bool s_ShowServerSettingsEditorLast = false;
			if(m_ActiveExtraEditor == EXTRAEDITOR_ENVELOPES)
			{
				m_EnvelopeEditor.Render(ExtraEditor);
			}
			else if(m_ActiveExtraEditor == EXTRAEDITOR_SERVER_SETTINGS)
			{
				RenderServerSettingsEditor(ExtraEditor, s_ShowServerSettingsEditorLast);
			}
			else if(m_ActiveExtraEditor == EXTRAEDITOR_HISTORY)
			{
				RenderEditorHistory(ExtraEditor);
			}
			s_ShowServerSettingsEditorLast = m_ActiveExtraEditor == EXTRAEDITOR_SERVER_SETTINGS;
		}
		RenderStatusbar(Workspace.m_Status, &TooltipRect);
	}

	RenderPressedKeys(View);
	RenderSavingIndicator(View);

	if(m_Dialog == DIALOG_MAPSETTINGS_ERROR)
	{
		static int s_NullUiTarget = 0;
		Ui()->SetHotItem(&s_NullUiTarget);
		RenderMapSettingsErrorDialog();
	}

	if(m_PopupEventActivated)
	{
		static SPopupMenuId s_PopupEventId;
		constexpr float PopupWidth = 400.0f;
		constexpr float PopupHeight = 150.0f;
		Ui()->DoPopupMenu(&s_PopupEventId, Width / 2.0f - PopupWidth / 2.0f, Height / 2.0f - PopupHeight / 2.0f, PopupWidth, PopupHeight, this, PopupEvent, EditorWorkspace::PopupProperties());
		m_PopupEventActivated = false;
		m_PopupEventWasActivated = true;
	}

	if(m_Dialog == DIALOG_NONE && !CLineInput::GetActiveInput() && !Ui()->IsPopupOpen() && !Ui()->IsActiveItem(&m_Palette) && Ui()->MouseInside(&View) && !m_Canvas.Contains(Ui()->MousePos()))
	{
		if(Input()->KeyPress(KEY_KP_MINUS))
			MapView()->ChangeZoom(50.0f);
		if(Input()->KeyPress(KEY_KP_PLUS))
			MapView()->ChangeZoom(-50.0f);
		if(Input()->KeyPress(KEY_KP_MULTIPLY))
			MapView()->ResetZoom();

		const bool DrawingToolsWheelHandled = ShowTools && !m_ShowPicker && m_DrawingTools.HandleWheelInput(this, View);
		if(!DrawingToolsWheelHandled && (m_pBrush->IsEmpty() || !Input()->ShiftIsPressed()))
		{
			if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
				MapView()->ChangeZoom(20.0f);
			if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
				MapView()->ChangeZoom(-20.0f);
		}
		if(!DrawingToolsWheelHandled && !m_pBrush->IsEmpty())
		{
			// 官方 12084：switch / tune 图层也支持同样的滚轮与 Ctrl+F，提示按图层类型区分
			bool HasTileAdjustLayer = false;
			bool HasSpeedupLayer = false;
			for(const auto &pLayer : m_pBrush->m_vpLayers)
			{
				if(pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				const std::shared_ptr<CLayerTiles> pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
				HasTileAdjustLayer |= pTiles->m_HasTele || pTiles->m_HasSwitch || pTiles->m_HasTune;
				HasSpeedupLayer |= pTiles->m_HasSpeedup;
			}
			if(HasTileAdjustLayer)
			{
				str_copy(m_aTooltip, Localize("Use Shift+Mouse wheel up/down to adjust the tile numbers. Use Ctrl+F to change all tile numbers to the first unused number.", "Editor"));
			}
			else if(HasSpeedupLayer)
			{
				str_copy(m_aTooltip, Localize("Use Shift+Mouse wheel up/down to adjust the angle.", "Editor"));
			}

			if(Input()->ShiftIsPressed())
			{
				const int AdjustModifiers = Input()->ModifierIsPressed() ? (Input()->AltIsPressed() ? 2 : 1) : 0;
				if(Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN))
					AdjustBrushSpecialTiles(false, AdjustModifiers, -1);
				if(Input()->KeyPress(KEY_MOUSE_WHEEL_UP))
					AdjustBrushSpecialTiles(false, AdjustModifiers, 1);
			}

			// Use ctrl+f to replace number in brush with next free
			if(Input()->ModifierIsPressed() && Input()->KeyPress(KEY_F))
				AdjustBrushSpecialTiles(true, 0, 0);
		}
	}

	m_FileBrowser.Render();
	m_Prompt.Render();
	m_FontTyper.Render();

	MapView()->UpdateZoom();

	// Cancel color pipette with escape before closing popup menus with escape
	if(m_ColorPipetteActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		m_ColorPipetteActive = false;
	}

	{
		// 轮盘只绘制圆形区域，避免透明的弹窗四角也模糊画布。
		const CUiScopedGaussianBlurSuppression NoWheelBlur(Ui(), Ui()->IsPopupOpen(&m_ToolWheelPopup));
		Ui()->RenderPopupMenus();
	}
	FreeDynamicPopupMenus();
	// 先让弹窗栈移除轮盘，再执行命令，防止新开的自动贴图窗口随父弹窗一起关闭。
	if(CQuickAction *pAction = std::exchange(m_pWheelAction, nullptr); pAction && !pAction->Disabled())
		pAction->Call();

	UpdateColorPipette();

	if(m_Dialog == DIALOG_NONE && !m_PopupEventActivated && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		if(m_Mode == MODE_LAYERS && m_DrawingTools.CancelTool())
		{
			if(Ui()->IsActiveItem(&m_DrawingTools))
				Ui()->SetActiveItem(nullptr);
		}
		else if(m_Mode == MODE_LAYERS && !m_pBrush->IsEmpty())
			m_pBrush->Clear();
		else if(m_GuiActive && m_Panels.Open())
			SetWorkspacePage(EPanel::CLOSED);
		else
		{
			OnClose();
			g_Config.m_ClEditor = 0;
		}
	}

	// The tooltip can be set in popup menus so we have to render the tooltip after the popup menus.
	if(m_GuiActive)
		RenderTooltip(TooltipRect);

	Ui()->RenderBackButton();
	if(g_Config.m_ClEditor)
		Ui()->OnRenderTooltip();
	RenderMousePointer();
}

void CEditor::RenderPressedKeys(CUIRect View)
{
	if(!g_Config.m_EdShowkeys)
		return;

	Ui()->MapScreen();
	CTextCursor Cursor;
	Cursor.SetPosition(vec2(View.x + 10, View.y + View.h - 24 - 10));
	Cursor.m_FontSize = 24.0f;

	int NKeys = 0;
	for(int i = 0; i < KEY_LAST; i++)
	{
		if(Input()->KeyIsPressed(i))
		{
			if(NKeys)
				TextRender()->TextEx(&Cursor, " + ", -1);
			TextRender()->TextEx(&Cursor, Input()->KeyName(i), -1);
			NKeys++;
		}
	}
}

void CEditor::RenderSavingIndicator(CUIRect View)
{
	if(m_WriterFinishJobs.empty())
		return;

	const char *pText = Localize("Saving…", "Editor");
	const float FontSize = 24.0f;

	Ui()->MapScreen();
	CUIRect Label, Spinner;
	View.Margin(20.0f, &View);
	View.HSplitBottom(FontSize, nullptr, &View);
	View.VSplitRight(TextRender()->TextWidth(FontSize, pText) + 2.0f, &Spinner, &Label);
	Spinner.VSplitRight(Spinner.h, nullptr, &Spinner);
	Ui()->DoLabel(&Label, pText, FontSize, TEXTALIGN_MR);
	ui_widget::DrawProgressRing(Ui(), Spinner.Center(), Spinner.h * 0.5f);
}

void CEditor::FreeDynamicPopupMenus()
{
	auto Iterator = m_PopupMessageContexts.begin();
	while(Iterator != m_PopupMessageContexts.end())
	{
		if(!Ui()->IsPopupOpen(Iterator->second))
		{
			CUi::SMessagePopupContext *pContext = Iterator->second;
			Iterator = m_PopupMessageContexts.erase(Iterator);
			delete pContext;
		}
		else
		{
			++Iterator;
		}
	}
}

void CEditor::UpdateColorPipette()
{
	if(!m_ColorPipetteActive)
		return;

	static char s_PipetteScreenButton;
	if(Ui()->HotItem() == &s_PipetteScreenButton)
	{
		// Read color one pixel to the top and left as we would otherwise not read the correct
		// color due to the cursor sprite being rendered over the current mouse position.
		const int PixelX = std::clamp<int>(round_to_int((Ui()->MouseX() - 1.0f) / Ui()->Screen()->w * Graphics()->ScreenWidth()), 0, Graphics()->ScreenWidth() - 1);
		const int PixelY = std::clamp<int>(round_to_int((Ui()->MouseY() - 1.0f) / Ui()->Screen()->h * Graphics()->ScreenHeight()), 0, Graphics()->ScreenHeight() - 1);
		Graphics()->ReadPixel(ivec2(PixelX, PixelY), &m_PipetteColor);
	}

	// Simulate button overlaying the entire screen to intercept all clicks for color pipette.
	const int ButtonResult = DoButtonLogic(&s_PipetteScreenButton, 0, Ui()->Screen(), BUTTONFLAG_ALL, Localize("Left click to pick a color from the screen. Right click to cancel pipette mode.", "Editor"));
	// Don't handle clicks if we are panning, so the pipette stays active while panning.
	// Checking m_pContainerPanned alone is not enough, as this variable is reset when
	// panning ends before this function is called.
	if(m_pContainerPanned == nullptr && m_pContainerPannedLast == nullptr)
	{
		if(ButtonResult == 1)
		{
			char aClipboard[9];
			str_format(aClipboard, sizeof(aClipboard), "%08X", m_PipetteColor.PackAlphaLast());
			Input()->SetClipboardText(aClipboard);

			// Check if any of the saved colors is equal to the picked color and
			// bring it to the front of the list instead of adding a duplicate.
			int ShiftEnd = (int)std::size(m_aSavedColors) - 1;
			for(int i = 0; i < (int)std::size(m_aSavedColors); ++i)
			{
				if(m_aSavedColors[i].Pack() == m_PipetteColor.Pack())
				{
					ShiftEnd = i;
					break;
				}
			}
			for(int i = ShiftEnd; i > 0; --i)
			{
				m_aSavedColors[i] = m_aSavedColors[i - 1];
			}
			m_aSavedColors[0] = m_PipetteColor;
		}
		if(ButtonResult > 0)
		{
			m_ColorPipetteActive = false;
		}
	}
}

void CEditor::RenderMousePointer()
{
	if(!m_ShowMousePointer)
		return;

	if(m_MouseAxisLockState == EAxisLock::Horizontal)
	{
		m_CursorType = CURSOR_RESIZE_H;
	}
	else if(m_MouseAxisLockState == EAxisLock::Vertical)
	{
		m_CursorType = CURSOR_RESIZE_V;
	}

	constexpr float CursorSize = 16.0f;

	// Cursor
	Graphics()->WrapClamp();
	Graphics()->TextureSet(m_aCursorTextures[m_CursorType]);
	Graphics()->QuadsBegin();
	if(m_CursorType == CURSOR_RESIZE_V)
	{
		Graphics()->QuadsSetRotation(pi / 2.0f);
	}
	if(m_pUiGotContext == Ui()->HotItem())
	{
		Graphics()->SetColor(1.0f, 0.0f, 0.0f, 1.0f);
	}
	const float CursorOffset = m_CursorType == CURSOR_RESIZE_V || m_CursorType == CURSOR_RESIZE_H ? -CursorSize / 2.0f : 0.0f;
	IGraphics::CQuadItem QuadItem(Ui()->MouseX() + CursorOffset, Ui()->MouseY() + CursorOffset, CursorSize, CursorSize);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
	Graphics()->WrapNormal();

	// Pipette color
	if(m_ColorPipetteActive)
	{
		CUIRect PipetteRect = {Ui()->MouseX() + CursorSize, Ui()->MouseY() + CursorSize, 80.0f, 20.0f};
		if(PipetteRect.x + PipetteRect.w + 2.0f > Ui()->Screen()->w)
		{
			PipetteRect.x = Ui()->MouseX() - PipetteRect.w - CursorSize / 2.0f;
		}
		if(PipetteRect.y + PipetteRect.h + 2.0f > Ui()->Screen()->h)
		{
			PipetteRect.y = Ui()->MouseY() - PipetteRect.h - CursorSize / 2.0f;
		}
		PipetteRect.Draw(ColorRGBA(0.2f, 0.2f, 0.2f, 0.7f), IGraphics::CORNER_ALL, 3.0f);

		CUIRect Pipette, Label;
		PipetteRect.VSplitLeft(PipetteRect.h, &Pipette, &Label);
		Pipette.Margin(2.0f, &Pipette);
		Pipette.Draw(m_PipetteColor, IGraphics::CORNER_ALL, 3.0f);

		char aLabel[8];
		str_format(aLabel, sizeof(aLabel), "#%06X", m_PipetteColor.PackAlphaLast(false));
		Ui()->DoLabel(&Label, aLabel, 10.0f, TEXTALIGN_MC);
	}
}

void CEditor::RenderGameEntities(const std::shared_ptr<CLayerTiles> &pTiles)
{
	const CGameClient *pGameClient = (CGameClient *)Kernel()->RequestInterface<IGameClient>();
	const float TileSize = 32.f;

	for(int y = 0; y < pTiles->m_Height; y++)
	{
		for(int x = 0; x < pTiles->m_Width; x++)
		{
			const unsigned char Index = pTiles->m_pTiles[y * pTiles->m_Width + x].m_Index - ENTITY_OFFSET;
			if(!((Index >= ENTITY_FLAGSTAND_RED && Index <= ENTITY_WEAPON_LASER) ||
				   (Index >= ENTITY_ARMOR_SHOTGUN && Index <= ENTITY_ARMOR_LASER)))
				continue;

			const bool DDNetOrCustomEntities = std::find_if(std::begin(gs_apModEntitiesNames), std::end(gs_apModEntitiesNames),
								   [&](const char *pEntitiesName) { return str_comp_nocase(m_SelectEntitiesImage.c_str(), pEntitiesName) == 0 &&
													   str_comp_nocase(pEntitiesName, "ddnet") != 0; }) == std::end(gs_apModEntitiesNames);

			vec2 Pos(x * TileSize, y * TileSize);
			vec2 Scale;
			int VisualSize;

			if(Index == ENTITY_FLAGSTAND_RED)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpriteFlagRed);
				Scale = vec2(42, 84);
				VisualSize = 1;
				Pos.y -= (Scale.y / 2.f) * 0.75f;
			}
			else if(Index == ENTITY_FLAGSTAND_BLUE)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpriteFlagBlue);
				Scale = vec2(42, 84);
				VisualSize = 1;
				Pos.y -= (Scale.y / 2.f) * 0.75f;
			}
			else if(Index == ENTITY_ARMOR_1)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupArmor);
				Graphics()->GetSpriteScale(SPRITE_PICKUP_HEALTH, Scale.x, Scale.y);
				VisualSize = 64;
			}
			else if(Index == ENTITY_HEALTH_1)
			{
				if(DDNetOrCustomEntities)
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupFreeze);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_FREEZE, Scale.x, Scale.y);
				}
				else
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupHealth);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_HEALTH, Scale.x, Scale.y);
				}
				VisualSize = 64;
			}
			else if(Index == ENTITY_WEAPON_SHOTGUN)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_aSpritePickupWeapons[WEAPON_SHOTGUN]);
				Graphics()->GetSpriteScale(SPRITE_PICKUP_SHOTGUN, Scale.x, Scale.y);
				VisualSize = g_pData->m_Weapons.m_aId[WEAPON_SHOTGUN].m_VisualSize;
			}
			else if(Index == ENTITY_WEAPON_GRENADE)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_aSpritePickupWeapons[WEAPON_GRENADE]);
				Graphics()->GetSpriteScale(SPRITE_PICKUP_GRENADE, Scale.x, Scale.y);
				VisualSize = g_pData->m_Weapons.m_aId[WEAPON_GRENADE].m_VisualSize;
			}
			else if(Index == ENTITY_WEAPON_LASER)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_aSpritePickupWeapons[WEAPON_LASER]);
				Graphics()->GetSpriteScale(SPRITE_PICKUP_LASER, Scale.x, Scale.y);
				VisualSize = g_pData->m_Weapons.m_aId[WEAPON_LASER].m_VisualSize;
			}
			else if(Index == ENTITY_POWERUP_NINJA)
			{
				Graphics()->TextureSet(pGameClient->m_GameSkin.m_aSpritePickupWeapons[WEAPON_NINJA]);
				Graphics()->GetSpriteScale(SPRITE_PICKUP_NINJA, Scale.x, Scale.y);
				VisualSize = 128;
			}
			else if(DDNetOrCustomEntities)
			{
				if(Index == ENTITY_ARMOR_SHOTGUN)
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupArmorShotgun);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_SHOTGUN, Scale.x, Scale.y);
					VisualSize = 64;
				}
				else if(Index == ENTITY_ARMOR_GRENADE)
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupArmorGrenade);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_GRENADE, Scale.x, Scale.y);
					VisualSize = 64;
				}
				else if(Index == ENTITY_ARMOR_NINJA)
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupArmorNinja);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_NINJA, Scale.x, Scale.y);
					VisualSize = 64;
				}
				else if(Index == ENTITY_ARMOR_LASER)
				{
					Graphics()->TextureSet(pGameClient->m_GameSkin.m_SpritePickupArmorLaser);
					Graphics()->GetSpriteScale(SPRITE_PICKUP_ARMOR_LASER, Scale.x, Scale.y);
					VisualSize = 64;
				}
				else
				{
					continue;
				}
			}
			else
			{
				continue;
			}

			Graphics()->QuadsBegin();

			if(Index != ENTITY_FLAGSTAND_RED && Index != ENTITY_FLAGSTAND_BLUE)
			{
				const unsigned char Flags = pTiles->m_pTiles[y * pTiles->m_Width + x].m_Flags;

				if(Flags & TILEFLAG_XFLIP)
					Scale.x = -Scale.x;

				if(Flags & TILEFLAG_YFLIP)
					Scale.y = -Scale.y;

				if(Flags & TILEFLAG_ROTATE)
				{
					Graphics()->QuadsSetRotation(90.f * (pi / 180));

					if(Index == ENTITY_POWERUP_NINJA)
					{
						if(Flags & TILEFLAG_XFLIP)
							Pos.y += 10.0f;
						else
							Pos.y -= 10.0f;
					}
				}
				else
				{
					if(Index == ENTITY_POWERUP_NINJA)
					{
						if(Flags & TILEFLAG_XFLIP)
							Pos.x += 10.0f;
						else
							Pos.x -= 10.0f;
					}
				}
			}

			Scale *= VisualSize;
			Pos -= vec2((Scale.x - TileSize) / 2.f, (Scale.y - TileSize) / 2.f);
			Pos += direction(Client()->GlobalTime() * 2.0f + x + y) * 2.5f;

			IGraphics::CQuadItem Quad(Pos.x, Pos.y, Scale.x, Scale.y);
			Graphics()->QuadsDrawTL(&Quad, 1);
			Graphics()->QuadsEnd();
		}
	}
}

void CEditor::RenderSwitchEntities(const std::shared_ptr<CLayerTiles> &pTiles)
{
	const CGameClient *pGameClient = (CGameClient *)Kernel()->RequestInterface<IGameClient>();
	const float TileSize = 32.f;

	std::function<unsigned char(int, int, unsigned char &)> GetIndex;
	if(pTiles->m_HasSwitch)
	{
		CLayerSwitch *pSwitchLayer = ((CLayerSwitch *)(pTiles.get()));
		GetIndex = [pSwitchLayer](int y, int x, unsigned char &Number) -> unsigned char {
			if(x < 0 || y < 0 || x >= pSwitchLayer->m_Width || y >= pSwitchLayer->m_Height)
				return 0;
			Number = pSwitchLayer->m_pSwitchTile[y * pSwitchLayer->m_Width + x].m_Number;
			return pSwitchLayer->m_pSwitchTile[y * pSwitchLayer->m_Width + x].m_Type - ENTITY_OFFSET;
		};
	}
	else
	{
		GetIndex = [pTiles](int y, int x, unsigned char &Number) -> unsigned char {
			if(x < 0 || y < 0 || x >= pTiles->m_Width || y >= pTiles->m_Height)
				return 0;
			Number = 0;
			return pTiles->m_pTiles[y * pTiles->m_Width + x].m_Index - ENTITY_OFFSET;
		};
	}

	ivec2 aOffsets[] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};

	const ColorRGBA OuterColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClLaserDoorOutlineColor));
	const ColorRGBA InnerColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_ClLaserDoorInnerColor));
	const float TicksHead = Client()->GlobalTime() * Client()->GameTickSpeed();

	for(int y = 0; y < pTiles->m_Height; y++)
	{
		for(int x = 0; x < pTiles->m_Width; x++)
		{
			unsigned char Number = 0;
			const unsigned char Index = GetIndex(y, x, Number);

			if(Index == ENTITY_DOOR)
			{
				for(size_t i = 0; i < sizeof(aOffsets) / sizeof(ivec2); ++i)
				{
					unsigned char NumberDoorLength = 0;
					unsigned char IndexDoorLength = GetIndex(y + aOffsets[i].y, x + aOffsets[i].x, NumberDoorLength);
					if(IndexDoorLength >= ENTITY_LASER_SHORT && IndexDoorLength <= ENTITY_LASER_LONG)
					{
						float XOff = std::cos(i * pi / 4.0f);
						float YOff = std::sin(i * pi / 4.0f);
						int Length = (IndexDoorLength - ENTITY_LASER_SHORT + 1) * 3;
						vec2 Pos(x + 0.5f, y + 0.5f);
						vec2 To(x + XOff * Length + 0.5f, y + YOff * Length + 0.5f);
						pGameClient->m_Items.RenderLaser(To * TileSize, Pos * TileSize, OuterColor, InnerColor, 1.0f, TicksHead, (int)LASERTYPE_DOOR);
					}
				}
			}
		}
	}
}

void CEditor::Reset(bool CreateDefault)
{
	Ui()->ClosePopupMenus();
	m_DrawingTools.CancelDrawing();

	for(CEditorComponent &Component : m_vComponents)
		Component.OnReset();

	m_ToolbarPreviewSound = -1;

	if(CreateDefault && m_vpMaps.empty())
		AddDefaultMap();

	m_pContainerPanned = nullptr;
	m_pContainerPannedLast = nullptr;

	m_ActiveEnvelopePreview = EEnvelopePreview::NONE;
	m_QuadEnvelopePointOperation = EQuadEnvelopePointOperation::NONE;

	Map()->m_EnvelopeEvaluator.m_AnimateTime = 0;
	Map()->m_EnvelopeEvaluator.m_Animate = false;

	Ui()->ReleaseActiveTextInput(&m_LayerPanelState.m_Search);
	m_LayerPanelState.m_Search.Clear();
	m_LayerPanelState.Reset();
	m_pColorPickerPopupActiveId = nullptr;
	m_ColorPickerPopupContext.m_State = EEditState::NONE;
}

void CEditor::AddDefaultMap()
{
	std::unique_ptr<CEditorMap> pNewMap = std::make_unique<CEditorMap>(this);
	pNewMap->Clean();
	pNewMap->CreateDefault();
	m_vpMaps.push_back(std::move(pNewMap));
	m_SelectedMap = m_vpMaps.size() - 1;
	FitGameLayer();
	Map()->m_MapGridState.m_GridActive = true;
	m_MapTabsRevealSelected = true;
	m_EditorWasUsedBefore = true;
	UpdateMapDisplayNames();
}

int CEditor::GetTextureUsageFlag() const
{
	return Graphics()->TextureLoadFlags();
}

IGraphics::CTextureHandle CEditor::GetFrontTexture()
{
	if(!m_FrontTexture.IsValid())
		m_FrontTexture = Graphics()->LoadTexture("editor/front.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_FrontTexture;
}

IGraphics::CTextureHandle CEditor::GetTeleTexture()
{
	if(!m_TeleTexture.IsValid())
		m_TeleTexture = Graphics()->LoadTexture("editor/tele.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_TeleTexture;
}

IGraphics::CTextureHandle CEditor::GetSpeedupTexture()
{
	if(!m_SpeedupTexture.IsValid())
		m_SpeedupTexture = Graphics()->LoadTexture("editor/speedup.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_SpeedupTexture;
}

IGraphics::CTextureHandle CEditor::GetSwitchTexture()
{
	if(!m_SwitchTexture.IsValid())
		m_SwitchTexture = Graphics()->LoadTexture("editor/switch.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_SwitchTexture;
}

IGraphics::CTextureHandle CEditor::GetTuneTexture()
{
	if(!m_TuneTexture.IsValid())
		m_TuneTexture = Graphics()->LoadTexture("editor/tune.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_TuneTexture;
}

IGraphics::CTextureHandle CEditor::GetEntitiesTexture()
{
	if(!m_EntitiesTexture.IsValid())
		m_EntitiesTexture = Graphics()->LoadTexture("editor/entities/DDNet.png", IStorage::TYPE_ALL, GetTextureUsageFlag());
	return m_EntitiesTexture;
}

void CEditor::Init()
{
	m_pInput = Kernel()->RequestInterface<IInput>();
	m_pClient = Kernel()->RequestInterface<IClient>();
	m_pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	m_pConfig = m_pConfigManager->Values();
	m_pEngine = Kernel()->RequestInterface<IEngine>();
	m_pGraphics = Kernel()->RequestInterface<IGraphics>();
	m_pTextRender = Kernel()->RequestInterface<ITextRender>();
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pSound = Kernel()->RequestInterface<ISound>();
	m_UI.Init(Kernel());
	m_UI.InitTooltips();
	// 编辑器拥有独立 CUi，但图标资源与客户端共享，避免永远落入字体回退。
	str_copy(m_aCollabStatus, Localize("Not in a collaboration room", "Editor"));
	m_UI.SetPopupMenuClosedCallback([this]() {
		m_PopupEventWasActivated = false;
	});
	m_UI.SetDispatchInputCallback([this](const IInput::CEvent &Event) {
		OnInput(Event);
	});
	m_RenderMap.Init(m_pGraphics, m_pTextRender);

	m_vComponents.emplace_back(m_MapView);
	m_vComponents.emplace_back(m_MapSettingsBackend);
	m_vComponents.emplace_back(m_LayerSelector);
	m_vComponents.emplace_back(m_FileBrowser);
	m_vComponents.emplace_back(m_Prompt);
	m_vComponents.emplace_back(m_FontTyper);
	m_vComponents.emplace_back(m_EnvelopeEditor);
	m_vComponents.emplace_back(m_QuadKnife);
	for(CEditorComponent &Component : m_vComponents)
		Component.OnInit(this);

	m_CheckerTexture = Graphics()->LoadTexture("editor/checker.png", IStorage::TYPE_ALL);
	m_aCursorTextures[CURSOR_NORMAL] = Graphics()->LoadTexture("editor/cursor.png", IStorage::TYPE_ALL);
	m_aCursorTextures[CURSOR_RESIZE_H] = Graphics()->LoadTexture("editor/cursor_resize.png", IStorage::TYPE_ALL);
	m_aCursorTextures[CURSOR_RESIZE_V] = m_aCursorTextures[CURSOR_RESIZE_H];

	m_pToolsMap = std::make_unique<CEditorMap>(this);

	m_pTilesetPicker = std::make_shared<CLayerTiles>(m_pToolsMap.get(), 16, 16);
	m_pTilesetPicker->MakePalette();
	m_pTilesetPicker->m_Readonly = true;
	m_pTilesetPicker->m_RenderOverlays = false;

	m_pQuadsetPicker = std::make_shared<CLayerQuads>(m_pToolsMap.get());
	m_pQuadsetPicker->NewQuad(0, 0, 64, 64);
	m_pQuadsetPicker->m_Readonly = true;

	m_pBrush = std::make_shared<CLayerGroup>(m_pToolsMap.get());

	AddDefaultMap();
	Reset(false);
}

void CEditor::MouseAxisLock(vec2 &CursorRel)
{
	if(Input()->AltIsPressed())
	{
		// only lock with the paint brush and inside editor map area to avoid duplicate Alt behavior
		if(m_pBrush->IsEmpty() || Ui()->HotItem() != MapView())
			return;

		const vec2 CurrentWorldPos = MapView()->MouseWorldPos() / 32.0f;

		if(m_MouseAxisLockState == EAxisLock::Start)
		{
			m_MouseAxisInitialPos = CurrentWorldPos;
			m_MouseAxisLockState = EAxisLock::None;
			return; // delta would be 0, calculate it in next frame
		}

		const vec2 Delta = CurrentWorldPos - m_MouseAxisInitialPos;

		// lock to axis if moved mouse by 1 block
		if(m_MouseAxisLockState == EAxisLock::None && (std::abs(Delta.x) > 1.0f || std::abs(Delta.y) > 1.0f))
		{
			m_MouseAxisLockState = (std::abs(Delta.x) > std::abs(Delta.y)) ? EAxisLock::Horizontal : EAxisLock::Vertical;
		}

		if(m_MouseAxisLockState == EAxisLock::Horizontal)
		{
			CursorRel.y = 0;
		}
		else if(m_MouseAxisLockState == EAxisLock::Vertical)
		{
			CursorRel.x = 0;
		}
	}
	else
	{
		m_MouseAxisLockState = EAxisLock::Start;
	}
}

void CEditor::HandleAutosave()
{
	const float Time = Client()->GlobalTime();
	const float LastAutosaveUpdateTime = m_LastAutosaveUpdateTime;
	m_LastAutosaveUpdateTime = Time;

	if(g_Config.m_EdAutosaveInterval == 0)
		return; // autosave disabled
	// Add time to autosave timer if the editor was disabled for more than 10 seconds,
	// to prevent autosave from immediately activating when the editor is activated
	// after being deactivated for some time.
	if(LastAutosaveUpdateTime >= 0.0f && Time - LastAutosaveUpdateTime > 10.0f)
	{
		for(const auto &pMap : m_vpMaps)
			pMap->m_LastSaveTime += Time - LastAutosaveUpdateTime;
	}

	// Check if autosave timer has expired.
	const auto &&ErrorHandler = [this](const char *pErrorMessage) {
		ShowFileDialogError("%s", pErrorMessage);
		log_error("editor/autosave", "%s", pErrorMessage);
	};
	for(const auto &pMap : m_vpMaps)
	{
		if(!pMap->m_ModifiedAuto || pMap->m_LastModifiedTime < 0.0f)
			continue;
		if(pMap->m_LastSaveTime >= Time || Time - pMap->m_LastSaveTime < 60 * g_Config.m_EdAutosaveInterval)
			continue;
		if(Time - pMap->m_LastModifiedTime < 5.0f && Time - pMap->m_LastSaveTime < 60 * (g_Config.m_EdAutosaveInterval + 1))
			continue;
		pMap->PerformAutosave(ErrorHandler);
	}
}

void CEditor::HandleWriterFinishJobs()
{
	if(m_WriterFinishJobs.empty())
		return;

	std::shared_ptr<CDataFileWriterFinishJob> pJob = m_WriterFinishJobs.front();
	if(!pJob->Done())
		return;
	m_WriterFinishJobs.pop_front();
	const bool CollabSnapshotJob = m_CollabSnapshotSavePending && m_pCollabSnapshotJob == pJob && pJob->Map() == m_pCollabMap && IsCollabMapValid();

	const char *pErrorMessage = pJob->ErrorMessage();
	auto MapIt = std::find_if(m_vpMaps.begin(), m_vpMaps.end(), [&](const std::unique_ptr<CEditorMap> &pMap) {
		return pMap.get() == pJob->Map();
	});
	if(pErrorMessage[0] != '\0')
	{
		if(CollabSnapshotJob)
		{
			m_CollabSnapshotSavePending = false;
			m_pCollabSnapshotJob.reset();
			SetCollabStatus(Localizable("Sync failed: map snapshot save failed", "Editor"));
		}
		if(MapIt != m_vpMaps.end())
		{
			(*MapIt)->m_CloseOnSave = false;
			if(!CollabSnapshotJob)
			{
				if(str_comp_nocase((*MapIt)->m_aFilename, pJob->RealFilename()) == 0)
					(*MapIt)->m_Modified = true;
				(*MapIt)->m_ModifiedAuto = true;
			}
		}
		ShowFileDialogError("%s", pErrorMessage);
		log_error("editor/save", "%s", pErrorMessage);
		return;
	}

	if(MapIt != m_vpMaps.end() && (*MapIt)->m_CloseOnSave)
	{
		// CEditorMap::OnModify clears this flag if the map is edited while saving.
		dbg_assert(!(*MapIt)->m_Modified, "Map to be closed was modified during saving");
		CloseMap(MapIt - m_vpMaps.begin(), false);
	}

	if(CollabSnapshotJob)
	{
		m_CollabSnapshotSavePending = false;
		m_pCollabSnapshotJob.reset();
		if(m_pCollabMap == nullptr)
			return;
		const bool MapUnchangedSinceSnapshot = m_pCollabMap->m_LastModifiedTime == m_CollabPendingUploadedModifiedTime;
		if(m_CollabState == ECollabState::CONNECTED && IsCollabMapActive() && m_CollabJoinedTransport && MapUnchangedSinceSnapshot && m_CollabSnapshotRevision == m_CollabRevision)
			m_CollabSnapshotReady = true;
		return;
	}

	log_trace("editor/save", Localize("saving '%s' done", "Editor"), pJob->RealFilename());

	// send rcon.. if we can
	if(Client()->RconAuthed() && g_Config.m_EdAutoMapReload)
	{
		const CServerInfo &CurrentServerInfo = Client()->ServerInfo();

		if(Client()->ServerAddress() != nullptr && net_addr_is_local(Client()->ServerAddress()))
		{
			char aMapName[MAX_MAP_LENGTH];
			IStorage::StripPathAndExtension(pJob->RealFilename(), aMapName, sizeof(aMapName));
			if(!str_comp(aMapName, CurrentServerInfo.m_aMap))
				Client()->Rcon("hot_reload");
		}
	}
}

void CEditor::OnUpdate()
{
	CUIElementBase::Init(Ui()); // update static pointer because game and editor use separate UI

	if(!m_EditorWasUsedBefore)
	{
		m_EditorWasUsedBefore = true;
		Reset();
	}

	m_pContainerPannedLast = m_pContainerPanned;

	// handle mouse movement
	vec2 CursorRel = vec2(0.0f, 0.0f);
	IInput::ECursorType CursorType = Input()->CursorRelative(&CursorRel.x, &CursorRel.y);
	if(CursorType != IInput::CURSOR_NONE)
	{
		Ui()->ConvertMouseMove(&CursorRel.x, &CursorRel.y, CursorType);
		MouseAxisLock(CursorRel);
		Ui()->OnCursorMove(CursorRel.x, CursorRel.y);
	}

	// handle key presses
	Input()->ConsumeEvents([&](const IInput::CEvent &Event) {
		if(m_Dialog == DIALOG_NONE &&
			CLineInput::GetActiveInput() == nullptr &&
			Event.m_Key == KEY_F1)
		{
			if((Event.m_Flags & IInput::FLAG_PRESS) != 0 &&
				(Event.m_Flags & IInput::FLAG_REPEAT) == 0)
			{
				m_QuickActionShowHelp.Call();
			}
			return;
		}

		OnInput(Event);
	});

	MapView()->UpdateMouseWorld();
	LayerSelector()->UpdateHoveredTiles();
	Map()->UpdateDeferredImages();
	HandleAutosave();
	HandleWriterFinishJobs();
	UpdateCollab();

	for(CEditorComponent &Component : m_vComponents)
		Component.OnUpdate();
}

void CEditor::OnInput(const IInput::CEvent &Event)
{
	for(CEditorComponent &Component : m_vComponents)
	{
		// Events with flag `FLAG_RELEASE` must always be forwarded to all components so keys being
		// released can be handled in all components also after some components have been disabled.
		if(Component.OnInput(Event) && (Event.m_Flags & ~IInput::FLAG_RELEASE) != 0)
			return;
	}
	Ui()->OnInput(Event);
}

void CEditor::OnRender()
{
	CQmIconFrameColorClock::BeginFrame(static_cast<double>(time_get()) / static_cast<double>(time_freq()));
	Ui()->SetMouseSlow(false);

	// toggle gui
	if(m_Dialog == DIALOG_NONE && CLineInput::GetActiveInput() == nullptr && !Ui()->IsPopupOpen() && Ui()->CheckActiveItem(nullptr) && !Input()->ModifierIsPressed() && !Input()->ShiftIsPressed() && Input()->KeyPress(KEY_TAB))
		m_GuiActive = !m_GuiActive;

	if(Input()->KeyPress(KEY_F10))
		m_ShowMousePointer = false;

	if(Map()->m_EnvelopeEvaluator.m_Animate)
		Map()->m_EnvelopeEvaluator.m_AnimateTime = Client()->GlobalTime() - Map()->m_EnvelopeEvaluator.m_AnimateStart;

	m_pUiGotContext = nullptr;
	Ui()->StartCheck();

	Ui()->Update();

	Ui()->DoBackButton();

	Render();
	UpdateEntityBgExport();

	MapView()->ResetMouseDeltaWorld();

	if(Input()->KeyPress(KEY_F10))
	{
		Graphics()->TakeScreenshot(nullptr);
		m_ShowMousePointer = true;
	}

	if(g_Config.m_Debug)
		Ui()->DebugRender(2.0f, Ui()->Screen()->h - 27.0f);

	Ui()->FinishCheck();
	Ui()->ClearHotkeys();
	Input()->Clear();

	CLineInput::ValidateActiveInputRenderedThisFrame();

#if defined(CONF_DEBUG)
	Map()->CheckIntegrity();
#endif
}

void CEditor::OnActivate()
{
	Ui()->ResetPointerInputForHandoff();
	Ui()->ClosePopupMenus(false);
	ResetMentions();
	ResetIngameMoved();
	if(m_CollabState == ECollabState::CONNECTED)
		SetCollabStatus(Localizable("Room %s is in sync (%d/%d people)", "Editor"), m_aCollabRoomCode, m_CollabMemberCount, m_CollabMaxMembers);
	else if(m_CollabState == ECollabState::DISCONNECTED)
		SetCollabStatus(Localizable("Not in a collaboration room", "Editor"));
}

void CEditor::OnWindowResize()
{
	if(Ui()->IsPopupOpen(&m_ToolWheelPopup))
		Ui()->ClosePopupMenu(&m_ToolWheelPopup);
	Ui()->OnWindowResize();
}

void CEditor::OnClose()
{
	MapView()->TileBuffer().Clear();
	Ui()->OnReset();
	if(auto *pGameClient = static_cast<CGameClient *>(Kernel()->RequestInterface<IGameClient>()))
		pGameClient->Ui()->ResetPointerInputForHandoff();

	m_pCollabRealtime.reset();
	m_CollabConnectedTick = 0;
	m_CollabJoinedTransport = false;
	m_ColorPipetteActive = false;
	m_DrawingTools.CancelDrawing();

	if(m_ToolbarPreviewSound >= 0 && Sound()->IsPlaying(m_ToolbarPreviewSound))
		Sound()->Pause(m_ToolbarPreviewSound);

	m_FileBrowser.OnEditorClose();
}

void CEditor::OnDialogClose()
{
	m_DrawingTools.CancelDrawing();
	m_Dialog = DIALOG_NONE;
	m_pCloseMapAfterSave = nullptr;
	m_FileBrowser.OnDialogClose();
}

void CEditor::LoadCurrentMap()
{
	// 从游戏载入时沿用当前镜头，直接打开文件才取全图。
	if(LoadMapTab(m_pClient->GetCurrentMapPath(), IStorage::TYPE_SAVE))
	{
		Map()->m_ValidSaveFilename = !str_startswith(m_pClient->GetCurrentMapPath(), "downloadedmaps/");
	}
	else if(LoadMapTab(m_pClient->GetCurrentMapPath(), IStorage::TYPE_ALL))
	{
		Map()->m_ValidSaveFilename = false;
	}
	else
	{
		return;
	}

	CGameClient *pGameClient = (CGameClient *)Kernel()->RequestInterface<IGameClient>();
	vec2 Center = pGameClient->m_Camera.m_Center;

	MapView()->SetWorldOffset(Center);
}

void CEditor::StartEntityBgExport(const char *pFilename)
{
	if(pFilename == nullptr || pFilename[0] == '\0' || EntityBgExportBusy())
		return;

	m_EntityBgExportOutputPath = pFilename;
	// 已保存且没有未落盘改动时直接复用原文件；否则先把当前地图写成临时
	// 快照，保证导出的就是编辑器里看到的内容。
	const bool UseSavedMap = Map()->m_aFilename[0] != '\0' && Map()->m_ValidSaveFilename &&
				 !Map()->m_Modified && !IsSaving(Map());
	if(UseSavedMap)
	{
		CreateEntityBgExportJob(Map()->m_aFilename, pFilename);
		return;
	}

	static constexpr const char *TEMP_MAP = "qmclient/cache/maps/previews/entity_bg/editor-export.map";
	if(!qm_storage::EnsureFolder(Storage(), "qmclient/cache/maps/previews/entity_bg"))
	{
		ShowFileDialogError(Localize("Failed to create the temporary map folder.", "Editor"));
		return;
	}
	Storage()->RemoveFile(TEMP_MAP, IStorage::TYPE_SAVE);
	if(!Save(TEMP_MAP))
	{
		ShowFileDialogError(Localize("Failed to save a temporary map for the entity background export.", "Editor"));
		return;
	}
	m_EntityBgExportTempMap = TEMP_MAP;
	m_EntityBgExportPreparing = true;
}

void CEditor::CreateEntityBgExportJob(const char *pMapPath, const char *pOutputPath)
{
	if(pMapPath == nullptr || pMapPath[0] == '\0' || pOutputPath == nullptr || pOutputPath[0] == '\0')
	{
		ShowFileDialogError(Localize("Failed to export the entity background image.", "Editor"));
		return;
	}
	CGameClient *pGameClient = (CGameClient *)Kernel()->RequestInterface<IGameClient>();
	if(pGameClient == nullptr)
	{
		ShowFileDialogError(Localize("Failed to export the entity background image.", "Editor"));
		return;
	}
	try
	{
		m_pEntityBgExportJob = std::make_unique<CQmEditorEntityBgExportJob>(pMapPath, pOutputPath,
			Storage(), Engine(), Graphics(), pGameClient, Ui(), m_ExportFullDesign ? RENDERTYPE_FULL_DESIGN : RENDERTYPE_BACKGROUND_FORCE);
	}
	catch(const std::bad_alloc &)
	{
		m_pEntityBgExportJob.reset();
		ShowFileDialogError(Localize("Failed to export the entity background image.", "Editor"));
	}
	catch(const std::length_error &)
	{
		m_pEntityBgExportJob.reset();
		ShowFileDialogError(Localize("Failed to export the entity background image.", "Editor"));
	}
}

void CEditor::UpdateEntityBgExport()
{
	if(m_EntityBgExportPreparing)
	{
		if(IsSaving(m_EntityBgExportTempMap.c_str()))
			return;
		if(m_EntityBgExportTempMap.empty() || !Storage()->FileExists(m_EntityBgExportTempMap.c_str(), IStorage::TYPE_SAVE))
		{
			m_EntityBgExportPreparing = false;
			m_EntityBgExportTempMap.clear();
			ShowFileDialogError(Localize("Failed to save a temporary map for the entity background export.", "Editor"));
			return;
		}
		m_EntityBgExportPreparing = false;
		CreateEntityBgExportJob(m_EntityBgExportTempMap.c_str(), m_EntityBgExportOutputPath.c_str());
	}
	if(m_pEntityBgExportJob == nullptr)
		return;
	if(!m_pEntityBgExportJob->Advance())
		return;

	const bool Failed = m_pEntityBgExportJob->Failed();
	char aOutputPath[IO_MAX_PATH_LENGTH];
	str_copy(aOutputPath, m_pEntityBgExportJob->OutputPath());
	m_pEntityBgExportJob.reset();

	if(!m_EntityBgExportTempMap.empty())
	{
		Storage()->RemoveFile(m_EntityBgExportTempMap.c_str(), IStorage::TYPE_SAVE);
		m_EntityBgExportTempMap.clear();
	}

	char aCompletePath[2 * IO_MAX_PATH_LENGTH];
	aCompletePath[0] = '\0';
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, aOutputPath, aCompletePath, sizeof(aCompletePath));
	if(aCompletePath[0] != '\0')
		str_copy(aOutputPath, aCompletePath);

	if(Failed)
		ShowFileDialogError(Localize("Failed to write PNG export."));
	else
		ShowMessage(Localize("Exported to %s"), aOutputPath);
}

bool CEditor::Save(const char *pFilename)
{
	// Check if file with this name is already being saved at the moment
	if(IsSaving(pFilename))
	{
		return false;
	}

	char aTempPath[2 * IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), pFilename);
	char aCompletePath[2 * IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, aTempPath, aCompletePath, sizeof(aCompletePath));
	if(str_length(aTempPath) >= IO_MAX_PATH_LENGTH || str_length(aCompletePath) >= IO_MAX_PATH_LENGTH)
	{
		ShowFileDialogError(Localize("The file path is too long.", "Editor"));
		return false;
	}

	const auto &&ErrorHandler = [this](const char *pErrorMessage) {
		ShowFileDialogError("%s", pErrorMessage);
		log_error("editor/save", "%s", pErrorMessage);
	};
	return Map()->Save(pFilename, ErrorHandler);
}

bool CEditor::HandleMapDrop(const char *pFilename, int StorageType)
{
	OnDialogClose();
	if(HasUnsavedData())
	{
		str_copy(m_aFilenamePendingLoad, pFilename);
		m_PopupEventType = CEditor::POPEVENT_LOADDROP;
		m_PopupEventActivated = true;
		return true;
	}
	else
	{
		return Load(pFilename, IStorage::TYPE_ALL_OR_ABSOLUTE);
	}
}

bool CEditor::Load(const char *pFilename, int StorageType)
{
	if(!LoadMapTab(pFilename, StorageType))
		return false;
	FitGameLayer();
	return true;
}

bool CEditor::LoadMapTab(const char *pFilename, int StorageType)
{
	std::vector<std::string> vLoadMessages;
	const auto ErrorHandler = [&](const char *pErrorMessage) {
		vLoadMessages.emplace_back(pErrorMessage);
	};

	std::unique_ptr<CEditorMap> pNewMap = std::make_unique<CEditorMap>(this);
	pNewMap->Clean();
	const bool Result = pNewMap->Load(pFilename, StorageType, ErrorHandler);
	if(Result)
	{
		Reset(false);
		pNewMap->SortImages();
		pNewMap->SelectGameLayer();
		m_vpMaps.push_back(std::move(pNewMap));
		m_SelectedMap = m_vpMaps.size() - 1;
		m_MapTabsRevealSelected = true;
		m_LayerPanelState.m_ScrollToSelectionNext = true;
		UpdateMapDisplayNames();

		for(CEditorComponent &Component : m_vComponents)
			Component.OnMapLoad();
	}

	for(const auto &Message : vLoadMessages)
	{
		ShowFileDialogError("%s", Message.c_str());
		log_error("editor/load", "%s", Message.c_str());
	}
	if(Result)
		log_info("editor/load", Localize("Loaded map '%s'", "Editor"), Map()->m_aFilename);
	return Result;
}

CEditorMap *CEditor::Map()
{
	dbg_assert(!m_vpMaps.empty() && m_SelectedMap < m_vpMaps.size(), "Invalid selected editor map");
	return m_vpMaps[m_SelectedMap].get();
}

const CEditorMap *CEditor::Map() const
{
	dbg_assert(!m_vpMaps.empty() && m_SelectedMap < m_vpMaps.size(), "Invalid selected editor map");
	return m_vpMaps[m_SelectedMap].get();
}

void CEditor::CloseMap(size_t Index, bool Confirm)
{
	if(Index >= m_vpMaps.size())
		return;
	if(IsSaving(m_vpMaps[Index].get()))
		return;

	if(Confirm && m_vpMaps[Index]->m_Modified)
	{
		m_SelectedMap = Index;
		m_MapTabsRevealSelected = true;
		Reset(false);
		m_PopupCloseMapIndex = Index;
		m_PopupEventType = POPEVENT_CLOSE_MAP;
		m_PopupEventActivated = true;
		return;
	}

	if(Index == m_SelectedMap)
		Reset(false);

	if(m_vpMaps[Index].get() == m_pCollabMap)
	{
		// 成员由服务端过期；旧请求和快照 job 不能指向随后新建的标签。
		ResetCollabSession();
		SetCollabStatus(Localizable("Not in a collaboration room", "Editor"));
	}
	if(m_vpMaps[Index].get() == m_pCloseMapAfterSave)
		m_pCloseMapAfterSave = nullptr;
	Ui()->ClosePopupMenu(&m_PopupMapTab);
	m_vpMaps.erase(m_vpMaps.begin() + Index);
	if(m_vpMaps.empty())
	{
		AddDefaultMap();
	}
	else
	{
		if(m_SelectedMap > Index)
			--m_SelectedMap;
		if(m_SelectedMap >= m_vpMaps.size())
			m_SelectedMap = m_vpMaps.size() - 1;
	}
	UpdateMapDisplayNames();
}

void CEditor::UpdateMapDisplayNames()
{
	std::unordered_map<std::string, int> Occurrences;
	for(const auto &pMap : m_vpMaps)
		Occurrences[pMap->m_aFilename]++;

	std::unordered_map<std::string, int> Counts;
	for(const auto &pMap : m_vpMaps)
	{
		if(pMap->m_aFilename[0] == '\0')
		{
			str_copy(pMap->m_aDisplayName, Localize("Unnamed", "Editor"));
			str_copy(pMap->m_aAutosaveName, "unnamed");
		}
		else
		{
			fs_split_file_extension(fs_filename(pMap->m_aFilename), pMap->m_aDisplayName, sizeof(pMap->m_aDisplayName));
			str_copy(pMap->m_aAutosaveName, pMap->m_aDisplayName);
		}

		if(Occurrences[pMap->m_aFilename] <= 1)
			continue;

		const int Count = ++Counts[pMap->m_aFilename];
		char aSuffix[16];
		str_format(aSuffix, sizeof(aSuffix), " (%d)", Count);
		str_append(pMap->m_aDisplayName, aSuffix);
		str_format(aSuffix, sizeof(aSuffix), "_%02d", Count);
		str_append(pMap->m_aAutosaveName, aSuffix);
	}
}

bool CEditor::IsSaving(const char *pFilename) const
{
	return std::any_of(m_WriterFinishJobs.begin(), m_WriterFinishJobs.end(), [pFilename](const std::shared_ptr<CDataFileWriterFinishJob> &pJob) {
		return EditorSavePathsEqual(pFilename, pJob->RealFilename());
	});
}

bool CEditor::IsSaving(const CEditorMap *pMap) const
{
	return std::any_of(m_WriterFinishJobs.begin(), m_WriterFinishJobs.end(), [pMap](const std::shared_ptr<CDataFileWriterFinishJob> &pJob) {
		return pJob->Map() == pMap;
	});
}

CEditorHistory &CEditor::ActiveHistory()
{
	if(m_ActiveExtraEditor == EXTRAEDITOR_SERVER_SETTINGS)
	{
		return Map()->m_ServerSettingsHistory;
	}
	else if(m_ActiveExtraEditor == EXTRAEDITOR_ENVELOPES)
	{
		return Map()->m_EnvelopeEditorHistory;
	}
	else
	{
		return Map()->m_EditorHistory;
	}
}

void CEditor::AdjustBrushSpecialTiles(bool UseNextFree, int AdjustModifiers, int AdjustValue)
{
	// Adjust m_Angle of speedup or m_Number field of tune, switch and tele tiles by `AdjustValue` if `UseNextFree` is false
	// If `AdjustValue` is 0 and `UseNextFree` is false, then update numbers of brush tiles to global values
	// If true, then use the next free number instead

	dbg_assert(AdjustValue == -1 || AdjustValue == 0 || AdjustValue == 1, "Invalid AdjustValue: %d", AdjustValue);
	auto &&AdjustNumber = [AdjustValue](auto &Number, int Min, int Max) {
		const int NumberInt = Number + AdjustValue; // Cast to int so this does not overflow unsigned char for some tiles
		if(NumberInt < Min)
		{
			Number = Max;
		}
		else if(NumberInt > Max)
		{
			Number = Min;
		}
		else
		{
			Number = NumberInt;
		}
	};

	for(auto &pLayer : m_pBrush->m_vpLayers)
	{
		if(pLayer->m_Type != LAYERTYPE_TILES)
			continue;

		std::shared_ptr<CLayerTiles> pLayerTiles = std::static_pointer_cast<CLayerTiles>(pLayer);

		if(pLayerTiles->m_HasTele && (!UseNextFree || Map()->m_pTeleLayer != nullptr))
		{
			const int NextFreeTeleNumber = UseNextFree ? Map()->m_pTeleLayer->FindNextFreeNumber(false) : 0;
			const int NextFreeCheckpointNumber = UseNextFree ? Map()->m_pTeleLayer->FindNextFreeNumber(true) : 0;
			std::shared_ptr<CLayerTele> pTeleLayer = std::static_pointer_cast<CLayerTele>(pLayer);
			for(int y = 0; y < pTeleLayer->m_Height; y++)
			{
				for(int x = 0; x < pTeleLayer->m_Width; x++)
				{
					int i = y * pTeleLayer->m_Width + x;
					if(!IsValidTeleTile(pTeleLayer->m_pTiles[i].m_Index) || (!UseNextFree && !pTeleLayer->m_pTeleTile[i].m_Number))
						continue;

					if(UseNextFree)
					{
						if(IsTeleTileCheckpoint(pTeleLayer->m_pTiles[i].m_Index))
							pTeleLayer->m_pTeleTile[i].m_Number = NextFreeCheckpointNumber;
						else if(IsTeleTileNumberUsedAny(pTeleLayer->m_pTiles[i].m_Index))
							pTeleLayer->m_pTeleTile[i].m_Number = NextFreeTeleNumber;
					}
					else if(AdjustValue == 0)
					{
						if(IsTeleTileCheckpoint(pTeleLayer->m_pTiles[i].m_Index))
							pTeleLayer->m_pTeleTile[i].m_Number = m_TeleCheckpointNumber;
						else if(IsTeleTileNumberUsedAny(pTeleLayer->m_pTiles[i].m_Index))
							pTeleLayer->m_pTeleTile[i].m_Number = m_TeleNumber;
					}
					else if(AdjustModifiers == 0)
					{
						AdjustNumber(pTeleLayer->m_pTeleTile[i].m_Number, 1, 255);
					}
				}
			}
		}
		else if(pLayerTiles->m_HasTune && (!UseNextFree || Map()->m_pTuneLayer != nullptr))
		{
			const int NextFreeNumber = UseNextFree ? Map()->m_pTuneLayer->FindNextFreeNumber() : 0;
			std::shared_ptr<CLayerTune> pTuneLayer = std::static_pointer_cast<CLayerTune>(pLayer);
			for(int y = 0; y < pTuneLayer->m_Height; y++)
			{
				for(int x = 0; x < pTuneLayer->m_Width; x++)
				{
					int i = y * pTuneLayer->m_Width + x;
					if(!IsValidTuneTile(pTuneLayer->m_pTiles[i].m_Index) || (!UseNextFree && !pTuneLayer->m_pTuneTile[i].m_Number))
						continue;

					if(UseNextFree)
					{
						pTuneLayer->m_pTuneTile[i].m_Number = NextFreeNumber;
					}
					else if(AdjustModifiers == 0)
					{
						AdjustNumber(pTuneLayer->m_pTuneTile[i].m_Number, 1, 255);
					}
				}
			}
		}
		else if(pLayerTiles->m_HasSwitch && (!UseNextFree || Map()->m_pSwitchLayer != nullptr))
		{
			const int NextFreeNumber = UseNextFree ? Map()->m_pSwitchLayer->FindNextFreeNumber() : 0;
			std::shared_ptr<CLayerSwitch> pSwitchLayer = std::static_pointer_cast<CLayerSwitch>(pLayer);
			for(int y = 0; y < pSwitchLayer->m_Height; y++)
			{
				for(int x = 0; x < pSwitchLayer->m_Width; x++)
				{
					int i = y * pSwitchLayer->m_Width + x;
					if(!IsValidSwitchTile(pSwitchLayer->m_pTiles[i].m_Index) || (!UseNextFree && !pSwitchLayer->m_pSwitchTile[i].m_Number))
						continue;

					if(UseNextFree)
					{
						pSwitchLayer->m_pSwitchTile[i].m_Number = NextFreeNumber;
					}
					else if(AdjustModifiers == 0)
					{
						AdjustNumber(pSwitchLayer->m_pSwitchTile[i].m_Number, 1, 255);
					}
					else if(AdjustModifiers == 1)
					{
						AdjustNumber(pSwitchLayer->m_pSwitchTile[i].m_Delay, 0, 255);
					}
				}
			}
		}
		else if(pLayerTiles->m_HasSpeedup && !UseNextFree)
		{
			std::shared_ptr<CLayerSpeedup> pSpeedupLayer = std::static_pointer_cast<CLayerSpeedup>(pLayer);
			for(int y = 0; y < pSpeedupLayer->m_Height; y++)
			{
				for(int x = 0; x < pSpeedupLayer->m_Width; x++)
				{
					int i = y * pSpeedupLayer->m_Width + x;
					if(!IsValidSpeedupTile(pSpeedupLayer->m_pTiles[i].m_Index))
						continue;

					if(AdjustValue == 0)
					{
						pSpeedupLayer->m_pSpeedupTile[i].m_Angle = m_SpeedupAngle;
						pSpeedupLayer->m_SpeedupAngle = m_SpeedupAngle;
					}
					else if(AdjustModifiers == 0)
					{
						AdjustNumber(pSpeedupLayer->m_pSpeedupTile[i].m_Angle, 0, 359);
					}
					else if(AdjustModifiers == 1)
					{
						AdjustNumber(pSpeedupLayer->m_pSpeedupTile[i].m_Force, 1, 255);
					}
					else if(AdjustModifiers == 2)
					{
						AdjustNumber(pSpeedupLayer->m_pSpeedupTile[i].m_MaxSpeed, 0, 255);
					}
				}
			}
		}
	}
}
IEditor *CreateEditor() { return new CEditor; }
