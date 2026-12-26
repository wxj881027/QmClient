#include "envelope_state.h"

#include <game/client/gameclient.h>

#include <chrono>

CEnvelopeState::CEnvelopeState(IMap *pMap, bool OnlineOnly) :
	m_pSampler(pMap ? std::make_shared<CMapEnvelopeSampler>(*pMap) : nullptr),
	m_OnlineOnly(OnlineOnly)
{
}

void CEnvelopeState::EnvelopeEval(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels) const
{
	using namespace std::chrono;

	if(!m_pSampler || EnvelopeIndex < 0)
		return;
	nanoseconds Time = milliseconds(TimeOffsetMillis);
	if(!m_OnlineOnly)
	{
		// 离线渲染使用本机时钟。
		Time += time_get_nanoseconds();
	}
	else if(const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj)
	{
		const int Conn = g_Config.m_ClDummy;
		const bool UseSnapshot = Client()->State() == IClient::STATE_DEMOPLAYBACK || !g_Config.m_ClPredict ||
					 (GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId != SPEC_FREEVIEW);
		const int Tick = UseSnapshot ? Client()->GameTick(Conn) : Client()->PredGameTick(Conn);
		const double IntraTick = UseSnapshot ? Client()->IntraGameTick(Conn) : Client()->PredIntraGameTick(Conn);
		const auto SampleTime = EnvelopeStateTime::OnlineSampleTime(
			pGameInfo->m_RoundStartTick, Tick, Client()->PrevGameTick(Conn), IntraTick, !UseSnapshot, TimeOffsetMillis);
		if(!SampleTime)
			return;
		Time = *SampleTime;
	}

	m_pSampler->Eval(EnvelopeIndex, Time, Result, Channels);
}

void CEnvelopeState::EnvelopeEvalAtTick(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels,
	int Tick, float IntraTick) const
{
	const auto Time = EnvelopeStateTime::OnlineSampleTime(-1, Tick, Tick, IntraTick, true, TimeOffsetMillis);
	if(Time && m_pSampler)
		m_pSampler->Eval(EnvelopeIndex, *Time, Result, Channels);
}
