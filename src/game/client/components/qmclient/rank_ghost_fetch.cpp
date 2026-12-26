/* Copyright © 2026 BestProject Team */
// 地图回放的拉取阶段：清单请求、demo 下载与下载后校验。
// 与集合查询、缓存加载、查看模式分开，网络与文件校验只在这里维护。

#include "rank_ghost_fetch.h"

#include "rank_demo_cache.h"
#include "rank_demo_manifest.h"
#include "rank_ghost.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/http_response_validation.h>
#include <engine/shared/config.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/QmUi/QmToast.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

using qmclient::rank_demo::FindBrowserDownloadedDemo;

namespace
{
	constexpr size_t MAX_MANIFEST_BYTES = 16 * 1024 * 1024;
	constexpr size_t MAX_DEMO_BYTES = 128 * 1024 * 1024;
	constexpr size_t MAX_UNPACKED_DEMO_BYTES = 256 * 1024 * 1024;
	constexpr const char *USER_AGENT = "QmClient (https://github.com/wxj881027/QmClient)";

	bool IsGzipData(const unsigned char *pData, size_t Size)
	{
		return Size >= 2 && pData[0] == 0x1f && pData[1] == 0x8b;
	}

	bool HasDemoMagic(const unsigned char *pData, size_t Size)
	{
		return Size >= 7 && mem_comp(pData, "TWDEMO\0", 7) == 0;
	}

	bool ValidateDemoTimeline(IStorage *pStorage, const char *pPath, int StorageType)
	{
		auto pMetadata = std::make_unique<CDemoPlayer>(nullptr, nullptr, false, nullptr, CDemoPlayer::ETimeMode::UNCACHED);
		if(pMetadata->Load(pStorage, pPath, StorageType, false) != 0)
			return false;
		const auto &Info = *pMetadata->BaseInfo();
		const bool Valid = Info.m_FirstTick >= 0 && Info.m_LastTick >= Info.m_FirstTick;
		pMetadata->Stop();
		return Valid;
	}
}

struct CRankGhost::SManifestJob final : public IJob
{
	std::shared_ptr<IHttpRequest> m_pRequest;
	std::vector<SEntry> m_vEntries;
	bool m_Ok = false;

	explicit SManifestJob(std::shared_ptr<IHttpRequest> pRequest) :
		m_pRequest(std::move(pRequest))
	{
		Abortable(true);
	}

	void Run() override
	{
		unsigned char *pData = nullptr;
		size_t Length = 0;
		m_pRequest->Result(&pData, &Length);
		m_Ok = pData && Length && qmclient::rank_demo::ParseManifest(pData, Length, m_vEntries);
	}
};

// 浏览器原件和已有缓存只读，下载候选由任务独占。只有主线程能发布最终文件。
struct CRankGhost::SPrepareJob final : public IJob
{
	IStorage &m_Storage;
	const std::string m_Path;
	const std::string m_Destination;
	const EDemoSource m_Source;
	demo_output::CTransaction m_Output;
	bool m_HasOutput = false;
	bool m_Valid = false;

	SPrepareJob(IStorage &Storage, const char *pPath, const char *pDestination, EDemoSource Source) :
		m_Storage(Storage), m_Path(pPath), m_Destination(pDestination), m_Source(Source)
	{
		Abortable(true);
	}

	~SPrepareJob() override
	{
		if(m_Source == EDemoSource::DOWNLOAD)
			m_Storage.RemoveFile(m_Path.c_str(), IStorage::TYPE_SAVE);
	}

	void Run() override
	{
		std::string Absolute;
		if(!demo_output::Resolve(m_Storage, m_Path.c_str(), Absolute))
			return;
		std::unique_ptr<void, decltype(&io_close)> pInput(io_open_read_regular_checked(Absolute.c_str(), nullptr), io_close);
		if(!pInput)
			return;
		const int64_t Length = io_length(pInput.get());
		unsigned char aMagic[7];
		if(Length < 7 || Length > static_cast<int64_t>(MAX_UNPACKED_DEMO_BYTES) ||
			io_read(pInput.get(), aMagic, sizeof(aMagic)) != sizeof(aMagic) || io_seek(pInput.get(), 0, IOSEEK_START) != 0)
			return;
		const bool Gzip = IsGzipData(aMagic, sizeof(aMagic));
		if(!Gzip && !HasDemoMagic(aMagic, sizeof(aMagic)))
			return;
		if(!Gzip && m_Source != EDemoSource::BROWSER)
		{
			pInput.reset();
			m_Valid = ValidateDemoTimeline(&m_Storage, m_Path.c_str(), IStorage::TYPE_SAVE);
			return;
		}
		if(!m_Output.Prepare(m_Storage, m_Destination.c_str()))
			return;
		std::unique_ptr<void, decltype(&io_close)> pOutput(io_open(m_Output.Filename(), IOFLAG_WRITE), io_close);
		if(!pOutput)
			return;
		const auto Read = [&](unsigned char *pData, unsigned Bytes) { return io_read(pInput.get(), pData, Bytes); };
		const auto Write = [&](const unsigned char *pData, unsigned Bytes) { return io_write(pOutput.get(), pData, Bytes) == Bytes; };
		const auto Cancelled = [this] { return State() == STATE_ABORTED; };
		if(Gzip)
		{
			if(!rank_ghost_fetch::UnpackDemo(Read, Write, Cancelled, MAX_UNPACKED_DEMO_BYTES))
				return;
		}
		else
		{
			unsigned char aBuffer[64 * 1024];
			for(int64_t Remaining = Length; Remaining > 0;)
			{
				const auto Bytes = static_cast<unsigned>(std::min<int64_t>(Remaining, sizeof(aBuffer)));
				if(Cancelled() || Read(aBuffer, Bytes) != Bytes || !Write(aBuffer, Bytes))
					return;
				Remaining -= Bytes;
			}
			if(Read(aBuffer, 1) != 0)
				return;
		}
		if(Cancelled() || io_error(pInput.get()) || io_flush(pOutput.get()) != 0 || io_error(pOutput.get()) ||
			io_close(pOutput.release()) != 0 || io_close(pInput.release()) != 0)
			return;
		m_HasOutput = true;
		m_Valid = ValidateDemoTimeline(&m_Storage, m_Output.Filename(), IStorage::TYPE_ABSOLUTE);
	}

