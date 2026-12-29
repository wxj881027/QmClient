#include "bind_editor.h"

#include <base/system.h>

#include <engine/console.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_overview.h>

#include <algorithm>
#include <utility>

namespace qm_bind_editor
{
	namespace
	{
		bool IsWhitespace(const char Character)
		{
			return Character == ' ' || Character == '\t' || Character == '\r' || Character == '\n';
		}

		std::string NormalizeSegment(std::string Segment)
		{
			const auto First = Segment.find_first_not_of(" \t\r\n");
			if(First == std::string::npos)
				return {};
			Segment.erase(0, First);
			return Segment;
		}

		void AddSegment(std::string Segment, SCommands &Result)
		{
			Segment = NormalizeSegment(std::move(Segment));
			if(!Segment.empty())
				Result.m_vCommands.push_back(std::move(Segment));
		}

		ECommandCategory CategoryForKnownAction(const SKnownBindAction &Action)
		{
			// 控制页按动作语义分组；镜头相关动作虽然在控制页归入“其他”，
			// 在指令选择器里单独保留 Camera 分类，便于从常用动作中快速筛选。
			if(str_comp(Action.m_pCommand, "+fire") == 0)
				return ECommandCategory::WEAPON;
			if(str_comp(Action.m_pCommand, "+emote") == 0)
				return ECommandCategory::CHAT;
			if(str_comp(Action.m_pCommand, "say /pause") == 0 || str_comp(Action.m_pCommand, "kill") == 0)
				return ECommandCategory::MISCELLANEOUS;
			if(str_comp(Action.m_pCommand, "+showhookcoll") == 0 ||
				str_comp(Action.m_pCommand, "zoom+") == 0 ||
				str_comp(Action.m_pCommand, "zoom-") == 0 ||
				str_comp(Action.m_pCommand, "zoom") == 0 ||
				str_comp(Action.m_pCommand, "say /showothers") == 0 ||
				str_comp(Action.m_pCommand, "say /showall") == 0 ||
				str_comp(Action.m_pCommand, "toggle cl_dyncam 0 1") == 0 ||
				str_comp(Action.m_pCommand, "toggle cl_race_show_ghost 0 1") == 0 ||
				str_comp(Action.m_pCommand, "+spectate") == 0 ||
				str_comp(Action.m_pCommand, "spectate_next") == 0 ||
				str_comp(Action.m_pCommand, "spectate_previous") == 0 ||
				str_comp(Action.m_pCommand, "toggle cl_overlay_entities 0 100") == 0 ||
				str_comp(Action.m_pCommand, "toggle cl_showhud 0 1") == 0)
				return ECommandCategory::CAMERA;
			switch(Action.m_Group)
			{
			case EBindOptionGroup::MOVEMENT: return ECommandCategory::MOVEMENT;
			case EBindOptionGroup::WEAPON: return ECommandCategory::WEAPON;
			case EBindOptionGroup::VOTING: return ECommandCategory::VOTING;
			case EBindOptionGroup::CHAT: return ECommandCategory::CHAT;
			case EBindOptionGroup::DUMMY: return ECommandCategory::DUMMY;
			default: return ECommandCategory::MISCELLANEOUS;
			}
		}
	}

	std::vector<SRegisteredCommand> RegisteredCommands(IConsole &Console)
	{
		std::vector<SRegisteredCommand> vCommands;
		for(const auto *pInfo = Console.FirstCommandInfo(IConsole::CLIENT_ID_UNSPECIFIED, CFGFLAG_CLIENT);
			pInfo != nullptr;
			pInfo = Console.NextCommandInfo(pInfo, IConsole::CLIENT_ID_UNSPECIFIED, CFGFLAG_CLIENT))
		{
			// 远程控制台的临时命令不属于本地绑定目录；复制内容避免保留注册表指针。
			if(Console.GetCommandInfo(pInfo->Name(), CFGFLAG_CLIENT, false) == pInfo)
				vCommands.push_back({pInfo->Name(), pInfo->Params(), pInfo->Help()});
		}
		return vCommands;
	}

	std::vector<SCommandOption> CommandOptions(IConsole &Console)
	{
		std::vector<SCommandOption> vOptions;
		vOptions.push_back({Localizable("Custom command"), {}, true, ECommandCategory::ALL});
		for(const SKnownBindAction &Action : s_aKnownBindActions)
			vOptions.push_back({Action.m_pLabel, {Action.m_pCommand, {}, {}}, true, CategoryForKnownAction(Action)});
		for(auto &Command : RegisteredCommands(Console))
			vOptions.push_back({Command.m_Name, std::move(Command), false, ECommandCategory::CONSOLE});
		return vOptions;
	}

