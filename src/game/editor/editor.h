/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_EDITOR_EDITOR_H
#define GAME_EDITOR_EDITOR_H

#include "drawing_tools.h"
#include "editor_history.h"
#include "editor_server_settings.h"
#include "editor_trackers.h"
#include "editor_ui.h"
#include "font_typer.h"
#include "layer_selector.h"
#include "map_view.h"
#include "quadart.h"
#include "smooth_value.h"

#include <base/bezier.h>

#include <engine/editor.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/datafile.h>
#include <engine/shared/jobs.h>
#include <engine/shared/localization.h>
#include <engine/shared/websocket_client.h>

#include <game/client/qm_ime_manager.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/editor/enums.h>
#include <game/editor/envelope_editor.h>
#include <game/editor/file_browser.h>
#include <game/editor/mapitems/envelope.h>
#include <game/editor/mapitems/layer.h>
#include <game/editor/mapitems/layer_front.h>
#include <game/editor/mapitems/layer_game.h>
#include <game/editor/mapitems/layer_group.h>
#include <game/editor/mapitems/layer_quads.h>
#include <game/editor/mapitems/layer_sounds.h>
#include <game/editor/mapitems/layer_speedup.h>
#include <game/editor/mapitems/layer_switch.h>
#include <game/editor/mapitems/layer_tele.h>
#include <game/editor/mapitems/layer_tiles.h>
#include <game/editor/mapitems/layer_tune.h>
#include <game/editor/mapitems/map.h>
#include <game/editor/prompt.h>
#include <game/editor/quick_action.h>
#include <game/localization.h>
#include <game/mapitems.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

template<typename T>
using FDropdownRenderCallback = std::function<void(const T &, char (&aOutput)[128], std::vector<STextColorSplit> &)>;

// CEditor SPECIFIC
enum
{
	MODE_LAYERS = 0,
	MODE_IMAGES,
	MODE_SOUNDS,

	NUM_MODES,
};

enum
{
	DIALOG_NONE = 0,
	DIALOG_FILE,
	DIALOG_MAPSETTINGS_ERROR,
	DIALOG_QUICK_PROMPT,

	// The font typer component sets m_Dialog
	// while it is active to make sure no other component
	// interprets the key presses
	DIALOG_PSEUDO_FONT_TYPER,
};

class CProperty
{
public:
	CProperty(const char *pName, int Value, int Type, int Min, int Max) :
		m_pName(pName), m_Value(Value), m_Type(Type), m_Min(Min), m_Max(Max) {}

	CProperty(std::nullptr_t) :
		m_pName(nullptr), m_Value(0), m_Type(0), m_Min(0), m_Max(0) {}

	const char *m_pName;
	int m_Value;
	int m_Type;
	int m_Min;
	int m_Max;
};

enum
{
	PROPTYPE_NULL = 0,
	PROPTYPE_BOOL,
	PROPTYPE_INT,
	PROPTYPE_ANGLE_SCROLL,
	PROPTYPE_COLOR,
	PROPTYPE_IMAGE,
	PROPTYPE_ENVELOPE,
	PROPTYPE_SHIFT,
	PROPTYPE_SOUND,
	PROPTYPE_AUTOMAPPER,
	PROPTYPE_AUTOMAPPER_REFERENCE,
};

class CQmEditorEntityBgExportJob;

class CEditor : public IEditor
{
	friend class CEditorDrawingTools;

	class IInput *m_pInput = nullptr;
	class IClient *m_pClient = nullptr;
	class IConfigManager *m_pConfigManager = nullptr;
	class CConfig *m_pConfig = nullptr;
	class IEngine *m_pEngine = nullptr;
	class IGraphics *m_pGraphics = nullptr;
	class ITextRender *m_pTextRender = nullptr;
	class ISound *m_pSound = nullptr;
	class IStorage *m_pStorage = nullptr;
	CRenderMap m_RenderMap;
	CUi m_UI;
	CQmEditorIme m_Ime;

	std::vector<std::reference_wrapper<CEditorComponent>> m_vComponents;
	CMapView m_MapView;
	CLayerSelector m_LayerSelector;
	CFileBrowser m_FileBrowser;
	CPrompt m_Prompt;
	CFontTyper m_FontTyper;
	CQuadKnife m_QuadKnife;

	bool m_EditorWasUsedBefore = false;

	IGraphics::CTextureHandle m_EntitiesTexture;

	IGraphics::CTextureHandle m_FrontTexture;
	IGraphics::CTextureHandle m_TeleTexture;
	IGraphics::CTextureHandle m_SpeedupTexture;
	IGraphics::CTextureHandle m_SwitchTexture;
	IGraphics::CTextureHandle m_TuneTexture;

	int GetTextureUsageFlag() const;

	enum EPreviewState
	{
		PREVIEW_UNLOADED,
		PREVIEW_LOADED,
		PREVIEW_ERROR,
	};

