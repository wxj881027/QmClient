#ifndef GAME_CLIENT_PREDICTION_PRE_INPUT_HISTORY_H
#define GAME_CLIENT_PREDICTION_PRE_INPUT_HISTORY_H

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

// 每位玩家独立覆盖自己的环槽。位图常驻，仅在服务器真的发送预输入时分配对应的一小组玩家和 tick。
class CQmPreInputHistory
{
	static constexpr int HISTORY_SIZE = 200;
	static constexpr int WORD_BITS = 64;
	static constexpr int WORDS = (MAX_CLIENTS + WORD_BITS - 1) / WORD_BITS;
	static constexpr int GROUP_SIZE = 8;
	static constexpr int GROUPS = (MAX_CLIENTS + GROUP_SIZE - 1) / GROUP_SIZE;
	static constexpr int TICKS_PER_PAGE = 8;
	static constexpr int PAGES = (HISTORY_SIZE + TICKS_PER_PAGE - 1) / TICKS_PER_PAGE;

	struct SSlot
	{
		std::array<uint64_t, WORDS> m_aOwners{};
		std::array<uint64_t, WORDS> m_aNewestOwners{};
		int m_NewestTick = -1;
	};
	struct SInput
	{
		int m_IntendedTick;
		CNetObj_PlayerInput m_Data;
	};
	struct SPage
	{
		SInput m_aaInputs[TICKS_PER_PAGE][GROUP_SIZE];
	};
	struct SGroup
	{
		unsigned m_Active = 0;
		std::array<std::unique_ptr<SPage>, PAGES> m_apPages;
	};

	SSlot m_aSlots[HISTORY_SIZE];
	SGroup m_aGroups[GROUPS];
	uint64_t m_Revision = 0;

public:
	uint64_t Revision() const { return m_Revision; }

	bool Store(const CNetMsg_Sv_PreInput &Input, int *pReplacedTick = nullptr, bool *pChanged = nullptr)
	{
		const int Id = Input.m_Owner;
		if(Id < 0 || Id >= MAX_CLIENTS || Input.m_IntendedTick < 0)
			return false;
		const int Index = Input.m_IntendedTick % HISTORY_SIZE;
		auto &Group = m_aGroups[Id / GROUP_SIZE];
		auto &pPage = Group.m_apPages[Index / TICKS_PER_PAGE];
		if(!pPage)
		{
			// 先取得存储再发布位图，未登记的行无需清零或读取。
			pPage.reset(new(std::nothrow) SPage);
			if(!pPage)
				return false;
		}

		SSlot &Slot = m_aSlots[Index];
		const uint64_t Mask = uint64_t{1} << (Id % WORD_BITS);
		const bool Exists = (Slot.m_aOwners[Id / WORD_BITS] & Mask) != 0;
		SInput &Saved = pPage->m_aaInputs[Index % TICKS_PER_PAGE][Id % GROUP_SIZE];
		if(pReplacedTick)
			*pReplacedTick = Exists ? Saved.m_IntendedTick : -1;

		CNetObj_PlayerInput Data{};
		Data.m_Direction = Input.m_Direction;
		Data.m_TargetX = Input.m_TargetX;
		Data.m_TargetY = Input.m_TargetY;
		Data.m_Jump = Input.m_Jump;
		Data.m_Fire = Input.m_Fire;
		Data.m_Hook = Input.m_Hook;
		Data.m_WantedWeapon = Input.m_WantedWeapon;
		Data.m_NextWeapon = Input.m_NextWeapon;
		Data.m_PrevWeapon = Input.m_PrevWeapon;
		const bool Changed = !Exists || Saved.m_IntendedTick != Input.m_IntendedTick ||
				     QmInputActionsChanged(Data, Saved.m_Data) || Data.m_TargetX != Saved.m_Data.m_TargetX || Data.m_TargetY != Saved.m_Data.m_TargetY;
		if(pChanged)
			*pChanged = Changed;
		if(!Changed)
			return true;

		Saved = {Input.m_IntendedTick, Data};
		Group.m_Active |= 1u << (Id % GROUP_SIZE);
		// 乱序旧包覆盖某一位玩家时，仅撤销这位玩家在较新一圈的登记。
		if(Input.m_IntendedTick > Slot.m_NewestTick)
		{
			Slot.m_NewestTick = Input.m_IntendedTick;
			Slot.m_aNewestOwners = {};
		}
		if(Input.m_IntendedTick == Slot.m_NewestTick)
			Slot.m_aNewestOwners[Id / WORD_BITS] |= Mask;
		else
			Slot.m_aNewestOwners[Id / WORD_BITS] &= ~Mask;
		Slot.m_aOwners[Id / WORD_BITS] |= Mask;
		++m_Revision;
		return true;
	}

	void ResetClient(int Id)
	{
		if(Id < 0 || Id >= MAX_CLIENTS)
			return;
		auto &Group = m_aGroups[Id / GROUP_SIZE];
		const unsigned Bit = 1u << (Id % GROUP_SIZE);
		if(!(Group.m_Active & Bit))
			return;
		const uint64_t Keep = ~(uint64_t{1} << (Id % WORD_BITS));
		for(auto &Slot : m_aSlots)
		{
			Slot.m_aOwners[Id / WORD_BITS] &= Keep;
			Slot.m_aNewestOwners[Id / WORD_BITS] &= Keep;
		}
		Group.m_Active &= ~Bit;
		if(!Group.m_Active)
			Group = {};
		++m_Revision;
	}

	void Reset()
	{
		for(auto &Slot : m_aSlots)
			Slot = {};
		for(auto &Group : m_aGroups)
			Group = {};
		++m_Revision;
	}

	size_t ResidentBytes() const
	{
		size_t Bytes = 0;
		for(const auto &Group : m_aGroups)
			for(const auto &pPage : Group.m_apPages)
				if(pPage)
					Bytes += sizeof(SPage);
		return Bytes;
	}

	template<typename F>
	void ForEach(int Tick, F &&Visit) const
	{
		if(Tick < 0)
			return;
		const int Index = Tick % HISTORY_SIZE;
		const SSlot &Slot = m_aSlots[Index];
		if(Tick > Slot.m_NewestTick)
			return;
		const auto &aOwners = Tick == Slot.m_NewestTick ? Slot.m_aNewestOwners : Slot.m_aOwners;
		for(int Word = 0; Word < WORDS; ++Word)
			for(uint64_t Owners = aOwners[Word]; Owners; Owners &= Owners - 1)
			{
				const int Id = Word * WORD_BITS + std::countr_zero(Owners);
				const auto &Page = *m_aGroups[Id / GROUP_SIZE].m_apPages[Index / TICKS_PER_PAGE];
				const auto &Input = Page.m_aaInputs[Index % TICKS_PER_PAGE][Id % GROUP_SIZE];
				if(Input.m_IntendedTick == Tick)
					Visit(Id, Input.m_Data);
			}
	}
};

#endif
