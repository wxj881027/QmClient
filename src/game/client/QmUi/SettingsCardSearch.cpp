#include "QmCardRegistry.h"
#include "SettingsSearchQuery.h"
#include "cards/QmCardCatalogSearch.h"

#include <game/localization.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace
{
	using namespace qm_card_registry;

#include "SettingsSearchPinyin.inc"

	bool IsCjk(char32_t Code)
	{
		return (Code >= 0x3040 && Code <= 0x30ff) || (Code >= 0x3400 && Code <= 0x4dbf) ||
		       (Code >= 0x4e00 && Code <= 0x9fff) || (Code >= 0xac00 && Code <= 0xd7a3);
	}

	std::string_view Pinyin(char32_t Code)
	{
		return Code >= 0x3400 && Code < 0xa000 ? s_apPinyin[s_aPinyinIndices[Code - 0x3400]] : "";
	}

	bool IsLatin(char32_t Code)
	{
		return Code >= 'a' && Code <= 'z';
	}

	bool IsIdentifierChar(char32_t Code)
	{
		return IsLatin(Code) || (Code >= '0' && Code <= '9') || Code == '_';
	}

	std::string_view ConfigBody(std::string_view Text)
	{
		if(Text.starts_with("qm_") || Text.starts_with("cl_"))
			Text.remove_prefix(3);
		return Text;
	}

	// 最多两次编辑。跳过公共前缀，只有首个差异产生分支，递归深度受编辑预算限制。
	template<typename T>
	int EditDistance(std::basic_string_view<T> A, std::basic_string_view<T> B, int Budget)
	{
		constexpr int MISS = 3;
		if(A.size() > B.size() + Budget || B.size() > A.size() + Budget)
			return MISS;
		while(!A.empty() && !B.empty() && A.front() == B.front())
		{
			A.remove_prefix(1);
			B.remove_prefix(1);
		}
		if(A.empty() || B.empty())
			return static_cast<int>(A.size() + B.size());
		if(Budget == 0)
			return MISS;
		int Best = std::min({EditDistance(A.substr(1), B.substr(1), Budget - 1),
			EditDistance(A.substr(1), B, Budget - 1), EditDistance(A, B.substr(1), Budget - 1)});
		if(A.size() >= 2 && B.size() >= 2 && A[0] == B[1] && A[1] == B[0])
			Best = std::min(Best, EditDistance(A.substr(2), B.substr(2), Budget - 1));
		// 换位后在两字之间插入一字（或反向删除）同样只需两次编辑。
		if(Budget == 2 && A.size() >= 2 && B.size() >= 3 && A[0] == B[2] && A[1] == B[0] && A.substr(2) == B.substr(3))
			Best = std::min(Best, 1);
		if(Budget == 2 && A.size() >= 3 && B.size() >= 2 && A[0] == B[1] && A[2] == B[0] && A.substr(3) == B.substr(2))
			Best = std::min(Best, 1);
		return std::min(MISS, Best + 1);
	}

	enum EField
	{
		DESCRIPTION = 1,
		KEYWORD,
		ALIAS,
		CONFIG,
		LABEL,
		TITLE
	};

	// 分档决定排序，档内再比较字段、词首、整词及紧凑度。
	constexpr size_t MAX_MATCHES = 3;
	// 定位键不随展示条数截断：同分命中可能排在同组后续行，截断会让搜索找不到该行。
	constexpr size_t MAX_KEYS = 24;
	constexpr int TIER = 1000;
	constexpr int EXACT = 3 * TIER;
	constexpr int EQUIVALENT = 2 * TIER;
	constexpr int FUZZY = TIER;

	struct SWord
	{
		std::string m_Text;
		std::u32string m_Cjk;
		std::string m_Pinyin;
		std::string m_Initials;
		std::vector<size_t> m_vSyllables;

		explicit SWord(std::string Text) :
			m_Text(std::move(Text))
		{
			const char *p = m_Text.c_str();
			if(!IsCjk(str_utf8_decode(&p)))
				return;
			p = m_Text.c_str();
			while(*p)
			{
				const char32_t Code = str_utf8_decode(&p);
				m_Cjk.push_back(Code);
			}
		}

		void IndexPinyin()
		{
			if(m_Cjk.empty() || !m_vSyllables.empty())
				return;
			m_vSyllables.reserve(m_Cjk.size() + 1);
			for(char32_t Code : m_Cjk)
			{
				const auto Reading = Pinyin(Code);
				m_vSyllables.push_back(m_Pinyin.size());
				m_Pinyin += Reading.empty() ? "#" : Reading;
				m_Initials.push_back(Reading.empty() ? '#' : Reading.front());
			}
			m_vSyllables.push_back(m_Pinyin.size());
		}
	};

	struct SField
	{
		EField m_Type;
		std::string m_Text;
		std::vector<size_t> m_vWords;
	};

	struct SRow
	{
		std::vector<SField> m_vFields;
		const SCardSettingSearch *m_pSetting = nullptr;
		std::string m_Label;
	};

	struct SCard
	{
		const SCardDefault *m_pDefault;
		std::vector<SRow> m_vRows;
	};

	struct SIndex
	{
		std::vector<SWord> m_vWords;
		std::vector<SCard> m_vCards;
		uint64_t m_Revision = 0;

		SIndex()
		{
			std::unordered_map<std::string, size_t> WordIds;
			const auto AddField = [&](SRow &Row, EField Type, const char *pText) {
				if(!pText || !*pText)
					return;
				SField Field{Type, qm_settings_search::NormalizeQuery(pText), {}};
				if(!Row.m_vFields.empty() && Row.m_vFields.back().m_Type == Type && Row.m_vFields.back().m_Text == Field.m_Text)
					return;
				const auto AddWord = [&](std::string_view Word) {
					auto [It, Inserted] = WordIds.try_emplace(std::string(Word), m_vWords.size());
					if(Inserted)
						m_vWords.emplace_back(It->first);
					if(Type == LABEL || Type == TITLE || Type == ALIAS)
						m_vWords[It->second].IndexPinyin();
					Field.m_vWords.push_back(It->second);
				};
				if(Type == CONFIG)
					AddWord(ConfigBody(Field.m_Text));
				else
				{
					const char *p = Field.m_Text.c_str();
					while(*p)
					{
						const char *pStart = p;
						const int Code = str_utf8_decode(&p);
						const bool Cjk = IsCjk(Code);
						if(!Cjk && !IsLatin(Code))
							continue;
						while(*p)
						{
							const char *pNext = p;
							const int Next = str_utf8_decode(&pNext);
							if(!(Cjk ? IsCjk(Next) : IsLatin(Next)))
								break;
							p = pNext;
						}
						AddWord({pStart, static_cast<size_t>(p - pStart)});
					}
				}
				Row.m_vFields.push_back(std::move(Field));
			};

			for(const auto &Default : Defaults())
			{
				SCard Card{&Default, {}};
				auto &Header = Card.m_vRows.emplace_back();
				AddField(Header, TITLE, Default.m_pTitle);
				if(Default.m_pTitle)
					AddField(Header, TITLE, Localize(Default.m_pTitle));
				AddField(Header, KEYWORD, Default.m_pSearchKeywords);
				AddField(Header, DESCRIPTION, Default.m_pDescription);
				if(Default.m_pDescription)
					AddField(Header, DESCRIPTION, Localize(Default.m_pDescription));
				const SCardSettingSearch *pSettings = nullptr;
				size_t Count = 0;
				qm_card_catalog::FindSearchMetadata(Default.m_pStableId, &pSettings, &Count);
				for(size_t i = 0; i < Count; ++i)
				{
					const auto &Setting = pSettings[i];
					auto &Row = Card.m_vRows.emplace_back();
					Row.m_pSetting = &Setting;
					if(Setting.m_pLabel)
					{
						Row.m_Label = Localize(Setting.m_pLabel, Setting.m_pContext);
						AddField(Row, LABEL, Setting.m_pLabel);
						AddField(Row, LABEL, Row.m_Label.c_str());
					}
					AddField(Row, CONFIG, Setting.m_pConfigName);
					AddField(Row, ALIAS, Setting.m_pAliases);
				}
				m_vCards.push_back(std::move(Card));
			}
			m_Revision = g_Localization.Revision();
		}
	};

	const SIndex &SearchIndex()
	{
		static SIndex s_Index;
		if(s_Index.m_Revision != g_Localization.Revision())
			s_Index = SIndex();
		return s_Index;
	}

	int CjkScore(std::u32string_view Query, const SWord &Word)
	{
		const std::u32string_view Text = Word.m_Cjk;
		if(Text.empty() || Query.size() < 2)
			return 0;
		int Best = 0;
		for(size_t Start = Text.find(Query.front()); Start != std::u32string_view::npos; Start = Text.find(Query.front(), Start + 1))
		{
			size_t End = Start + 1;
			size_t Matched = 1;
			while(Matched < Query.size() && End < Text.size() && End - Start < Query.size() * 2)
			{
				if(Text[End++] == Query[Matched])
					++Matched;
			}
			const size_t Gaps = End - Start - Matched;
			if(Matched == Query.size() && Matched * 3 >= Text.size() && Gaps <= Matched / 2)
				Best = std::max(Best, FUZZY + 50 + static_cast<int>(40 * Matched / Text.size()) - static_cast<int>(Gaps));
		}
		// 二字词的普通单字替换容易命中所有同首字的词；限相邻换位或保留一字的同音误选。
		if(Query.size() == 2)
		{
			for(size_t i = 1; i < Text.size(); ++i)
			{
				const auto A = Text[i - 1], B = Text[i];
				if((Query[0] == B && Query[1] == A) ||
					(Query[0] == A && !Pinyin(B).empty() && Pinyin(B) == Pinyin(Query[1])) ||
					(Query[1] == B && !Pinyin(A).empty() && Pinyin(A) == Pinyin(Query[0])))
					return std::max(Best, FUZZY + 45);
			}
		}
		else if(EditDistance(Query, Text, 1) <= 1)
			Best = std::max(Best, FUZZY + 40);
		return Best;
	}

	int LatinEditScore(std::string_view Query, std::string_view Word)
	{
		if(Query.size() < 3 || Word.size() < 3)
			return 0;
		const int Budget = Query.size() >= 6 ? 2 : 1;
		const int Distance = EditDistance(Query, Word, Budget);
		return Distance <= Budget ? FUZZY + 80 - Distance * 25 : 0;
	}

	int PinyinScore(std::string_view Query, const SWord &Word)
	{
		const size_t Initial = Word.m_Initials.find(Query);
		int Best = 0;
		if(Initial == 0 || (Initial != std::string_view::npos && Query.size() >= 3))
			Best = EQUIVALENT + (Word.m_Initials == Query ? 70 : 30);

		// 全拼只接受完整音节；拼错的片段需有相同首字母，避免短词扫中无关的长句。
		const std::string_view Full = Word.m_Pinyin;
		for(size_t Start : Word.m_vSyllables)
		{
			if(Start == Full.size() || Full[Start] != Query.front())
				continue;
			if(Full.substr(Start).starts_with(Query) &&
				std::binary_search(Word.m_vSyllables.begin(), Word.m_vSyllables.end(), Start + Query.size()))
				return EQUIVALENT + (Full == Query ? 90 : 60);
			if(Query.size() < 5 || Best >= EQUIVALENT)
				continue;
			const size_t Budget = Query.size() >= 6 ? 2 : 1;
			auto End = std::lower_bound(Word.m_vSyllables.begin(), Word.m_vSyllables.end(), Start + Query.size() - Budget);
			for(; End != Word.m_vSyllables.end() && *End <= Start + Query.size() + Budget; ++End)
				Best = std::max(Best, LatinEditScore(Query, Full.substr(Start, *End - Start)));
		}
		return std::max(Best, LatinEditScore(Query, Full));
	}

	std::vector<std::string_view> Synonyms(std::string_view Text)
	{
		std::vector<std::string_view> vSynonyms;
		static constexpr std::string_view s_aaSynonyms[][5] = {
			{"帧率", "帧数", "fps", "frame rate"},
			{"冻结", "冰冻", "freeze"},
			{"分身", "假人", "dummy"},
			{"钩子", "勾子", "hook"},
			{"轮廓", "描边", "边框", "outline"},
			{"贴图", "材质", "实体层", "texture"},
			{"延迟", "ping", "latency"}};
		for(const auto &Group : s_aaSynonyms)
			if(std::find(std::begin(Group), std::end(Group), Text) != std::end(Group))
				for(auto Alias : Group)
					if(!Alias.empty() && Alias != Text)
						vSynonyms.push_back(Alias);

		return vSynonyms;
	}

	struct SToken
	{
		std::string m_Text;
		std::vector<std::string_view> m_vSynonyms;
		std::vector<int> m_vWordScores;
		bool m_Latin = false;

		SToken(std::string_view Text, const SIndex &Index) :
			m_Text(Text), m_vSynonyms(Synonyms(Text))
		{
			std::u32string Cjk;
			const char *p = m_Text.c_str();
			while(*p)
			{
				const int Code = str_utf8_decode(&p);
				if(!IsCjk(Code))
				{
					Cjk.clear();
					break;
				}
				Cjk.push_back(Code);
			}
			const auto Body = ConfigBody(Text);
			const bool Identifier = !Body.empty() && std::all_of(Body.begin(), Body.end(), IsIdentifierChar) &&
						std::any_of(Body.begin(), Body.end(), IsLatin);
			m_Latin = Identifier && Body == Text && std::all_of(Text.begin(), Text.end(), IsLatin);
			if(Cjk.size() < 2 && (!Identifier || Body.size() < 2))
				return;
			m_vWordScores.reserve(Index.m_vWords.size());
			for(const auto &Word : Index.m_vWords)
			{
				int Score = 0;
				if(!Cjk.empty())
					Score = CjkScore(Cjk, Word);
				else if(!Word.m_vSyllables.empty() && m_Latin)
					Score = PinyinScore(Text, Word);
				else if(Word.m_Cjk.empty())
					Score = LatinEditScore(Body, Word.m_Text);
				m_vWordScores.push_back(Score);
			}
		}

		int Score(const SField &Field, const SIndex &Index) const
		{
			const auto &Text = Field.m_Text;
			const size_t Pos = Text.find(m_Text);
			if(Pos != std::string::npos)
			{
				const bool AtBoundary = Pos == 0 || !IsLatin(static_cast<unsigned char>(Text[Pos - 1]));
				return EXACT + Field.m_Type * 100 + (Text == m_Text ? 80 : Pos == 0 ? 60 :
										   AtBoundary       ? 40 :
												      0);
			}
			int Best = 0;
			for(const auto Alias : m_vSynonyms)
			{
				// 英文别名按词匹配，例如 ping 不能匹配 typing。
				size_t Start = Text.find(Alias);
				while(Start != std::string::npos)
				{
					const size_t End = Start + Alias.size();
					if(!IsLatin(Alias.front()) || ((Start == 0 || !IsLatin(Text[Start - 1])) && (End == Text.size() || !IsLatin(Text[End]))))
					{
						Best = EQUIVALENT + (Text == Alias ? 90 : 40);
						break;
					}
					Start = Text.find(Alias, Start + 1);
				}
			}
			if(!m_vWordScores.empty() && (Field.m_Type == CONFIG || m_Text.find('_') == std::string::npos))
				for(size_t Word : Field.m_vWords)
				{
					if(m_Latin && (Field.m_Type == DESCRIPTION || Field.m_Type == KEYWORD) && !Index.m_vWords[Word].m_Cjk.empty())
						continue;
					Best = std::max(Best, m_vWordScores[Word]);
				}
			return Best ? Best + Field.m_Type * 100 : 0;
		}
	};

	struct SRank
	{
		int m_Count = 0;
		int m_Tier = EXACT / TIER;
		int64_t m_Total = 0;

		void Add(int Score)
		{
			if(Score > 0)
			{
				++m_Count;
				m_Tier = std::min(m_Tier, Score / TIER);
				m_Total += Score;
			}
		}

		bool operator<(const SRank &Other) const
		{
			return std::tie(m_Count, m_Tier, m_Total) < std::tie(Other.m_Count, Other.m_Tier, Other.m_Total);
		}
	};

	void AddUnique(std::vector<std::string> &vOut, const char *pValue, size_t Limit)
	{
		if(pValue && *pValue && vOut.size() < Limit && std::find(vOut.begin(), vOut.end(), pValue) == vOut.end())
			vOut.emplace_back(pValue);
	}
}