	std::shared_ptr<CLayerGroup> m_apSavedBrushes[10];
	static constexpr ColorRGBA ms_DefaultPropColor = ColorRGBA(1, 1, 1, 0.5f);

public:
	~CEditor() override;

	class IInput *Input() const { return m_pInput; }
	class IClient *Client() const { return m_pClient; }
	class IConfigManager *ConfigManager() const { return m_pConfigManager; }
	class CConfig *Config() const { return m_pConfig; }
	class IEngine *Engine() const { return m_pEngine; }
	class IGraphics *Graphics() const { return m_pGraphics; }
	class ISound *Sound() const { return m_pSound; }
	class ITextRender *TextRender() const { return m_pTextRender; }
	class IStorage *Storage() const { return m_pStorage; }
	CUi *Ui() { return &m_UI; }
	CRenderMap *RenderMap() { return &m_RenderMap; }

	CEditorMap *Map();
	const CEditorMap *Map() const;
	CMapSettingsBackend &MapSettingsBackend() { return m_MapSettingsBackend; }
	CMapView *MapView() { return &m_MapView; }
	const CMapView *MapView() const { return &m_MapView; }
	CQuadKnife *QuadKnife() { return &m_QuadKnife; }
	const CQuadKnife *QuadKnife() const { return &m_QuadKnife; }
	CLayerSelector *LayerSelector() { return &m_LayerSelector; }

	void FillGameTiles(EGameTileOp FillTile) const;
	bool CanFillGameTiles() const;
	void AddQuadOrSound();
	void AddGroup();
	void AddSoundLayer();
	void AddTileLayer();
	void AddQuadsLayer();
	void AddSwitchLayer();
	void AddFrontLayer();
	void AddTuneLayer();
	void AddSpeedupLayer();
	void AddTeleLayer();
	void DeleteSelectedLayer();
	void LayerSelectImage();
	bool IsNonGameTileLayerSelected() const;
	void MapDetails();
	void TestMapLocally();
	void GotoPosition();
#define REGISTER_QUICK_ACTION(name, text, callback, disabled, active, button_color, description) CQuickAction m_QuickAction##name;
#include <game/editor/quick_actions.h>
#undef REGISTER_QUICK_ACTION

	CEditor();

	void Init() override;
	void OnUpdate() override;
	void OnRender() override;
	void OnActivate() override;
	void OnWindowResize() override;
	void OnClose() override;
	void OnDialogClose();
	bool HasUnsavedData() const override;
	void UpdateMentions() override { m_Mentions++; }
	void ResetMentions() override { m_Mentions = 0; }
	void OnIngameMoved() override { m_IngameMoved = true; }
	void ResetIngameMoved() override { m_IngameMoved = false; }

	void HandleCursorMovement();
	void OnInput(const IInput::CEvent &Event);
	void MouseAxisLock(vec2 &CursorRel);
	vec2 m_MouseAxisInitialPos = vec2(0.0f, 0.0f);
	enum class EAxisLock
	{
		Start,
		None,
		Horizontal,
		Vertical
	} m_MouseAxisLockState = EAxisLock::Start;

	/**
	 * Global time when the autosave was last updated in the @link HandleAutosave @endlink function.
	 * This is used so that the autosave does not immediately activate when reopening the editor after
	 * a longer time of inactivity, as autosaves are only updated while the editor is open.
	 */
	float m_LastAutosaveUpdateTime = -1.0f;
	void HandleAutosave();
	void HandleWriterFinishJobs();
	bool IsSaving(const char *pFilename) const;
	bool IsSaving(const CEditorMap *pMap) const;
	void UpdateMapDisplayNames();

