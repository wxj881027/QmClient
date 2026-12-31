#include "finish_summary.h"

#include "axiom_scores_data.h"

#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/http.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>
#include <game/client/race.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

using namespace QmFinishSummary;

class CQmFinishSummary::CParseJob : public IJob
{
	std::shared_ptr<IHttpRequest> m_pRequest;
	EQuery m_Query;
	ECommunity m_Community;
	std::string m_Map;
	std::string m_Player;
	std::string m_Category;
	int64_t m_UserId;

	void Run() override
	{
		if(State() == STATE_ABORTED)
		{
			m_pRequest.reset();
			return;
		}
		unsigned char *pData = nullptr;
		size_t Length = 0;
		m_pRequest->Result(&pData, &Length);
		const char *pJson = reinterpret_cast<const char *>(pData);
		const char *pMode = m_Community == ECommunity::AXIOM_GORES ? "gores" : "axrace";
		switch(m_Query)
		{
		case EQuery::MAP:
			m_Success = m_Community == ECommunity::DDNET ? ParseDdnetMap(pJson, Length, m_Map, m_Result) : ParseAxiomMap(pJson, Length, m_Map, m_Result, pMode);
			break;
		case EQuery::PLAYER: m_Success = ParseDdnetPlayer(pJson, Length, m_Player, m_Map, m_Result); break;
		case EQuery::CHINA_SNAPSHOT: m_Success = ParseDdqueryChinaRank(pJson, Length, m_Player, m_Map, m_Result); break;
		case EQuery::CHINA: m_Success = ParseDdnetChinaRank(pJson, Length, m_Player, m_Map, m_Result); break;
		case EQuery::IDENTITY: m_Success = ParseAxiomSearch(pJson, Length, m_Player, m_Result); break;
		case EQuery::RANK: m_Success = ParseAxiomTop(pJson, Length, m_Map, m_UserId, m_Result, pMode); break;
		case EQuery::POINTS: m_Success = ParseAxiomPoints(pJson, Length, m_UserId, m_Result, pMode); break;
		case EQuery::PROGRESS: m_Success = ParseAxiomProgress(pJson, Length, m_UserId, m_Category, m_Result, pMode); break;
		case EQuery::TIMES: m_Success = ParseAxiomTimes(pJson, Length, m_Map, m_UserId, m_Result, pMode); break;
		case EQuery::COUNT: break;
		}
		m_pRequest.reset();
	}

public:
	bool m_Success = false;
	SRemoteData m_Result;
	uint64_t m_Generation;
	CParseJob(std::shared_ptr<IHttpRequest> pRequest, EQuery Query, ECommunity Community, const std::string &Map, const std::string &Player, const SRemoteData &Data, uint64_t Generation) :
		m_pRequest(std::move(pRequest)), m_Query(Query), m_Community(Community), m_Map(Map), m_Player(Player), m_Category(Data.m_Category), m_UserId(Data.m_UserId), m_Generation(Generation)
	{
		Abortable(true);
	}
};

double CQmFinishSummary::Now()
{
	return time_get() / static_cast<double>(time_freq());
}

CQmFinishSummary::~CQmFinishSummary()
{
	CancelRequests();
}

void CQmFinishSummary::CancelRequests()
{
	++m_Generation;
	m_NextQueryWake = std::numeric_limits<double>::max();
	for(auto &Request : m_aRequests)
	{
		if(Request.m_pHttp)
			Request.m_pHttp->Abort();
		if(Request.m_pJob)
			Request.m_pJob->Abort();
		Request = {};
		Request.m_Done = true;
	}
}

void CQmFinishSummary::OnReset()
{
	CancelRequests();
	m_State.Reset();
	m_QueriesEnabled = false;
	g_Config.m_QmFinishSummaryPreview = 0;
	m_pManagedTeeRenderInfo.reset();
	m_Data = {};
	m_Before = {};
	m_Community = ECommunity::NONE;
	m_Map.clear();
	m_Player.clear();
	m_CoverTexture.Invalidate();
	m_NextCoverRequest = 0.0;
	m_ClientId = -1;
	m_Connection = -1;
	m_RunStartTick = -1;
	m_FinishGameTick = -1;
	m_FinishTimestamp = 0;
	m_PreviousBest.reset();
	m_AwardedTotal.reset();
	m_PreviousHistoryKnown = false;
	m_vFinishOnlineTimes.clear();
	m_FinishOnlineTimesKnown = false;
	m_ChatRankBestMs.reset();
	m_ChatRankExpires = 0.0;
	m_NextChinaSnapshot = 0.0;
}

void CQmFinishSummary::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
		OnReset();
}

