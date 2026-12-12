#include <base/color.h>
#include <base/math.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/ui.h>
#include <game/editor/editor.h>
#include <game/editor/editor_ui.h>

namespace
{
	CUi::SEditBoxRenderOptions EditorEditBoxOptions()
	{
		CUi::SEditBoxRenderOptions Options;
		// 数值确认、命令提交和补全由编辑器外层处理，输入框不能先抢走 Enter 或失焦。
		Options.m_ReleaseFocusOnEnter = false;
		return Options;
	}
}

void CEditor::UpdateTooltip(const void *pId, const CUIRect *pRect, const char *pToolTip)
{
	if(Ui()->MouseInside(pRect) && !pToolTip)
		str_copy(m_aTooltip, "");
	else if(Ui()->HotItem() == pId && pToolTip)
		str_copy(m_aTooltip, pToolTip);
}

ColorRGBA CEditor::GetButtonColor(const void *pId, int Checked)
{
	const bool Hot = Ui()->HotItem() == pId;
	const bool Active = Ui()->IsActiveItem(pId);
	if(Checked < 0)
		return ResolveConfiguredControlSurface(false);
	if(Checked == 8)
		return ui_token::color::COLOR_TRANSPARENT;

	// 资源缺失、未使用和危险操作仍各自保留警示色，普通选中项跟随界面强调色。
	if(Checked == EditorButtonChecked::DANGEROUS_ACTION || Checked == 4 || Checked == 5)
		return ui_token::color::DANGER.WithAlpha(Hot || Checked == 5 ? 0.62f : 0.4f);
	if(Checked == 2 || Checked == 3)
		return ui_token::color::WARNING.WithAlpha(Hot || Checked == 3 ? 0.48f : 0.25f);
	if(Checked == 1 || Checked == 7)
		return EditorWorkspace::Accent().WithAlpha(Hot || Active ? 0.45f : 0.30f);
	if(Checked == 6 && !Hot)
		return EditorWorkspace::Accent().WithAlpha(0.08f);

	const ColorRGBA Base = CompositeUiSurface(ResolveConfiguredControlSurface(), ui_token::color::SURFACE_ELEVATED);
	return CompositeUiSurface(Active ? ui_token::color::TINT_ROW_ACTIVE : Hot ? ui_token::color::LIST_ITEM_HOVER :
										    ui_token::color::SURFACE_HIGHLIGHT,
		Base);
}

int CEditor::DoButtonLogic(const void *pId, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip)
{
	if(Ui()->MouseInside(pRect))
	{
		if(Flags & BUTTONFLAG_RIGHT)
			m_pUiGotContext = pId;
	}

	UpdateTooltip(pId, pRect, pToolTip);
	return Ui()->DoButtonLogic(pId, Checked, pRect, Flags);
}

int CEditor::DoButton_Editor(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip)
{
	DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::SMALL_MENU);
	if(pText[0])
	{
		SLabelProperties Props;
		Props.m_MaxWidth = std::max(0.0f, pRect->w - EditorWorkspace::GAP);
		Props.m_EllipsisAtEnd = true;
		Props.SetColor(ResolveConfiguredTextColor().WithAlpha(Checked < 0 ? ui_token::color::TEXT_DISABLED.a : 1.0f));
		Ui()->DoLabel(pRect, pText, ui_token::font::SMALL, TEXTALIGN_MC, Props);
	}
	Checked %= 2;
	return DoButtonLogic(pId, Checked, pRect, Flags, pToolTip);
}

int CEditor::DoButton_Env(const void *pId, const char *pText, int Checked, const CUIRect *pRect, const char *pToolTip, ColorRGBA BaseColor, int Corners)
{
	float Bright = Checked ? 1.0f : 0.5f;
	float Alpha = Ui()->HotItem() == pId ? 1.0f : 0.75f;
	ColorRGBA Color = ColorRGBA(BaseColor.r * Bright, BaseColor.g * Bright, BaseColor.b * Bright, Alpha);

	DrawRoundedSurface(Ui(), *pRect, Color, ColorRGBA(), 3.0f, 0.0f, Corners);
	Ui()->DoLabel(pRect, pText, 10.0f, TEXTALIGN_MC);
	Checked %= 2;
	return DoButtonLogic(pId, Checked, pRect, BUTTONFLAG_LEFT, pToolTip);
}

