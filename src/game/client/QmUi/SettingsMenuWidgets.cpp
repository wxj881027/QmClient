#include <base/math.h>
#include <base/str.h>

#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/SettingsBindCache.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalogInternal.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/components/binds.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_index.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>
#include <optional>

using namespace qm_tclient_cards;

// 设置页所有绑定行共用的命令索引。定义放在这里而不是头文件里，卡片只通过
// QmLookupCommandBind 访问，不各自持有副本。
CCommandBindIndex &QmCommandBindIndex()
{
	static CCommandBindIndex s_Index;
	return s_Index;
}

void QmRefreshCommandBindIndex(const CBinds &Binds)
{
	QmCommandBindIndex().EnsureFresh(Binds.Storage());
}

CBindSlot QmLookupCommandBind(const CBinds &Binds, const char *pCommand, bool *pExactMatch)
{
	QmRefreshCommandBindIndex(Binds);
	return QmCommandBindIndex().Find(pCommand, pExactMatch);
}

void CMenus::RenderQmSettingsSliderWithValueInput(const void *pId, const CUIRect &ControlColumn, int *pValue, int MinValue, int MaxValue, const char *pSuffix, bool PrewarmOnly, unsigned Flags)
{
	const int OriginalValue = *pValue;
	ui_widget::SNumericFieldState *pState = GetSettingsNumericFieldState(pId);
	ui_widget::SNumericFieldOptions Options;
	Options.m_Flags = Flags;
	Options.m_pSuffix = pSuffix;
	Options.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
	Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;

	const float UiScale = std::clamp(ControlColumn.h / ui_token::settings::ROW_HEIGHT, 0.78f, 1.0f);
	IUiContext InputCtx = SettingsUiContext("qmclient_slider_input", UiScale);
	if(PrewarmOnly)
	{
		InputCtx.m_pAnim = nullptr;
		InputCtx.m_pTree = nullptr;
	}
	ui_widget::NumericField(InputCtx, pState, pId, pValue, MinValue, MaxValue, ControlColumn, Options);
	if(PrewarmOnly || Ui()->RenderOnly())
		*pValue = OriginalValue;
}

// 被禅模式/Gores 等临时接管的配置项：设置页灰化显示并提示接管来源；未被接管返回 nullptr。
static const char *QmTemporaryOverrideTooltip(const char *pOwnerId)
{
	if(pOwnerId == nullptr)
		return nullptr;
	if(str_comp(pOwnerId, "qm_zen_mode") == 0)
		return Localize("Controlled by Zen mode");
	if(str_comp(pOwnerId, "qm_gores_mode") == 0)
		return Localize("Controlled by Gores mode");
	return Localize("Temporarily controlled by a mode toggle");
}

const char *CMenus::TemporaryOverrideTooltip(const int *pValue) const
{
	return QmTemporaryOverrideTooltip(ConfigManager() != nullptr ? ConfigManager()->SaveValueOverrideOwner(pValue) : nullptr);
}

bool CMenus::DoSettingsFlowToggleRect(CUIRect &Row, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, const SSettingsFlowToggleSpec &Spec)
{
	const int *pOverrideValue = Spec.m_pOverrideValue != nullptr ? Spec.m_pOverrideValue : Spec.m_pFlipValue;
	const char *pOverrideTooltip = TemporaryOverrideTooltip(pOverrideValue);
	const bool Disabled = Spec.m_Disabled || pOverrideTooltip != nullptr;
	SLabelProperties Props = Spec.m_LabelProps;
	if(Disabled)
		Props.SetColor(ui_token::color::TEXT_DISABLED);
	const bool InputPass = Spec.m_ProcessInput && !Ui()->RenderOnly();
	if(pOverrideTooltip != nullptr && InputPass && !m_MenuTextPlanCollecting)
	{
		Ui()->DoButtonLogic(pId, 0, &Row, BUTTONFLAG_NONE);
		GameClient()->m_Tooltips.DoToolTip(pId, &Row, pOverrideTooltip);
	}
	const bool AllowInput = Spec.m_ProcessInput && !Spec.m_Disabled && !Ui()->RenderOnly() && pOverrideTooltip == nullptr;
	const void *pConfigValue = Spec.m_pConfigValue != nullptr ? Spec.m_pConfigValue : pId;
	const bool Changed = DoSettingsButton_Toggle(Page, Tab, Subtab, pId, pTextId, pText, Spec.m_Checked ? 1 : 0, &Row, Props, AllowInput, Spec.m_FontSize, Spec.m_AllowHintSplit, pConfigValue, Spec.m_LabelHints) != 0;
	if(Changed && AllowInput)
	{
		if(Spec.m_pFlipValue != nullptr)
			*Spec.m_pFlipValue ^= 1;
		if(Spec.m_pfnToggle != nullptr)
			Spec.m_pfnToggle(Spec.m_pUser);
	}
	if(Spec.m_pTooltip != nullptr && pOverrideTooltip == nullptr && InputPass && !m_MenuTextPlanCollecting)
	{
		if(Spec.m_ImmediateTooltip)
			GameClient()->m_Tooltips.DoSmallToolTip(pId, &Row, Spec.m_pTooltip, -1.0f);
		else
			GameClient()->m_Tooltips.DoToolTip(pId, &Row, Spec.m_pTooltip);
	}
	return Changed;
}

