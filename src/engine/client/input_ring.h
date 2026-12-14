#ifndef ENGINE_CLIENT_INPUT_RING_H
#define ENGINE_CLIENT_INPUT_RING_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

// 客户端输入环的取用规则。
//
// 环槽位按“发送序号”递增写入，和 tick 没有固定对应关系：客户端的发送频率
// 低于 tick 频率（有变化或 25 Hz 保活才发），所以 tick % 容量 与真实槽位错开。
// 取某个 tick 要用的输入必须找“不晚于该 tick 的最新记录”；
// 按 tick 取模直接定位会几乎总是落空，把输入回退成上一次的旧值。
template<typename Record, int Capacity>
inline const Record *QmLatestInputRecord(const Record (&aRecords)[Capacity], const int Tick)
{
	const Record *pBest = nullptr;
	for(const Record &Entry : aRecords)
	{
		if(Entry.m_Tick == -1 || Entry.m_Tick > Tick)
			continue;
		if(pBest == nullptr || pBest->m_Tick < Entry.m_Tick)
			pBest = &Entry;
	}
	return pBest;
}

// 一轮预测只扫一次输入环。首格接收起点之前最后一次输入，其余格只填变化，
// 再向后延续按住的状态。同 tick 的多条记录沿用单点查询的槽位优先级。
template<typename Record, int Capacity>
inline void QmInputRange(const Record (&aRecords)[Capacity], int FirstTick, std::span<const int *> Inputs)
{
	if(Inputs.empty())
		return;

	std::fill(Inputs.begin(), Inputs.end(), nullptr);
	const Record *pFirst = nullptr;
	for(const Record &Entry : aRecords)
	{
		if(Entry.m_Tick == -1)
			continue;
		if(Entry.m_Tick <= FirstTick)
		{
			if(!pFirst || Entry.m_Tick > pFirst->m_Tick)
				pFirst = &Entry;
			continue;
		}
		const auto Index = static_cast<std::size_t>(static_cast<int64_t>(Entry.m_Tick) - FirstTick);
		if(Index < Inputs.size() && !Inputs[Index])
			Inputs[Index] = Entry.m_aData;
	}
	if(pFirst)
		Inputs.front() = pFirst->m_aData;
	for(std::size_t i = 1; i < Inputs.size(); ++i)
		if(!Inputs[i])
			Inputs[i] = Inputs[i - 1];
}

#endif
