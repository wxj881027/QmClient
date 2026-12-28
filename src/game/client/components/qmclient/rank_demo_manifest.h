#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H

#include <base/str.h>

#include <engine/shared/json.h>
#include <engine/shared/protocol.h>
#include <engine/shared/qm_rank_ghost.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace qmclient::rank_demo
{
	struct SEntry
	{
		std::string m_Map;
		int m_Rank = 0;
		std::string m_Time;
		std::string m_Demo;
		std::string m_Names;
		int m_Cid = 0;
		int64_t m_Ts = std::numeric_limits<int64_t>::min();
		// watchable.jsonl 的补充字段：模式（solo/team）、队伍号、完成者、标识
		std::string m_Kind;
		int m_Team = 0;
		std::vector<int> m_vFinishers;
		// 新版清单显式列出可回放角色；缺失该字段的旧记录保持兼容。
		bool m_HasGhosts = false;
		std::vector<int> m_vGhosts;
		std::string m_Uuid;
		std::string m_Rev;
		bool m_Kept = false;
	};

	inline void AssignSpan(std::string &Out, const QmRankSpan &Span)
	{
		if(Span.m_Length != 0 && Span.m_pData != nullptr)
			Out.assign(reinterpret_cast<const char *>(Span.m_pData), Span.m_Length);
		else
			Out.clear();
	}

	inline void FillEntryFromView(const QmRankEntryView &View, SEntry &Entry)
	{
		AssignSpan(Entry.m_Map, View.m_Map);
		AssignSpan(Entry.m_Time, View.m_Time);
		AssignSpan(Entry.m_Demo, View.m_Demo);
		AssignSpan(Entry.m_Names, View.m_Names);
		AssignSpan(Entry.m_Kind, View.m_Kind);
		AssignSpan(Entry.m_Uuid, View.m_Uuid);
		AssignSpan(Entry.m_Rev, View.m_Rev);
		Entry.m_Rank = View.m_Rank;
		Entry.m_Cid = View.m_Cid;
		Entry.m_Team = View.m_Team;
		Entry.m_Ts = View.m_Ts;
		Entry.m_HasGhosts = (View.m_Flags & QM_RANK_ENTRY_HAS_GHOSTS) != 0;
		if(View.m_FinisherCount != 0 && View.m_pFinishers != nullptr)
			Entry.m_vFinishers.assign(View.m_pFinishers, View.m_pFinishers + View.m_FinisherCount);
		if(View.m_GhostCount != 0 && View.m_pGhosts != nullptr)
			Entry.m_vGhosts.assign(View.m_pGhosts, View.m_pGhosts + View.m_GhostCount);
	}

	// 条目是否为 team 模式记录
	inline bool IsTeamEntry(const SEntry &Entry)
	{
		if(Entry.m_Kind.empty())
			return Entry.m_vFinishers.size() > 1;
		return Entry.m_Kind == "team";
	}

	inline const json_value *Field(const json_value *pObject, const char *pName)
	{
		if(pObject == nullptr || pObject->type != json_object)
			return nullptr;
		return json_object_get(pObject, pName);
	}

	inline bool ReadString(const json_value *pObject, const char *pName, std::string &Out, size_t MaxLength)
	{
		const json_value *pValue = Field(pObject, pName);
		if(pValue == nullptr || pValue->type != json_string)
			return false;
		const char *pString = json_string_get(pValue);
		if(pString == nullptr || pString[0] == '\0' || static_cast<size_t>(str_length(pString)) > MaxLength)
			return false;
		Out = pString;
		return true;
	}

	inline bool ReadInt(const json_value *pObject, const char *pName, int64_t &Out)
	{
		const json_value *pValue = Field(pObject, pName);
		if(pValue == nullptr || pValue->type != json_integer)
			return false;
		Out = pValue->u.integer;
		return true;
	}

	inline bool ReadTime(const json_value *pObject, const char *pName, std::string &Out)
	{
		const json_value *pValue = Field(pObject, pName);
		if(pValue == nullptr)
			return false;
		if(pValue->type == json_string)
		{
			const char *pString = json_string_get(pValue);
			if(pString == nullptr || pString[0] == '\0' || str_length(pString) > 32)
				return false;
			Out = pString;
			return true;
		}
		if(pValue->type == json_double || pValue->type == json_integer)
		{
			char aBuffer[32];
			if(pValue->type == json_double)
				str_format(aBuffer, sizeof(aBuffer), "%.2f", pValue->u.dbl);
			else
				str_format(aBuffer, sizeof(aBuffer), "%lld", (long long)pValue->u.integer);
			Out = aBuffer;
			return true;
		}
		return false;
	}

	inline bool IsSafeDemoName(const std::string &Demo)
	{
		if(Demo.empty() || Demo.size() > 256)
			return false;
		for(const char Character : Demo)
		{
			if(static_cast<unsigned char>(Character) < 0x20 || Character == '/' || Character == '\\' || Character == '?' || Character == '#')
				return false;
		}
		return true;
	}

	inline bool ParseEntry(const json_value *pRoot, SEntry &Entry)
	{
		std::string Status;
		if(!ReadString(pRoot, "status", Status, 16) || Status != "ok")
			return false;
		if(!ReadString(pRoot, "map", Entry.m_Map, 128) || !ReadString(pRoot, "demo", Entry.m_Demo, 256) || !IsSafeDemoName(Entry.m_Demo))
			return false;

		int64_t Value = 0;
		if(!ReadInt(pRoot, "rank", Value) || Value <= 0 || Value > 9999)
			return false;
		Entry.m_Rank = static_cast<int>(Value);
		const auto *pKept = Field(pRoot, "kept");
		Entry.m_Kept = pKept && pKept->type == json_boolean && pKept->u.boolean;
		if(ReadTime(pRoot, "time", Entry.m_Time) == false)
			Entry.m_Time.clear();
		if(ReadInt(pRoot, "cid", Value) && Value >= 0 && Value <= 63)
			Entry.m_Cid = static_cast<int>(Value);
		if(ReadInt(pRoot, "team", Value) && Value >= 0 && Value <= 255)
			Entry.m_Team = static_cast<int>(Value);
		if(ReadInt(pRoot, "ts", Value))
			Entry.m_Ts = Value;

		// 模式与标识字段都是可选的（老记录或 error 行可能缺失）
		if(!ReadString(pRoot, "kind", Entry.m_Kind, 16))
			Entry.m_Kind.clear();
		if(!ReadString(pRoot, "uuid", Entry.m_Uuid, 64))
			Entry.m_Uuid.clear();
		if(!ReadString(pRoot, "rev", Entry.m_Rev, 32))
			Entry.m_Rev.clear();

		const json_value *pFinishers = Field(pRoot, "finishers");
		if(pFinishers != nullptr && pFinishers->type == json_array)
		{
			for(unsigned i = 0; i < pFinishers->u.array.length; ++i)
			{
				const json_value *pFinisher = pFinishers->u.array.values[i];
				if(pFinisher == nullptr || pFinisher->type != json_integer || pFinisher->u.integer < 0 || pFinisher->u.integer > 63)
					continue;
				Entry.m_vFinishers.push_back(static_cast<int>(pFinisher->u.integer));
			}
		}

		const json_value *pNames = Field(pRoot, "names");
		if(pNames != nullptr && pNames->type == json_array)
		{
			for(unsigned i = 0; i < pNames->u.array.length && Entry.m_Names.size() < 256; ++i)
			{
				const json_value *pName = pNames->u.array.values[i];
				if(pName == nullptr || pName->type != json_string)
					continue;
				const char *pString = json_string_get(pName);
				if(pString == nullptr || pString[0] == '\0' || str_length(pString) > 64)
					continue;
				if(!Entry.m_Names.empty())
					Entry.m_Names += ", ";
				Entry.m_Names += pString;
			}
		}
		const json_value *pGhosts = Field(pRoot, "ghosts");
		if(pGhosts != nullptr && pGhosts->type == json_array)
		{
			Entry.m_HasGhosts = true;
			for(unsigned i = 0; i < pGhosts->u.array.length; ++i)
			{
				const json_value *pGhost = pGhosts->u.array.values[i];
				if(pGhost == nullptr || pGhost->type != json_integer || pGhost->u.integer < 0 || pGhost->u.integer >= MAX_CLIENTS)
					continue;
				const int Cid = static_cast<int>(pGhost->u.integer);
				if(std::find(Entry.m_vGhosts.begin(), Entry.m_vGhosts.end(), Cid) == Entry.m_vGhosts.end())
					Entry.m_vGhosts.push_back(Cid);
			}
		}
		return true;
	}

	// 带 kept 字段的清单由 C++ 路径解析，补出 Rust FFI 尚未暴露的历史记录标记；
	// 其余清单仍走 Rust 快速解析，边界校验与宽容语义保持一致。
	inline bool ParseManifestJson(const unsigned char *pData, size_t DataSize, std::vector<SEntry> &Entries)
	try
	{
		Entries.clear();
		if(pData == nullptr || DataSize == 0 || DataSize > 16U * 1024U * 1024U)
			return false;

		const char *pCurrent = reinterpret_cast<const char *>(pData);
		const char *pEnd = pCurrent + DataSize;
		if(pEnd - pCurrent >= 3 && (unsigned char)pCurrent[0] == 0xef && (unsigned char)pCurrent[1] == 0xbb && (unsigned char)pCurrent[2] == 0xbf)
			pCurrent += 3;
		while(pCurrent < pEnd)
		{
			const char *pLineEnd = static_cast<const char *>(memchr(pCurrent, '\n', static_cast<size_t>(pEnd - pCurrent)));
			if(pLineEnd == nullptr)
				pLineEnd = pEnd;
			const char *pLineBegin = pCurrent;
			while(pLineBegin < pLineEnd && (pLineBegin[0] == ' ' || pLineBegin[0] == '\t' || pLineBegin[0] == '\r'))
				++pLineBegin;
			const char *pTrimmedEnd = pLineEnd;
			while(pTrimmedEnd > pLineBegin && (pTrimmedEnd[-1] == ' ' || pTrimmedEnd[-1] == '\t' || pTrimmedEnd[-1] == '\r'))
				--pTrimmedEnd;
			const size_t LineSize = static_cast<size_t>(pTrimmedEnd - pLineBegin);
			if(LineSize > 1 && pLineBegin[0] == '{')
			{
				const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(JsonParse(pLineBegin, LineSize), json_value_free);
				if(pRoot)
				{
					SEntry Entry;
					if(ParseEntry(pRoot.get(), Entry))
						Entries.push_back(std::move(Entry));
				}
			}
			if(pLineEnd == pEnd)
				break;
			pCurrent = pLineEnd + 1;
		}
		return !Entries.empty();
	}
	catch(const std::bad_alloc &)
	{
		Entries.clear();
		return false;
	}

	inline bool HasKeptField(const unsigned char *pData, size_t DataSize)
	{
		static constexpr char s_aNeedle[] = "\"kept\"";
		if(pData == nullptr || DataSize < sizeof(s_aNeedle) - 1)
			return false;
		const auto *pNeedleBegin = reinterpret_cast<const unsigned char *>(s_aNeedle);
		return std::search(pData, pData + DataSize, pNeedleBegin, pNeedleBegin + sizeof(s_aNeedle) - 1) != pData + DataSize;
	}

	inline bool ParseManifest(const unsigned char *pData, size_t DataSize, std::vector<SEntry> &Entries)
	try
	{
		Entries.clear();
		if(pData == nullptr || DataSize == 0)
			return false;
		if(HasKeptField(pData, DataSize))
			return ParseManifestJson(pData, DataSize, Entries);

		void *pHandle = qm_rank_manifest_parse(pData, DataSize, nullptr, 0);
		if(pHandle == nullptr)
			return false;
		struct SHandleGuard
		{
			void *m_pHandle;
			~SHandleGuard() { qm_rank_manifest_free(m_pHandle); }
		} Guard{pHandle};

		const size_t Count = qm_rank_manifest_count(pHandle);
		if(Count == 0)
			return false;
		std::vector<SEntry> Parsed;
		Parsed.reserve(Count);
		for(size_t Index = 0; Index < Count; ++Index)
		{
			QmRankEntryView View{};
			if(!qm_rank_manifest_entry(pHandle, Index, &View))
			{
				Entries.clear();
				return false;
			}
			SEntry Entry;
			FillEntryFromView(View, Entry);
			Parsed.push_back(std::move(Entry));
		}
		Entries = std::move(Parsed);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		Entries.clear();
		return false;
	}

	// 去掉 demo 名的 .gz / .demo 后缀（大小写不敏感）。
	// 旧版 demo 浏览器用 str_endswith_nocase 生成落盘名，这里必须保持同一规则：
	// 规则一变，同一场次在升级前后会算出两个文件名，旧缓存永远命不中。
	inline void StripDemoSuffixNoCase(std::string &Name, const char *pSuffix)
	{
		const size_t Len = str_length(pSuffix);
		if(Len == 0 || Name.size() <= Len)
			return;
		if(str_comp_nocase(Name.c_str() + Name.size() - Len, pSuffix) != 0)
			return;
		Name.resize(Name.size() - Len);
	}

	// Demo 浏览器下载 Rank 1 回放时的文件名：
	//   <安全地图名>_rank<N>_<ts>_<去掉 .gz/.demo 后缀并清理的 demo 名>.demo
	// 浏览器写盘与 Rank 1 页面复用必须用同一份完整身份；只按地图名前缀匹配
	// 会把同一地图的其它场次误认成当前条目。
	inline std::string BrowserDemoFileName(const char *pMap, const char *pDemo, int64_t Ts, int Rank)
	{
		if(pMap == nullptr || pDemo == nullptr || pMap[0] == '\0' || pDemo[0] == '\0')
			return {};

		char aSafeMap[128];
		str_copy(aSafeMap, pMap, sizeof(aSafeMap));
		str_sanitize_filename(aSafeMap);

		std::string Demo = pDemo;
		StripDemoSuffixNoCase(Demo, ".gz");
		StripDemoSuffixNoCase(Demo, ".demo");
		char aSafeDemo[256];
		str_copy(aSafeDemo, Demo.c_str(), sizeof(aSafeDemo));
		str_sanitize_filename(aSafeDemo);

		const int64_t SafeTs = Ts == std::numeric_limits<int64_t>::min() ? 0 : Ts;
		char aName[512];
		const int Written = str_format(aName, sizeof(aName), "%s_rank%d_%lld_%s.demo",
			aSafeMap, Rank, (long long)SafeTs, aSafeDemo);
		if(Written < 0 || Written >= (int)sizeof(aName))
			return {};
		return aName;
	}

	inline const SEntry *FindLatest(const std::vector<SEntry> &Entries, const char *pMap, int Rank)
	{
		const SEntry *pBest = nullptr;
		for(const SEntry &Entry : Entries)
		{
			if(Entry.m_Rank != Rank || pMap == nullptr || str_comp_nocase(Entry.m_Map.c_str(), pMap) != 0)
				continue;
			if(pBest == nullptr || Entry.m_Ts >= pBest->m_Ts)
				pBest = &Entry;
		}
		return pBest;
	}

	// 把成员名合并进逗号分隔的名字列表（已存在则跳过）
	inline void AppendUniqueName(std::string &Names, const std::string &Name)
	{
		if(Name.empty())
			return;
		if(Names == Name)
			return;
		for(size_t Start = 0; Start < Names.size();)
		{
			const size_t End = Names.find(", ", Start);
			const size_t Length = End == std::string::npos ? Names.size() - Start : End - Start;
			if(Names.compare(Start, Length, Name) == 0)
				return;
			if(End == std::string::npos)
				break;
			Start = End + 2;
		}
		if(!Names.empty())
			Names += ", ";
		Names += Name;
	}

	// 收集指定地图与名次的全部条目：同一 demo 的多条成员记录合并为一条
	// （成员名并集、时间取最新），solo 在前、team 在后，各自按时间倒序。
	// 同一地图经常同时存在 solo rank1 与 team rank1，且 team 成绩的每个
	// 成员各有一条指向同一 demo 的记录。
	inline constexpr int TOP_RANK = 5;

	inline void CollectRankEntries(const std::vector<SEntry> &Entries, const char *pMap, int Rank, std::vector<SEntry> &Out, int LastRank = 0)
	try
	{
		Out.clear();
		if(pMap == nullptr || pMap[0] == '\0')
			return;

		std::map<std::string, size_t> DemoToIndex;
		for(const SEntry &Entry : Entries)
		{
			if(Entry.m_Rank < Rank || Entry.m_Rank > std::max(Rank, LastRank) || str_comp_nocase(Entry.m_Map.c_str(), pMap) != 0)
				continue;

			auto It = DemoToIndex.find(Entry.m_Demo);
			if(It != DemoToIndex.end())
			{
				SEntry &Existing = Out[It->second];
				// 同一 demo 的其他成员记录：合并名字与完成者
				std::string Copy = Entry.m_Names;
				size_t Start = 0;
				while(Start < Copy.size())
				{
					size_t End = Copy.find(", ", Start);
					const size_t Len = End == std::string::npos ? Copy.size() - Start : End - Start;
					AppendUniqueName(Existing.m_Names, Copy.substr(Start, Len));
					if(End == std::string::npos)
						break;
					Start = End + 2;
				}
				for(int Finisher : Entry.m_vFinishers)
				{
					if(std::find(Existing.m_vFinishers.begin(), Existing.m_vFinishers.end(), Finisher) == Existing.m_vFinishers.end())
						Existing.m_vFinishers.push_back(Finisher);
				}
				if(Entry.m_Ts > Existing.m_Ts)
					Existing.m_Ts = Entry.m_Ts;
				continue;
			}

			Out.push_back(Entry);
			DemoToIndex[Entry.m_Demo] = Out.size() - 1;
		}

		std::stable_sort(Out.begin(), Out.end(), [](const SEntry &Left, const SEntry &Right) {
			const bool LeftTeam = IsTeamEntry(Left);
			const bool RightTeam = IsTeamEntry(Right);
			if(LeftTeam != RightTeam)
				return !LeftTeam; // solo 在前
			if(Left.m_Kept != Right.m_Kept)
				return !Left.m_Kept;
			if(Left.m_Rank != Right.m_Rank)
				return Left.m_Rank < Right.m_Rank;
			return Right.m_Ts < Left.m_Ts;
		});
	}
	catch(const std::bad_alloc &)
	{
		Out.clear();
	}

	// 全清单搜索：按地图名子串（大小写不敏感）匹配指定名次的条目，按 demo 去重。
	// 不在这里按展示条数提前退出：先收集全部匹配项，调用方排序后再截断，
	// 否则表头排序只是清单前 N 条的局部排序。
	inline void CollectSearchEntries(const std::vector<SEntry> &Entries, const char *pQuery, int Rank, std::vector<SEntry> &Out, int LastRank = 0)
	try
	{
		Out.clear();
		if(pQuery == nullptr || pQuery[0] == '\0')
			return;
		std::set<std::string> SeenDemos;
		for(const SEntry &Entry : Entries)
		{
			if(Entry.m_Rank < Rank || Entry.m_Rank > std::max(Rank, LastRank))
				continue;
			if(str_find_nocase(Entry.m_Map.c_str(), pQuery) == nullptr)
				continue;
			if(!SeenDemos.insert(Entry.m_Demo).second)
				continue;
			Out.push_back(Entry);
		}
	}
	catch(const std::bad_alloc &)
	{
		Out.clear();
	}
} // namespace qmclient::rank_demo

#endif