int CEditor::DoButton_Ex(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize, int Align)
{
	DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, Corners == IGraphics::CORNER_NONE ? 0.0f : ui_token::radius::SMALL_MENU, 0.0f, Corners);

	CUIRect Rect;
	pRect->VMargin(((Align & TEXTALIGN_MASK_HORIZONTAL) == TEXTALIGN_CENTER) ? 1.0f : 5.0f, &Rect);

	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	Ui()->DoLabel(&Rect, pText, FontSize, Align, Props);

	return DoButtonLogic(pId, Checked, pRect, Flags, pToolTip);
}

int CEditor::DoButton_FontIcon(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize)
{
	DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::SMALL_MENU, 0.0f, Corners);

	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
	Ui()->DoLabel(pRect, pText, FontSize, TEXTALIGN_MC);
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);

	return DoButtonLogic(pId, Checked, pRect, Flags, pToolTip);
}

int CEditor::DoButton_QmIcon(const void *pId, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, int Corners, float FontSize)
{
	DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, Corners == IGraphics::CORNER_NONE ? 0.0f : ui_token::radius::SMALL_MENU, 0.0f, Corners);

	// 图集优先；图集未就绪时 DoLabel_QmIcon 内部回退到 pFallbackIcon 字形。
	SLabelProperties Props;
	Props.SetColor(ResolveConfiguredTextColor().WithAlpha(Checked < 0 ? ui_token::color::TEXT_DISABLED.a : 1.0f));
	Ui()->DoLabel_QmIcon(pRect, Icon, pFallbackIcon, FontSize, TEXTALIGN_MC, Props);

	return DoButtonLogic(pId, Checked, pRect, Flags, pToolTip);
}

int CEditor::DoButton_MenuItem(const void *pId, const char *pText, int Checked, const CUIRect *pRect, int Flags, const char *pToolTip, float FontSize)
{
	if((Ui()->HotItem() == pId && Checked == 0) || Checked > 0)
		DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::SMALL_MENU);

	CUIRect Rect;
	pRect->VMargin(5.0f, &Rect);

	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	Props.m_EnableWidthCheck = false;
	if(Checked < 0)
	{
		Props.SetColor(ColorRGBA(0.6f, 0.6f, 0.6f, 1.0f));
	}
	Ui()->DoLabel(&Rect, pText, FontSize, TEXTALIGN_ML, Props);

	return DoButtonLogic(pId, Checked, pRect, Flags, pToolTip);
}

int CEditor::DoButton_DraggableEx(const void *pId, const char *pText, int Checked, const CUIRect *pRect, bool *pClicked, bool *pAbrupted, int Flags, const char *pToolTip, int Corners, float FontSize, const char *pSubtitle)
{
	DrawRoundedSurface(Ui(), *pRect, GetButtonColor(pId, Checked), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::SMALL_MENU, 0.0f, Corners);

	CUIRect Rect;
	pRect->VMargin(pRect->w > 20.0f ? 5.0f : 0.0f, &Rect);

	SLabelProperties Props;
	Props.m_MaxWidth = Rect.w;
	Props.m_EllipsisAtEnd = true;
	if(pSubtitle && pSubtitle[0])
	{
		CUIRect Marker, Detail;
		Rect.VSplitLeft(EditorWorkspace::GAP, &Marker, &Rect);
		Rect.VSplitLeft(EditorWorkspace::GAP, nullptr, &Rect);
		Marker.HMargin((Marker.h - Marker.w) * 0.5f, &Marker);
		Marker.Draw(Checked >= 6 ? EditorWorkspace::Accent() : ui_token::color::TEXT_SECONDARY, IGraphics::CORNER_ALL, Marker.w * 0.5f);
		Rect.HMargin(EditorWorkspace::GAP * 0.5f, &Rect);
		Rect.HSplitBottom(ui_token::font::TIP + EditorWorkspace::GAP * 0.5f, &Rect, &Detail);
		Props.m_MaxWidth = Rect.w;
		Props.SetColor(ResolveConfiguredTextColor().WithAlpha(ui_token::color::TEXT_SECONDARY.a));
		Ui()->DoLabel(&Detail, pSubtitle, ui_token::font::TIP, TEXTALIGN_ML, Props);
	}
	Props.SetColor(ResolveConfiguredTextColor());
	Ui()->DoLabel(&Rect, pText, FontSize, TEXTALIGN_ML, Props);

	if(Ui()->MouseInside(pRect))
	{
		if(Flags & BUTTONFLAG_RIGHT)
			m_pUiGotContext = pId;
	}

	UpdateTooltip(pId, pRect, pToolTip);
	return Ui()->DoDraggableButtonLogic(pId, Checked, pRect, pClicked, pAbrupted);
}

