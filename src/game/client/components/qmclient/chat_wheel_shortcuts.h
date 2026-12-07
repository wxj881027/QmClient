#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_WHEEL_SHORTCUTS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_WHEEL_SHORTCUTS_H

#include "wheel_presets.h"

#include <base/str.h>

#include <string>

namespace qm_chat_wheel_shortcuts
{
	inline std::string NormalizeTitle(const char *pTitle)
	{
		pTitle = str_utf8_skip_whitespaces(pTitle);
		if(*pTitle == '!')
			pTitle = str_utf8_skip_whitespaces(pTitle + 1);
		std::string Title(pTitle);
		str_utf8_trim_right(Title.data());
		Title.resize(str_length(Title.c_str()));
		return Title;
	}

	template<typename TVisit>
	const qm_wheel_presets::SPreset *FindFirst(const char *pTitle, int IgnoreIndex, TVisit &&Visit)
	{
		const qm_wheel_presets::SPreset *pMatch = nullptr;
		if(*pTitle == '\0')
			return nullptr;
		Visit([&](int Index, const char *pEntryTitle, const auto &GetPreset) {
			if(Index == IgnoreIndex || str_utf8_comp_nocase(pTitle, NormalizeTitle(pEntryTitle).c_str()) != 0)
				return false;
			const auto *pPreset = GetPreset();
			if(!pPreset || pPreset->m_Type != qm_wheel_presets::EType::CHAT || *str_utf8_skip_whitespaces(pPreset->m_Chat.c_str()) == '\0')
				return false;
			pMatch = pPreset;
			return true;
		});
		return pMatch;
	}

	struct SSubmission
	{
		const qm_wheel_presets::SPreset *m_pPreset = nullptr;
		bool m_TeamChat = false;
		bool m_LegacyHandled = false;
	};

	template<typename TFind, typename TLegacy>
	SSubmission Resolve(const char *pText, bool TeamChat, bool Whisper, TFind &&Find, TLegacy &&Legacy)
	{
		if(Whisper)
			return {};
		if(pText[0] == '!' && pText[1] != '\0')
		{
			if(const auto *pPreset = Find(pText + 1))
				return {pPreset, TeamChat || pPreset->m_TeamChat, false};
		}
		return {nullptr, false, Legacy(pText)};
	}
}

#endif
