#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_HISTORY_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_HISTORY_LAYOUT_H

#include <game/client/QmUi/QmScroll.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <span>

// 历史消息仍由 CChat 的环形数组持有。只保留通过专注模式过滤的槽位，
// 正文、译文、动画状态和实际行高在使用时读取，不随索引复制。
template<int Capacity>
class CQmChatHistoryIndex
{
	int m_Count = 0;
	std::bitset<Capacity> m_Forced;
	std::array<int, Capacity> m_aVisible{};
	int m_VisibleCount = -1;
	std::array<bool, 4> m_aFilter{};

public:
	void Clear()
	{
		m_Count = 0;
		m_Forced.reset();
		m_VisibleCount = -1;
	}

	void Appended(int Index, bool ForceVisible)
	{
		m_Count = std::min(m_Count + 1, Capacity);
		m_Forced[Index] = ForceVisible;
		m_VisibleCount = -1;
	}

	int Count() const { return m_Count; }
	bool HasForcedLine() const { return m_Forced.any(); }

	// 合并不会改变作者类别、强制显示或系统消息分类。新增、覆盖、清屏及过滤条件
	// 变化才需要重新筛选。返回的视图只在下一次筛选前有效。
	template<typename TAccept>
	std::span<const int> Visible(int Newest, std::array<bool, 4> aFilter, TAccept Accept)
	{
		if(m_VisibleCount < 0 || m_aFilter != aFilter)
		{
			m_aFilter = aFilter;
			m_VisibleCount = 0;
			for(int i = 0; i < m_Count; ++i)
			{
				const int Index = (Newest - i + Capacity) % Capacity;
				if(Accept(Index))
					m_aVisible[m_VisibleCount++] = Index;
			}
		}
		return std::span(m_aVisible).first(m_VisibleCount);
	}
};

inline float QmChatAdvanceLineStack(float Y, float LineHeight, float Spacing, float Visibility)
{
	return Y - (LineHeight + Spacing) * Visibility;
}

// 预排版与绘制共用本帧的行高和目标位置。只在栈上保留视口内的槽位和几何，
// 每帧重新应用滚动和动画，避免字体、表情和译文更新后沿用旧高度。
template<int Capacity>
class CQmChatHistoryLayout
{
public:
	struct SRow
	{
		int m_LineIndex;
		float m_Height;
		float m_TargetY;
	};

private:
	std::array<SRow, Capacity> m_aRows;
	int m_Count = 0;
	float m_Y;
	float m_Spacing;
	float m_ClipTop;

public:
	CQmChatHistoryLayout(float Bottom, float Spacing, float ClipTop) :
		m_Y(Bottom), m_Spacing(Spacing), m_ClipTop(ClipTop)
	{
	}

	// 测量失败的消息仍占用默认行高，但不能进入绘制列表或接收点击。
	bool Advance(float Height, float Visibility)
	{
		const float Bottom = m_Y;
		m_Y = QmChatAdvanceLineStack(Bottom, Height, m_Spacing, Visibility);
		return QmScrollLineVisibleInViewportTop(m_Y, Bottom, m_ClipTop);
	}

	bool Place(int Index, float Height, float Visibility)
	{
		const float Bottom = m_Y;
		if(m_Count == Capacity || !Advance(Height, Visibility))
			return false;
		// 入场阶段只缩放占位，文本容器仍以完整行高定位。
		m_aRows[m_Count++] = {Index, Height, Bottom - (Height + m_Spacing)};
		return true;
	}

	std::span<const SRow> Rows() const { return std::span(m_aRows).first(m_Count); }
};

#endif
