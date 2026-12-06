#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_LANGUAGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CONSOLE_LANGUAGE_H

#include "console_syntax.h"

#include <cstdint>

class IClient;
class IConfigManager;
class IConsole;
class IInput;
class IStorage;

namespace QmConsoleLanguage
{
	class CCfgFiles
	{
		int64_t m_RefreshAfter = 0;
		std::vector<std::string> m_vPaths;

	public:
		void Invalidate() { m_RefreshAfter = 0; }
		void List(IStorage &Storage, std::vector<std::string> &vPaths);
	};

	QmConsoleSyntax::SSources Sources(IConsole &Console, IConfigManager &Configs, IInput &Input,
		IClient &Client, IStorage &Storage, CCfgFiles &CfgFiles);
	bool RemoteReady(const IClient &Client);
	std::string DiagnosticText(const QmConsoleSyntax::SDiagnostic &Diagnostic);
}

#endif
