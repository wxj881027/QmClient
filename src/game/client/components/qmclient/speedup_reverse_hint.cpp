#include "speedup_reverse_hint.h"

#include "tile_viewport_range.h"

#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/gameclient.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <bitset>
#include <cmath>

namespace hint = qm_speedup_reverse_hint;

namespace
{
	using hint::TILE_SIZE;

	bool IsSolidTile(int Tile)
	{
		return Tile == TILE_SOLID || Tile == TILE_NOHOOK;
	}

	auto MotionTuning(const CTuningParams &Tuning)
	{
		return std::array{
			Tuning.m_Gravity.Get(), Tuning.m_GroundElasticityY.Get(),
			Tuning.m_GroundControlSpeed.Get(), Tuning.m_GroundControlAccel.Get(), Tuning.m_GroundFriction.Get(),
			Tuning.m_AirControlSpeed.Get(), Tuning.m_AirControlAccel.Get(), Tuning.m_AirFriction.Get(),
			Tuning.m_VelrampStart.Get(), Tuning.m_VelrampRange.Get(), Tuning.m_VelrampCurvature.Get()};
	}

	void FormatLabel(char *pBuffer, size_t Size, const hint::SThresholds &Thresholds, int Mode)
	{
		if(!Thresholds.m_Minimum && !Thresholds.m_Guaranteed)
		{
			str_copy(pBuffer, "×", Size);
			return;
		}
		const float Minimum = Thresholds.m_Minimum.value_or(Thresholds.m_Guaranteed.value_or(0.0f));
		const float Guaranteed = Thresholds.m_Guaranteed.value_or(Minimum);
		if(Mode == 2 && Guaranteed != Minimum)
			str_format(pBuffer, Size, "%.1f–%.1f Bps", std::min(Minimum, Guaranteed), std::max(Minimum, Guaranteed));
		else
			str_format(pBuffer, Size, "%s%.1f Bps", Thresholds.m_JumpOnly ? "↷ " : "", Mode == 0 ? Guaranteed : Minimum);
	}
}

void CQmSpeedupReverseHint::ClearMap()
{
	SetUpdateActive(false);
	m_DirtyZones.reset();
	m_vDirtyRuns.clear();
	m_MapPreparation.Reset();
	m_vRuns.clear();
	m_vThresholds.clear();
	m_vClusters.clear();
	m_vLabels.clear();
	for(int Zone : m_vTuneZones)
		m_avRunsByZone[Zone].clear();
	m_vTuneZones.clear();
}

void CQmSpeedupReverseHint::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_OFFLINE)
		ClearMap();
}

void CQmSpeedupReverseHint::OnMapLoad()
{
	ClearMap();
}

