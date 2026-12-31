#include "envelope_state.h"

#include <game/client/gameclient.h>
#include <game/map/map_render_items.h>

#include <chrono>

CEnvelopeState::CEnvelopeState(IMap *pMap, bool OnlineOnly) :
	m_pMap(pMap)
{
	m_pEnvelopePoints = std::make_shared<CMapBasedEnvelopePointAccess>(m_pMap);
	m_OnlineOnly = OnlineOnly;
	int Count = 0;
	m_pMap->GetType(MAPITEMTYPE_ENVELOPE, &m_EnvelopeStart, &Count);
	if(m_EnvelopeStart >= 0 && Count > 0 && Count <= m_pMap->NumItems() - m_EnvelopeStart)
		m_vEnvelopes.resize(Count);
}

std::optional<std::chrono::nanoseconds> CEnvelopeState::OnlineSampleTime(int TimeOffsetMillis) const
{
	if(!m_OnlineOnly)
		return std::nullopt;
	if(const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj)
	{
		const int Conn = g_Config.m_ClDummy;
		const bool UseSnapshot = Client()->State() == IClient::STATE_DEMOPLAYBACK || !g_Config.m_ClPredict ||
					 (GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW);
		const int Tick = UseSnapshot ? Client()->GameTick(Conn) : Client()->PredGameTick(Conn);
		const double IntraTick = UseSnapshot ? Client()->IntraGameTick(Conn) : Client()->PredIntraGameTick(Conn);
		return EnvelopeStateTime::OnlineSampleTime(
			pGameInfo->m_RoundStartTick, Tick, Client()->PrevGameTick(Conn), IntraTick, !UseSnapshot, TimeOffsetMillis);
	}
	return std::chrono::milliseconds(TimeOffsetMillis);
}

void CEnvelopeState::EnvelopeEval(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels) const
{
	if(EnvelopeIndex < 0 || static_cast<size_t>(EnvelopeIndex) >= m_vEnvelopes.size() || Channels == 0)
		return;
	if(!m_OnlineOnly)
	{
		EvalAtTime(EnvelopeIndex, Result, Channels, time_get_nanoseconds() + std::chrono::milliseconds(TimeOffsetMillis));
		return;
	}
	if(const auto Time = OnlineSampleTime(TimeOffsetMillis))
		EvalAtTime(EnvelopeIndex, Result, Channels, *Time);
}

void CEnvelopeState::EvalAtTime(int EnvelopeIndex, ColorRGBA &Result, size_t Channels,
	std::chrono::nanoseconds Time) const
{
	auto &Envelope = m_vEnvelopes[EnvelopeIndex];
	if(Envelope.m_Channels < 0)
	{
		// 地图项在本次加载期间只读。首次引用时检查旧版前缀和点范围，失败保留调用方默认值。
		Envelope.m_Channels = 0;
		const auto Item = MapRenderItems::ReadEnvelope(*m_pMap, m_EnvelopeStart + EnvelopeIndex);
		if(!Item || Item->m_Channels <= 0)
			return;
		m_pEnvelopePoints->SetPointsRange(Item->m_StartPoint, Item->m_NumPoints);
		if(m_pEnvelopePoints->NumPoints() == 0)
			return;
		Envelope.m_Start = m_pEnvelopePoints->StartPoint();
		Envelope.m_Count = m_pEnvelopePoints->NumPoints();
		Envelope.m_Channels = std::min<int>(Item->m_Channels, CEnvPoint::MAX_CHANNELS);
	}
	if(Envelope.m_Channels == 0)
		return;
	Channels = std::min(Channels, static_cast<size_t>(Envelope.m_Channels));
	// 位置、声音与颜色可读取同一条曲线的不同通道数。只写回此次请求的通道。
	if((Envelope.m_Count > 1 && Envelope.m_Time != Time) || static_cast<size_t>(Envelope.m_EvaluatedChannels) < Channels)
	{
		m_pEnvelopePoints->SetPointsRange(Envelope.m_Start, Envelope.m_Count);
		CRenderMap::RenderEvalEnvelope(m_pEnvelopePoints.get(), Time, Envelope.m_Value, Channels);
		Envelope.m_Time = Time;
		Envelope.m_EvaluatedChannels = static_cast<int>(Channels);
	}
	for(size_t i = 0; i < Channels; ++i)
		Result[i] = Envelope.m_Value[i];
}
