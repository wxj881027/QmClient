#include "console_language.h"

#include "cfg_text_editor.h"

#include <base/system.h>

#include <engine/client.h>
#include <engine/console.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/shared/qm_legacy_config.h>
#include <engine/storage.h>

#include <game/gamecore.h>
#include <game/localization.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace QmConsoleLanguage
{
	using namespace QmConsoleSyntax;

	namespace
	{
		SConfig FindConfig(IConfigManager &Configs, EDomain Domain, const char *pName)
		{
			const auto *pVariable = Configs.FindVariable(Domain == EDomain::LOCAL ? QmLegacyConfig::CanonicalName(pName) : pName);
			const int Flags = Domain == EDomain::LOCAL ? CFGFLAG_CLIENT : CFGFLAG_SERVER;
			if(!pVariable || !(pVariable->m_Flags & Flags))
				return {};
			switch(pVariable->m_Type)
			{
			case SConfigVariable::VAR_INT:
			{
				const auto *pInt = static_cast<const SIntConfigVariable *>(pVariable);
				return {EConfig::INT, pInt->m_Min, pInt->m_Max};
			}
			case SConfigVariable::VAR_COLOR: return {EConfig::COLOR};
			case SConfigVariable::VAR_STRING: return {EConfig::STRING};
			}
			return {};
		}

		SConfig RemoteConfig(const IConsole::ICommandInfo &Command)
		{
			// Rcon 命令表只有签名，没有配置类型或范围。DDNet 的配置注册使用这些签名。
			const std::string_view Params = Command.Params();
			if(Params == "?i")
				return {EConfig::INT};
			if(Params == "?c")
				return {EConfig::COLOR};
			if(Params == "?r")
				return {EConfig::STRING};
			return {};
		}

		bool UseLocalRemoteFallback(const IClient &Client, EDomain Domain)
		{
			return Domain == EDomain::REMOTE && Client.RconAuthed() && Client.UseTempRconCommands() &&
			       Client.ReceivingRconCommands();
		}

		const IConsole::ICommandInfo *FindCommand(IConsole &Console, const IClient &Client, EDomain Domain, const char *pName)
		{
			const bool LocalFallback = UseLocalRemoteFallback(Client, Domain);
			return Console.GetCommandInfo(pName, Domain == EDomain::LOCAL ? CFGFLAG_CLIENT : CFGFLAG_SERVER,
				Domain == EDomain::REMOTE && Client.UseTempRconCommands() && !LocalFallback);
		}

		void AppendMissingCommands(IConsole &Console, std::vector<std::string> &vValues, int Flags)
		{
			std::vector<std::string> vFallback;
			Console.PossibleCommands("", Flags, false, [](int, const char *pName, void *pUser) { static_cast<std::vector<std::string> *>(pUser)->emplace_back(pName); }, &vFallback);
			for(std::string &Name : vFallback)
			{
				const bool Exists = std::any_of(vValues.begin(), vValues.end(), [&](const std::string &Existing) {
					return str_comp_nocase(Existing.c_str(), Name.c_str()) == 0;
				});
				if(!Exists)
					vValues.push_back(std::move(Name));
			}
		}
	}

	void CCfgFiles::List(IStorage &Storage, std::vector<std::string> &vPaths)
	{
		const auto Now = time_get();
		if(m_RefreshAfter == 0 || Now >= m_RefreshAfter)
		{
			std::vector<std::string> vNewPaths;
			Storage.ListDirectory(IStorage::TYPE_SAVE, "", [](const char *pName, int IsDir, int, void *pUser) {
			if(!IsDir && str_endswith_nocase(pName, ".cfg") && str_utf8_check(pName))
				static_cast<std::vector<std::string> *>(pUser)->emplace_back(pName);
			return 0; }, &vNewPaths);
			char aFolder[IO_MAX_PATH_LENGTH];
			Storage.GetCompletePath(IStorage::TYPE_SAVE, qm_cfg_editor::CFG_FOLDER, aFolder, sizeof(aFolder));
			for(auto &Entry : qm_cfg_editor::ScanCfgTree(aFolder))
			{
				if(!Entry.m_IsDirectory)
					vNewPaths.push_back(std::move(Entry.m_Path));
			}
			m_vPaths.swap(vNewPaths);
			m_RefreshAfter = Now + 2 * time_freq();
		}
		vPaths = m_vPaths;
	}

	bool RemoteReady(const IClient &Client)
	{
		return Client.RconAuthed() && !Client.ReceivingRconCommands();
	}

	SSources Sources(IConsole &Console, IConfigManager &Configs, IInput &Input,
		IClient &Client, IStorage &Storage, CCfgFiles &CfgFiles)
	{
		SSources Result;
		const bool RemoteFallback = !RemoteReady(Client) && Client.RconAuthed() && Client.UseTempRconCommands() &&
					    Client.ReceivingRconCommands();
		Result.m_RemoteReady = RemoteReady(Client) || RemoteFallback;
		Result.m_MaxClients = MAX_CLIENTS;
		Result.m_FindCommand = [&Console, &Configs, &Client](EDomain Domain, std::string_view Name) -> std::optional<SCommand> {
			const auto *pCommand = FindCommand(Console, Client, Domain, std::string(Name).c_str());
			if(!pCommand)
				return std::nullopt;
			return SCommand{pCommand->Name(), pCommand->Params(), pCommand->Help(), FindConfig(Configs, Domain, pCommand->Name())};
		};
		Result.m_FindConfig = [&Console, &Configs, &Client](EDomain Domain, std::string_view Name) {
			std::string Lower(Name);
			for(char &Byte : Lower)
				if(Byte >= 'A' && Byte <= 'Z')
					Byte += 'a' - 'A';
			if(Domain == EDomain::LOCAL)
				return FindConfig(Configs, Domain, Lower.c_str());
			const auto *pCommand = FindCommand(Console, Client, Domain, Lower.c_str());
			if(!pCommand)
				return SConfig{};
			const auto Config = FindConfig(Configs, Domain, pCommand->Name());
			return Config.m_Type == EConfig::NONE ? RemoteConfig(*pCommand) : Config;
		};
		Result.m_IsValidKey = [&Input](std::string_view Name) {
			return qm_cfg_editor::ParseKeySlot(Name, [&Input](std::string_view Key) { return Input.FindKeyByName(std::string(Key).c_str()); }).Valid();
		};
		Result.m_List = [&Console, &Configs, &Input, &Client, &Storage, &CfgFiles](EDomain Domain, ESource Source, std::vector<std::string> &vValues) {
			const int Flags = Domain == EDomain::LOCAL ? CFGFLAG_CLIENT : CFGFLAG_SERVER;
			const bool LocalFallback = UseLocalRemoteFallback(Client, Domain);
			const bool Temp = Domain == EDomain::REMOTE && Client.UseTempRconCommands() && !LocalFallback;
			switch(Source)
			{
			case ESource::COMMAND:
				Console.PossibleCommands("", Flags, Temp, [](int, const char *pName, void *pUser) { static_cast<std::vector<std::string> *>(pUser)->emplace_back(pName); }, &vValues);
				if(LocalFallback)
					AppendMissingCommands(Console, vValues, Flags);
				break;
			case ESource::KEY:
				for(int Key = KEY_FIRST; Key < KEY_LAST; ++Key)
				{
					const char *pName = Input.KeyName(Key);
					if(Key != KEY_ESCAPE && pName && pName[0] && pName[0] != '&')
						vValues.emplace_back(pName);
				}
				break;
			case ESource::SETTING:
				if(Temp)
				{
					struct SQuery
					{
						IConsole &m_Console;
						IConfigManager &m_Configs;
						std::vector<std::string> &m_vValues;
					} Query{Console, Configs, vValues};
					Console.PossibleCommands("", Flags, true, [](int, const char *pName, void *pUser) {
					auto &Context = *static_cast<SQuery *>(pUser);
					const auto *pCommand = Context.m_Console.GetCommandInfo(pName, CFGFLAG_SERVER, true);
					if(pCommand && (RemoteConfig(*pCommand).m_Type != EConfig::NONE ||
							       FindConfig(Context.m_Configs, EDomain::REMOTE, pName).m_Type != EConfig::NONE))
						Context.m_vValues.emplace_back(pName); }, &Query);
				}
				else
					Configs.PossibleConfigVariables("", Flags, [](const SConfigVariable *pVariable, void *pUser) { static_cast<std::vector<std::string> *>(pUser)->emplace_back(pVariable->m_pScriptName); }, &vValues);
				if(LocalFallback)
					AppendMissingCommands(Console, vValues, Flags);
				break;
			case ESource::MAP:
				vValues = Client.MaplistEntries();
				break;
			case ESource::TUNE:
				for(int Index = 0; Index < CTuningParams::Num(); ++Index)
					vValues.emplace_back(CTuningParams::Name(Index));
				break;
			case ESource::CFG_FILE:
				CfgFiles.List(Storage, vValues);
				break;
			case ESource::NONE:
			case ESource::LITERAL:
				break;
			}
		};
		return Result;
	}

	std::string DiagnosticText(const SDiagnostic &Diagnostic)
	{
		char aText[512];
		const char *pValue = Diagnostic.m_Value.c_str();
		switch(Diagnostic.m_Issue)
		{
		case EIssue::UNTERMINATED_QUOTE: return Localize("Unterminated quote");
		case EIssue::UNKNOWN_COMMAND:
			if(!Diagnostic.m_Suggestion.empty())
			{
				str_format(aText, sizeof(aText), Localize("Unknown command '%s' (did you mean '%s'?)"), pValue, Diagnostic.m_Suggestion.c_str());
				return aText;
			}
			str_format(aText, sizeof(aText), Localize("Unknown command '%s'"), pValue);
			return aText;
		case EIssue::INVALID_KEY: str_format(aText, sizeof(aText), Localize("Unknown key '%s'"), pValue); return aText;
		case EIssue::UNKNOWN_CONFIG: str_format(aText, sizeof(aText), Localize("Unknown setting '%s'"), pValue); return aText;
		case EIssue::MISSING_ARGUMENT: str_format(aText, sizeof(aText), Localize("Missing argument '%s'"), pValue); return aText;
		case EIssue::INVALID_INTEGER: str_format(aText, sizeof(aText), Localize("Invalid integer '%s'"), pValue); return aText;
		case EIssue::INVALID_FLOAT: str_format(aText, sizeof(aText), Localize("Invalid number '%s'"), pValue); return aText;
		case EIssue::INVALID_COLOR: str_format(aText, sizeof(aText), Localize("Invalid color '%s'"), pValue); return aText;
		case EIssue::INVALID_VICTIM: str_format(aText, sizeof(aText), Localize("Invalid player target '%s'"), pValue); return aText;
		case EIssue::INVALID_LITERAL: str_format(aText, sizeof(aText), Localize("Invalid option '%s'"), pValue); return aText;
		case EIssue::OUT_OF_RANGE: str_format(aText, sizeof(aText), Localize("Value '%s' is out of range"), pValue); return aText;
		case EIssue::TOO_MANY_NESTING: return Localize("Too many nested commands");
		}
		return {};
	}
}
