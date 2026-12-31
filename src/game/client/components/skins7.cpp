/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "skins7.h"

#include "menus.h"

#include <base/color.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/external/json-parser/json.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/localization.h>
#include <engine/shared/protocol7.h>
#include <engine/storage.h>

#include <generated/client_data7.h>

#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_skin_outline.h>
#include <game/client/components/qmclient/skin7_save.h>
#include <game/client/components/qmclient/skin_load_budget.h>
#include <game/client/components/qmclient/skin_part_plan.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

const char *const CSkins7::ms_apSkinPartNamesLocalized[protocol7::NUM_SKINPARTS] = {Localizable("Body", "skins"), Localizable("Marking", "skins"), Localizable("Decoration", "skins"), Localizable("Hands", "skins"), Localizable("Feet", "skins"), Localizable("Eyes", "skins")};

char *CSkins7::ms_apSkinNameVariables[NUM_DUMMIES] = {nullptr};
char *CSkins7::ms_apSkinVariables[NUM_DUMMIES][protocol7::NUM_SKINPARTS] = {{nullptr}};
int *CSkins7::ms_apUCCVariables[NUM_DUMMIES][protocol7::NUM_SKINPARTS] = {{nullptr}};
int unsigned *CSkins7::ms_apColorVariables[NUM_DUMMIES][protocol7::NUM_SKINPARTS] = {{nullptr}};

#define SKINS_DIR "skins7"

// TODO: uncomment
// const float MIN_EYE_BODY_COLOR_DIST = 80.f; // between body and eyes (LAB color space)

