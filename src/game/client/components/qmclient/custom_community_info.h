#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CUSTOM_COMMUNITY_INFO_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CUSTOM_COMMUNITY_INFO_H

#include <base/hash_ctxt.h>
#include <base/log.h>

#include <engine/client/serverbrowser.h>
#include <engine/completion_signal.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/json.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <cstdlib>
#include <memory>
#include <new>
#include <utility>

inline constexpr const char *QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE = qm_storage::CUSTOM_COMMUNITIES_CACHE_FILE;
using TQmCommunityInfo = std::shared_ptr<const json_value>;

// 读取器只借用本次任务持有的请求。缓存总是重新读文件，以便发现本地替换；相同内容复用整棵只读树。
inline CServerBrowser::SCommunityDocument QmReadCustomCommunityInfo(IStorage *pStorage, const IHttpRequest *pResponse, const CServerBrowser::SCommunityDocument *pPrevious)
{
	unsigned char *pData = nullptr;
	size_t Size = 0;
	std::unique_ptr<void, decltype(&free)> pFileData(nullptr, free);
	if(pResponse)
	{
		if(pResponse->State() != EHttpState::DONE || pResponse->IsAbortRequested())
			return {};
		pResponse->Result(&pData, &Size);
	}
	else
	{
		void *pBuffer = nullptr;
		unsigned Length = 0;
		if(!pStorage || !pStorage->ReadFile(QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, IStorage::TYPE_SAVE, &pBuffer, &Length))
			return {};
		pFileData.reset(pBuffer);
		pData = static_cast<unsigned char *>(pBuffer);
		Size = Length;
	}
	if(!pData || !Size)
		return {};

	CServerBrowser::SCommunityDocument Result;
	if(pPrevious)
	{
		Result.m_Digest = pResponse ? pResponse->ResultSha256() : sha256(pData, Size);
		if(!pResponse && pPrevious->m_pInfo && pPrevious->m_Digest == Result.m_Digest)
			return *pPrevious;
	}
	auto pDocument = std::make_shared<CJsonDocument>();
	char aError[json_error_max]{};
	const auto *pInfo = pDocument->Parse(reinterpret_cast<const char *>(pData), Size, 0, aError);
	if(!pInfo || pInfo->type != json_object)
	{
		log_error("customcommunities", "invalid info: %s", pInfo ? "root must be an object" : aError);
		return {};
	}
	if(pResponse && (*pInfo)["communities"].type != json_array)
	{
		log_error("customcommunities", "invalid info: communities must be an array");
		return {};
	}
	Result.m_pInfo = TQmCommunityInfo(std::move(pDocument), pInfo);
	return Result;
}

inline TQmCommunityInfo QmLoadCustomCommunityInfo(IStorage *pStorage, const IHttpRequest *pResponse = nullptr)
{
	return QmReadCustomCommunityInfo(pStorage, pResponse, nullptr).m_pInfo;
}

inline bool QmBeginCustomCommunityInfo(IEngine &Engine, CServerBrowser &Browser, IStorage *pStorage, const std::shared_ptr<IHttpRequest> &pResponse, const CCompletionSignal &Signal)
{
	try
	{
		// 请求与读取器都由同一个下载事务持有，不借用组件或浏览器。
		return Browser.BeginCustomInfoUpdate(Engine, [pStorage, pRequest = pResponse.get()](const auto &Previous) { return QmReadCustomCommunityInfo(pStorage, pRequest, &Previous); }, pResponse, Signal);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

// 下载与缓存读取并行。一次只提交一个版本，网络结果可以直接与刚发布的缓存比较。
class CQmCustomCommunityRefresh
{
public:
	enum class ESource
	{
		NONE,
		CACHE,
		RESPONSE,
		CLEAR,
	};

private:
	std::shared_ptr<IHttpRequest> m_pTransfer;
	ESource m_Next = ESource::NONE;
	ESource m_Current = ESource::NONE;

public:
	~CQmCustomCommunityRefresh()
	{
		if(m_pTransfer)
			m_pTransfer->Abort();
	}

	void Cancel(CServerBrowser &Browser)
	{
		if(m_pTransfer)
			m_pTransfer->Abort();
		m_pTransfer.reset();
		m_Next = ESource::NONE;
		m_Current = ESource::NONE;
		Browser.CancelCustomInfoUpdate();
	}

	void Start(CServerBrowser &Browser, bool Enabled)
	{
		Cancel(Browser);
		m_Next = Enabled ? ESource::CACHE : ESource::CLEAR;
	}

	void SetTransfer(std::shared_ptr<IHttpRequest> pTransfer) { m_pTransfer = std::move(pTransfer); }

	bool Pending(const CServerBrowser &Browser) const
	{
		return m_pTransfer || m_Next != ESource::NONE || Browser.CustomInfoPending();
	}

	ESource Poll(IEngine &Engine, CServerBrowser &Browser, IStorage *pStorage, const CCompletionSignal &Signal)
	{
		ESource Applied = ESource::NONE;
		if(Browser.CustomInfoPending())
		{
			const auto Result = Browser.PollCustomInfoUpdate(Engine);
			if(!Result)
				return Applied;
			if(Result->m_Changed)
				Applied = m_Current;
			else if(m_Current == ESource::CLEAR)
				Browser.ClearCustomInfo();
			m_Current = ESource::NONE;
		}
		if(m_Next != ESource::NONE)
		{
			const auto Next = std::exchange(m_Next, ESource::NONE);
			if(Next == ESource::CLEAR)
			{
				if(Browser.BeginCustomInfoUpdate(Engine, {}, nullptr, Signal))
					m_Current = Next;
				else
					Browser.ClearCustomInfo();
				return Applied;
			}
			if(QmBeginCustomCommunityInfo(Engine, Browser, pStorage, nullptr, Signal))
			{
				m_Current = Next;
				return Applied;
			}
		}
		if(m_pTransfer)
		{
			const auto State = m_pTransfer->State();
			if(State == EHttpState::QUEUED || State == EHttpState::RUNNING)
				return Applied;
			if(State == EHttpState::DONE && QmBeginCustomCommunityInfo(Engine, Browser, nullptr, m_pTransfer, Signal))
				m_Current = ESource::RESPONSE;
			m_pTransfer.reset();
		}
		return Applied;
	}
};

#endif