bool CQmFinishSummary::UpdateContext()
{
	if(Client()->State() != IClient::STATE_ONLINE || GameClient()->m_RankGhost.IsViewModeActive())
	{
		if(m_Community != ECommunity::NONE)
			OnReset();
		return false;
	}
	const int ClientId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || !GameClient()->m_aClients[ClientId].m_Active)
	{
		if(m_Community != ECommunity::NONE)
			OnReset();
		return false;
	}
	const CServerInfo &Server = Client()->ServerInfo();
	const CServerInfo *pCommunityServer = &Server;
	if(Server.m_aCommunityId[0] == '\0')
	{
		const auto *pEntry = ServerBrowser() && Client()->ServerAddress() ? ServerBrowser()->Find(*Client()->ServerAddress()) : nullptr;
		if(pEntry)
			pCommunityServer = &pEntry->m_Info;
		else if(GameClient()->m_ConnectServerInfo)
			pCommunityServer = &*GameClient()->m_ConnectServerInfo;
	}
	ECommunity Community = ECommunity::NONE;
	if(str_comp(pCommunityServer->m_aCommunityId, IServerBrowser::COMMUNITY_DDNET) == 0)
		Community = ECommunity::DDNET;
	else if(GameClient()->m_QmAxiomAutoLogin.IsAxiomCommunity())
	{
		const EQmAxiomMode Mode = QmResolveAxiomModeFromServerContext({pCommunityServer->m_aCommunityType, Server.m_aName});
		if(Mode == EQmAxiomMode::GORES)
			Community = ECommunity::AXIOM_GORES;
		else if(Mode == EQmAxiomMode::AXRACE)
			Community = ECommunity::AXIOM_AXRACE;
	}
	if(Community == ECommunity::NONE || Server.m_aMap[0] == '\0')
	{
		if(m_Community != ECommunity::NONE)
			OnReset();
		return false;
	}
	const char *pPlayer = GameClient()->m_aClients[ClientId].m_aName;
	if(m_Community != Community || m_Map != Server.m_aMap || m_Player != pPlayer || m_ClientId != ClientId || m_Connection != g_Config.m_ClDummy)
	{
		const bool FirstPreview = m_Community == ECommunity::NONE && g_Config.m_QmFinishSummaryPreview;
		OnReset();
		g_Config.m_QmFinishSummaryPreview = FirstPreview;
		m_Community = Community;
		m_Map = Server.m_aMap;
		m_Player = pPlayer;
		m_ClientId = ClientId;
		m_Connection = g_Config.m_ClDummy;
	}
	return true;
}

void CQmFinishSummary::PrepareRequests(bool AfterFinish)
{
	const auto *pSnapshot = m_State.Snapshot();
	const bool AfterFirstFinish = AfterFinish && pSnapshot && pSnapshot->m_IsFirstFinish;
	CancelRequests();
	m_QueriesEnabled = true;
	// 等待新回包时沿用已取得的数据，连续通关也能取得最近的排名和总分。
	for(size_t i = 0; i < m_aRequests.size(); ++i)
	{
		const EQuery Query = static_cast<EQuery>(i);
		bool Needed = Query == EQuery::MAP;
		if(m_Community == ECommunity::DDNET)
			Needed = Needed || Query == EQuery::PLAYER || Query == EQuery::CHINA || Query == EQuery::CHINA_SNAPSHOT;
		else
			Needed = Needed || Query >= EQuery::IDENTITY;
		m_aRequests[i].m_Done = !Needed;
	}
	// 首通可能已让此前的空快照失效，其余查询继续复用短期缓存。
	if(!AfterFirstFinish && Now() < m_NextChinaSnapshot)
		m_aRequests[static_cast<size_t>(EQuery::CHINA_SNAPSHOT)].m_Done = true;
	if(AfterFinish && !m_Data.m_Category.empty())
		m_aRequests[static_cast<size_t>(EQuery::MAP)].m_Done = true;
	if(m_Data.m_UserId >= 0)
		m_aRequests[static_cast<size_t>(EQuery::IDENTITY)].m_Done = true;
	// 首通从当前请求窗口发起查榜，保留已有的请求间隔和退避。
	if(!AfterFirstFinish)
		m_NextRequest = Now() + (AfterFinish ? 0.5 : 0.0);
	m_NextQueryWake = m_NextRequest;
}