// 六个部件各自的描边：从原图取「填充 + 描边」两个素材生成遮罩，供 sixup 渲染按部件画描边。
static std::shared_ptr<CQmSkinOutline> CreateSkinPartOutline(const CImageInfo &Image, int Part)
{
	if(Part == protocol7::SKINPART_BODY)
		return QmCreateSkinOutline(Image, client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_BODY], client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_BODY_OUTLINE], vec2(64, 64));
	if(Part == protocol7::SKINPART_FEET)
		return QmCreateSkinOutline(Image, client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_FOOT], client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_FOOT_OUTLINE], vec2(64.0f / 2.1f, 64.0f / 2.1f));
	if(Part == protocol7::SKINPART_DECORATION)
		return QmCreateSkinOutline(Image, client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_DECORATION], client_data7::g_pData->m_aSprites[client_data7::SPRITE_TEE_DECORATION_OUTLINE], vec2(64, 64));
	return nullptr;
}
// 六人皮肤按部件拆成独立图片：这里把每个部件用到的素材缩成 CPU 副本供聊天导出复用。
static std::shared_ptr<const QmChatAvatar::SSource> CreateChatAvatarPartSource(const CImageInfo &Image, int Part)
{
	using namespace QmChatAvatar;
	if(Part == protocol7::SKINPART_HANDS)
		return nullptr;
	auto pSource = std::make_shared<SSource>();
	const auto Copy = [&](ESprite Target, int Sprite) {
		pSource->m_aSprites[Target] = CopySprite(Image, client_data7::g_pData->m_aSprites[Sprite]);
	};
	switch(Part)
	{
	case protocol7::SKINPART_BODY:
		Copy(BODY, client_data7::SPRITE_TEE_BODY);
		Copy(BODY_OUTLINE, client_data7::SPRITE_TEE_BODY_OUTLINE);
		Copy(SHADOW, client_data7::SPRITE_TEE_BODY_SHADOW);
		Copy(UPPER_OUTLINE, client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
		break;
	case protocol7::SKINPART_FEET:
		Copy(FEET, client_data7::SPRITE_TEE_FOOT);
		Copy(FEET_OUTLINE, client_data7::SPRITE_TEE_FOOT_OUTLINE);
		break;
	case protocol7::SKINPART_EYES:
		Copy(EYES, client_data7::SPRITE_TEE_EYES_NORMAL);
		break;
	case protocol7::SKINPART_MARKING:
		Copy(MARKING, client_data7::SPRITE_TEE_MARKING);
		break;
	case protocol7::SKINPART_DECORATION:
		Copy(DECORATION, client_data7::SPRITE_TEE_DECORATION);
		Copy(DECORATION_OUTLINE, client_data7::SPRITE_TEE_DECORATION_OUTLINE);
		break;
	default:
		return nullptr;
	}
	return pSource;
}

static void PrepareSkinPartVisuals(CSkins7::CSkinPartLoadJob::SResult &Result)
{
	Result.m_QmSkinOutline = CreateSkinPartOutline(Result.m_OriginalImage, Result.m_PartType);
	Result.m_pChatAvatarOriginal = CreateChatAvatarPartSource(Result.m_OriginalImage, Result.m_PartType);
	Result.m_pChatAvatarColorable = Result.m_SharedTexture ? Result.m_pChatAvatarOriginal : CreateChatAvatarPartSource(Result.m_GrayscaleImage, Result.m_PartType);
}

void CSkins7::CSkinPart::ApplyTo(CTeeRenderInfo::CSixup &SixupRenderInfo) const
{
	SixupRenderInfo.m_aOriginalTextures[m_Type] = m_OriginalTexture;
	SixupRenderInfo.m_aColorableTextures[m_Type] = m_ColorableTexture;
	SixupRenderInfo.m_apQmSkinOutlines[m_Type] = m_QmSkinOutline;
	SixupRenderInfo.m_apChatAvatarOriginal[m_Type] = m_pChatAvatarOriginal;
	SixupRenderInfo.m_apChatAvatarColorable[m_Type] = m_pChatAvatarColorable;
	if(m_Type == protocol7::SKINPART_BODY)
	{
		SixupRenderInfo.m_BloodColor = m_BloodColor;
	}
}

bool CSkins7::CSkinPart::operator<(const CSkinPart &Other) const
{
	return str_comp_nocase(m_aName, Other.m_aName) < 0;
}

bool CSkins7::CSkin::operator==(const CSkin &Other) const
{
	return str_comp(m_aName, Other.m_aName) == 0;
}

bool CSkins7::IsSpecialSkin(const char *pName)
{
	return str_startswith(pName, "x_") != nullptr;
}

std::shared_ptr<CQmSkinPartScan> CSkins7::CreateScan()
{
	CQmSkinPartScan::TSelection Selection;
	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
	{
		for(const auto &aPlayer : ms_apSkinVariables)
			if(aPlayer[Part] && aPlayer[Part][0])
				Selection[Part].emplace(aPlayer[Part]);
	}
	for(const auto &Player : GameClient()->m_aClients)
	{
		if(!Player.m_Active || !Player.m_pSkinInfo)
			continue;
		const auto &Descriptor = Player.m_pSkinInfo->SkinDescriptor();
		if(Descriptor.m_Flags & CSkinDescriptor::FLAG_SEVEN)
		{
			for(const auto &Sixup : Descriptor.m_aSixup)
				for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
					if(Sixup.m_aaSkinPartNames[Part][0])
						Selection[Part].emplace(Sixup.m_aaSkinPartNames[Part]);
		}
	}
	return std::make_shared<CQmSkinPartScan>(Storage(), std::move(Selection), Config()->m_Debug != 0);
}

void CSkins7::ProcessCompletedJobs()
{
	if(!m_Loading || m_RefreshRequest.IsPending() || !m_pSkinInfoJob || !m_pSkinInfoJob->Finished() || !m_Device->m_Retirement.IsEmpty())
		return;
	const auto Begin = time_get_nanoseconds();
	if(!m_pSkinInfoJob->Succeeded())
	{
		std::shared_ptr<CQmSkin7InfoJob> pFailed = std::move(m_pSkinInfoJob);
		m_RefreshRequest.RetryFailedScan(pFailed, m_LoadCompletion, Begin);
		return;
	}
	// 后台扫描的结果分帧入队；文件多时不能一次创建全部任务阻塞输入。
	const auto &Parts = m_pSkinInfoJob->Requests();
	auto &UploadLimiter = *GameClient()->GpuUploadLimiter();
	// 每个部件需要两次上传。按约两帧的容量提前解码，避免目录越大时积压越多双份像素。
	const size_t MaxPending = static_cast<size_t>(std::clamp(UploadLimiter.MaxUploadsPerFrame(), 8, 64));
	int Scheduled = 0;
	while(m_NextPart < Parts.size() && m_PendingSkinPartJobs.size() < MaxPending &&
		QmSkinCanFinalize(Scheduled, time_get_nanoseconds() - Begin, std::chrono::milliseconds(1)))
	{
		const auto First = m_NextPart;
		const auto Before = m_PendingSkinPartJobs.size();
		if(!QmTryQueueNextSkin7Part(Parts, m_NextPart, m_PendingSkinPartJobs, *Engine(), [this](const auto &Part) {
			   char aFilename[IO_MAX_PATH_LENGTH];
			   str_format(aFilename, sizeof(aFilename), SKINS_DIR "/%s/%s", ms_apSkinPartNames[Part.m_Part], Part.m_aFile);
			   const int Flags = (IsSpecialSkin(Part.m_aFile) ? SKINFLAG_SPECIAL : 0) | (Part.m_StorageType != IStorage::TYPE_SAVE ? SKINFLAG_STANDARD : 0);
			   return std::make_shared<CSkinPartLoadJob>(aFilename, Part.m_aName, Storage(), Part.m_StorageType, Part.m_Part, Flags, PrepareSkinPartVisuals); }, MaxPending - Before, Begin + std::chrono::milliseconds(1)))
			break;
		// 已接收前缀和跟踪队列一一对应。只有当前角色及默认部件可以越过后台预取。
		for(size_t i = First; i < m_NextPart; ++i)
		{
			const auto &pJob = m_PendingSkinPartJobs[Before + (i - First)];
			if(!Parts[i].m_Visible)
				m_pSkinInfoJob->TrackQueued(i, pJob);
			else if(pJob->State() == IJob::STATE_QUEUED)
				Engine()->PromoteJob(*pJob, IJob::EPriority::INTERACTIVE);
		}
		++Scheduled;
	}
	// GPU 句柄只能在主线程创建，读盘和解码已由描述任务完成。
	// 1ms 是批处理软预算，单次驱动上传无法抢占，上传后不再开始超预算的下一项。
	using ECompletion = CQmSkin7PartPublisher::ECompletion;
	while(m_NextAccessory < 2 && time_get_nanoseconds() - Begin < std::chrono::milliseconds(1))
	{
		const char *pSkippedAccessory = nullptr;
		if(!m_pSkinInfoJob->PublishNextAccessory(m_NextAccessory, [&](const CImageInfo &Image, bool Hat) {
			   const char *pName = Hat ? "skins7/xmas_hat.png" : "skins7/bot.png";
			   const auto Completion = CQmSkin7PartPublisher::PublishWithRetry(UploadLimiter, m_FailedAccessoryUploadAttempts, [&] {
				   return m_Device->m_Publisher.TryPublishAccessory(Image, Hat ? m_XmasHatTexture : m_BotTexture, *Graphics(), UploadLimiter, pName);
			   });
			   if(Completion == ECompletion::SKIPPED)
				   pSkippedAccessory = pName;
			   return Completion != ECompletion::DEFERRED;
		   }))
			break;
		m_FailedAccessoryUploadAttempts = 0;
		if(pSkippedAccessory)
		{
			try
			{
				log_warn("skins7", "Skipping accessory '%s' after repeated upload failures", pSkippedAccessory);
			}
			catch(...)
			{
			}
		}
	}

	auto Iter = m_PendingSkinPartJobs.begin();
	while(Iter != m_PendingSkinPartJobs.end() && time_get_nanoseconds() - Begin < std::chrono::milliseconds(1))
	{
		auto &pJob = *Iter;
		if(!pJob->IsCompleted())
		{
			++Iter;
			continue;
		}

		char aLoadedName[24] = "";
		int LoadedPart = -1;
		bool Skipped = false;
		if(!pJob->PublishResult([&](const CSkinPartLoadJob::SResult &Result) {
			   const auto Completion = CQmSkin7PartPublisher::PublishWithRetry(UploadLimiter, pJob->m_FailedUploadAttempts, [&] {
				   return m_Device->m_Publisher.TryPublish(Result, m_avSkinParts[Result.m_PartType], *Graphics(), UploadLimiter);
			   });
			   if(Completion == ECompletion::DEFERRED)
				   return false;
			   str_copy(aLoadedName, Result.m_aName);
			   LoadedPart = Result.m_PartType;
			   Skipped = Completion == ECompletion::SKIPPED;
			   return true;
		   }))
			break;

		if(LoadedPart >= 0 && !Skipped)
			m_pSkinInfoJob->Record(LoadedPart, aLoadedName, m_avSkinParts[LoadedPart].size() - 1);

		// 诊断失败不能回滚已提交部件，也不能让同一任务再次上传。
		if(LoadedPart >= 0 && (Skipped || Config()->m_Debug))
		{
			try
			{
				if(Skipped)
					log_warn("skins7", "Skipping skin part '%s/%s' after repeated upload failures", CSkins7::ms_apSkinPartNames[LoadedPart], aLoadedName);
				else
					log_trace("skins7", "Loaded skin part '%s/%s'", CSkins7::ms_apSkinPartNames[LoadedPart], aLoadedName);
			}
			catch(...)
			{
			}
		}

		Iter = m_PendingSkinPartJobs.erase(Iter);
	}

	if(m_NextPart == Parts.size() && m_NextAccessory == 2 && m_PendingSkinPartJobs.empty() && m_Loading && time_get_nanoseconds() - Begin < std::chrono::milliseconds(1))
	{
		if(!RebuildSkins())
			return;
		m_LoadCompletion.Complete(m_Loading, m_ResourceLifecycle, m_LastRefreshTime, time_get_nanoseconds(), [this] {
			if(QmPerfEnabled())
			{
				char aPayload[96];
				str_format(aPayload, sizeof(aPayload), "event=resource_load_complete skins=%zu", m_vSkins.size());
				QmPerfLogPayloadForce("perf/skins7", aPayload, Client());
			}
		});
	}
}

bool CSkins7::RebuildSkins()
{
	// 描述排序和颜色解读已完成。上传结束后部件地址稳定，主线程仅绑定成功发布的槽。
	const auto Begin = time_get_nanoseconds();
	const size_t Count = m_pSkinInfoJob->DescriptorCount();
	try
	{
		m_vSkins.reserve(Count);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	int Processed = 0;
	while(m_NextSkin < Count && QmSkinCanFinalize(Processed, time_get_nanoseconds() - Begin, std::chrono::milliseconds(1)))
	{
		m_vSkins.push_back(m_pSkinInfoJob->Bind(m_NextSkin, m_avSkinParts, [this](int Part) { return FindDefaultSkinPart(Part); }));
		++m_NextSkin;
		++Processed;
	}
	if(m_NextSkin != Count)
		return false;
	m_pSkinInfoJob->FinishBinding();
	return true;
}

void CSkins7::OnInit()
{
	int Dummy = 0;
	ms_apSkinNameVariables[Dummy] = Config()->m_ClPlayer7Skin;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_BODY] = Config()->m_ClPlayer7SkinBody;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_MARKING] = Config()->m_ClPlayer7SkinMarking;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_DECORATION] = Config()->m_ClPlayer7SkinDecoration;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_HANDS] = Config()->m_ClPlayer7SkinHands;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_FEET] = Config()->m_ClPlayer7SkinFeet;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_EYES] = Config()->m_ClPlayer7SkinEyes;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_BODY] = &Config()->m_ClPlayer7UseCustomColorBody;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_MARKING] = &Config()->m_ClPlayer7UseCustomColorMarking;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_DECORATION] = &Config()->m_ClPlayer7UseCustomColorDecoration;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_HANDS] = &Config()->m_ClPlayer7UseCustomColorHands;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_FEET] = &Config()->m_ClPlayer7UseCustomColorFeet;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_EYES] = &Config()->m_ClPlayer7UseCustomColorEyes;
	ms_apColorVariables[Dummy][protocol7::SKINPART_BODY] = &Config()->m_ClPlayer7ColorBody;
	ms_apColorVariables[Dummy][protocol7::SKINPART_MARKING] = &Config()->m_ClPlayer7ColorMarking;
	ms_apColorVariables[Dummy][protocol7::SKINPART_DECORATION] = &Config()->m_ClPlayer7ColorDecoration;
	ms_apColorVariables[Dummy][protocol7::SKINPART_HANDS] = &Config()->m_ClPlayer7ColorHands;
	ms_apColorVariables[Dummy][protocol7::SKINPART_FEET] = &Config()->m_ClPlayer7ColorFeet;
	ms_apColorVariables[Dummy][protocol7::SKINPART_EYES] = &Config()->m_ClPlayer7ColorEyes;

	Dummy = 1;
	ms_apSkinNameVariables[Dummy] = Config()->m_ClDummy7Skin;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_BODY] = Config()->m_ClDummy7SkinBody;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_MARKING] = Config()->m_ClDummy7SkinMarking;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_DECORATION] = Config()->m_ClDummy7SkinDecoration;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_HANDS] = Config()->m_ClDummy7SkinHands;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_FEET] = Config()->m_ClDummy7SkinFeet;
	ms_apSkinVariables[Dummy][protocol7::SKINPART_EYES] = Config()->m_ClDummy7SkinEyes;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_BODY] = &Config()->m_ClDummy7UseCustomColorBody;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_MARKING] = &Config()->m_ClDummy7UseCustomColorMarking;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_DECORATION] = &Config()->m_ClDummy7UseCustomColorDecoration;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_HANDS] = &Config()->m_ClDummy7UseCustomColorHands;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_FEET] = &Config()->m_ClDummy7UseCustomColorFeet;
	ms_apUCCVariables[Dummy][protocol7::SKINPART_EYES] = &Config()->m_ClDummy7UseCustomColorEyes;
	ms_apColorVariables[Dummy][protocol7::SKINPART_BODY] = &Config()->m_ClDummy7ColorBody;
	ms_apColorVariables[Dummy][protocol7::SKINPART_MARKING] = &Config()->m_ClDummy7ColorMarking;
	ms_apColorVariables[Dummy][protocol7::SKINPART_DECORATION] = &Config()->m_ClDummy7ColorDecoration;
	ms_apColorVariables[Dummy][protocol7::SKINPART_HANDS] = &Config()->m_ClDummy7ColorHands;
	ms_apColorVariables[Dummy][protocol7::SKINPART_FEET] = &Config()->m_ClDummy7ColorFeet;
	ms_apColorVariables[Dummy][protocol7::SKINPART_EYES] = &Config()->m_ClDummy7ColorEyes;

	m_GraphicsVersion = Graphics()->GraphicsResourcesResetVersion();
	InitPlaceholderSkinParts();
	// 启动只准备安全占位，不能在普通服务器列表中扫描/加载 0.7 皮肤。
	m_ResourceLifecycle.Reset();
}

