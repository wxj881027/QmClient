// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "monitoring.h"

#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <new>
#include <stdexcept>

namespace
{
	static float BytesPerSecondDelta(int64_t CurrentBytes, int64_t PrevBytes, float DeltaSeconds)
	{
		if(!std::isfinite(DeltaSeconds) || DeltaSeconds <= 0.0f || CurrentBytes < PrevBytes)
			return -1.0f;
		return (float)(CurrentBytes - PrevBytes) / DeltaSeconds;
	}

	static EQmConnectionGrade DetermineConnectionGrade(const SQmNetworkMetrics &Net)
	{
		return QmDetermineConnectionGrade(Net);
	}

	static EQmDiagnosticCause DeterminePrimaryCause(const SQmNetworkMetrics &Net, const SQmPerformanceMetrics &Perf, EQmConnectionGrade Grade)
	{
		return QmDeterminePrimaryCause(Net, Perf, Grade);
	}

	static const char *LocalizeGradeSummary(EQmConnectionGrade Grade)
	{
		switch(Grade)
		{
		case EQmConnectionGrade::NORMAL: return Localize("Connection normal");
		case EQmConnectionGrade::ELEVATED: return Localize("Connection elevated");
		case EQmConnectionGrade::SEVERE: return Localize("Connection severely abnormal");
		case EQmConnectionGrade::DISCONNECTED: return Localize("Connection disconnected");
		}
		return Localize("Connection disconnected");
	}

	static const char *LocalizeCauseDetail(EQmDiagnosticCause Cause, EQmConnectionGrade Grade, const SQmNetworkMetrics &Net, const SQmPerformanceMetrics &Perf)
	{
		if(Grade == EQmConnectionGrade::DISCONNECTED)
			return Localize("Not connected to a game server");

		switch(Cause)
		{
		case EQmDiagnosticCause::SNAPSHOT_GAP: return Localize("Complete snapshots are arriving late or not arriving");
		case EQmDiagnosticCause::PREDICTION: return Localize("Prediction lead is high, check prediction settings and server timing");
		case EQmDiagnosticCause::PREDICTION_JITTER: return Localize("Prediction jitter is obvious, prediction timing is changing");
		case EQmDiagnosticCause::CLIENT_PERFORMANCE:
			if(Perf.m_FrameTimeP95Ms > 16.7f)
				return Localize("Client frame time is abnormal");
			if(Perf.m_CpuUsagePct >= 75.0f)
				return Localize("Client CPU usage is high");
			if((Net.m_PingMs >= 0.0f && Perf.m_PredictionTimeMs >= Net.m_PingMs + 12.0f) || Perf.m_PredictionStress >= 12.0f)
				return Localize("Client prediction time is high");
			return Localize("Client performance pressure is high");
		case EQmDiagnosticCause::NONE: return Localize("No obvious anomaly");
		}
		return Localize("No obvious anomaly");
	}

	static CQmAsyncDevicePerfSampler &ProcessPerfSamplerState()
	{
		// CPU/内存始终供监控使用，独立于仅在性能日志开启时运行的 GPU 查询。
		static CQmAsyncDevicePerfSampler s_Sampler(QmSampleProcessPerf, std::chrono::milliseconds(50));
		return s_Sampler;
	}

	static CQmAsyncDevicePerfSampler &DevicePerfSamplerState()
	{
		static CQmAsyncDevicePerfSampler s_Sampler;
		return s_Sampler;
	}

	static SQmDevicePerfSample CachedDevicePerfSample(bool Enabled, bool &NewSample)
	{
		static CQmDevicePerfVersionTracker s_VersionTracker;

		CQmAsyncDevicePerfSampler &Sampler = DevicePerfSamplerState();
		QmUpdateDevicePerfSamplerState(Sampler, Enabled);
		if(!Enabled)
		{
			s_VersionTracker.Reset();
			NewSample = false;
			return {};
		}

		const SQmDevicePerfSnapshot Snapshot = Sampler.Snapshot();
		NewSample = s_VersionTracker.Observe(Snapshot.m_Version);
		return Snapshot.m_Sample;
	}
}

void CQmMonitoring::ResetHistory(bool KeepFpsCurve)
{
	m_Snapshot = {};
	const float InvalidMetric = std::numeric_limits<float>::quiet_NaN();
	m_aGameTimeMarginHistory.fill(InvalidMetric);
	m_aFrameTimeHistory.fill(InvalidMetric);
	m_aMainThreadTimeHistory.fill(InvalidMetric);
	m_HistoryHead = 0;
	m_HistoryCount = 0;
	m_LastSampleTick = 0;
	if(!KeepFpsCurve)
	{
		m_aFpsCurveHistory.fill(InvalidMetric);
		m_FpsCurveHead = 0;
		m_FpsCurveCount = 0;
		m_LastFpsCurveSampleTick = 0;
		m_LastFpsCurveRenderTick = 0;
		m_FpsCurveScaleMax = qm_fps_curve::VALUE_MAX;
		m_FpsCurveRenderScaleMax = qm_fps_curve::VALUE_MAX;
		++m_FpsCurveRevision;
	}
	m_LastPercentileTick = 0;
	m_CachedFrameTimeP95Ms = -1.0f;
	m_CachedFrameTimeP99Ms = -1.0f;
	m_CachedMainThreadP95Ms = -1.0f;
	m_CachedFpsOnePctLow = -1.0f;
	m_CachedLongFrameCount = 0;
	m_LastSnapshotRateSampleTime = 0;
	m_LastSnapshotCount = 0;
	m_LastSnapshotPartCount = 0;
	m_LastSnapshotPayloadBytes = 0;
	m_SnapshotRatePerSec = -1.0f;
	m_SnapshotPartRatePerSec = -1.0f;
	m_SnapshotPayloadBytesPerSec = -1.0f;
	m_SnapshotRateConnection = -1;
	m_LastPredictionLeadMs = 0.0f;
	m_PredictionJitterMs = -1.0f;
	m_HasPredictionLeadSample = false;
}

