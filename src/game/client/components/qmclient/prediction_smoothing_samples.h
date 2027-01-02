#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PREDICTION_SMOOTHING_SAMPLES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PREDICTION_SMOOTHING_SAMPLES_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <game/client/prediction/position_track.h>
#include <game/client_id_set.h>

#include <optional>
#include <span>

// 时间窗口不能证明环槽仍属于请求的 tick。缺失一端时保持当前预测位置。
inline std::optional<vec2> QmTrackPosition(const CPositionTrack &Track, int Tick, float Intra, int Earliest, int Latest)
{
	if(Tick <= 0 || Tick - 1 < Earliest || Tick > Latest)
		return std::nullopt;
	const auto &From = Track.At(Tick - 1);
	const auto &To = Track.At(Tick);
	if(From.m_Tick != Tick - 1 || To.m_Tick != Tick)
		return std::nullopt;
	return mix(From.m_Pos, To.m_Pos, Intra);
}

inline vec2 QmSampleTrack(const CPositionTrack &Track, int Tick, float Intra, int Earliest, int Latest, vec2 Fallback)
{
	return QmTrackPosition(Track, Tick, Intra, Earliest, Latest).value_or(Fallback);
}

struct SQmPredictionSmoothingSample
{
	int m_ClientId;
	vec2 m_BeforeRender;
};

// 校正按快照编号顺序读取连续活跃的玩家。常规校正保留分身，额外对照步进排除分身。
inline CClientIdSet QmSmoothingPeers(CClientIdSet Characters, const CClientIdSet &LastActive, int LocalId, int DummyId = -1)
{
	Characters &= LastActive;
	Characters.erase(LocalId);
	Characters.erase(DummyId);
	return Characters;
}

template<typename TPosition>
std::span<const SQmPredictionSmoothingSample> QmCapturePredictionSmoothing(
	const CClientIdSet &Characters, const CClientIdSet &LastActive, int LocalId,
	TPosition &&PositionOf, std::span<SQmPredictionSmoothingSample, MAX_CLIENTS> Samples)
{
	int Count = 0;
	QmSmoothingPeers(Characters, LastActive, LocalId).VisitSnapshot([&](int Id) {
		Samples[Count++] = {Id, PositionOf(Id)};
	});
	return Samples.first(Count);
}

#endif