	enum class ECollabState
	{
		DISCONNECTED,
		CREATING,
		JOINING,
		CONNECTED,
		LEAVING,
	};
	struct SCollabRequest
	{
		CEditorMap *m_pMap = nullptr;
		int m_Id = 0;
		int m_Status = 0;
		int64_t m_Deadline = 0;
		bool m_Sent = false;
		bool m_Done = false;
		bool m_JoinTransport = false;
		std::string m_Body;
		std::string m_Response;
		bool Done() const { return m_Done; }
		bool Succeeded() const { return m_Done && m_Status != 0; }
		int StatusCode() const { return m_Status; }
		json_value *ResultJson() const;
		void Abort()
		{
			m_Done = true;
			m_Status = 0;
			m_Body.clear();
		}
	};
	std::unique_ptr<IQmWebSocketClient> m_pCollabRealtime;
	std::map<int, std::shared_ptr<SCollabRequest>> m_CollabRequests;
	int m_CollabNextRequestId = 1;
	int64_t m_CollabConnectedTick = 0;
	bool m_CollabJoinedTransport = false;
	CEditorMap *m_pCollabMap = nullptr;
	std::shared_ptr<CDataFileWriterFinishJob> m_pCollabSnapshotJob;
	std::unique_ptr<CQmEditorEntityBgExportJob> m_pEntityBgExportJob;
	// 未保存/已修改的地图先写临时快照，再交给渲染任务。
	std::string m_EntityBgExportTempMap;
	std::string m_EntityBgExportOutputPath;
	bool m_EntityBgExportPreparing = false;
	bool m_ExportFullDesign = false;
	bool m_CollabSnapshotReady = false;
	int m_CollabSnapshotRevision = 0;
	bool IsCollabMapValid() const;
	bool IsCollabMapActive() const;
	void ResetCollabSession();
	bool EnsureCollabRealtime();
	void UpdateCollabRealtime();
	ECollabState m_CollabState = ECollabState::DISCONNECTED;
	CLineInputBuffered<16> m_CollabRoomInput;
	std::shared_ptr<SCollabRequest> m_pCollabCreateTask;
	std::shared_ptr<SCollabRequest> m_pCollabJoinTask;
	std::shared_ptr<SCollabRequest> m_pCollabLeaveTask;
	std::shared_ptr<SCollabRequest> m_pCollabPushTask;
	std::shared_ptr<SCollabRequest> m_pCollabPullTask;
	std::shared_ptr<SCollabRequest> m_pCollabBroadcastTask;
	char m_aCollabClientId[64] = "";
	char m_aCollabRoomCode[16] = "";
	char m_aCollabStatus[160] = "Not in a collaboration room";
	int m_CollabRevision = 0;
	int m_CollabMemberCount = 0;
	int m_CollabMaxMembers = 4;
	int64_t m_CollabNextPushTime = 0;
	float m_CollabLastUploadedModifiedTime = -1.0f;
	float m_CollabPendingUploadedModifiedTime = -1.0f;
	bool m_CollabSnapshotSavePending = false;
	bool m_CollabApplyingRemoteSnapshot = false;
	void EnsureCollabClientId();
	[[gnu::format(printf, 2, 3)]] void SetCollabStatus(const char *pFormat, ...);
	void UpdateCollab();
	std::shared_ptr<SCollabRequest> MakeCollabJsonRequest(const char *pPath, const std::string &Body);
	void CreateCollabRoom();
	void JoinCollabRoom();
	void LeaveCollabRoom();
	void StartCollabSnapshotSave(bool Force = false);
	void UploadCollabSnapshot();
	void FinishCollabCreateJoin(std::shared_ptr<SCollabRequest> &pTask, bool Joining);
	void FinishCollabLeave();
	void FinishCollabPush();
	void FinishCollabPull();
	bool AcceptCollabJoinSnapshot(const char *pSnapshot, int Revision, bool Rejoining);
	bool ApplyCollabSnapshotBase64(const char *pMapBase64, int Revision, bool RemoteUpdate = false);
	bool LoadCollabSnapshot(const char *pFilename, int StorageType, bool FollowPlacement = false);

	// TODO: The name of the ShowFileDialogError function is not accurate anymore, this is used for generic error messages.
	//       Popups in UI should be shared_ptrs to make this even more generic.
	class CStringKeyComparator
	{
	public:
		bool operator()(const char *pLhs, const char *pRhs) const;
	};
	std::map<const char *, CUi::SMessagePopupContext *, CStringKeyComparator> m_PopupMessageContexts;
	[[gnu::format(printf, 2, 3)]] void ShowFileDialogError(const char *pFormat, ...);
	[[gnu::format(printf, 2, 3)]] void ShowMessage(const char *pFormat, ...);

	void Reset(bool CreateDefault = true);
	void AddDefaultMap();
	void CloseMap(size_t Index, bool Confirm);
	bool Save(const char *pFilename) override;
	bool Load(const char *pFilename, int StorageType) override;
	// 把当前地图（必要时先写临时快照）的实体层背景渲染成图片。
	void StartEntityBgExport(const char *pFilename);
	void UpdateEntityBgExport();
	bool EntityBgExportBusy() const { return m_pEntityBgExportJob != nullptr || m_EntityBgExportPreparing; }
	void CreateEntityBgExportJob(const char *pMapPath, const char *pOutputPath);
	bool HandleMapDrop(const char *pFilename, int StorageType) override;
	void LoadCurrentMap();
	void Render();

	void RenderPressedKeys(CUIRect View);
	void RenderSavingIndicator(CUIRect View);
	void FreeDynamicPopupMenus();
	void UpdateColorPipette();
	void RenderMousePointer();
	void RenderGameEntities(const std::shared_ptr<CLayerTiles> &pTiles);
	void RenderSwitchEntities(const std::shared_ptr<CLayerTiles> &pTiles);

	template<typename E>
	SEditResult<E> DoPropertiesWithState(CUIRect *pToolbox, CProperty *pProps, int *pIds, int *pNewVal, const std::vector<ColorRGBA> &vColors = {});
	int DoProperties(CUIRect *pToolbox, CProperty *pProps, int *pIds, int *pNewVal, const std::vector<ColorRGBA> &vColors = {});

	CUi::SColorPickerPopupContext m_ColorPickerPopupContext;
	CEditorColorPickerBinding m_ColorPickerBinding;
	void DoColorPickerButton(const void *pId, const CUIRect *pRect, ColorRGBA Color, const std::function<void(ColorRGBA Color)> &SetColor);