void CQmMonitoring::OnInit()
{
	m_HudText.Init(Ui(), 4);
	ResetHistory();
	QmUpdateDevicePerfSamplerState(ProcessPerfSamplerState(), true);
}

void CQmMonitoring::OnShutdown()
{
	if(m_FpsCurveTexture.IsValid())
		Graphics()->UnloadTexture(&m_FpsCurveTexture);
	m_vFpsCurvePixels.clear();
	ProcessPerfSamplerState().Stop();
	DevicePerfSamplerState().Stop();
}

void CQmMonitoring::OnStateChange(int NewState, int OldState)
{
	if(NewState != OldState && (NewState != IClient::STATE_ONLINE || OldState != IClient::STATE_ONLINE))
		// FPS 曲线跨菜单/服务器切换连续记录，只清理依赖连接状态的监控历史。
		ResetHistory(true);
}

void CQmMonitoring::OnRender()
{
	const int64_t Now = time_get();
	if(m_LastSampleTick != 0 && Now - m_LastSampleTick < time_freq() / 20)
		return;

	PushFrameTimeSample(Client()->RenderFrameTime() * 1000.0f, Client()->MainThreadFrameTimeRaw() * 1000.0f);
	UpdateSnapshot();
	m_aGameTimeMarginHistory[m_HistoryHead] = m_Snapshot.m_Network.m_GameTimeMarginMs;
	m_HistoryHead = (m_HistoryHead + 1) % QM_MONITORING_HISTORY_CAPACITY;
	m_HistoryCount = std::min(m_HistoryCount + 1, QM_MONITORING_HISTORY_CAPACITY);
	if(m_LastFpsCurveSampleTick == 0 || Now - m_LastFpsCurveSampleTick >= time_freq())
	{
		PushFpsCurveSample(m_Snapshot.m_Performance.m_Fps);
		m_LastFpsCurveSampleTick = Now;
	}
	m_LastSampleTick = Now;
}

