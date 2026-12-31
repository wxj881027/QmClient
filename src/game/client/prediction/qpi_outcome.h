#ifndef GAME_CLIENT_PREDICTION_QPI_OUTCOME_H
#define GAME_CLIENT_PREDICTION_QPI_OUTCOME_H

#include <generated/protocol.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

// 计时冻、深冻、活冻和身处冻区是不同的判定。倒计时用剩余拍数，深冻用 -1，
// 不依赖本机设定的默认冻结秒数。老服务器没有提供的字段不参与校正。
struct SQpiFreeze
{
	int m_Remaining = 0;
	bool m_Live = false;
	bool m_InArea = false;
	bool m_HasArea = false;
	bool m_Known = false;
	bool operator==(const SQpiFreeze &) const = default;

	static SQpiFreeze Snapshot(const CNetObj_DDNetCharacter &Data, int Tick)
	{
		const int64_t RemainingTicks = static_cast<int64_t>(Data.m_FreezeEnd) - Tick;
		const int Remaining = Data.m_FreezeEnd == -1 ? -1 : static_cast<int>(std::clamp<int64_t>(RemainingTicks, 0, std::numeric_limits<int>::max()));
		return {Remaining, (Data.m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) != 0,
			(Data.m_Flags & CHARACTERFLAG_IN_FREEZE) != 0, Data.m_FreezeStart != -1, true};
	}

	template<typename TCharacter>
	static SQpiFreeze Predicted(const TCharacter &Player)
	{
		const auto &Core = *Player.Core();
		return {Core.m_DeepFrozen ? -1 : static_cast<int>(std::clamp<int64_t>(Player.m_FreezeTime, 0, std::numeric_limits<int>::max())),
			Core.m_LiveFrozen, Core.m_IsInFreeze, true, true};
	}

	float Difference(const SQpiFreeze &Other) const
	{
		if(!m_Known || !Other.m_Known)
			return 0.0f;
		if(m_Live != Other.m_Live || (m_Remaining < 0) != (Other.m_Remaining < 0) || (m_Remaining == 0) != (Other.m_Remaining == 0))
			return 1.0f;

		float Risk = m_HasArea && Other.m_HasArea && m_InArea != Other.m_InArea ? 0.5f : 0.0f;
		if(m_Remaining > 0 && m_Remaining != Other.m_Remaining)
		{
			// DDRaceTick 把计时递减至 1 的这一拍仍会屏蔽输入。距离解冻越近，同样一拍的误差越重要。
			const int Nearest = std::max(1, std::min(m_Remaining, Other.m_Remaining) - 1);
			const float Relative = static_cast<float>(std::abs(m_Remaining - Other.m_Remaining)) / Nearest;
			Risk = std::max(Risk, std::min(1.0f, Relative));
		}
		return Risk;
	}
};

// 只保存与同一时刻的服务器结果可直接比较的量。速度按协议定点数保留。
struct SQpiOutcome
{
	int m_X;
	int m_Y;
	int m_VelX;
	int m_VelY;
	int m_HookState;
	int m_HookedPlayer;
	int m_HookX;
	int m_HookY;
	SQpiFreeze m_Freeze;
	bool operator==(const SQpiOutcome &) const = default;

	static SQpiOutcome Read(const CNetObj_CharacterCore &Core, SQpiFreeze Freeze)
	{
		return {Core.m_X, Core.m_Y, Core.m_VelX, Core.m_VelY, Core.m_HookState, Core.m_HookedPlayer,
			Core.m_HookX, Core.m_HookY, Freeze};
	}

	template<typename TCharacter>
	static SQpiOutcome Predicted(const TCharacter &Player)
	{
		CNetObj_CharacterCore Net{};
		Player.Core()->Write(&Net);
		return Read(Net, SQpiFreeze::Predicted(Player));
	}

	static float Delta(int A, int B)
	{
		// 先做宽整数差，极端坐标相差一个单位时也不能在转浮点时被抹掉。
		return std::abs(static_cast<float>(static_cast<int64_t>(A) - B));
	}

	float MotionDifference(const SQpiOutcome &Other) const
	{
		const float Position = std::max(Delta(m_X, Other.m_X), Delta(m_Y, Other.m_Y)) / 14.0f;
		const float Velocity = std::max(Delta(m_VelX, Other.m_VelX), Delta(m_VelY, Other.m_VelY)) / (8.0f * 256.0f);
		return std::min(1.0f, std::max(Position, Velocity));
	}

	float Difference(const SQpiOutcome &Other) const
	{
		if(m_HookState != Other.m_HookState || m_HookedPlayer != Other.m_HookedPlayer)
			return 1.0f;
		const float Hook = m_HookState > 0 && m_HookedPlayer < 0 ?
					   std::max(Delta(m_HookX, Other.m_HookX), Delta(m_HookY, Other.m_HookY)) / 32.0f :
					   0.0f;
		return std::min(1.0f, std::max({MotionDifference(Other), Hook, m_Freeze.Difference(Other.m_Freeze)}));
	}

	float PeerDifference(const SQpiOutcome &Other, int LocalId) const
	{
		// 队友的甩钩或走位通常不受自己控制。只在锤醒、擦冻或双方牵引结果分歧时给满权重。
		if((m_HookedPlayer == LocalId) != (Other.m_HookedPlayer == LocalId))
			return 1.0f;
		return std::max(m_Freeze.Difference(Other.m_Freeze), MotionDifference(Other) * 0.5f);
	}
};

#endif