	std::vector<size_t> FilterCommandOptions(const std::vector<SCommandOption> &vOptions, const ECommandCategory Category, const std::string_view Filter, const char *(*pLocalize)(const char *))
	{
		std::vector<size_t> vFiltered;
		const std::string FilterText(Filter);
		const auto Localized = [pLocalize](const std::string &Text) {
			return pLocalize == nullptr ? Text.c_str() : pLocalize(Text.c_str());
		};
		for(size_t Index = 0; Index < vOptions.size(); ++Index)
		{
			const SCommandOption &Option = vOptions[Index];
			if(Category != ECommandCategory::ALL && Option.m_Category != ECommandCategory::ALL && Option.m_Category != Category)
				continue;
			if(Filter.empty() || str_utf8_find_nocase(Localized(Option.m_Label), FilterText.c_str()) ||
				str_utf8_find_nocase(Option.m_Command.m_Name.c_str(), FilterText.c_str()) ||
				str_utf8_find_nocase(Localized(Option.m_Command.m_Help), FilterText.c_str()))
				vFiltered.push_back(Index);
		}
		return vFiltered;
	}

	std::vector<SParameter> ParseParameters(const std::string_view Format)
	{
		std::vector<SParameter> vParameters;
		bool Optional = false;
		for(size_t Index = 0; Index < Format.size();)
		{
			const char Type = Format[Index++];
			if(IsWhitespace(Type))
				continue;
			if(Type == '?')
			{
				Optional = true;
				continue;
			}
			std::string Name(1, Type);
			if(Index < Format.size() && Format[Index] == '[')
			{
				const size_t End = Format.find(']', Index + 1);
				if(End == std::string_view::npos)
					break;
				Name = Format.substr(Index + 1, End - Index - 1);
				Index = End + 1;
			}
			vParameters.push_back({Type, std::move(Name), Optional});
		}
		return vParameters;
	}

	bool ComposeCommand(const std::string_view Name, const std::vector<SParameter> &vParameters, const std::vector<std::optional<std::string>> &vArguments, std::string &Result)
	{
		if(Name.empty() || Name.find_first_of(" \t\r\n;#\"\\") != std::string_view::npos || Name.find('\0') != std::string_view::npos || vParameters.size() != vArguments.size())
			return false;
		std::string Command(Name);
		bool Omitted = false;
		for(size_t Index = 0; Index < vParameters.size(); ++Index)
		{
			if(!vArguments[Index].has_value())
			{
				if(!vParameters[Index].m_Optional)
					return false;
				Omitted = true;
				continue;
			}
			const std::string &Argument = *vArguments[Index];
			if(Omitted || Argument.find_first_of("\r\n") != std::string::npos || Argument.find('\0') != std::string::npos)
				return false;
			Command.push_back(' ');
			Command += QuoteArgument(Argument);
		}
		Result = std::move(Command);
		return true;
	}

	SCommands SplitCommands(const std::string_view Text)
	{
		SCommands Result;
		std::string Segment;
		Segment.reserve(Text.size());
		bool InQuotes = false;
		bool EscapeNext = false;
		for(size_t Index = 0; Index < Text.size(); ++Index)
		{
			const char Character = Text[Index];
			if(EscapeNext)
			{
				Segment.push_back(Character);
				EscapeNext = false;
				continue;
			}
			if(Character == '\\' && Index + 1 < Text.size() && (Text[Index + 1] == '\\' || Text[Index + 1] == '"'))
			{
				Segment.push_back(Character);
				EscapeNext = true;
				continue;
			}
			if(Character == '"')
			{
				InQuotes = !InQuotes;
				Segment.push_back(Character);
				continue;
			}
			if(!InQuotes && Character == ';')
			{
				AddSegment(std::move(Segment), Result);
				Segment.clear();
				continue;
			}
			if(!InQuotes && Character == '#' && (Segment.empty() || std::all_of(Segment.begin(), Segment.end(), IsWhitespace)))
			{
				// 控制台注释从当前命令边界开始生效，后续内容不会成为绑定动作。
				break;
			}
			if(!InQuotes && Character == '#' && !Segment.empty())
			{
				// 行内注释结束当前动作；保留动作本身的内容。
				AddSegment(std::move(Segment), Result);
				break;
			}
			Segment.push_back(Character);
		}

		if(InQuotes)
		{
			Result.m_Complete = false;
			return Result;
		}
		AddSegment(std::move(Segment), Result);
		return Result;
	}

	std::string JoinCommands(const std::vector<std::string> &vCommands)
	{
		std::string Result;
		for(const std::string &Command : vCommands)
		{
			if(Command.empty())
				continue;
			if(!Result.empty())
				Result += "; ";
			Result += Command;
		}
		return Result;
	}