std::string CQmFinishSummary::QueryUrl(EQuery Query) const
{
	char aMap[MAX_MAP_LENGTH * 3];
	char aPlayer[MAX_NAME_LENGTH * 3];
	EscapeUrl(aMap, m_Map.c_str());
	EscapeUrl(aPlayer, m_Player.c_str());
	char aUrl[2048];
	if(m_Community == ECommunity::DDNET)
	{
		if(Query == EQuery::CHINA_SNAPSHOT)
		{
			const std::string Sql = DdqueryChinaRankSql(m_Player, m_Map);
			std::string Encoded(Sql.size() * 3 + 1, '\0');
			EscapeUrl(Encoded.data(), Encoded.size(), Sql.c_str());
			return std::string("https://ddquery.teeworlds.cn/sql?format=json&q=") + Encoded;
		}
		if(Query == EQuery::PLAYER)
			str_format(aUrl, sizeof(aUrl), "https://ddnet.org/players/?json2=%s", aPlayer);
		else
			str_format(aUrl, sizeof(aUrl), "https://ddnet.org/maps/?json=%s%s", aMap, Query == EQuery::CHINA ? "&country=CHN" : "");
		return aUrl;
	}
	const char *pMode = m_Community == ECommunity::AXIOM_GORES ? "gores" : "axrace";
	const char *pBase = "https://api.axiom.teeworlds.cn/v1/open";
	switch(Query)
	{
	case EQuery::MAP: str_format(aUrl, sizeof(aUrl), "%s/map/info?mode=%s&map=%s", pBase, pMode, aMap); break;
	case EQuery::IDENTITY: str_format(aUrl, sizeof(aUrl), "%s/user/info?name=%s", pBase, aPlayer); break;
	case EQuery::RANK: str_format(aUrl, sizeof(aUrl), "%s/map/top?mode=%s&map=%s&page=1&limit=200", pBase, pMode, aMap); break;
	case EQuery::POINTS: str_format(aUrl, sizeof(aUrl), "%s/user/points?mode=%s&user_id=%lld", pBase, pMode, static_cast<long long>(m_Data.m_UserId)); break;
	case EQuery::PROGRESS: str_format(aUrl, sizeof(aUrl), "%s/user/difficulty?mode=%s&user_id=%lld", pBase, pMode, static_cast<long long>(m_Data.m_UserId)); break;
	case EQuery::TIMES: str_format(aUrl, sizeof(aUrl), "%s/player/times?mode=%s&map=%s&offset=1", pBase, pMode, aMap); break;
	default: return {};
	}
	return aUrl;
}

void CQmFinishSummary::MergeResult(EQuery Query, const SRemoteData &Result)
{
	switch(Query)
	{
	case EQuery::MAP:
		m_Data.m_Map = Result.m_Map;
		m_Data.m_Mapper = Result.m_Mapper;
		m_Data.m_Thumbnail = Result.m_Thumbnail;
		if(!m_Data.m_Thumbnail.empty() && m_Community == ECommunity::DDNET)
		{
			// 提前准备贴图，让首次通关也能随计数开始淡入。
			CQmMapCovers::SImage Cover;
			GameClient()->m_MapCovers.Get(m_Data.m_Thumbnail.c_str(), CQmMapCovers::ERole::SUMMARY, &Cover);
			m_CoverTexture = Cover.m_Texture;
		}
		m_Data.m_Category = Result.m_Category;
		m_Data.m_Stars = Result.m_Stars;
		m_Data.m_MapPoints = Result.m_MapPoints;
		break;
	case EQuery::PLAYER:
		m_Data.m_BestTimeMs = Result.m_BestTimeMs;
		m_Data.m_HistoryKnown = Result.m_HistoryKnown;
		m_Data.m_Rank = Result.m_Rank;
		m_Data.m_Points = std::max(Result.m_Points, m_AwardedTotal);
		m_Data.m_RankPoints = Result.m_RankPoints;
		m_Data.m_CompletedMaps = Result.m_CompletedMaps;
		m_Data.m_TotalMaps = Result.m_TotalMaps;
		m_Data.m_ProgressCategory = Result.m_ProgressCategory;
		m_Data.m_ProgressIncludesMap = Result.m_ProgressIncludesMap;
		m_Data.m_LatestTimeMs = Result.m_LatestTimeMs;
		m_Data.m_LatestTimestamp = Result.m_LatestTimestamp;
		if(m_Data.m_Category.empty())
			m_Data.m_Category = Result.m_Category;
		if(m_Data.m_MapPoints < 0)
			m_Data.m_MapPoints = Result.m_MapPoints;
		break;
	case EQuery::CHINA_SNAPSHOT:
		m_NextChinaSnapshot = Now() + 300.0;
		m_Data.m_SnapshotChinaRank = Result.m_SnapshotChinaRank;
		m_Data.m_SnapshotChinaBestMs = Result.m_SnapshotChinaBestMs;
		break;
	case EQuery::CHINA:
		m_Data.m_ChinaRank = Result.m_ChinaRank;
		m_Data.m_ChinaBestTimeMs = Result.m_ChinaBestTimeMs;
		m_Data.m_ChinaRankKnown = Result.m_ChinaRankKnown;
		break;
	case EQuery::IDENTITY:
		m_Data.m_UserId = Result.m_UserId;
		break;
	case EQuery::RANK:
		m_Data.m_Rank = Result.m_Rank;
		m_Data.m_AccountBestTimeMs = Result.m_AccountBestTimeMs;
		m_Data.m_AccountHistoryKnown = Result.m_AccountHistoryKnown;
		break;
	case EQuery::POINTS: m_Data.m_Points = Result.m_Points; break;
	case EQuery::PROGRESS:
		m_Data.m_CompletedMaps = Result.m_CompletedMaps;
		m_Data.m_TotalMaps = Result.m_TotalMaps;
		m_Data.m_ProgressCategory = Result.m_ProgressCategory;
		m_Data.m_ProgressIncludesMap = Result.m_ProgressIncludesMap;
		break;
	case EQuery::TIMES:
		m_Data.m_LatestTimeMs = Result.m_LatestTimeMs;
		m_Data.m_LatestTimestamp = Result.m_LatestTimestamp;
		break;
	case EQuery::COUNT: break;
	}
}