	int m_Mode;
	int m_Dialog;
	char m_aTooltip[256] = "";

	bool m_BrushColorEnabled;

	/**
	 * File which is pending to be loaded by @link POPEVENT_LOADDROP @endlink.
	 */
	char m_aFilenamePendingLoad[IO_MAX_PATH_LENGTH] = "";

	enum
	{
		POPEVENT_EXIT = 0,
		POPEVENT_LOAD,
		POPEVENT_LOADCURRENT,
		POPEVENT_LOADDROP,
		POPEVENT_NEW,
		POPEVENT_CLOSE_MAP,
		POPEVENT_LARGELAYER,
		POPEVENT_PREVENTUNUSEDTILES,
		POPEVENT_IMAGEDIV16,
		POPEVENT_IMAGE_MAX,
		POPEVENT_SOUND_MAX,
		POPEVENT_PLACE_BORDER_TILES,
		POPEVENT_TILEART_BIG_IMAGE,
		POPEVENT_TILEART_MANY_COLORS,
		POPEVENT_TILEART_TOO_MANY_COLORS,
		POPEVENT_QUADART_BIG_IMAGE,
		POPEVENT_REMOVE_USED_IMAGE,
		POPEVENT_REMOVE_USED_SOUND,
		POPEVENT_RESTART_SERVER,
		POPEVENT_RESTARTING_SERVER,
	};

	int m_PopupEventType;
	int m_PopupEventActivated;
	int m_PopupEventWasActivated;
	size_t m_PopupCloseMapIndex = 0;
	CEditorMap *m_pCloseMapAfterSave = nullptr;
	bool m_LargeLayerWasWarned;
	bool m_PreventUnusedTilesWasWarned;

	enum class EUnusedEntities
	{
		ALLOWED_IMPLICIT = -1,
		NOT_ALLOWED = 0,
		ALLOWED_EXPLICIT = 1,
	};
	EUnusedEntities m_AllowPlaceUnusedTiles;
	bool IsAllowPlaceUnusedTiles() const;

	bool m_BrushDrawDestructive;

	int m_Mentions = 0;
	bool m_IngameMoved = false;

	int m_ToolbarPreviewSound;

	std::vector<std::string> m_vSelectEntitiesFiles;
	std::string m_SelectEntitiesImage;

	// Zooming

	bool m_ShowMousePointer;
	bool m_GuiActive;

	const void *m_pContainerPanned;
	const void *m_pContainerPannedLast;

	enum EShowTile
	{
		SHOW_TILE_OFF,
		SHOW_TILE_DECIMAL,
		SHOW_TILE_HEXADECIMAL
	};
	EShowTile m_ShowTileInfo;

	enum EExtraEditor
	{
		EXTRAEDITOR_NONE = -1,
		EXTRAEDITOR_ENVELOPES,
		EXTRAEDITOR_SERVER_SETTINGS,
		EXTRAEDITOR_HISTORY,
		NUM_EXTRAEDITORS,
	};
	EExtraEditor m_ActiveExtraEditor = EXTRAEDITOR_NONE;
	float m_aExtraEditorSplits[NUM_EXTRAEDITORS] = {250.0f, 250.0f, 250.0f};
	float m_ToolBoxWidth = 100.0f;

	bool m_ShowEnvelopePreview = false;
	enum class EEnvelopePreview
	{
		NONE,
		SELECTED,
		ALL,
	};
	EEnvelopePreview m_ActiveEnvelopePreview = EEnvelopePreview::NONE;
	enum class EQuadEnvelopePointOperation
	{
		NONE = 0,
		MOVE,
		ROTATE,
	};
	EQuadEnvelopePointOperation m_QuadEnvelopePointOperation = EQuadEnvelopePointOperation::NONE;

	bool m_ShowPicker;

	// Color palette and pipette
	ColorRGBA m_aSavedColors[8];
	ColorRGBA m_PipetteColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	bool m_ColorPipetteActive = false;

	IGraphics::CTextureHandle m_CheckerTexture;

	enum ECursorType
	{
		CURSOR_NORMAL,
		CURSOR_RESIZE_V,
		CURSOR_RESIZE_H,
		NUM_CURSORS
	};
	IGraphics::CTextureHandle m_aCursorTextures[ECursorType::NUM_CURSORS];
	ECursorType m_CursorType;

	IGraphics::CTextureHandle GetEntitiesTexture();

	CEnvelopeEditor m_EnvelopeEditor;
	std::unique_ptr<CEditorMap> m_pToolsMap;
	std::shared_ptr<CLayerGroup> m_pBrush;
	std::shared_ptr<CLayerTiles> m_pTilesetPicker;
	std::shared_ptr<CLayerQuads> m_pQuadsetPicker;
	CEditorDrawingTools m_DrawingTools;

	const void *m_pUiGotContext = nullptr;

	std::deque<std::shared_ptr<CDataFileWriterFinishJob>> m_WriterFinishJobs;