void CSkins7::OnReset()
{
	OnUpdate();
}

void CSkins7::OnShutdown()
{
	CheckGraphicsGeneration();
	CancelPendingLoads();
	m_ResourceLifecycle.Reset();
}

void CSkins7::CancelPendingLoads()
{
	if(m_Loading)
	{
		// 退出连接后不保留只完成一半的部件。旧代回收未结束时，新代还没有上传任何部件。
		m_vSkins.clear();
		if(m_Device->m_Retirement.IsEmpty())
		{
			std::array<std::vector<CSkinPart>, protocol7::NUM_SKINPARTS> Empty;
			m_Device->m_Retirement.Adopt(m_avSkinParts, Empty);
		}
		m_LastRefreshTime = time_get_nanoseconds();
	}
	m_Device->m_Retirement.Drain(*Graphics(), 32);
	m_RefreshRequest.Cancel();
	m_Device->m_Publisher.TryRelease(*Graphics());
	for(auto &pJob : m_PendingSkinPartJobs)
		pJob->Abort();
	m_PendingSkinPartJobs.clear();
	if(m_pSkinInfoJob && !m_pSkinInfoJob->Finished())
		m_pSkinInfoJob->Abort();
	m_pSkinInfoJob.reset();
	m_Loading = false;
	m_LoadCompletion.Cancel();
}

