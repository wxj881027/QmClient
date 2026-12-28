#ifndef GAME_CLIENT_PREDICTION_INTERACTIONS_H
#define GAME_CLIENT_PREDICTION_INTERACTIONS_H

#include <engine/shared/protocol.h>

#include <array>
#include <cstdint>
#include <numeric>

// 复用物理模拟已经判定的碰撞、钩中和锤击。合并顺序不影响最后得到的关联玩家集合。
class CCharacterInteractions
{
	std::array<uint8_t, MAX_CLIENTS> m_aParent;
	static_assert(MAX_CLIENTS <= 256);

	int Root(int Id) const
	{
		while(m_aParent[Id] != Id)
			Id = m_aParent[Id];
		return Id;
	}

public:
	CCharacterInteractions() { Reset(); }
	void Reset() { std::iota(m_aParent.begin(), m_aParent.end(), 0); }

	void Link(int A, int B)
	{
		if(A >= 0 && B >= 0 && A < MAX_CLIENTS && B < MAX_CLIENTS)
			m_aParent[Root(B)] = (uint8_t)Root(A);
	}

	bool Linked(int A, int B) const
	{
		return A >= 0 && B >= 0 && A < MAX_CLIENTS && B < MAX_CLIENTS && Root(A) == Root(B);
	}
};

#endif