bool CMenus::DoSettingsFlowToggleRow(CSettingsContentLayoutFlow &Flow, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, int *pValue, float Height, const SLabelProperties &LabelProps, bool ProcessInput, float RequestedFontSize, const char *pTooltip, float SpacingBefore)
{
	SSettingsFlowToggleSpec Spec;
	Spec.m_Checked = *pValue != 0;
	Spec.m_pFlipValue = pValue;
	Spec.m_pConfigValue = pValue;
	Spec.m_pOverrideValue = pValue;
	Spec.m_pTooltip = pTooltip;
	Spec.m_LabelProps = LabelProps;
	Spec.m_ProcessInput = ProcessInput;
	Spec.m_FontSize = RequestedFontSize;
	Spec.m_SpacingBefore = SpacingBefore;
	return DoSettingsFlowToggleRow(Flow, Page, Tab, Subtab, pId, pTextId, pText, Height, Spec);
}

bool CMenus::DoSettingsFlowToggleRow(CSettingsContentLayoutFlow &Flow, int Page, int Tab, int Subtab, const void *pId, const char *pTextId, const char *pText, float Height, const SSettingsFlowToggleSpec &Spec)
{
	CUIRect Row;
	const char *pRowId = Spec.m_pRowId != nullptr ? Spec.m_pRowId : pTextId;
	if(!Flow.Control(pRowId, Height, Row, Spec.m_SpacingBefore))
		return false;
	SSettingsFlowToggleSpec Effective = Spec;
	// 布局声明/绘制趟不允许写入配置，只有 INPUT 趟且调用方允许输入时才提交。
	Effective.m_ProcessInput = Spec.m_ProcessInput && Flow.Input();
	return DoSettingsFlowToggleRect(Row, Page, Tab, Subtab, pId, pTextId, pText, Effective);
}

bool CMenus::RenderQmFunctionToggle(const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pRect, bool PrewarmOnly, const char *pTooltip)
{
	SSettingsFlowToggleSpec Spec;
	Spec.m_Checked = *pValue != 0;
	Spec.m_pFlipValue = pValue;
	Spec.m_pConfigValue = pValue;
	Spec.m_pOverrideValue = pValue;
	Spec.m_pTooltip = pTooltip;
	Spec.m_ProcessInput = !PrewarmOnly;
	return DoSettingsFlowToggleRect(*pRect, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pId, pTextId, pText, Spec);
}

void CMenus::RenderFngDisabledRow(CSettingsContentLayoutFlow &Flow, const char *pId, const char *pLabel, float Height, float Spacing)
{
	CUIRect Row;
	if(!Flow.Control(pId, Height, Row, Spacing) || !Flow.Drawing())
		return;

	const auto &Metrics = CurrentSettingsContentMetrics();
	char aStatus[128];
	str_format(aStatus, sizeof(aStatus), "FNG · %s", Localize("Disabled"));
	CUIRect LabelColumn, ControlColumn;
	SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
	SLabelProperties Props;
	Props.m_MaxWidth = LabelColumn.w;
	Props.m_DisallowNewline = true;
	Props.m_EllipsisAtEnd = true;
	QmDrawSettingsLabel(*Ui(), *TextRender(), LabelColumn, pLabel, Metrics.m_BodySize, TEXTALIGN_ML, Props, ui_token::color::TEXT_DISABLED);
	DoSettingsInlineHint(Ui(), pId, ControlColumn, 0.0f, aStatus, Metrics.m_SmallSize);
}

