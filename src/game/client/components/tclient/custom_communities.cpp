#include "custom_communities.h"

#include <base/perf_timer.h>

#include <engine/client/serverbrowser.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/shared/console.h>

#include <game/client/components/qmclient/custom_community_info.h>
#include <game/client/components/qmclient/perf_logging.h>

#include <new>
#include <utility>

CCustomCommunities::CCustomCommunities() = default;
CCustomCommunities::~CCustomCommunities() = default;

CServerBrowser &CCustomCommunities::Browser() const
{
	auto *pBrowser = dynamic_cast<CServerBrowser *>(ServerBrowser());
	dbg_assert(pBrowser, "pBrowser is nullptr");
	return *pBrowser;
}

void CCustomCommunities::DownloadCustomCommunitiesDDNetInfo()
{
	const bool Enabled = g_Config.m_QmCustomCommunitiesUrl[0] != '\0';
	if(!m_pRefresh)
	{
		// 官方缓存先于组件初始化。没有配置过自定义来源时，无需再次构造相同的列表。
		if(!Enabled && !Browser().Communities().empty())
			return;
		m_pRefresh.reset(new(std::nothrow) CQmCustomCommunityRefresh);
		if(!m_pRefresh)
			return;
	}
	m_pRefresh->Start(Browser(), Enabled);
	std::shared_ptr<IHttpRequest> pRequest;
	if(Enabled)
	{
		try
		{
			pRequest = HttpGetBoth(g_Config.m_QmCustomCommunitiesUrl, Storage(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, IStorage::TYPE_SAVE);
			pRequest->ValidateBeforeOverwrite(true);
			pRequest->Timeout(CTimeout{10000, 0, 500, 10});
			pRequest->SkipByFileTime(false);
			pRequest->IpResolve(IPRESOLVE::V4);
			pRequest->NotifyOnCompletion(UpdateSignal());
			Http()->Run(pRequest);
		}
		catch(const std::bad_alloc &)
		{
			if(pRequest)
				pRequest->Abort();
			pRequest.reset();
		}
	}
	m_pRefresh->SetTransfer(std::move(pRequest));
	RequestUpdate();
}

void CCustomCommunities::OnInit()
{
	// 启动配置先于 HTTP 初始化执行，只在组件就绪后监听地址变化。
	Console()->Chain(
		"qm_custom_communities_url", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			if(pResult->NumArguments() > 0)
				static_cast<CCustomCommunities *>(pUserData)->DownloadCustomCommunitiesDDNetInfo();
		},
		this);
	DownloadCustomCommunitiesDDNetInfo();
}

void CCustomCommunities::OnUpdate()
{
	if(!m_pRefresh)
	{
		SetUpdateActive(false);
		return;
	}
	CPerfTimer ApplyTimer(QmPerfEnabled());
	auto &ServerList = Browser();
	const auto Applied = m_pRefresh->Poll(*Engine(), ServerList, Storage(), UpdateSignal());
	SetUpdateActive(!UpdateSignal() && m_pRefresh->Pending(ServerList));
	if(Applied == CQmCustomCommunityRefresh::ESource::CACHE || Applied == CQmCustomCommunityRefresh::ESource::RESPONSE)
	{
		QmPerfLogStage("perf/custom_communities", "apply", ApplyTimer.ElapsedMs(), false, Client());
		if(QmPerfEnabled())
			QmPerfLogPayloadForce("perf/custom_communities", Applied == CQmCustomCommunityRefresh::ESource::CACHE ? "event=cache_applied" : "event=response_applied", Client());
	}
}

void CCustomCommunities::OnShutdown()
{
	if(m_pRefresh)
		m_pRefresh->Cancel(Browser());
	SetUpdateActive(false);
}