	bool Publish()
	{
		if(State() != STATE_DONE || !m_Valid)
			return false;
		if(m_HasOutput)
			return m_Output.Publish();
		return m_Source == EDemoSource::CACHE || m_Storage.RenameFile(m_Path.c_str(), m_Destination.c_str(), IStorage::TYPE_SAVE, false);
	}
};

void CRankGhost::AbortFetchJobs()
{
	if(m_pPrepareJob)
		m_pPrepareJob->Abort();
	m_pPrepareJob.reset();
	if(m_pManifestJob)
		m_pManifestJob->Abort();
	m_pManifestJob.reset();
}

void CRankGhost::StartManifestFetch()
{
	if(Http() == nullptr)
	{
		Fail(Localize("HTTP is not available"), Localize("Rank ghost: HTTP is not available"));
		return;
	}

	m_pManifestRequest = HttpGet(MANIFEST_URL);
	m_pManifestRequest->MaxResponseSize(MAX_MANIFEST_BYTES);
	m_pManifestRequest->Timeout(CTimeout{5000, 30000, 100, 5});
	m_pManifestRequest->LogProgress(HTTPLOG::FAILURE);
	m_pManifestRequest->FailOnErrorStatus(false);
	m_pManifestRequest->HeaderString("User-Agent", USER_AGENT);
	Http()->Run(m_pManifestRequest);

	m_Stage = EStage::FETCH_MANIFEST;
	log_info("rank_ghost", "fetching manifest from '%s'", MANIFEST_URL);
	Echo(Localize("Rank ghost: fetching the replay list ..."));
}

void CRankGhost::UpdateManifestStage()
{
	if(!m_pManifestJob)
	{
		if(!m_pManifestRequest || !m_pManifestRequest->Done())
			return;
		if(m_pManifestRequest->State() == EHttpState::DONE && m_pManifestRequest->StatusCode() == 200)
		{
			m_pManifestJob = std::make_shared<SManifestJob>(std::move(m_pManifestRequest));
			if(Engine()->TryAddJob(m_pManifestJob))
				return;
		}
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		Fail(Localize("Failed to fetch the replay list"));
		return;
	}
	if(!m_pManifestJob->Done())
		return;
	auto pJob = std::move(m_pManifestJob);
	if(pJob->State() != IJob::STATE_DONE || !pJob->m_Ok)
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		Fail(Localize("The replay list is empty or malformed"), Localize("Rank ghost: the replay list is empty or malformed"));
		return;
	}

	m_vEntries = std::move(pJob->m_vEntries);
	++m_ManifestGeneration;
	UpdateRunNeighbors();
	m_ManifestLoaded = true;
	m_ManifestFailed = false;
	m_ManifestLoadedAt = time_get();
	m_Stage = EStage::IDLE;
	log_info("rank_ghost", "manifest loaded: %d entries", (int)m_vEntries.size());
	LookupInManifest();
}

