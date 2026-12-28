#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPEEDUP_REVERSE_HINT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPEEDUP_REVERSE_HINT_H

#include "speedup_reverse_hint_logic.h"

#include <base/color.h>

#include <engine/shared/protocol.h>

#include <game/client/component.h>
#include <game/map/map_load_task.h>

#include <array>
#include <bitset>
#include <optional>
#include <vector>

class CQmSpeedupReverseHint : public COnDemandUpdateComponent
{
	using SCluster = qm_speedup_reverse_hint::SCluster;
	using EState = qm_speedup_reverse_hint::EState;

	struct SMotion
	{
		vec2 m_Pos;
		vec2 m_Vel;
		const CTuningParams *m_pTuning;
	};

	struct SLabel
	{
		vec2 m_Entry;
		std::array<std::array<char, 48>, 3> m_aaText;
	};

	COptionalMapPreparation m_MapPreparation;
	CMapLoadTask PrepareMap();
	std::vector<qm_speedup_reverse_hint::SRun> m_vRuns;
	std::vector<qm_speedup_reverse_hint::SThresholds> m_vThresholds;
	std::vector<SCluster> m_vClusters;
	std::vector<SLabel> m_vLabels;
	std::vector<int> m_vTuneZones;
	std::bitset<TuneZone::NUM> m_DirtyZones;
	std::vector<size_t> m_vDirtyRuns;
	std::array<std::vector<size_t>, TuneZone::NUM> m_avRunsByZone;
	std::array<CTuningParams, TuneZone::NUM> m_aCachedTuning;

	int ViewClientId() const;
	std::optional<SMotion> CharacterMotion(int ClientId) const;
	EState ClassifyMotion(const SCluster &Cluster, const SMotion &Motion) const;
	void RebuildLabels();

public:
	struct STarget
	{
		const SCluster *m_pCluster;
		EState m_State;
	};

	int Sizeof() const override { return sizeof(*this); }
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnTuningChanged(int Zone);
	void OnUpdate() override;
	void OnRender() override;
	void ClearMap();

	bool Active() const;
	bool IsTrackedCharacter(int ClientId) const;
	std::optional<STarget> TargetFor(int ClientId) const;
	static ColorRGBA StateColor(EState State);
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_SPEEDUP_REVERSE_HINT_H
