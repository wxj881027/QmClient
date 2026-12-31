#ifndef GAME_CLIENT_PREDICTION_PRACTICE_GUNS_H
#define GAME_CLIENT_PREDICTION_PRACTICE_GUNS_H

#include "practice_gun_settings.h"
#include "tick_shift.h"

#include <base/vmath.h>

#include <cstddef>
#include <memory>
#include <vector>

class CGameWorld;
class CLaserData;

// 两个槽按开启练习时的连接排列，不随当前操控的视角交换。
struct SPracticeGunParticipants
{
	int m_Local = -1;
	int m_Dummy = -1;

	int Rebind(int ClientId, const SPracticeGunParticipants &Next) const
	{
		if(ClientId < 0)
			return -1;
		return ClientId == m_Local ? Next.m_Local : ClientId == m_Dummy ? Next.m_Dummy : -1;
	}
};

// 机关和冷却属于分支世界。真实步进、视觉外推和重开各用自己的时钟，静止炮位可共享。
class CPracticeGuns
{
	friend class CGameWorld;
	struct SGun
	{
		vec2 m_Pos;
		int m_Number;
		int m_Subtype;
		int m_Mover;
	};

	struct SMover
	{
		vec2 m_Pos;
		vec2 m_Vel;
	};

	static constexpr size_t BLOCK_SIZE = 32;
	struct SBlock
	{
		vec2 m_Min;
		vec2 m_Max;
		bool m_HasMovers;

		bool Overlaps(vec2 Min, vec2 Max) const
		{
			return !(m_Min.x > Max.x || m_Min.y > Max.y || m_Max.x < Min.x || m_Max.y < Min.y);
		}
	};
	struct SLayout
	{
		std::vector<SGun> m_vGuns;
		std::vector<SBlock> m_vBlocks;
	};

	struct SState
	{
		std::shared_ptr<SLayout> m_pLayout;
		std::shared_ptr<std::vector<SMover>> m_pMovers;
		SPracticeGunSettings m_Settings;
		int m_InitialTick = 0;
		int m_NextId = 100000;
	} m_State;

	// 只记录正在冷却的队伍或独立玩家。两份数组交替写入，按炮位顺序线性归并。
	struct SCooldown
	{
		size_t m_Order;
		int m_Key;
		int m_LastFire;
	};
	std::vector<SCooldown> m_vCooldowns;
	std::vector<SCooldown> m_vNext;

	class CTargetQuery;
	void Move(CGameWorld &World);
	void Tick(CGameWorld &World);
	void RebindCooldowns(SPracticeGunParticipants Previous, SPracticeGunParticipants Next) noexcept;

public:
	struct SView
	{
		vec2 m_Pos;
		int m_Number;
		int m_Subtype;

		CLaserData RenderData(int StartTick) const;
	};

private:
	template<typename FOverlaps, typename FVisit>
	void ForEachCandidate(FOverlaps &&Overlaps, FVisit &&Visit) const
	{
		if(!m_State.m_pLayout)
			return;
		const auto &Layout = *m_State.m_pLayout;
		// 服务端在链首插入炮位。静态块沿用建图时的边界，移动炮可能已经离开此边界。
		for(size_t End = Layout.m_vGuns.size(); End > 0;)
		{
			const size_t BlockIndex = (End - 1) / BLOCK_SIZE;
			const size_t First = BlockIndex * BLOCK_SIZE;
			const auto &Block = Layout.m_vBlocks[BlockIndex];
			if(Layout.m_vBlocks.size() > 1 && !Block.m_HasMovers && !Overlaps(Block))
			{
				End = First;
				continue;
			}
			while(End > First)
			{
				const auto &Gun = Layout.m_vGuns[--End];
				const vec2 Pos = Gun.m_Mover < 0 ? Gun.m_Pos : (*m_State.m_pMovers)[Gun.m_Mover].m_Pos;
				Visit(Layout.m_vGuns.size() - 1 - End, SView{Pos, Gun.m_Number, Gun.m_Subtype});
			}
		}
	}

public:
	template<typename FVisit>
	void ForEachVisible(vec2 Min, vec2 Max, FVisit &&Visit) const
	{
		ForEachCandidate([&](const SBlock &Block) { return Block.Overlaps(Min, Max); }, [&](size_t, const SView &Gun) {
			const vec2 Pos = Gun.m_Pos;
			if(Pos.x >= Min.x && Pos.x <= Max.x && Pos.y >= Min.y && Pos.y <= Max.y)
				Visit(Gun); });
	}

	void Reset(const SPracticeGunSettings &Settings);
	void Add(vec2 Position, int SwitchNumber, int Subtype, vec2 Velocity = vec2(0, 0));
	size_t Size() const { return m_State.m_pLayout ? m_State.m_pLayout->m_vGuns.size() : 0; }
	[[nodiscard]] bool ShiftTicks(int64_t Delta, QmTickShift::EMode Mode);
};

#endif
