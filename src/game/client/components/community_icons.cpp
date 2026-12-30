#include "community_icons.h"

#include <base/log.h>
#include <base/str.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/components/countryflags.h>
#include <game/client/components/qmclient/community_icon_image.h>
#include <game/client/ui.h>

static constexpr size_t MAX_CONCURRENT_ICON_DOWNLOADS = 4;
static constexpr char COMMUNITY_ICON_EXTENSION[] = ".png";

CCommunityIcons::CAbstractCommunityIconJob::CAbstractCommunityIconJob(IStorage *pStorage, const char *pCommunityId, int StorageType) :
	m_pStorage(pStorage),
	m_StorageType(StorageType)
{
	str_copy(m_aCommunityId, pCommunityId);
}

CCommunityIcons::CCommunityIconDownloadJob::CCommunityIconDownloadJob(IStorage *pStorage, const char *pCommunityId, const char *pUrl, const SHA256_DIGEST &Sha256) :
	CAbstractCommunityIconJob(pStorage, pCommunityId, IStorage::TYPE_SAVE)
{
	m_Sha256 = Sha256;
	m_pHttpRequest = std::shared_ptr<IHttpRequest>(CreateHttpRequest(pUrl));
	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "communityicons/%s%s", m_aCommunityId, COMMUNITY_ICON_EXTENSION);
	m_pHttpRequest->WriteToFileAndMemory(pStorage, aPath, IStorage::TYPE_SAVE);
	m_pHttpRequest->ValidateBeforeOverwrite(true);
	m_pHttpRequest->ExpectSha256(Sha256);
	m_pHttpRequest->MaxResponseSize(qm_community_icons::MAX_FILE_BYTES);
	// Keep icon downloads bounded so broken remote endpoints can't hang forever.
	m_pHttpRequest->Timeout(CTimeout{10000, 30000, 500, 10});
	// 哈希变化时也要重新下载，不能只比较本地文件时间。
	m_pHttpRequest->SkipByFileTime(false);
	m_pHttpRequest->LogProgress(HTTPLOG::FAILURE);
}

void CCommunityIcons::CCommunityIconLoadJob::Run()
{
	if(State() == STATE_ABORTED)
		return;
	if(m_pResponse)
	{
		m_Success = qm_community_icons::LoadResponseImage(*m_pResponse, ImageInfo(), ImageInfoGrayscale(), m_Sha256) == qm_community_icons::ELoadResult::LOADED;
		if(!m_Success)
			log_error("menus/browser", "Failed to decode downloaded community icon '%s'", m_aCommunityId);
	}
	else
		m_Success = LoadFile();
	if(m_Success && State() != STATE_ABORTED)
		m_Shared = qm_community_icons::DiscardDuplicateGrayscale(ImageInfo(), ImageInfoGrayscale());
}

CCommunityIcons::CCommunityIconLoadJob::CCommunityIconLoadJob(IStorage *pStorage, const char *pCommunityId, int StorageType, std::shared_ptr<IHttpRequest> pResponse) :
	CAbstractCommunityIconJob(pStorage, pCommunityId, StorageType),
	m_pResponse(std::move(pResponse))
{
	Abortable(true);
}

std::shared_ptr<CCommunityIcons::CCommunityIconLoadJob> CCommunityIcons::CCommunityIconLoadJob::Retry() const
{
	return std::make_shared<CCommunityIconLoadJob>(m_pStorage, m_aCommunityId, m_StorageType, m_pResponse);
}

int CCommunityIcons::FileScan(const char *pName, int IsDir, int DirType, void *pUser)
{
	const char *pExtension = COMMUNITY_ICON_EXTENSION;
	CCommunityIcons *pSelf = static_cast<CCommunityIcons *>(pUser);
	if(IsDir || !str_endswith(pName, pExtension) || str_length(pName) - str_length(pExtension) >= (int)CServerInfo::MAX_COMMUNITY_ID_LENGTH)
		return 0;

	char aCommunityId[CServerInfo::MAX_COMMUNITY_ID_LENGTH];
	str_truncate(aCommunityId, sizeof(aCommunityId), pName, str_length(pName) - str_length(pExtension));

	if(!pSelf->QueueLoadJob(aCommunityId, DirType))
		log_warn("menus/browser", "Could not queue cached community icon '%s'", aCommunityId);
	return 0;
}

