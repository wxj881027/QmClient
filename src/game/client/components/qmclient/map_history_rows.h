#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_HISTORY_ROWS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_HISTORY_ROWS_H

#include <game/client/components/tclient/map_history.h>
#include <game/client/ui.h>

#include <new>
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

	// 标签在清理按钮之前绘制，列表在按钮之后绘制。两个入口都核对修订号，
	// 确认清理的同一帧就放弃旧位置。卡片内容始终从当前记录读取。
	class CPreparedRows
	{
		const QmMapHistory::CMapHistory *m_pHistory = nullptr;
		uint64_t m_Revision = 0;
		QmMapHistory::EMapHistoryFilter m_Filter{};
		int m_Finished = 0;
		bool m_Ready = false;
		std::vector<size_t> m_vIndices;
		std::vector<int> m_vItemIds;
		std::vector<CButtonContainer> m_vRemoveButtons;

	public:
		int FinishedCount(const QmMapHistory::CMapHistory &History, uint64_t Revision)
		{
			if(m_pHistory != &History || m_Revision != Revision)
			{
				m_Finished = 0;
				for(const auto &Entry : History.Entries())
					m_Finished += Entry.m_Finished ? 1 : 0;
				m_pHistory = &History;
				m_Revision = Revision;
				m_Ready = false;
				m_vIndices.clear();
			}
			return m_Finished;
		}

		bool Prepare(const QmMapHistory::CMapHistory &History, uint64_t Revision, QmMapHistory::EMapHistoryFilter Filter, bool &Rebuilt)
		{
			FinishedCount(History, Revision);
			Rebuilt = !m_Ready || m_Filter != Filter;
			if(Rebuilt)
			{
				m_Ready = PrepareRows(History, Filter, m_vIndices, m_vItemIds, m_vRemoveButtons);
				m_Filter = Filter;
			}
			return m_Ready;
		}

		const std::vector<size_t> &Indices() const { return m_vIndices; }
		const void *ItemId(size_t Index) const { return &m_vItemIds[Index]; }
		CButtonContainer *RemoveButton(size_t Index) { return &m_vRemoveButtons[Index]; }
	};
}

#endif
