#include "envelope_state.h"

#include <game/client/gameclient.h>

#include <chrono>

CEnvelopeState::CEnvelopeState(IMap *pMap, bool OnlineOnly)
{
	m_pEnvelopePoints = std::make_shared<CMapBasedEnvelopePointAccess>(pMap);
	m_OnlineOnly = OnlineOnly;
}

void CEnvelopeState::Update()
{
	using namespace std::chrono;
	m_CachedTime.reset();
	if(!m_OnlineOnly)
	{
		// 离线渲染使用本机时钟。
		m_CachedTime = time_get_nanoseconds();
		return;
	}
	if(const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj)
	{
		const int Conn = g_Config.m_ClDummy;
		const bool UseSnapshot = Client()->State() == IClient::STATE_DEMOPLAYBACK || !g_Config.m_ClPredict ||
					 (GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW);
		const int Tick = UseSnapshot ? Client()->GameTick(Conn) : Client()->PredGameTick(Conn);
		const double IntraTick = UseSnapshot ? Client()->IntraGameTick(Conn) : Client()->PredIntraGameTick(Conn);
		m_CachedTime = EnvelopeStateTime::OnlineSampleTime(
			pGameInfo->m_RoundStartTick, Tick, Client()->PrevGameTick(Conn), IntraTick, !UseSnapshot, 0);
	}
	else
	{
		m_CachedTime = nanoseconds::zero();
	}
}

void CEnvelopeState::EnvelopeEval(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels) const
{
	if(!m_CachedTime)
		return;
	using CLimits = std::numeric_limits<std::chrono::nanoseconds::rep>;
	const auto Base = m_CachedTime->count();
	const auto Delta = std::chrono::milliseconds(TimeOffsetMillis).count();
	if((Delta > 0 && Base > CLimits::max() - Delta) || (Delta < 0 && Base < CLimits::min() - Delta))
		return;
	EvalAtTime(EnvelopeIndex, Result, Channels, std::chrono::nanoseconds(Base + Delta));
}

void CEnvelopeState::EvalAtTime(int EnvelopeIndex, ColorRGBA &Result, size_t Channels,
	std::chrono::nanoseconds Time) const
{
	if(!m_pEnvelopePoints)
		return;
	const auto &Envelopes = m_pEnvelopePoints->Envelopes();
	if(EnvelopeIndex < 0 || EnvelopeIndex >= static_cast<int>(Envelopes.size()))
		return;
	const auto &Envelope = Envelopes[EnvelopeIndex];
	if(!Envelope || Envelope->m_Channels <= 0)
		return;
	Channels = std::min<size_t>({Channels, static_cast<size_t>(Envelope->m_Channels), CEnvPoint::MAX_CHANNELS});

	m_pEnvelopePoints->SetPointsRange(Envelope->m_StartPoint, Envelope->m_NumPoints);
	if(m_pEnvelopePoints->NumPoints() == 0)
		return;

	CRenderMap::RenderEvalEnvelope(m_pEnvelopePoints.get(), Time, Result, Channels);
}
