#ifndef GAME_CLIENT_PREDICTION_PRACTICE_GUNS_H
#define GAME_CLIENT_PREDICTION_PRACTICE_GUNS_H

#include "practice_gun_settings.h"
#include "tick_shift.h"

#include <base/vmath.h>

#include <cstddef>
#include <memory>
#include <vector>

class CCollision;
class CGameWorld;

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

	void Move(CGameWorld &World);
	void Tick(CGameWorld &World);

public:
	void Reset(const SPracticeGunSettings &Settings);
	void Add(const CCollision &Collision, vec2 Position, int SwitchNumber, int Subtype);
	size_t Size() const { return m_State.m_pLayout ? m_State.m_pLayout->m_vGuns.size() : 0; }
	[[nodiscard]] bool ShiftTicks(int64_t Delta, QmTickShift::EMode Mode);
};

#endif
