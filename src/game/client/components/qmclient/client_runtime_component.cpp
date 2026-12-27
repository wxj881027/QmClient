#include "client_runtime_component.h"

#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>

#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>

void CQmClientRuntime::OnUpdate()
{
	// 仅在性能日志开启时细分各阶段，用于定位慢更新到底落在哪一块（常态零开销）。
	const bool PerfEnabled = QmPerfEnabled();
	const int64_t PerfStartNs = PerfEnabled ? time_get_nanoseconds().count() : 0;
	int64_t PerfLastNs = PerfStartNs;
	double StageHousekeepingMs = 0.0;
	double StageAutoReplyMs = 0.0;
	double StageAspectMs = 0.0;
	double StageGameplayMs = 0.0;
	double StageFocusModeMs = 0.0;
	double StageGoresLinkMs = 0.0;
	const auto StageDone = [&](double &OutMs) {
		if(!PerfEnabled)
			return;
		const int64_t NowNs = time_get_nanoseconds().count();
		OutMs = static_cast<double>(NowNs - PerfLastNs) / 1000000.0;
		PerfLastNs = NowNs;
	};

	GameClient()->m_QmChatAutomation.UpdateAutoReplyStatus();
	StageDone(StageAutoReplyMs);

	GameClient()->m_QmAspect.ApplyPendingAspect();
	StageDone(StageAspectMs);
	StageHousekeepingMs = StageAutoReplyMs + StageAspectMs;

	bool RunGameplayTickChecks = false;
	if(Client()->State() == IClient::STATE_ONLINE)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
		{
			if(Dummy == 1 && !Client()->DummyConnected())
				continue;

			const int Tick = Client()->GameTick(Dummy);
			if(m_aLastGameplayLogicTick[Dummy] != Tick)
			{
				m_aLastGameplayLogicTick[Dummy] = Tick;
				RunGameplayTickChecks = true;
			}
		}
	}
	else
	{
		m_aLastGameplayLogicTick[0] = -1;
		m_aLastGameplayLogicTick[1] = -1;
	}

	if(RunGameplayTickChecks)
	{
		GameClient()->m_QmWaterFall.CheckWaterFall();
		GameClient()->m_QmGores.UpdateGoresDrownCounts();
		GameClient()->m_QmGores.UpdateGoresWeaponCycle(); // Gores 锤枪自动切换
		GameClient()->m_QmGores.UpdateGoresMapProgress(); // 更新 Gores 地图路径进度
	}
	StageDone(StageGameplayMs);

	GameClient()->m_QmFocusMode.ApplyFocusModeEffects();
	StageDone(StageFocusModeMs);
	GameClient()->m_QmGores.ApplyGoresFastInputLink();
	StageDone(StageGoresLinkMs);

	if(PerfEnabled)
	{
		const double TotalMs = static_cast<double>(time_get_nanoseconds().count() - PerfStartNs) / 1000000.0;
		if(TotalMs >= 4.0)
		{
			char aPayload[1024];
			str_format(aPayload, sizeof(aPayload),
				"event=tclient_update_phase total_ms=%.3f housekeeping_ms=%.3f autoreply_ms=%.3f aspect_ms=%.3f gameplay_ms=%.3f focus_mode_ms=%.3f gores_link_ms=%.3f state=%d",
				TotalMs, StageHousekeepingMs, StageAutoReplyMs, StageAspectMs,
				StageGameplayMs,
				StageFocusModeMs, StageGoresLinkMs, Client()->State());
			QmPerfLogPayload("perf/gameclient", aPayload, Client());
		}
	}
}

void CQmClientRuntime::OnNewSnapshot()
{
	GameClient()->m_QmPracticeRescue.CheckDuoPracticeRescue();
	// snapshot 处理期间不能同步触发全局 resize，延迟到下一次常规更新处理。
	GameClient()->m_QmAspect.QueueAspectApply();
	GameClient()->m_QmGores.ApplyGoresFastInputLink();
	GameClient()->m_QmVolleyball.UpdateVolleyball();
	GameClient()->m_QmClientCommands.UpdateAirRescuePositions();
}

void CQmClientRuntime::OnStateChange(int NewState, int OldState)
{
	m_aLastGameplayLogicTick[0] = -1;
	m_aLastGameplayLogicTick[1] = -1;
}
