#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_ROW_CACHE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_ROW_CACHE_H

#include "browser_score.h"

#include <base/str.h>

#include <engine/client/serverbrowser_filter.h>
#include <engine/serverbrowser.h>

#include <cstdint>
#include <cstring>

// 高亮位置相对于同一份显示文本。仅在文本或分词发生变化时重新查找 UTF-8 匹配。
class CQmBrowserHighlight
{
	int m_Offset = 0;
	int m_Bytes = 0;

public:
	void Resolve(const CServerBrowserFilter &Filter, const char *pText)
	{
		const auto Hit = Filter.Highlight(pText);
		m_Offset = Hit.m_pBegin ? static_cast<int>(Hit.m_pBegin - pText) : 0;
		m_Bytes = Hit.m_Bytes;
	}

	template<typename F>
	bool Print(const char *pText, F &&PrintFn) const
	{
		if(!m_Bytes)
			return false;
		PrintFn(pText + m_Offset, m_Bytes);
		return true;
	}
};

// 玩家卡片只记分数、姓名和战队，皮肤、好友按钮和离开状态仍按当前玩家读取。
class CQmBrowserPlayerRow
{
	char m_aName[sizeof(CServerInfo::CClient::m_aName)]{};
	char m_aClan[sizeof(CServerInfo::CClient::m_aClan)]{};
	CQmBrowserHighlight m_NameHit;
	CQmBrowserHighlight m_ClanHit;
	uint64_t m_Search = 0;
	bool m_Ready = false;
	bool m_Player = false;
	int m_Score = 0;
	CServerInfo::EClientScoreKind m_Kind = CServerInfo::CLIENT_SCORE_KIND_UNSPECIFIED;
	char m_aScore[16]{};

public:
	struct SPreview
	{
		const char *m_pSkin = nullptr;
		bool m_CustomColors = false;
		int m_Body = 0;
		int m_Feet = 0;
		bool m_Interactive = false;
	};

	// 只在绘制当前行时借用皮肤名。仅报告 0.7 部件时使用经典默认外观，不提供名称按钮。
	static SPreview Preview(const CServerInfo::CClient &Client)
	{
		if(Client.m_aSkin[0])
			return {Client.m_aSkin, Client.m_CustomSkinColors, Client.m_CustomSkinColorBody, Client.m_CustomSkinColorFeet, true};
		if(Client.m_aaSkin7[protocol7::SKINPART_BODY][0])
			return {"default"};
		return {};
	}

	void Update(const CServerInfo::CClient &Client, CServerInfo::EClientScoreKind Kind, const CServerBrowserFilter &Search)
	{
		const int ScoreValue = Client.m_Player ? Client.m_Score : 0;
		if(!m_Ready || m_Player != Client.m_Player || m_Score != ScoreValue || m_Kind != Kind)
		{
			m_Player = Client.m_Player;
			m_Score = ScoreValue;
			m_Kind = Kind;
			QmFormatBrowserScore(m_aScore, Client, Kind);
		}
		if(!m_Ready || m_Search != Search.Revision() || str_comp(m_aName, Client.m_aName) || str_comp(m_aClan, Client.m_aClan))
		{
			std::memcpy(m_aName, Client.m_aName, sizeof(m_aName));
			std::memcpy(m_aClan, Client.m_aClan, sizeof(m_aClan));
			m_NameHit.Resolve(Search, m_aName);
			m_ClanHit.Resolve(Search, m_aClan);
			m_Search = Search.Revision();
		}
		m_Ready = true;
	}

	const char *Score() const { return m_aScore; }
	const char *Name() const { return m_aName; }
	const char *Clan() const { return m_aClan; }
	template<typename F>
	bool PrintName(F &&PrintFn) const { return m_NameHit.Print(m_aName, PrintFn); }
	template<typename F>
	bool PrintClan(F &&PrintFn) const { return m_ClanHit.Print(m_aClan, PrintFn); }
};

// 只有可见的标签槽保存文本快照。重发同一内容时仍能复用已经排好的标签。
struct SQmBrowserMapSource
{
	char m_aName[sizeof(CServerInfo::m_aName)]{};
	char m_aMap[sizeof(CServerInfo::m_aMap)]{};
	char m_aGameType[sizeof(CServerInfo::m_aGameType)]{};
	char m_aCommunityId[sizeof(CServerInfo::m_aCommunityId)]{};
	char m_aCommunityType[sizeof(CServerInfo::m_aCommunityType)]{};

	bool Matches(const CServerInfo &Server) const
	{
		return str_comp(m_aMap, Server.m_aMap) == 0 && str_comp(m_aName, Server.m_aName) == 0 &&
		       str_comp(m_aGameType, Server.m_aGameType) == 0 && str_comp(m_aCommunityId, Server.m_aCommunityId) == 0 &&
		       str_comp(m_aCommunityType, Server.m_aCommunityType) == 0;
	}

	void Set(const CServerInfo &Server)
	{
		// 同尺寸字段按原字节保存，高亮边界与来源保持一致。
		std::memcpy(m_aName, Server.m_aName, sizeof(m_aName));
		std::memcpy(m_aMap, Server.m_aMap, sizeof(m_aMap));
		std::memcpy(m_aGameType, Server.m_aGameType, sizeof(m_aGameType));
		std::memcpy(m_aCommunityId, Server.m_aCommunityId, sizeof(m_aCommunityId));
		std::memcpy(m_aCommunityType, Server.m_aCommunityType, sizeof(m_aCommunityType));
	}
};