void CSkins7::CheckGraphicsGeneration()
{
	if(m_GraphicsVersion != Graphics()->GraphicsResourcesResetVersion())
	{
		// 旧设备已消失。先丢弃尚未发布和等待卸载的句柄，不能在新设备上按旧编号清理。
		m_GraphicsVersion = Graphics()->GraphicsResourcesResetVersion();
		m_Device.emplace();
		m_vSkins.clear();
		for(auto &Parts : m_avSkinParts)
			Parts.clear();
		CancelPendingLoads();
		m_XmasHatTexture.Invalidate();
		m_BotTexture.Invalidate();
		m_ResourceLifecycle.Reset();
		m_LastRefreshTime = time_get_nanoseconds();
	}
}

void CSkins7::OnUpdate()
{
	CheckGraphicsGeneration();
	m_Device->m_Publisher.TryRelease(*Graphics());
	if(!QmNeedsSkin7Resources(Client()->State(), Client()->IsSixup()))
	{
		m_RefreshRequest.Cancel();
		m_LoadCompletion.Cancel();
	}
	const auto Action = m_ResourceLifecycle.Update(Client()->State(), Client()->IsSixup());
	if(Action == CQmSkin7ResourceLifecycle::EAction::LOAD)
		GameClient()->RefreshSkins(CSkinDescriptor::FLAG_SEVEN);
	else if(Action == CQmSkin7ResourceLifecycle::EAction::CANCEL)
	{
		try
		{
			if(QmPerfEnabled())
				QmPerfLogPayloadForce("perf/skins7", "event=resource_load_cancel", Client());
		}
		catch(...)
		{
		}
		CancelPendingLoads();
	}
	else
		TryStartRefresh();
	if(QmNeedsSkin7Resources(Client()->State(), Client()->IsSixup()))
	{
		ProcessCompletedJobs();
		if(!m_RefreshRequest.IsPending())
			m_LoadCompletion.Dispatch(m_Loading);
	}
}

