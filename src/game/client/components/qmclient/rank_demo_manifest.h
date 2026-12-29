#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H

#include <base/str.h>

#include <engine/shared/protocol.h>
#include <engine/shared/qm_rank_ghost.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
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
		Entry.m_Kept = (View.m_Flags & QM_RANK_ENTRY_KEPT) != 0;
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

	inline bool ParseManifest(const unsigned char *pData, size_t DataSize, std::vector<SEntry> &Entries)
	try
	{
		Entries.clear();
		if(pData == nullptr || DataSize == 0)
			return false;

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