bool CCommunityIcons::QueueLoadJob(const char *pCommunityId, int StorageType, std::shared_ptr<IHttpRequest> pResponse)
{
	return m_CommunityIconLoadJobs.Enqueue([&] { return std::make_shared<CCommunityIconLoadJob>(Storage(), pCommunityId, StorageType, std::move(pResponse)); });
}

const CCommunityIcon *CCommunityIcons::Find(const char *pCommunityId)
{
	return m_FrameLookup.Find(pCommunityId, [this](const char *pId) { return m_Icons.Find(pId); });
}

bool CCommunityIcons::CCommunityIconLoadJob::LoadFile()
{
	char aPath[IO_MAX_PATH_LENGTH];
	str_format(aPath, sizeof(aPath), "communityicons/%s%s", m_aCommunityId, COMMUNITY_ICON_EXTENSION);
	qm_community_icons::CBoundedFileReader Reader(*m_pStorage);
	const auto Result = qm_community_icons::LoadImage(Reader, aPath, m_StorageType, ImageInfo(), ImageInfoGrayscale(), m_Sha256);
	if(Result == qm_community_icons::ELoadResult::LOADED)
		return true;
	const char *pReason;
	switch(Result)
	{
	case qm_community_icons::ELoadResult::READ_FAILED: pReason = Reader.TooLarge() ? "file exceeds icon byte limit" : "could not read file"; break;
	case qm_community_icons::ELoadResult::DECODE_FAILED: pReason = "could not decode PNG"; break;
	case qm_community_icons::ELoadResult::FORMAT_UNSUPPORTED: pReason = "must be an RGBA image"; break;
	case qm_community_icons::ELoadResult::COPY_FAILED: pReason = "could not copy image data"; break;
	default: pReason = "image processing failed"; break;
	}
	log_error("menus/browser", "Failed to load community icon from '%s': %s", aPath, pReason);
	return false;
}

bool CCommunityIcons::LoadFinish(const char *pCommunityId, CImageInfo &Info, CImageInfo &InfoGrayscale, const SHA256_DIGEST &Sha256)
{
	const auto Result = m_Icons.Publish(Graphics(), pCommunityId, Sha256, Info, InfoGrayscale);
	if(Result == qm_community_icons::EPublishResult::DEFERRED)
		return false;
	if(Result == qm_community_icons::EPublishResult::BUDGET_EXCEEDED)
		log_warn("menus/browser", "Community icon '%s' exceeds texture pixel budget; keeping previous icon", pCommunityId);
	else if(Result == qm_community_icons::EPublishResult::FAILED)
		log_warn("menus/browser", "Could not upload community icon '%s'; keeping previous icon", pCommunityId);
	else
		log_trace("menus/browser", "Loaded community icon '%s'", pCommunityId);
	return true;
}

