#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_OVERVIEW_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_OVERVIEW_H

#include <base/str.h>

#include <engine/shared/localization.h>

#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/components/qmclient/bind_menu.h>
#include <game/client/components/qmclient/practice_menu.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <vector>

// 绑定分组枚举与已知动作表是控制页绑定列表和 Bind 一览卡共用的单一事实源，
// 两处不得各自维护一份命令清单，避免新增动作时表间漂移。
enum class EBindOptionGroup
{
	MOVEMENT,
	WEAPON,
	VOTING,
	CHAT,
	DUMMY,
	MISCELLANEOUS,
	FAST_PRACTICE,
	BIND_MENU,
	QM_MODES,
	COMMON,
	// 已知动作表未命中的命令：控制页显示为自定义绑定，Bind 一览卡显示为“其他”分组。
	CUSTOM,
	NUM,
};

// 分组到控制页卡片稳定 ID 的单一映射：控制页、Bind 一览和搜索索引共用。
inline constexpr const char *s_apBindGroupCardStableIds[(int)EBindOptionGroup::NUM] = {
	"deck:controls-movement",
	"deck:controls-weapon",
	"deck:controls-voting",
	"deck:controls-chat",
	"deck:controls-dummy",
	"deck:controls-miscellaneous",
	"deck:controls-fast-practice",
	"deck:controls-bind-menu",
	"deck:controls-qm-modes",
	"qm:key_binds",
	"deck:controls-custom",
};

struct SKnownBindAction
{
	EBindOptionGroup m_Group;
	const char *m_pLabel;
	const char *m_pCommand;
	// 悬浮 Tips 的详细说明（Localize key）。nullptr = 沿用默认"只显示命令串"。
	// 需要解释语义的动作（例如只在特定模式下生效的命令）必须写清楚，
	// 否则控制页只有一行命令，用户不知道这个按键什么时候能用。
	const char *m_pDescription = nullptr;
	const char *m_pLabelContext = nullptr;
};

