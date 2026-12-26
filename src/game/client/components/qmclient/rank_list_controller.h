#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_LIST_CONTROLLER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_LIST_CONTROLLER_H

#include "rank_demo_manifest.h"
#include "rank_demo_sort.h"

#include <string>
#include <vector>

// 地图回放列表的交互状态：清单重排、搜索过滤、展示截断与选中项身份。
// 这些规则原先内联在菜单渲染函数里，无法脱离 CUi 验证；抽成纯模块后，
// “排序后双击哪一条”“过滤后选中项跑到哪里”都能直接对照断言。

namespace qmclient::rank_demo
{
	struct SListSelection
	{
		// 选中项的身份：列表重建后按 demo 名重新定位，而不是记住行号。
		std::string m_Demo;
		int m_Index = 0;
	};

	struct SListSnapshot
	{
		std::vector<SEntry> m_vEntries;
		int m_SelectedIndex = 0;

		const SEntry *Selected() const
		{
			if(m_SelectedIndex < 0 || m_SelectedIndex >= static_cast<int>(m_vEntries.size()))
				return nullptr;
			return &m_vEntries[m_SelectedIndex];
		}
	};

	// 菜单列表的固定顺序：先排序、再按展示上限截断、最后按 demo 身份找回选中行。
	// DisplayLimit <= 0 表示不截断（非搜索模式展示全部条目）。
	inline SListSnapshot BuildRankListSnapshot(std::vector<SEntry> vEntries, const SSortState &Sort, int DisplayLimit, const SListSelection &Selection)
	{
		SortEntries(vEntries, Sort);
		if(DisplayLimit > 0 && static_cast<int>(vEntries.size()) > DisplayLimit)
			vEntries.resize(static_cast<size_t>(DisplayLimit));

		int SelectedIndex = Selection.m_Index;
		if(!Selection.m_Demo.empty())
		{
			for(int Index = 0; Index < static_cast<int>(vEntries.size()); Index++)
			{
				if(vEntries[Index].m_Demo == Selection.m_Demo)
				{
					SelectedIndex = Index;
					break;
				}
			}
		}
		if(SelectedIndex >= static_cast<int>(vEntries.size()))
			SelectedIndex = static_cast<int>(vEntries.size()) - 1;
		if(SelectedIndex < 0)
			SelectedIndex = 0;

		SListSnapshot Snapshot;
		Snapshot.m_vEntries = std::move(vEntries);
		Snapshot.m_SelectedIndex = SelectedIndex;
		return Snapshot;
	}

	// 列表框返回本帧的选中行后写回身份，供下一帧重排/过滤后重新定位。
	// 列表为空时清空身份，避免恢复出条目前把过期 demo 当成选中项。
	inline void CommitListSelection(SListSelection &Selection, const std::vector<SEntry> &vEntries, int SelectedIndex)
	{
		if(SelectedIndex < 0 || SelectedIndex >= static_cast<int>(vEntries.size()))
		{
			Selection.m_Demo.clear();
			Selection.m_Index = 0;
			return;
		}
		Selection.m_Demo = vEntries[SelectedIndex].m_Demo;
		Selection.m_Index = SelectedIndex;
	}

	struct SReplayFiles
	{
		bool m_Demo = false;
		bool m_Ghost = false;
	};

	// 只在可见集合或顺序变化时复制清单。普通选中变化只更新行号。
	class CListCache
	{
		struct SRow
		{
			SReplayFiles m_Files;
			int64_t m_Expires = 0;
		};
		std::vector<SRow> m_vRows;
		SListSnapshot m_Snapshot;
		uint64_t m_Generation = 0;
		std::string m_Map;
		std::string m_Query;
		SSortState m_Sort;
		bool m_Valid = false;

	public:
		const SListSnapshot &Get(const std::vector<SEntry> &vSource, uint64_t Generation, const char *pMap, const char *pQuery, const SSortState &Sort, const SListSelection &Selection)
		{
			if(m_Valid && m_Generation == Generation && m_Map == pMap && m_Query == pQuery &&
				m_Sort.m_Column == Sort.m_Column && m_Sort.m_Descending == Sort.m_Descending)
			{
				m_Snapshot.m_SelectedIndex = std::clamp(Selection.m_Index, 0, std::max(0, (int)m_Snapshot.m_vEntries.size() - 1));
				return m_Snapshot;
			}
			std::vector<SEntry> vRows;
			if(*pQuery)
				CollectSearchEntries(vSource, pQuery, 1, vRows, TOP_RANK);
			else
				CollectRankEntries(vSource, pMap, 1, vRows, TOP_RANK);
			m_Snapshot = BuildRankListSnapshot(std::move(vRows), Sort, *pQuery ? 100 : 0, Selection);
			m_vRows.assign(m_Snapshot.m_vEntries.size(), SRow{});
			m_Generation = Generation;
			m_Map = pMap;
			m_Query = pQuery;
			m_Sort = Sort;
			m_Valid = true;
			return m_Snapshot;
		}

		// 状态列与操作栏共用同一行的磁盘检查。刷新、排序或筛选会替换所有行。
		template<typename TRead>
		SReplayFiles Files(int Index, int64_t Now, int64_t Lifetime, TRead Read)
		{
			if(Index < 0 || static_cast<size_t>(Index) >= m_vRows.size())
				return {};
			auto &Row = m_vRows[Index];
			if(Now >= Row.m_Expires)
			{
				Row.m_Files = Read(m_Snapshot.m_vEntries[Index]);
				Row.m_Expires = Now + Lifetime;
			}
			return Row.m_Files;
		}

		void InvalidateFiles()
		{
			for(auto &Row : m_vRows)
				Row.m_Expires = 0;
		}
	};

	// 同图列表已按 demo 去重。跳过只能下载、没有可播放角色的记录。
	inline std::string AdjacentRun(const std::vector<SEntry> &vRuns, const std::string &Current, int Direction)
	{
		const auto It = std::find_if(vRuns.begin(), vRuns.end(), [&](const SEntry &Entry) { return Entry.m_Demo == Current; });
		if(It == vRuns.end())
			return {};
		const int Count = static_cast<int>(vRuns.size());
		int Index = static_cast<int>(It - vRuns.begin());
		for(int i = 1; i < Count; ++i)
		{
			Index = (Index + (Direction < 0 ? Count - 1 : 1)) % Count;
			const auto &Run = vRuns[Index];
			if(!Run.m_HasGhosts || !Run.m_vGhosts.empty())
				return Run.m_Demo;
		}
		return {};
	}

	enum class ERowActivation
	{
		NONE = 0,
		LOAD_GHOST,
		DOWNLOAD_REPLAY,
	};

	// 双击行与「加载影子 / 下载回放」按钮共用的动作判定：
	// 已缓存时双击等价于加载影子（已处于激活态则无动作）；未缓存时等价于下载，
	// 即使其它下载正在运行也允许入队，否则连续补档只能靠按钮。
	inline ERowActivation ResolveRowActivation(bool TaskBusy, bool GhostActive, bool DemoCached)
	{
		if(TaskBusy)
			return DemoCached ? ERowActivation::NONE : ERowActivation::DOWNLOAD_REPLAY;
		if(DemoCached)
			return GhostActive ? ERowActivation::NONE : ERowActivation::LOAD_GHOST;
		return ERowActivation::DOWNLOAD_REPLAY;
	}
} // namespace qmclient::rank_demo

#endif
