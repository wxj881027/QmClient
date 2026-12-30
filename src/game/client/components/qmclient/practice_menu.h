#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_MENU_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_MENU_H

#include <engine/shared/localization.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

// 练习 / 快速练习菜单的内置条目。名称在渲染时用 Localize() 取译文；
// 命令按控制台语法执行，聊天指令统一走 "say /xxx"，与玩家手动输入走同一条路径。
namespace qm_practice_menu
{
	enum class ECategory : uint32_t
	{
		CORE = 0,
		MOVEMENT,
		WEAPONS,
		WORLD,
		FAST_PRACTICE,
		RECORDING,
	};

	enum class EToggle : uint32_t
	{
		NONE = 0,
		SOLO = 1u << 0,
		DEEP_FROZEN = 1u << 1,
		FAST_PRACTICE = 1u << 2,
		ALL_WEAPONS = 1u << 3,
		SHOTGUN = 1u << 4,
		GRENADE = 1u << 5,
		LASER = 1u << 6,
		JETPACK = 1u << 7,
		NINJA = 1u << 8,
		ENDLESS_HOOK = 1u << 9,
		LIVE_FROZEN = 1u << 10,
		ENDLESS_JUMP = 1u << 11,
		INVINCIBLE = 1u << 12,
	};

	using TToggleMask = uint32_t;

	struct SEntry
	{
		const char *m_pName = "";
		const char *m_pCommand = "";
		const char *m_pDescription = nullptr;
		// true = 仅快速练习可用；普通练习只显示 false 的通用条目。
		bool m_FastOnly = false;
		// 开关式条目的另一态：当前状态命中 m_Toggle 时显示主动作与命令。
		const char *m_pActiveName = nullptr;
		const char *m_pActiveCommand = nullptr;
		// 选项池与搜索里的合并名称，例如「进入/退出单人模式」；空则沿用 m_pName。
		const char *m_pPoolName = nullptr;
		TToggleMask m_Toggle = 0;
		ECategory m_Category = ECategory::CORE;
	};

	inline constexpr const char *CategoryName(ECategory Category)
	{
		switch(Category)
		{
		case ECategory::CORE: return Localizable("Practice");
		case ECategory::MOVEMENT: return Localizable("Movement & abilities");
		case ECategory::WEAPONS: return Localizable("Weapons");
		case ECategory::WORLD: return Localizable("World & teleport");
		case ECategory::FAST_PRACTICE: return Localizable("Fast practice");
		case ECategory::RECORDING: return Localizable("Recording");
		}
		return "";
	}

	inline constexpr SEntry Action(const char *pName, const char *pCommand, const char *pDescription = nullptr, bool FastOnly = false,
		ECategory Category = ECategory::CORE)
	{
		return SEntry{pName, pCommand, pDescription, FastOnly, nullptr, nullptr, nullptr, 0, Category};
	}

	inline constexpr SEntry Toggle(const char *pPoolName, const char *pName, const char *pCommand,
		const char *pActiveName, const char *pActiveCommand, EToggle ToggleState, const char *pDescription = nullptr, bool FastOnly = false,
		ECategory Category = ECategory::CORE)
	{
		return SEntry{pName, pCommand, pDescription, FastOnly, pActiveName, pActiveCommand, pPoolName, static_cast<TToggleMask>(ToggleState), Category};
	}

