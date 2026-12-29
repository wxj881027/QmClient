#ifndef GAME_CLIENT_PREDICTION_SHOT_INTERVAL_H
#define GAME_CLIENT_PREDICTION_SHOT_INTERVAL_H

#include <cstddef>
#include <vector>

// 预测弹丸的网络 ID 经常都是 -1。用本次取样前的链表槽位配对，既不借用实体指针，也不重排透明物体。
// 普通物体保留一份；只记录新生、碰撞消失、反弹等变化。两个区间各自保留直接输入创建的首批射击。
template<typename T>
class CShotInterval
{
	enum class EChange
	{
		INSERT,
		REMOVE,
		REPLACE,
	};
	struct SChange
	{
		size_t m_Index;
		EChange m_Kind;
		T m_Value;
	};

	std::vector<T> m_avDirect[2];
	std::vector<SChange> m_vChanges;
	size_t m_Next = 0;
	size_t m_AfterCount = 0;

	void DropUntil(size_t End)
	{
		while(m_Next < End)
		{
			m_vChanges.push_back({m_Next, EChange::REMOVE, {}});
			++m_Next;
		}
	}

public:
	void Clear()
	{
		for(auto &vDirect : m_avDirect)
			vDirect.clear();
		m_vChanges.clear();
		m_Next = m_AfterCount = 0;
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
		for(size_t i = Existing; i < Count; ++i)
			vDirect.push_back(ReadNext());
		return true;
	}

	bool Append(const std::vector<T> &vBefore, int Slot, const T &Value)
	{
		if(Slot < 0)
			m_vChanges.push_back({m_Next, EChange::INSERT, Value});
		else
		{
			const size_t Index = static_cast<size_t>(Slot);
			if(Index < m_Next || Index >= vBefore.size())
				return false;
			DropUntil(Index);
			if(!(vBefore[Index] == Value))
				m_vChanges.push_back({Index, EChange::REPLACE, Value});
			++m_Next;
		}
		++m_AfterCount;
		return true;
	}

	void Finish(size_t Before) { DropUntil(Before); }

	template<typename FSelect, typename FDraw>
	void Visit(const std::vector<T> &vBefore, bool Ahead, FSelect &&Selected, FDraw &&Draw) const
	{
		for(const auto &Value : m_avDirect[Ahead])
			if(Selected(Value))
				Draw(Value);
		size_t Next = 0;
		if(Ahead)
		{
			for(const auto &Change : m_vChanges)
			{
				while(Next < Change.m_Index)
					Draw(vBefore[Next++]);
				if(Change.m_Kind == EChange::INSERT)
				{
					if(Selected(Change.m_Value))
						Draw(Change.m_Value);
				}
				else
				{
					const auto &Old = vBefore[Next++];
					if(!Selected(Old))
						Draw(Old);
					else if(Change.m_Kind == EChange::REPLACE)
						Draw(Change.m_Value);
				}
			}
		}
		while(Next < vBefore.size())
			Draw(vBefore[Next++]);
	}
};

#endif
