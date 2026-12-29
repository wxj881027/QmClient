#ifndef GAME_CLIENT_PREDICTION_SHOT_INTERVAL_H
#define GAME_CLIENT_PREDICTION_SHOT_INTERVAL_H

#include <algorithm>
#include <cstddef>
#include <variant>
#include <vector>

// 同一帧内不同发射者可能跨在不同区间。新生、弹跳与消失和各自的位置共用这个选择。
enum class EShotPhase
{
	BASE,
	REGULAR,
	AHEAD,
};

// 预测弹丸的网络 ID 经常都是 -1。用本次取样前的链表槽位配对，既不借用实体指针，也不重排透明物体。
// 普通物体保留一份；只记录新生、碰撞消失、反弹等变化。两个区间各自保留直接输入创建的首批射击。
template<typename T>
class CShotInterval
{
	struct SInsert
	{
		T m_Value;
	};
	struct SReplace
	{
		T m_Value;
	};
	struct SRemove
	{
		size_t m_End;
	};
	struct SChange
	{
		size_t m_Index;
		std::variant<SInsert, SReplace, SRemove> m_Action;
	};

	std::vector<T> m_avDirect[2];
	std::vector<SChange> m_vChanges;
	// 采集时两者都指向下一个源槽。完成后 [m_Tail, m_Next) 表示消失的末段。
	size_t m_Next = 0;
	size_t m_Tail = 0;
	size_t m_AfterCount = 0;

public:
	void Clear()
	{
		for(auto &vDirect : m_avDirect)
			vDirect.clear();
		m_vChanges.clear();
		m_Next = m_Tail = m_AfterCount = 0;
	}

	// 直接输入发生在物理推进前，只会向链首插入实体。重新瞄准时只覆盖后一拍新生的这一段。
	template<typename F>
	bool Direct(bool Ahead, size_t Before, size_t Count, F &&ReadNext)
	{
		auto &vDirect = m_avDirect[Ahead];
		vDirect.clear();
		const size_t Existing = Ahead ? m_AfterCount : Before;
		if(Count < Existing)
			return false;
		const size_t Needed = Count - Existing;
		if(Needed > vDirect.capacity())
			vDirect.reserve(std::max(Needed, vDirect.capacity() + vDirect.capacity() / 2));
		for(size_t i = Existing; i < Count; ++i)
			vDirect.push_back(ReadNext());
		return true;
	}

	bool Append(const std::vector<T> &vBefore, int Slot, const T &Value)
	{
		const size_t Index = Slot < 0 ? m_Next : static_cast<size_t>(Slot);
		if(Slot >= 0 && (Index < m_Next || Index >= vBefore.size()))
			return false;
		// 两个保留槽位之间的连续消失段只存首尾，不为每发被销毁的弹体构造空值。
		if(m_Tail < Index)
			m_vChanges.push_back({m_Tail, SRemove{Index}});
		if(Slot < 0)
			m_vChanges.push_back({Index, SInsert{Value}});
		else
		{
			if(!(vBefore[Index] == Value))
				m_vChanges.push_back({Index, SReplace{Value}});
			m_Next = Index + 1;
		}
		m_Tail = m_Next;
		++m_AfterCount;
		return true;
	}

	// 末尾自然过期只保留区间上下界，整批消失时也不需要分配。
	void Finish(size_t Before) { m_Next = std::max(m_Next, Before); }

	template<typename FSelect, typename FDraw>
	void Visit(const std::vector<T> &vBefore, bool Ahead, FSelect &&Selected, FDraw &&Draw) const
	{
		// 最新一拍的直接射击仍在链首。刚松钩的玩家可能还在前一个插值区间。
		const auto IsAhead = [&](const T &Value) { return Selected(Value) == EShotPhase::AHEAD; };
		if(Ahead)
			for(const auto &Value : m_avDirect[1])
				if(IsAhead(Value))
					Draw(Value);
		for(const auto &Value : m_avDirect[0])
			if(Selected(Value) == EShotPhase::REGULAR)
				Draw(Value);
		size_t Next = 0;
		if(Ahead)
		{
			const auto DropUntil = [&](size_t End) {
				while(Next < End)
				{
					const auto &Old = vBefore[Next++];
					if(!IsAhead(Old))
						Draw(Old);
				}
			};
			for(const auto &Change : m_vChanges)
			{
				while(Next < Change.m_Index)
					Draw(vBefore[Next++]);
				if(const auto *pRemoved = std::get_if<SRemove>(&Change.m_Action))
					DropUntil(pRemoved->m_End);
				else if(const auto *pInserted = std::get_if<SInsert>(&Change.m_Action))
				{
					if(IsAhead(pInserted->m_Value))
						Draw(pInserted->m_Value);
				}
				else
				{
					const auto &Old = vBefore[Next++];
					Draw(IsAhead(Old) ? std::get<SReplace>(Change.m_Action).m_Value : Old);
				}
			}
			if(m_Tail < m_Next)
			{
				while(Next < m_Tail)
					Draw(vBefore[Next++]);
				DropUntil(m_Next);
			}
		}
		while(Next < vBefore.size())
			Draw(vBefore[Next++]);
	}
};

#endif