bool CEditor::DoEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const char *pToolTip, const std::vector<STextColorSplit> &vColorSplits)
{
	UpdateTooltip(pLineInput, pRect, pToolTip);
	return Ui()->DoEditBox(pLineInput, pRect, FontSize, Corners, vColorSplits, TEXTALIGN_ML, EditorEditBoxOptions());
}

bool CEditor::DoClearableEditBox(CLineInput *pLineInput, const CUIRect *pRect, float FontSize, int Corners, const char *pToolTip, const std::vector<STextColorSplit> &vColorSplits)
{
	UpdateTooltip(pLineInput, pRect, pToolTip);
	return Ui()->DoClearableEditBox(pLineInput, pRect, FontSize, Corners, vColorSplits, EditorEditBoxOptions());
}

SEditResult<int> CEditor::UiDoValueSelector(const void *pId, CUIRect *pRect, const char *pLabel, int Current, int Min, int Max, int Step, float Scale, const char *pToolTip, bool IsDegree, bool IsHex, int Corners, const ColorRGBA *pColor, bool ShowValue)
{
	// logic
	static bool s_DidScroll = false;
	static float s_ScrollValue = 0.0f;
	static CLineInputNumber s_NumberInput;
	static int s_ButtonUsed = -1;
	static const void *s_pLastTextId = nullptr;
	static const CEditorMap *s_pTextMap = nullptr;
	static const void *s_pDragId = nullptr;

	// 同一属性控件 ID 会被多个图层复用。弹窗释放焦点或地图切换后丢弃旧草稿。
	if(s_pLastTextId != nullptr && (!s_NumberInput.IsActive() || s_pTextMap != Map()))
	{
		if(s_NumberInput.IsActive())
			Ui()->ReleaseActiveTextInput(&s_NumberInput);
		s_pLastTextId = nullptr;
		s_pTextMap = nullptr;
	}

	const bool Inside = Ui()->MouseInside(pRect);
	const int Base = IsHex ? 16 : 10;
	EEditState State = EEditState::NONE;

	if(Ui()->HotItem() == pId && s_ButtonUsed >= 0 && !Ui()->MouseButton(s_ButtonUsed) && Ui()->CheckActiveItem(pId))
	{
		Ui()->DisableMouseLock();
		Ui()->SetActiveItem(nullptr);
		if(Inside && ((s_ButtonUsed == 0 && !s_DidScroll && Ui()->DoDoubleClickLogic(pId)) || s_ButtonUsed == 1))
		{
			s_pLastTextId = pId;
			s_pTextMap = Map();
			s_NumberInput.SetInteger(Current, Base);
			s_NumberInput.SelectAll();
		}
		s_ButtonUsed = -1;
	}

	if(s_pLastTextId == pId)
	{
		str_copy(m_aTooltip, Localize("Type your number. Press enter to confirm.", "Editor"));
		Ui()->SetActiveItem(&s_NumberInput);
		DoEditBox(&s_NumberInput, pRect, 10.0f, Corners);

		const bool Submit = Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER) || ((Ui()->MouseButtonClicked(1) || Ui()->MouseButtonClicked(0)) && !Inside);
		const bool Cancel = Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
		if(Submit)
		{
			Current = std::clamp(s_NumberInput.GetInteger(Base), Min, Max);
			// 文本只在提交时修改属性，撤销记录也在这一帧开始和结束。
			State = EEditState::ONE_GO;
		}
		else if(!Cancel)
		{
			State = EEditState::EDITING;
		}

		if(Submit || Cancel)
		{
			Ui()->DisableMouseLock();
			Ui()->ReleaseActiveTextInput(&s_NumberInput);
			s_pLastTextId = nullptr;
			s_pTextMap = nullptr;
		}
	}
	else
	{
		if(Ui()->CheckActiveItem(pId))
		{
			if(s_ButtonUsed == 0 && Ui()->MouseButton(0))
			{
				s_ScrollValue += Ui()->MouseDeltaX() * (Input()->ShiftIsPressed() ? 0.05f : 1.0f);

				if(!std::isfinite(s_ScrollValue))
				{
					s_ScrollValue = 0.0f;
				}
				else if(absolute(s_ScrollValue) >= Scale)
				{
					const double Count = std::trunc(static_cast<double>(s_ScrollValue) / Scale);
					s_ScrollValue = std::fmod(s_ScrollValue, Scale);
					Current = EditorValueSelector::Adjust(Current, Min, Max, Step, Count);
					s_DidScroll = true;
				}
			}

			if(pToolTip && s_pLastTextId != pId)
				str_copy(m_aTooltip, pToolTip);
		}
		else if(Ui()->HotItem() == pId)
		{
			if(Ui()->MouseButton(0))
			{
				s_ButtonUsed = 0;
				s_DidScroll = false;
				s_ScrollValue = 0.0f;
				Ui()->SetActiveItem(pId);
				Ui()->EnableMouseLock(pId);
			}
			else if(Ui()->MouseButton(1))
			{
				s_ButtonUsed = 1;
				Ui()->SetActiveItem(pId);
			}

			if(pToolTip && s_pLastTextId != pId)
				str_copy(m_aTooltip, pToolTip);
		}

		// render
		char aBuf[128];
		if(pLabel[0] != '\0')
		{
			if(ShowValue)
				str_format(aBuf, sizeof(aBuf), "%s %d", pLabel, Current);
			else
				str_copy(aBuf, pLabel);
		}
		else if(IsDegree)
		{
			str_format(aBuf, sizeof(aBuf), "%d°", Current);
		}
		else if(IsHex)
		{
			str_format(aBuf, sizeof(aBuf), "#%06X", Current);
		}
		else
		{
			str_format(aBuf, sizeof(aBuf), "%d", Current);
		}
		DrawRoundedSurface(Ui(), *pRect, pColor ? *pColor : GetButtonColor(pId, 0), ui_token::color::COLOR_TRANSPARENT, ui_token::radius::SMALL_MENU, 0.0f, Corners);
		CUIRect Textbox;
		pRect->VMargin(2.0f, &Textbox);
		Ui()->DoLabel(&Textbox, aBuf, 10, TEXTALIGN_MC);

		if(s_pDragId == pId)
		{
			State = EEditState::EDITING;
		}
		if(Ui()->CheckActiveItem(pId) && Ui()->CheckMouseLock() && s_DidScroll && s_pDragId != pId)
		{
			State = EEditState::START;
			s_pDragId = pId;
		}
		if(!Ui()->CheckMouseLock() && s_pDragId == pId)
		{
			State = EEditState::END;
			s_pDragId = nullptr;
		}
	}

	if(Inside && !Ui()->MouseButton(0) && !Ui()->MouseButton(1))
		Ui()->SetHotItem(pId);

	return SEditResult<int>{State, Current};
}

void CEditor::RenderBackground(CUIRect View, IGraphics::CTextureHandle Texture, float Size, float Brightness) const
{
	Graphics()->TextureSet(Texture);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(Brightness, Brightness, Brightness, 1.0f);
	Graphics()->QuadsSetSubset(0, 0, View.w / Size, View.h / Size);
	IGraphics::CQuadItem QuadItem(View.x, View.y, View.w, View.h);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
}