inline constexpr SKnownBindAction s_aStandardBindActions[] = {
	{EBindOptionGroup::MOVEMENT, Localizable("Move left"), "+left"},
	{EBindOptionGroup::MOVEMENT, Localizable("Move right"), "+right"},
	{EBindOptionGroup::MOVEMENT, Localizable("Jump"), "+jump"},
	{EBindOptionGroup::MOVEMENT, Localizable("Fire"), "+fire"},
	{EBindOptionGroup::MOVEMENT, Localizable("Hook"), "+hook"},
	{EBindOptionGroup::MOVEMENT, Localizable("Hook collisions"), "+showhookcoll"},
	{EBindOptionGroup::MOVEMENT, Localizable("Pause"), "say /pause"},
	{EBindOptionGroup::MOVEMENT, Localizable("Spectate"), "say /spec"},
	{EBindOptionGroup::MOVEMENT, Localizable("Kill"), "kill"},
	{EBindOptionGroup::MOVEMENT, Localizable("Zoom in"), "zoom+"},
	{EBindOptionGroup::MOVEMENT, Localizable("Zoom out"), "zoom-"},
	{EBindOptionGroup::MOVEMENT, Localizable("Default zoom"), "zoom"},
	{EBindOptionGroup::MOVEMENT, Localizable("Show others"), "say /showothers"},
	{EBindOptionGroup::MOVEMENT, Localizable("Show all"), "say /showall"},
	{EBindOptionGroup::MOVEMENT, Localizable("Toggle dyncam"), "toggle cl_dyncam 0 1"},
	{EBindOptionGroup::MOVEMENT, Localizable("Toggle ghost"), "toggle cl_race_show_ghost 0 1"},
	{EBindOptionGroup::WEAPON, Localizable("Hammer"), "+weapon1"},
	{EBindOptionGroup::WEAPON, Localizable("Pistol"), "+weapon2"},
	{EBindOptionGroup::WEAPON, Localizable("Shotgun"), "+weapon3"},
	{EBindOptionGroup::WEAPON, Localizable("Grenade"), "+weapon4"},
	{EBindOptionGroup::WEAPON, Localizable("Laser"), "+weapon5"},
	{EBindOptionGroup::WEAPON, Localizable("Weapon trajectory"), "+showweapontrajectory"},
	{EBindOptionGroup::WEAPON, Localizable("Next weapon"), "+nextweapon"},
	{EBindOptionGroup::WEAPON, Localizable("Prev. weapon"), "+prevweapon"},
	{EBindOptionGroup::VOTING, Localizable("Vote yes"), "vote yes"},
	{EBindOptionGroup::VOTING, Localizable("Vote no"), "vote no"},
	{EBindOptionGroup::CHAT, Localizable("Chat"), "+show_chat; chat all"},
	{EBindOptionGroup::CHAT, Localizable("Team chat"), "+show_chat; chat team"},
	{EBindOptionGroup::CHAT, Localizable("Converse"), "+show_chat; chat all /c "},
	{EBindOptionGroup::CHAT, Localizable("Chat command"), "+show_chat; chat all /"},
	{EBindOptionGroup::CHAT, Localizable("Show chat"), "+show_chat"},
	{EBindOptionGroup::CHAT, Localizable("Repeat message"), "+qm_repeat"},
	{EBindOptionGroup::CHAT, Localizable("Voice chat"), "+qm_voice_ptt"},
	{EBindOptionGroup::DUMMY, Localizable("Toggle dummy"), "toggle cl_dummy 0 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy jump"), "+toggle_restore cl_dummy_jump 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy fire"), "+toggle_restore cl_dummy_fire 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy hook"), "+toggle_restore cl_dummy_hook 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy copy"), "toggle cl_dummy_copy_moves 0 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy hammer fly"), "toggle cl_dummy_hammer 0 1"},
	{EBindOptionGroup::DUMMY, Localizable("Dummy Control"), "toggle cl_dummy_control 1 0"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Teleport to cursor"), "tp_to_cursor"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Teleport dummy to cursor"), "tp_dummy_to_cursor"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Emoticon"), "+emote"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Launch emote key"), "toggle_emote_launcher"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Singing"), "+qm_sing"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Spectate mode"), "+spectate"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Spectate teleport"), "qm_spec_teleport"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Spectate next"), "spectate_next"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Spectate previous"), "spectate_previous"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Active disconnect"), "qm_timeout_disconnect"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Console"), "toggle_local_console"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Remote console"), "toggle_remote_console"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Screenshot"), "screenshot"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Scoreboard"), "+scoreboard"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Scoreboard cursor"), "toggle_scoreboard_cursor"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Statboard"), "+statboard"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Pie menu"), "+pie_menu"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Lock team"), "say /lock"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Show entities"), "toggle cl_overlay_entities 0 100"},
	{EBindOptionGroup::MISCELLANEOUS, Localizable("Show HUD"), "toggle cl_showhud 0 1"},
	{EBindOptionGroup::BIND_MENU, Localizable("Identity"), qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::IDENTITY)},
	{EBindOptionGroup::BIND_MENU, Localizable("Chat"), qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::CHAT)},
	{EBindOptionGroup::BIND_MENU, Localizable("Assets"), qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::ASSETS)},
	{EBindOptionGroup::BIND_MENU, Localizable("Custom"), qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::CUSTOM)},
	{EBindOptionGroup::QM_MODES, Localizable("Solo split toggle key"), "qm_solo_split"},
	{EBindOptionGroup::QM_MODES, Localizable("Solo split enter key"), "qm_solo_split_enter"},
	{EBindOptionGroup::QM_MODES, Localizable("Solo split leave key"), "qm_solo_split_leave"},
	{EBindOptionGroup::QM_MODES, Localizable("Zen mode key"), "toggle qm_focus_mode 0 1"},
	{EBindOptionGroup::QM_MODES, Localizable("Gores mode key"), "toggle qm_gores 0 1"},
	{EBindOptionGroup::QM_MODES, Localizable("Toggle: Self-kill protection", "Self-kill protection"), "qm_self_kill_toggle", nullptr, "Self-kill protection"},
	{EBindOptionGroup::QM_MODES, Localizable("Protection on key"), "qm_self_kill_on"},
	{EBindOptionGroup::QM_MODES, Localizable("Protection off key"), "qm_self_kill_off"},
	{EBindOptionGroup::QM_MODES, Localizable("Toggle ghost key"), "toggle qm_show_others_ghosts 0 1"},
	{EBindOptionGroup::QM_MODES, Localizable("Draw where mouse is"), "+bg_draw"},
};

namespace qm_bind_overview
{
	inline constexpr const char *PRESET_HDF_MODE = "echo HDF mode; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook";
	inline constexpr const char *PRESET_DF_MODE = "echo DF mode; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook";
	inline constexpr const char *PRESET_AIM_45 = "echo You are using 45-degree aim; +toggle cl_mouse_max_distance 2 400; +toggle_restore inp_mousesens 1";
} // namespace qm_bind_overview

