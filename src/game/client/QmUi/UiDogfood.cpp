// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "UiDogfood.h"

#if defined(QMCLIENT_DEV_BUILD)
#include "QmToast.h"
#include "SecondaryPanel.h"
#include "SettingsCard.h"
#include "UiButtons.h"
#include "UiForms.h"
#include "UiNavigation.h"
#include "UiOverlays.h"
#include "UiSurfaceText.h"
#include "UiTheme.h"
#include "UiTokens.h"

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/components/menus.h>
#include <game/client/lineinput.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_rect.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <array>

namespace
{
	constexpr int COLUMN_COUNT = 2;
	constexpr int TAB_COUNT = 3;

	std::array<CButtonContainer, COLUMN_COUNT> s_aPrimaryBtn;
	std::array<CButtonContainer, COLUMN_COUNT> s_aSecondaryBtn;
	std::array<CButtonContainer, COLUMN_COUNT> s_aDisabledBtn;
	std::array<CButtonContainer, COLUMN_COUNT> s_aIconBtn;
	std::array<CLineInputBuffered<128>, COLUMN_COUNT> s_aTextField;
	std::array<CLineInputBuffered<128>, COLUMN_COUNT> s_aClearableTextField;
	std::array<CLineInputBuffered<128>, COLUMN_COUNT> s_aSearchField;
	std::array<bool, COLUMN_COUNT> s_aToggleOn = {true, true};
	std::array<bool, COLUMN_COUNT> s_aToggleOff = {false, false};
	std::array<float, COLUMN_COUNT> s_aSliderValue = {0.4f, 0.4f};
	std::array<int, COLUMN_COUNT> s_aTabActive = {0, 0};
	std::array<std::array<CButtonContainer, TAB_COUNT>, COLUMN_COUNT> s_aaTabButtons;
	std::array<int, COLUMN_COUNT> s_aListSelected = {1, 1};
	std::array<CButtonContainer, COLUMN_COUNT> s_aModalOpenBtn;
	std::array<CButtonContainer, COLUMN_COUNT> s_aTooltipBtn;
	std::array<CButtonContainer, COLUMN_COUNT> s_aToastBtn;
	CScrollRegion s_DogfoodScrollRegion;

	struct SDogfoodModalContext : public SPopupMenuId
	{
		IUiContext m_Ctx;
		CButtonContainer m_CloseButton;
		CButtonContainer m_OkButton;
		ui_widget::SSecondaryPanelLabel m_Title;
	};
	SDogfoodModalContext s_DogfoodModal;

	CUi::EPopupMenuFunctionResult DrawDogfoodModal(void *pContext, CUIRect View, bool Active)
	{
		auto *pModal = static_cast<SDogfoodModalContext *>(pContext);
		IUiContext Ctx = pModal->m_Ctx;
		if(Ctx.m_pUi == nullptr || Ctx.m_pTextRender == nullptr)
			return CUi::POPUP_CLOSE_CURRENT;

		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		Ctx.m_pTheme = &Theme;
		CUiScopedSurfaceText SurfaceText(Ctx.m_pTextRender, Theme.m_Surface);
		ui_widget::CSecondaryPanel Panel(Ctx, View, Active, ui_widget::ResolveSecondaryPanelMetrics(Ctx.m_pUi->Screen()->w), {});
		if(Panel.Header(pModal->m_Title, pModal->m_CloseButton, Localize("Preview")))
			return CUi::POPUP_CLOSE_CURRENT;

		const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Ctx.m_pUi->Screen()->w);
		CUIRect Content = Panel.ContentRect();
		CUIRect Body, ButtonRow;
		Content.HSplitBottom(Metrics.m_ButtonHeight, &Body, &ButtonRow);
		Body.HSplitBottom(Metrics.m_LineSpacing, &Body, nullptr);
		if(Body.w > 0.0f && Body.h > 0.0f)
		{
			SLabelProperties Props;
			Props.m_MaxWidth = Body.w;
			Props.m_LineSpacing = Metrics.m_LineSpacing;
			Ctx.m_pUi->DoLabel(&Body, Localize("Press ESC to close. Watch the scale-in spring on open."), Metrics.m_BodySize, TEXTALIGN_TL, Props);
		}