CMapLoadTask CQmSpeedupReverseHint::PrepareMap()
{
	const CCollision &Map = *Collision();
	if(!Map.GameLayer() || !Map.SpeedupLayer())
		co_return;
	CMapLoadSliceBudget SliceBudget;

	const int Width = Map.GetWidth();
	const int Height = Map.GetHeight();
	const auto Sample = [&](int X, int Y) {
		const int Index = Y * Width + X;
		const int GameTile = Map.GetTileIndex(Index);
		const int FrontTile = Map.GetFrontTileIndex(Index);
		hint::SCell Cell{};
		Cell.m_Solid = IsSolidTile(GameTile);
		Cell.m_HasSolidBelow = Y + 1 < Height && IsSolidTile(Map.GetTileIndex(Index + Width));
		Cell.m_TuneZone = Map.IsTune(Index);
		Cell.m_Freeze = hint::FreezeAt(GameTile, FrontTile);
		if(Map.IsSpeedup(Index))
		{
			const CSpeedupTile &Tile = Map.SpeedupLayer()[Index];
			Cell.m_Angle = Tile.m_Angle;
			Cell.m_Force = Tile.m_Force;
			Cell.m_MaxSpeed = Tile.m_MaxSpeed;
			Cell.m_Type = Tile.m_Type;
		}
		return Cell;
	};
	for(auto Axis : {hint::EAxis::X, hint::EAxis::Y})
	{
		const int AxialSize = Axis == hint::EAxis::X ? Width : Height;
		const int LaneCount = Axis == hint::EAxis::X ? Height : Width;
		for(int Lane = 0; Lane < LaneCount; ++Lane)
		{
			if(SliceBudget.Expired())
				co_await std::suspend_always{};
			hint::AppendRunsForLane(m_vRuns, Axis, AxialSize, Lane, Sample);
		}
	}

	for(size_t Index = 0; Index < m_vRuns.size(); ++Index)
	{
		if(SliceBudget.Expired())
			co_await std::suspend_always{};
		const auto &Run = m_vRuns[Index];
		std::bitset<TuneZone::NUM> Zones;
		Zones.set(Run.m_Approach.m_TuneZone);
		for(const auto &Cell : Run.m_vCells)
			Zones.set(Cell.m_TuneZone);
		for(int Zone = 0; Zone < TuneZone::NUM; ++Zone)
		{
			if(!Zones.test(Zone))
				continue;
			auto &vIndices = m_avRunsByZone[Zone];
			if(vIndices.empty())
				m_vTuneZones.push_back(Zone);
			vIndices.push_back(Index);
		}
	}
	for(int Zone : m_vTuneZones)
		m_aCachedTuning[Zone] = *GameClient()->GetTuning(Zone);
	m_vThresholds.reserve(m_vRuns.size());
	for(const auto &Run : m_vRuns)
	{
		if(SliceBudget.Expired())
			co_await std::suspend_always{};
		m_vThresholds.push_back(hint::Solve(Run, m_aCachedTuning));
	}
	RebuildLabels();
}

void CQmSpeedupReverseHint::OnTuningChanged(int Zone)
{
	if(m_avRunsByZone[Zone].empty() || m_DirtyZones[Zone])
		return;
	if(MotionTuning(*GameClient()->GetTuning(Zone)) == MotionTuning(m_aCachedTuning[Zone]))
		return;
	m_DirtyZones.set(Zone);
	SetUpdateActive(true);
}

void CQmSpeedupReverseHint::OnUpdate()
{
	if(!g_Config.m_QmSpeedupReverseHint || m_vThresholds.size() != m_vRuns.size() || m_MapPreparation.Pending())
		return;
	// 多个区域可能影响同一条路线。先发布所有参数，再按原顺序求解受影响的路线。
	m_vDirtyRuns.clear();
	for(int Zone : m_vTuneZones)
	{
		if(!m_DirtyZones[Zone])
			continue;
		const auto &Tuning = *GameClient()->GetTuning(Zone);
		if(MotionTuning(Tuning) != MotionTuning(m_aCachedTuning[Zone]))
		{
			const auto &vIndices = m_avRunsByZone[Zone];
			m_vDirtyRuns.insert(m_vDirtyRuns.end(), vIndices.begin(), vIndices.end());
		}
	}
	for(int Zone : m_vTuneZones)
		if(m_DirtyZones[Zone])
			m_aCachedTuning[Zone] = *GameClient()->GetTuning(Zone);
	m_DirtyZones.reset();
	SetUpdateActive(false);
	std::sort(m_vDirtyRuns.begin(), m_vDirtyRuns.end());
	m_vDirtyRuns.erase(std::unique(m_vDirtyRuns.begin(), m_vDirtyRuns.end()), m_vDirtyRuns.end());
	bool ResultChanged = false;
	for(const size_t Index : m_vDirtyRuns)
	{
		const auto Thresholds = hint::Solve(m_vRuns[Index], m_aCachedTuning);
		ResultChanged |= Thresholds != m_vThresholds[Index];
		m_vThresholds[Index] = Thresholds;
	}
	if(ResultChanged)
		RebuildLabels();
}

void CQmSpeedupReverseHint::RebuildLabels()
{
	m_vClusters = hint::BuildClusters(m_vRuns, m_vThresholds);
	m_vLabels.clear();
	m_vLabels.reserve(m_vClusters.size());
	for(const auto &Cluster : m_vClusters)
	{
		const float Edge = (Cluster.m_Push > 0 ? Cluster.m_Last + 1 : Cluster.m_First) * TILE_SIZE;
		const float Center = (Cluster.m_FirstLane + (Cluster.m_LastLane - Cluster.m_FirstLane + 1) * 0.5f) * TILE_SIZE;
		SLabel &Label = m_vLabels.emplace_back();
		Label.m_Entry = Cluster.m_Axis == hint::EAxis::X ? vec2(Edge, Center) : vec2(Center, Edge);
		for(size_t Mode = 0; Mode < Label.m_aaText.size(); ++Mode)
			FormatLabel(Label.m_aaText[Mode].data(), Label.m_aaText[Mode].size(), Cluster.m_Thresholds, (int)Mode);
	}
}