void CSkins7::InitPlaceholderSkinParts()
{
	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
	{
		CSkinPart &SkinPart = m_aPlaceholderSkinParts[Part];
		SkinPart.m_Type = Part;
		SkinPart.m_Flags = SKINFLAG_STANDARD;
		str_copy(SkinPart.m_aName, "dummy");
		SkinPart.m_OriginalTexture.Invalidate();
		SkinPart.m_ColorableTexture.Invalidate();
		SkinPart.m_BloodColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	}
}

void CSkins7::Refresh(TSkinLoadedCallback &&SkinLoadedCallback)
{
	CheckGraphicsGeneration();
	// 先登记可重试请求，已有缓存/任务在新请求被接收前保持可用。
	if(!m_ResourceLifecycle.RequestRefresh(Client()->State(), Client()->IsSixup()))
		return;
	if(!m_Device->m_Retirement.IsEmpty() && m_pSkinInfoJob && !m_pSkinInfoJob->Finished())
		m_pSkinInfoJob->Abort();
	m_RefreshRequest.Request(std::move(SkinLoadedCallback));
	TryStartRefresh();
}

void CSkins7::TryStartRefresh()
{
	const auto Begin = time_get_nanoseconds();
	const auto DrainRetired = [&] {
		return m_Device->m_Retirement.Drain(*Graphics(), 32, [&] {
			return time_get_nanoseconds() - Begin < std::chrono::milliseconds(1);
		});
	};
	// 离线也只继续释放既有资源，不创建新任务或上传新图。
	if(!DrainRetired() || !m_RefreshRequest.IsPending() || !QmNeedsSkin7Resources(Client()->State(), Client()->IsSixup()))
		return;
	std::shared_ptr<CQmSkinPartScan> pScan;
	auto Plan = m_RefreshRequest.TryStart(*Engine(), SKINFLAG_STANDARD, [&] {
		pScan = CreateScan();
		return pScan;
	});
	if(!Plan)
		return;
	m_ResourceLifecycle.BeginRefresh(Client()->State(), Client()->IsSixup());
	m_Device->m_Publisher.TryRelease(*Graphics());
	m_vSkins.clear();
	m_NextPart = 0;
	m_NextSkin = 0;
	m_NextAccessory = 0;
	m_FailedAccessoryUploadAttempts = 0;
	if(m_pSkinInfoJob && !m_pSkinInfoJob->Finished())
		m_pSkinInfoJob->Abort();
	for(auto &pJob : m_PendingSkinPartJobs)
		pJob->Abort();
	m_PendingSkinPartJobs.clear();
	m_Device->m_Retirement.Adopt(m_avSkinParts, Plan->m_aParts);
	m_pSkinInfoJob = std::move(pScan);
	m_LoadCompletion.Set(std::move(Plan->m_Callback));
	m_Loading = true;
	try
	{
		if(QmPerfEnabled())
			QmPerfLogPayloadForce("perf/skins7", "event=resource_load_begin", Client());
	}
	catch(...)
	{
	}
	// 扫描与旧部件回收可以重叠，回收结束前 ProcessCompletedJobs 不提交任何新纹理。
	DrainRetired();
}