		const float UiScale = Ctx.m_UiScale > 0.0f ? Ctx.m_UiScale : 1.0f;
		const float OkWidth = std::min(ButtonRow.w, 120.0f * UiScale);
		CUIRect OkRect;
		ButtonRow.VSplitRight(OkWidth, &ButtonRow, &OkRect);
		if(ui_widget::PrimaryButton(Ctx, &pModal->m_OkButton, Localize("Close"), OkRect, !Active) ||
			(Active && Ctx.m_pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE)))
			return CUi::POPUP_CLOSE_CURRENT;
		return CUi::POPUP_KEEP_OPEN;
	}
} // namespace

void RenderQmUiDogfood(const IUiContext &Ctx, const CUIRect &Rect)
{
	if(Ctx.m_pUi == nullptr)
		return;

	// Header strip 走统一页面标题组件与 Token。
	CUIRect Header, Body;
	Rect.HSplitTop(ui_token::page_title::HEIGHT, &Header, &Body);
	ui_widget::PageTitle(Ctx, Header, Localize("feat-003 dogfood: tokens + 12 widgets"));

	const char *apTabLabels[] = {Localize("Overview"), Localize("Forms"), Localize("Data")};
	const char *pItemLabel = Localize("Item");
	// 设置页统一外层滚动：与设置页同一套 SETTINGS_OUTER 策略，接入
	// qm_ui_scroll_feel / qm_ui_scroll_step / qm_ui_smooth_scroll_time 与滚轮归属。
	const float UiScale = Ctx.m_UiScale > 0.0f ? Ctx.m_UiScale : 1.0f;
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, UiScale, 0.0f);
	const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	const bool ScrollActive = !Ctx.m_pUi->MeasurementOnly();
	if(ScrollActive)
		s_DogfoodScrollRegion.Begin(&Body, &ScrollParams);

	// Two columns: 1x and 0.78x to verify UiScale-style downscale
	CUIRect ColLeft, ColRight;
	Body.VSplitMid(&ColLeft, &ColRight);
	const float ColumnGap = ui_token::spacing::LG;
	ColLeft.VSplitRight(ColumnGap * 0.5f, &ColLeft, nullptr);
	ColRight.VSplitLeft(ColumnGap * 0.5f, nullptr, &ColRight);

	auto RenderColumn = [&](const CUIRect &Col, float Scale, int Column) {
		const float RowH = (ui_token::settings::ROW_HEIGHT + ui_token::spacing::SM) * Scale;
		const float Gap = ui_token::spacing::SM * Scale;
		const float CardContentHeight = 13.0f * RowH + 10.0f * Gap + 6.0f;

		auto DrawRows = [&](CUIRect Content) {
			CUIRect Row;

			// Row 1: Primary + Secondary buttons
			Content.HSplitTop(RowH, &Row, &Content);
			{
				CUIRect L, R;
				Row.VSplitMid(&L, &R);
				L.VSplitRight(Gap * 0.5f, &L, nullptr);
				R.VSplitLeft(Gap * 0.5f, nullptr, &R);
				ui_widget::PrimaryButton(Ctx, &s_aPrimaryBtn[Column], Localize("Primary"), L);
				ui_widget::SecondaryButton(Ctx, &s_aSecondaryBtn[Column], Localize("Secondary"), R);
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 2: Disabled + Icon button
			Content.HSplitTop(RowH, &Row, &Content);
			{
				CUIRect L, R;
				Row.VSplitMid(&L, &R);
				L.VSplitRight(Gap * 0.5f, &L, nullptr);
				R.VSplitLeft(Gap * 0.5f, nullptr, &R);
				ui_widget::PrimaryButton(Ctx, &s_aDisabledBtn[Column], Localize("Disabled"), L, true);
				ui_widget::IconButton(Ctx, &s_aIconBtn[Column], EQmIcon::STAR, FontIcons::FONT_ICON_STAR, R);
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 3: TextField
			Content.HSplitTop(RowH, &Row, &Content);
			ui_widget::SInputFieldOptions TextOptions;
			TextOptions.m_pPlaceholder = Localize("Type something...");
			TextOptions.m_FontSize = ui_token::font::BODY * Scale;
			ui_widget::InputField(Ctx, &s_aTextField[Column], Row, TextOptions);
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 4: 带清除按钮的输入框
			Content.HSplitTop(RowH, &Row, &Content);
			ui_widget::SInputFieldOptions ClearableOptions;
			ClearableOptions.m_pPlaceholder = Localize("Clearable text...");
			ClearableOptions.m_Clearable = true;
			ClearableOptions.m_FontSize = ui_token::font::BODY * Scale;
			ui_widget::InputField(Ctx, &s_aClearableTextField[Column], Row, ClearableOptions);
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 5: 搜索输入框
			Content.HSplitTop(RowH, &Row, &Content);
			ui_widget::SInputFieldOptions SearchOptions;
			SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
			SearchOptions.m_Clearable = true;
			// 两列共用快捷键，保持右列为焦点目标。
			if(Column == COLUMN_COUNT - 1 && !Ctx.m_pUi->IsPopupOpen())
			{
				const CUIRect VisibleSearch = Row.Intersection(*Ctx.m_pUi->ClipArea());
				SearchOptions.m_SearchHotkeyEnabled = VisibleSearch.w > 0.0f && VisibleSearch.h > 0.0f;
			}
			SearchOptions.m_FontSize = ui_token::font::BODY * Scale;
			ui_widget::InputField(Ctx, &s_aSearchField[Column], Row, SearchOptions);
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 6: Two toggles
			Content.HSplitTop(RowH, &Row, &Content);
			{
				CUIRect L, R;
				Row.VSplitMid(&L, &R);
				L.VSplitRight(Gap * 0.5f, &L, nullptr);
				R.VSplitLeft(Gap * 0.5f, nullptr, &R);
				ui_widget::Toggle(Ctx, &s_aToggleOn[Column], &s_aToggleOn[Column], L);
				ui_widget::Toggle(Ctx, &s_aToggleOff[Column], &s_aToggleOff[Column], R);
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 7: Slider
			Content.HSplitTop(RowH, &Row, &Content);
			ui_widget::Slider(Ctx, &s_aSliderValue[Column], &s_aSliderValue[Column], 0.0f, 1.0f, Row, "");
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 8: 当前胶囊页签
			Content.HSplitTop(RowH, &Row, &Content);
			{
				CUIRect TabsRow;
				Row.HSplitBottom(2.0f, &TabsRow, nullptr);
				std::array<CUIRect, TAB_COUNT> aTabSlots;
				const float TabWidth = Row.w / static_cast<float>(TAB_COUNT);
				for(int i = 0; i < TAB_COUNT; ++i)
					aTabSlots[static_cast<size_t>(i)] = {Row.x + TabWidth * static_cast<float>(i), TabsRow.y, TabWidth, TabsRow.h};
				ui_widget::SCapsuleTabBarStyle Style;
				Style.m_IndicatorColor = Ctx.m_pTheme != nullptr ? Ctx.m_pTheme->m_Accent : ui_token::color::ACCENT_PRIMARY;
				const uint64_t GroupId = MakeUiScopeHash(Column == 0 ? "qm_ui_dogfood_tabs_native" : "qm_ui_dogfood_tabs_scaled");
				s_aTabActive[Column] = ui_widget::CapsuleTabBar(Ctx, GroupId, aTabSlots.data(), TAB_COUNT, s_aTabActive[Column], Style);
				for(int i = 0; i < TAB_COUNT; ++i)
				{
					const bool Checked = s_aTabActive[Column] == i;
					if(Ctx.m_pMenus != nullptr)
						Ctx.m_pMenus->DoButton_MenuTab(&s_aaTabButtons[Column][static_cast<size_t>(i)], apTabLabels[i], Checked, &aTabSlots[static_cast<size_t>(i)], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 10.0f, nullptr, nullptr, -1.0f, true);
					else
					{
						SLabelProperties Props;
						Props.m_DisallowNewline = true;
						Props.m_MaxWidth = aTabSlots[static_cast<size_t>(i)].w;
						Props.m_EllipsisAtEnd = true;
						Ctx.m_pUi->DoLabel(&aTabSlots[static_cast<size_t>(i)], apTabLabels[i], ui_token::font::BODY * Scale, TEXTALIGN_MC, Props);
					}
				}
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Rows 9-11: List items
			for(int i = 0; i < 3; ++i)
			{
				Content.HSplitTop(RowH, &Row, &Content);
				char aLabel[32];
				str_format(aLabel, sizeof(aLabel), "%s %d", pItemLabel, i + 1);
				ui_widget::SListItemProps ItemProps;
				ItemProps.m_Selected = (s_aListSelected[Column] == i);
				ItemProps.m_pTrailingText = (i == 1) ? Localize("new") : nullptr;
				if(ui_widget::ListItem(Ctx, (const void *)(uintptr_t)(0x100 + Column * 0x100 + i), aLabel, Row, ItemProps))
					s_aListSelected[Column] = i;
				Content.HSplitTop(2.0f, nullptr, &Content);
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 10: SecondaryPanel 弹窗 + Tooltip target
			Content.HSplitTop(RowH, &Row, &Content);
			{
				CUIRect L, R;
				Row.VSplitMid(&L, &R);
				L.VSplitRight(Gap * 0.5f, &L, nullptr);
				R.VSplitLeft(Gap * 0.5f, nullptr, &R);
				if(ui_widget::PrimaryButton(Ctx, &s_aModalOpenBtn[Column], Localize("Open modal"), L))
				{
					s_DogfoodModal.m_Ctx = Ctx;
					const float Width = 360.0f;
					const float Height = 180.0f;
					SPopupMenuProperties PopupProps = ui_widget::SecondaryPanelProperties();
					// dogfood 的内容矩形可能只是整屏的一部分，按内容区居中而不是整屏居中。
					PopupProps.m_CenterInViewport = false;
					Ctx.m_pUi->DoPopupMenu(&s_DogfoodModal, Rect.x + (Rect.w - Width) * 0.5f, Rect.y + (Rect.h - Height) * 0.5f, Width, Height, &s_DogfoodModal, DrawDogfoodModal, PopupProps);
				}
				ui_widget::SecondaryButton(Ctx, &s_aTooltipBtn[Column], Localize("Hover for tooltip"), R);
				ui_widget::Tooltip(Ctx, &s_aTooltipBtn[Column], R, Localize("This tooltip is provided by ui_widget::Tooltip — a thin shim over CTooltips."));
			}
			Content.HSplitTop(Gap, nullptr, &Content);

			// Row 11: Toast trigger
			Content.HSplitTop(RowH, &Row, &Content);
			if(ui_widget::SecondaryButton(Ctx, &s_aToastBtn[Column], Localize("Show toast"), Row))
				qm_ui::Toast(EQmToastKind::INFO, Localize("Toast uses UiTokens + QmMotion slide"));
		};

		SSettingsCardSpec CardSpec;
		CardSpec.m_pTitle = Scale > 0.9f ? Localize("Native scale (1.0)") : Localize("Downscaled (0.78)");
		SSettingsCardVisualState CardState;
		SSettingsCardDeckVisualOptions VisualOptions;
		VisualOptions.m_HasWidthButton = false;
		IUiContext CardCtx = Ctx;
		CardCtx.m_UiScale = Scale;
		const SSettingsCardFrame CardFrame = SettingsCard(CardCtx, Col, CardSpec, CardState, VisualOptions, [&](float ContentWidth) {
					(void)ContentWidth;
					return CardContentHeight; }, [&](CUIRect Content) { DrawRows(Content); });
		if(ScrollActive)
			(void)s_DogfoodScrollRegion.AddRect(CardFrame.m_Rect);
	};

	RenderColumn(ColLeft, 1.0f, 0);
	RenderColumn(ColRight, 0.78f, 1);
	if(ScrollActive)
		s_DogfoodScrollRegion.End();
}
#endif // QMCLIENT_DEV_BUILD
