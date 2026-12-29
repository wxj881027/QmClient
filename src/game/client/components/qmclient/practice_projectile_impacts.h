#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PROJECTILE_IMPACTS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PROJECTILE_IMPACTS_H

#include <generated/protocol.h>

#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/projectile_data.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// 练习只为消失的旧轨迹补命中特效。弹体可以原地改向或复用刚销毁的槽，不能用地址判定存活。
class CPracticeProjectileImpacts
{
	std::vector<CProjectileData> m_vBefore;
	std::vector<size_t> m_vLinks;
	int m_LocalId = -1;
	int m_DummyId = -1;

	static bool Same(const CProjectileData &A, const CProjectileData &B)
	{
		return A.m_Owner == B.m_Owner && A.m_StartTick == B.m_StartTick &&
		       A.m_Type == B.m_Type && A.m_TuneZone == B.m_TuneZone && A.m_Explosive == B.m_Explosive &&
		       distance(A.m_StartPos, B.m_StartPos) < 0.01f && distance(A.m_StartVel, B.m_StartVel) < 0.01f;
	}

	template<typename F>
	void VisitTracked(CGameWorld &World, const F &Visit) const
	{
		CGameWorld::CEntityIterator Iterator(&World, CGameWorld::ENTTYPE_PROJECTILE);
		while(auto *pShot = static_cast<CProjectile *>(Iterator.Next()))
		{
			if(pShot->GetOwner() != m_LocalId && (m_DummyId < 0 || pShot->GetOwner() != m_DummyId))
				continue;
			const CProjectileData Data = pShot->GetData();
			// DDRace 的爆炸由预测事件队列播放，避免重复的音效和粒子。
			if(Data.m_Explosive || Data.m_Type == WEAPON_GRENADE)
			{
				if(World.m_WorldConfig.m_IsDDRace)
					continue;
			}
			else if(Data.m_Type != WEAPON_GUN && Data.m_Type != WEAPON_SHOTGUN)
				continue;
			if(!Visit(Data))
				break;
		}
	}

	// 只给未确定的后缀建索引。位置与速度保留原浮点容差，分桶只使用必须完全相等的字段。
	std::span<const CProjectileData> MatchRemaining(CGameWorld &World, std::span<CProjectileData> Remaining)
	{
		constexpr size_t SmallCount = 8;
		const size_t Count = Remaining.size();
		const size_t BucketCount = Count <= SmallCount ? 1 : std::bit_ceil(Count);
		size_t aSmall[SmallCount + 1];
		if(Count > SmallCount)
			m_vLinks.resize(Count + BucketCount);
		size_t *pNext = Count <= SmallCount ? aSmall : m_vLinks.data();
		size_t *pHeads = pNext + Count;
		const size_t End = Count;
		const size_t Matched = Count + 1;
		std::fill_n(pHeads, BucketCount, End);
		const auto Head = [&](const CProjectileData &Shot) -> size_t & {
			const uint32_t Key = static_cast<uint32_t>(Shot.m_StartTick) * 0x9e3779b9u + static_cast<uint32_t>(Shot.m_Owner);
			return pHeads[(Key ^ (Key >> 16)) & (BucketCount - 1)];
		};
		for(size_t i = Count; i > 0; --i)
		{
			size_t &First = Head(Remaining[i - 1]);
			pNext[i - 1] = First;
			First = i - 1;
		}

		// 一枚存活弹体可以同时匹配多条重叠的旧轨迹，包括已经按序匹配的前缀，故从链头重新查找。
		size_t Missing = Count;
		VisitTracked(World, [&](const CProjectileData &Shot) {
			size_t *pLink = &Head(Shot);
			while(*pLink != End)
			{
				const size_t Index = *pLink;
				if(Same(Remaining[Index], Shot))
				{
					*pLink = pNext[Index];
					pNext[Index] = Matched;
					--Missing;
				}
				else
					pLink = &pNext[Index];
			}
			return Missing != 0;
		});

		if(Missing == 0 || Missing == Count)
			return Remaining.first(Missing);
		// 按步进前的链序交付；完全相同的多枚弹体同时消失时仍然各反馈一次。
		size_t Written = 0;
		for(size_t i = 0; i < Count; ++i)
		{
			if(pNext[i] == Matched)
				continue;
			if(Written != i)
				Remaining[Written] = Remaining[i];
			++Written;
		}
		return Remaining.first(Written);
	}

public:
	void BeginStep(CGameWorld &World, int LocalId, int DummyId)
	{
		m_LocalId = LocalId;
		m_DummyId = DummyId;
		m_vBefore.clear();
		VisitTracked(World, [&](const CProjectileData &Shot) {
			m_vBefore.push_back(Shot);
			return true;
		});
	}

	// 结果借用本次步进的数组，使用完再开始下一次采样。
	std::span<const CProjectileData> FinishStep(CGameWorld &World)
	{
		if(m_vBefore.empty())
			return {};
		// 通常没有碰撞，按序读到最后一枚旧弹体即可，省去第二份数组和索引。
		size_t First = 0;
		bool Any = false;
		VisitTracked(World, [&](const CProjectileData &Shot) {
			Any = true;
			if(!Same(m_vBefore[First], Shot))
				return false;
			return ++First < m_vBefore.size();
		});
		if(!Any)
			return m_vBefore;
		if(First == m_vBefore.size())
			return {};
		return MatchRemaining(World, std::span(m_vBefore).subspan(First));
	}
};

#endif