void CQmFinishSummary::UpdateRequests(double CurrentTime)
{
	// 查询在限流期满或后台任务完成时才推进。预览、动画和角色时间继续逐帧处理。
	if(!m_QueryCompleted.Take() && CurrentTime < m_NextQueryWake)
		return;
	m_NextQueryWake = std::numeric_limits<double>::max();
	bool Changed = false;
	const auto *pSnapshot = m_State.Snapshot();
	const bool RankFirst = m_Community == ECommunity::DDNET && m_FinishTimestamp > 0 && m_State.Visible() && pSnapshot && pSnapshot->m_IsFirstFinish;
	const auto FirstQuery = RankFirst ? EQuery::PLAYER : EQuery::MAP;
	for(size_t Offset = 0; Offset < m_aRequests.size(); ++Offset)
	{
		const size_t i = (static_cast<size_t>(FirstQuery) + Offset) % m_aRequests.size();
		auto &Request = m_aRequests[i];
		const EQuery Query = static_cast<EQuery>(i);
		if(Request.m_pHttp && Request.m_pHttp->Done())
		{
			Changed = true;
			if(Request.m_pHttp->State() == EHttpState::DONE && Request.m_pHttp->StatusCode() == 200)
			{
				try
				{
					auto pJob = std::make_shared<CParseJob>(Request.m_pHttp, Query, m_Community, m_Map, m_Player, m_Data, m_Generation);
					pJob->NotifyOnCompletion(m_QueryCompleted.Signal());
					if(Engine()->TryAddJob(pJob))
						Request.m_pJob = std::move(pJob);
				}
				catch(const std::bad_alloc &)
				{
					// 创建失败和入队被拒都沿用解析失败的退避。
				}
				if(!Request.m_pJob)
				{
					Request.m_Done = Request.m_Attempts >= 2;
					Request.m_NotBefore = CurrentTime + 3.0;
				}
			}
			else
			{
				const auto RetryAfter = Request.m_pHttp->ResultRetryAfterSeconds();
				Request.m_NotBefore = CurrentTime + std::max<int64_t>(3, RetryAfter.value_or(3));
				if(RetryAfter)
					m_NextRequest = std::max(m_NextRequest, Request.m_NotBefore);
				Request.m_Done = Request.m_Attempts >= 2;
			}
			Request.m_pHttp.reset();
		}
		if(Request.m_pJob && Request.m_pJob->Finished())
		{
			Changed = true;
			if(Request.m_pJob->State() == IJob::STATE_DONE && Request.m_pJob->m_Generation == m_Generation && Request.m_pJob->m_Success)
			{
				MergeResult(Query, Request.m_pJob->m_Result);
				Request.m_Succeeded = true;
				Request.m_Done = true;
				// 展示期间给延迟入榜的成绩留出刷新机会，沿用同一请求间隔与限流退避。
				const bool RankQuery = Query == EQuery::PLAYER || Query == EQuery::CHINA || Query == EQuery::RANK;
				if(m_FinishTimestamp > 0 && m_State.Visible() && Query != EQuery::MAP && Query != EQuery::IDENTITY && Query != EQuery::CHINA_SNAPSHOT && Request.m_Attempts < (RankQuery ? 5 : 2))
					Request.m_Done = false;
			}
			else
				Request.m_Done = Request.m_Attempts >= 2;
			Request.m_NotBefore = CurrentTime + 3.0;
			Request.m_pJob.reset();
		}
		if(Request.m_Done || Request.m_pHttp || Request.m_pJob)
			continue;
		const double Earliest = std::max(Request.m_NotBefore, m_NextRequest);
		if(CurrentTime < Earliest)
		{
			m_NextQueryWake = std::min(m_NextQueryWake, Earliest);
			continue;
		}
		if(Query == EQuery::CHINA_SNAPSHOT)
		{
			const auto &Official = m_aRequests[static_cast<size_t>(EQuery::CHINA)];
			if(!Official.m_Succeeded && !Official.m_Done)
				continue;
			const bool HasChinaRank = RankFirst ? pSnapshot->m_ChinaRank.m_Status == EStatus::READY : m_Data.m_ChinaRank || m_Data.m_ServerChinaRank;
			if(HasChinaRank)
			{
				Request.m_Done = true;
				Changed = true;
				continue;
			}
		}
		if(Query >= EQuery::RANK && m_Data.m_UserId < 0)
		{
			Request.m_Done = m_aRequests[static_cast<size_t>(EQuery::IDENTITY)].m_Done;
			Changed |= Request.m_Done;
			continue;
		}
		if(Query == EQuery::PROGRESS && m_Data.m_Category.empty())
		{
			Request.m_Done = m_aRequests[static_cast<size_t>(EQuery::MAP)].m_Done;
			Changed |= Request.m_Done;
			continue;
		}
		const std::string Url = QueryUrl(Query);
		if(Url.empty())
		{
			Request.m_Done = true;
			continue;
		}
		Request.m_pHttp = HttpGet(Url.c_str());
		Request.m_pHttp->Timeout({3000, 8000, 128, 5});
		Request.m_pHttp->MaxResponseSize(Query == EQuery::PLAYER ? 8 * 1024 * 1024 : 2 * 1024 * 1024);
		Request.m_pHttp->LogProgress(HTTPLOG::NONE);
		Request.m_pHttp->NotifyOnCompletion(m_QueryCompleted.Signal());
		Http()->Run(Request.m_pHttp);
		++Request.m_Attempts;
		m_NextRequest = CurrentTime + 0.5;
	}
	if(Changed)
		RefreshSnapshot();
}

