#include "ddnet_player_search.h"

#include <base/system.h>

#include <engine/http.h>

#include <new>
#include <stdexcept>
#include <utility>

namespace
{
	constexpr int DDNET_PLAYER_SEARCH_CONNECT_TIMEOUT_MS = 5000;
	constexpr int DDNET_PLAYER_SEARCH_TIMEOUT_MS = 15000;
	constexpr int64_t DDNET_PLAYER_SEARCH_MAX_RESPONSE_BYTES = 2 * 1024 * 1024;
	constexpr size_t MAX_DDNET_PLAYER_SEARCH_NAME_BYTES = 128;
}

std::shared_ptr<IHttpRequest> CQmDdnetPlayerSearch::CreateRequest(const char *pUrl)
{
	return HttpGet(pUrl);
}

void CQmDdnetPlayerSearch::SubmitRequest(const std::shared_ptr<IHttpRequest> &pRequest)
{
	Http()->Run(pRequest);
}

void CQmDdnetPlayerSearch::AbortRequest(const bool ResetFetchingState) noexcept
{
	if(m_pRequest)
	{
		try
		{
			m_pRequest->Abort();
		}
		catch(...)
		{
			// 取消是外部边界；即使失败也要让本地 generation 失效。
		}
		m_pRequest.reset();
		SetUpdateActive(false);
	}
	++m_Generation;
	m_RequestGeneration = 0;
	if(ResetFetchingState && m_Result.m_Status == EQmDdnetPlayerSearchStatus::FETCHING)
		m_Result.m_Status = EQmDdnetPlayerSearchStatus::NOT_REQUESTED;
}

void CQmDdnetPlayerSearch::Clear() noexcept
{
	AbortRequest(false);
	m_Result = {};
}

void CQmDdnetPlayerSearch::Search(const char *pQuery) noexcept
try
{
	char aQuery[MAX_DDNET_PLAYER_SEARCH_NAME_BYTES + 1] = {};
	str_copy(aQuery, str_utf8_skip_whitespaces(pQuery != nullptr ? pQuery : ""), sizeof(aQuery));
	str_utf8_trim_right(aQuery);

	AbortRequest(false);
	m_Result = {};
	if(aQuery[0] == '\0')
		return;

	m_Result.m_Query = aQuery;
	const size_t QueryLength = str_length(aQuery);
	if(QueryLength > MAX_DDNET_PLAYER_SEARCH_NAME_BYTES || !str_utf8_check(aQuery))
	{
		m_Result.m_Status = EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;
		m_Result.m_ErrorDetail = "invalid query name";
		return;
	}

	const std::string Url = QmBuildDdnetPlayerSearchUrl(aQuery);
	std::shared_ptr<IHttpRequest> pRequest;
	try
	{
		pRequest = CreateRequest(Url.c_str());
	}
	catch(const std::bad_alloc &)
	{
		pRequest.reset();
	}
	catch(const std::length_error &)
	{
		pRequest.reset();
	}
	if(!pRequest)
	{
		m_Result.m_Status = EQmDdnetPlayerSearchStatus::HTTP_ERROR;
		m_Result.m_ErrorDetail = "request could not start";
		return;
	}

	pRequest->HeaderString("Accept", "application/json");
	pRequest->HeaderString("User-Agent", "QmClient (https://github.com/wxj881027/QmClient)");
	pRequest->Timeout(CTimeout{DDNET_PLAYER_SEARCH_CONNECT_TIMEOUT_MS, DDNET_PLAYER_SEARCH_TIMEOUT_MS, 0, 0});
	pRequest->MaxResponseSize(DDNET_PLAYER_SEARCH_MAX_RESPONSE_BYTES);
	pRequest->IpResolve(IPRESOLVE::V4);
	pRequest->LogProgress(HTTPLOG::FAILURE);
	pRequest->FailOnErrorStatus(false);

	const uint64_t RequestGeneration = ++m_Generation;
	m_pRequest = pRequest;
	pRequest->NotifyOnCompletion(UpdateSignal());
	SetUpdateActive(!UpdateSignal());
	m_RequestGeneration = RequestGeneration;
	m_Result.m_Status = EQmDdnetPlayerSearchStatus::FETCHING;
	SubmitRequest(pRequest);
}
catch(...)
{
	// 提交失败时保留本地关注候选，并使未成功提交的请求失效。
	AbortRequest(false);
	m_Result.m_Status = EQmDdnetPlayerSearchStatus::HTTP_ERROR;
}

void CQmDdnetPlayerSearch::OnUpdate()
{
	if(!m_pRequest || !m_pRequest->Done())
		return;

	std::shared_ptr<IHttpRequest> pRequest = std::move(m_pRequest);
	SetUpdateActive(false);
	const uint64_t ResponseGeneration = m_RequestGeneration;
	m_RequestGeneration = 0;
	if(ResponseGeneration == 0 || ResponseGeneration != m_Generation)
		return;

	const EHttpState State = pRequest->State();
	const int StatusCode = State == EHttpState::DONE ? pRequest->StatusCode() : -1;
	if(State != EHttpState::DONE || StatusCode != 200)
	{
		m_Result.m_Status = State == EHttpState::DONE && StatusCode == 404 ?
					    EQmDdnetPlayerSearchStatus::NOT_FOUND :
					    EQmDdnetPlayerSearchStatus::HTTP_ERROR;
		if(State == EHttpState::DONE)
		{
			char aDetail[32];
			str_format(aDetail, sizeof(aDetail), "HTTP %d", StatusCode);
			m_Result.m_ErrorDetail = aDetail;
		}
		else if(State == EHttpState::ABORTED)
			m_Result.m_ErrorDetail = "aborted";
		else
			m_Result.m_ErrorDetail = "network error";
		return;
	}

	unsigned char *pData = nullptr;
	size_t DataSize = 0;
	pRequest->Result(&pData, &DataSize);
	if(pData == nullptr || DataSize == 0)
	{
		m_Result.m_Status = EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;
		m_Result.m_ErrorDetail = "empty response";
		return;
	}

	SQmDdnetPlayerSearchResult Parsed;
	const EQmDdnetPlayerSearchStatus ParseStatus = QmParseDdnetPlayerSearchResponse(
		std::string_view(reinterpret_cast<const char *>(pData), DataSize), Parsed);
	Parsed.m_Query = m_Result.m_Query;
	m_Result = std::move(Parsed);
	if(ParseStatus != EQmDdnetPlayerSearchStatus::READY && ParseStatus != EQmDdnetPlayerSearchStatus::NOT_FOUND)
		m_Result.m_ErrorDetail = "invalid response";
	m_Result.m_Status = ParseStatus;
}

void CQmDdnetPlayerSearch::OnShutdown()
{
	AbortRequest(false);
}