void CRankGhost::StartDemoFetch(bool TryBrowser)
{
	if(Http() == nullptr)
	{
		Fail(Localize("HTTP is not available"), Localize("Rank ghost: HTTP is not available"));
		return;
	}
	static std::atomic<uint64_t> s_NextCandidate{0};
	char aCandidate[IO_MAX_PATH_LENGTH];
	const int CandidateLength = std::snprintf(aCandidate, sizeof(aCandidate), "%s/.r%x-%llx",
		DEMO_CACHE_DIR, static_cast<unsigned>(pid()), static_cast<unsigned long long>(s_NextCandidate.fetch_add(1, std::memory_order_relaxed)));
	if(CandidateLength < 0 || static_cast<size_t>(CandidateLength) >= sizeof(aCandidate))
	{
		Fail(Localize("Rank ghost: failed to download the replay"));
		return;
	}

	// QmClient：demo 浏览器目录已有同一场次回放时复用，避免重复下载。
	// 无论下载还是影子转换都复制到自己的缓存路径，页面状态才有可观察的文件。
	char aBrowserDemo[IO_MAX_PATH_LENGTH];
	if(TryBrowser && FindBrowserDownloadedDemo(Storage(), g_Config, m_ActiveEntry, aBrowserDemo, sizeof(aBrowserDemo)))
	{
		PrepareDemo(aBrowserDemo, EDemoSource::BROWSER);
		return;
	}

	char aUrl[1024];
	str_format(aUrl, sizeof(aUrl), "%s/%s", DEMO_URL_PREFIX, m_ActiveEntry.m_Demo.c_str());

	std::string AbsoluteCandidate;
	if(!demo_output::Resolve(*Storage(), aCandidate, AbsoluteCandidate) ||
		AbsoluteCandidate.size() + 16 >= IO_MAX_PATH_LENGTH)
	{
		Fail(Localize("Rank ghost: failed to download the replay"));
		return;
	}
	m_pDemoRequest = HttpGetFile(aUrl, Storage(), aCandidate, IStorage::TYPE_SAVE);
	m_pDemoRequest->SkipByFileTime(false);
	m_pDemoRequest->ValidateBeforeOverwrite(true);
	m_pDemoRequest->MaxResponseSize(MAX_DEMO_BYTES);
	m_pDemoRequest->Timeout(CTimeout{5000, 120000, 200, 10});
	m_pDemoRequest->LogProgress(HTTPLOG::FAILURE);
	m_pDemoRequest->FailOnErrorStatus(false);
	m_pDemoRequest->HeaderString("User-Agent", USER_AGENT);
	Http()->Run(m_pDemoRequest);

	m_Stage = EStage::FETCH_DEMO;
	log_info("rank_ghost", "downloading demo from '%s'", aUrl);
	if(m_PendingMode == EPendingMode::DEMO_ONLY)
		qm_ui::Toast(EQmToastKind::INFO, Localize("Rank ghost: downloading the replay ..."));
	else
		Echo(Localize("Rank ghost: downloading the replay ..."));
}

void CRankGhost::UpdateDemoStage()
{
	if(m_pPrepareJob)
	{
		UpdatePreparedDemo();
		return;
	}
	if(!m_pDemoRequest || !m_pDemoRequest->Done())
		return;

	const auto pRequest = std::move(m_pDemoRequest);
	if(pRequest->State() != EHttpState::DONE)
	{
		Fail(Localize("Rank ghost: failed to download the replay"));
		return;
	}
	CHttpResponseValidation Validation(*pRequest);
	if(pRequest->StatusCode() != 200 || !Validation.Commit())
	{
		Fail(Localize("Rank ghost: failed to download the replay"));
		return;
	}

	PrepareDemo(pRequest->Dest(), EDemoSource::DOWNLOAD);
}

void CRankGhost::EnsureDemoOnlyReady()
{
	if(Storage()->FileExists(m_aDemoStoragePath, IStorage::TYPE_SAVE))
		PrepareDemo(m_aDemoStoragePath, EDemoSource::CACHE);
	else
		StartDemoFetch();
}

void CRankGhost::PrepareDemo(const char *pPath, EDemoSource Source)
{
	m_pPrepareJob = std::make_shared<SPrepareJob>(*Storage(), pPath, m_aDemoStoragePath, Source);
	m_Stage = m_PendingMode == EPendingMode::DEMO_ONLY ? EStage::FETCH_DEMO_ONLY : EStage::FETCH_DEMO;
	if(!Engine()->TryAddJob(m_pPrepareJob))
		Fail(Localize("Error playing demo"));
}

void CRankGhost::UpdatePreparedDemo()
{
	if(!m_pPrepareJob->Done())
		return;
	auto pJob = std::move(m_pPrepareJob);
	if(!pJob->Publish())
	{
		if(pJob->m_Source == EDemoSource::DOWNLOAD)
			Fail(Localize("The downloaded file is not a valid demo"), Localize("Rank ghost: the downloaded replay is not a valid demo"));
		else
			StartDemoFetch(pJob->m_Source == EDemoSource::CACHE);
		return;
	}

	m_ListCache.InvalidateFiles();
	// 仅下载请求到此结束，不解析成影子。
	if(m_PendingMode == EPendingMode::DEMO_ONLY)
	{
		m_Stage = EStage::IDLE;
		ClearPendingRequest();
		char aBuf[IO_MAX_PATH_LENGTH + 64];
		str_format(aBuf, sizeof(aBuf), "%s  %s", Localize("Replay downloaded"), m_aDemoStoragePath);
		Echo(aBuf);
		qm_ui::Toast(EQmToastKind::SUCCESS, aBuf);
		log_info("rank_ghost", "demo cached: '%s'", m_aDemoStoragePath);
		return;
	}

	StartParse();
}
