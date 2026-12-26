#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_HISTORY_ROWS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_HISTORY_ROWS_H

#include <game/client/components/tclient/map_history.h>
#include <game/client/ui.h>

#include <algorithm>
#include <new>
#include <optional>
#include <stdexcept>
#include <vector>

namespace QmMapHistoryUi
{
	// 列表开始前只准备CPU数据；失败不使用旧索引，避免模型增删后访问失效位置。
	inline bool PrepareRows(const QmMapHistory::CMapHistory &History, QmMapHistory::EMapHistoryFilter Filter,
		std::vector<size_t> &vIndices, std::vector<int> &vItemIds, std::vector<CButtonContainer> &vRemoveButtons) noexcept
	{
		try
		{
			History.SortedIndices(Filter, vIndices);
			if(!vIndices.empty())
			{
				vItemIds.resize(vIndices.size());
				vRemoveButtons.resize(vIndices.size());
			}
			return true;
		}
		catch(const std::bad_alloc &)
		{
			vIndices.clear();
			return false;
		}
		catch(const std::length_error &)
		{
			vIndices.clear();
			return false;
		}
	}

	class CRowCache
	{
		const QmMapHistory::CMapHistory *m_pOwner = nullptr;
		uint64_t m_Revision = 0;
		int m_Entry = 0;
		int m_FinishedCount = 0;
		std::optional<QmMapHistory::EMapHistoryFilter> m_Filter;
		std::vector<size_t> m_vIndices;
		std::vector<int> m_vItemIds;
		std::vector<CButtonContainer> m_vRemoveButtons;

	public:
		enum class EResult
		{
			UNCHANGED,
			REBUILT,
			FAILED,
		};

		int FinishedCount(const QmMapHistory::CMapHistory &History, int Entry)
		{
			if(m_pOwner != &History || m_Revision != History.ListRevision() || m_Entry != Entry)
			{
				m_pOwner = &History;
				m_Revision = History.ListRevision();
				m_Entry = Entry;
				m_Filter.reset();
				m_vIndices.clear();
				const auto &vRecords = History.Entries();
				m_FinishedCount = (int)std::count_if(vRecords.begin(), vRecords.end(), [](const auto &Record) { return Record.m_Finished; });
			}
			return m_FinishedCount;
		}

		EResult Prepare(const QmMapHistory::CMapHistory &History, QmMapHistory::EMapHistoryFilter Filter, int Entry)
		{
			// 绘制筛选按钮后可能已清空历史，使用索引前再次核对。
			FinishedCount(History, Entry);
			if(m_Filter == Filter)
				return EResult::UNCHANGED;
			m_Filter.reset();
			if(!PrepareRows(History, Filter, m_vIndices, m_vItemIds, m_vRemoveButtons))
				return EResult::FAILED;
			m_Filter = Filter;
			return EResult::REBUILT;
		}

		const auto &Indices() const { return m_vIndices; }
		const void *ItemId(size_t Index) const { return &m_vItemIds[Index]; }
		CButtonContainer *RemoveButton(size_t Index) { return &m_vRemoveButtons[Index]; }
	};
}

#endif