void CCommunityIcons::Render(const CCommunityIcon *pIcon, CUIRect Rect, bool Active, float AlphaMul, int64_t CustomStartTime)
{
	if(pIcon == nullptr)
		return;
	Rect.VMargin(Rect.w / 2.0f - Rect.h, &Rect);
	// 与语言列表国旗、主题列表图标共用同一套弹性缩放入场。
	// 列表单元格自带 CustomStartTime 时按该时间输出但不推进共享纹理的自动入场进度；
	// 测量趟只读，避免预布局/背景渲染提前推进或吞掉入场动画。
	float Scale = 1.0f;
	float Fade = 1.0f;
	if(!Ui()->MeasurementOnly())
	{
		const int64_t Now = time_get();
		const int64_t Frequency = std::max<int64_t>(1, time_freq());
		const int MotionLevel = g_Config.m_QmUiMotionLevel;
		const bool Reappeared = pIcon->m_LastRenderTimestamp <= 0 || Now - pIcon->m_LastRenderTimestamp >= (int64_t)(COUNTRY_FLAG_ANIM_REAPPEAR_GAP * Frequency);
		pIcon->m_LastRenderTimestamp = Now;
		if(MotionLevel <= 0)
		{
			pIcon->m_AnimStart = 0;
		}
		else
		{
			if(CustomStartTime <= 0 && Reappeared)
				pIcon->m_AnimStart = Now;
			const int64_t AnimationStart = CustomStartTime > 0 ? CustomStartTime : pIcon->m_AnimStart;
			if(AnimationStart > 0)
			{
				if(Now < AnimationStart)
				{
					Scale = 0.0f;
					Fade = 0.0f;
				}
				else
				{
					const auto EntryParams = ResolveCountryFlagEntryParams(MotionLevel);
					const float Elapsed = (Now - AnimationStart) / (float)Frequency;
					if(Elapsed < EntryParams.m_Duration)
					{
						const float Progress = Elapsed / EntryParams.m_Duration;
						Scale = ComputeCountryFlagEntryScale(Progress, EntryParams.m_Overshoot);
						Fade = ComputeCountryFlagEntryAlpha(Progress);
					}
				}
			}
		}
	}
	if(Fade <= 0.001f || Scale <= 0.001f)
		return;

	float RenderX, RenderY, RenderW, RenderH;
	ComputeCountryFlagEntryRect(Rect.x, Rect.y, Rect.w, Rect.h, Scale, RenderX, RenderY, RenderW, RenderH);
	Graphics()->WrapClamp();
	Graphics()->TextureSet(pIcon->Texture(Active));
	Graphics()->QuadsBegin();
	// AlphaMul 供列表行淡入使用（裸纹理 quad 不经过 CUi 的显隐系数）。
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, (Active ? 1.0f : 0.5f) * std::clamp(AlphaMul, 0.0f, 1.0f) * Fade);
	IGraphics::CQuadItem QuadItem(RenderX, RenderY, RenderW, RenderH);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
	Graphics()->WrapNormal();
}

void CCommunityIcons::CancelPending()
{
	m_FrameLookup.Reset();
	m_IconScan.Reset();
	m_ScanPreparationFailed = false;
	// 正在解码的作业只借用引擎存储，自持响应和像素，不再访问菜单或在工作线程发布。
	m_CommunityIconLoadJobs.CancelSubmitted([](const auto &pJob) { pJob->Abort(); });
	for(const auto &pJob : m_CommunityIconDownloadJobs)
		if(!pJob->HttpRequest()->Done())
			pJob->HttpRequest()->Abort();
	m_CommunityIconDownloadJobs.clear();
}

void CCommunityIcons::Load()
{
	CancelPending();
	if(!m_Icons.Clear(Graphics()))
		log_warn("menus/browser", "Could not release community icon textures; retaining handles");
	Storage()->ListDirectory(IStorage::TYPE_ALL, "communityicons", FileScan, this);
}

void CCommunityIcons::Shutdown()
{
	CancelPending();
	if(!m_Icons.Clear(Graphics()))
		log_warn("menus/browser", "Could not release community icon textures at shutdown");
}