void qm_card_registry::PrepareLocalizedSearchIndex()
{
	(void)SearchIndex();
}

std::vector<qm_card_registry::SCardSearchResult> qm_card_registry::SearchCardsLocalized(const char *pQuery, const qm_card_order::CModel &Model, bool Sixup)
{
	if(!pQuery || !str_utf8_check(pQuery))
		return {};
	const std::string Normalized = qm_settings_search::NormalizeQuery(pQuery);
	const auto Phrase = qm_settings_search::StripQuestion(Normalized);
	std::string_view Query = Phrase;
	if(Query.empty())
		return {};
	const SIndex &Index = SearchIndex();
	std::vector<SToken> vTokens;
	while(!Query.empty())
	{
		const size_t End = Query.find(' ');
		vTokens.emplace_back(Query.substr(0, End), Index);
		const size_t Next = Query.find_first_not_of(' ', End);
		Query.remove_prefix(std::min(Next, Query.size()));
	}

	struct SCandidate
	{
		SRank m_Rank;
		SCardSearchResult m_Result;
	};
	struct SMatch
	{
		SRank m_Rank;
		const SRow *m_pRow;
		const char *m_pDisplay;
	};
	std::vector<SCandidate> vCandidates;
	std::vector<int> vBest(vTokens.size());
	std::vector<SMatch> vMatches;
	for(const auto &Card : Index.m_vCards)
	{
		std::fill(vBest.begin(), vBest.end(), 0);
		vMatches.clear();
		int PhraseBonus = 0;
		for(const auto &Row : Card.m_vRows)
		{
			SRank RowRank;
			bool ShowConfig = false;
			int DisplayScore = 0;
			for(size_t i = 0; i < vTokens.size(); ++i)
			{
				int Best = 0;
				for(const auto &Field : Row.m_vFields)
				{
					const int Score = vTokens[i].Score(Field, Index);
					Best = std::max(Best, Score);
					if(Score > DisplayScore)
					{
						DisplayScore = Score;
						ShowConfig = Field.m_Type == CONFIG;
					}
				}
				RowRank.Add(Best);
				vBest[i] = std::max(vBest[i], Best);
			}
			if(vTokens.size() > 1 && static_cast<size_t>(RowRank.m_Count) == vTokens.size())
			{
				const bool WholePhrase = std::any_of(Row.m_vFields.begin(), Row.m_vFields.end(), [&](const auto &Field) {
					return Field.m_Text == Phrase;
				});
				const int Bonus = WholePhrase ? 40 : 10;
				PhraseBonus = std::max(PhraseBonus, Bonus);
				RowRank.m_Total += Bonus;
			}
			if(!Row.m_pSetting || !RowRank.m_Count)
				continue;
			const char *pDisplay = ShowConfig || Row.m_Label.empty() ? Row.m_pSetting->m_pConfigName : Row.m_Label.c_str();
			if(pDisplay && (Row.m_pSetting->m_pConfigName || str_length(pDisplay) <= 80))
				vMatches.push_back({RowRank, &Row, pDisplay});
		}
		if(std::find(vBest.begin(), vBest.end(), 0) != vBest.end())
			continue;

		SCandidate Candidate;
		for(int Best : vBest)
			Candidate.m_Rank.Add(Best);
		Candidate.m_Rank.m_Total += PhraseBonus;
		std::stable_sort(vMatches.begin(), vMatches.end(), [](const auto &A, const auto &B) { return B.m_Rank < A.m_Rank; });
		auto &Result = Candidate.m_Result;
		for(const auto &Match : vMatches)
		{
			if(Match.m_Rank.m_Count != vMatches.front().m_Rank.m_Count || Match.m_Rank.m_Tier != vMatches.front().m_Rank.m_Tier)
				break;
			if(std::find(Result.m_vMatches.begin(), Result.m_vMatches.end(), Match.m_pDisplay) != Result.m_vMatches.end())
				continue;
			if(Result.m_vMatches.size() < MAX_MATCHES)
				Result.m_vMatches.emplace_back(Match.m_pDisplay);
			AddUnique(Result.m_vMatchKeys, Match.m_pRow->m_Label.c_str(), MAX_KEYS);
			AddUnique(Result.m_vMatchKeys, Match.m_pRow->m_pSetting->m_pLabel, MAX_KEYS);
			AddUnique(Result.m_vMatchKeys, Match.m_pRow->m_pSetting->m_pConfigName, MAX_KEYS);
		}
		const auto *pDefault = Card.m_pDefault;
		Result.m_Target = ResolveCardNavigationTarget(*pDefault, Model, Sixup);
		if(pDefault->m_pNavigationStableId)
			if(const auto *pTarget = FindByStableId(Result.m_Target.m_pStableId))
				pDefault = pTarget;
		Result.m_pStableId = pDefault->m_pStableId;
		Result.m_Title = pDefault->m_pTitle ? Localize(pDefault->m_pTitle) : "";
		Result.m_Description = ResolveLocalizedDescription(*pDefault);
		const auto Existing = std::find_if(vCandidates.begin(), vCandidates.end(), [&](const auto &Other) {
			return str_comp(Other.m_Result.m_pStableId, Result.m_pStableId) == 0;
		});
		if(Existing == vCandidates.end())
			vCandidates.push_back(std::move(Candidate));
		else
		{
			if(Existing->m_Rank < Candidate.m_Rank)
				std::swap(*Existing, Candidate);
			// 旧入口的标题可提高承载卡的排名，实际设置行仍由承载卡提供。
			if(Existing->m_Result.m_vMatchKeys.empty())
			{
				Existing->m_Result.m_vMatches.swap(Candidate.m_Result.m_vMatches);
				Existing->m_Result.m_vMatchKeys.swap(Candidate.m_Result.m_vMatchKeys);
			}
		}
	}
	std::stable_sort(vCandidates.begin(), vCandidates.end(), [](const auto &A, const auto &B) { return B.m_Rank < A.m_Rank; });
	std::vector<SCardSearchResult> vResults;
	vResults.reserve(vCandidates.size());
	for(auto &Candidate : vCandidates)
		vResults.push_back(std::move(Candidate.m_Result));
	return vResults;
}