bool CMenus::RenderQmVisualCheckbox(CUIRect &Content, float LineHeight, float LineSpacing, const void *pId, const char *pTextId, const char *pText, int *pValue, const char *pTooltip)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	// 行距由本行自己声明：声明阶段记到上一行末尾，行后不再补 Space，
	// 卡底和下一行都不会再凭空多留一档，调用方也不用为此补边界间距。
	const bool HasRow = Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing));
	if(!HasRow)
		return false;
	const char *pOverrideTooltip = TemporaryOverrideTooltip(pValue);
	SLabelProperties LabelProps;
	if(pOverrideTooltip != nullptr)
	{
		LabelProps.SetColor(ui_token::color::TEXT_DISABLED);
		// 灰化行不占 hover，补一次只读的按钮逻辑让提示能激活（返回值丢弃，不写值）。
		if(!Ui()->RenderOnly())
		{
			Ui()->DoButtonLogic(pId, 0, &Row, BUTTONFLAG_NONE);
			GameClient()->m_Tooltips.DoToolTip(pId, &Row, pOverrideTooltip);
		}
	}
	const bool Changed = DoSettingsButton_CheckBox(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, pId, pTextId, pText, *pValue, &Row, LabelProps, pOverrideTooltip == nullptr, -1.0f, true, pValue) != 0;
	if(Changed)
		*pValue ^= 1;
	if(pOverrideTooltip == nullptr)
	{
		if(pTooltip != nullptr)
			GameClient()->m_Tooltips.DoToolTip(pId, &Row, pTooltip);
		else
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pId, &Row, pValue, &Row);
	}
	return Changed;
}

void CMenus::RenderQmVisualLabel(const char *pTextId, CUIRect *pRect, const char *pText, float LabelSize, int TextAlign, const SLabelProperties &LabelProps)
{
	DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_VISUAL, QMCLIENT_SETTINGS_TAB_VISUAL, pTextId, pRect, pText, LabelSize, TextAlign, LabelProps, (int)pRect->w);
}

bool CMenus::RenderQmHudToggle(CUIRect &Content, float LineHeight, float LineSpacing, const void *pId, const char *pTextId, const char *pText, int *pValue)
{
	CUIRect Row;
	Content.HSplitTop(LineHeight, &Row, &Content);
	SSettingsFlowToggleSpec Spec;
	Spec.m_Checked = *pValue != 0;
	Spec.m_pFlipValue = pValue;
	Spec.m_pOverrideValue = pValue;
	const bool Changed = DoSettingsFlowToggleRect(Row, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, pId, pTextId, pText, Spec);
	Content.HSplitTop(LineSpacing, nullptr, &Content);
	return Changed;
}

void CMenus::RenderQmHudLabel(const char *pTextId, CUIRect *pRect, const char *pText, float LabelSize, int TextAlign, const SLabelProperties &LabelProps)
{
	DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, pTextId, pRect, pText, LabelSize, TextAlign, LabelProps, (int)pRect->w);
}

void CMenus::RenderQmHudKeyBindRow(CUIRect &Content, CButtonContainer &ReaderButton, CButtonContainer &ClearButton, const char *pLabel, const char *pCommand, float LineHeight, float BodySize, float LineSpacing, float LabelWidth) const
{
	// 直接查绑定表：cfg 载入、控制台 bind、控制页改键都会在下一帧反映到这里，
	// 不再依赖设置页首次打开时扫出的一份快照。
	const CBindSlot Bind = QmLookupCommandBind(GameClient()->m_Binds, pCommand);

	CUIRect BindRow, BindLabel, BindKey;
	Content.HSplitTop(LineHeight, &BindRow, &Content);
	BindRow.VSplitLeft(LabelWidth, &BindLabel, &BindKey);
	Ui()->DoLabel(&BindLabel, pLabel, BodySize, TEXTALIGN_ML);

	const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&ReaderButton, &ClearButton, &BindKey, Bind, false);
	if(Result.m_Bind != Bind)
		GameClient()->m_Binds.Rebind(Bind, Result.m_Bind, pCommand);
	Content.HSplitTop(LineSpacing, nullptr, &Content);
}