	// 选项下标即 qm_practice_menu_hidden 的隐藏位序。分类顺序同时决定 HUD、选项池与绑定行的排列。
	inline constexpr SEntry s_aOptions[] = {
		// 常用练习指令
		Action(Localizable("Rescue"), "say /r"),
		Action(Localizable("Back"), "say /back"),
		Action(Localizable("Rescue mode"), "say /rescuemode"),
		Toggle(Localizable("Enter/Exit solo mode"), Localizable("Enter solo mode"), "say /solo", Localizable("Exit solo mode"), "say /unsolo", EToggle::SOLO),
		Toggle(Localizable("Deep freeze/Unfreeze"), Localizable("Deep freeze"), "say /deep", Localizable("Undo deep freeze"), "say /undeep", EToggle::DEEP_FROZEN),
		Toggle(Localizable("Live freeze/Unfreeze"), Localizable("Live freeze"), "say /livefreeze", Localizable("Undo live freeze"), "say /unlivefreeze", EToggle::LIVE_FROZEN),
		Toggle(Localizable("Enable/Disable invincibility"), Localizable("Enable invincibility"), "say /invincible", Localizable("Disable invincibility"), "say /invincible 0", EToggle::INVINCIBLE, nullptr, false, ECategory::MOVEMENT),

		// 移动与能力
		Toggle(Localizable("Jetpack/Remove jetpack"), Localizable("Jetpack"), "say /jetpack", Localizable("Remove jetpack"), "say /unjetpack", EToggle::JETPACK, nullptr, false, ECategory::MOVEMENT),
		Toggle(Localizable("Endless hook/Remove endless hook"), Localizable("Enable endless hook"), "say /endless", Localizable("Remove endless hook"), "say /unendless", EToggle::ENDLESS_HOOK, nullptr, false, ECategory::MOVEMENT),
		Toggle(Localizable("Infinite jump/Remove infinite jump"), Localizable("Enable infinite jump"), "say /infjump", Localizable("Remove infinite jump"), "say /uninfjump", EToggle::ENDLESS_JUMP, nullptr, false, ECategory::MOVEMENT),
		Toggle(Localizable("Ninja/Remove ninja"), Localizable("Ninja"), "say /ninja", Localizable("Remove ninja"), "say /unninja", EToggle::NINJA, nullptr, false, ECategory::MOVEMENT),

		// 武器
		Toggle(Localizable("Get/Remove all weapons"), Localizable("Get all weapons"), "say /weapons", Localizable("Remove all weapons"), "say /unweapons", EToggle::ALL_WEAPONS, nullptr, false, ECategory::WEAPONS),
		Toggle(Localizable("Shotgun/Remove shotgun"), Localizable("Shotgun"), "say /shotgun", Localizable("Remove shotgun"), "say /unshotgun", EToggle::SHOTGUN, nullptr, false, ECategory::WEAPONS),
		Toggle(Localizable("Grenade/Remove grenade"), Localizable("Grenade"), "say /grenade", Localizable("Remove grenade"), "say /ungrenade", EToggle::GRENADE, nullptr, false, ECategory::WEAPONS),
		Toggle(Localizable("Laser/Remove laser"), Localizable("Laser"), "say /laser", Localizable("Remove laser"), "say /unlaser", EToggle::LASER, nullptr, false, ECategory::WEAPONS),

		// 世界与传送
		Action(Localizable("Teleport to cursor"), "say /tc", nullptr, false, ECategory::WORLD),
		Action(Localizable("Return to last teleport"), "say /lasttp", nullptr, false, ECategory::WORLD),
		Action(Localizable("Teleport to finish"), "say /tofinish", nullptr, true, ECategory::WORLD),
		Action(Localizable("Rewind practice world"), "practice_restart",
			Localizable("Restore the practice world to the state it had when fast practice was enabled. The recorded line is kept and a new segment is started."), true, ECategory::WORLD),
		Action(Localizable("Set practice respawn point"), "practice_set_checkpoint",
			Localizable("Store the current tee state (position, weapons, jumps and movement state) as the practice respawn point."), true, ECategory::WORLD),
		Action(Localizable("Return to respawn point"), "practice_restore_checkpoint",
			Localizable("Teleport back to the practice respawn point and restore the tee state saved there. Only the tee is restored; the world keeps running."), true, ECategory::WORLD),

		// 快速练习
		// 快速练习开关本身两边都需要：普通练习用来进入，快速练习用来退出。
		Toggle(Localizable("Enter/Exit fast practice"), Localizable("Enter fast practice"), "fast_practice_enter", Localizable("Exit fast practice"), "fast_practice_exit", EToggle::FAST_PRACTICE, nullptr, false, ECategory::FAST_PRACTICE),
		Action(Localizable("Toggle main-world ghost"), "toggle qm_fast_practice_show_main_world 0 1", nullptr, true, ECategory::FAST_PRACTICE),
		Action(Localizable("Toggle practice timer"), "toggle qm_fast_practice_timer 0 1", nullptr, true, ECategory::FAST_PRACTICE),

		// 录制与影子
		Action(Localizable("Start recording"), "practice_record_start",
			Localizable("Start recording the fast-practice line, or resume after a pause. Recording is always manual: nothing is recorded until this is pressed."), true, ECategory::RECORDING),
		Action(Localizable("Pause recording"), "practice_record_pause",
			Localizable("Pause recording without discarding what has been recorded so far. Resuming starts a new segment, so the paused stretch is not drawn as a straight line."), true, ECategory::RECORDING),
		Action(Localizable("Stop and save recording"), "practice_record_stop",
			Localizable("Stop recording and write the line to disk right away as a ghost group. The saved group can be replayed from the bind menu or the Ghost page."), true, ECategory::RECORDING),
		Action(Localizable("Save practice ghost"), "say /pg",
			Localizable("Save the line you just ran as a practice ghost group."), true, ECategory::RECORDING),
	};

