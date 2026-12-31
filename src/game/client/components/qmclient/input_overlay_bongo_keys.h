#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_KEYS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_OVERLAY_BONGO_KEYS_H

#include "input_overlay_bongo.h"

#include <game/client/components/binds.h>
#include <game/client/components/binds_deepfly_mode.h>

#include <functional>

namespace QmInputOverlay::Bongo
{
	inline TKeys BoundKeys(const CBindStorage &Binds)
	{
		// 优先为每个操作留一个键。改绑到键盘的钩子和开火也要有落点。
		struct SAction
		{
			const char *m_pCommand;
			int m_Slot;
		};
		static constexpr SAction s_aActions[] = {
			{"+left", KEY_A}, {"+right", KEY_D}, {"+jump", KEY_SPACE},
			{"+hook", KEY_E}, {"+fire", KEY_F},
			{"+weapon1", KEY_1}, {"+weapon2", KEY_2}, {"+weapon3", KEY_3},
			{"+weapon4", KEY_4}, {"+weapon5", KEY_5},
			{"+showhookcoll", KEY_S}, {"+prevweapon", KEY_Z}, {"+nextweapon", KEY_X}};
		std::array<int, std::size(s_aActions)> aPrimary{};
		std::array<bool, KEY_MOUSE_1> aGameplay{};
		std::array<bool, KEY_MOUSE_1> aBound{};
		// 先看单键，再看带修饰键的绑定。同一个物理键只占一个键帽。
		for(int Modifiers = KeyModifier::NONE; Modifiers < KeyModifier::COMBINATION_COUNT; ++Modifiers)
		{
			for(int Key = KEY_A; Key < KEY_MOUSE_1; ++Key)
			{
				const char *pBind = Binds.Get(Key, Modifiers);
				if(!pBind[0])
					continue;
				aBound[Key] = true;
				ForEachTopLevelBindCommand(pBind, [&](const char *pCommand) {
					for(size_t i = 0; i < aPrimary.size(); ++i)
					{
						if(str_comp_nocase(pCommand, s_aActions[i].m_pCommand) != 0)
							continue;
						aGameplay[Key] = true;
						if(aPrimary[i] == KEY_UNKNOWN || (Modifiers == KeyModifier::NONE && Key == s_aActions[i].m_Slot))
							aPrimary[i] = Key;
						break;
					}
				});
			}
		}

		TKeys aKeys{};
		std::array<bool, KEY_MOUSE_1> aTaken{};
		auto Place = [&](int Key, int Preferred) {
			if(Key == KEY_UNKNOWN || aTaken[Key])
				return;
			const int *const pEnd = DEFAULT_KEYS.data() + DEFAULT_KEYS.size();
			const int *const pSlot = std::find(DEFAULT_KEYS.data(), pEnd, Preferred);
			if(pSlot != pEnd && aKeys[pSlot - DEFAULT_KEYS.data()] == KEY_UNKNOWN)
			{
				aKeys[pSlot - DEFAULT_KEYS.data()] = Key;
				aTaken[Key] = true;
			}
		};
		for(size_t i = 0; i < aPrimary.size(); ++i)
			Place(aPrimary[i], s_aActions[i].m_Slot);
		// 默认键尽量保留原位，再用剩余空间接纳其他绑定。未绑定的空位不参与输入。
		for(const auto &aCandidates : {std::cref(aGameplay), std::cref(aBound)})
		{
			for(int Key : DEFAULT_KEYS)
				if(aCandidates.get()[Key])
					Place(Key, Key);
			int *pSlot = aKeys.data();
			int *const pEnd = pSlot + aKeys.size();
			for(int Key = KEY_A; Key < KEY_MOUSE_1; ++Key)
			{
				if(!aCandidates.get()[Key] || aTaken[Key])
					continue;
				pSlot = std::find(pSlot, pEnd, KEY_UNKNOWN);
				if(pSlot == pEnd)
					return aKeys;
				*pSlot++ = Key;
				aTaken[Key] = true;
			}
		}
		return aKeys;
	}

	inline bool CKeyboard::Update(const CBindStorage &Binds, bool Automatic)
	{
		const auto Revision = Automatic ? std::optional<uint64_t>(Binds.Revision()) : std::nullopt;
		if(m_Revision == Revision)
			return false;
		m_Revision = Revision;
		const auto aKeys = Automatic ? BoundKeys(Binds) : DEFAULT_KEYS;
		if(aKeys == m_aKeys)
			return false;
		m_aKeys = aKeys;
		return true;
	}
}

#endif