bool CMenus::ToggleQmHudCountdownLocation(CUIRect &Content, float LineHeight, float LineSpacing, const void *pId, int *pValue)
{
	// 本地差异：远程此入口只做按钮逻辑、不绘制标签（其卡片模块也未另画标签），
	// 而本地既有实现带可见文案（"Follow Tee" / "Show in Dynamic Island"）。
	// 按控件 id 选择对应标签，保留本地界面文案，避免迁出后标签消失。
	if(pId == qm_card_catalog::SwitchCountdownFollowTeeId())
		return RenderQmHudToggle(Content, LineHeight, LineSpacing, pId, "qmclient-switch-countdown-follow-tee", Localize("Follow Tee"), pValue);
	return RenderQmHudToggle(Content, LineHeight, LineSpacing, pId, "qmclient-switch-countdown-media-island", Localize("Show in Dynamic Island"), pValue);
}

int CMenus::DoTClientSettingsButton_Toggle(const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize)
{
	// TClient 页控件与设置页其它控件同字号：省参数时取当前设置页正文，不再自带 11.2。
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	SSettingsFlowToggleSpec Spec;
	Spec.m_Checked = Checked != 0;
	Spec.m_LabelProps = TClientFixedLabelProperties(ResolvedBodySize, pRect->w);
	Spec.m_FontSize = ResolvedBodySize;
	CUIRect Row = *pRect;
	return DoSettingsFlowToggleRect(Row, SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, pId, pTextId, pText, Spec) ? 1 : 0;
}

int CMenus::DoTClientSettingsButton_Menu(CButtonContainer *pButtonContainer, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, float BodySize, int Flags, int Corners, float Rounding)
{
	// 同上：按钮文字与同页标签、输入框、下拉共用设置页正文字号。
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	return DoSettingsButton_Menu(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, pButtonContainer, pTextId, pText, Checked, pRect, Flags, Corners, Rounding, ui_token::color::NEUTRAL_WHITE.WithAlpha(0.5f), 0.0f, ResolvedBodySize);
}

int CMenus::DoTClientSettingsButton_ToggleAutoVMarginAndSet(const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect *pRect, float VMargin, float BodySize)
{
	// 行高由调用方给，字号统一从这里取，避免“宽度用卡片度量、字号用卡片外变量”。
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	CUIRect CheckBoxRect;
	pRect->HSplitTop(VMargin, &CheckBoxRect, pRect);
	SSettingsFlowToggleSpec Spec;
	Spec.m_Checked = *pValue != 0;
	Spec.m_pFlipValue = pValue;
	Spec.m_pConfigValue = pValue;
	Spec.m_pOverrideValue = pValue;
	Spec.m_LabelProps.m_DisallowNewline = true;
	Spec.m_LabelProps.m_StopAtEnd = true;
	Spec.m_LabelProps.m_MinimumFontSize = 6.0f;
	Spec.m_FontSize = ResolvedBodySize;
	return DoSettingsFlowToggleRect(CheckBoxRect, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, pId, pTextId, pText, Spec) ? 1 : 0;
}

bool CMenus::DoLine_KeyReader(CUIRect &View, CButtonContainer &ReaderButton, CButtonContainer &ClearButton, const char *pName, const char *pCommand, float BodySize)
{
	const float ResolvedBodySize = BodySize > 0.0f ? BodySize : CurrentSettingsContentMetrics().m_BodySize;
	const CBindSlot Bind = QmLookupCommandBind(GameClient()->m_Binds, pCommand);

	CUIRect KeyButton, KeyLabel;
	View.HSplitTop(LineSize, &KeyButton, &View);
	KeyButton.VSplitMid(&KeyLabel, &KeyButton);

	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "%s:", pName);
	DoTClientLabel(Ui(), &KeyLabel, aBuf, ResolvedBodySize, TEXTALIGN_ML);

	View.HSplitTop(MarginExtraSmall, nullptr, &View);

	const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&ReaderButton, &ClearButton, &KeyButton, Bind, false, ResolvedBodySize);
	return Result.m_Bind != Bind && GameClient()->m_Binds.Rebind(Bind, Result.m_Bind, pCommand);
}

