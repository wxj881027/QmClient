#ifndef GAME_CLIENT_PREDICTION_INTERACTIONS_H
#define GAME_CLIENT_PREDICTION_INTERACTIONS_H

#include <engine/shared/protocol.h>

#include <game/client_id_set.h>

#include <array>
#include <cstdint>
#include <numeric>
#include <type_traits>
#include <utility>

// 复用物理模拟已经判定的碰撞、钩中和锤击。合并顺序不影响最后得到的关联玩家集合。
class CCharacterInteractions
{
	// 负值表示根的组大小。每组另存一条环链，合并只交换两个后继，发布不必扫描全服。
	// 128 人时编号最大为 127，整组人数记为 -128，二者都能放在一个有符号字节内。
	static_assert(MAX_CLIENTS <= 256);
	using TParent = std::conditional_t<(MAX_CLIENTS <= 128), int8_t, int16_t>;
	std::array<TParent, MAX_CLIENTS> m_aParent{};
	std::array<uint8_t, MAX_CLIENTS> m_aNext{};
	bool m_HasLinks = false;
	CClientIdSet m_WeaponAim;
	CClientIdSet m_HookAim;

	int Root(int Id) const
	{
		while(m_aParent[Id] >= 0)
			Id = static_cast<uint8_t>(m_aParent[Id]);
		return Id;
	}

public:
	// 没有接触时不初始化整张关系表，同拍重瞄也不用复制空表。
	void Reset(const CCharacterInteractions *pSource = nullptr)
	{
		if(pSource && pSource->m_HasLinks)
			*this = *pSource;
		else
			m_HasLinks = false;
		// 关联可以跨拍，准星依赖只属于本次模拟。出钩后的普通飞行和武器装填不再重瞄。
		m_WeaponAim.clear();
		m_HookAim.clear();
	}

	void ObserveWeaponAim(int Id) { m_WeaponAim.insert(Id); }
	void ObserveHookAim(int Id) { m_HookAim.insert(Id); }
	void ForgetActionAim(int Id)
	{
		m_WeaponAim.erase(Id);
		m_HookAim.erase(Id);
	}
	bool UsedHookAim(int Id) const { return m_HookAim.contains(Id); }
	bool UsedActionAim(int Id) const { return UsedHookAim(Id) || m_WeaponAim.contains(Id); }

	void Link(int A, int B)
	{
		if(A < 0 || B < 0 || A >= MAX_CLIENTS || B >= MAX_CLIENTS || A == B)
			return;
		if(!m_HasLinks)
		{
			m_aParent.fill(-1);
			std::iota(m_aNext.begin(), m_aNext.end(), 0);
			m_HasLinks = true;
		}
		int Left = Root(A);
		int Right = Root(B);
		if(Left == Right)
			return;
		if(m_aParent[Left] > m_aParent[Right])
			std::swap(Left, Right);
		m_aParent[Left] = static_cast<TParent>(m_aParent[Left] + m_aParent[Right]);
		m_aParent[Right] = static_cast<TParent>(Left);
		std::swap(m_aNext[A], m_aNext[B]);
	}

	template<typename F>
	void VisitGroup(int LocalId, F &&Visit) const
	{
		if(LocalId < 0 || LocalId >= MAX_CLIENTS)
			return;
		if(!m_HasLinks)
		{
			Visit(LocalId);
			return;
		}
		int Id = LocalId;
		do
		{
			Visit(Id);
			Id = m_aNext[Id];
		} while(Id != LocalId);
	}

	bool Linked(int A, int B) const
	{
		return A >= 0 && B >= 0 && A < MAX_CLIENTS && B < MAX_CLIENTS && (A == B || (m_HasLinks && Root(A) == Root(B)));
	}
};

#endif