void CCommunityIcons::Update()
{
	// Drain 重试删除时也可能移动幸存图标，不能等到上传成功后再清理。
	m_FrameLookup.Reset();
	if(!m_Icons.Drain(Graphics()))
	{
		if(!m_CleanupFailed)
			log_warn("menus/browser", "Could not release retired community icon textures; retrying later");
		m_CleanupFailed = true;
		return;
	}
	m_CleanupFailed = false;
	// 连续完成的下载一起进入有界解码队列，仍按原来的先后次序校验、每帧最多发布一个。
	bool RegistrationFailed = false;
	while(!m_CommunityIconDownloadJobs.empty())
	{
		const auto &pJob = m_CommunityIconDownloadJobs.front();
		const auto pRequest = pJob->HttpRequest();
		if(!pRequest->Done())
			break;
		if(pRequest->State() == EHttpState::DONE)
		{
			// 摘要命中时 HTTP 没有候选正文，仍从已有缓存解码。
			const auto pResponse = pRequest->StatusCode() == 0 ? nullptr : pRequest;
			if(!QueueLoadJob(pJob->CommunityId(), IStorage::TYPE_SAVE, pResponse))
			{
				RegistrationFailed = true;
				break;
			}
		}
		m_CommunityIconDownloadJobs.pop_front();
	}

	m_CommunityIconLoadJobs.SubmitDecodes([this](const auto &pJob) { return Engine()->TryAddJob(pJob); });
	if(const auto pJob = m_CommunityIconLoadJobs.SubmittedFront(); pJob && pJob->Finished())
	{
		const auto pResponse = pJob->TakeResponse();
		const bool Decoded = pJob->State() == IJob::STATE_DONE && pJob->Success();
		if(AcceptLoadResult(Decoded, pResponse.get(), ServerBrowser()->DDNetInfoAvailable(), ServerBrowser()->Community(pJob->CommunityId()), pJob->Sha256()))
		{
			if(!LoadFinish(pJob->CommunityId(), pJob->ImageInfo(), pJob->ImageInfoGrayscale(), pJob->Sha256()))
				return;
		}
		m_CommunityIconLoadJobs.PopFront();
	}

	// 先消费已完成的解码任务，再按最新社区信息安排下载。
	if(RegistrationFailed || !m_CommunityIconLoadJobs.Empty() || !ServerBrowser()->DDNetInfoAvailable())
		return;
	const auto InfoSha256 = ServerBrowser()->DDNetInfoSha256();
	if(!InfoSha256.has_value())
		return;
	const bool Changed = !m_IconScan.Matches(InfoSha256.value());
	if(!Changed && !m_IconScan.Pending())
		return;
	if(Changed && !m_IconScan.Prepare(InfoSha256.value(), ServerBrowser()->Communities()))
	{
		if(!m_ScanPreparationFailed)
			log_warn("menus/browser", "Could not prepare community icon scan; retrying later");
		m_ScanPreparationFailed = true;
		return;
	}
	m_ScanPreparationFailed = false;

	if(Changed && !m_Icons.Prune(ServerBrowser()->Communities(), Graphics()))
		return;

	const auto SkipDownload = [&](const qm_community_icons::SRequest &Request) {
		if(m_Icons.IsCurrent(Request.m_aId, Request.m_Sha256))
			return true;

		char aFilename[CServerInfo::MAX_COMMUNITY_ID_LENGTH + sizeof(COMMUNITY_ICON_EXTENSION) - 1];
		str_format(aFilename, sizeof(aFilename), "%s%s", Request.m_aId, COMMUNITY_ICON_EXTENSION);
		if(Request.m_aId[0] && str_valid_filename(aFilename))
			return false;

		// 仅跳过当前项，不占用并发下载名额。
		log_warn("menus/browser", "Skipping community icon download: invalid cache filename");
		return true;
	};
	const auto FindActive = [&](const qm_community_icons::SRequest &Request) {
		const auto Existing = std::find_if(m_CommunityIconDownloadJobs.begin(), m_CommunityIconDownloadJobs.end(), [&](const auto &pJob) {
			return str_comp(pJob->CommunityId(), Request.m_aId) == 0;
		});
		if(Existing == m_CommunityIconDownloadJobs.end())
			return qm_community_icons::EActive::NONE;
		return Request.Matches((*Existing)->CommunityId(), (*Existing)->HttpRequest()->Url(), (*Existing)->Sha256()) ? qm_community_icons::EActive::SAME : qm_community_icons::EActive::OTHER;
	};
	const auto Start = [&](const qm_community_icons::SRequest &Request) {
		return qm_community_icons::ObserveAndSubmit(m_CommunityIconDownloadJobs, [&] { return std::make_shared<CCommunityIconDownloadJob>(Storage(), Request.m_aId, Request.m_aUrl, Request.m_Sha256); }, [this](const auto &pJob) {
				Http()->Run(pJob->HttpRequest());
				return true; });
	};
	m_IconScan.Pump(m_CommunityIconDownloadJobs.size(), MAX_CONCURRENT_ICON_DOWNLOADS, SkipDownload, FindActive, Start);
}
