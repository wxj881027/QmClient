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
	constexpr int CHECK_INTERVAL_SECONDS = 2;

#if defined(CONF_FAMILY_WINDOWS)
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

void CQmMusicAppWatcher::StopFollowing()
{
	if(m_pScanJob)
	{
		m_pScanJob->Abort();
		m_pScanJob.reset();
	}
	m_Selection.Reset();
	m_LastCheckTick = 0;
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
	if(!g_Config.m_QmLyricsEnable || !g_Config.m_QmLyricsFollowMusicApp)
	{
		StopFollowing();
		return;
	}

	const int64_t Now = time_get();
	if(m_pScanJob && !m_pScanJob->Done())
		return;
	if(!m_pScanJob && m_LastCheckTick != 0 && Now - m_LastCheckTick < time_freq() * CHECK_INTERVAL_SECONDS)
		return;

	// 多个应用常驻时，换歌或切换播放应用不一定改变进程列表。
	CSystemMediaControls::SState Media;
	const char *pPlaying = GameClient()->m_SystemMediaControls.GetStateSnapshot(Media) && Media.m_Playing ? Media.m_aSourceAppId : nullptr;
	uint64_t RunningMask = 0;
	const bool ScanFinished = m_pScanJob != nullptr;
	if(ScanFinished)
	{
		m_pScanJob->TryGetResult(RunningMask);
		m_pScanJob.reset();
	}
	const bool Recognized = m_Selection.Update(pPlaying, RunningMask);
	if(ScanFinished)
		return;
	m_LastCheckTick = Now;
	if(Recognized)
		return;
#if defined(CONF_FAMILY_WINDOWS)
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
