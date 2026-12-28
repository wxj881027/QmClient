#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FILTER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FILTER_H

#include "map_vote_difficulty.h"

#include <base/str.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// 服务器筛选的三态布尔谓词、排除掩码与文本 token 匹配。
// 渲染层只负责把 CServerInfo / 目录条目映射成这里的纯输入，筛选语义全部在本文件。
namespace QmServerFilter
{
	// 布尔筛选位序固定：位序即排除掩码位，新增只能追加到末尾。
	enum EBoolFilter
	{
		BOOL_HAS_PLAYERS = 0,
		BOOL_NOT_FULL,
		BOOL_HAS_FRIENDS,
		BOOL_NO_PASSWORD,
		BOOL_NO_LOGIN,
		BOOL_EMPTY_ONLY,
		BOOL_UNFINISHED,
		BOOL_COUNT,
	};

	// 三态：未启用 / 必须满足 / 必须不满足（右键 NOT）。
	enum ETriState
	{
		TRI_OFF = 0,
		TRI_INCLUDE = 1,
		TRI_EXCLUDE = 2,
	};

	inline int ResolveTriState(bool Included, int ExcludeMask, int Index)
	{
		if(Index < 0 || Index >= BOOL_COUNT)
			return TRI_OFF;
		if((ExcludeMask & (1 << Index)) != 0)
			return TRI_EXCLUDE;
		return Included ? TRI_INCLUDE : TRI_OFF;
	}

	// 左键：未选→包含，包含→未选，排除→未选；右键：排除↔未选，包含→排除。
	inline int NextTriState(int Current, bool RightClick)
	{
		if(RightClick)
			return Current == TRI_EXCLUDE ? TRI_OFF : TRI_EXCLUDE;
		return Current == TRI_OFF ? TRI_INCLUDE : TRI_OFF;
	}

	inline void ApplyTriState(bool &Included, int &ExcludeMask, int Index, int NewState)
	{
		if(Index < 0 || Index >= BOOL_COUNT)
			return;
		const int Bit = 1 << Index;
		Included = NewState == TRI_INCLUDE;
		if(NewState == TRI_EXCLUDE)
			ExcludeMask |= Bit;
		else
			ExcludeMask &= ~Bit;
	}

	struct SBoolFacts
	{
		bool m_aValue[BOOL_COUNT] = {};
	};

	inline bool MatchesBoolFilters(const int *pStates, const SBoolFacts &Facts)
	{
		if(pStates == nullptr)
			return true;
		for(int Index = 0; Index < BOOL_COUNT; ++Index)
		{
			if(pStates[Index] == TRI_INCLUDE && !Facts.m_aValue[Index])
				return false;
			if(pStates[Index] == TRI_EXCLUDE && Facts.m_aValue[Index])
				return false;
		}
		return true;
	}

	// 与搜索引擎 ParseServerFilterTokens 相同的分号分词与引号精确匹配语义。
	struct STextToken
	{
		std::string m_Text;
		bool m_Exact = false;
	};

	inline void ParseTextTokens(const char *pInput, std::vector<STextToken> &vTokens)
	{
		vTokens.clear();
		if(pInput == nullptr || pInput[0] == '\0')
			return;
		char aToken[512];
		char aTrimmed[512];
		const char *pStr = pInput;
		while((pStr = str_next_token(pStr, ";", aToken, sizeof(aToken))) != nullptr)
		{
			str_copy(aTrimmed, str_utf8_skip_whitespaces(aToken));
			str_utf8_trim_right(aTrimmed);
			const int Length = str_length(aTrimmed);
			if(Length == 0)
				continue;
			STextToken Token;
			if(aTrimmed[0] == '"' && aTrimmed[Length - 1] == '"')
			{
				Token.m_Exact = true;
				Token.m_Text.assign(aTrimmed + 1, Length > 1 ? Length - 2 : 0);
			}
			else
			{
				Token.m_Text.assign(aTrimmed, Length);
			}
			vTokens.push_back(std::move(Token));
		}
	}

	inline bool TokenMatchesText(const STextToken &Token, const char *pText)
	{
		if(pText == nullptr || pText[0] == '\0' || Token.m_Text.empty())
			return false;
		if(Token.m_Exact)
			return str_comp(pText, Token.m_Text.c_str()) == 0;
		return str_utf8_find_nocase(pText, Token.m_Text.c_str()) != nullptr;
	}