void CQmMonitoring::UpdateNetworkMetrics(SQmNetworkMetrics &Net)
{
	IClient *pClient = Client();
	Net.m_Connected = pClient->IsGameConnectionAlive();
	const int SnapshotConnection = g_Config.m_ClDummy;
	if(m_SnapshotRateConnection != -1 && m_SnapshotRateConnection != SnapshotConnection)
	{
		const float InvalidMetric = std::numeric_limits<float>::quiet_NaN();
		m_aGameTimeMarginHistory.fill(InvalidMetric);
		m_LastPredictionLeadMs = 0.0f;
		m_PredictionJitterMs = -1.0f;
		m_HasPredictionLeadSample = false;
	}
	Net.m_ConnectionProblems = pClient->ConnectionProblems();
	Net.m_PingMs = pClient->PingMs();
	Net.m_PredictionLeadMs = pClient->PredictionLeadMs();
	Net.m_PredictionMarginMs = pClient->PredictionMarginMs();
	if(Net.m_PredictionLeadMs >= 0.0f)
	{
		if(m_HasPredictionLeadSample)
		{
			const float LeadDelta = std::abs(Net.m_PredictionLeadMs - m_LastPredictionLeadMs);
			m_PredictionJitterMs = m_PredictionJitterMs < 0.0f ? LeadDelta : m_PredictionJitterMs + (LeadDelta - m_PredictionJitterMs) * 0.15f;
		}
		m_LastPredictionLeadMs = Net.m_PredictionLeadMs;
		m_HasPredictionLeadSample = true;
	}
	else
	{
		m_LastPredictionLeadMs = 0.0f;
		m_HasPredictionLeadSample = false;
		m_PredictionJitterMs = -1.0f;
	}
	Net.m_PredictionJitterMs = m_PredictionJitterMs;
	Net.m_VitalResendCount = Net.m_Connected ? std::max(pClient->PendingResendCount(), 0) : -1;

	SClientSnapshotStats SnapshotStats;
	pClient->SnapshotStats(SnapshotStats);
	const bool HasGameTimeMargin = Net.m_Connected && SnapshotStats.m_SnapshotCount > 2;
	Net.m_GameTimeMarginMs = HasGameTimeMargin ? pClient->GameTimeMarginMs() : std::numeric_limits<float>::quiet_NaN();
	Net.m_GameTimeCorrectionMs = QmComputeRollbackMs(Net.m_GameTimeMarginMs);
	Net.m_SnapshotGapMs = SnapshotStats.m_CurrentGapMs;
	Net.m_SnapshotTickGap = SnapshotStats.m_LastTickGap;
	Net.m_SnapshotRatePerSec = m_SnapshotRatePerSec;
	Net.m_SnapshotPartRatePerSec = m_SnapshotPartRatePerSec;
	Net.m_SnapshotPayloadBytesPerSec = m_SnapshotPayloadBytesPerSec;
	const int64_t Now = time_get();
	if(m_LastSnapshotRateSampleTime == 0 || m_SnapshotRateConnection != SnapshotConnection)
	{
		m_SnapshotRateConnection = SnapshotConnection;
		m_LastSnapshotRateSampleTime = Now;
		m_LastSnapshotCount = SnapshotStats.m_SnapshotCount;
		m_LastSnapshotPartCount = SnapshotStats.m_PartCount;
		m_LastSnapshotPayloadBytes = SnapshotStats.m_PayloadBytes;
		m_SnapshotRatePerSec = -1.0f;
		m_SnapshotPartRatePerSec = -1.0f;
		m_SnapshotPayloadBytesPerSec = -1.0f;
	}
	else if(SnapshotStats.m_SnapshotCount < m_LastSnapshotCount ||
		SnapshotStats.m_PartCount < m_LastSnapshotPartCount ||
		SnapshotStats.m_PayloadBytes < m_LastSnapshotPayloadBytes)
	{
		m_LastSnapshotRateSampleTime = Now;
		m_LastSnapshotCount = SnapshotStats.m_SnapshotCount;
		m_LastSnapshotPartCount = SnapshotStats.m_PartCount;
		m_LastSnapshotPayloadBytes = SnapshotStats.m_PayloadBytes;
		m_SnapshotRatePerSec = -1.0f;
		m_SnapshotPartRatePerSec = -1.0f;
		m_SnapshotPayloadBytesPerSec = -1.0f;
	}
	else if(Now - m_LastSnapshotRateSampleTime >= time_freq())
	{
		const float SampleSeconds = (float)(Now - m_LastSnapshotRateSampleTime) / (float)time_freq();
		m_SnapshotRatePerSec = QmComputeCounterRate(m_LastSnapshotCount, SnapshotStats.m_SnapshotCount, SampleSeconds);
		m_SnapshotPartRatePerSec = QmComputeCounterRate(m_LastSnapshotPartCount, SnapshotStats.m_PartCount, SampleSeconds);
		m_SnapshotPayloadBytesPerSec = QmComputeCounterRate(m_LastSnapshotPayloadBytes, SnapshotStats.m_PayloadBytes, SampleSeconds);
		m_LastSnapshotRateSampleTime = Now;
		m_LastSnapshotCount = SnapshotStats.m_SnapshotCount;
		m_LastSnapshotPartCount = SnapshotStats.m_PartCount;
		m_LastSnapshotPayloadBytes = SnapshotStats.m_PayloadBytes;
	}
	Net.m_SnapshotRatePerSec = m_SnapshotRatePerSec;
	Net.m_SnapshotPartRatePerSec = m_SnapshotPartRatePerSec;
	Net.m_SnapshotPayloadBytesPerSec = m_SnapshotPayloadBytesPerSec;

	NETSTATS Prev = {};
	NETSTATS Current = {};
	std::chrono::nanoseconds SampleInterval = std::chrono::nanoseconds::zero();
	pClient->NetStatsSnapshot(Prev, Current, SampleInterval);

	const float DeltaSeconds = SampleInterval.count() > 0 ? (float)SampleInterval.count() / 1000000000.0f : 0.0f;

	Net.m_DownPayloadBytesPerSec = BytesPerSecondDelta((int64_t)Current.recv_bytes, (int64_t)Prev.recv_bytes, DeltaSeconds);
	Net.m_UpPayloadBytesPerSec = BytesPerSecondDelta((int64_t)Current.sent_bytes, (int64_t)Prev.sent_bytes, DeltaSeconds);
	Net.m_Send = QmComputeTrafficStats(Prev.sent_packets, Prev.sent_bytes, Current.sent_packets, Current.sent_bytes, DeltaSeconds);
	Net.m_Recv = QmComputeTrafficStats(Prev.recv_packets, Prev.recv_bytes, Current.recv_packets, Current.recv_bytes, DeltaSeconds);

	int NegativeSamples = 0;
	int ValidSamples = 0;
	const int Start = (m_HistoryHead - m_HistoryCount + (int)m_aGameTimeMarginHistory.size()) % (int)m_aGameTimeMarginHistory.size();
	for(int i = 0; i < m_HistoryCount; ++i)
	{
		const float Margin = m_aGameTimeMarginHistory[(Start + i) % (int)m_aGameTimeMarginHistory.size()];
		if(!std::isfinite(Margin))
			continue;
		++ValidSamples;
		if(Margin < 0.0f)
			++NegativeSamples;
	}
	Net.m_GameTimeAheadRatePct = ValidSamples > 0 ? (float)NegativeSamples * 100.0f / (float)ValidSamples : -1.0f;
}

