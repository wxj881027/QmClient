/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_EDITOR_MAPITEMS_MAP_H
#define GAME_EDITOR_MAPITEMS_MAP_H

#include <base/str.h>
#include <base/types.h>

#include <game/editor/editor_history.h>
#include <game/editor/editor_server_settings.h>
#include <game/editor/editor_trackers.h>
#include <game/editor/editor_ui.h>
#include <game/editor/envelope_editor.h>
#include <game/editor/font_typer.h>
#include <game/editor/map_grid.h>
#include <game/editor/map_view.h>
#include <game/editor/mapitems/envelope.h>
#include <game/editor/mapitems/envelope_evaluator.h>
#include <game/editor/mapitems/layer.h>
#include <game/editor/mapitems/save_job.h>
#include <game/editor/proof_mode.h>
#include <game/editor/quad_knife.h>
#include <game/editor/quadart.h>
#include <game/editor/references.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

class CEditor;
class CEditorMap;
class CEditorImage;
class CEditorSound;
class IStorage;
class CLayerFront;
class CLayerGroup;
class CLayerGame;
class CLayerImage;
class CLayerSound;
class CLayerSpeedup;
class CLayerSwitch;
class CLayerTele;
class CLayerTune;
class CQuad;
class IEditorEnvelopeReference;

using FErrorHandler = std::function<void(const char *pErrorMessage)>;

class CEditorMap
{
public:
	explicit CEditorMap(CEditor *pEditor);

	const CEditor *Editor() const { return m_pEditor; }
	CEditor *Editor() { return m_pEditor; }

	char m_aFilename[IO_MAX_PATH_LENGTH];
	char m_aDisplayName[IO_MAX_PATH_LENGTH];
	char m_aAutosaveName[IO_MAX_PATH_LENGTH];
	bool m_ValidSaveFilename;
	bool m_CloseOnSave = false;
	/**
	 * Map has unsaved changes for manual save.
	 */
	bool m_Modified;
	/**
	 * Map has unsaved changes for autosave.
	 */
	bool m_ModifiedAuto;
	float m_LastModifiedTime;
	float m_LastSaveTime;
	void OnModify();
	void ResetModifiedState();

	char m_TabSelectButtonId = 0;
	char m_TabCloseButtonId = 0;

	std::vector<std::shared_ptr<CLayerGroup>> m_vpGroups;
	std::vector<std::shared_ptr<CEditorImage>> m_vpImages;
	std::vector<std::shared_ptr<CEnvelope>> m_vpEnvelopes;
	std::vector<std::shared_ptr<CEditorSound>> m_vpSounds;
	std::vector<CEditorMapSetting> m_vSettings;

	std::shared_ptr<CLayerGroup> m_pGameGroup;
	std::shared_ptr<CLayerGame> m_pGameLayer;
	std::shared_ptr<CLayerTele> m_pTeleLayer;
	std::shared_ptr<CLayerSpeedup> m_pSpeedupLayer;
	std::shared_ptr<CLayerFront> m_pFrontLayer;
	std::shared_ptr<CLayerSwitch> m_pSwitchLayer;
	std::shared_ptr<CLayerTune> m_pTuneLayer;

	class CMapInfo
	{
	public:
		char m_aAuthor[32];
		char m_aVersion[16];
		char m_aCredits[128];
		char m_aLicense[32];

		void Reset();
		void Copy(const CMapInfo &Source);
	};
	CMapInfo m_MapInfo;
	CMapInfo m_MapInfoTmp;

