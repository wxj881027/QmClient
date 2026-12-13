#include "prompt.h"

#include "editor.h"
#include "editor_workspace.h"

#include <engine/keys.h>

#include <game/client/ui_listbox.h>
#include <game/editor/quick_action.h>

bool CPrompt::IsActive()
{
	return Editor()->m_Dialog == DIALOG_QUICK_PROMPT;
}

void CPrompt::SetActive()
{
	Editor()->m_Dialog = DIALOG_QUICK_PROMPT;
	Ui()->ClosePopupMenus();
	Ui()->SetActiveItem(&m_PromptInput);
}

void CPrompt::SetInactive()
{
	m_ResetFilterResults = true;
	m_PromptInput.Clear();

	if(Editor()->m_Dialog == DIALOG_QUICK_PROMPT)
	{
		Editor()->OnDialogClose();
		m_PromptInput.Deactivate();
		Ui()->SetActiveItem(nullptr);
	}
}

bool CPrompt::OnInput(const IInput::CEvent &Event)
{
	if(Editor()->m_Dialog == DIALOG_NONE && !CLineInput::GetActiveInput() && Input()->ModifierIsPressed() && Input()->KeyPress(KEY_P))
	{
		SetActive();
	}
	return false;
}

void CPrompt::OnInit(CEditor *pEditor)
{
	CEditorComponent::OnInit(pEditor);

#define REGISTER_QUICK_ACTION(name, text, callback, disabled, active, button_color, description) m_vQuickActions.emplace_back(&Editor()->m_QuickAction##name);
#include <game/editor/quick_actions.h>
#undef REGISTER_QUICK_ACTION
}

void CPrompt::Render()
{
	if(!IsActive())
		return;

	if(Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE))
	{
		SetInactive();
		return;
	}

	// Prevent UI elements below the prompt dialog from being activated.
	Ui()->SetHotItem(this);

	static CListBox s_ListBox;
	using namespace EditorWorkspace;
	Ui()->MapScreen();
	CUIRect Overlay = *Ui()->Screen();
	Overlay.Draw(Style::CANVAS.WithAlpha(0.47f), IGraphics::CORNER_NONE, ui_token::radius::NONE);
	CUIRect Background;
	Overlay.VMargin(std::max(INSET, (Overlay.w - 30 * ROW) / 2), &Background);
	Background.HMargin(std::max(INSET, (Overlay.h - 21 * ROW) / 2), &Background);
	Dock(Editor(), Background);
	CUIRect Suggestions;
	Background.Margin(2 * INSET, &Suggestions);
	CUIRect Heading = Row(Suggestions);
	Title(Editor(), Heading, Localize("Commands", "Editor"));
	const CUIRect PromptBox = Row(Suggestions, TAB + GAP, INSET);
	m_PromptInput.SetEmptyText(Localize("Search commands by name or shortcut", "Editor"));

	if(Ui()->DoClearableEditBox(&m_PromptInput, &PromptBox, 10.0f) || m_ResetFilterResults)
	{
		m_PromptSelectedIndex = 0;
		m_vpFilteredPromptList.clear();
		if(m_ResetFilterResults && m_pLastAction && !m_pLastAction->Disabled())
		{
			m_vpFilteredPromptList.push_back(m_pLastAction);
		}
		for(auto *pQuickAction : m_vQuickActions)
		{
			if(pQuickAction->Disabled())
				continue;

			if(m_PromptInput.IsEmpty() || pQuickAction->Matches(m_PromptInput.GetString()))
			{
				if(!m_ResetFilterResults || pQuickAction != m_pLastAction)
					m_vpFilteredPromptList.push_back(pQuickAction);
			}
		}
		m_ResetFilterResults = false;
	}

	s_ListBox.SetActive(!Ui()->IsPopupOpen());
	s_ListBox.DoStart(TAB, (int)m_vpFilteredPromptList.size(), 1, 5, m_PromptSelectedIndex, &Suggestions, false);

	const float LabelWidth = Suggestions.w * 0.33f;

	for(size_t i = 0; i < m_vpFilteredPromptList.size(); i++)
	{
		const CListboxItem Item = s_ListBox.DoNextItem(m_vpFilteredPromptList[i]->ActionButtonId(), m_PromptSelectedIndex >= 0 && (size_t)m_PromptSelectedIndex == i);
		if(!Item.m_Visible)
			continue;

		CUIRect LabelColumn, DescColumn;
		if(Item.m_Selected)
		{
			CUIRect Marker;
			Item.m_Rect.VSplitLeft(2.0f, &Marker, nullptr);
			Marker.HMargin(GAP, &Marker);
			Marker.Draw(Accent(), IGraphics::CORNER_ALL, 1.0f);
		}
		const float Margin = INSET;
		Item.m_Rect.VMargin(Margin, &LabelColumn);
		LabelColumn.VSplitLeft(LabelWidth, &LabelColumn, &DescColumn);
		DescColumn.VSplitLeft(Margin, nullptr, &DescColumn);

		SLabelProperties Props;
		Props.SetColor(Style::PRIMARY);
		Props.m_MaxWidth = LabelColumn.w;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&LabelColumn, m_vpFilteredPromptList[i]->Label(), 10.0f, TEXTALIGN_ML, Props);

		Props.m_MaxWidth = DescColumn.w;
		Props.SetColor(Item.m_Selected ? Style::PRIMARY : Style::SECONDARY);
		Ui()->DoLabel(&DescColumn, m_vpFilteredPromptList[i]->Description(), 10.0f, TEXTALIGN_MR, Props);
	}

	m_PromptSelectedIndex = s_ListBox.DoEnd();
	if(m_vpFilteredPromptList.empty())
		Label(Editor(), Row(Suggestions), Localize("No matching commands", "Editor"), false, true);

	if(s_ListBox.WasItemActivated())
	{
		if(m_PromptSelectedIndex >= 0 && (size_t)m_PromptSelectedIndex < m_vpFilteredPromptList.size())
		{
			CQuickAction *pBtn = m_vpFilteredPromptList[m_PromptSelectedIndex];
			SetInactive();
			pBtn->Call();
			m_pLastAction = pBtn;
		}
	}
}