	// 引号参数里的 " 和 \ 都成对转义：控制台命令行切分（ExecuteLineStroked /
	// LineIsValid）按 \\ 与 \" 整体跳过，ParseArguments 再还原成单个字符。
	// 少了任何一侧，值里的反斜杠就会让切分误判引号闭合，把引号内的 ; 当命令分隔符。
	std::string QuoteArgument(const std::string_view Text)
	{
		std::string Result;
		Result.reserve(Text.size() + 2);
		Result.push_back('"');
		for(const char Character : Text)
		{
			if(Character == '"' || Character == '\\')
				Result.push_back('\\');
			Result.push_back(Character);
		}
		Result.push_back('"');
		return Result;
	}

	std::string BindCommand(const std::string_view KeyName, const std::string_view Command)
	{
		std::string Result = "bind ";
		Result.append(KeyName);
		Result.push_back(' ');
		Result += QuoteArgument(Command);
		return Result;
	}

	std::string FormatStandardBindKeyName(int Key, int ModifierMask, const char *pFallbackRawName)
	{
		std::string Result;
		if((ModifierMask & (1 << KeyModifier::CTRL)) != 0)
			Result += "Ctrl+";
		if((ModifierMask & (1 << KeyModifier::ALT)) != 0)
			Result += "Alt+";
		if((ModifierMask & (1 << KeyModifier::SHIFT)) != 0)
			Result += "Shift+";
		if((ModifierMask & (1 << KeyModifier::GUI)) != 0)
		{
#if defined(CONF_PLATFORM_MACOS) || defined(CONF_PLATFORM_IOS)
			Result += "Cmd+";
#elif defined(CONF_FAMILY_WINDOWS)
			Result += "Win+";
#else
			Result += "Super+";
#endif
		}

		if(Key >= KEY_A && Key <= KEY_Z)
		{
			Result.push_back(static_cast<char>('A' + (Key - KEY_A)));
			return Result;
		}
		if(Key >= KEY_1 && Key <= KEY_9)
		{
			Result.push_back(static_cast<char>('1' + (Key - KEY_1)));
			return Result;
		}
		if(Key == KEY_0)
		{
			Result.push_back('0');
			return Result;
		}
		if(Key >= KEY_F1 && Key <= KEY_F12)
		{
			Result += "F" + std::to_string(Key - KEY_F1 + 1);
			return Result;
		}
		if(Key >= KEY_F13 && Key <= KEY_F24)
		{
			Result += "F" + std::to_string(Key - KEY_F13 + 13);
			return Result;
		}
		if(Key >= KEY_KP_1 && Key <= KEY_KP_9)
		{
			Result += "Num " + std::to_string(Key - KEY_KP_1 + 1);
			return Result;
		}
		if(Key == KEY_KP_0)
		{
			Result += "Num 0";
			return Result;
		}
		if(Key >= KEY_MOUSE_1 && Key <= KEY_MOUSE_9)
		{
			Result += "Mouse " + std::to_string(Key - KEY_MOUSE_1 + 1);
			return Result;
		}

		const char *pKeyLabel = nullptr;
		switch(Key)
		{
		case KEY_RETURN: pKeyLabel = "Enter"; break;
		case KEY_ESCAPE: pKeyLabel = "Esc"; break;
		case KEY_BACKSPACE: pKeyLabel = "Backspace"; break;
		case KEY_TAB: pKeyLabel = "Tab"; break;
		case KEY_SPACE: pKeyLabel = "Space"; break;
		case KEY_MINUS: pKeyLabel = "-"; break;
		case KEY_EQUALS: pKeyLabel = "="; break;
		case KEY_LEFTBRACKET: pKeyLabel = "["; break;
		case KEY_RIGHTBRACKET: pKeyLabel = "]"; break;
		case KEY_BACKSLASH: pKeyLabel = "\\"; break;
		case KEY_SEMICOLON: pKeyLabel = ";"; break;
		case KEY_APOSTROPHE: pKeyLabel = "'"; break;
		case KEY_GRAVE: pKeyLabel = "`"; break;
		case KEY_COMMA: pKeyLabel = ","; break;
		case KEY_PERIOD: pKeyLabel = "."; break;
		case KEY_SLASH: pKeyLabel = "/"; break;
		case KEY_CAPSLOCK: pKeyLabel = "Caps"; break;
		case KEY_PRINTSCREEN: pKeyLabel = "PrtSc"; break;
		case KEY_SCROLLLOCK: pKeyLabel = "ScrLk"; break;
		case KEY_PAUSE: pKeyLabel = "Pause"; break;
		case KEY_INSERT: pKeyLabel = "Insert"; break;
		case KEY_HOME: pKeyLabel = "Home"; break;
		case KEY_PAGEUP: pKeyLabel = "Page Up"; break;
		case KEY_DELETE: pKeyLabel = "Delete"; break;
		case KEY_END: pKeyLabel = "End"; break;
		case KEY_PAGEDOWN: pKeyLabel = "Page Down"; break;
		case KEY_RIGHT: pKeyLabel = "Right"; break;
		case KEY_LEFT: pKeyLabel = "Left"; break;
		case KEY_DOWN: pKeyLabel = "Down"; break;
		case KEY_UP: pKeyLabel = "Up"; break;
		case KEY_NUMLOCKCLEAR: pKeyLabel = "NumLock"; break;
		case KEY_KP_DIVIDE: pKeyLabel = "Num /"; break;
		case KEY_KP_MULTIPLY: pKeyLabel = "Num *"; break;
		case KEY_KP_MINUS: pKeyLabel = "Num -"; break;
		case KEY_KP_PLUS: pKeyLabel = "Num +"; break;
		case KEY_KP_ENTER: pKeyLabel = "Num Enter"; break;
		case KEY_KP_PERIOD: pKeyLabel = "Num ."; break;
		case KEY_LCTRL: pKeyLabel = "LCtrl"; break;
		case KEY_LSHIFT: pKeyLabel = "LShift"; break;
		case KEY_LALT: pKeyLabel = "LAlt"; break;
		case KEY_LGUI: pKeyLabel = "LWin"; break;
		case KEY_RCTRL: pKeyLabel = "RCtrl"; break;
		case KEY_RSHIFT: pKeyLabel = "RShift"; break;
		case KEY_RALT: pKeyLabel = "RAlt"; break;
		case KEY_RGUI: pKeyLabel = "RWin"; break;
		case KEY_MENU: pKeyLabel = "Menu"; break;
		case KEY_MOUSE_WHEEL_UP: pKeyLabel = "Wheel Up"; break;
		case KEY_MOUSE_WHEEL_DOWN: pKeyLabel = "Wheel Down"; break;
		case KEY_MOUSE_WHEEL_LEFT: pKeyLabel = "Wheel Left"; break;
		case KEY_MOUSE_WHEEL_RIGHT: pKeyLabel = "Wheel Right"; break;
		default: break;
		}
		if(pKeyLabel != nullptr)
		{
			Result += pKeyLabel;
			return Result;
		}
		if(pFallbackRawName != nullptr && pFallbackRawName[0] != '\0')
		{
			const std::string_view RawView(pFallbackRawName);
			const size_t PlusPos = RawView.rfind('+');
			std::string Fallback(PlusPos != std::string_view::npos ? RawView.substr(PlusPos + 1) : RawView);
			if(!Fallback.empty() && Fallback[0] >= 'a' && Fallback[0] <= 'z')
				Fallback[0] = static_cast<char>(Fallback[0] - 'a' + 'A');
			Result += Fallback;
			return Result;
		}
		Result += "Key";
		return Result;
	}