	CMapSettingsBackend m_MapSettingsBackend;

	CImageInfo m_TileartImageInfo;
	char m_aTileartFilename[IO_MAX_PATH_LENGTH];
	void TileartCheckColors();

	CImageInfo m_QuadArtImageInfo;
	CQuadArtParameters m_QuadArtParameters;
	// editor_ui.cpp
	void UpdateTooltip(const void *pId, const CUIRect *pRect, const char *pToolTip);
	ColorRGBA GetButtonColor(const void *pId, int Checked);
	int DoButtonLogic(const void *pId, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip);
	int DoButton_Editor(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip);
	int DoButton_Env(const void *pId, const char *pText, int Checked, const CUIRect *pRect, const char *pToolTip, ColorRGBA Color, int Corners);
	int DoButton_Ex(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize = EditorFontSizes::MENU, int Align = TEXTALIGN_MC);
	int DoButton_FontIcon(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize = 10.0f);
	// 图集优先、字形回退（pFallbackIcon 为 FontIcons::FONT_ICON_* 字形）。
	int DoButton_QmIcon(const void *pId, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize = 10.0f);
	int DoButton_MenuItem(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags = BUTTONFLAG_LEFT, const char *pToolTip = nullptr, float FontSize = EditorFontSizes::MENU);
	int DoButton_DraggableEx(const void *pId, const char *pText, int Checked, const CUIRect *pRect, bool *pClicked, bool *pAbrupted, int Flags, const char *pToolTip = nullptr, int Corners = IGraphics::CORNER_ALL, float FontSize = 10.0f);
	bool DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners = IGraphics::CORNER_ALL, const char *pToolTip = nullptr, const std::vector<STextColorSplit> &vColorSplits = {});
	bool DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners = IGraphics::CORNER_ALL, const char *pToolTip = nullptr, const std::vector<STextColorSplit> &vColorSplits = {});
	SEditResult<int> UiDoValueSelector(const void *pId, CUIRect *pRect, const char *pLabel, int Current, int Min, int Max, int Step, float Scale, const char *pToolTip, bool IsDegree = false, bool IsHex = false, int Corners = IGraphics::CORNER_ALL, const ColorRGBA *pColor = nullptr, bool ShowValue = true);
	void RenderBackground(CUIRect View, IGraphics::CTextureHandle Texture, float Size, float Brightness) const;

	// editor_server_settings.cpp
	void DoMapSettingsEditBox(CMapSettingsBackend::CContext *pContext, const CUIRect *pRect, float FontSize, float DropdownMaxHeight, int Corners = IGraphics::CORNER_ALL, const char *pToolTip = nullptr);
	template<typename T>
	int DoEditBoxDropdown(SEditBoxDropdownContext *pDropdown, CLineInput *pLineInput, const CUIRect *pEditBoxRect, int x, float MaxHeight, bool AutoWidth, const std::vector<T> &vData, const FDropdownRenderCallback<T> &pfnMatchCallback);
	template<typename T>
	int RenderEditBoxDropdown(SEditBoxDropdownContext *pDropdown, CUIRect View, CLineInput *pLineInput, int x, float MaxHeight, bool AutoWidth, const std::vector<T> &vData, const FDropdownRenderCallback<T> &pfnMatchCallback);

	static CUi::EPopupMenuFunctionResult PopupMenuFile(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMenuTools(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMenuSettings(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupCollab(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMenubar(void *pContext, CUIRect View, bool Active);
	SPopupMenuId m_MenubarPopupId;
	CUi::FPopupMenuFunction m_pfnMenubarPopup = nullptr;
	float m_MenubarPopupContentHeight = 0.0f;
	CScrollRegion m_MenubarPopupScroll;
	class CPopupMapTab : public SPopupMenuId
	{
	public:
		CEditor *m_pEditor = nullptr;
		CEditorMap *m_pSelectedMap = nullptr;
		static CUi::EPopupMenuFunctionResult Render(void *pContext, CUIRect View, bool Active);

		// 标签菜单的四个动作同级，行高 / 行距 / 内边距共用同一组数值；
		// 面板高度直接由它们算出，最后一行不会再越出面板底边。
		static constexpr int NUM_ROWS = 4;
		static constexpr float ROW_HEIGHT = 12.0f;
		static constexpr float ROW_GAP = 6.0f;
		static constexpr float ROW_PADDING = 6.0f;
		static constexpr float PanelHeight()
		{
			return ROW_PADDING * 2.0f + NUM_ROWS * ROW_HEIGHT + (NUM_ROWS - 1) * ROW_GAP + CUi::PopupMenuContentInset();
		}

		const char m_CloseButtonId = 0;
		const char m_CopyNameButtonId = 0;
		const char m_CopyPathButtonId = 0;
		const char m_ShowFileButtonId = 0;
	};
	CPopupMapTab m_PopupMapTab;
	static CUi::EPopupMenuFunctionResult PopupGroup(void *pContext, CUIRect View, bool Active);
	struct SLayerPopupContext : public SPopupMenuId
	{
		CEditor *m_pEditor;
		std::vector<std::shared_ptr<CLayerTiles>> m_vpLayers;
		std::vector<int> m_vLayerIndices;
		CLayerTiles::SCommonPropState m_CommonPropState;
	};
	static CUi::EPopupMenuFunctionResult PopupLayer(void *pContext, CUIRect View, bool Active);
	class CQuadPopupContext : public SPopupMenuId
	{
	public:
		CEditor *m_pEditor;
		int m_SelectedQuadIndex;
		int m_Color;
	};
	CQuadPopupContext m_QuadPopupContext;
	static CUi::EPopupMenuFunctionResult PopupQuad(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSource(void *pContext, CUIRect View, bool Active);
	class CPointPopupContext : public SPopupMenuId
	{
	public:
		CEditor *m_pEditor;
		int m_SelectedQuadPoint;
		int m_QuadIndex;
		std::weak_ptr<CLayerQuads> m_pLayer;
		std::vector<int> m_vSelectedQuads;
		int m_SelectedQuadPoints;
		int m_aIds[(int)EQuadPointProp::NUM_PROPS] = {};

		bool MatchesSelection(const std::shared_ptr<CLayerQuads> &pLayer) const;
		void ApplyProperty(const std::shared_ptr<CLayerQuads> &pLayer, EQuadPointProp Prop, EEditState State, int OldVal, int NewVal);
	};
	CPointPopupContext m_PointPopupContext;
	void FinishPointColorEdit();
	static CUi::EPopupMenuFunctionResult PopupPoint(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupEnvPoint(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupEnvPointMulti(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupEnvPointCurveType(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupImage(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSound(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupMapInfo(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupEvent(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelectImage(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelectSound(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelectGametileOp(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelectAutomapperConfig(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSelectAutomapperReference(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupTele(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSpeedup(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupSwitch(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupTune(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupGoto(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupEntities(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupProofMode(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupAnimateSettings(void *pContext, CUIRect View, bool Active);
	int m_PopupEnvelopeSelectedPoint = -1;
	static CUi::EPopupMenuFunctionResult PopupEnvelopeCurvetype(void *pContext, CUIRect View, bool Active);
	static CUi::EPopupMenuFunctionResult PopupQuadArt(void *pContext, CUIRect View, bool Active);

	static bool CallbackOpenMap(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackAppendMap(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackSaveMap(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackSaveCopyMap(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackExportEntityBg(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackAddTileart(const char *pFilepath, int StorageType, void *pUser);
	static bool CallbackAddQuadArt(const char *pFilepath, int StorageType, void *pUser);
	static bool CallbackSaveImage(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackSaveSound(const char *pFilename, int StorageType, void *pUser);
	static bool CallbackCustomEntities(const char *pFilename, int StorageType, void *pUser);

	void PopupSelectImageInvoke(int Current, float x, float y);
	int PopupSelectImageResult();

	void PopupSelectGametileOpInvoke(float x, float y);
	int PopupSelectGameTileOpResult();

	void PopupSelectAutomapperConfigInvoke(int Current, float x, float y);
	int PopupSelectAutomapperConfigResult();

	void PopupSelectSoundInvoke(int Current, float x, float y);
	int PopupSelectSoundResult();

	void PopupSelectAutomapperReferenceInvoke(int Current, float x, float y);
	int PopupSelectAutomapperReferenceResult();

	void DoQuadEnvelopes(const CLayerQuads *pLayerQuads);
	void DoQuadEnvPoint(const CQuad *pQuad, CEnvelope *pEnvelope, int QuadIndex, int PointIndex);
	void DrawQuadPointHandles(const CQuad *pQuad, bool Selected);
	void DoQuadPointInteraction(int LayerIndex, const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int QuadIndex, int PointIndex);
	void UpdateHotQuadPoint(const CLayerQuads *pLayer, const std::vector<bool> &vQuadSelected);

	void DoSoundSource(int LayerIndex, CSoundSource *pSource, int Index);
	void UpdateHotSoundSource(const CLayerSounds *pLayer);

	enum class EAxis
	{
		AXIS_NONE = 0,
		AXIS_X,
		AXIS_Y
	};
	struct SAxisAlignedBoundingBox
	{
		enum
		{
			POINT_TL = 0,
			POINT_TR,
			POINT_BL,
			POINT_BR,
			POINT_CENTER,
			NUM_POINTS
		};
		CPoint m_aPoints[NUM_POINTS];
	};
	void DoMapEditor(CUIRect View);
	void DoToolbarLayers(CUIRect Toolbar);
	void DoToolbarImages(CUIRect Toolbar);
	void DoToolbarSounds(CUIRect Toolbar);
	void DrawQuadPivotHandle(const CQuad *pQuad, bool Selected);
	void DoQuadPivotInteraction(int LayerIndex, const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int Index);
	void PreparePointDrag(const CQuad *pQuad, int QuadIndex, int PointIndex);
	void DoPointDrag(CQuad *pQuad, int QuadIndex, int PointIndex, ivec2 Offset);
	EAxis GetDragAxis(ivec2 Offset) const;

	// Alignment methods
	// These methods take `OffsetX` and `OffsetY` because the calculations are made with the original positions
	// of the quad(s), before we started dragging. This allows us to edit `OffsetX` and `OffsetY` based on the previously
	// calculated alignments.
	struct SAlignmentInfo
	{
		CPoint m_AlignedPoint; // The "aligned" point, which we want to align/snap to
		union
		{
			// The current changing value when aligned to this point. When aligning to a point on the X axis, then the X value is changing because
			// we aligned the Y values (X axis aligned => Y values are the same, Y axis aligned => X values are the same).
			int m_X;
			int m_Y;
		};
		EAxis m_Axis; // The axis we are aligning on
		int m_PointIndex; // The point index we are aligning
		int m_Diff; // Store the difference

		SAlignmentInfo(CPoint AlignedPoint, int OriginalCoordinate, EAxis Axis, int PointIndex, int Diff) :
			m_AlignedPoint(AlignedPoint),
			m_Axis(Axis),
			m_PointIndex(PointIndex),
			m_Diff(Diff)
		{
			if(Axis == EAxis::AXIS_Y)
				m_Y = OriginalCoordinate;
			else
				m_X = OriginalCoordinate;
		}
	};
	void ComputePointAlignments(const std::shared_ptr<CLayerQuads> &pLayer, CQuad *pQuad, int QuadIndex, int PointIndex, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments, bool Append = false) const;
	void ComputePointsAlignments(const std::shared_ptr<CLayerQuads> &pLayer, bool Pivot, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments) const;
	void ComputeAABBAlignments(const std::shared_ptr<CLayerQuads> &pLayer, const SAxisAlignedBoundingBox &AABB, ivec2 Offset, std::vector<SAlignmentInfo> &vAlignments) const;

	struct SQuadDragGuides
	{
		EAxis m_Axis;
		CPoint m_Original;
		CPoint m_Current;
		ivec2 m_Offset;
		std::span<const SAlignmentInfo> m_Alignments;
		const SAxisAlignedBoundingBox *m_pBounds = nullptr;

		void Draw(IGraphics &Graphics, float Scale) const
		{
			if(m_Axis == EAxis::AXIS_NONE && m_Alignments.empty() && !m_pBounds)
				return;

			// 拖动交互发生在控制点绘制之前，辅助线不能借用稍后才开始的批次。
			Graphics.TextureClear();
			Graphics.QuadsBegin();
			Graphics.SetColor(1, 0, 0.1f, 1);
			if(m_Axis != EAxis::AXIS_NONE)
			{
				const vec2 Start(fx2f(m_Original.x), fx2f(m_Original.y));
				const vec2 End(fx2f(m_Current.x), fx2f(m_Current.y));
				IGraphics::CQuadItem aAxis[2];
				if(m_Axis == EAxis::AXIS_X)
					aAxis[0] = {(Start.x + End.x) * 0.5f, Start.y, End.x - Start.x, Scale};
				else
					aAxis[0] = {Start.x, (Start.y + End.y) * 0.5f, Scale, End.y - Start.y};
				aAxis[1] = {Start, vec2(5.0f * Scale, 5.0f * Scale)};
				Graphics.QuadsDraw(aAxis, std::size(aAxis));
			}
			for(const auto &Alignment : m_Alignments)
			{
				const CPoint &Start = Alignment.m_AlignedPoint;
				if(Alignment.m_Axis == EAxis::AXIS_X)
				{
					const IGraphics::CQuadItem Line(fx2f(Start.x), fx2f(Start.y), fx2f(Alignment.m_X + m_Offset.x - Start.x), Scale);
					Graphics.QuadsDrawTL(&Line, 1);
				}
				else if(Alignment.m_Axis == EAxis::AXIS_Y)
				{
					const IGraphics::CQuadItem Line(fx2f(Start.x), fx2f(Start.y), Scale, fx2f(Alignment.m_Y + m_Offset.y - Start.y));
					Graphics.QuadsDrawTL(&Line, 1);
				}
			}
			if(m_pBounds)
			{
				const auto Position = [&](int Index) {
					const CPoint Point = m_pBounds->m_aPoints[Index] + m_Offset;
					return vec2(fx2f(Point.x), fx2f(Point.y));
				};
				const vec2 TL = Position(SAxisAlignedBoundingBox::POINT_TL);
				const vec2 BR = Position(SAxisAlignedBoundingBox::POINT_BR);
				const IGraphics::CQuadItem aLines[] = {
					{TL.x, TL.y, BR.x - TL.x, Scale},
					{TL.x, TL.y, Scale, BR.y - TL.y},
					{BR.x, TL.y, Scale, BR.y - TL.y},
					{TL.x, BR.y, BR.x - TL.x, Scale},
				};
				Graphics.SetColor(1, 0, 1, 1);
				Graphics.QuadsDrawTL(aLines, std::size(aLines));
				IGraphics::CQuadItem Center(Position(SAxisAlignedBoundingBox::POINT_CENTER), vec2(5.0f * Scale, 5.0f * Scale));
				Graphics.QuadsDraw(&Center, 1);
			}
			Graphics.QuadsEnd();
		}
	};

	void DrawQuadDragGuides(CPoint Original, CPoint Current, ivec2 Offset, std::span<const SAlignmentInfo> Alignments, const SAxisAlignedBoundingBox *pBounds = nullptr) const;
	void QuadSelectionAABB(const std::shared_ptr<CLayerQuads> &pLayer, SAxisAlignedBoundingBox &OutAABB);
	void ApplyAlignments(const std::vector<SAlignmentInfo> &vAlignments, ivec2 &Offset);
	void ApplyAxisAlignment(ivec2 &Offset) const;

	bool ReplaceImage(const char *pFilename, int StorageType, bool CheckDuplicate);
	static bool ReplaceImageCallback(const char *pFilename, int StorageType, void *pUser);
	bool ReplaceSound(const char *pFilename, int StorageType, bool CheckDuplicate);
	static bool ReplaceSoundCallback(const char *pFilename, int StorageType, void *pUser);
	static bool AddImage(const char *pFilename, int StorageType, void *pUser);
	static bool AddSound(const char *pFilename, int StorageType, void *pUser);

	static bool IsVanillaImage(const char *pImage);

	enum class ELayerOperation
	{
		NONE,
		CLICK,
		LAYER_DRAG,
		GROUP_DRAG,
	};
	struct SLayerPanelState
	{
		CLineInputBuffered<96> m_Search;
		ELayerOperation m_Operation = ELayerOperation::NONE;
		ELayerOperation m_PreviousOperation = ELayerOperation::NONE;
		const void *m_pDraggedButton = nullptr;
		float m_InitialMouseY = 0.0f;
		float m_InitialCutHeight = 0.0f;
		bool m_ScrollToSelectionNext = false;
		SPopupMenuId m_PopupGroupId = {};
		SLayerPopupContext m_LayerPopupContext = {};

		void Reset();
	};
	SLayerPanelState m_LayerPanelState;

	void RenderLayers(CUIRect LayersBox);
	void RenderImagesList(CUIRect Toolbox);
	void RenderSelectedImage(CUIRect View) const;
	void RenderSounds(CUIRect Toolbox);
	void RenderModebar(CUIRect View);
	void RenderStatusbar(CUIRect View, CUIRect *pTooltipRect);
	void RenderTooltip(CUIRect TooltipRect);

	void RenderMapSettingsErrorDialog();
	void RenderServerSettingsEditor(CUIRect View, bool ShowServerSettingsEditorLast);
	static void MapSettingsDropdownRenderCallback(const SPossibleValueMatch &Match, char (&aOutput)[128], std::vector<STextColorSplit> &vColorSplits);

	void RenderEditorHistory(CUIRect View);

	enum class EDragSide // Which side is the drag bar on
	{
		SIDE_BOTTOM,
		SIDE_LEFT,
		SIDE_TOP,
		SIDE_RIGHT
	};
	void DoEditorDragBar(CUIRect View, CUIRect *pDragBar, EDragSide Side, float *pValue, float MinValue = 100.0f, float MaxValue = 400.0f);

	void RenderMenubar(CUIRect Menubar);
	void ShowHelp();
	void DoMapTabs(CUIRect MapTabs);

	void DoAudioPreview(CUIRect View, const void *pPlayPauseButtonId, const void *pStopButtonId, const void *pSeekBarId, int SampleId);

	// DDRace

	IGraphics::CTextureHandle GetFrontTexture();
	IGraphics::CTextureHandle GetTeleTexture();
	IGraphics::CTextureHandle GetSpeedupTexture();
	IGraphics::CTextureHandle GetSwitchTexture();
	IGraphics::CTextureHandle GetTuneTexture();

	unsigned char m_TeleNumber;
	unsigned char m_TeleCheckpointNumber;
	unsigned char m_ViewTeleNumber;

	unsigned char m_TuningNumber;
	unsigned char m_ViewTuning;

	unsigned char m_SpeedupForce;
	unsigned char m_SpeedupMaxSpeed;
	short m_SpeedupAngle;

	unsigned char m_SwitchNumber;
	unsigned char m_SwitchDelay;
	unsigned char m_ViewSwitch;

	// AdjustValue must be -1, 0 or 1
	void AdjustBrushSpecialTiles(bool UseNextFree, int AdjustModifiers, int AdjustValue);

private:
	std::vector<std::unique_ptr<CEditorMap>> m_vpMaps;
	size_t m_SelectedMap = 0;
	bool m_MapTabsRevealSelected = false;
	CScrollRegion m_MapTabsScrollRegion;

	CEditorHistory &ActiveHistory();

	std::map<int, CPoint[5]> m_QuadDragOriginalPoints;
};

#endif
