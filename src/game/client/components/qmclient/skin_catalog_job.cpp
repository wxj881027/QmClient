#include "skin_catalog_job.h"

#include <engine/http.h>
#include <engine/http_response_validation.h>

#include <game/client/components/qmclient/bounded_file_reader.h>
#include <game/client/skin.h>

namespace qm_skin_catalog
{
	bool CLoadJob::ReadCache(IStorage &Storage, const SSource &Source, SSnapshot &Snapshot, const IJob *pJob)
	{
		CQmCheckedFileData Cache;
		if(!Cache.Read(Storage, Source.m_CachePath.c_str(), IStorage::TYPE_SAVE, MAX_BYTES))
			return false;
		return Parse(Source, Cache.Data(), Cache.Size(), Snapshot, pJob);
	}

	bool CLoadJob::Parse(const SSource &Source, const void *pFileData, size_t FileSize,
		SSnapshot &Snapshot, const IJob *pJob, const SHA256_DIGEST *pResponseHash)
	{
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return false;
		if(pFileData == nullptr || FileSize == 0 || FileSize > MAX_BYTES)
			return false;
		std::vector<SEntry> vEntries;
		const char *pData = static_cast<const char *>(pFileData);
		switch(Source.m_Format)
		{
		case EFormat::DDNET_JSON:
			vEntries = ParseDdnetJson(pData, FileSize);
			break;
		case EFormat::DDSTATS_HTML:
			vEntries = MakeCatalogEntries(
				ParseDdStatsCatalogNames(std::string_view(pData, FileSize)),
				Source.m_DisplaySources, Source.m_RequestSources);
			break;
		case EFormat::DIRECTORY_HTML:
			vEntries = MakeCatalogEntries(
				ParseDirectoryCatalogNames(std::string_view(pData, FileSize)),
				Source.m_DisplaySources, Source.m_RequestSources);
			break;
		}
		auto pEntries = std::make_shared<TEntryMap>();
		pEntries->reserve(vEntries.size());
		for(auto &Entry : vEntries)
		{
			if(pJob && pJob->State() == IJob::STATE_ABORTED)
				return false;
			if(!Entry.m_Name.empty() && CSkin::IsValidName(Entry.m_Name.c_str()))
				MergeEntry(*pEntries, std::move(Entry));
		}
		if(pEntries->empty())
			return false;
		Snapshot.m_ContentHash = pResponseHash ? *pResponseHash : sha256(pFileData, FileSize);
		Snapshot.m_pEntries = std::move(pEntries);
		return true;
	}

	CLoadJob::CLoadJob(SSource Source, IStorage &Storage) :
		m_Source(std::move(Source)),
		m_pStorage(&Storage)
	{
		Abortable(true);
	}

	CLoadJob::CLoadJob(SSource Source, std::shared_ptr<IHttpRequest> pResponse, SSnapshot Previous, std::shared_ptr<const std::string> pWritePath) :
		IJob(EPriority::BACKGROUND),
		m_Source(std::move(Source)),
		m_pWritePath(std::move(pWritePath)),
		m_pResponse(std::move(pResponse)),
		m_Previous(std::move(Previous))
	{
		Abortable(true);
	}

	void CLoadJob::Run()
	{
		if(m_pStorage)
		{
			if(State() != STATE_ABORTED)
				ReadCache(*m_pStorage, m_Source, m_Snapshot, this);
			return;
		}

		// 响应文件各自独立。目标路径占用到提交或丢弃结束，刷新时不必在主线程等待磁盘。
		const auto pWritePath = std::move(m_pWritePath);
		const auto pResponse = std::move(m_pResponse);
		CHttpResponseValidation Validation(*pResponse);
		if(!pWritePath || *pWritePath != m_Source.m_CachePath || State() == STATE_ABORTED || pResponse->IsAbortRequested())
			return;

		SSnapshot Result;
		const int Status = pResponse->StatusCode();
		if(Status == 304)
		{
			if(!m_Previous.m_pEntries)
				return;
			Result = std::move(m_Previous);
		}
		else if(Status == 200)
		{
			unsigned char *pData = nullptr;
			size_t Size = 0;
			pResponse->Result(&pData, &Size);
			if(!pData || Size == 0 || Size > MAX_BYTES)
				return;
			const auto &Hash = pResponse->ResultSha256();
			if(m_Previous.m_pEntries && m_Previous.m_ContentHash == Hash)
				Result = std::move(m_Previous);
			else if(!Parse(m_Source, pData, Size, Result, this, &Hash))
				return;
		}
		else
			return;

		// 已进入系统替换调用的操作不能撤销。后来者必须等上面的路径占用释放。
		if(State() != STATE_ABORTED && Validation.Commit())
			m_Snapshot = std::move(Result);
	}
}
