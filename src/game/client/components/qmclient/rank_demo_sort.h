#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_SORT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_DEMO_SORT_H

#include "rank_demo_manifest.h"

// 地图回放列表的列排序状态；实际排序键由 Rust 列表构建器执行。
// 状态列依赖下载缓存与激活影子，属于外部状态，不参与排序。

namespace qmclient::rank_demo
{
	enum class ESortColumn
	{
		NONE = 0,
		MODE,
		PLAYERS,
		TIME,
		DATE,
	};

	struct SSortState
	{
		ESortColumn m_Column = ESortColumn::NONE;
		bool m_Descending = false;
	};

	// 点击同一列翻转方向；换列时从升序开始。NONE 列不响应点击。
	inline bool ToggleSort(SSortState &State, ESortColumn Column)
	{
		if(Column == ESortColumn::NONE)
			return false;
		if(State.m_Column == Column)
			State.m_Descending = !State.m_Descending;
		else
		{
			State.m_Column = Column;
			State.m_Descending = false;
		}
		return true;
	}
} // namespace qmclient::rank_demo

#endif
