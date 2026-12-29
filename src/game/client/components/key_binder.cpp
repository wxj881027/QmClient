/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "key_binder.h"

#include <base/color.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/qmclient/bind_editor.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <string>

using namespace FontIcons;

bool CKeyBinder::OnInput(const IInput::CEvent &Event)
{
	if(!m_Reader.IsCapturing())
	{
		return false;
	}

	if(Event.m_Flags & IInput::FLAG_RELEASE)
	{
		const int KeyModifierMask = CBinds::GetModifierMaskOfKey(Event.m_Key);
		const int ModifierMask = CBinds::GetModifierMask(Input()) & ~KeyModifierMask;
		m_Reader.Capture({Event.m_Key, ModifierMask});
	}
	return true;
}

CKeyBinder::CKeyReaderResult CKeyBinder::DoKeyReader(CButtonContainer *pReaderButton, CButtonContainer *pClearButton, const CUIRect *pRect, const CBindSlot &CurrentBind, bool Activate, float FontSize, const char *pCommand)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	CKeyReaderResult Result = {CurrentBind, false};
	const bool ReadOnly = Ui()->RenderOnly();

	CUIRect KeyReaderButton, ClearButton;
	pRect->VSplitRight(pRect->h, &KeyReaderButton, &ClearButton);
	// 分段控件：左边键名块、右边垃圾桶块，两块各自一块底（分块要保留），
	// 但必须共用同一个胶囊半径、只取各自那一侧的圆角，拼起来才是同一条外轮廓。
	// 之前裂开就是因为两块半径不一致：左边按胶囊画、右边按小圆角画。
	const float SharedRadius = pRect->h * 0.5f;
	ui_widget::SButtonSurfaceOptions ReaderOptions;
	ReaderOptions.m_Selected = m_Reader.Owns(pReaderButton);
	ReaderOptions.m_Corners = IGraphics::CORNER_L;
	ReaderOptions.m_Radius = SharedRadius;
	const ColorRGBA ReaderBaseColor = ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pReaderButton, KeyReaderButton, ReaderOptions);
	CUiScopedSurfaceText SurfaceText(TextRender(), ReaderBaseColor);

	ui_widget::SButtonSurfaceOptions ClearOptions;
	ClearOptions.m_Corners = IGraphics::CORNER_R;
	ClearOptions.m_Radius = SharedRadius;
	const bool ClearHovered = Ui()->MouseInside(&ClearButton);
	ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pClearButton, ClearButton, ClearOptions);
	const int ClearButtonResult = Ui()->DoButtonLogic(pClearButton, 0, &ClearButton, BUTTONFLAG_LEFT);
	{
		// 垃圾桶字形 = 键名文字字号（与同一行的按键名同 em）：以前按盒子 0.48h 反推，
		// 字形只有文字的 53%，看起来像贴错的小图标。
		const float GlyphSize = FontSize > 0.0f ? FontSize : pRect->h * ui_token::control::ICON_INK_RATIO * ui_token::control::ICON_INK_RATIO;
		const float IconBox = std::clamp(ui_token::control::IconBox(GlyphSize), 0.0f, ClearButton.h);
		CUIRect IconRect = ClearButton;
		const float Inset = (ClearButton.h - IconBox) * 0.5f;
		IconRect.Margin(Inset, &IconRect);
		Ui()->DrawQmIcon(IconRect, EQmIcon::TRASH, FONT_ICON_TRASH, ColorRGBA(1.0f, 1.0f, 1.0f, ClearHovered ? 1.0f : 0.72f));
	}

	const int ButtonResult = Ui()->DoButtonLogic(pReaderButton, 0, &KeyReaderButton, BUTTONFLAG_LEFT | BUTTONFLAG_RIGHT);
	if(!ReadOnly && (ButtonResult == 1 || Activate))
	{
		m_Reader.Start(pReaderButton);
	}
	// 右键不再清空键位：以前右键点键名会直接把整个键的全部命令清掉，界面上没有任何提示，
	// 手滑一下就是一整键内容没了。清空只能点右侧的垃圾桶按钮（调用方会写撤销点）。
	// 右键在这里什么都不做，也不吞掉，调用方拿到的仍是原来的键位。
	else if(!ReadOnly && ClearButtonResult != 0)
	{
		Result.m_Bind = CBindSlot(KEY_UNKNOWN, KeyModifier::NONE);
	}

	if(!ReadOnly)
	{
		if(const auto Bind = m_Reader.TakeResult(pReaderButton))
		{
			if(Bind->m_Key == KEY_ESCAPE)
				Result.m_Aborted = true;
			else
				Result.m_Bind = *Bind;
			if(Ui()->IsActiveItem(pReaderButton))
				Ui()->SetActiveItem(nullptr);
		}
	}

	// 显示名走统一格式化；配置里的原始 token 留给悬浮提示，方便照抄 bind 命令。
	const bool Capturing = m_Reader.Owns(pReaderButton) && m_Reader.IsCapturing();
	char aBuf[64];
	char aRawKeyName[64] = {};
	if(Capturing)
	{
		str_copy(aBuf, Localize("Press a key…"));
	}
	else if(Result.m_Bind.m_Key == KEY_UNKNOWN)
	{
		aBuf[0] = '\0';
	}
	else
	{
		GameClient()->m_Binds.GetKeyBindName(Result.m_Bind.m_Key, Result.m_Bind.m_ModifierMask, aRawKeyName, sizeof(aRawKeyName));
		const std::string DisplayName = qm_bind_editor::FormatStandardBindKeyName(Result.m_Bind.m_Key, Result.m_Bind.m_ModifierMask, aRawKeyName);
		str_copy(aBuf, DisplayName.c_str(), sizeof(aBuf));
	}

	// 空键位没有 token 可写 bind 命令，不挂提示；捕获中让位于 “Press a key…”。
	if(!Capturing && Result.m_Bind.m_Key != KEY_UNKNOWN)
	{
		const char *pHintCommand = pCommand;
		if(pHintCommand == nullptr || pHintCommand[0] == '\0')
			pHintCommand = GameClient()->m_Binds.Get(Result.m_Bind);
		const std::string Hint = qm_bind_editor::FormatBindCommandHint(aRawKeyName, pHintCommand != nullptr ? pHintCommand : "");
		GameClient()->m_Tooltips.DoToolTipForRect(pReaderButton, &KeyReaderButton, Hint.c_str());
		GameClient()->m_Tooltips.DoToolTipForRect(pClearButton, &ClearButton, Localize("Clear"));
	}

	if(Capturing)
		DrawRoundedSurface(Ui(), KeyReaderButton, ColorRGBA(0.0f, 1.0f, 0.0f, 0.4f), ColorRGBA(), 5.0f, 0.0f, IGraphics::CORNER_L);
	CUIRect Label;
	KeyReaderButton.HMargin(1.0f, &Label);
	if(FontSize > 0.0f)
	{
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_MinimumFontSize = FontSize;
		Props.m_EllipsisAtEnd = true;
		Ui()->DoLabel(&Label, aBuf, FontSize, TEXTALIGN_MC, Props);
	}
	else
		Ui()->DoLabel(&Label, aBuf, Label.h * CUi::ms_FontmodHeight, TEXTALIGN_MC);

	return Result;
}

bool CKeyBinder::IsActive() const
{
	return m_Reader.IsCapturing();
}

bool CKeyBinder::AbortPendingKey()
{
	return m_Reader.Abort();
}