bool CSkins7::RemoveSkin(const char *pName)
{
	const CSkin *pSkin = FindSkin(pName, true);
	if(pSkin == nullptr)
		return false;
	char aBuf[IO_MAX_PATH_LENGTH];
	str_format(aBuf, sizeof(aBuf), SKINS_DIR "/%s.json", pSkin->m_aName);
	if(!Storage()->RemoveFile(aBuf, IStorage::TYPE_SAVE))
	{
		return false;
	}

	auto FoundSkin = std::find(m_vSkins.begin(), m_vSkins.end(), *pSkin);
	dbg_assert(FoundSkin != m_vSkins.end(), "Skin not found");
	m_vSkins.erase(FoundSkin);
	m_LastRefreshTime = time_get_nanoseconds();
	return true;
}

const std::vector<CSkins7::CSkin> &CSkins7::GetSkins() const
{
	return m_vSkins;
}

const std::vector<CSkins7::CSkinPart> &CSkins7::GetSkinParts(int Part) const
{
	return m_avSkinParts[Part];
}

const CSkins7::CSkin *CSkins7::FindSkin(const char *pName, bool AllowSpecialSkin) const
{
	if(pName == nullptr)
		return nullptr;
	const auto First = std::lower_bound(m_vSkins.begin(), m_vSkins.end(), pName, [](const CSkin &Skin, const char *pKey) {
		return str_comp_nocase(Skin.m_aName, pKey) < 0;
	});
	for(auto It = First; It != m_vSkins.end() && str_comp_nocase(It->m_aName, pName) == 0; ++It)
	{
		if((AllowSpecialSkin || (It->m_Flags & SKINFLAG_SPECIAL) == 0) && str_comp(It->m_aName, pName) == 0)
			return &*It;
	}
	return nullptr;
}