	inline constexpr size_t NUM_OPTIONS = std::size(s_aOptions);
	static_assert(NUM_OPTIONS <= 31, "qm_practice_menu_hidden is stored in a signed 32-bit config integer");

	inline constexpr size_t NUM_PRACTICE_OPTIONS = [] {
		size_t Result = 0;
		for(const SEntry &Entry : s_aOptions)
		{
			if(!Entry.m_FastOnly)
				++Result;
		}
		return Result;
	}();

	inline constexpr bool IsToggleActive(TToggleMask StateMask, EToggle ToggleState)
	{
		return (StateMask & static_cast<TToggleMask>(ToggleState)) != 0;
	}

	inline constexpr bool IsEntryToggleActive(const SEntry &Entry, TToggleMask StateMask)
	{
		return Entry.m_pActiveName != nullptr && Entry.m_Toggle != 0 && (StateMask & Entry.m_Toggle) != 0;
	}

	inline constexpr const char *DisplayName(const SEntry &Entry, TToggleMask StateMask)
	{
		return IsEntryToggleActive(Entry, StateMask) ? Entry.m_pActiveName : Entry.m_pName;
	}

	inline constexpr const char *Command(const SEntry &Entry, TToggleMask StateMask)
	{
		if(IsEntryToggleActive(Entry, StateMask) && Entry.m_pActiveCommand != nullptr)
			return Entry.m_pActiveCommand;
		return Entry.m_pCommand;
	}

	inline constexpr const char *PoolName(const SEntry &Entry)
	{
		return Entry.m_pPoolName != nullptr ? Entry.m_pPoolName : Entry.m_pName;
	}

	// 普通练习的通用条目。快速练习是它的父集，额外包含 m_FastOnly 条目。
	inline constexpr auto s_aPracticeEntries = [] {
		std::array<SEntry, NUM_PRACTICE_OPTIONS> aEntries{};
		size_t Index = 0;
		for(const auto &Entry : s_aOptions)
			if(!Entry.m_FastOnly)
				aEntries[Index++] = Entry;
		return aEntries;
	}();

	// 全部条目（快速练习父集），控制页绑定行与普通练习菜单共用同一份表。
	inline constexpr auto s_aFastPracticeEntries = [] {
		std::array<SEntry, NUM_OPTIONS> aEntries{};
		for(size_t Index = 0; Index < NUM_OPTIONS; ++Index)
			aEntries[Index] = s_aOptions[Index];
		return aEntries;
	}();

	inline constexpr bool IsOptionHidden(unsigned Hidden, size_t OptionIndex)
	{
		return OptionIndex < NUM_OPTIONS && (Hidden & (1u << OptionIndex)) != 0;
	}

	inline constexpr bool IsOptionAvailable(size_t OptionIndex, bool FastPractice, unsigned Hidden)
	{
		if(OptionIndex >= NUM_OPTIONS)
			return false;
		const SEntry &Entry = s_aOptions[OptionIndex];
		return (!Entry.m_FastOnly || FastPractice) && !IsOptionHidden(Hidden, OptionIndex);
	}
} // namespace qm_practice_menu

#endif
