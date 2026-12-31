#ifndef GAME_CLIENT_PREDICTION_SWITCH_TIMELINE_H
#define GAME_CLIENT_PREDICTION_SWITCH_TIMELINE_H

#include <game/gamecore.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <limits>
#include <vector>

// 保留物理核心直接按编号读取的布局。版本跟随数据行，在同一 tick 分叉的世界也不会互相覆盖。
class CSwitchTimeline
{
	static constexpr size_t MAX_ROWS = 256;
	static constexpr int64_t NEVER = std::numeric_limits<int64_t>::max();
	std::array<uint64_t, MAX_ROWS> m_aVersions{};
	std::bitset<MAX_ROWS> m_Timed;
	uint64_t m_Version = 0;
	int64_t m_Next = NEVER;
	size_t m_Count = 0;

	static uint64_t NextVersion()
	{
		static std::atomic<uint64_t> s_Next{1};
		return s_Next.fetch_add(1, std::memory_order_relaxed);
	}

	bool Valid(size_t Count) const { return m_Version != 0 && m_Count == Count; }
	static bool IsTimed(int Type) { return Type == TILE_SWITCHTIMEDOPEN || Type == TILE_SWITCHTIMEDCLOSE; }
	void Schedule(size_t Number, int End)
	{
		m_Timed[Number] = true;
		m_Next = std::min<int64_t>(m_Next, End);
	}

public:
	void Invalidate() { m_Version = 0; }

	void Reset(size_t Count)
	{
		m_Count = Count;
		m_Timed.reset();
		m_Next = NEVER;
		m_Version = Count <= MAX_ROWS ? NextVersion() : 0;
		if(m_Version)
			std::fill_n(m_aVersions.begin(), Count, m_Version);
	}

	bool Write(std::vector<SSwitchers> &vRows, size_t Number, int Team, int Type, int End, int Updated)
	{
		auto &Row = vRows[Number];
		const bool Open = Type == TILE_SWITCHOPEN || Type == TILE_SWITCHTIMEDOPEN;
		if(Row.m_aType[Team] == Type && Row.m_aStatus[Team] == Open && Row.m_aEndTick[Team] == End && Row.m_aLastUpdateTick[Team] == Updated)
			return false;
		Row.m_aStatus[Team] = Open;
		Row.m_aType[Team] = Type;
		Row.m_aEndTick[Team] = End;
		Row.m_aLastUpdateTick[Team] = Updated;
		if(Valid(vRows.size()))
		{
			m_aVersions[Number] = m_Version = NextVersion();
			// 覆盖或取消计时后允许提前唤醒一次，届时从当前状态重新求最早期限。
			if(IsTimed(Type))
				Schedule(Number, End);
		}
		return true;
	}

	void Advance(std::vector<SSwitchers> &vRows, int Tick)
	{
		const bool Rebuild = !Valid(vRows.size());
		if(!Rebuild && Tick < m_Next)
			return;
		if(Rebuild)
			Reset(vRows.size());
		m_Next = NEVER;
		uint64_t ExpiryVersion = 0;
		for(size_t i = 0; i < vRows.size(); ++i)
		{
			if(!Rebuild && !m_Timed[i])
				continue;
			if(m_Version)
				m_Timed[i] = false;
			auto &Row = vRows[i];
			for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
			{
				const int Type = Row.m_aType[Team];
				if(!IsTimed(Type))
					continue;
				if(Row.m_aEndTick[Team] > Tick)
				{
					if(m_Version)
						Schedule(i, Row.m_aEndTick[Team]);
					continue;
				}
				Row.m_aStatus[Team] = Type == TILE_SWITCHTIMEDCLOSE;
				Row.m_aType[Team] = Row.m_aStatus[Team] ? TILE_SWITCHOPEN : TILE_SWITCHCLOSE;
				Row.m_aEndTick[Team] = 0;
				if(!Rebuild)
				{
					if(!ExpiryVersion)
						ExpiryVersion = NextVersion();
					m_aVersions[i] = m_Version = ExpiryVersion;
				}
			}
		}
	}

	// 仅在两端均有完整且同尺寸的已发布状态时复用。扩容、批量编辑、超出地图上限均走完整复制。
	bool TrySyncFrom(std::vector<SSwitchers> &vRows, const CSwitchTimeline &From, const std::vector<SSwitchers> &vSource) noexcept
	{
		if(vRows.size() != vSource.size() || !Valid(vRows.size()) || !From.Valid(vSource.size()))
			return false;
		if(m_Version != From.m_Version)
		{
			for(size_t i = 0; i < m_Count; ++i)
			{
				if(m_aVersions[i] == From.m_aVersions[i])
					continue;
				vRows[i] = vSource[i];
				m_aVersions[i] = From.m_aVersions[i];
			}
			m_Timed = From.m_Timed;
			m_Next = From.m_Next;
			m_Version = From.m_Version;
		}
		return true;
	}
};

#endif
