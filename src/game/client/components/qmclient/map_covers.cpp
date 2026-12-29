// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "map_covers.h"

#include <base/log.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <algorithm>
#include <cstdlib>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace
{
	bool PngHeaderMatches(const unsigned char *pData, size_t DataSize)
	{
		static constexpr unsigned char s_aPngSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
		return pData != nullptr && DataSize >= sizeof(s_aPngSignature) && mem_comp(pData, s_aPngSignature, sizeof(s_aPngSignature)) == 0;
	}
} // namespace

// 磁盘命中时在工作线程读取并接管字节，下载命中时别名引用已完成的响应。
// 重试只复制持有者，上传成功或失败收尾前都不重新读取或复制 PNG。
class CQmMapCovers::CComposeJob : public IJob
{
public:
	IStorage *m_pStorage;
	std::string m_CachePath;
	std::shared_ptr<const unsigned char> m_pData;
	size_t m_Size;
	int m_Width = 0;
	int m_Height = 0;
	QmMapCover::SArt m_Art;
	CImageInfo m_Image;
	bool m_Success = false;
	bool m_Retry = false;
	bool m_NeedDownload = false;
	bool m_InvalidHeader = false;

	CComposeJob(IStorage *pStorage, const STask &Task, std::shared_ptr<const unsigned char> pData, size_t Size) :
		IJob(Task.m_Key.m_Role == ERole::ROW ? EPriority::NORMAL : EPriority::INTERACTIVE),
		m_pStorage(pStorage), m_CachePath(pData ? std::string{} : Task.m_CachePath),
		m_pData(std::move(pData)), m_Size(Size), m_Art(StyleForUrl(Task.m_Key.m_Url.c_str(), Task.m_Key.m_Role))
	{
		ComposeSize(Task.m_Key.m_Role, &m_Width, &m_Height);
		Abortable(true);
	}

	~CComposeJob() override
	{
		m_Image.Free();
	}

	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;
		try
		{
			if(!m_pData)
			{
				void *pFileData = nullptr;
				unsigned FileSize = 0;
				const auto Read = m_pStorage->ReadFileCheckedBounded(m_CachePath.c_str(), IStorage::TYPE_SAVE, &pFileData, &FileSize, MAX_RESPONSE_BYTES);
				std::unique_ptr<void, decltype(&std::free)> FileData(pFileData, &std::free);
				if(State() == STATE_ABORTED)
					return;
				if(Read == IStorage::EReadFileResult::RESOURCE_ERROR)
				{
					m_Retry = true;
					return;
				}
				const auto *pBytes = static_cast<const unsigned char *>(FileData.get());
				if(Read != IStorage::EReadFileResult::SUCCESS || FileSize > MAX_RESPONSE_BYTES || !PngHeaderMatches(pBytes, FileSize))
				{
					m_InvalidHeader = Read == IStorage::EReadFileResult::SUCCESS && FileSize <= MAX_RESPONSE_BYTES;
					m_NeedDownload = true;
					return;
				}
				m_pData = std::shared_ptr<const unsigned char>(static_cast<unsigned char *>(FileData.release()), &std::free);
				m_Size = FileSize;
			}
			const auto Result = QmMapCover::DecodeAndComposeChecked(m_pData.get(), m_Size, "map_cover", m_Width, m_Height, m_Art, m_Image, nullptr, nullptr, this);
			m_Success = Result == QmMapCover::EPrepareResult::SUCCESS;
			m_Retry = Result == QmMapCover::EPrepareResult::RESOURCE_ERROR;
		}
		catch(const std::bad_alloc &)
		{
			m_Retry = true;
		}
		catch(const std::length_error &)
		{
			m_Retry = true;
		}
	}
};

CQmMapCovers::CQmMapCovers(TRequestFactory CreateRequest) :
	m_CreateRequest(CreateRequest != nullptr ? CreateRequest : HttpGet)
{
}