inline constexpr SKnownBindAction s_aCommonBindActions[] = {
	{EBindOptionGroup::COMMON, Localizable("HDF"), qm_bind_overview::PRESET_HDF_MODE},
	{EBindOptionGroup::COMMON, Localizable("DF"), qm_bind_overview::PRESET_DF_MODE},
	{EBindOptionGroup::COMMON, Localizable("45° Aim"), qm_bind_overview::PRESET_AIM_45},
	{EBindOptionGroup::COMMON, Localizable("Gap aim rescue"), "+toggle_restore inp_mousesens 1"},
	{EBindOptionGroup::COMMON, Localizable("Left jump"), "+left; +jump"},
	{EBindOptionGroup::COMMON, Localizable("Right jump"), "+right; +jump"},
};

inline constexpr size_t FAST_PRACTICE_BIND_ACTION_COUNT = [] {
	size_t Result = 1;
	for(const auto &Entry : qm_practice_menu::s_aFastPracticeEntries)
		Result += Entry.m_pActiveName != nullptr ? 2 : 1;
	return Result;
}();

inline constexpr auto s_aFastPracticeBindActions = [] {
	std::array<SKnownBindAction, FAST_PRACTICE_BIND_ACTION_COUNT> aActions{};
	aActions[0] = {EBindOptionGroup::FAST_PRACTICE, Localizable("Practice menu"), qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE),
		Localizable("Hold to open the practice menu. Fast practice is a superset of the common practice entries.")};
	size_t Index = 1;
	for(const auto &Entry : qm_practice_menu::s_aFastPracticeEntries)
	{
		aActions[Index++] = {EBindOptionGroup::FAST_PRACTICE, Entry.m_pName, Entry.m_pCommand, Entry.m_pDescription};
		if(Entry.m_pActiveName != nullptr)
			aActions[Index++] = {EBindOptionGroup::FAST_PRACTICE, Entry.m_pActiveName, Entry.m_pActiveCommand, Entry.m_pDescription};
	}
	return aActions;
}();

inline constexpr auto s_aKnownBindActions = [] {
	std::array<SKnownBindAction, std::size(s_aStandardBindActions) + s_aFastPracticeBindActions.size() + std::size(s_aCommonBindActions)> aActions{};
	// MSVC 的 std::array 迭代器不是裸指针，不能写成 auto *const。
	// NOLINTNEXTLINE(readability-qualified-auto)
	const auto PracticeStart = std::copy(std::begin(s_aStandardBindActions), std::end(s_aStandardBindActions), aActions.begin());
	// NOLINTNEXTLINE(readability-qualified-auto)
	const auto CommonStart = std::copy(s_aFastPracticeBindActions.begin(), s_aFastPracticeBindActions.end(), PracticeStart);
	std::copy(std::begin(s_aCommonBindActions), std::end(s_aCommonBindActions), CommonStart);
	return aActions;
}();

namespace qm_bind_overview
{
	// 只对常用组合做等价匹配。控制台的引号、转义、注释由绑定编辑器解析，
	// 不拆嵌套脚本，也不把含有额外操作的组合拆到多个动作下。
	inline std::vector<std::string> CommonBindCommands(const char *pCommand)
	{
		const auto Parsed = qm_bind_editor::SplitCommands(pCommand);
		if(!Parsed.m_Complete)
			return {};
		std::vector<std::string> vCommands;
		for(const std::string &Part : Parsed.m_vCommands)
		{
			const auto IsCommand = [&](const char *pName) {
				const char *pRest = str_startswith_nocase(Part.c_str(), pName);
				return pRest && (!*pRest || str_isspace(*pRest));
			};
			if(IsCommand("echo") || IsCommand("emote") || IsCommand("emote_cycle") || IsCommand("+emote"))
				continue;
			if(vCommands.size() == 2)
				return {};

			std::string &Command = vCommands.emplace_back();
			bool Space = false;
			for(char Ch : Part)
			{
				if(str_isspace(Ch))
				{
					Space = !Command.empty();
					continue;
				}
				if(Space)
					Command += ' ';
				Space = false;
				Command += str_uppercase(Ch);
			}
			// 45° 瞄准的恢复距离随玩家本地 cl_mouse_max_distance 变化，匹配时忽略具体正整数。
			constexpr const char *pMaxDistPrefix = "+TOGGLE CL_MOUSE_MAX_DISTANCE 2 ";
			if(str_startswith(Command.c_str(), pMaxDistPrefix))
			{
				const char *pDigits = Command.c_str() + str_length(pMaxDistPrefix);
				bool AllDigits = *pDigits != '\0';
				for(const char *p = pDigits; *p; ++p)
				{
					if(*p < '0' || *p > '9')
					{
						AllDigits = false;
						break;
					}
				}
				if(AllDigits)
					Command = "+TOGGLE CL_MOUSE_MAX_DISTANCE 2 *";
			}
		}
		std::sort(vCommands.begin(), vCommands.end());
		return vCommands;
	}