bool CMenus::DoSliderWithScaledValue(const void *pId, int *pOption, const CUIRect *pRect, const char *pStr, int Min, int Max, int Scale, const IScrollbarScale *pScale, unsigned Flags, const char *pSuffix)
{
	ui_widget::SNumericFieldState *pState = GetSettingsNumericFieldState(pId);

	ui_widget::SNumericFieldOptions Options;
	Options.m_pLabel = pStr;
	Options.m_pSuffix = pSuffix;
	Options.m_pScale = pScale;
	Options.m_Flags = Flags;
	Options.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
	Options.m_LabelAlign = TEXTALIGN_ML;
	Options.m_ValueMultiplier = Scale;

	IUiContext InputCtx = SettingsUiContext("tclient_slider_input", Options.m_FontSize / ui_token::font::BODY);

	return ui_widget::NumericField(InputCtx, pState, pId, pOption, Min, Max, *pRect, Options);
}

int CMenus::DoButtonLineSize_Menu(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, float ButtonLineSize, bool Fake, const char *pImageName, int Corners, float Rounding, float FontFactor, ColorRGBA Color, float RequestedFontSize)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	CUIRect Text = *pRect;

	ui_widget::SButtonSurfaceOptions Options;
	Options.m_Enabled = !Fake && Checked >= 0;
	Options.m_Selected = Checked > 0;
	Options.m_Corners = Corners;
	Options.m_Radius = Rounding;
	Color = ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pButtonContainer, *pRect, Options);
	CUiScopedSurfaceText SurfaceText(TextRender(), Color);

	Text.HMargin((Text.h - ButtonLineSize) / 2.0f, &Text);
	Text.HMargin(pRect->h >= 20.0f ? 2.0f : 1.0f, &Text);
	Text.HMargin((Text.h * FontFactor) / 2.0f, &Text);
	const float EffectiveFontSize = RequestedFontSize > 0.0f ? RequestedFontSize : CurrentSettingsContentMetrics().m_BodySize;
	if(RequestedFontSize > 0.0f)
		DoTClientLabel(Ui(), &Text, pText, EffectiveFontSize, TEXTALIGN_MC);
	else
		Ui()->DoLabel(&Text, pText, EffectiveFontSize, TEXTALIGN_MC);

	if(Fake)
		return 0;

	return Ui()->DoButtonLogic(pButtonContainer, Checked, pRect, BUTTONFLAG_LEFT);
}

void CMenus::RenderFontIcon(const CUIRect Rect, const char *pText, float Size, int Align) const
{
	TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
	TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING);
	Ui()->DoLabel(&Rect, pText, Size, Align);
	TextRender()->SetRenderFlags(0);
	TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
}

void CMenus::RenderFontIcon_QmIcon(const CUIRect Rect, EQmIcon Icon, const char *pFallbackIcon, float Size, int Align) const
{
	// 图集优先；图集未就绪时 DoLabel_QmIcon 内部回退到 pFallbackIcon 字形。
	Ui()->DoLabel_QmIcon(&Rect, Icon, pFallbackIcon, Size, Align);
}

int CMenus::DoButtonNoRect_FontIcon(CButtonContainer *pButtonContainer, const char *pText, int Checked, const CUIRect *pRect, int Corners) const
{
	return ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), pButtonContainer, EQmIcon::COUNT, pText, Checked, *pRect, BUTTONFLAG_LEFT, Corners, true, std::nullopt, true);
}

int CMenus::DoButtonNoRect_QmIcon(CButtonContainer *pButtonContainer, EQmIcon Icon, const char *pFallbackIcon, int Checked, const CUIRect *pRect, int Corners) const
{
	return ui_widget::DoIconButton(ui_widget::ControlContext(Ui()), pButtonContainer, Icon, pFallbackIcon, Checked, *pRect, BUTTONFLAG_LEFT, Corners, true, std::nullopt, true);
}