void CQmMonitoring::UpdatePerformanceMetrics(SQmPerformanceMetrics &Perf)
{
	Perf.m_FrameTimeMs = Client()->FrameTimeAverage() * 1000.0f;
	const int64_t Now = time_get();
	if(g_Config.m_ClShowPerf || m_LastPercentileTick == 0 || Now - m_LastPercentileTick >= time_freq() / 2)
	{
		const int FrameHistoryHead = (m_HistoryHead + 1) % (int)m_aFrameTimeHistory.size();
		const int FrameHistoryCount = std::min(m_HistoryCount + 1, (int)m_aFrameTimeHistory.size());
		m_CachedFrameTimeP95Ms = QmComputeHistoryPercentile(m_aFrameTimeHistory, FrameHistoryHead, FrameHistoryCount, 95.0f);
		m_CachedFrameTimeP99Ms = QmComputeHistoryPercentile(m_aFrameTimeHistory, FrameHistoryHead, FrameHistoryCount, 99.0f);
		m_CachedMainThreadP95Ms = QmComputeHistoryPercentile(m_aMainThreadTimeHistory, FrameHistoryHead, FrameHistoryCount, 95.0f);
		m_CachedFpsOnePctLow = m_CachedFrameTimeP99Ms > 0.0f ? 1000.0f / m_CachedFrameTimeP99Ms : -1.0f;
		m_CachedLongFrameCount = 0;
		const int Start = (FrameHistoryHead - FrameHistoryCount + (int)m_aFrameTimeHistory.size()) % (int)m_aFrameTimeHistory.size();
		for(int i = 0; i < FrameHistoryCount; ++i)
		{
			const float FrameMs = m_aFrameTimeHistory[(Start + i) % (int)m_aFrameTimeHistory.size()];
			if(std::isfinite(FrameMs) && FrameMs > 16.7f)
				++m_CachedLongFrameCount;
		}
		m_LastPercentileTick = Now;
	}
	Perf.m_FrameTimeP95Ms = m_CachedFrameTimeP95Ms;
	Perf.m_FrameTimeP99Ms = m_CachedFrameTimeP99Ms;
	Perf.m_MainThreadTimeMs = Client()->MainThreadFrameTime() * 1000.0f;
	Perf.m_MainThreadTimeP95Ms = m_CachedMainThreadP95Ms;
	Perf.m_FpsOnePctLow = m_CachedFpsOnePctLow;
	Perf.m_LongFrameCount = m_CachedLongFrameCount;
	Perf.m_FrameTimeUs = Client()->FrameTimeAverage() * 1000000.0f;
	Perf.m_Fps = Perf.m_FrameTimeMs > 0.0f ? 1000.0f / Perf.m_FrameTimeMs : 0.0f;
	Perf.m_PredictionTimeMs = (float)Client()->GetPredictionTime();
	auto &ProcessSampler = ProcessPerfSamplerState();
	QmUpdateDevicePerfSamplerState(ProcessSampler, true);
	const SQmDevicePerfSample ProcessSample = ProcessSampler.Snapshot().m_Sample;
	Perf.m_CpuUsagePct = ProcessSample.m_CpuUsagePct;
	Perf.m_TotalCpuUsagePct = ProcessSample.m_TotalCpuUsagePct;
	Perf.m_MemoryUsageMb = ProcessSample.m_MemoryUsageMb;
	Perf.m_GameTick = Client()->GameTick(g_Config.m_ClDummy);
	Perf.m_PredictedTick = Client()->PredGameTick(g_Config.m_ClDummy);
	Perf.m_GraphicsMemory.m_TextureKiB = Graphics()->TextureMemoryUsage() / 1024;
	Perf.m_GraphicsMemory.m_BufferKiB = Graphics()->BufferMemoryUsage() / 1024;
	Perf.m_GraphicsMemory.m_StreamedKiB = Graphics()->StreamedMemoryUsage() / 1024;
	Perf.m_GraphicsMemory.m_StagingKiB = Graphics()->StagingMemoryUsage() / 1024;
	if(QmPerfEnabled())
	{
		bool NewDeviceSample = false;
		const SQmDevicePerfSample DeviceSample = CachedDevicePerfSample(true, NewDeviceSample);
		Perf.m_GpuUtilPct = DeviceSample.m_GpuUtilPct;
		Perf.m_GpuDedicatedVramMb = DeviceSample.m_GpuDedicatedVramMb;
		Perf.m_GpuDedicatedVramBudgetMb = DeviceSample.m_GpuDedicatedVramBudgetMb;
		Perf.m_GpuSharedVramMb = DeviceSample.m_GpuSharedVramMb;
		Perf.m_DiskReadMbPerSec = DeviceSample.m_DiskReadMbPerSec;
		Perf.m_DeviceSampleAvailable = DeviceSample.m_Available;

		if(NewDeviceSample)
		{
			char aPayload[1024];
			str_format(aPayload, sizeof(aPayload),
				"event=sample gpu_util_percent=%.3f gpu_memory_scope=process gpu_process_local_memory_mib=%.3f gpu_process_local_budget_mib=%.3f gpu_process_nonlocal_memory_mib=%.3f gpu_adapter_dedicated_used_mib=%.3f gpu_adapter_dedicated_total_mib=%.3f gpu_adapter_dedicated_headroom_mib=%.3f cpu_process_percent=%.3f cpu_total_percent=%.3f memory_process_mb=%.3f disk_read_mb_s=%.3f sample_available=%d gpu_self_pid=%u",
				Perf.m_GpuUtilPct,
				Perf.m_GpuDedicatedVramMb,
				Perf.m_GpuDedicatedVramBudgetMb,
				Perf.m_GpuSharedVramMb,
				DeviceSample.m_GpuAdapterDedicatedUsedMiB,
				DeviceSample.m_GpuAdapterDedicatedTotalMiB,
				DeviceSample.m_GpuAdapterDedicatedHeadroomMiB,
				Perf.m_CpuUsagePct,
				Perf.m_TotalCpuUsagePct,
				Perf.m_MemoryUsageMb,
				Perf.m_DiskReadMbPerSec,
				Perf.m_DeviceSampleAvailable ? 1 : 0,
				static_cast<unsigned>(DeviceSample.m_SelfPid));
			// 按进程的 GPU Engine 利用率 Top N：争用簇复发时直接从日志点名抢占进程。
			for(int i = 0; i < DeviceSample.m_GpuTopProcessCount && i < QM_GPU_TOP_PROCESS_COUNT; ++i)
			{
				const SQmGpuProcessUsage &Usage = DeviceSample.m_aGpuTopProcesses[i];
				char aTop[160];
				str_format(aTop, sizeof(aTop), " gpu_top%d_pid=%u gpu_top%d_name=\"%s\" gpu_top%d_pct=%.1f",
					i + 1, static_cast<unsigned>(Usage.m_Pid), i + 1, Usage.m_aName, i + 1, Usage.m_UtilPct);
				str_append(aPayload, aTop, sizeof(aPayload));
			}
			QmPerfLogPayload("perf/device", aPayload, Client());
		}
	}
	else
	{
		bool NewDeviceSample = false;
		(void)CachedDevicePerfSample(false, NewDeviceSample);
		Perf.m_GpuUtilPct = -1.0f;
		Perf.m_GpuDedicatedVramMb = -1.0f;
		Perf.m_GpuDedicatedVramBudgetMb = -1.0f;
		Perf.m_GpuSharedVramMb = -1.0f;
		Perf.m_DiskReadMbPerSec = -1.0f;
		Perf.m_DeviceSampleAvailable = false;
	}
	const float PingMs = Client()->PingMs();
	const float ReferencePingMs = PingMs >= 0.0f ? PingMs : 0.0f;
	Perf.m_PredictionStress =
		std::max(Perf.m_PredictionTimeMs - ReferencePingMs, 0.0f) +
		std::max(Perf.m_FrameTimeMs - 16.7f, 0.0f);
}

