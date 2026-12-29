#ifndef GAME_CLIENT_PREDICTION_INTERACTIONS_H
#define GAME_CLIENT_PREDICTION_INTERACTIONS_H

#include <engine/shared/protocol.h>

#include <array>
#include <cstdint>
#include <numeric>
#include <utility>

// 复用物理模拟已经判定的碰撞、钩中和锤击。合并顺序不影响最后得到的关联玩家集合。
class CCharacterInteractions
{
	// 负值表示根的组大小。每组另存一条环链，合并只交换两个后继，发布不必扫描全服。
	std::array<int16_t, MAX_CLIENTS> m_aParent;
	std::array<uint8_t, MAX_CLIENTS> m_aNext;
	static_assert(MAX_CLIENTS <= 256);

	int Root(int Id) const
	{
		while(m_aParent[Id] >= 0)
			Id = m_aParent[Id];
		return Id;
	}

public:
	CCharacterInteractions() { Reset(); }
	void Reset()
	{
		m_aParent.fill(-1);
		std::iota(m_aNext.begin(), m_aNext.end(), 0);
	}

	void Link(int A, int B)
	{
		if(A < 0 || B < 0 || A >= MAX_CLIENTS || B >= MAX_CLIENTS || A == B)
			return;
		int Left = Root(A);
		int Right = Root(B);
		if(Left == Right)
			return;
		if(m_aParent[Left] > m_aParent[Right])
			std::swap(Left, Right);
		m_aParent[Left] += m_aParent[Right];
		m_aParent[Right] = static_cast<int16_t>(Left);
		std::swap(m_aNext[A], m_aNext[B]);
	}

	template<typename F>
	void VisitGroup(int LocalId, F &&Visit) const
	{
		if(LocalId < 0 || LocalId >= MAX_CLIENTS)
			return;
		int Id = LocalId;
		do
		{
			Visit(Id);
			Id = m_aNext[Id];
		} while(Id != LocalId);
	}

	bool Linked(int A, int B) const
	{
		return A >= 0 && B >= 0 && A < MAX_CLIENTS && B < MAX_CLIENTS && Root(A) == Root(B);
	}
};

#endif