	std::string FormatBindCommandHint(const std::string_view RawKeyName, const std::string_view Command)
	{
		// 与控制台 `binds` 输出走同一序列化入口（CBinds::GetKeyBindCommand → FormatBindLine），
		// 引号、转义与键名写法与真实 bind 命令一致，可直接照抄。
		if(!Command.empty())
		{
			const auto Line = CBinds::FormatBindLine(RawKeyName, Command, std::string::npos);
			if(Line)
				return *Line;
		}
		std::string Result = "bind ";
		Result.append(RawKeyName);
		Result += " <command>";
		return Result;
	}

	std::string WheelConfigLine(std::string_view Name, std::string_view Command)
	{
		return "add_bindwheel " + QuoteArgument(Name) + " " + QuoteArgument(Command);
	}

	bool FitsConfigLine(const std::string_view KeyName, const std::string_view Command)
	{
		if(KeyName.empty() || Command.find('\0') != std::string_view::npos)
			return false;
		for(const char Character : Command)
		{
			if(Character == '\n' || Character == '\r')
				return false;
		}
		return BindCommand(KeyName, Command).size() <= MAX_CONFIG_LINE_BYTES;
	}

	bool AppendCommand(const std::string_view KeyName, const std::string_view Existing, const std::string_view Next, std::string &Result)
	{
		const SCommands Current = SplitCommands(Existing);
		const SCommands Added = SplitCommands(Next);
		if(!Current.m_Complete || !Added.m_Complete || Added.m_vCommands.empty())
			return false;

		std::vector<std::string> vCommands = Current.m_vCommands;
		vCommands.insert(vCommands.end(), Added.m_vCommands.begin(), Added.m_vCommands.end());
		const std::string Combined = JoinCommands(vCommands);
		if(!FitsConfigLine(KeyName, Combined))
			return false;
		Result = Combined;
		return true;
	}
}