void CQmFinishSummary::RefreshSnapshot()
{
	const bool BestPreview = m_State.ShowingBest();
	auto *pSnapshot = BestPreview ? m_State.MutableBestPreview() : m_State.MutableSnapshot();
	if(!pSnapshot || !m_State.Visible())
		return;
	const bool Confirmed = m_Data.m_LatestTimeMs && m_Data.m_LatestTimestamp &&
			       (*m_Data.m_LatestTimeMs + 5) / 10 == (pSnapshot->m_TimeMs + 5) / 10 &&
			       std::abs(*m_Data.m_LatestTimestamp - m_FinishTimestamp) <= 120 &&
			       (!m_Before.m_LatestTimestamp || *m_Data.m_LatestTimestamp > *m_Before.m_LatestTimestamp);
	ApplyRemote(*pSnapshot, BestPreview ? m_Data : m_Before, m_Data, !BestPreview && Confirmed);
	if(BestPreview)
	{
		pSnapshot->m_PointsGained = {-1, EStatus::UNAVAILABLE};
		pSnapshot->m_RankChange.reset();
		pSnapshot->m_ChinaRankChange.reset();
		pSnapshot->m_PreviousLocalRank.reset();
		pSnapshot->m_PreviousChinaRank.reset();
		pSnapshot->m_PreviousRank.reset();
		pSnapshot->m_PreviousPoints.reset();
		pSnapshot->m_IsFirstFinish = true;
		ApplyBestPreviewDate(*pSnapshot, m_Data);
	}
	++pSnapshot->m_Revision;
	const auto Finalize = [&](SValue &Value, EQuery Query) {
		if(Value.m_Value >= 0 || Value.m_Status == EStatus::UNAVAILABLE)
			return;
		const auto &Request = m_aRequests[static_cast<size_t>(Query)];
		if(!Request.m_Succeeded && !Request.m_Done)
			Value.m_Status = EStatus::LOADING;
		else
			Value.m_Status = EStatus::UNAVAILABLE;
	};
	const bool Ddnet = m_Community == ECommunity::DDNET;
	Finalize(pSnapshot->m_Rank, Ddnet ? EQuery::PLAYER : EQuery::RANK);
	Finalize(pSnapshot->m_ChinaRank, EQuery::CHINA);
	if(Ddnet && pSnapshot->m_ChinaRank.m_Value < 0 && !m_aRequests[static_cast<size_t>(EQuery::CHINA_SNAPSHOT)].m_Done)
		pSnapshot->m_ChinaRank.m_Status = EStatus::LOADING;
	Finalize(pSnapshot->m_Points, Ddnet ? EQuery::PLAYER : EQuery::POINTS);
	Finalize(pSnapshot->m_CompletedMaps, Ddnet ? EQuery::PLAYER : EQuery::PROGRESS);
	Finalize(pSnapshot->m_TotalMaps, Ddnet ? EQuery::PLAYER : EQuery::PROGRESS);
}

void CQmFinishSummary::StartRun(int StartTick)
{
	m_RunStartTick = StartTick;
	if(m_FinishGameTick < 0 || StartTick <= m_FinishGameTick)
		return;
	m_State.StartRun();
	m_ChatRankBestMs.reset();
	m_FinishTimestamp = 0;
	m_FinishGameTick = -1;
	if(m_QueriesEnabled)
		PrepareRequests(false);
}

void CQmFinishSummary::OnNewSnapshot()
{
	if(m_FinishGameTick < 0 || !UpdateContext())
		return;
	const auto &Snap = GameClient()->m_Snap;
	if(!Snap.m_pGameInfoObj || (Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME) ||
		Snap.m_SpecInfo.m_Active || !Snap.m_pLocalCharacter || !Snap.m_pLocalPrevCharacter ||
		Client()->GameTick(m_Connection) <= m_FinishGameTick)
		return;
	// broadcast/none 计时模式没有起跑 tick，复用录像功能的起跑线检测。
	const vec2 Previous(Snap.m_pLocalPrevCharacter->m_X, Snap.m_pLocalPrevCharacter->m_Y);
	const vec2 Current(Snap.m_pLocalCharacter->m_X, Snap.m_pLocalCharacter->m_Y);
	if(GameClient()->RaceHelper()->IsStart(Previous, Current))
		StartRun(Client()->GameTick(m_Connection));
}

