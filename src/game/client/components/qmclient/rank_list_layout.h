#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_LIST_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_LIST_LAYOUT_H

#include <algorithm>

// Rank 1 列表的列宽分配。
//
// 固定列（激活标识 / 模式 / 时间 / 日期）按内容宽度申请，剩余宽度按比例分给
// 玩家名与状态列。窗口窄到连固定列都放不下时整体等比压缩，绝不产生负宽度；
// 纯几何计算，不依赖文本渲染或 UI 状态，便于独立测试与极端尺寸回归。
namespace qmclient::rank_demo
{
	enum class ERankListColumn
	{
		ACTIVE = 0,
		MODE,
		NAME,
		TIME,
		DATE,
		STATE,
		COUNT,
	};

	inline constexpr int RANK_LIST_COLUMN_COUNT = static_cast<int>(ERankListColumn::COUNT);

	struct SRankListColumnMetrics
	{
		// 表头内容区的可用总宽度（已扣掉滚动条让位与行内退）。
		float m_AvailableWidth = 0.0f;
		// 相邻两列之间的间距。
		float m_Gap = 0.0f;
		// 固定列的期望宽度；Mode/Time/Date 含单元格左右内边距。
		float m_ActiveWidth = 0.0f;
		float m_ModeWidth = 0.0f;
		float m_TimeWidth = 0.0f;
		float m_DateWidth = 0.0f;
		// 剩余宽度给玩家列的份额（0~1），其余给状态列。
		float m_NameShare = 0.6f;
	};

	struct SRankListColumns
	{
		float m_aWidths[RANK_LIST_COLUMN_COUNT] = {};

		float operator[](ERankListColumn Column) const { return m_aWidths[static_cast<int>(Column)]; }
		float &operator[](ERankListColumn Column) { return m_aWidths[static_cast<int>(Column)]; }
	};

	inline SRankListColumns LayoutRankListColumns(const SRankListColumnMetrics &Metrics)
	{
		SRankListColumns Columns;
		const float ColumnGap = std::max(0.0f, Metrics.m_Gap);
		const float GapTotal = ColumnGap * (RANK_LIST_COLUMN_COUNT - 1);
		const float Available = std::max(0.0f, Metrics.m_AvailableWidth - GapTotal);

		float aFixed[4] = {
			std::max(0.0f, Metrics.m_ActiveWidth),
			std::max(0.0f, Metrics.m_ModeWidth),
			std::max(0.0f, Metrics.m_TimeWidth),
			std::max(0.0f, Metrics.m_DateWidth),
		};
		float FixedTotal = aFixed[0] + aFixed[1] + aFixed[2] + aFixed[3];
		if(FixedTotal > Available && FixedTotal > 0.0f)
		{
			// 只压缩固定列：比例不变，玩家与状态列没有剩余空间可让。
			const float Scale = Available / FixedTotal;
			for(float &Width : aFixed)
				Width *= Scale;
			FixedTotal = Available;
		}

		Columns[ERankListColumn::ACTIVE] = aFixed[0];
		Columns[ERankListColumn::MODE] = aFixed[1];
		Columns[ERankListColumn::TIME] = aFixed[2];
		Columns[ERankListColumn::DATE] = aFixed[3];
		const float Flex = std::max(0.0f, Available - FixedTotal);
		const float Share = std::clamp(Metrics.m_NameShare, 0.0f, 1.0f);
		Columns[ERankListColumn::NAME] = Flex * Share;
		Columns[ERankListColumn::STATE] = Flex - Columns[ERankListColumn::NAME];
		return Columns;
	}

	// 状态列「文案 + 固定宽度进度条」布局：进度条贴右并按固定宽度预留，
	// 文字宽度不随百分比位数变化，窄单元格下只压缩文字与进度条，不产生负宽度。
	inline constexpr float RANK_TASK_BAR_WIDTH = 96.0f;
	inline constexpr float RANK_TASK_BAR_HEIGHT = 8.0f;

	struct SRankTaskProgressLayout
	{
		float m_TextWidth = 0.0f;
		float m_BarX = 0.0f;
		float m_BarY = 0.0f;
		float m_BarWidth = 0.0f;
		float m_BarHeight = 0.0f;
	};

	inline SRankTaskProgressLayout LayoutRankTaskProgress(float CellWidth, float CellHeight, float Gap, float BarWidth = RANK_TASK_BAR_WIDTH, float BarHeight = RANK_TASK_BAR_HEIGHT)
	{
		SRankTaskProgressLayout Layout;
		const float Width = std::max(0.0f, CellWidth);
		const float Height = std::max(0.0f, CellHeight);
		const float ReservedBar = std::min(std::max(0.0f, BarWidth), Width);
		const float ActualGap = Width > ReservedBar ? std::min(std::max(0.0f, Gap), Width - ReservedBar) : 0.0f;
		Layout.m_TextWidth = std::max(0.0f, Width - ReservedBar - ActualGap);
		Layout.m_BarX = Layout.m_TextWidth + ActualGap;
		Layout.m_BarWidth = ReservedBar;
		Layout.m_BarHeight = std::min(std::max(0.0f, BarHeight), Height);
		Layout.m_BarY = (Height - Layout.m_BarHeight) * 0.5f;
		return Layout;
	}
} // namespace qmclient::rank_demo

#endif
