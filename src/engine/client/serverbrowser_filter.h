#ifndef ENGINE_CLIENT_SERVERBROWSER_FILTER_H
#define ENGINE_CLIENT_SERVERBROWSER_FILTER_H

#include <base/str.h>

#include <engine/serverbrowser.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 筛选和高亮共用分词与引号规则。仅在输入变化时分配，结果不借用配置或输入框的缓冲。
class CServerBrowserFilter
{
	struct SToken
	{
		std::string m_Text;
		bool m_Exact;
		bool m_LoneQuote;
	};

	std::string m_Input;
	std::vector<SToken> m_vTokens;
	uint64_t m_Revision = 0;

public:
	template<size_t N>
	bool Set(const char (&aInput)[N])
	{
		if(m_Input == aInput)
			return false;
		std::vector<SToken> vTokens;
		const char *pStr = aInput;
		char aToken[N], aTrimmed[N];
		while((pStr = str_next_token(pStr, IServerBrowser::SEARCH_EXCLUDE_TOKEN, aToken, sizeof(aToken))))
		{
			str_copy(aTrimmed, str_utf8_skip_whitespaces(aToken));
			str_utf8_trim_right(aTrimmed);
			const int Length = str_length(aTrimmed);
			if(Length == 0)
				continue;
			if(aTrimmed[0] == '"' && aTrimmed[Length - 1] == '"')
				vTokens.push_back({Length > 1 ? std::string(aTrimmed + 1, Length - 2) : std::string(), true, Length == 1});
			else
				vTokens.push_back({aTrimmed, false, false});
		}
		m_Input = aInput;
		m_vTokens.swap(vTokens);
		++m_Revision;
		return true;
	}

	bool Active() const { return !m_Input.empty(); }
	bool SameInput(const char *pInput) const { return m_Input == pInput; }
	uint64_t Revision() const { return m_Revision; }

	template<typename TMatch>
	void ForEachToken(const TMatch &Match) const
	{
		for(const auto &Token : m_vTokens)
			Match(Token.m_Text.c_str(), Token.m_Exact);
	}

	void Invalidate() { ++m_Revision; }

	bool Matches(const char *pText) const
	{
		for(const auto &Token : m_vTokens)
		{
			if(Token.m_Exact ? str_comp(pText, Token.m_Text.c_str()) == 0 : str_utf8_find_nocase(pText, Token.m_Text.c_str()) != nullptr)
				return true;
		}
		return false;
	}

	struct SHighlight
	{
		const char *m_pBegin;
		int m_Bytes;
	};

	SHighlight Highlight(const char *pText) const
	{
		for(const auto &Token : m_vTokens)
		{
			// 单个未闭合的引号在原筛选里匹配空字段，高亮则查找字面的引号。
			if(Token.m_Exact && !Token.m_LoneQuote)
			{
				if(!Token.m_Text.empty() && str_comp(pText, Token.m_Text.c_str()) == 0)
					return {pText, static_cast<int>(Token.m_Text.size())};
				continue;
			}
			const char *pEnd = nullptr;
			const char *pBegin = str_utf8_find_nocase(pText, Token.m_LoneQuote ? "\"" : Token.m_Text.c_str(), &pEnd);
			if(pBegin && pEnd && pBegin < pEnd)
				return {pBegin, static_cast<int>(pEnd - pBegin)};
		}
		return {nullptr, 0};
	}
};

// 只依赖服务器内容及查询的派生量。延迟、收藏、好友、排序方向均不改变这些结果。
class CServerBrowserFilterCache
{
	static bool Connecting(const CServerInfo::CClient &Client)
	{
		return Client.m_aClan[0] == '\0' && str_comp(Client.m_aName, "(connecting)") == 0;
	}

	struct SRow
	{
		int m_ConnectingClients = -1;
		int m_ConnectingPlayers = 0;
		uint64_t m_SearchRevision = 0;
		uint64_t m_ExcludeRevision = 0;
		int m_SearchHit = 0;
		bool m_SkipConnecting = false;
		bool m_Excluded = false;
	};

	std::vector<SRow> m_vRows;
	CServerBrowserFilter m_Include;
	CServerBrowserFilter m_Exclude;
	bool m_SkipConnecting = false;