IGraphics::CTextureHandle CQmFinishSummary::CoverTexture() const
{
	return Graphics()->IsTextureHandleAllocated(m_CoverTexture) ? m_CoverTexture : IGraphics::CTextureHandle();
}

void CQmFinishSummary::OnUpdate()
{
	if(!g_Config.m_QmFinishSummary && !g_Config.m_QmFinishSummaryPreview && m_Community == ECommunity::NONE)
		return;
	if(!UpdateContext())
	{
		g_Config.m_QmFinishSummaryPreview = 0;
		return;
	}
	const bool HudEnabled = g_Config.m_QmHudIslandEnabled && g_Config.m_ClShowhud;
	if(!HudEnabled)
		g_Config.m_QmFinishSummaryPreview = 0;
	if(!HudEnabled || (!g_Config.m_QmFinishSummary && !m_State.Previewing()))
		m_State.Dismiss();
	const bool WantQueries = HudEnabled && (g_Config.m_QmFinishSummary || g_Config.m_QmFinishSummaryPreview || (m_State.Visible() && m_State.Previewing()));
	if(WantQueries && !m_QueriesEnabled)
		PrepareRequests(false);
	else if(!WantQueries && m_QueriesEnabled)
	{
		CancelRequests();
		m_QueriesEnabled = false;
	}
	const double CurrentTime = Now();
	const auto *pGameInfo = GameClient()->m_Snap.m_pGameInfoObj;
	const int StartTick = pGameInfo && (pGameInfo->m_GameStateFlags & GAMESTATEFLAG_RACETIME) && pGameInfo->m_WarmupTimer < 0 && pGameInfo->m_WarmupTimer > std::numeric_limits<int>::min() ? -pGameInfo->m_WarmupTimer : -1;
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active && StartTick > 0 && m_RunStartTick != StartTick)
		StartRun(StartTick);
	const bool WasVisible = m_State.Visible();
	m_State.Advance(CurrentTime);
	if(WasVisible && !m_State.Visible())
		CancelRequests();
	if(WantQueries)
		UpdateRequests(CurrentTime);
	// 展示时从当前通关快照取图；限频刷新也能在封面更新或设备重建后拿到新纹理。
	const auto *pSnapshot = m_State.Snapshot();
	if(m_State.Visible() && pSnapshot && CurrentTime >= m_NextCoverRequest)
	{
		CQmMapCovers::SImage Cover;
		if(!pSnapshot->m_Thumbnail.empty())
			GameClient()->m_MapCovers.Get(pSnapshot->m_Thumbnail.c_str(), CQmMapCovers::ERole::SUMMARY, &Cover);
		m_CoverTexture = Cover.m_Texture;
		m_NextCoverRequest = CurrentTime + 0.25;
	}
	if(!m_State.Visible() || m_State.ShowingBest())
	{
		m_PreviousBest = m_Data.m_BestTimeMs;
		m_PreviousHistoryKnown = m_Data.m_HistoryKnown;
		if(GameClient()->m_ReceivedDDNetPlayerFinishTimes)
		{
			const auto &Player = GameClient()->m_aClients[m_ClientId];
			if(Player.m_FinishTimeSeconds >= 0)
			{
				m_PreviousBest = static_cast<int64_t>(Player.m_FinishTimeSeconds) * 1000 + std::max(0, Player.m_FinishTimeMillis);
				m_PreviousHistoryKnown = true;
			}
			else if(Player.m_FinishTimeSeconds == FinishTime::NOT_FINISHED_MILLIS)
			{
				m_PreviousBest.reset();
				m_PreviousHistoryKnown = true;
			}
		}
	}
	if(g_Config.m_QmFinishSummaryPreview && !GameClient()->m_Menus.IsActive())
		UpdatePreview();
}

void CQmFinishSummary::UpdatePreview()
{
	SSnapshot Best;
	if(!m_State.MutableSnapshot())
	{
		const auto RemoteBest = m_Community == ECommunity::DDNET ? m_Data.m_BestTimeMs : m_Data.m_AccountBestTimeMs;
		Best.m_TimeMs = m_PreviousBest.value_or(RemoteBest.value_or(0));
		const EQuery BestQuery = m_Community == ECommunity::DDNET ? EQuery::PLAYER : EQuery::RANK;
		if(Best.m_TimeMs <= 0 && !m_aRequests[static_cast<size_t>(BestQuery)].m_Done)
			return;
		if(Best.m_TimeMs > 0)
		{
			Best.m_Community = m_Community;
			Best.m_Map = m_Map;
			Best.m_Player = m_Player;
			char aClan[MAX_CLAN_LENGTH];
			GameClient()->FormatStreamerClan(m_ClientId, aClan, sizeof(aClan));
			Best.m_Clan = aClan;
			Best.m_ClientId = m_ClientId;
			Best.m_MaxStars = m_Community == ECommunity::AXIOM_GORES ? 3 : 5;
			Best.m_Comparison = EComparison::BEST;
			Best.m_IsFirstFinish = true;
			std::vector<SOnlineTime> vTimes;
			CollectOnlineTimes(vTimes);
			ResolveLocalRank(Best, vTimes, std::nullopt, GameClient()->m_ReceivedDDNetPlayerFinishTimes);
			m_pManagedTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(GameClient()->m_aClients[m_ClientId]);
		}
	}
	g_Config.m_QmFinishSummaryPreview = 0;
	if(m_State.Preview(Best))
	{
		m_NextCoverRequest = 0.0;
		RefreshSnapshot();
	}
}