CQmMapCovers::~CQmMapCovers()
{
	CancelPending();
}

QmMapCover::SArt CQmMapCovers::StyleForUrl(const char *pUrl, ERole Role)
{
	QmMapCover::SArt Art;
	Art.m_Seed = QmMapCover::SeedForUrl(pUrl);
	if(Role == ERole::SUMMARY)
	{
		Art.m_SummaryBlur = true;
		Art.m_ImageFraction = 1.0f;
		Art.m_Shade = 1.0f;
		Art.m_CornerRadius = 0.0f;
	}
	else if(Role == ERole::DETAILS)
	{
		Art.m_Shade = 0.88f;
		Art.m_CornerRadius = 9.0f;
	}
	else
	{
		Art.m_Shade = 0.84f;
		Art.m_CornerRadius = 7.0f;
	}
	return Art;
}

void CQmMapCovers::ComposeSize(ERole Role, int *pWidth, int *pHeight)
{
	if(Role == ERole::SUMMARY)
	{
		*pWidth = SUMMARY_WIDTH;
		*pHeight = SUMMARY_HEIGHT;
	}
	else if(Role == ERole::DETAILS)
	{
		*pWidth = DETAILS_WIDTH;
		*pHeight = DETAILS_HEIGHT;
	}
	else
	{
		*pWidth = ROW_WIDTH;
		*pHeight = ROW_HEIGHT;
	}
}

void CQmMapCovers::Update(IHttp *pHttp, IEngine *pEngine, IGraphics *pGraphics, IStorage *pStorage, float Now)
{
	if(pHttp == nullptr || pEngine == nullptr || pGraphics == nullptr || pStorage == nullptr)
		return;
	if(m_ShutdownPending && pGraphics != m_pGraphics)
		return;
	CheckGraphicsGeneration(*pGraphics);
	m_pHttp = pHttp;
	m_pEngine = pEngine;
	m_pGraphics = pGraphics;
	m_pStorage = pStorage;
	if(Now < m_Now && !m_vFailedUntil.empty())
	{
		// 进服后 LocalTime 从头开始。保留每个 URL 尚未走完的冷却，不把上张地图的时长算进去。
		const float Offset = Now - m_Now;
		m_NextFailureExpiry += Offset;
		for(auto &Failure : m_vFailedUntil)
			Failure.second += Offset;
	}
	m_Now = Now;
	++m_Frame;
	if(!m_vFailedUntil.empty() && m_Now >= m_NextFailureExpiry)
	{
		m_NextFailureExpiry = m_Now + FAILURE_RETRY_SECONDS;
		for(auto It = m_vFailedUntil.begin(); It != m_vFailedUntil.end();)
		{
			if(It->second <= m_Now)
				It = m_vFailedUntil.erase(It);
			else
			{
				m_NextFailureExpiry = std::min(m_NextFailureExpiry, It->second);
				++It;
			}
		}
	}
	// 空闲时只更新时间，失败冷却仍可到期；不做读盘、下载或纹理操作。
	if(!Loading())
		return;

	try
	{
		if(m_ShutdownPending)
		{
			DrainTextures();
			return;
		}
		// 上帧已登记的纹理可能还在等待卸载旧项，先收尾再接纳新上传。
		EvictTextures();
		PollJobs();
		PollDownloads();
		StartQueued();
	}
	catch(const std::bad_alloc &)
	{
		// 各阶段在移交前保留来源，下一帧从现有 owner 继续。
	}
	catch(const std::length_error &)
	{
	}
}