bool CQmSpeedupReverseHint::Active() const
{
	return g_Config.m_QmSpeedupReverseHint && !m_vClusters.empty();
}

int CQmSpeedupReverseHint::ViewClientId() const
{
	if(GameClient()->m_MultiView.IsActivated())
		return SPEC_FREEVIEW;
	const auto &Snap = GameClient()->m_Snap;
	return Snap.m_SpecInfo.m_Active ? Snap.m_SpecInfo.m_SpectatorId : Snap.m_LocalClientId;
}

bool CQmSpeedupReverseHint::IsTrackedCharacter(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient()->m_Snap.m_aCharacters[ClientId].m_Active)
		return false;
	if(GameClient()->m_Snap.m_SpecInfo.m_Active || Client()->State() == IClient::STATE_DEMOPLAYBACK || GameClient()->m_MultiView.IsActivated())
		return ClientId == ViewClientId();
	return GameClient()->IsLocalClientId(ClientId);
}

std::optional<CQmSpeedupReverseHint::SMotion> CQmSpeedupReverseHint::CharacterMotion(int ClientId) const
{
	if(!IsTrackedCharacter(ClientId))
		return std::nullopt;
	const auto &ClientData = GameClient()->m_aClients[ClientId];
	if(Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Snap.m_SpecInfo.m_Active && ClientData.RenderFrame().m_IsPredictedLocal)
	{
		const auto &Core = GameClient()->m_Predictions.Current(ClientId);
		const auto &Scene = GameClient()->Scene();
		if(Scene.UsesQpi(ClientId))
		{
			const int Zone = Scene.Character(ClientId).m_AheadTuneZone;
			const auto *pTuning = Zone >= 0 && Zone < TuneZone::NUM ? GameClient()->GetTuning(Zone) : &Core.m_Tuning;
			return SMotion{Scene.Position(ClientId), Scene.RenderVelocity(ClientId, Scene.Phase(ClientId).m_Intra), pTuning};
		}
		return SMotion{Core.m_Pos, Core.m_Vel, &Core.m_Tuning};
	}

	const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
	const float IntraTick = Client()->IntraGameTick(g_Config.m_ClDummy);
	const vec2 Pos = GameClient()->ServerPosition(ClientId, IntraTick);
	const vec2 Vel = mix(vec2(Character.m_Prev.m_VelX, Character.m_Prev.m_VelY), vec2(Character.m_Cur.m_VelX, Character.m_Cur.m_VelY), IntraTick) / 256.0f;
	int Zone = Collision()->IsTune(Collision()->GetPureMapIndex(Pos));
	if(Character.m_HasExtendedData && Character.m_ExtendedData.m_TuneZoneOverride != TuneZone::OVERRIDE_NONE)
		Zone = std::clamp(Character.m_ExtendedData.m_TuneZoneOverride, 0, TuneZone::NUM - 1);
	return SMotion{Pos, Vel, GameClient()->GetTuning(Zone)};
}

CQmSpeedupReverseHint::EState CQmSpeedupReverseHint::ClassifyMotion(const SCluster &Cluster, const SMotion &Motion) const
{
	return hint::Classify(Cluster.m_Thresholds, hint::CurrentAxisBps(Cluster.m_Axis, Cluster.m_Push, Motion.m_Vel, *Motion.m_pTuning, Client()->GameTickSpeed()));
}