void CQmFinishSummary::Finish(int64_t TimeMs, std::optional<int64_t> Difference, bool PersonalRecord, bool ServerRecord, bool Structured)
{
	if(TimeMs <= 0 || !UpdateContext())
		return;
	SSnapshot Snapshot;
	Snapshot.m_Community = m_Community;
	Snapshot.m_Map = m_Map;
	Snapshot.m_Player = m_Player;
	char aClan[MAX_CLAN_LENGTH];
	GameClient()->FormatStreamerClan(m_ClientId, aClan, sizeof(aClan));
	Snapshot.m_Clan = aClan;
	Snapshot.m_ClientId = m_ClientId;
	Snapshot.m_MaxStars = m_Community == ECommunity::AXIOM_GORES ? 3 : 5;
	Snapshot.m_TimeMs = TimeMs;
	Snapshot.m_IsServerBest = ServerRecord;
	ResolveComparison(Snapshot, m_PreviousBest, m_PreviousHistoryKnown, Difference, PersonalRecord);
	Snapshot.m_IsFirstFinish = Snapshot.m_Comparison == EComparison::FIRST;
	if(!m_State.Begin(std::move(Snapshot), Now(), m_RunStartTick))
	{
		if(Structured)
		{
			auto *pSnapshot = m_State.MutableSnapshot();
			if(pSnapshot)
			{
				pSnapshot->m_TimeMs = TimeMs;
				pSnapshot->m_IsServerBest = pSnapshot->m_IsServerBest || ServerRecord;
				ResolveComparison(*pSnapshot, m_Before.m_BestTimeMs, m_Before.m_HistoryKnown, Difference, PersonalRecord);
				ResolveLocalRank(*pSnapshot, m_vFinishOnlineTimes, m_Before.m_BestTimeMs, m_FinishOnlineTimesKnown);
				const bool Positive = pSnapshot->m_Comparison == EComparison::FIRST || pSnapshot->m_Comparison == EComparison::BEST || pSnapshot->m_Comparison == EComparison::IMPROVED;
				if(pSnapshot->m_LocalRank.m_Status == EStatus::READY && pSnapshot->m_LocalRank.m_Value == 1 && pSnapshot->m_LocalRankTotal.m_Value > 1 && Positive)
					pSnapshot->m_IsServerBest = true;
				RefreshSnapshot();
			}
		}
		return;
	}
	m_pManagedTeeRenderInfo = GameClient()->CreateManagedTeeRenderInfo(GameClient()->m_aClients[m_ClientId]);
	m_Before = m_Data;
	if(!m_Before.m_ChinaRank)
		m_Before.m_ChinaRank = m_Before.m_SnapshotChinaRank;
	m_ChatRankBestMs.reset();
	if(m_Before.m_ServerRank)
		m_Before.m_Rank = m_Before.m_ServerRank;
	if(m_Before.m_ServerChinaRank)
		m_Before.m_ChinaRank = m_Before.m_ServerChinaRank;
	m_Data.m_ServerRank.reset();
	m_Data.m_ServerChinaRank.reset();
	// 精确的服务端历史成绩补足网页基线；积分历史仍按对应社区身份判断。
	m_Before.m_BestTimeMs = m_PreviousBest;
	m_Before.m_HistoryKnown = m_PreviousHistoryKnown;
	m_FinishGameTick = Client()->GameTick(g_Config.m_ClDummy);
	m_FinishTimestamp = time_timestamp();
	auto &Summary = *m_State.MutableSnapshot();
	char aDate[64];
	str_timestamp_ex(m_FinishTimestamp, aDate, sizeof(aDate), "%Y-%m-%d %H:%M");
	Summary.m_FinishedAt = aDate;
	m_FinishOnlineTimesKnown = GameClient()->m_ReceivedDDNetPlayerFinishTimes;
	CollectOnlineTimes(m_vFinishOnlineTimes);
	ResolveLocalRank(Summary, m_vFinishOnlineTimes, m_PreviousBest, m_FinishOnlineTimesKnown);
	const bool Positive = Summary.m_Comparison == EComparison::FIRST || Summary.m_Comparison == EComparison::BEST || Summary.m_Comparison == EComparison::IMPROVED;
	if(Summary.m_LocalRank.m_Status == EStatus::READY && Summary.m_LocalRank.m_Value == 1 && Summary.m_LocalRankTotal.m_Value > 1 && Positive)
		Summary.m_IsServerBest = true;
	const bool Show = g_Config.m_QmFinishSummary && g_Config.m_QmHudIslandEnabled && g_Config.m_ClShowhud;
	if(Show)
	{
		PrepareRequests(true);
		if(Summary.m_IsFirstFinish)
			UpdateRequests(Now());
	}
	RefreshSnapshot();
	if(!Show)
		m_State.Dismiss();
}

