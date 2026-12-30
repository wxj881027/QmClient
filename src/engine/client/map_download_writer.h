#ifndef ENGINE_CLIENT_MAP_DOWNLOAD_WRITER_H
#define ENGINE_CLIENT_MAP_DOWNLOAD_WRITER_H

#include "map_download_file.h"

#include <engine/shared/jobs.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

// 一次 UDP 下载只有一个写入者。没有数据时把打开的文件暂存到任务中，让出线程；
// 收到分块或结束标记后继续同一个任务，不重复打开或并行写入。
class CMapDownloadWriteJob final : public IJob
{
	IStorage *m_pStorage;
	const uint64_t m_Serial;
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	std::mutex m_Lock;
	std::unique_ptr<CMapDownloadFile> m_pIdleFile;
	std::vector<unsigned char> m_vPending;
	std::vector<unsigned char> m_vBatch;
	std::atomic<size_t> m_QueuedBytes{0};
	std::atomic<bool> m_Complete{false};
	bool m_CancelOnResume = false;
	bool m_Opened = false;
	map_download::ESaveError m_Error = map_download::ESaveError::JOB;
	bool m_KeepFile = false;

	void Run() override
	{
		std::unique_ptr<CMapDownloadFile> pFile;
		{
			const std::lock_guard Lock(m_Lock);
			if(State() == STATE_ABORTED)
				return;
			pFile = std::move(m_pIdleFile);
			if(m_CancelOnResume)
			{
				IJob::Abort();
				return;
			}
		}
		if(!m_Opened)
		{
			if(!pFile->OpenTemporary(*m_pStorage, m_Serial, m_aPath))
			{
				m_Error = pFile->Error();
				return;
			}
			m_Opened = true;
		}

		for(;;)
		{
			{
				const std::lock_guard Lock(m_Lock);
				if(State() == STATE_ABORTED)
					return;
				if(m_vPending.empty())
				{
					if(m_Complete)
						break;
					m_pIdleFile = std::move(pFile);
					WaitForInput();
					return;
				}
				m_vBatch.swap(m_vPending);
			}
			if(!pFile->Write(m_vBatch.data(), static_cast<unsigned>(m_vBatch.size())))
			{
				m_Error = pFile->Error();
				return;
			}
			m_QueuedBytes.fetch_sub(m_vBatch.size(), std::memory_order_relaxed);
			m_vBatch.clear();
		}
		pFile->Close();
		m_Error = pFile->Error();
	}

public:
	CMapDownloadWriteJob(IStorage *pStorage, uint64_t Serial, CMapDownloadFileOperations *pOperations = nullptr) :
		// 积压到上限时主连接暂停收包，写入和唤醒都必须能使用交互任务名额。
		IJob(EPriority::INTERACTIVE),
		m_pStorage(pStorage),
		m_Serial(Serial),
		m_pIdleFile(std::make_unique<CMapDownloadFile>(pOperations))
	{
		Abortable(true);
	}

	~CMapDownloadWriteJob() override
	{
		m_pIdleFile.reset();
		if(m_Opened && !m_KeepFile)
			m_pStorage->RemoveFile(m_aPath, IStorage::TYPE_SAVE);
	}

	bool Append(const unsigned char *pData, unsigned Size)
	{
		if(!pData || !Size)
			return false;
		try
		{
			const std::lock_guard Lock(m_Lock);
			if(!Accepting())
				return false;
			m_vPending.insert(m_vPending.end(), pData, pData + Size);
			m_QueuedBytes.fetch_add(Size, std::memory_order_relaxed);
			SignalInput();
			return true;
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
	}

	bool Accepting() const { return !m_Complete && !Done(); }
	bool Backlogged() const { return m_QueuedBytes.load(std::memory_order_relaxed) >= 512 * 1024; }
	map_download::ESaveError Error() const { return m_Error; }
	const char *Path() const { return m_aPath; }
	void KeepFile() { m_KeepFile = true; }

	void Complete()
	{
		const std::lock_guard Lock(m_Lock);
		m_Complete = true;
		SignalInput();
	}

	// 断开连接时避免在主线程关闭可能需要刷盘的句柄。关池仍可通过 Abort 强制回收。
	void Cancel()
	{
		const std::lock_guard Lock(m_Lock);
		if(m_pIdleFile && *m_pIdleFile)
		{
			m_Complete = true;
			m_CancelOnResume = true;
			SignalInput();
		}
		else
			IJob::Abort();
	}

	bool Abort() override
	{
		if(!IJob::Abort())
			return false;
		// 等待中的句柄在锁外关闭。若正处于文件操作中，句柄由 Run 独占并在返回时关闭。
		std::unique_ptr<CMapDownloadFile> pIdleFile;
		{
			const std::lock_guard Lock(m_Lock);
			pIdleFile = std::move(m_pIdleFile);
		}
		return true;
	}
};

#endif