	// Undo/Redo
	CEditorHistory m_EditorHistory;
	CEditorHistory m_ServerSettingsHistory;
	CEditorHistory m_EnvelopeEditorHistory;
	CQuadEditTracker m_QuadTracker;
	CEnvelopeEditorOperationTracker m_EnvOpTracker;
	CLayerGroupPropTracker m_LayerGroupPropTracker;
	CLayerPropTracker m_LayerPropTracker;
	CLayerTilesCommonPropTracker m_LayerTilesCommonPropTracker;
	CLayerTilesPropTracker m_LayerTilesPropTracker;
	CLayerQuadsPropTracker m_LayerQuadPropTracker;
	CLayerSoundsPropTracker m_LayerSoundsPropTracker;
	CSoundSourceOperationTracker m_SoundSourceOperationTracker;
	CSoundSourcePropTracker m_SoundSourcePropTracker;
	CSoundSourceRectShapePropTracker m_SoundSourceRectShapePropTracker;
	CSoundSourceCircleShapePropTracker m_SoundSourceCircleShapePropTracker;

	// Selections
	int m_SelectedGroup;
	std::vector<int> m_vSelectedLayers;
	std::vector<int> m_vSelectedQuads;
	int m_SelectedQuadPoints;
	int m_SelectedQuadEnvelope;
	int m_SelectedQuadEnvelopePoint = -1;
	int m_CurrentQuadIndex;
	int m_SelectedEnvelope;
	bool m_UpdateEnvPointInfo;
	std::vector<std::pair<int, int>> m_vSelectedEnvelopePoints;
	std::pair<int, int> m_SelectedTangentInPoint;
	std::pair<int, int> m_SelectedTangentOutPoint;
	int m_SelectedImage;
	int m_SelectedSound;
	int m_SelectedSoundSource;

	int m_ShiftBy;
	bool m_ShowDetail;
	bool m_PreviewZoom;

	// Component states
	CMapView::CState m_MapViewState;
	CMapEnvelopeEvaluator m_EnvelopeEvaluator;
	CFontTyper::CState m_FontTyperState;
	CEnvelopeEditor::CState m_EnvelopeEditorState;
	CEditorUiElements m_EditorUiElements;
	CEditorHistoryUiState m_EditorHistoryUiState;
	CMapGrid::CState m_MapGridState;
	CProofMode::CState m_ProofModeState;
	CQuadKnife::CState m_QuadKnifeState;
	CMapSettingsBackend::CContextWithInput m_MapSettingsCommandContext;

	// Housekeeping
	void Clean();
	void CreateDefault();
	void CheckIntegrity();

	// Indices
	void ModifyImageIndex(const FIndexModifyFunction &IndexModifyFunction);
	void ModifyEnvelopeIndex(const FIndexModifyFunction &IndexModifyFunction);
	void ModifySoundIndex(const FIndexModifyFunction &IndexModifyFunction);

	// I/O
	static void FormatAppendedImageName(char (&aName)[IO_MAX_PATH_LENGTH], const char *pOriginalName, size_t Number)
	{
		char aSuffix[32];
		const int SuffixLength = str_format(aSuffix, sizeof(aSuffix), " (%zu)", Number);
		str_copy(aName, pOriginalName, sizeof(aName) - SuffixLength);
		str_append(aName, aSuffix);
	}
	bool Save(const char *pFilename, const FErrorHandler &ErrorHandler);
	bool PerformPreSaveSanityChecks(const FErrorHandler &ErrorHandler);
	bool Load(const char *pFilename, int StorageType, const FErrorHandler &ErrorHandler, bool DeferLargeImages = true);
	void UpdateDeferredImages();
	bool HasPendingImageDecode() const;
	bool Append(const char *pFilename, int StorageType, bool IgnoreHistory, const FErrorHandler &ErrorHandler);
	void PerformSanityChecks(const FErrorHandler &ErrorHandler);
	bool PerformAutosave(const FErrorHandler &ErrorHandler);

	// Groups
	std::shared_ptr<CLayerGroup> SelectedGroup() const;
	std::shared_ptr<CLayerGroup> NewGroup();
	int MoveGroup(int IndexFrom, int IndexTo);
	void DeleteGroup(int Index);
	void MakeGameGroup(std::shared_ptr<CLayerGroup> pGroup);