	static int FilteredPlayers(SRow &Row, const CServerInfo &Info, bool SkipSpectators, bool SkipConnecting)
	{
		const int Count = SkipSpectators ? Info.m_NumPlayers : Info.m_NumClients;
		if(!SkipConnecting)
			return Count;
		if(Row.m_ConnectingClients < 0)
		{
			Row.m_ConnectingClients = 0;
			for(const auto &Client : Info.m_vClients)
			{
				if(!Connecting(Client))
					continue;
				++Row.m_ConnectingClients;
				if(Client.m_Player)
					++Row.m_ConnectingPlayers;
			}
		}
		return Count - (SkipSpectators ? Row.m_ConnectingPlayers : Row.m_ConnectingClients);
	}

public:
	template<size_t N, size_t M>
	void Prepare(size_t Count, const char (&aInclude)[N], const char (&aExclude)[M], bool SkipConnecting)
	{
		m_vRows.resize(Count);
		// 输入变化时只更新分词。通过前置筛选的行在实际匹配时分别检查两个版本。
		m_Include.Set(aInclude);
		m_Exclude.Set(aExclude);
		m_SkipConnecting = SkipConnecting;
	}

	bool SameQuery(const char *pInclude, const char *pExclude) const
	{
		return m_Include.SameInput(pInclude) && m_Exclude.SameInput(pExclude);
	}

	bool InvalidateQuickMatches()
	{
		if(!m_Include.Active() && !m_Exclude.Active())
			return false;
		m_Include.Invalidate();
		m_Exclude.Invalidate();
		return true;
	}

	void Clear() { m_vRows.clear(); }
	void Invalidate(size_t Index)
	{
		if(Index < m_vRows.size())
			m_vRows[Index] = {};
	}

	static int CountPlayers(const CServerInfo &Info, bool SkipSpectators, bool SkipConnecting)
	{
		SRow Row;
		return FilteredPlayers(Row, Info, SkipSpectators, SkipConnecting);
	}

	int CountPlayers(size_t Index, const CServerInfo &Info, bool SkipSpectators)
	{
		return FilteredPlayers(m_vRows[Index], Info, SkipSpectators, m_SkipConnecting);
	}

	using FQuickSearch = std::function<int(const CServerInfo *, const char *, bool)>;
	using FQuickExclude = std::function<bool(const CServerInfo *, const char *, bool)>;

	bool Matches(size_t Index, CServerInfo &Info, const FQuickSearch &Search = {}, const FQuickExclude &Exclude = {})
	{
		SRow &Row = m_vRows[Index];
		if(m_Include.Active())
		{
			if(Row.m_SearchRevision != m_Include.Revision() || Row.m_SkipConnecting != m_SkipConnecting)
			{
				int Hits = 0;
				if(m_Include.Matches(Info.m_aName))
					Hits |= IServerBrowser::QUICK_SERVERNAME;
				if(m_Include.Matches(Info.m_aMap))
					Hits |= IServerBrowser::QUICK_MAPNAME;
				for(const auto &Client : Info.m_vClients)
				{
					if(m_SkipConnecting && Connecting(Client))
						continue;
					if(m_Include.Matches(Client.m_aName) || m_Include.Matches(Client.m_aClan))
					{
						Hits |= IServerBrowser::QUICK_PLAYER;
						break;
					}
				}
				if(Search)
					m_Include.ForEachToken([&](const char *pToken, bool Exact) {
						Hits |= Search(&Info, pToken, Exact);
					});
				Row.m_SearchHit = Hits;
				Row.m_SearchRevision = m_Include.Revision();
				Row.m_SkipConnecting = m_SkipConnecting;
			}
			Info.m_QuickSearchHit = Row.m_SearchHit;
			if(!Row.m_SearchHit)
				return false;
		}
		if(!m_Exclude.Active())
			return true;
		if(Row.m_ExcludeRevision != m_Exclude.Revision())
		{
			Row.m_Excluded = m_Exclude.Matches(Info.m_aName) || m_Exclude.Matches(Info.m_aMap) || m_Exclude.Matches(Info.m_aGameType);
			if(!Row.m_Excluded && Exclude)
				m_Exclude.ForEachToken([&](const char *pToken, bool Exact) {
					Row.m_Excluded = Row.m_Excluded || Exclude(&Info, pToken, Exact);
				});
			Row.m_ExcludeRevision = m_Exclude.Revision();
		}
		return !Row.m_Excluded;
	}
};

#endif