std::optional<CQmSpeedupReverseHint::STarget> CQmSpeedupReverseHint::TargetFor(int ClientId) const
{
	if(!Active())
		return std::nullopt;
	const auto Motion = CharacterMotion(ClientId);
	if(!Motion)
		return std::nullopt;
	const auto *pCluster = hint::FindTarget(m_vClusters, Motion->m_Pos, Motion->m_Vel, [&](vec2 From, vec2 To) {
		return Collision()->IntersectLine(From, To, nullptr, nullptr) != 0;
	});
	if(!pCluster)
		return std::nullopt;
	return STarget{pCluster, ClassifyMotion(*pCluster, *Motion)};
}

ColorRGBA CQmSpeedupReverseHint::StateColor(EState State)
{
	switch(State)
	{
	case EState::PASS: return ui_token::speedup_hint::PASS;
	case EState::MARGINAL: return ui_token::speedup_hint::MARGINAL;
	case EState::FAIL: return ui_token::speedup_hint::FAIL;
	}
	return ui_token::speedup_hint::NEUTRAL;
}

void CQmSpeedupReverseHint::OnRender()
{
	if(!g_Config.m_QmSpeedupReverseHint || g_Config.m_QmSpeedupReverseAlpha == 0)
	{
		if(m_MapPreparation.HasWork())
			ClearMap();
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;
	if(!m_MapPreparation.Advance(Graphics()->ScreenRefreshRate(), [this] { return PrepareMap(); }) || !Active())
		return;

	const auto SavedScreen = Graphics()->GetScreen();
	const auto &Camera = GameClient()->m_Camera;
	Graphics()->MapScreenToGameInterface(Camera.m_Center.x, Camera.m_Center.y, Camera.m_Zoom);
	const auto Screen = Graphics()->GetScreen();
	const ivec2 Pixels(Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	const auto Range = QmCalcTileViewportRange(Screen.m_TopLeft, Screen.m_BottomRight, Pixels);
	using namespace ui_token::speedup_hint;
	if(Range && Screen.Width() * MIN_TILE_PIXELS <= Pixels.x * TILE_SIZE &&
		Screen.Height() * MIN_TILE_PIXELS <= Pixels.y * TILE_SIZE)
	{
		const float Alpha = g_Config.m_QmSpeedupReverseAlpha / 100.0f;
		const int Mode = std::clamp(g_Config.m_QmSpeedupReverseMode, 0, 2);
		const auto Motion = g_Config.m_QmSpeedupReverseLiveColor ? CharacterMotion(ViewClientId()) : std::nullopt;
		CUiScopedTextRenderState TextState(*TextRender());
		const ITextRender::CScopedDrawCache DrawCache(*TextRender());
		TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor().WithAlpha(Alpha));
		for(size_t Index = 0; Index < m_vClusters.size(); ++Index)
		{
			const auto &Label = m_vLabels[Index];
			const vec2 Entry = Label.m_Entry;
			if(Entry.x < Range->m_StartX * TILE_SIZE || Entry.x > Range->m_EndX * TILE_SIZE ||
				Entry.y < Range->m_StartY * TILE_SIZE || Entry.y > Range->m_EndY * TILE_SIZE)
				continue;

			const auto &Cluster = m_vClusters[Index];
			ColorRGBA Color = Cluster.m_Thresholds.m_Minimum || Cluster.m_Thresholds.m_Guaranteed ? NEUTRAL : IMPOSSIBLE;
			if(Motion && hint::IsNear(Cluster, Motion->m_Pos, Motion->m_Vel))
				Color = StateColor(ClassifyMotion(Cluster, *Motion));
			const char *pText = Label.m_aaText[Mode].data();
			const float Width = TextRender()->TextWidth(LABEL_SIZE, pText);
			vec2 TopLeft = Entry - vec2(Width * 0.5f, LABEL_SIZE * 0.5f);
			if(Cluster.m_Axis == hint::EAxis::X)
				TopLeft.x = Entry.x + (Cluster.m_Push > 0 ? LABEL_GAP : -Width - LABEL_GAP);
			else
				TopLeft.y = Entry.y + (Cluster.m_Push > 0 ? LABEL_GAP : -LABEL_SIZE - LABEL_GAP);
			TextRender()->TextColor(Color.WithAlpha(Color.a * Alpha));
			TextRender()->Text(TopLeft.x, TopLeft.y, LABEL_SIZE, pText);
		}
	}
	Graphics()->MapScreen(SavedScreen);
}
