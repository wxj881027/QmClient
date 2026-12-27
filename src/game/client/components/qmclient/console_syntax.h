#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_SYNTAX_H

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace QmConsoleSyntax
{
	enum class EDomain
	{
		LOCAL,
		REMOTE,
	};

	enum class ESource
	{
		NONE,
		COMMAND,
		KEY,
		SETTING,
		LITERAL,
		CFG_FILE,
		MAP,
		TUNE,
	};

	enum class EConfig
	{
		NONE,
		INT,
		COLOR,
		STRING,
	};

	struct SConfig
	{
		EConfig m_Type = EConfig::NONE;
		int m_Min = 0;
		int m_Max = 0;
	};

	struct SCommand
	{
		std::string m_Name;
		std::string m_Params;
		std::string m_Help;
		SConfig m_Config;
	};

	struct SSources
	{
		std::function<std::optional<SCommand>(EDomain, std::string_view)> m_FindCommand;
		std::function<SConfig(EDomain, std::string_view)> m_FindConfig;
		std::function<bool(std::string_view)> m_IsValidKey;
		std::function<void(EDomain, ESource, std::vector<std::string> &)> m_List;
		bool m_RemoteReady = false;
		int m_MaxClients = 128;
	};

	struct SRange
	{
		size_t m_RawStart = 0;
		size_t m_RawEnd = 0;
	};

	enum class EToken
	{
		COMMAND,
		PARAMETER,
		NUMBER,
		STRING,
		KEY,
		PATH,
		COMMENT,
		SEPARATOR,
	};

	struct SToken
	{
		SRange m_Range;
		std::string m_Value;
		EToken m_Kind;
		int m_QuoteDepth = 0;
		int m_NestingDepth = 0;
		bool m_ExecPath = false;
	};

	enum class EIssue
	{
		UNTERMINATED_QUOTE,
		UNKNOWN_COMMAND,
		INVALID_KEY,
		UNKNOWN_CONFIG,
		MISSING_ARGUMENT,
		INVALID_INTEGER,
		INVALID_FLOAT,
		INVALID_COLOR,
		INVALID_VICTIM,
		INVALID_LITERAL,
		OUT_OF_RANGE,
		TOO_MANY_NESTING,
	};

	struct SDiagnostic
	{
		SRange m_Range;
		EIssue m_Issue;
		std::string m_Value;
		std::string m_Suggestion;
	};

	enum class ERole
	{
		NONE,
		COMMAND,
		ARGUMENT,
		FREE_TEXT,
		COMMENT,
	};

	struct SCompletion
	{
		SRange m_Replace;
		std::string m_Prefix;
		std::string m_Command;
		std::vector<std::string> m_vCandidates;
		EDomain m_Domain = EDomain::LOCAL;
		ESource m_Source = ESource::NONE;
		ERole m_Role = ERole::NONE;
		int m_Argument = -1;
		int m_OuterQuotes = 0;
		bool m_Quoted = false;
		bool m_KeyNeedsCommand = false;
	};

	struct SAnalysis
	{
		std::vector<SToken> m_vTokens;
		std::vector<SDiagnostic> m_vDiagnostics;
		SCompletion m_Completion;
		// 光标所在的本地顶层 bind。补全进入子命令后，仍然提示本次要写入的键。
		std::string m_BindKey;
	};

	// Nullopt 表示没有编辑中的 token。只传当前物理行，所有区间均为 UTF-8 字节。
	SAnalysis Analyze(std::string_view Line, std::optional<size_t> Cursor = std::nullopt,
		const SSources &Sources = {}, EDomain Domain = EDomain::LOCAL, bool CheckSemantics = true);
	std::optional<SAnalysis> TryAnalyze(std::string_view Line, std::optional<size_t> Cursor, const SSources &Sources, EDomain Domain);
	bool IsNumber(std::string_view Value);
	const SDiagnostic *PreferredDiagnostic(const std::vector<SDiagnostic> &vDiagnostics, size_t Cursor);
}

#endif
