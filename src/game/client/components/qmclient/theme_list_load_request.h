#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_LIST_LOAD_REQUEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_THEME_LIST_LOAD_REQUEST_H

#include "theme_catalog.h"

#include <engine/engine.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <new>
#include <utility>
#include <vector>

inline std::vector<SThemeFileEntry> ScanThemeEntries(IStorage &Storage, const IJob *pJob = nullptr)
{
	struct SScan
	{
		CThemeFileScanner m_Scanner;
		const IJob *m_pJob;
	} Scan{{}, pJob};
	Storage.ListDirectory(IStorage::TYPE_ALL, "themes", [](const char *pName, int IsDir, int DirType, void *pUser) {
		auto &State = *static_cast<SScan *>(pUser);
		if(State.m_pJob && State.m_pJob->State() == IJob::STATE_ABORTED)
			return 1;
		State.m_Scanner.Add(pName, IsDir != 0, DirType != IStorage::TYPE_SAVE);
		return 0;
	}, &Scan);
	if(pJob && pJob->State() == IJob::STATE_ABORTED)
		return {};
	auto vEntries = Scan.m_Scanner.TakeEntries();
	std::sort(vEntries.begin(), vEntries.end(), [](const auto &Left, const auto &Right) {
		return Left.m_Name < Right.m_Name;
	});
	return vEntries;
}

class CQmThemeListLoadJob : public IJob
{
	IStorage *m_pStorage;
	std::vector<SThemeFileEntry> m_vEntries;

	void Run() override { m_vEntries = ScanThemeEntries(*m_pStorage, this); }

public:
	explicit CQmThemeListLoadJob(IStorage &Storage) :
		m_pStorage(&Storage)
	{
		Abortable(true);
	}

	// 完成发布后只读借用；主线程发布目录失败可直接用同一份结果重试。
	const std::vector<SThemeFileEntry> &Entries() const { return m_vEntries; }
};

// 任务执行失败时保留当前目录并延迟重扫；完整结果的发布失败只重试发布。
class CQmThemeListLoadRequest
{
	std::shared_ptr<CQmThemeListLoadJob> m_pJob;
	std::chrono::nanoseconds m_RetryAt{0};

public:
	bool TryStart(IStorage &Storage, IEngine &Engine, std::chrono::nanoseconds Now)
	{
		if(m_pJob || Now < m_RetryAt)
			return false;
		try
		{
			auto pJob = std::make_shared<CQmThemeListLoadJob>(Storage);
			if(!Engine.TryAddJob(pJob))
				return false;
			m_pJob = std::move(pJob);
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
	}

	template<typename TAllocator>
	bool Poll(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, std::chrono::nanoseconds Now)
	{
		if(!m_pJob || !m_pJob->Finished())
			return false;
		if(m_pJob->State() != IJob::STATE_DONE)
		{
			m_pJob.reset();
			m_RetryAt = Now + std::chrono::seconds(1);
			return false;
		}
		if(!PublishThemeEntries(Themes, PreservedCount, [this]() -> const auto & { return m_pJob->Entries(); }))
			return false;
		m_pJob.reset();
		m_RetryAt = std::chrono::nanoseconds(0);
		return true;
	}

	template<typename TAllocator>
	bool PollRefresh(std::vector<CTheme, TAllocator> &Themes, size_t PreservedCount, std::chrono::nanoseconds Now, IGraphics *pGraphics)
	{
		if(!m_pJob || !m_pJob->Finished())
			return false;
		if(m_pJob->State() != IJob::STATE_DONE)
		{
			m_pJob.reset();
			m_RetryAt = Now + std::chrono::seconds(1);
			return false;
		}
		if(!SyncThemeEntries(Themes, PreservedCount, [this]() -> const auto & { return m_pJob->Entries(); }, pGraphics))
			return false;
		m_pJob.reset();
		m_RetryAt = std::chrono::nanoseconds(0);
		return true;
	}

	void Reset()
	{
		if(m_pJob && !m_pJob->Finished())
			m_pJob->Abort();
		m_pJob.reset();
		m_RetryAt = std::chrono::nanoseconds(0);
	}
};

#endif