bool CQmMapCovers::Get(const char *pUrl, ERole Role, SImage *pOut)
{
	if(pOut == nullptr)
		return false;
	*pOut = {};
	if(m_ShutdownPending)
		return false;
	if(!QmMapCover::ValidThumbnailUrl(pUrl))
		return false;

	try
	{
		const std::string_view Url(pUrl);
		const auto Entry = std::find_if(m_vEntries.begin(), m_vEntries.end(), [&](const SEntry &Item) { return Item.m_Key.Matches(Url, Role); });
		if(Entry != m_vEntries.end())
		{
			if(m_pGraphics && m_GraphicsResetVersion == m_pGraphics->GraphicsResourcesResetVersion() && m_pGraphics->IsTextureHandleAllocated(Entry->m_Texture))
			{
				Entry->m_LastUsedFrame = m_Frame;
				pOut->m_Texture = Entry->m_Texture;
				return true;
			}
			if(Role == ERole::SUMMARY)
				--m_Summaries;
			m_vEntries.erase(Entry);
		}

		// 队列本身记录请求身份。重复绘制只更新优先级，不分配字符串或重复提交。
		for(auto &Job : m_vJobs)
		{
			if(Job.m_Task.m_Key.m_Url != Url)
				continue;
			Job.m_Task.m_RequestedFrame = m_Frame;
			if(Role != ERole::ROW && Job.m_Task.m_Key.m_Role == ERole::ROW && !Job.m_Promoted &&
				Job.m_pJob->State() == IJob::STATE_QUEUED)
				Job.m_Promoted = m_pEngine->PromoteJob(*Job.m_pJob, IJob::EPriority::INTERACTIVE);
			if(Job.m_Task.m_Key.m_Role == Role)
				return false;
		}
		for(auto &Download : m_vDownloads)
		{
			if(Download.m_Task.m_Key.Matches(Url, Role))
			{
				Download.m_Task.m_RequestedFrame = m_Frame;
				return false;
			}
		}
		for(auto &Task : m_Queue)
		{
			if(Task.m_Key.Matches(Url, Role))
			{
				m_QueueOrderDirty |= Task.m_RequestedFrame != m_Frame;
				Task.m_RequestedFrame = m_Frame;
				return false;
			}
		}
		if(m_Queue.size() >= MAX_QUEUED)
			return false;

		SKey Key{pUrl, Role};
		if(m_vFailedUntil.contains(Key.m_Url))
			return false;
		char aCachePath[IO_MAX_PATH_LENGTH];
		if(!QmMapCover::ThumbnailCacheFileName(pUrl, aCachePath, sizeof(aCachePath)))
			return false;
		m_Queue.push_back({std::move(Key), aCachePath, m_Frame, false, {}, 0});
		m_QueueOrderDirty = true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	return false;
}

void CQmMapCovers::CancelPending()
{
	for(auto &Download : m_vDownloads)
	{
		if(Download.m_pRequest)
			Download.m_pRequest->Abort();
	}
	m_vDownloads.clear();
	for(auto &Job : m_vJobs)
	{
		if(Job.m_pJob)
			Job.m_pJob->Abort();
	}
	m_vJobs.clear();
	m_Queue.clear();
	m_QueueOrderDirty = false;
}

void CQmMapCovers::CheckGraphicsGeneration(IGraphics &Graphics)
{
	const auto Version = Graphics.GraphicsResourcesResetVersion();
	if(m_pGraphics != &Graphics || m_GraphicsResetVersion != Version)
	{
		// 设备已替换，旧编号可能已分配给别的纹理。只丢弃旧句柄，解码与下载仍可交给新设备。
		m_vEntries.clear();
		m_Summaries = 0;
		m_GraphicsResetVersion = Version;
	}
}

void CQmMapCovers::Shutdown(IGraphics *pGraphics)
{
	// 未卸载完的句柄仍属于旧设备，不能借重初始化后的接口收尾。
	if(m_ShutdownPending && pGraphics != m_pGraphics)
		return;
	CancelPending();
	m_vFailedUntil.clear();
	m_CacheFolderReady = false;
	if(pGraphics)
		CheckGraphicsGeneration(*pGraphics);
	m_pGraphics = pGraphics;
	m_ShutdownPending = pGraphics != nullptr && !m_vEntries.empty();
	if(pGraphics == nullptr)
	{
		m_vEntries.clear();
		m_Summaries = 0;
	}
	else
	{
		try
		{
			DrainTextures();
		}
		catch(const std::bad_alloc &)
		{
			return;
		}
		catch(const std::length_error &)
		{
			return;
		}
	}
	m_pGraphics = nullptr;
}

void CQmMapCovers::DrainTextures()
{
	while(!m_vEntries.empty())
	{
		m_pGraphics->UnloadTexture(&m_vEntries.back().m_Texture);
		if(m_vEntries.back().m_Key.m_Role == ERole::SUMMARY)
			--m_Summaries;
		m_vEntries.pop_back();
	}
	m_ShutdownPending = false;
}

bool CQmMapCovers::Loading() const
{
	return m_ShutdownPending || !m_Queue.empty() || !m_vJobs.empty() || !m_vDownloads.empty() ||
	       m_Summaries > MAX_SUMMARY_TEXTURES || m_vEntries.size() - m_Summaries > MAX_TEXTURES;
}

void CQmMapCovers::EnsureCacheFolder()
{
	if(m_pStorage == nullptr || m_CacheFolderReady)
		return;
	if(!m_pStorage->FolderExists(QmMapCover::CACHE_FOLDER, IStorage::TYPE_SAVE))
	{
		qm_storage::EnsureFolder(m_pStorage, QmMapCover::CACHE_FOLDER);
	}
	m_CacheFolderReady = m_pStorage->FolderExists(QmMapCover::CACHE_FOLDER, IStorage::TYPE_SAVE);
}

void CQmMapCovers::MarkFailed(const STask &Task, const char *pReason)
{
	// 完成冷却登记前保留原请求，分配失败时仍有来源可重试。
	log_debug("map_covers", "failed to prepare cover (%s): %s", pReason != nullptr ? pReason : "unknown", Task.m_Key.m_Url.c_str());
	const float Expiry = m_Now + FAILURE_RETRY_SECONDS;
	m_vFailedUntil.insert_or_assign(Task.m_Key.m_Url, Expiry);
	if(m_vFailedUntil.size() == 1 || Expiry < m_NextFailureExpiry)
		m_NextFailureExpiry = Expiry;
	m_Queue.remove_if([&](const STask &Queued) { return Queued.m_Key.m_Url == Task.m_Key.m_Url; });
}

void CQmMapCovers::PollJobs()
{
	// 最多六项。保持同优先级的提交顺序，让刚重选的封面先拿到上传槽。
	for(auto It = m_vJobs.begin(); It != m_vJobs.end(); ++It)
	{
		const auto Position = std::find_if(m_vJobs.begin(), It, [&](const SJob &Job) { return It->m_Task.Before(Job.m_Task); });
		std::rotate(Position, It, It + 1);
	}
	int Uploads = 0;
	for(size_t Index = 0; Index < m_vJobs.size();)
	{
		SJob &Job = m_vJobs[Index];
		if(!Job.m_pJob->Finished())
		{
			++Index;
			continue;
		}
		const auto State = Job.m_pJob->State();
		if(State == IJob::STATE_DONE && Job.m_pJob->m_NeedDownload)
		{
			// 检查长度或读取失败时保留现有文件，只有已读到的错误文件头才删除。
			if(Job.m_pJob->m_InvalidHeader)
			{
				m_pStorage->RemoveFile(Job.m_Task.m_CachePath.c_str(), IStorage::TYPE_SAVE);
				Job.m_pJob->m_InvalidHeader = false;
			}
			if(StartDownload(Job.m_Task))
				m_vJobs.erase(m_vJobs.begin() + Index);
			else
				++Index;
			continue;
		}
		if(State != IJob::STATE_DONE)
		{
			// 工作线程取消或异常未验证文件内容，不能把有效的缓存加入失败冷却。
			m_vJobs.erase(m_vJobs.begin() + Index);
			continue;
		}
		if(Job.m_pJob->m_Retry)
		{
			// 拒收或资源不足后的旧 job 不能再次入池；编码数据仍由旧 owner 保留。
			auto pRetry = std::make_shared<CComposeJob>(m_pStorage, Job.m_Task, Job.m_pJob->m_pData, Job.m_pJob->m_Size);
			try
			{
				if(m_pEngine->TryAddJob(pRetry))
				{
					Job.m_pJob = std::move(pRetry);
					Job.m_Promoted = false;
				}
			}
			catch(...)
			{
				pRetry->Abort();
				throw;
			}
			++Index;
			continue;
		}
		if(Job.m_pJob->m_Success)
		{
			if(Uploads >= MAX_UPLOADS_PER_FRAME)
			{
				++Index;
				continue;
			}
			const bool Uploaded = AddTexture(Job);
			++Uploads;
			if(!Uploaded)
			{
				++Index;
				continue;
			}
			// 同一 URL 的后续用途复用已验证的编码输入，保留各自的尺寸、拖尾和上传身份。
			for(auto &Queued : m_Queue)
			{
				if(Queued.m_Key.m_Url == Job.m_Task.m_Key.m_Url)
				{
					Queued.m_pSharedPng = Job.m_pJob->m_pData;
					Queued.m_PngSize = Job.m_pJob->m_Size;
				}
			}
			m_vJobs.erase(m_vJobs.begin() + Index);
			EvictTextures();
			continue;
		}
		// 解码或合成明确判定为无效输入，删除缓存后再冷却重试。
		if(!Job.m_FailureRecorded)
		{
			MarkFailed(Job.m_Task, "compose");
			Job.m_FailureRecorded = true;
		}
		if(m_pStorage != nullptr && !Job.m_Task.m_CachePath.empty())
			m_pStorage->RemoveFile(Job.m_Task.m_CachePath.c_str(), IStorage::TYPE_SAVE);
		m_vJobs.erase(m_vJobs.begin() + Index);
	}
}

void CQmMapCovers::PollDownloads()
{
	for(size_t Index = 0; Index < m_vDownloads.size();)
	{
		SDownload &Download = m_vDownloads[Index];
		if(Download.m_pRequest == nullptr || !Download.m_pRequest->Done())
		{
			++Index;
			continue;
		}

		unsigned char *pData = nullptr;
		size_t Length = 0;
		if(Download.m_pRequest->State() == EHttpState::DONE)
		{
			Download.m_pRequest->Result(&pData, &Length);
		}
		const bool Success = PngHeaderMatches(pData, Length) && Length <= static_cast<size_t>(MAX_RESPONSE_BYTES);
		if(Success)
		{
			if((int)m_vJobs.size() >= MAX_JOBS)
			{
				++Index;
				continue;
			}
			// Result 是借用。先备齐所有合成输入及登记容量，准备失败时不确认也不丢结果。
			SJob Prepared = PrepareComposeJob(Download.m_Task, std::shared_ptr<const unsigned char>(Download.m_pRequest, pData), Length);
			if(!Download.m_Validated)
			{
				Download.m_pRequest->OnValidation(true);
				Download.m_Validated = true;
			}
			if(Download.m_pRequest->State() == EHttpState::DONE)
			{
				if(!SubmitComposeJob(Prepared))
				{
					++Index;
					continue;
				}
				m_vDownloads.erase(m_vDownloads.begin() + Index);
				continue;
			}
		}
		MarkFailed(Download.m_Task, "download");
		if(!Download.m_Validated)
		{
			Download.m_pRequest->OnValidation(false);
			Download.m_Validated = true;
		}
		m_vDownloads.erase(m_vDownloads.begin() + Index);
	}
}

void CQmMapCovers::StartQueued()
{
	if(m_Queue.empty())
		return;
	EnsureCacheFolder();
	if(m_QueueOrderDirty)
	{
		// 稳定排序，同帧同用途仍按列表顺序处理。未再次请求的任务继续在空闲时完成。
		const auto Before = [](const STask &A, const STask &B) { return A.Before(B); };
		if(!std::is_sorted(m_Queue.begin(), m_Queue.end(), Before))
			m_Queue.sort(Before);
		m_QueueOrderDirty = false;
	}
	int Probes = 0;
	for(auto It = m_Queue.begin(); It != m_Queue.end();)
	{
		if(m_vJobs.size() >= MAX_JOBS)
			return;
		auto &Task = *It;
		const auto Active = std::find_if(m_vJobs.begin(), m_vJobs.end(), [&](const auto &Job) { return Job.m_Task.m_Key.m_Url == Task.m_Key.m_Url; });
		if(IsDownloading(Task.m_Key.m_Url) || Active != m_vJobs.end())
		{
			++It;
			continue;
		}
		if(!Task.m_pSharedPng && !Task.m_CacheMissing)
		{
			if(Probes >= MAX_READS_PER_FRAME)
				break;
			++Probes;
			Task.m_CacheMissing = !m_pStorage->FileExists(Task.m_CachePath.c_str(), IStorage::TYPE_SAVE);
		}
		if(Task.m_CacheMissing && !Task.m_pSharedPng)
		{
			// 下载槽满时跳过已确认缺失的文件，后面的本地命中仍可以解码。
			if(m_vDownloads.size() >= MAX_DOWNLOADS)
			{
				++It;
				continue;
			}
			if(!StartDownload(Task))
				return;
		}
		else
		{
			// 给已发出的下载留出合成位置，避免缓存失效时互相等待。
			if(m_vJobs.size() + m_vDownloads.size() >= MAX_JOBS)
				return;
			auto Job = PrepareComposeJob(Task, Task.m_pSharedPng, Task.m_PngSize);
			if(!SubmitComposeJob(Job))
				return;
		}
		It = m_Queue.erase(It);
	}
}

bool CQmMapCovers::StartDownload(const STask &Task)
{
	if(m_pHttp == nullptr || (int)m_vDownloads.size() >= MAX_DOWNLOADS)
		return false;
	m_vDownloads.reserve(m_vDownloads.size() + 1);
	SDownload Download{Task, {}};
	std::shared_ptr<IHttpRequest> pRequest(m_CreateRequest(Task.m_Key.m_Url.c_str()));
	if(!pRequest)
		return false;
	pRequest->Timeout(CTimeout{5000, 15000, 512, 10});
	pRequest->MaxResponseSize(MAX_RESPONSE_BYTES);
	pRequest->WriteToFileAndMemory(m_pStorage, Task.m_CachePath.c_str(), IStorage::TYPE_SAVE);
	// 先落在临时文件：只有确认是合法 PNG 才由 OnValidation(true) 移到缓存路径。
	pRequest->ValidateBeforeOverwrite(true);
	pRequest->LogProgress(HTTPLOG::FAILURE);
	Download.m_pRequest = pRequest;
	static_assert(std::is_nothrow_move_constructible_v<SDownload>);
	m_vDownloads.push_back(std::move(Download));
	// 从这里开始已有持久 owner。Run 即使异常退出也不能遗失可能已提交的请求。
	try
	{
		m_pHttp->Run(std::move(pRequest));
	}
	catch(...)
	{
		m_vDownloads.back().m_pRequest->Abort();
		// 已经登记，后续由下载表处理终态，调用方可以移除原队列项。
		return true;
	}
	return true;
}

CQmMapCovers::SJob CQmMapCovers::PrepareComposeJob(const STask &Task, std::shared_ptr<const unsigned char> pPngData, size_t PngSize)
{
	// 先把登记数组的容量备好；外部引擎接手后只允许无分配的所有权登记。
	m_vJobs.reserve(m_vJobs.size() + 1);
	return {Task, std::make_shared<CComposeJob>(m_pStorage, Task, std::move(pPngData), PngSize)};
}

bool CQmMapCovers::SubmitComposeJob(SJob &Job)
{
	try
	{
		if(!m_pEngine->TryAddJob(Job.m_pJob))
			return false;
	}
	catch(...)
	{
		Job.m_pJob->Abort();
		throw;
	}
	static_assert(std::is_nothrow_move_constructible_v<SJob>);
	m_vJobs.push_back(std::move(Job));
	return true;
}

bool CQmMapCovers::AddTexture(SJob &Job)
{
	if(Job.m_pJob->m_Image.m_pData == nullptr)
	{
		Job.m_pJob->m_Retry = true;
		return false;
	}
	// 元数据与容量必须在上传接受前备齐；接受后只移动登记句柄。
	SEntry Entry{Job.m_Task.m_Key, {}, m_Frame};
	if(m_vEntries.size() == m_vEntries.capacity())
	{
		// 先登记新纹理再淘汰旧项，容量最多多留一个位置。滚动时无需为每一行搬移整个列表。
		constexpr size_t Limit = MAX_TEXTURES + MAX_SUMMARY_TEXTURES + 1;
		m_vEntries.reserve(std::min(Limit, std::max<size_t>(8, m_vEntries.size() * 2)));
	}
	SGraphicsUploadRelease Release{};
	IGraphics::CTextureHandle Texture;
	if(!m_pGraphics->TryLoadTextureRawMoveOwned(Job.m_pJob->m_Image, 0, "qm_map_cover", Release, Texture))
		return false;
	if(!Texture.IsValid() || Texture.IsNullTexture())
	{
		// 已消费但没有可用句柄：编码输入仍保留，可重新合成而不把缓存标坏。
		Job.m_pJob->m_Retry = true;
		return false;
	}
	Entry.m_Texture = Texture;
	static_assert(std::is_nothrow_move_constructible_v<SEntry>);
	m_vEntries.push_back(std::move(Entry));
	if(Job.m_Task.m_Key.m_Role == ERole::SUMMARY)
		++m_Summaries;
	return true;
}

void CQmMapCovers::EvictTextures()
{
	// 完整封面独立保留两张，列表滚动不会逐出正在显示的结算背景。
	while(m_Summaries > MAX_SUMMARY_TEXTURES)
	{
		auto Oldest = m_vEntries.end();
		for(auto It = m_vEntries.begin(); It != m_vEntries.end(); ++It)
		{
			if(It->m_Key.m_Role == ERole::SUMMARY && (Oldest == m_vEntries.end() || It->m_LastUsedFrame < Oldest->m_LastUsedFrame))
				Oldest = It;
		}
		if(m_pGraphics != nullptr)
			m_pGraphics->UnloadTexture(&Oldest->m_Texture);
		m_vEntries.erase(Oldest);
		--m_Summaries;
	}
	while(m_vEntries.size() > MAX_TEXTURES + m_Summaries)
	{
		auto Oldest = std::min_element(m_vEntries.begin(), m_vEntries.end(), [](const SEntry &A, const SEntry &B) {
			if((A.m_Key.m_Role == ERole::SUMMARY) != (B.m_Key.m_Role == ERole::SUMMARY))
				return A.m_Key.m_Role != ERole::SUMMARY;
			return A.m_LastUsedFrame < B.m_LastUsedFrame;
		});
		if(Oldest == m_vEntries.end())
			return;
		if(m_pGraphics != nullptr)
			m_pGraphics->UnloadTexture(&Oldest->m_Texture);
		m_vEntries.erase(Oldest);
	}
}

bool CQmMapCovers::IsDownloading(std::string_view Url) const
{
	return std::any_of(m_vDownloads.begin(), m_vDownloads.end(), [&](const SDownload &Item) { return Item.m_Task.m_Key.m_Url == Url; });
}
