#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_APP_WATCHER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MUSIC_APP_WATCHER_H

#include "qm_music_hook_registry.h"

#include <engine/shared/config.h>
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

// 采集服务的唤醒与展示层的读取必须指向同一个来源。组件仍按主循环注册顺序执行。
template<typename TClient, typename F>
void QmVisitMusicIntegration(EQmMusicSource Source, TClient &Client, F &&Visit)
{
	switch(Source)
	{
	case EQmMusicSource::NETEASE: Visit(Client.m_NeteaseIntegration); break;
	case EQmMusicSource::SODA:
	case EQmMusicSource::KUGOU:
	case EQmMusicSource::QQMUSIC: Visit(Client.m_MusicLyricsIntegration); break;
	case EQmMusicSource::SPOTIFY: Visit(Client.m_SpotifyIntegration); break;
	case EQmMusicSource::LX_MUSIC: Visit(Client.m_LxMusicIntegration); break;
	case EQmMusicSource::NONE: break;
	}
}

// 总开关控制所有播放器。自动选择的来源只在本次运行中有效。
class CQmMusicAppWatcher : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnUpdate() override;
	void OnShutdown() override;

	EQmMusicSource ResolveApp(const char *pAppId) { return m_Selection.ResolveApp(pAppId); }
	EQmMusicSource ActiveSource() const
	{
		return m_Selection.Active(g_Config.m_QmLyricsEnable != 0);
	}

private:
	void UpdateSource();
	void CancelScan();
	void StopFollowing();
	std::shared_ptr<CQmMusicAppScanJob> m_pScanJob;
	CQmMusicSourceSelection m_Selection;
	int64_t m_LastCheckTick = 0;
};

#endif