void CQmMonitoring::UpdateDiagnosticVerdict(SQmDiagnosticVerdict &Verdict, const SQmNetworkMetrics &Net, const SQmPerformanceMetrics &Perf)
{
	Verdict.m_Grade = DetermineConnectionGrade(Net);
	Verdict.m_PrimaryCause = DeterminePrimaryCause(Net, Perf, Verdict.m_Grade);
	Verdict.m_pSummary = LocalizeGradeSummary(Verdict.m_Grade);
	Verdict.m_pDetail = LocalizeCauseDetail(Verdict.m_PrimaryCause, Verdict.m_Grade, Net, Perf);
}

void CQmMonitoring::PushFrameTimeSample(float FrameTimeMs, float MainThreadTimeMs)
{
	m_aFrameTimeHistory[m_HistoryHead] = std::isfinite(FrameTimeMs) && FrameTimeMs >= 0.0f ? FrameTimeMs : std::numeric_limits<float>::quiet_NaN();
	m_aMainThreadTimeHistory[m_HistoryHead] = std::isfinite(MainThreadTimeMs) && MainThreadTimeMs >= 0.0f ? MainThreadTimeMs : std::numeric_limits<float>::quiet_NaN();
}

void CQmMonitoring::PushFpsCurveSample(float Fps)
{
	m_aFpsCurveHistory[m_FpsCurveHead] = std::isfinite(Fps) && Fps >= 0.0f ? Fps : std::numeric_limits<float>::quiet_NaN();
	m_FpsCurveHead = (m_FpsCurveHead + 1) % qm_fps_curve::HISTORY_CAPACITY;
	m_FpsCurveCount = std::min(m_FpsCurveCount + 1, qm_fps_curve::HISTORY_CAPACITY);
	if(std::isfinite(Fps) && Fps >= 0.0f)
	{
		const qm_fps_curve::SSample PeakSample{0.0, Fps};
		const float TargetScale = qm_fps_curve::ChooseValueMax(&PeakSample, 1, 0.0);
		// 量程只随落盘样本单调扩大并平滑过渡，避免实时采样抖动导致整张图跳变。
		m_FpsCurveScaleMax = std::max(m_FpsCurveScaleMax, TargetScale);
	}
	++m_FpsCurveRevision;
}

