#ifndef GAME_EDITOR_EDITOR_UI_H
#define GAME_EDITOR_EDITOR_UI_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>

#include <algorithm>
#include <cstdint>

namespace EditorValueSelector
{
	inline int Adjust(int Current, int Min, int Max, int Step, double Count)
	{
		const auto Shifted = static_cast<int64_t>(std::clamp(Current + Count * Step, (double)Min, (double)Max));
		const int64_t Remainder = Shifted % Step;
		const int64_t Aligned = Shifted - Remainder + (Count < 0 && Remainder > 0 ? Step : 0);
		return static_cast<int>(Aligned >= Min && Aligned <= Max ? Aligned : Shifted);
	}
}

class CEditorColorPickerBinding
{
	const void *m_pActiveId = nullptr;

public:
	void Begin(const void *pId) { m_pActiveId = pId; }
	bool IsActive(const void *pId) const { return m_pActiveId != nullptr && m_pActiveId == pId; }

	void Reset(CUi::SColorPickerPopupContext &Picker)
	{
		m_pActiveId = nullptr;
		Picker.m_State = EEditState::NONE;
	}

	SEditResult<unsigned> Finish(CUi::SColorPickerPopupContext &Picker, const void *pId, unsigned CurrentColor)
	{
		if(!IsActive(pId) || Picker.m_pUI->IsPopupOpen(&Picker))
			return {EEditState::NONE, CurrentColor};

		// 属性按钮会在不同角点间复用，先解除绑定，避免下一次绘制重复提交。
		EEditState State = Picker.m_State;
		const unsigned Color = Picker.m_RgbaColor.PackAlphaLast();
		Reset(Picker);
		if(State == EEditState::EDITING)
			State = EEditState::END;
		else if(State == EEditState::START || (State == EEditState::NONE && Color != CurrentColor))
			State = EEditState::ONE_GO;
		return {State, Color};
	}
};

struct SEditBoxDropdownContext
{
	bool m_Visible = false;
	int m_Selected = -1;
	CListBox m_ListBox;
	bool m_ShortcutUsed = false;
	bool m_DidBecomeVisible = false;
	bool m_MousePressedInside = false;
	bool m_ShouldHide = false;
	int m_Width = 0;
};

class CEditorUiElements
{
public:
	CScrollRegion m_LayersScrollRegion;
	CScrollRegion m_ImagesScrollRegion;
	CScrollRegion m_SoundsScrollRegion;
};

// TODO: add and use constants for other special Checked-values in CEditor::GetButtonColor
namespace EditorButtonChecked
{
	[[maybe_unused]] static constexpr int DANGEROUS_ACTION = 9;
}

namespace EditorFontSizes
{
	inline constexpr float MENU = ui_token::font::SMALL;
}

namespace EditorMenubarPopup
{
	inline constexpr float ROW_HEIGHT = ui_token::settings::MIN_ROW_HEIGHT;
	inline constexpr float ROW_GAP = ui_token::spacing::XS / 2.0f;
	inline constexpr float GROUP_GAP = ui_token::spacing::SM;
	inline constexpr float ACTION_HEIGHT = ui_token::settings::ROW_HEIGHT;
	inline constexpr float COLLAB_TITLE_HEIGHT = ACTION_HEIGHT;
	inline constexpr float COLLAB_INTRO_HEIGHT = 4.0f * ui_token::font::BODY;
	inline constexpr float COLLAB_STATUS_HEIGHT = 3.0f * ui_token::font::BODY;
	inline constexpr float COLLAB_HEIGHT = COLLAB_TITLE_HEIGHT + COLLAB_INTRO_HEIGHT + COLLAB_STATUS_HEIGHT +
					       4.0f * ACTION_HEIGHT + 2.0f * ui_token::spacing::XS + 4.0f * GROUP_GAP;

	constexpr float RowsHeight(int Rows, int GroupGaps = 0)
	{
		return Rows * ROW_HEIGHT + (Rows - 1 - GroupGaps) * ROW_GAP + GroupGaps * GROUP_GAP;
	}
}

#endif
