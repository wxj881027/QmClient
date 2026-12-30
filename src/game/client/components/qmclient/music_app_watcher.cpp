#include "music_app_watcher.h"

#include <base/system.h>

#include <engine/engine.h>

#include <game/client/gameclient.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>

#include <tlhelp32.h>

#include <memory>
#include <new>
#endif

namespace
{
#if defined(CONF_FAMILY_WINDOWS)
	constexpr int CHECK_INTERVAL_SECONDS = 2;

	std::optional<uint64_t> BuildRunningMask(const IJob &Job)
	{
		if(Job.State() == IJob::STATE_ABORTED)
			return std::nullopt;

		const HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if(hSnapshot == INVALID_HANDLE_VALUE)
			return std::nullopt;
		const std::unique_ptr<void, decltype(&CloseHandle)> pSnapshot(hSnapshot, &CloseHandle);

		PROCESSENTRY32W Entry{};
		Entry.dwSize = sizeof(Entry);
		// 快照至少应包含当前客户端进程，首条读取失败时不发布结果。
		if(Job.State() == IJob::STATE_ABORTED || !Process32FirstW(pSnapshot.get(), &Entry))
			return std::nullopt;

		size_t HookCount = 0;
		const SQmMusicHookEntry *pHooks = QmMusicHookRegistry(&HookCount);
		uint64_t Mask = 0;
		do
		{
			Mask |= QmMusicHookMaskForProcess(Entry.szExeFile, pHooks, HookCount);
			if(Job.State() == IJob::STATE_ABORTED)
				return std::nullopt;
		} while(Process32NextW(pSnapshot.get(), &Entry));
		if(GetLastError() != ERROR_NO_MORE_FILES)
			return std::nullopt;
		return Mask;
	}

	class CWindowsMusicAppScanJob final : public CQmMusicAppScanJob
	{
	public:
		CWindowsMusicAppScanJob() :
			CQmMusicAppScanJob([this] { return BuildRunningMask(*this); })
		{
			Abortable(true);
		}
	};
#endif
}

void CQmMusicAppWatcher::CancelScan()
{
	if(m_pScanJob)
	{
		m_pScanJob->Abort();
		m_pScanJob.reset();
	}
	m_LastCheckTick = 0;
}

void CQmMusicAppWatcher::StopFollowing()
{
	CancelScan();
	m_Selection.Reset();
}

void CQmMusicAppWatcher::OnInit()
{
	StopFollowing();
}

void CQmMusicAppWatcher::OnShutdown()
{
	StopFollowing();
}

void CQmMusicAppWatcher::OnUpdate()
{
	UpdateSource();
	// 旧来源仍在本轮就绪表中，完成停用、取消任务和清理后才休眠。
	const auto Source = ActiveSource();
	if(Source != EQmMusicSource::NONE)
		QmVisitMusicIntegration(Source, *GameClient(), [](auto &Integration) { Integration.RequestUpdate(); });
}

void CQmMusicAppWatcher::UpdateSource()
{
	if(!g_Config.m_QmLyricsEnable)
	{
		StopFollowing();
		return;
	}

	// 优先读取已发布的媒体会话。切播放器无需等到下一次进程采样。
	const auto *pMedia = GameClient()->m_SystemMediaControls.Playback();
	const bool SessionActive = pMedia && pMedia->m_PlaybackState != CSystemMediaControls::EPlaybackState::Stopped;
	if(m_Selection.UpdateSession(pMedia ? pMedia->m_aSourceAppId : nullptr, SessionActive))
	{
		CancelScan();
		return;
	}

#if defined(CONF_FAMILY_WINDOWS)
	if(m_pScanJob)
	{
		if(!m_pScanJob->Done())
			return;
		uint64_t RunningMask = 0;
		if(m_pScanJob->TryGetResult(RunningMask))
			m_Selection.UpdateRunningApps(RunningMask);
		m_pScanJob.reset();
	}
	const int64_t Now = time_get();
	if(m_LastCheckTick != 0 && Now - m_LastCheckTick < time_freq() * CHECK_INTERVAL_SECONDS)
		return;
	m_LastCheckTick = Now;
	try
	{
		auto pScanJob = std::make_shared<CWindowsMusicAppScanJob>();
		if(Engine()->TryAddJob(pScanJob))
			m_pScanJob = std::move(pScanJob);
	}
	catch(const std::bad_alloc &)
	{
		// 保留上次检测结果，下一周期再重试。
	}
#endif
}
