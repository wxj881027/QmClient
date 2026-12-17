#ifndef GAME_EDITOR_QUICK_ACTION_H
#define GAME_EDITOR_QUICK_ACTION_H

#include <base/str.h>

#include <game/localization.h>

#include <functional>
#include <utility>

typedef std::function<void()> FButtonClickCallback;
typedef std::function<bool()> FButtonDisabledCallback;
typedef std::function<bool()> FButtonActiveCallback;
typedef std::function<int()> FButtonColorCallback;

class CQuickAction
{
private:
	const char *m_pLabel;
	const char *m_pDescription;

	FButtonClickCallback m_pfnCallback;
	FButtonDisabledCallback m_pfnDisabledCallback;
	FButtonActiveCallback m_pfnActiveCallback;
	FButtonColorCallback m_pfnColorCallback;

	const char m_ActionButtonId = 0;

public:
	CQuickAction(
		const char *pLabel,
		const char *pDescription,
		FButtonClickCallback pfnCallback,
		FButtonDisabledCallback pfnDisabledCallback,
		FButtonActiveCallback pfnActiveCallback,
		FButtonColorCallback pfnColorCallback) :
		m_pLabel(pLabel),
		m_pDescription(pDescription),
		m_pfnCallback(std::move(pfnCallback)),
		m_pfnDisabledCallback(std::move(pfnDisabledCallback)),
		m_pfnActiveCallback(std::move(pfnActiveCallback)),
		m_pfnColorCallback(std::move(pfnColorCallback))
	{
	}

	// code to run when the action is triggered
	void Call() const { m_pfnCallback(); }

	// bool that indicates if the action can be performed not or not
	bool Disabled() { return m_pfnDisabledCallback(); }

	// bool that indicates if the action is currently running
	// only applies to actions that can be turned on or off like proof borders
	bool Active() { return m_pfnActiveCallback(); }

	// color "enum" that represents the state of the quick actions button
	// used as Checked argument for DoButton_Editor()
	int Color() { return m_pfnColorCallback(); }

	// 按码点依次匹配，避免把不同汉字的 UTF-8 字节拼成一个命中。
	static bool MatchesLabel(const char *pText, const char *pQuery)
	{
		while(*pQuery)
		{
			const int Next = str_utf8_decode(&pQuery);
			if(Next < 0)
				return false;
			const int Wanted = str_utf8_tolower_codepoint(Next);
			for(;;)
			{
				if(!*pText)
					return false;
				const int Letter = str_utf8_decode(&pText);
				if(Letter >= 0 && str_utf8_tolower_codepoint(Letter) == Wanted)
					break;
			}
		}
		return true;
	}

	bool Matches(const char *pQuery) const
	{
		return MatchesLabel(Label(), pQuery) || MatchesLabel(m_pLabel, pQuery) || str_utf8_find_nocase(Description(), pQuery);
	}

	const char *Label() const { return Localize(m_pLabel, "Editor"); }

	// 本地化后的动作名称可能使用全角冒号。
	const char *LabelShort() const
	{
		const char *pLabel = Label();
		const char *pColon = str_find(pLabel, ":");
		const char *pFullwidthColon = str_find(pLabel, "：");
		if(pFullwidthColon && (!pColon || pFullwidthColon < pColon))
			return str_utf8_skip_whitespaces(pFullwidthColon + sizeof("：") - 1);
		return pColon ? str_utf8_skip_whitespaces(pColon + 1) : pLabel;
	}

	const char *Description() const { return Localize(m_pDescription, "Editor"); }

	const void *ActionButtonId() const { return &m_ActionButtonId; }
};

#endif