	// Layers
	std::shared_ptr<CLayer> SelectedLayer(int Index) const;
	std::shared_ptr<CLayer> SelectedLayerType(int Index, int Type) const;
	void SelectLayer(int LayerIndex, int GroupIndex = -1);
	void AddSelectedLayer(int LayerIndex);
	void SelectNextLayer();
	void SelectPreviousLayer();
	struct SSelectionState
	{
		int &SelectedGroup;
		std::vector<int> &SelectedLayers;
		const std::vector<int> &GroupLayerCounts;
		size_t EnvelopeCount;
		size_t ImageCount;
		size_t SoundCount;
		std::vector<int> &SelectedQuads;
		int &SelectedQuadPoints;
		int &SelectedQuadEnvelope;
		int &CurrentQuadIndex;
		int &SelectedEnvelope;
		std::vector<std::pair<int, int>> &SelectedEnvelopePoints;
		std::pair<int, int> &SelectedTangentInPoint;
		std::pair<int, int> &SelectedTangentOutPoint;
		int &SelectedImage;
		int &SelectedSound;
		int &SelectedSoundSource;
	};
	// 按资源数量夹紧选中状态；选中组或图层变化时返回 true。
	static bool NormalizeSelectionState(SSelectionState State);
	void NormalizeSelection();
	void SelectGameLayer();
	void MakeGameLayer(const std::shared_ptr<CLayer> &pLayer);
	void MakeTeleLayer(const std::shared_ptr<CLayer> &pLayer);
	void MakeSpeedupLayer(const std::shared_ptr<CLayer> &pLayer);
	void MakeFrontLayer(const std::shared_ptr<CLayer> &pLayer);
	void MakeSwitchLayer(const std::shared_ptr<CLayer> &pLayer);
	void MakeTuneLayer(const std::shared_ptr<CLayer> &pLayer);

	// Quads
	std::vector<CQuad *> SelectedQuads();
	bool IsQuadSelected(int Index) const;
	int FindSelectedQuadIndex(int Index) const;
	void SelectQuad(int Index);
	void ToggleSelectQuad(int Index);
	void DeselectQuads();
	bool IsQuadCornerSelected(int Index) const;
	bool IsAnyQuadCornerSelected() const;
	bool IsQuadPointSelected(int QuadIndex, int Index) const;
	void SelectQuadPoint(int QuadIndex, int Index);
	void ToggleSelectQuadPoint(int QuadIndex, int Index);
	void DeselectQuadPoints();
	void DeleteSelectedQuads();

	// Envelopes
	std::shared_ptr<CEnvelope> NewEnvelope(CEnvelope::EType Type);
	void InsertEnvelope(int Index, std::shared_ptr<CEnvelope> &pEnvelope);
	void UpdateEnvelopeReferences(int Index, std::shared_ptr<CEnvelope> &pEnvelope, std::vector<std::shared_ptr<IEditorEnvelopeReference>> &vpEditorObjectReferences);
	std::vector<std::shared_ptr<IEditorEnvelopeReference>> DeleteEnvelope(int Index);
	int MoveEnvelope(int IndexFrom, int IndexTo);
	template<typename F>
	std::vector<std::shared_ptr<IEditorEnvelopeReference>> VisitEnvelopeReferences(F &&Visitor);
	bool IsEnvelopeUsed(int EnvelopeIndex) const;
	void RemoveUnusedEnvelopes();

	// Envelope points
	int FindEnvPointIndex(int Index, int Channel) const;
	void SelectEnvPoint(int Index);
	void SelectEnvPoint(int Index, int Channel);
	void ToggleEnvPoint(int Index, int Channel);
	bool IsEnvPointSelected(int Index, int Channel) const;
	bool IsEnvPointSelected(int Index) const;
	void DeselectEnvPoints();
	bool IsTangentSelected() const;
	bool IsTangentOutPointSelected(int Index, int Channel) const;
	bool IsTangentOutSelected() const;
	void SelectTangentOutPoint(int Index, int Channel);
	bool IsTangentInPointSelected(int Index, int Channel) const;
	bool IsTangentInSelected() const;
	void SelectTangentInPoint(int Index, int Channel);
	std::pair<CFixedTime, int> SelectedEnvelopeTimeAndValue() const;