	// 识别「3★」「3星」这类星级搜索词；其余返回 false。
	inline bool ParseStarToken(const char *pText, int &OutStars)
	{
		OutStars = -1;
		if(pText == nullptr || pText[0] < '0' || pText[0] > '5')
			return false;
		const char *pAfter = pText + 1;
		if(*pAfter == '\0')
			return false;
		const int Stars = pText[0] - '0';
		if(str_comp(pAfter, "\xE2\x98\x85") != 0 && str_comp(pAfter, "星") != 0)
			return false;
		OutStars = Stars;
		return true;
	}

	inline bool TokenMatchesCategory(const STextToken &Token, const char *pCategory, const char *pCategoryDisplay = nullptr)
	{
		if(pCategory == nullptr || pCategory[0] == '\0')
			return false;
		const int TokenBit = QmMapVotes::MapBrowserCategoryBit(Token.m_Text.c_str());
		const int ServerBit = QmMapVotes::MapBrowserCategoryBit(pCategory);
		if(TokenBit >= 0 && ServerBit >= 0 && TokenBit == ServerBit)
			return true;
		if(TokenMatchesText(Token, pCategory))
			return true;
		return pCategoryDisplay != nullptr && TokenMatchesText(Token, pCategoryDisplay);
	}

	inline bool TokenMatchesStars(const STextToken &Token, int Stars)
	{
		int TokenStars = -1;
		return Stars >= 0 && ParseStarToken(Token.m_Text.c_str(), TokenStars) && TokenStars == Stars;
	}

	enum EExtraHit
	{
		EXTRA_GAMETYPE = 1 << 0,
		EXTRA_CATEGORY = 1 << 1,
		EXTRA_STARS = 1 << 2,
	};

	// 搜索引擎原本只匹配服务器名/地图/玩家；这里补齐游戏类型、社区类型与难度（类别/星级）。
	inline int MatchExtraFields(const STextToken &Token, const char *pGameType, const char *pCommunityType, const char *pCategory, const char *pCategoryDisplay, int Stars)
	{
		int Hit = 0;
		if(TokenMatchesText(Token, pGameType) || TokenMatchesText(Token, pCommunityType))
			Hit |= EXTRA_GAMETYPE;
		if(TokenMatchesCategory(Token, pCategory, pCategoryDisplay))
			Hit |= EXTRA_CATEGORY;
		if(TokenMatchesStars(Token, Stars))
			Hit |= EXTRA_STARS;
		return Hit;
	}

	// 单个 token 是否可能命中难度（星级/类别）。部分匹配（如 "brut"）也算，
	// 与 TokenMatchesCategory 的子串匹配语义保持一致。
	inline bool TokenMayMatchDifficulty(const STextToken &Token, const char *const *ppExtraCategoryNames = nullptr, size_t ExtraCategoryNameCount = 0)
	{
		int Stars = -1;
		if(ParseStarToken(Token.m_Text.c_str(), Stars) || QmMapVotes::MapBrowserCategoryBit(Token.m_Text.c_str()) >= 0)
			return true;
		for(const char *pKey : QmMapVotes::s_apMapBrowserCategoryKeys)
		{
			if(TokenMatchesText(Token, pKey))
				return true;
		}
		if(ppExtraCategoryNames != nullptr)
		{
			for(size_t Index = 0; Index < ExtraCategoryNameCount; ++Index)
			{
				if(TokenMatchesText(Token, ppExtraCategoryNames[Index]))
					return true;
			}
		}
		return false;
	}

	// 文本筛选里是否包含需要难度目录才能判定的 token（类别名或 N★）。
	// 可通过 ppExtraCategoryNames 补充各语言本地化显示名，避免部分匹配漏判。
	inline bool TextMayMatchDifficulty(const char *pSearch, const char *pExclude, const char *const *ppExtraCategoryNames = nullptr, size_t ExtraCategoryNameCount = 0)
	{
		std::vector<STextToken> vTokens;
		for(const char *pInput : {pSearch, pExclude})
		{
			ParseTextTokens(pInput, vTokens);
			for(const STextToken &Token : vTokens)
			{
				if(TokenMayMatchDifficulty(Token, ppExtraCategoryNames, ExtraCategoryNameCount))
					return true;
			}
		}
		return false;
	}
}

#endif