const CSkins7::CSkinPart *CSkins7::FindSkinPartOrNullptr(int Part, const char *pName, bool AllowSpecialPart) const
{
	if(!pName || Part < 0 || Part >= protocol7::NUM_SKINPARTS)
		return nullptr;
	if(m_pSkinInfoJob && m_pSkinInfoJob->Succeeded())
	{
		const size_t Index = m_pSkinInfoJob->Published(Part, pName);
		if(Index < m_avSkinParts[Part].size())
		{
			const auto &Found = m_avSkinParts[Part][Index];
			return (AllowSpecialPart || !(Found.m_Flags & SKINFLAG_SPECIAL)) ? &Found : nullptr;
		}
		if(m_Loading && (AllowSpecialPart || !IsSpecialSkin(pName)))
		{
			if(auto pJob = m_pSkinInfoJob->Prioritize(Part, pName, m_NextPart))
				Engine()->PromoteJob(*pJob, IJob::EPriority::INTERACTIVE);
		}
		return nullptr;
	}
	auto FoundPart = std::find_if(m_avSkinParts[Part].begin(), m_avSkinParts[Part].end(), [pName](const CSkinPart &SkinPart) {
		return str_comp(SkinPart.m_aName, pName) == 0;
	});
	if(FoundPart == m_avSkinParts[Part].end())
	{
		return nullptr;
	}
	if((FoundPart->m_Flags & SKINFLAG_SPECIAL) != 0 && !AllowSpecialPart)
	{
		return nullptr;
	}
	return &*FoundPart;
}

const CSkins7::CSkinPart *CSkins7::FindDefaultSkinPart(int Part) const
{
	if(Part < 0 || Part >= protocol7::NUM_SKINPARTS)
		return nullptr;
	const char *pDefaultPartName = Part == protocol7::SKINPART_MARKING || Part == protocol7::SKINPART_DECORATION ? "" : "standard";
	const CSkinPart *pDefault = FindSkinPartOrNullptr(Part, pDefaultPartName, false);
	if(pDefault != nullptr)
	{
		return pDefault;
	}
	return &m_aPlaceholderSkinParts[Part];
}

const CSkins7::CSkinPart *CSkins7::FindSkinPart(int Part, const char *pName, bool AllowSpecialPart) const
{
	const CSkinPart *pSkinPart = FindSkinPartOrNullptr(Part, pName, AllowSpecialPart);
	if(pSkinPart != nullptr)
	{
		return pSkinPart;
	}
	return FindDefaultSkinPart(Part);
}

void CSkins7::RandomizeSkin(int Dummy) const
{
	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
	{
		int Hue = rand() % 255;
		int Sat = rand() % 255;
		int Lgt = rand() % 255;
		int Alp = 0;
		if(Part == protocol7::SKINPART_MARKING)
			Alp = rand() % 255;
		int ColorVariable = (Alp << 24) | (Hue << 16) | (Sat << 8) | Lgt;
		*ms_apUCCVariables[Dummy][Part] = true;
		*ms_apColorVariables[Dummy][Part] = ColorVariable;
	}

	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
	{
		std::vector<const CSkins7::CSkinPart *> vpConsideredSkinParts;
		for(const CSkinPart &SkinPart : GetSkinParts(Part))
		{
			if((SkinPart.m_Flags & CSkins7::SKINFLAG_SPECIAL) != 0)
				continue;
			vpConsideredSkinParts.push_back(&SkinPart);
		}
		const CSkins7::CSkinPart *pRandomPart;
		if(vpConsideredSkinParts.empty())
		{
			pRandomPart = FindDefaultSkinPart(Part);
		}
		else
		{
			pRandomPart = vpConsideredSkinParts[rand() % vpConsideredSkinParts.size()];
		}
		str_copy(CSkins7::ms_apSkinVariables[Dummy][Part], pRandomPart->m_aName, protocol7::MAX_SKIN_ARRAY_SIZE);
	}

	ms_apSkinNameVariables[Dummy][0] = '\0';
}