void CQmMonitoring::UpdateSnapshot()
{
	SQmMonitoringSnapshot Snapshot;
	UpdateNetworkMetrics(Snapshot.m_Network);
	UpdatePerformanceMetrics(Snapshot.m_Performance);
	UpdateDiagnosticVerdict(Snapshot.m_Verdict, Snapshot.m_Network, Snapshot.m_Performance);
	m_Snapshot = Snapshot;
}

void CQmMonitoring::RenderFpsCurveGraph(const CUIRect &Graph, float Scale, const SUiTheme &Theme) const
{
	using namespace ui_token::hud::debug_graph;
	IGraphics *pGraphics = Graphics();
	if(pGraphics == nullptr || Graph.w <= 0.0f || Graph.h <= 0.0f)
		return;

	// 沿用紧凑面板的图区比例（240×32），以 3 倍分辨率生成透明曲线蒙版。
	constexpr int TexWidth = 720;
	constexpr int TexHeight = 96;
	constexpr float TexScale = 3.0f;
	const qm_fps_curve::SCanvas Canvas{TexWidth, TexHeight, qm_fps_curve::STROKE_WIDTH * TexScale, qm_fps_curve::BASE_ALPHA};
	const bool Allocated = m_FpsCurveTexture.IsValid() && pGraphics->IsTextureHandleAllocated(m_FpsCurveTexture);
	const int64_t Now = time_get();
	const int64_t RefreshInterval = std::max<int64_t>(1, time_freq() / 20);
	const bool HistoryDirty = !Allocated || m_RenderedFpsCurveRevision != m_FpsCurveRevision;
	const bool RefreshDue = Allocated && (m_LastFpsCurveRenderTick == 0 || Now - m_LastFpsCurveRenderTick >= RefreshInterval);
	if(HistoryDirty || RefreshDue)
	{
		m_vFpsCurvePixels.resize(static_cast<size_t>(TexWidth) * TexHeight * 4);
		std::vector<qm_fps_curve::SSample> vSamples;
		vSamples.reserve(static_cast<size_t>(qm_fps_curve::HISTORY_CAPACITY) + 1);
		// 每秒落盘的样本按距上次采样的秒数整体左移，末尾追加当前实时 FPS，
		// 曲线以 20Hz 平滑滚动，而不是每秒跳一格。
		const float Elapsed = m_LastFpsCurveSampleTick != 0 ? std::clamp(static_cast<float>(Now - m_LastFpsCurveSampleTick) / static_cast<float>(time_freq()), 0.0f, 1.0f) : 0.0f;
		const int Count = std::min(m_FpsCurveCount, qm_fps_curve::HISTORY_CAPACITY);
		for(int i = 0; i < Count; ++i)
		{
			const int Age = Count - 1 - i;
			const int Index = (m_FpsCurveHead - Count + i + qm_fps_curve::HISTORY_CAPACITY) % qm_fps_curve::HISTORY_CAPACITY;
			vSamples.push_back({qm_fps_curve::WINDOW_SECONDS - Age - Elapsed, m_aFpsCurveHistory[Index]});
		}
		const float LiveFps = m_Snapshot.m_Performance.m_Fps;
		if(std::isfinite(LiveFps) && LiveFps >= 0.0f && (vSamples.empty() || qm_fps_curve::WINDOW_SECONDS - vSamples.back().m_Time > 0.01))
			vSamples.push_back({qm_fps_curve::WINDOW_SECONDS, LiveFps});
		const float ScaleDelta = m_FpsCurveScaleMax - m_FpsCurveRenderScaleMax;
		if(ScaleDelta > 0.0f)
		{
			m_FpsCurveRenderScaleMax += ScaleDelta * 0.25f;
			if(m_FpsCurveScaleMax - m_FpsCurveRenderScaleMax < 1.0f)
				m_FpsCurveRenderScaleMax = m_FpsCurveScaleMax;
		}
		// 采样时间已归一化到 [0, 60] 窗口，起点固定为 0。
		qm_fps_curve::RenderMask(m_vFpsCurvePixels.data(), vSamples.data(), vSamples.size(), 0.0, Canvas, m_FpsCurveRenderScaleMax);

		bool Uploaded = false;
		if(Allocated)
		{
			Uploaded = pGraphics->UpdateTexture(m_FpsCurveTexture, 0, 0, TexWidth, TexHeight, m_vFpsCurvePixels.data(), false);
		}
		else
		{
			CImageInfo Image;
			Image.m_Width = TexWidth;
			Image.m_Height = TexHeight;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.m_pData = m_vFpsCurvePixels.data();
			m_FpsCurveTexture = pGraphics->LoadTextureRaw(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "qm-monitoring-fps-curve");
			Uploaded = m_FpsCurveTexture.IsValid();
		}
		if(Uploaded)
		{
			m_RenderedFpsCurveRevision = m_FpsCurveRevision;
			m_LastFpsCurveRenderTick = Now;
		}
	}

	const float Line = std::max(1.0f, Scale);
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	pGraphics->SetColor(Theme.m_Accent.WithMultipliedAlpha(qm_fps_curve::GRID_ALPHA));
	std::array<IGraphics::CQuadItem, qm_fps_curve::GRID_COLUMNS + qm_fps_curve::GRID_ROWS> aGrid;
	int GridCount = 0;
	for(int Column = 1; Column < qm_fps_curve::GRID_COLUMNS; ++Column)
	{
		const float X = Graph.x + Graph.w * Column / qm_fps_curve::GRID_COLUMNS;
		aGrid[GridCount++] = {X - Line * 0.5f, Graph.y, Line, Graph.h};
	}
	for(int Row = 1; Row < qm_fps_curve::GRID_ROWS; ++Row)
	{
		const float Y = Graph.y + Graph.h * Row / qm_fps_curve::GRID_ROWS;
		aGrid[GridCount++] = {Graph.x, Y - Line * 0.5f, Graph.w, Line};
	}
	pGraphics->QuadsDrawTL(aGrid.data(), GridCount);
	pGraphics->QuadsEnd();

	if(m_FpsCurveTexture.IsValid() && pGraphics->IsTextureHandleAllocated(m_FpsCurveTexture))
	{
		pGraphics->TextureSet(m_FpsCurveTexture);
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Theme.m_Accent);
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
		const IGraphics::CQuadItem Quad(Graph.x, Graph.y, Graph.w, Graph.h);
		pGraphics->QuadsDrawTL(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->TextureClear();
	}

	pGraphics->QuadsBegin();
	pGraphics->SetColor(Theme.m_Accent.WithMultipliedAlpha(qm_fps_curve::BORDER_ALPHA));
	const std::array<IGraphics::CQuadItem, 4> aBorder = {
		IGraphics::CQuadItem{Graph.x, Graph.y, Graph.w, Line},
		IGraphics::CQuadItem{Graph.x, Graph.y + Graph.h - Line, Graph.w, Line},
		IGraphics::CQuadItem{Graph.x, Graph.y, Line, Graph.h},
		IGraphics::CQuadItem{Graph.x + Graph.w - Line, Graph.y, Line, Graph.h},
	};
	pGraphics->QuadsDrawTL(aBorder.data(), aBorder.size());
	pGraphics->QuadsEnd();
}

