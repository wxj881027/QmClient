#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_EDITOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_EDITOR_H

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class IConsole;

namespace qm_bind_editor
{
	// 配置中的整条 bind（含键名、引号与转义）必须能被本地控制台完整读回。
	inline constexpr size_t MAX_CONFIG_LINE_BYTES = 16384;
	inline constexpr size_t INPUT_CAPACITY = MAX_CONFIG_LINE_BYTES * 2 + 1;

	struct SCommands
	{
		std::vector<std::string> m_vCommands;
		bool m_Complete = true;
	};

	struct SRegisteredCommand
	{
		std::string m_Name;
		std::string m_Parameters;
		std::string m_Help;
	};

	enum class ECommandCategory
	{
		ALL,
		MOVEMENT,
		CAMERA,
		DUMMY,
		WEAPON,
		CHAT,
		VOTING,
		MISCELLANEOUS,
		CONSOLE,
		NUM_CATEGORIES,
	};

	struct SCommandOption
	{
		std::string m_Label;
		SRegisteredCommand m_Command;
		bool m_Preset = false;
		ECommandCategory m_Category = ECommandCategory::CONSOLE;
	};

	struct SParameter
	{
		char m_Type;
		std::string m_Name;
		bool m_Optional;
	};

	std::vector<SRegisteredCommand> RegisteredCommands(IConsole &Console);
	std::vector<SCommandOption> CommandOptions(IConsole &Console);
	std::vector<size_t> FilterCommandOptions(const std::vector<SCommandOption> &vOptions, ECommandCategory Category, std::string_view Filter, const char *(*pLocalize)(const char *) = nullptr);
	std::vector<SParameter> ParseParameters(std::string_view Format);
	bool ComposeCommand(std::string_view Name, const std::vector<SParameter> &vParameters, const std::vector<std::optional<std::string>> &vArguments, std::string &Result);
	SCommands SplitCommands(std::string_view Text);
	std::string JoinCommands(const std::vector<std::string> &vCommands);
	std::string QuoteArgument(std::string_view Text);
	std::string BindCommand(std::string_view KeyName, std::string_view Command);
	std::string FormatStandardBindKeyName(int Key, int ModifierMask, const char *pFallbackRawName = nullptr);
	// 控制台可照抄的 bind 命令：键名用配置里的原始 token（不是展示名），命令为空时留占位符。
	std::string FormatBindCommandHint(std::string_view RawKeyName, std::string_view Command = {});
	std::string WheelConfigLine(std::string_view Name, std::string_view Command);
	bool FitsConfigLine(std::string_view KeyName, std::string_view Command);
	bool AppendCommand(std::string_view KeyName, std::string_view Existing, std::string_view Next, std::string &Result);
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_EDITOR_H
