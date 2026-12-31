#ifndef GAME_CLIENT_QMUI_QMSTABLEIDINDEX_H
#define GAME_CLIENT_QMUI_QMSTABLEIDINDEX_H

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <type_traits>
#include <vector>

// 索引与不可变数据一起构建，只保存位置。哈希冲突核对原文，重复 ID 保留第一次命中。
// 小表直接查找。静态注册表可指定固定容量，扩展后超出容量仍可完整查找。
template<size_t Capacity = 0>
class CQmStableIdIndex
{
	static_assert(Capacity == 0 || std::has_single_bit(Capacity));
	std::conditional_t<Capacity == 0, std::vector<size_t>, std::array<size_t, Capacity>> m_Slots{};
	size_t m_Mask = 0;

public:
	CQmStableIdIndex() = default;
	template<typename TGetId>
	CQmStableIdIndex(size_t Count, TGetId GetId)
	{
		if(Count < 8 || Count > SIZE_MAX / 4 || (Capacity != 0 && Count > Capacity / 2))
			return;
		if constexpr(Capacity == 0)
			m_Slots.resize(std::bit_ceil(Count * 2), 0);
		m_Mask = m_Slots.size() - 1;
		for(size_t i = 0; i < Count; ++i)
		{
			const std::string_view Id = GetId(i);
			size_t Slot = std::hash<std::string_view>{}(Id) & m_Mask;
			while(m_Slots[Slot] && GetId(m_Slots[Slot] - 1) != Id)
				Slot = (Slot + 1) & m_Mask;
			if(!m_Slots[Slot])
				m_Slots[Slot] = i + 1;
		}
	}

	template<typename TGetId>
	size_t FindPosition(std::string_view Id, size_t Count, TGetId GetId) const
	{
		if(!m_Mask)
		{
			for(size_t i = 0; i < Count; ++i)
				if(GetId(i) == Id)
					return i;
			return SIZE_MAX;
		}
		size_t Slot = std::hash<std::string_view>{}(Id) & m_Mask;
		while(m_Slots[Slot])
		{
			const size_t Index = m_Slots[Slot] - 1;
			if(GetId(Index) == Id)
				return Index;
			Slot = (Slot + 1) & m_Mask;
		}
		return SIZE_MAX;
	}

	template<typename T, typename TGetId>
	const T *Find(std::string_view Id, const std::vector<T> &vRows, TGetId GetId) const
	{
		const size_t Index = FindPosition(Id, vRows.size(), GetId);
		return Index == SIZE_MAX ? nullptr : &vRows[Index];
	}
};

#endif
