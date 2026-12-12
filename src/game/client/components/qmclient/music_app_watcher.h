#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_APP_WATCHER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_APP_WATCHER_H

#include "qm_music_hook_registry.h"

#include <engine/shared/jobs.h>

#include <game/client/component.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

// 检测任务只持有采样函数和结果；组件释放后也无需回调或等待组件。
class CQmMusicAppScanJob : public IJob
{
	std::function<std::optional<uint64_t>()> m_Scan;
	std::optional<uint64_t> m_RunningMask;

	void Run() override { m_RunningMask = m_Scan(); }

public:
	explicit CQmMusicAppScanJob(std::function<std::optional<uint64_t>()> Scan) :
		m_Scan(std::move(Scan)) {}

	bool TryGetResult(uint64_t &RunningMask) const
	{
		// IJob 的完成状态发布结果；不能读取仍在执行中的普通成员。
		if(State() != STATE_DONE || !m_RunningMask)
			return false;
		RunningMask = *m_RunningMask;
		return true;
	}
};

// 只有歌词总开关和自动跟随都开启时才采样，采样结果不写回保存的开关。
class CQmMusicAppWatcher : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnUpdate() override;
	void OnShutdown() override;

	EQmMusicSource ActiveSource() const
	{
		return m_Selection.Active(g_Config.m_QmLyricsEnable != 0, g_Config.m_QmLyricsFollowMusicApp != 0, QmManualMusicSource());
	}

private:
	void StopFollowing();
	std::shared_ptr<CQmMusicAppScanJob> m_pScanJob;
	CQmMusicSourceSelection m_Selection;
	int64_t m_LastCheckTick = 0;
};

#endif
