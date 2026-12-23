#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_LIST_JOB_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_LIST_JOB_H

#include <base/system.h>

#include <engine/demo.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace qm_demo_list
{
	inline bool IsDemoFilename(const char *pName)
	{
		return str_endswith_nocase(pName, ".demo") != nullptr;
	}

	inline bool IsSupportedFile(const char *pName, bool BrowsingScreenshots)
	{
		if(!BrowsingScreenshots)
			return IsDemoFilename(pName);
		return str_endswith_nocase(pName, ".png") != nullptr ||
		       str_endswith_nocase(pName, ".jpg") != nullptr ||
		       str_endswith_nocase(pName, ".jpeg") != nullptr ||
		       str_endswith_nocase(pName, ".webp") != nullptr;
	}

	struct SEntry
	{
		std::string m_Name;
		time_t m_TimeModified = 0;
		int m_StorageType = IStorage::TYPE_ALL;
		bool m_TimeValid = false;
		bool m_IsDir = false;
	};

	enum class ECollectResult
	{
		SUCCESS,
		FAILED,
		CANCELLED,
	};

	struct SCollectContext
	{
		std::vector<SEntry> m_vEntries;
		bool (*m_pfnCancelled)(void *pUser) = nullptr;
		void *m_pCancelledUser = nullptr;
		bool m_Ok = true;
		bool m_Cancelled = false;
	};

	inline int CollectCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
	{
		SCollectContext *pContext = static_cast<SCollectContext *>(pUser);
		if(pContext->m_pfnCancelled != nullptr && pContext->m_pfnCancelled(pContext->m_pCancelledUser))
		{
			pContext->m_Cancelled = true;
			return 1;
		}
		try
		{
			SEntry Entry;
			Entry.m_Name = pInfo->m_pName;
			Entry.m_TimeModified = pInfo->m_TimeModified;
			Entry.m_StorageType = StorageType;
			Entry.m_TimeValid = !IsDir && pInfo->m_TimeModified > 0;
			Entry.m_IsDir = IsDir != 0;
			pContext->m_vEntries.push_back(std::move(Entry));
		}
		catch(...)
		{
			pContext->m_vEntries.clear();
			pContext->m_Ok = false;
			return 1;
		}
		return 0;
	}

	// 目录枚举只产出纯数据；调用方负责把条目转换成自己的列表模型。
	inline ECollectResult Collect(IStorage *pStorage, int StorageType, const char *pFolder,
		std::vector<SEntry> &vEntries, bool (*pfnCancelled)(void *pUser) = nullptr, void *pCancelledUser = nullptr)
	{
		SCollectContext Context;
		Context.m_pfnCancelled = pfnCancelled;
		Context.m_pCancelledUser = pCancelledUser;
		try
		{
			Context.m_vEntries.reserve(64);
		}
		catch(...)
		{
			return ECollectResult::FAILED;
		}
		pStorage->ListDirectoryInfo(StorageType, pFolder, CollectCallback, &Context);
		if(Context.m_Cancelled)
			return ECollectResult::CANCELLED;
		if(!Context.m_Ok)
			return ECollectResult::FAILED;
		vEntries = std::move(Context.m_vEntries);
		return ECollectResult::SUCCESS;
	}

	// 目录枚举可能命中上万条回放，放到 worker 上跑；结果仍由主线程校验并发布。
	class CListJob final : public IJob
	{
		IStorage *m_pStorage;
		std::string m_Folder;
		int m_StorageType;
		std::vector<SEntry> m_vEntries;
		bool m_Succeeded = false;

		static bool Cancelled(void *pUser)
		{
			return static_cast<CListJob *>(pUser)->State() == STATE_ABORTED;
		}

		void Run() override
		{
			if(State() == STATE_ABORTED)
				return;
			m_Succeeded = Collect(m_pStorage, m_StorageType, m_Folder.c_str(), m_vEntries, Cancelled, this) == ECollectResult::SUCCESS;
		}

	public:
		CListJob(IStorage *pStorage, int StorageType, const char *pFolder) :
			m_pStorage(pStorage),
			m_Folder(pFolder),
			m_StorageType(StorageType)
		{
			Abortable(true);
		}

		bool Succeeded() const { return m_Succeeded; }
		std::vector<SEntry> TakeEntries() { return std::move(m_vEntries); }
	};

	struct SMetadataSource
	{
		std::string m_Name;
		int m_StorageType = 0;
	};

	struct SMetadataResult
	{
		std::string m_Name;
		int m_StorageType = 0;
		bool m_Valid = false;
		bool m_SizeValid = false;
		int64_t m_Size = 0;
		CDemoHeader m_Header{};
		CTimelineMarkers m_TimelineMarkers{};
		CMapInfo m_MapInfo{};
	};

	// 读取 demo 头也要读文件；条目多的文件夹里逐帧在主线程打开文件仍会卡。
	// 这里只产出纯数据，主线程拿到结果后统一写回列表模型。
	class CMetadataJob final : public IJob
	{
		IDemoPlayer *m_pDemoPlayer;
		IStorage *m_pStorage;
		std::string m_Folder;
		std::vector<SMetadataSource> m_vSources;
		std::vector<SMetadataResult> m_vResults;
		bool m_Succeeded = false;

		void Run() override
		{
			try
			{
				m_vResults.reserve(m_vSources.size());
			}
			catch(...)
			{
				return;
			}

			for(const SMetadataSource &Source : m_vSources)
			{
				if(State() == STATE_ABORTED)
					return;

				SMetadataResult Result;
				Result.m_Name = Source.m_Name;
				Result.m_StorageType = Source.m_StorageType;
				char aPath[IO_MAX_PATH_LENGTH];
				str_format(aPath, sizeof(aPath), "%s/%s", m_Folder.c_str(), Source.m_Name.c_str());
				IOHANDLE File = nullptr;
				Result.m_Valid = m_pDemoPlayer != nullptr &&
						 m_pDemoPlayer->GetDemoInfo(m_pStorage, aPath, Source.m_StorageType, &Result.m_Header, &Result.m_TimelineMarkers, &Result.m_MapInfo, &File);
				if(File != nullptr)
				{
					if(Result.m_Valid)
					{
						Result.m_Size = io_length(File);
						Result.m_SizeValid = true;
					}
					io_close(File);
				}
				try
				{
					m_vResults.push_back(std::move(Result));
				}
				catch(...)
				{
					m_vResults.clear();
					return;
				}
			}
			m_Succeeded = true;
		}

	public:
		CMetadataJob(IDemoPlayer *pDemoPlayer, IStorage *pStorage, const char *pFolder, std::vector<SMetadataSource> vSources) :
			m_pDemoPlayer(pDemoPlayer),
			m_pStorage(pStorage),
			m_Folder(pFolder),
			m_vSources(std::move(vSources))
		{
			Abortable(true);
		}

		bool Succeeded() const { return m_Succeeded; }
		std::vector<SMetadataResult> TakeResults() { return std::move(m_vResults); }
	};
} // namespace qm_demo_list

#endif