void CQmFinishSummary::CollectOnlineTimes(std::vector<SOnlineTime> &vTimes) const
{
	vTimes.clear();
	for(const auto &Player : GameClient()->m_aClients)
	{
		if(!Player.m_Active)
			continue;
		SOnlineTime Entry;
		Entry.m_Identity = Player.m_aName;
		Entry.m_Known = GameClient()->m_ReceivedDDNetPlayerFinishTimes && Player.m_FinishTimeSeconds != FinishTime::UNSET;
		if(Player.m_FinishTimeSeconds >= 0)
			Entry.m_TimeMs = static_cast<int64_t>(Player.m_FinishTimeSeconds) * 1000 + std::max(0, Player.m_FinishTimeMillis);
		vTimes.push_back(std::move(Entry));
	}
}

bool CQmFinishSummary::SuppressesFinishMessage(int ClientId, int64_t TimeMs) const
{
	if(!g_Config.m_QmFinishSummary || !g_Config.m_QmHudIslandEnabled || !g_Config.m_ClShowhud ||
		Client()->State() != IClient::STATE_ONLINE || GameClient()->m_RankGhost.IsViewModeActive())
		return false;
	if(m_Connection != g_Config.m_ClDummy || m_ClientId != GameClient()->m_aLocalIds[g_Config.m_ClDummy])
		return false;
	// 收起时仍由保留快照匹配，消息沿用自身的十秒过期时间，关闭功能则立即恢复。
	return m_State.MatchesFinish(ClientId, TimeMs);
}

void CQmFinishSummary::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	const int LocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	if(LocalId < 0 || LocalId >= MAX_CLIENTS)
		return;
	if(MsgType == NETMSGTYPE_SV_RACEFINISH)
	{
		const auto *pMsg = static_cast<const CNetMsg_Sv_RaceFinish *>(pRawMsg);
		if(pMsg->m_ClientId == LocalId)
			Finish(pMsg->m_Time, pMsg->m_Diff, pMsg->m_RecordPersonal != 0, pMsg->m_RecordServer != 0, true);
	}
	else if(MsgType == NETMSGTYPE_SV_CHAT)
	{
		const auto *pMsg = static_cast<const CNetMsg_Sv_Chat *>(pRawMsg);
		if(pMsg->m_ClientId != -1 || !pMsg->m_pMessage)
			return;
		if(m_QueriesEnabled && UpdateContext() && m_Community == ECommunity::DDNET)
		{
			const double CurrentTime = Now();
			const auto BestMs = std::exchange(m_ChatRankBestMs, std::nullopt);
			const auto Parsed = ParseRankMessage(pMsg->m_pMessage, m_Player, BestMs && CurrentTime <= m_ChatRankExpires);
			if(Parsed.m_Kind == ERankMessageKind::SUMMARY_LINE)
			{
				m_ChatRankBestMs = Parsed.m_BestTimeMs;
				m_ChatRankExpires = CurrentTime + 1.0;
			}
			else if(Parsed.m_Kind == ERankMessageKind::RANK_LINE)
			{
				const auto *pSnapshot = m_State.Snapshot();
				const auto FinishMs = pSnapshot && m_State.Visible() && !m_State.ShowingBest() ? std::optional<int64_t>(pSnapshot->m_TimeMs) : std::nullopt;
				if(StoreServerRanks(m_Data, Parsed, BestMs, FinishMs))
					RefreshSnapshot();
			}
		}
		if(const auto Award = ParseFinishAward(pMsg->m_pMessage))
		{
			if(!UpdateContext() || m_Community != ECommunity::DDNET || m_AwardedTotal)
				return;
			if(auto *pSnapshot = m_State.MutableSnapshot())
			{
				ApplyServerAward(*pSnapshot, m_Before.m_Points, *Award);
				if(m_Before.m_Points && pSnapshot->m_Points.m_Value >= 0)
				{
					m_AwardedTotal = pSnapshot->m_Points.m_Value;
					m_Data.m_Points = m_AwardedTotal;
				}
				++pSnapshot->m_Revision;
			}
			return;
		}
		char aName[MAX_NAME_LENGTH];
		const int TimeMs = CRaceHelper::TimeFromFinishMessage(pMsg->m_pMessage, aName, sizeof(aName));
		if(TimeMs > 0 && str_comp(aName, GameClient()->m_aClients[LocalId].m_aName) == 0)
			Finish(TimeMs, std::nullopt, false, false, false);
	}
}
