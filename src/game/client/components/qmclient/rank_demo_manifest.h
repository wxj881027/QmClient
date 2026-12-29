#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_MANIFEST_H

#include <base/str.h>

#include <engine/shared/protocol.h>
#include <engine/shared/qm_rank_ghost.h>

#include <cstdint>
#include <limits>
#include <new>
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

	// 已解析清单的 RAII 句柄；过滤、排序与缓存校验都在 Rust 侧，C++ 只持有所有权并把结果转换为 SEntry。
	class CManifest
	{
		void *m_pHandle = nullptr;

	public:
		CManifest() = default;
		~CManifest() { Reset(); }
		CManifest(const CManifest &) = delete;
		CManifest &operator=(const CManifest &) = delete;
		CManifest(CManifest &&Other) noexcept :
			m_pHandle(Other.m_pHandle)
		{
			Other.m_pHandle = nullptr;
		}
		CManifest &operator=(CManifest &&Other) noexcept
		{
			if(this != &Other)
			{
				Reset();
				m_pHandle = Other.m_pHandle;
				Other.m_pHandle = nullptr;
			}
			return *this;
		}

		static CManifest Adopt(void *pHandle)
		{
			CManifest Manifest;
			Manifest.m_pHandle = pHandle;
			return Manifest;
		}

		void Reset()
		{
			if(m_pHandle != nullptr)
			{
				qm_rank_manifest_free(m_pHandle);
				m_pHandle = nullptr;
			}
		}

		bool Valid() const { return m_pHandle != nullptr; }
		void *Handle() const { return m_pHandle; }

		bool Parse(const unsigned char *pData, size_t DataSize)
		{
			Reset();
			if(pData == nullptr || DataSize == 0)
				return false;
			m_pHandle = qm_rank_manifest_parse(pData, DataSize, nullptr, 0);
			return m_pHandle != nullptr;
		}

		bool Materialize(std::vector<SEntry> &Out) const
		try
		{
			Out.clear();
			if(m_pHandle == nullptr)
				return false;
			const size_t Count = qm_rank_manifest_count(m_pHandle);
			Out.reserve(Count);
			for(size_t Index = 0; Index < Count; ++Index)
			{
				QmRankEntryView View{};
				if(!qm_rank_manifest_entry(m_pHandle, Index, &View))
				{
					Out.clear();
					return false;
				}
				SEntry Entry;
				FillEntryFromView(View, Entry);
				Out.push_back(std::move(Entry));
			}
			return true;
		}
		catch(const std::bad_alloc &)
		{
			Out.clear();
			return false;
		}
	};

	// 条目是否为 team 模式记录
	inline bool IsTeamEntry(const SEntry &Entry)
	{
		if(Entry.m_Kind.empty())
			return Entry.m_vFinishers.size() > 1;
		return Entry.m_Kind == "team";
	}

	inline bool ParseManifestHandle(const unsigned char *pData, size_t DataSize, CManifest &Out, std::vector<SEntry> &Entries)
	try
	{
		Out.Reset();
		Entries.clear();
		CManifest Parsed;
		if(!Parsed.Parse(pData, DataSize))
			return false;
		std::vector<SEntry> ParsedEntries;
		if(!Parsed.Materialize(ParsedEntries))
			return false;
		Out = std::move(Parsed);
		Entries = std::move(ParsedEntries);
		return true;
	}
	catch(const std::bad_alloc &)
	{
		Out.Reset();
		Entries.clear();
		return false;
	}

	inline bool ParseManifest(const unsigned char *pData, size_t DataSize, std::vector<SEntry> &Entries)
	{
		CManifest Manifest;
		return ParseManifestHandle(pData, DataSize, Manifest, Entries);
	}

	// 唯一的列表构建入口：过滤、排序、截断与选中项回填全部由 Rust 实现。
	inline bool BuildManifestList(const CManifest &Manifest, const char *pMap, const char *pQuery, int FirstRank, int LastRank, int SortColumn, bool Descending, int DisplayLimit, const char *pSelectedDemo, int SelectedIndex, std::vector<SEntry> &Out, int &OutSelectedIndex)
	{
		Out.clear();
		OutSelectedIndex = 0;
		if(!Manifest.Valid())
			return false;
		int32_t Selected = 0;
		void *pResult = qm_rank_manifest_build_list(Manifest.Handle(), pMap, pQuery, FirstRank, LastRank, SortColumn, Descending ? 1 : 0, DisplayLimit, pSelectedDemo, SelectedIndex, &Selected);
		if(pResult == nullptr)
			return false;
		CManifest Result = CManifest::Adopt(pResult);
		if(!Result.Materialize(Out))
		{
			OutSelectedIndex = 0;
			return false;
		}
		OutSelectedIndex = Selected;
		return true;
	}

	inline void CollectRankEntries(const CManifest &Manifest, const char *pMap, int Rank, std::vector<SEntry> &Out, int LastRank = 0)
	{
		int SelectedIndex = 0;
		BuildManifestList(Manifest, pMap, "", Rank, LastRank, 0, false, 0, "", 0, Out, SelectedIndex);
	}

	inline void CollectSearchEntries(const CManifest &Manifest, const char *pQuery, int Rank, std::vector<SEntry> &Out, int LastRank = 0)
	{
		int SelectedIndex = 0;
		BuildManifestList(Manifest, "", pQuery, Rank, LastRank, 0, false, 0, "", 0, Out, SelectedIndex);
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

	// 地图回放同图列表包含的名次上限（个人/团队前五名）。
	inline constexpr int TOP_RANK = 5;
} // namespace qmclient::rank_demo

#endif