void CQmMonitoring::RenderHud(const SQmMonitoringHudLayout &Layout) const
{
	using namespace ui_token::hud::debug_graph;
	const int Mode = g_Config.m_QmMonitoringHudContent;
	const float Scale = Layout.m_Scale;
	if(Scale <= 0.0f)
		return;

	const SUiTheme Theme = ResolveInputFallbackTheme();
	const ColorRGBA Surface = Theme.m_Surface.WithMultipliedAlpha(QmComputeMonitoringPanelOpacity(g_Config.m_QmMonitoringHudOpacity));
	// 单 FPS 模式是胶囊，其余三种内容模式保持圆角矩形。
	const float Radius = Mode == 0 ? ui_token::radius::PILL : ui_token::radius::BASE * Scale;
	if(Surface.a < 1.0f && g_Config.m_QmGaussianBlur)
	{
		// 编辑器使用独立的 CUi，图表在这里才拿到完整的编辑器画面。
		if(!Ui()->BackgroundFrameBegun())
			Ui()->BeginBackgroundFrame();
		else if(GameClient()->m_Menus.IsActive())
			Ui()->RefreshGaussianBlurFromCurrentBackbuffer();
	}
	// 半透明底由 Draw 在模糊作用域内自动处理；零底色仍保留毛玻璃。
	const bool Scoped = Ui()->GaussianBlurScopeActive();
	if(Surface.a < 1.0f && (!Scoped || Surface.a <= 0.0f))
		Ui()->RenderGaussianBlur(Layout.m_PanelRect, Scoped ? Ui()->GaussianBlurScopeAlpha() : 1.0f, IGraphics::CORNER_ALL, Radius);
	Layout.m_PanelRect.Draw(Surface, IGraphics::CORNER_ALL, Radius);

	CUIRect Content, Summary, Network, Graph;
	Layout.m_PanelRect.Margin(PADDING * Scale, &Content);
	Content.HSplitTop(SUMMARY_HEIGHT * Scale, &Summary, &Content);
	Content.HSplitTop(NETWORK_HEIGHT * Scale, &Network, &Content);
	Content.HSplitTop(ui_token::spacing::XS * Scale, nullptr, &Graph);

	char aFps[32], aFrame[32], aRtt[32], aPrediction[32], aLine[128];
	const auto &Perf = m_Snapshot.m_Performance;
	const auto &Net = m_Snapshot.m_Network;
	const bool HasFps = std::isfinite(Perf.m_Fps) && Perf.m_Fps >= 0.0f;
	FormatMetricValue(aFps, sizeof(aFps), "", Perf.m_Fps);
	FormatMetricValue(aFrame, sizeof(aFrame), " ms", Mode == 3 ? Perf.m_MainThreadTimeMs : Perf.m_FrameTimeMs, 1);
	FormatMetricValue(aRtt, sizeof(aRtt), " ms", Net.m_Connected ? Net.m_PingMs : -1.0f);
	FormatMetricValue(aPrediction, sizeof(aPrediction), " ms", Net.m_Connected ? Net.m_PredictionLeadMs : -1.0f);

	try
	{
		const CUiScopedTextRenderState TextState(*TextRender());
		TextRender()->TextColor(Theme.m_TextTitle);
		CUIRect RateRect, TimeRect;
		Summary.VSplitLeft(Mode == 0 ? Summary.w : Summary.w / 3.0f, &RateRect, &TimeRect);
		// 数值在固定宽度槽内右对齐，FPS 单位固定在槽右侧，数字变化时单位不移动。
		const float FpsFontSize = ui_token::font::TITLE * Scale;
		const char *pFpsUnit = "FPS";
		const float UnitGap = ui_token::spacing::XS * Scale;
		const float UnitWidth = HasFps ? TextRender()->TextWidth(FpsFontSize, pFpsUnit) : 0.0f;
		const float UnitReserve = HasFps ? UnitGap + UnitWidth : 0.0f;
		const float ValueSlotWidth = std::max(TextRender()->TextWidth(FpsFontSize, "9999"), TextRender()->TextWidth(FpsFontSize, aFps));
		const float GroupWidth = std::min(RateRect.w, ValueSlotWidth + UnitReserve);
		CUIRect ValueRect = RateRect, UnitRect = RateRect;
		ValueRect.x = RateRect.x + (Mode == 0 ? std::max(0.0f, (RateRect.w - GroupWidth) * 0.5f) : 0.0f);
		ValueRect.w = std::max(0.0f, GroupWidth - UnitReserve);
		Ui()->DoLabelStreamed(*m_HudText.Rect(0), &ValueRect, aFps, FpsFontSize, TEXTALIGN_MR);
		if(HasFps)
		{
			UnitRect.x = ValueRect.x + ValueRect.w + UnitGap;
			UnitRect.w = std::min(UnitWidth, std::max(0.0f, RateRect.x + RateRect.w - UnitRect.x));
			Ui()->DoLabelStreamed(*m_HudText.Rect(3), &UnitRect, pFpsUnit, FpsFontSize, TEXTALIGN_ML);
		}
		if(Mode == 0)
			return;
		str_format(aLine, sizeof(aLine), "%s  %s", Mode == 3 ? Localize("Main thread") : Localize("Frame time"), aFrame);
		Ui()->DoLabelStreamed(*m_HudText.Rect(1), &TimeRect, aLine, ui_token::font::BODY * Scale, TEXTALIGN_MR);
		TextRender()->TextColor(Theme.m_TextBody.WithMultipliedAlpha(ui_token::color::TEXT_SECONDARY.a));
		if(Mode == 2)
			str_format(aLine, sizeof(aLine), "%s  %s     %s  %s", Localize("RTT"), aRtt, Localize("Prediction lead"), aPrediction);
		else
		{
			char aP95[32];
			FormatMetricValue(aP95, sizeof(aP95), " ms", Mode == 3 ? Perf.m_MainThreadTimeP95Ms : Perf.m_FrameTimeP95Ms, 1);
			str_format(aLine, sizeof(aLine), "P95  %s", aP95);
		}
		Ui()->DoLabelStreamed(*m_HudText.Rect(2), &Network, aLine, ui_token::font::BODY * Scale, TEXTALIGN_ML);
	}
	catch(const std::bad_alloc &)
	{
		// 字形准备失败时跳过这一帧的调试图表，下一帧继续绘制。
		return;
	}
	catch(const std::length_error &)
	{
		return;
	}

	if(Mode == 4)
	{
		RenderFpsCurveGraph(Graph, Scale, Theme);
		return;
	}

	const float BarWidth = Graph.w / BAR_COUNT;
	const int Visible = std::min(m_HistoryCount, BAR_COUNT);
	std::array<IGraphics::CQuadItem, BAR_COUNT> aBars;
	int BarCount = 0;
	for(int Column = BAR_COUNT - Visible; Column < BAR_COUNT; ++Column)
	{
		const float Height = Graph.h * QmMonitoringBarFraction(Mode == 3 ? m_aMainThreadTimeHistory : m_aFrameTimeHistory, m_HistoryHead, m_HistoryCount, Column);
		if(Height <= 0.0f)
			continue;
		aBars[BarCount++] = {Graph.x + Column * BarWidth, Graph.y + Graph.h - Height, BarWidth, Height};
	}

	const IGraphics::CQuadItem Guide(Graph.x, Graph.y + Graph.h * (1.0f - FRAME_BUDGET_MS / GRAPH_MAX_MS), Graph.w, GUIDE_HEIGHT * Scale);
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(Theme.m_TextSmall.WithMultipliedAlpha(GUIDE_ALPHA));
	Graphics()->QuadsDrawTL(&Guide, 1);
	Graphics()->SetColor(Theme.m_Accent);
	if(BarCount > 0)
		Graphics()->QuadsDrawTL(aBars.data(), BarCount);
	Graphics()->QuadsEnd();
}