	inline std::string FormatEchoArgument(const char *pText)
	{
		if(!pText || !pText[0])
			return {};
		bool NeedsQuotes = false;
		for(const char *p = pText; *p; ++p)
		{
			if(*p == ';' || *p == '"' || *p == '\\')
			{
				NeedsQuotes = true;
				break;
			}
		}
		if(!NeedsQuotes)
			return pText;
		std::string Quoted;
		Quoted.reserve(str_length(pText) + 4);
		Quoted += '"';
		for(const char *p = pText; *p; ++p)
		{
			if(*p == '"' || *p == '\\')
				Quoted += '\\';
			Quoted += *p;
		}
		Quoted += '"';
		return Quoted;
	}

	// 将内置预设命令中的 echo 文案替换为本地化文本，并将 45° 瞄准的恢复距离替换为用户实际配置。
	inline std::string FormatPresetBindCommand(const char *pCommand, int MouseMaxDistance, const char *pLocalizedEcho)
	{
		if(!pCommand)
			return {};
		if(str_comp(pCommand, PRESET_HDF_MODE) == 0)
			return "echo " + FormatEchoArgument(pLocalizedEcho && pLocalizedEcho[0] ? pLocalizedEcho : "HDF mode") + "; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook";
		if(str_comp(pCommand, PRESET_DF_MODE) == 0)
			return "echo " + FormatEchoArgument(pLocalizedEcho && pLocalizedEcho[0] ? pLocalizedEcho : "DF mode") + "; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook";
		if(str_comp(pCommand, PRESET_AIM_45) == 0)
		{
			const int Distance = MouseMaxDistance > 2 ? MouseMaxDistance : 400;
			return "echo " + FormatEchoArgument(pLocalizedEcho && pLocalizedEcho[0] ? pLocalizedEcho : "You are using 45-degree aim") + "; +toggle cl_mouse_max_distance 2 " + std::to_string(Distance) + "; +toggle_restore inp_mousesens 1";
		}
		return pCommand;
	}

	inline const SKnownBindAction *FindKnownAction(const char *pCommand)
	{
		for(const auto &Action : s_aKnownBindActions)
			if(str_comp(pCommand, Action.m_pCommand) == 0)
				return &Action;

		static const auto s_aCommands = [] {
			std::array<std::vector<std::string>, std::size(s_aCommonBindActions)> aCommands;
			for(size_t i = 0; i < aCommands.size(); ++i)
				aCommands[i] = CommonBindCommands(s_aCommonBindActions[i].m_pCommand);
			return aCommands;
		}();
		const auto vCommands = CommonBindCommands(pCommand);
		if(vCommands.empty())
			return nullptr;
		for(size_t i = 0; i < s_aCommands.size(); ++i)
			if(s_aCommands[i] == vCommands)
				return &s_aKnownBindActions[s_aKnownBindActions.size() - s_aCommands.size() + i];
		return nullptr;
	}

	inline EBindOptionGroup GroupForCommand(const char *pCommand)
	{
		const auto *pAction = FindKnownAction(pCommand);
		return pAction ? pAction->m_Group : EBindOptionGroup::CUSTOM;
	}

	struct SBindOverviewEntry
	{
		const char *m_pKey;
		const char *m_pCommand;
	};

	// 复制到剪贴板的文本格式：每行 "key = command"，按传入顺序输出，空列表产生空文本。
	inline std::string Serialize(const std::vector<SBindOverviewEntry> &vEntries)
	{
		std::string Text;
		for(const SBindOverviewEntry &Entry : vEntries)
		{
			Text += Entry.m_pKey;
			Text += " = ";
			Text += Entry.m_pCommand;
			Text += '\n';
		}
		return Text;
	}
} // namespace qm_bind_overview

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_OVERVIEW_H