ColorRGBA CSkins7::GetColor(int Value, bool UseAlpha) const
{
	return color_cast<ColorRGBA>(ColorHSLA(Value, UseAlpha).UnclampLighting(ColorHSLA::DARKEST_LGT7));
}

void CSkins7::ApplyColorTo(CTeeRenderInfo::CSixup &SixupRenderInfo, bool UseCustomColors, int Value, int Part) const
{
	SixupRenderInfo.m_aUseCustomColors[Part] = UseCustomColors;
	if(UseCustomColors)
	{
		SixupRenderInfo.m_aColors[Part] = GetColor(Value, Part == protocol7::SKINPART_MARKING);
	}
	else
	{
		SixupRenderInfo.m_aColors[Part] = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	}
}

ColorRGBA CSkins7::GetTeamColor(int UseCustomColors, int PartColor, int Team, int Part) const
{
	static const int s_aTeamColors[3] = {0xC4C34E, 0x00FF6B, 0x9BFF6B};

	int TeamHue = (s_aTeamColors[Team + 1] >> 16) & 0xff;
	int TeamSat = (s_aTeamColors[Team + 1] >> 8) & 0xff;
	int TeamLgt = s_aTeamColors[Team + 1] & 0xff;
	int PartSat = (PartColor >> 8) & 0xff;
	int PartLgt = PartColor & 0xff;

	if(!UseCustomColors)
	{
		PartSat = 255;
		PartLgt = 255;
	}

	int MinSat = 160;
	int MaxSat = 255;

	int h = TeamHue;
	int s = std::clamp(mix(TeamSat, PartSat, 0.2), MinSat, MaxSat);
	int l = std::clamp(mix(TeamLgt, PartLgt, 0.2), (int)ColorHSLA::DARKEST_LGT7, 200);

	int ColorVal = (h << 16) + (s << 8) + l;

	return GetColor(ColorVal, Part == protocol7::SKINPART_MARKING);
}

bool CSkins7::ValidateSkinParts(char *apPartNames[protocol7::NUM_SKINPARTS], int *pUseCustomColors, int *pPartColors, int GameFlags) const
{
	// force standard (black) eyes on team skins
	if(GameFlags & GAMEFLAG_TEAMS)
	{
		// TODO: adjust eye color here as well?
		if(str_comp(apPartNames[protocol7::SKINPART_EYES], "colorable") == 0 || str_comp(apPartNames[protocol7::SKINPART_EYES], "negative") == 0)
		{
			str_copy(apPartNames[protocol7::SKINPART_EYES], "standard", protocol7::MAX_SKIN_ARRAY_SIZE);
			return false;
		}
	}
	return true;
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
bool SaveSkinfileFromParts(IStorage *pStorage, const char *pName, const char *pBodyPartName, const char *pMarkingPartName, const char *pDecorationPartName, const char *pHandsPartName, const char *pFeetPartName, const char *pEyesPartName)
{
	const qm_skin7_save::TParts Parts{{{pBodyPartName}, {pMarkingPartName}, {pDecorationPartName}, {pHandsPartName}, {pFeetPartName}, {pEyesPartName}}};
	return qm_skin7_save::Save(pStorage, pName, Parts);
}

bool CSkins7::SaveSkinfile(const char *pName, int Dummy)
{
	dbg_assert(!IsSpecialSkin(pName), "Cannot save special skins");
	qm_skin7_save::TParts Parts;
	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
	{
		Parts[Part] = {ms_apSkinVariables[Dummy][Part], *ms_apUCCVariables[Dummy][Part] != 0, *ms_apColorVariables[Dummy][Part]};
	}
	if(!SaveConfiguredSkin(Storage(), pName, Parts, m_vSkins, m_Loading, [this](int Part, const char *pPartName) {
		   return FindSkinPart(Part, pPartName, false);
	   }))
		return false;
	m_LastRefreshTime = time_get_nanoseconds();
	return true;
}