// 每个可见槽位只保存值。排序、滚动、语言切换或后台原位替换同一服务器后，
// 以当前字段重新判定，绝不跨帧保存服务器、翻译或目录条目的指针。
class CQmBrowserRowCache
{
public:
	struct SLabels
	{
		char m_aShortName[sizeof(CServerInfo::m_aName)]{};
		char m_aDifficulty[128]{};
		char m_aTooltip[192]{};
		bool m_NeedsRequest = false;
	};

private:
	struct SNumber
	{
		char m_aText[64]{};
		int m_Value = 0;

		const char *Decimal(int Value)
		{
			if(!m_aText[0] || m_Value != Value)
			{
				m_Value = Value;
				str_format(m_aText, sizeof(m_aText), "%d", Value);
			}
			return m_aText;
		}
	};
	SQmBrowserMapSource m_Source;
	uint64_t m_SourceRevision = 0;
	uint64_t m_VisitedRevision = 0;
	uint64_t m_PingRevision = 0;
	int64_t m_RetryAt = 0;
	bool m_Chinese = false;
	bool m_ChineseKnown = false;
	SLabels m_Labels;
	CQmBrowserHighlight m_NameHit;
	CQmBrowserHighlight m_MapHit;
	uint64_t m_Catalog = 0;
	uint64_t m_Language = 0;
	uint64_t m_Search = 0;
	uint64_t m_Favorites = 0;
	bool m_Ready = false;
	bool m_Shorten = false;
	bool m_FavoriteReady = false;
	bool m_Favorite = false;
	SNumber m_Friends;
	SNumber m_Players;
	int m_MaxPlayers = 0;
	SNumber m_QmClients;
	SNumber m_Ping;

public:
	// 只在看得见这行时补测。其他端口占用同 IP 时保留引擎的到期时间，排队结束由引擎通知。
	template<typename TBrowser>
	bool Visit(const CServerInfo &Server, TBrowser &Browser, uint64_t PingRevision, int64_t Now, bool Shorten)
	{
		const bool Changed = !Server.m_BrowserRevision || m_VisitedRevision != Server.m_BrowserRevision;
		if(Changed || m_PingRevision != PingRevision || (m_RetryAt && Now >= m_RetryAt))
		{
			m_RetryAt = Browser.RequestServerPing(Server.m_aAddresses[0]);
			m_PingRevision = PingRevision;
		}
		if(Changed)
		{
			m_VisitedRevision = Server.m_BrowserRevision;
			m_ChineseKnown = false;
		}
		if(Shorten && !m_ChineseKnown)
		{
			m_Chinese = Browser.IsChineseServer(Server);
			m_ChineseKnown = true;
		}
		return Shorten && m_Chinese;
	}

	template<typename F>
	void Update(const CServerInfo &Server, bool Shorten, uint64_t Catalog, uint64_t Language, const CServerBrowserFilter &Search, F &&Prepare)
	{
		const bool SameSource = Server.m_BrowserRevision && m_SourceRevision == Server.m_BrowserRevision;
		const bool Changed = !m_Ready || m_Shorten != Shorten || m_Catalog != Catalog || m_Language != Language ||
				     (!SameSource && !m_Source.Matches(Server));
		if(Changed)
		{
			SLabels Next;
			Prepare(Next);
			m_Labels = Next;
			m_Source.Set(Server);
			m_Catalog = Catalog;
			m_Language = Language;
			m_Shorten = Shorten;
			m_Ready = true;
			m_FavoriteReady = false;
		}
		m_SourceRevision = Server.m_BrowserRevision;
		if(Changed || m_Search != Search.Revision())
		{
			m_Search = Search.Revision();
			m_NameHit.Resolve(Search, Name());
			m_MapHit.Resolve(Search, m_Source.m_aMap);
		}
	}

	const SLabels &Labels() const { return m_Labels; }
	const char *Name() const { return m_Labels.m_aShortName[0] ? m_Labels.m_aShortName : m_Source.m_aName; }

	template<typename F>
	bool PrintHighlight(bool Map, F &&PrintFn) const
	{
		return Map ? m_MapHit.Print(m_Source.m_aMap, PrintFn) : m_NameHit.Print(Name(), PrintFn);
	}

	const char *Map() const { return m_Source.m_aMap; }

	template<typename F>
	bool IsFavorite(uint64_t Revision, F &&Lookup)
	{
		if(!m_FavoriteReady || m_Favorites != Revision)
		{
			m_Favorite = Lookup(m_Source.m_aMap);
			m_Favorites = Revision;
			m_FavoriteReady = true;
		}
		return m_Favorite;
	}

	const char *Friends(int Count) { return m_Friends.Decimal(Count); }
	const char *QmClients(int Count) { return m_QmClients.Decimal(Count); }

	const char *Players(int Count, int Maximum)
	{
		if(!m_Players.m_aText[0] || m_Players.m_Value != Count || m_MaxPlayers != Maximum)
		{
			m_Players.m_Value = Count;
			m_MaxPlayers = Maximum;
			str_format(m_Players.m_aText, sizeof(m_Players.m_aText), "%i/%i", Count, Maximum);
		}
		return m_Players.m_aText;
	}

	const char *Ping(int Latency)
	{
		if(!m_Ping.m_aText[0] || m_Ping.m_Value != Latency)
		{
			m_Ping.m_Value = Latency;
			CServerInfo::FormatLatency(m_Ping.m_aText, Latency);
		}
		return m_Ping.m_aText;
	}
};

#endif