	// Images
	std::shared_ptr<CEditorImage> SelectedImage() const;
	void SelectImage(const std::shared_ptr<CEditorImage> &pImage);
	void SelectNextImage();
	void SelectPreviousImage();
	bool IsImageUsed(int ImageIndex) const;
	std::vector<int> SortImages();

	// Sounds
	std::shared_ptr<CEditorSound> SelectedSound() const;
	void SelectSound(const std::shared_ptr<CEditorSound> &pSound);
	void SelectNextSound();
	void SelectPreviousSound();
	bool IsSoundUsed(int SoundIndex) const;
	CSoundSource *SelectedSoundSource() const;

	void PlaceBorderTiles();

	bool AddTileArt(CImageInfo &&Image, const char *pFilename, bool IgnoreHistory);

	void AddQuadArt(CImageInfo &&Image, const CQuadArtParameters &Parameters, bool IgnoreHistory);

private:
	std::shared_ptr<CDataFileWriterFinishJob> PrepareSave(const char *pFilename, const FErrorHandler &ErrorHandler);
	CEditor *m_pEditor;
};

inline bool CEditorMap::NormalizeSelectionState(SSelectionState State)
{
	if(State.GroupLayerCounts.empty())
	{
		State.SelectedGroup = 0;
		State.SelectedLayers.clear();
		State.SelectedQuads.clear();
		State.SelectedQuadPoints = 0;
		State.SelectedEnvelopePoints.clear();
		State.SelectedTangentInPoint = std::pair(-1, -1);
		State.SelectedTangentOutPoint = std::pair(-1, -1);
		return true;
	}

	const int PreviousGroup = State.SelectedGroup;
	State.SelectedGroup = std::clamp(State.SelectedGroup, 0, (int)State.GroupLayerCounts.size() - 1);
	const int LayerCount = State.GroupLayerCounts[State.SelectedGroup];
	const size_t PreviousLayerCount = State.SelectedLayers.size();
	State.SelectedLayers.erase(
		std::remove_if(State.SelectedLayers.begin(), State.SelectedLayers.end(), [LayerCount](int LayerIndex) {
			return LayerIndex < 0 || LayerIndex >= LayerCount;
		}),
		State.SelectedLayers.end());
	const bool SelectionChanged = PreviousGroup != State.SelectedGroup || PreviousLayerCount != State.SelectedLayers.size();
	if(SelectionChanged)
	{
		State.SelectedQuads.clear();
		State.SelectedQuadPoints = 0;
		State.SelectedQuadEnvelope = -1;
		State.CurrentQuadIndex = -1;
		State.SelectedSoundSource = -1;
	}
	if(State.SelectedLayers.empty() && LayerCount > 0)
		State.SelectedLayers.push_back(LayerCount - 1);

	if(State.SelectedQuadEnvelope < 0 || State.SelectedQuadEnvelope >= (int)State.EnvelopeCount)
		State.SelectedQuadEnvelope = -1;
	if(State.SelectedEnvelope < 0 || State.SelectedEnvelope >= (int)State.EnvelopeCount)
	{
		State.SelectedEnvelope = 0;
		State.SelectedEnvelopePoints.clear();
		State.SelectedTangentInPoint = std::pair(-1, -1);
		State.SelectedTangentOutPoint = std::pair(-1, -1);
	}
	if(State.SelectedImage < 0 || State.SelectedImage >= (int)State.ImageCount)
		State.SelectedImage = 0;
	if(State.SelectedSound < 0 || State.SelectedSound >= (int)State.SoundCount)
		State.SelectedSound = 0;
	return SelectionChanged;
}

#endif
