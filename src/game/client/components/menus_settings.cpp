/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "countryflags.h"
#include "menus.h"
#include "skins.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/perf_timer.h>
#include <base/system.h>

#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/external/tinyexpr.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/shared/protocol7.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/updater.h>

#include <generated/protocol.h>

#include <game/client/QmUi/ColorPickerColor.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmColorGradient.h>
#include <game/client/QmUi/QmIconSwap.h>
#include <game/client/QmUi/QmListEntryAnimation.h>
#include <game/client/QmUi/QmLocalizedLabels.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsIconOptions.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsSearchReveal.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeMetrics.h>
#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/components/qmclient/tee_color_code.h>
#include <game/client/components/qmclient/tee_hue_cycle.h>
#include <game/client/components/qmclient/tee_skin_apply.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace std::chrono_literals;

namespace
{

	bool PerfDebugEnabled()
	{
		return QmPerfEnabled();
	}

	int64_t PerfDebugStartTime()
	{
		return PerfDebugEnabled() ? time_get() : 0;
	}

	double PerfDebugElapsedMs(int64_t StartTime)
	{
		if(StartTime == 0)
			return 0.0;
		return (time_get() - StartTime) * 1000.0 / time_freq();
	}

	void LogPerfStage(IClient *pClient, const char *pStage, const double DurationMs, const bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

}

namespace
{

	CScrollRegion gs_LanguageScrollRegion;
	std::array<unsigned char, QM_LANGUAGE_ROW_CACHE_CAPACITY> gs_aLanguageRowIds{};
	float gs_LanguageLabelWidth = -1.0f;
	float gs_LanguageLabelFontSize = -1.0f;
	STextContainerLayout gs_LanguageTextLayout;
	bool gs_LanguagePageCacheComplete = false;

	char gs_aLanguageCacheLanguageFile[IO_MAX_PATH_LENGTH] = {};

	void LayoutLanguagePageBaseRects(float MainViewWidth, CUIRect &List)
	{
		CUIRect MainView;
		MainView.x = 0.0f;
		MainView.y = 0.0f;
		MainView.w = MainViewWidth;
		MainView.h = 600.0f;
		List = MainView;
	}

	// 语言页列表的行与容器几何：预热缓存（PrepareLanguagePageCache）与逐帧绘制
	// 共用这一组事实，避免「测量一套、绘制另一套」让文字容器的尺寸键每帧都对不上。
	// LabelWidth 只依赖列表宽度与字号、不依赖容器高度——预热缓存只拿得到宽度，
	// 缓存键必须能只由宽度复现，否则缓存会永久失效、每帧重建文字容器。
	struct SLanguageListRowLayout
	{
		float m_RowHeight = 0.0f;
		float m_RowSpacing = 0.0f;
		float m_RowInsetX = 0.0f;
		float m_FlagWidth = 0.0f;
		// 胶囊行右侧恒定为滚动条列让出的宽度：细轨 + 外边距 + 行与轨道之间的缝，
		// 与 CListBox 胶囊行的 m_RowReserveRight 同一条公式；滚动条显隐都不改变行宽。
		float m_RowReserveRight = 0.0f;
		// 容器内边距：行胶囊不贴容器圆角，选中/悬浮填充不会从容器圆角外侧溢出去
		// （实机反馈：最后一行的高亮与容器下缘粘在一起）。按行高分档，与 CListBox
		// 的自动内边距同一条 token，手绘列表也走同一档，不和组件列表各写一套。
		float m_ContainerPadding = 0.0f;
	};

	SLanguageListRowLayout ResolveLanguageListRowLayout(const SSettingsContentMetrics &Metrics)
	{
		SLanguageListRowLayout Layout;
		Layout.m_RowHeight = Metrics.m_ListRowHeight;
		// 行距只取列表 token 的半档：与 CListBox 胶囊行（图形页分辨率列表、
		// Tee 队列/预设）同一数值，行与行之间只留一条读得出的缝。
		Layout.m_RowSpacing = ui_token::list::ROW_SPACING;
		// 行内左右内退与弹层条目同源（max(8, 字号 × 0.75)），文字不再贴着胶囊边缘。
		Layout.m_RowInsetX = ui_token::list::RowInsetX(Metrics.m_BodySize);
		// 国旗仍占两倍行高的宽度（现有比例），文字紧随其后。
		Layout.m_FlagWidth = Layout.m_RowHeight * 2.0f;
		// 滚动条统一成列表胶囊行的细轨：粗细/外边距都取列表 token（设置页内层策略
		// 自带的那一档比列表粗），轨道贴边的那一列再整体让给胶囊行。
		Layout.m_RowReserveRight = ui_token::list::SCROLLBAR_WIDTH + ui_token::list::SCROLLBAR_MARGIN + ui_token::list::SCROLLBAR_ROW_GAP;
		// 容器内边距只由行高决定，与容器高度无关：所以它不影响「只按宽度可复现」的
		// 缓存键，预热缓存与逐帧绘制的文字宽度仍然一致。
		Layout.m_ContainerPadding = ui_token::list::ContainerPadding(Layout.m_RowHeight);
		return Layout;
	}

	// 行矩形：整行包含胶囊背景、命中区和行距之间的行宽；先按容器内边距左右各内退一档
	// （选中/悬浮填充不压容器圆角），再恒定预留滚动条列，滚动条出现/消失时文字宽度
	// 不横跳，缓存键也随之稳定。
	CUIRect LanguageListRowRect(const CUIRect &ListRect, const SLanguageListRowLayout &Layout)
	{
		CUIRect RowRect = ListRect;
		const float PaddingX = std::min(Layout.m_ContainerPadding, RowRect.w * 0.5f);
		RowRect.x += PaddingX;
		RowRect.w = std::max(0.0f, RowRect.w - 2.0f * PaddingX);
		RowRect.w = std::max(0.0f, RowRect.w - Layout.m_RowReserveRight);
		return RowRect;
	}

	// 行内容区：整行按行内退左右各让一段，国旗与文字整体右移（相对位置不变）。
	CUIRect LanguageListRowContentRect(const CUIRect &RowRect, const SLanguageListRowLayout &Layout)
	{
		CUIRect Content = RowRect;
		Content.x += Layout.m_RowInsetX;
		Content.w = std::max(0.0f, Content.w - 2.0f * Layout.m_RowInsetX);
		return Content;
	}

	float LanguageListLabelWidth(const CUIRect &ListRect, const SSettingsContentMetrics &Metrics)
	{
		const SLanguageListRowLayout Layout = ResolveLanguageListRowLayout(Metrics);
		const CUIRect Content = LanguageListRowContentRect(LanguageListRowRect(ListRect, Layout), Layout);
		return std::max(0.0f, Content.w - Layout.m_FlagWidth);
	}

	// 可见行数 = 容器可用高度能完整容纳的行数（首行之前、末行之后都不留行距）。
	// 容器高度再严格按「可见行数 × 行高 + (可见行数 - 1) × 行距」反推，首/末行
	// 胶囊因此不会被容器圆角或卡片裁剪切掉一角。
	// 可用高度里已经含了卡片测高留出的两档内边距（ResolveSettingsGeneralLanguageListGeometry），
	// 行数按同一条公式从它推导，内边距不会换掉一行。
	int ResolveLanguageListVisibleRows(const float AvailableHeight, const int ItemCount, const SLanguageListRowLayout &Layout)
	{
		if(ItemCount <= 0 || AvailableHeight <= 0.0f || Layout.m_RowHeight <= 0.0f)
			return 0;
		const float RowPitch = Layout.m_RowHeight + Layout.m_RowSpacing;
		const int FitRows = (int)std::floor((AvailableHeight + Layout.m_RowSpacing) / RowPitch);
		return std::clamp(FitRows, 1, ItemCount);
	}

	// 手绘列表的容器几何：容器高度 = 可见行内容 + 上下两档内边距，行区整体在内边距
	// 内侧排版。公式与 CListBox::DoStart 完全一致（先按 PaddedRowsHeight 收敛，再取
	// 富余的一半作为纵向内边距），父矩形比测高更矮时只吃富余，绝不因此少画一行。
	struct SLanguageListContainer
	{
		float m_Height = 0.0f;
		float m_PaddingY = 0.0f;
	};

	SLanguageListContainer ResolveLanguageListContainer(const float AvailableHeight, const int VisibleRows, const SLanguageListRowLayout &Layout)
	{
		SLanguageListContainer Container;
		const float RowContentHeight = ui_token::list::RowsHeight(VisibleRows, Layout.m_RowHeight, Layout.m_RowSpacing);
		Container.m_Height = std::min(ui_token::list::PaddedRowsHeight(VisibleRows, Layout.m_RowHeight, Layout.m_RowSpacing, Layout.m_ContainerPadding), std::max(0.0f, AvailableHeight));
		Container.m_PaddingY = std::max(0.0f, (Container.m_Height - RowContentHeight) * 0.5f);
		return Container;
	}

	bool UseLanguagePageCache()
	{
		return g_Localization.LanguageSelectionRowCount() <= (int)QM_LANGUAGE_ROW_CACHE_CAPACITY;
	}
	// 内置英语在索引里没有文件名；空 TextId 无法进入文本计划，会每帧报
	// missing_descriptor。给默认语言一个稳定 id，其余语言仍用文件名。
	const char *LanguageRowTextId(const CLanguage &Language)
	{
		return Language.m_Filename.empty() ? "language-default" : Language.m_Filename.c_str();
	}
	// 语言选择列表最前面的「跟随系统语言」行：固定文本 id 与按钮 id。
	constexpr const char *LANGUAGE_SYSTEM_ROW_TEXT_ID = "language-system";
	constexpr const char *LANGUAGE_SYSTEM_ROW_BUTTON_ID = "language-system-row";

	const char *SettingsPageName(const int Page)
	{
		switch(Page)
		{
		case CMenus::SETTINGS_LANGUAGE: return "language";
		case CMenus::SETTINGS_GENERAL: return "general";
		case CMenus::SETTINGS_PLAYER: return "player";
		case CMenus::SETTINGS_TEE: return "tee";
		case CMenus::SETTINGS_APPEARANCE: return "appearance";
		case CMenus::SETTINGS_CONTROLS: return "controls";
		case CMenus::SETTINGS_GRAPHICS: return "graphics";
		case CMenus::SETTINGS_SOUND: return "sound";
		case CMenus::SETTINGS_DDNET: return "ddnet";
		case CMenus::SETTINGS_ASSETS: return "assets";
		case CMenus::SETTINGS_TCLIENT: return "tclient";
		case CMenus::SETTINGS_QMCLIENT: return "qmclient";
		case CMenus::SETTINGS_SEARCH: return "search";
		case CMenus::SETTINGS_PROFILES: return "profiles";
		case CMenus::SETTINGS_CONFIGS: return "configs";
		case CMenus::SETTINGS_CONTRIBUTORS: return "contributors";
#if defined(QMCLIENT_DEV_BUILD)
		case CMenus::SETTINGS_DOGFOOD: return "dogfood";
#endif
		default: return "unknown";
		}
	}

	void LogSettingsSectionPerf(IClient *pClient, int Page, int Tab, const char *pSectionId, double DurationMs, const char *pDirtyReason, int TextNew, int TextReused)
	{
		char aPayload[256];
		char aTab[16];
		const char *pTab = nullptr;
		if(Tab >= 0)
		{
			str_format(aTab, sizeof(aTab), "%d", Tab);
			pTab = aTab;
		}
		const char *pPageName = SettingsPageName(Page);
		str_format(aPayload, sizeof(aPayload), "event=section page=%s section=%s dur_ms=%.3f visible=%d dirty=%s text_new=%d text_reused=%d",
			pPageName, pSectionId != nullptr ? pSectionId : "unknown", DurationMs, 1, pDirtyReason != nullptr ? pDirtyReason : "unknown", TextNew, TextReused);
		QmPerfLogPayload("perf/section", aPayload, pClient, pPageName, pTab);
	}

}

void CMenus::ClearSettingsLanguageRowCache()
{
	gs_LanguageLabelWidth = -1.0f;
	gs_LanguageLabelFontSize = -1.0f;
	gs_LanguagePageCacheComplete = false;
	gs_aLanguageCacheLanguageFile[0] = '\0';
}

void CMenus::RenderSettingsGeneral(CUIRect MainView)
{
	CPerfTimer RenderTimer;
	CScopedSettingsTextPerfStats TextStats(this);
	const SSettingsContentMetrics GeneralMetrics = ResolveSettingsContentMetrics(MainView.w);
	const float UiScale = GeneralMetrics.m_UiScale;
	const SSettingsPageLayoutFrame GeneralPage = SettingsPageLayout(MainView, UiScale);
	const IUiContext GeneralCardCtx = SettingsUiContext("settings_general", UiScale);
	const SSettingsCardDeckVisualOptions GeneralVisualOptions = SettingsCardDeckVisualOptions();
	static CScrollRegion s_GeneralSettingsScrollRegion;
	const bool RenderOnly = Ui()->RenderOnly();
	qm_card_catalog::SQmCardBuildContext CardBuild;
	CardBuild.m_pMenus = this;
	CardBuild.m_ReadOnly = RenderOnly;
	CardBuild.m_Page = GeneralPage;
	CardBuild.m_Metrics = GeneralMetrics;
	CardBuild.m_UiContext = GeneralCardCtx;
	const auto BuildDefinitions = [CardBuild](std::vector<SSettingsCardDefinition> &vCards) {
		qm_card_catalog::BuildCards(CardBuild, qm_card_catalog::CatalogPageStableIds("general"), vCards);
	};
	const uint64_t GeneralToggleMask = qm_card_catalog::GeneralMeasureContentRevision();
	const uint64_t GeneralLayoutRevision = ResolveSettingsGeneralLayoutRevision(RenderOnly, GeneralToggleMask, MainView.h, g_Localization.LanguageSelectionRowCount(), (int)GameClient()->m_MenuBackground.GetThemes().size());
	const uint64_t DefinitionsRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, GeneralLayoutRevision);

	const SQmScrollRequest ScrollRequest{EQmScrollProfile::SETTINGS_OUTER};
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest, UiScale, 0.0f);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	CQmScrollState &ScrollState = s_GeneralSettingsScrollRegion.State();
	// Deck 通过同一个 region 消费该状态；显式取得它以固定页面唯一的滚动状态所有权。
	(void)ScrollState;
	SSettingsCardDeckInput InputState;
	InputState.m_MouseX = Ui()->MouseX();
	InputState.m_MouseY = Ui()->MouseY();
	InputState.m_MousePressed = Ui()->MouseButtonClicked(0);
	InputState.m_MouseDown = Ui()->MouseButton(0);
	InputState.m_MouseReleased = !InputState.m_MouseDown && Ui()->LastMouseButton(0);
	InputState.m_CtrlPressed = Input()->ModifierIsPressed();
	InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
	const SSettingsCardDeckResult DeckResult = SettingsCardDeckForRenderPass().RenderCached(GeneralCardCtx, GeneralPage, "general", DefinitionsRevision, BuildDefinitions, SettingsCardOrderModelForRenderPass(), Ui()->MeasurementOnly() ? nullptr : &s_GeneralSettingsScrollRegion, InputState, SettingsCardMotionSpec(), GeneralVisualOptions);
	if(!RenderOnly && DeckResult.m_OrderChanged)
		SaveSettingsCardOrderModel();

	LogSettingsSectionPerf(Client(), SETTINGS_GENERAL, -1, "general_page", RenderTimer.ElapsedMs(), "static_text", TextStats.Stats().m_New, TextStats.Stats().m_Reused);
	LogPerfStage(Client(), "general_page_total", RenderTimer.ElapsedMs(), false, "page=general");
}

void CMenus::SetNeedSendInfo()
{
	SetNeedSendInfo(m_Dummy);
}

void CMenus::SetNeedSendInfo(bool Dummy)
{
	bool &NeedSendInfo = Dummy ? m_NeedSendDummyinfo : m_NeedSendinfo;
	NeedSendInfo = true;
}

CUi::EPopupMenuFunctionResult CMenus::PopupSettingsCountrySelection(void *pContext, CUIRect View, bool Active)
{
	SPopupSettingsCountrySelectionContext *pPopupContext = static_cast<SPopupSettingsCountrySelectionContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;
	CUi *pUi = pMenus->Ui();

	static CListBox s_ListBox;
	static int64_t s_PopupOpenTime = 0;
	static std::string s_LastFilter;
	s_ListBox.SetActive(Active);
	s_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
	s_ListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_GRID);
	// 选中填充（主题选中色）与悬停填充由 CListBox 的胶囊格轨道统一绘制，与下拉弹层
	// 条目同源；这里不再覆盖颜色，也不补描边。多列网格也走胶囊格：行距、左右内退
	// 与单列胶囊行同一套，圆角由调用点显式传给 DoNextItem（组件对 ItemsPerRow > 1
	// 默认仍取小圆角）。行距并进行高：组件自动行距在 ItemsPerRow > 1 时按每个格子
	// 推进一次，网格行距会随列数放大；这里自己按行步进，滚动条高度才和实际行位一致。
	const float FlagCellHeight = 44.0f;
	const float FlagCellStep = FlagCellHeight + ui_token::list::ROW_SPACING;
	const float FlagCellRadius = ui_token::list::RowRadius(FlagCellHeight);
	s_ListBox.SetCapsuleRows(ui_token::font::SMALL);
	// 容器内边距：与列表同一能力，格子与弹层容器四边留白。
	s_ListBox.SetContainerPadding(ui_token::list::ContainerPadding(FlagCellHeight));
	s_ListBox.DoAutoSpacing(0.0f);
	s_ListBox.SetItemSelectionInset(ui_token::list::ROW_SPACING * 0.5f);

	if(pPopupContext->m_New)
	{
		pPopupContext->m_New = false;
		pPopupContext->m_FilterInput.Clear();
		s_ListBox.ScrollToSelected();
		s_PopupOpenTime = time_get();
		s_LastFilter.clear();
	}
	else if(s_LastFilter != pPopupContext->m_FilterInput.GetString())
	{
		s_LastFilter = pPopupContext->m_FilterInput.GetString();
		s_PopupOpenTime = time_get();
	}

	IUiContext HeaderCtx;
	HeaderCtx.m_pUi = pUi;
	static ui_widget::SSecondaryPanelLabel s_Title;
	static CButtonContainer s_CloseButton;
	ui_widget::CSecondaryPanel Panel(HeaderCtx, View, Active, ui_widget::ResolveSecondaryPanelMetrics(pUi->Screen()->w), {});
	if(Panel.Header(s_Title, s_CloseButton, Localize("Choose country flag")))
		return CUi::POPUP_CLOSE_CURRENT_AND_DESCENDANTS;
	CUIRect SearchRect, GridArea = Panel.ContentRect();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(pUi->Screen()->w);
	GridArea.HSplitTop(Metrics.m_LineHeight, &SearchRect, &GridArea);
	GridArea.HSplitTop(Metrics.m_LineSpacing, nullptr, &GridArea);

	IUiContext SearchCtx;
	SearchCtx.m_pUi = pUi;
	SearchCtx.m_pAnim = &pMenus->GameClient()->UiRuntimeV2()->AnimRuntime();
	SearchCtx.m_pTree = &pMenus->GameClient()->UiRuntimeV2()->Tree();
	SearchCtx.m_ScopeHash = MakeUiScopeHash("settings_country_flag_popup_search");
	SearchCtx.m_FrameDt = pMenus->GameClient()->UiRuntimeV2()->FrameDt();
	ui_widget::SInputFieldOptions SearchOptions;
	SearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	SearchOptions.m_pPlaceholder = Localize("Search country flag…");
	SearchOptions.m_Clearable = true;
	ui_widget::InputField(SearchCtx, &pPopupContext->m_FilterInput, SearchRect, SearchOptions);

	struct SFilteredFlag
	{
		const CCountryFlags::CCountryFlag *m_pEntry;
		std::optional<std::pair<int, int>> m_Match;
	};
	static std::vector<SFilteredFlag> s_vFiltered;
	s_vFiltered.clear();
	for(size_t i = 0; i < pMenus->GameClient()->m_CountryFlags.Num(); ++i)
	{
		const CCountryFlags::CCountryFlag &Entry = pMenus->GameClient()->m_CountryFlags.GetByIndex(i);
		if(!pPopupContext->m_FilterInput.IsEmpty())
		{
			const char *pMatchEnd = nullptr;
			const char *pMatchStart = str_utf8_find_nocase(Entry.m_aCountryCodeString, pPopupContext->m_FilterInput.GetString(), &pMatchEnd);
			if(pMatchStart != nullptr)
			{
				s_vFiltered.push_back({&Entry, std::make_pair((int)(pMatchStart - Entry.m_aCountryCodeString), (int)(pMatchEnd - pMatchStart))});
			}
		}
		else
		{
			s_vFiltered.push_back({&Entry, std::nullopt});
		}
	}

	const int Columns = std::clamp((int)(GridArea.w / 54.0f), 1, 14);
	int SelectedIndex = -1;
	for(size_t i = 0; i < s_vFiltered.size(); ++i)
	{
		if(s_vFiltered[i].m_pEntry->m_CountryCode == pPopupContext->m_Selection)
		{
			SelectedIndex = (int)i;
			break;
		}
	}

	// 整数行：可见行由可用高度收敛，最后一行完整可见；列表再高也不越出内容区。
	s_ListBox.SetVisibleRowRange(1, std::max(1, (int)std::floor(std::max(0.0f, GridArea.h) / FlagCellStep)));
	s_ListBox.SetDeferredItemFeedback(true);
	s_ListBox.DoStart(FlagCellStep, s_vFiltered.size(), Columns, 1, SelectedIndex, &GridArea, false);
	// 国码文字跟随设置页小字，不再写死 10（窄视口小字会缩到 9，写死就比别处大一号）。
	const float CountryLabelSize = ResolveSettingsContentMetrics(GridArea.w).m_SmallSize;

	for(size_t i = 0; i < s_vFiltered.size(); ++i)
	{
		const SFilteredFlag &Filtered = s_vFiltered[i];
		const CCountryFlags::CCountryFlag *pEntry = Filtered.m_pEntry;
		const bool IsSelected = pEntry->m_CountryCode == pPopupContext->m_Selection;
		const CListboxItem Item = s_ListBox.DoNextItem(pEntry, IsSelected, FlagCellRadius);
		if(!Item.m_Visible)
			continue;

		const CUIRect CellContent = Item.m_ContentRect;
		CUIRect FlagRect, Label;
		CellContent.HMargin(5.0f, &FlagRect);
		FlagRect.HSplitBottom(12.0f, &FlagRect, &Label);
		Label.HSplitTop(2.0f, nullptr, &Label);
		const float FlagWidth = std::min(CellContent.w, FlagRect.h * 2.0f);
		const float FlagHeight = FlagWidth * 0.5f;
		FlagRect = {CellContent.x + (CellContent.w - FlagWidth) * 0.5f, FlagRect.y + (FlagRect.h - FlagHeight) * 0.5f, FlagWidth, FlagHeight};
		int64_t FlagAnimStartTime = s_PopupOpenTime;
		if(s_PopupOpenTime > 0)
		{
			const int Col = (int)(i % Columns);
			const int Row = (int)(i / Columns) % 6;
			const float StaggerDelay = Col * 0.006f + Row * 0.015f;
			FlagAnimStartTime = s_PopupOpenTime + (int64_t)(StaggerDelay * time_freq());
		}
		const bool Hovered = Active && pUi->HotItem() == pEntry;
		pMenus->GameClient()->m_CountryFlags.Render(*pEntry, ui_token::color::NEUTRAL_WHITE, FlagRect.x, FlagRect.y, FlagRect.w, FlagRect.h, FlagAnimStartTime, IsSelected || Hovered);

		SLabelProperties Props;
		if(Filtered.m_Match.has_value())
		{
			const auto [MatchStart, MatchLen] = Filtered.m_Match.value();
			Props.m_vColorSplits.emplace_back(MatchStart, MatchLen, ui_token::color::ACCENT_PRIMARY);
		}
		pUi->DoLabel(&Label, pEntry->m_aCountryCodeString, CountryLabelSize, TEXTALIGN_MC, Props);
	}

	const int NewSelected = s_ListBox.DoEnd();
	if(NewSelected >= 0 && (size_t)NewSelected < s_vFiltered.size())
	{
		pPopupContext->m_Selection = s_vFiltered[NewSelected].m_pEntry->m_CountryCode;
	}
	if(s_ListBox.WasItemSelected() || s_ListBox.WasItemActivated())
	{
		if(NewSelected >= 0 && (size_t)NewSelected < s_vFiltered.size() && QmCommitCountrySelection(pPopupContext->m_pCountry, pPopupContext->m_Selection))
		{
			// 只有真正改写玩家/分身国旗时才需要重发玩家信息；身份组合器复用同一弹层，
			// 写的是存档里的身份字段，不能顺手把当前玩家信息再发一遍。
			if(pPopupContext->m_pCountry == &g_Config.m_PlayerCountry || pPopupContext->m_pCountry == &g_Config.m_ClDummyCountry)
			{
				pMenus->SetNeedSendInfo();
				pMenus->m_TeeEntranceStartTime = time_get();
			}
		}
		return CUi::POPUP_CLOSE_CURRENT;
	}

	return CUi::POPUP_KEEP_OPEN;
}

void CMenus::RenderSettingsTeeIdentity(CUIRect MainView, CUIRect *pFlagButton, float BodySize, bool StackFields)
{
	static CLineInput s_NameInput;
	static CLineInput s_ClanInput;
	int *pCountry = nullptr;
	if(!m_Dummy)
	{
		pCountry = &g_Config.m_PlayerCountry;
		s_NameInput.SetBuffer(g_Config.m_PlayerName, sizeof(g_Config.m_PlayerName));
		s_NameInput.SetEmptyText(Client()->PlayerName());
		s_ClanInput.SetBuffer(g_Config.m_PlayerClan, sizeof(g_Config.m_PlayerClan));
	}
	else
	{
		pCountry = &g_Config.m_ClDummyCountry;
		s_NameInput.SetBuffer(g_Config.m_ClDummyName, sizeof(g_Config.m_ClDummyName));
		s_NameInput.SetEmptyText(Client()->DummyName());
		s_ClanInput.SetBuffer(g_Config.m_ClDummyClan, sizeof(g_Config.m_ClDummyClan));
	}

	SSettingsContentMetrics Metrics = CurrentSettingsContentMetrics();
	Metrics.m_InputHeight = StackFields ? Metrics.m_InputHeight : MainView.h;
	const SSettingsTeeIdentityFieldsLayout Fields = ResolveSettingsTeeIdentityFieldsLayout(MainView, Metrics, StackFields);
	CUIRect NameLabel = Fields.m_NameLabel;
	CUIRect NameInputRect = Fields.m_NameInput;
	CUIRect ClanLabel = Fields.m_ClanLabel;
	CUIRect ClanInput = Fields.m_ClanInput;
	CUIRect FlagButton = Fields.m_FlagButton;

	DoSettingsMenuLabel(SETTINGS_TEE, -1, -1, "tee-name-label", &NameLabel, Localize("Name"), BodySize, TEXTALIGN_ML);
	DoSettingsMenuLabel(SETTINGS_TEE, -1, -1, "tee-clan-label", &ClanLabel, Localize("Clan"), BodySize, TEXTALIGN_ML);
	const IUiContext TeeIdentityTextInputCtx = SettingsUiContext("settings_tee_identity_text_inputs", Metrics.m_UiScale);
	if(ui_widget::InputField(TeeIdentityTextInputCtx, &s_NameInput, NameInputRect, Client()->PlayerName(), BodySize, nullptr, true))
		SetNeedSendInfo(m_Dummy);
	if(ui_widget::InputField(TeeIdentityTextInputCtx, &s_ClanInput, ClanInput, "", BodySize, nullptr, true))
		SetNeedSendInfo();

	static CButtonContainer s_FlagButton;
	if(Ui()->DoButtonLogic(&s_FlagButton, 0, &FlagButton, BUTTONFLAG_LEFT))
	{
		static SPopupMenuId s_PopupCountryId;
		static SPopupSettingsCountrySelectionContext s_PopupCountryContext;
		s_PopupCountryContext.m_pMenus = this;
		s_PopupCountryContext.m_pCountry = pCountry;
		s_PopupCountryContext.m_Selection = *pCountry;
		s_PopupCountryContext.m_New = true;
		const SPopupMenuProperties PopupProps = ui_widget::SecondaryPanelProperties();
		const CUIRect PanelRect = ResolveSettingsSecondaryPanelRect(*Ui()->Screen());
		Ui()->DoPopupMenu(&s_PopupCountryId, FlagButton.x, FlagButton.y + FlagButton.h, PanelRect.w, PanelRect.h, &s_PopupCountryContext, PopupSettingsCountrySelection, PopupProps);
	}
	const char *pFlagLabel = Localize("Choose country flag");
	GameClient()->m_Tooltips.DoToolTip(&s_FlagButton, &FlagButton, pFlagLabel);
	if(!m_MenuTextPlanCollecting && qm_settings_reveal::OnRow(m_Dummy ? "dummy_country" : "player_country", pFlagLabel, FlagButton))
		FlagButton.Draw(ResolveConfiguredAccentColor(), IGraphics::CORNER_ALL, ui_token::radius::BASE);

	CUIRect FlagIcon = FlagButton;
	FlagIcon.w = std::min(FlagButton.w, Metrics.m_InputHeight * 2.0f);
	FlagIcon.h = FlagIcon.w / 2.0f;
	FlagIcon.x = FlagButton.Center().x - FlagIcon.w / 2.0f;
	FlagIcon.y = FlagButton.Center().y - FlagIcon.h / 2.0f;
	GameClient()->m_CountryFlags.Render(*pCountry, ui_token::color::NEUTRAL_WHITE, FlagIcon.x, FlagIcon.y, FlagIcon.w, FlagIcon.h, m_TeeEntranceStartTime, Ui()->VisualMouseHovered(&FlagButton));
	if(pFlagButton != nullptr)
		*pFlagButton = FlagButton;
}

void CMenus::RenderSettingsPlayer(CUIRect MainView)
{
	const auto PlayerMetrics = ResolveSettingsContentMetrics(MainView.w);
	const float UiScale = PlayerMetrics.m_UiScale;
	CUIRect TabBar, PlayerTab, DummyTab, ChangeInfo;
	const SSettingsSubTabLayoutFrame PlayerSubTabs = ResolveSettingsSubTabLayout(MainView, UiScale);
	TabBar = PlayerSubTabs.m_TabBarRect;
	MainView = PlayerSubTabs.m_ContentRect;
	TabBar.VSplitMid(&TabBar, &ChangeInfo, 20.0f);
	TabBar.VSplitMid(&PlayerTab, &DummyTab);
	static CButtonContainer s_PlayerTabButton;
	static CButtonContainer s_DummyTabButton;
	const CUIRect aPlayerTabSlots[] = {PlayerTab, DummyTab};
	const IUiContext TabCtx = TabBarUiContext();
	const int Pressed = ui_widget::CapsuleTabBarPressedIndex(TabCtx, aPlayerTabSlots, std::size(aPlayerTabSlots));
	m_Dummy = ui_widget::CapsuleTabBar(TabCtx, MakeUiScopeHash("settings_player_dummy_tabs_capsule"), aPlayerTabSlots, std::size(aPlayerTabSlots), m_Dummy ? 1 : 0, SettingsCapsuleTabBarStyle()) == 1;
	if(Pressed >= 0)
	{
		m_TeeEntranceStartTime = time_get();
	}
	DoButton_MenuTab(&s_PlayerTabButton, Localize("Player"), !m_Dummy, &PlayerTab, IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	DoButton_MenuTab(&s_DummyTabButton, Localize("Dummy"), m_Dummy, &DummyTab, IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	RenderSettingsCatalogPage(MainView, "player");
}

void CMenus::RenderSettingsTee(CUIRect MainView)
{
	CPerfTimer RenderTimer;
	CScopedSettingsTextPerfStats TextStats(this);
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const bool RenderOnly = Ui()->RenderOnly();
	const SSettingsSubTabLayoutFrame SubTabs = ResolveSettingsSubTabLayout(MainView, Metrics.m_UiScale);
	MainView = SubTabs.m_ContentRect;
	const float TabWidth = SubTabs.m_TabBarRect.w / static_cast<float>(NUMBER_OF_TEE_TABS);
	CUIRect aTabs[NUMBER_OF_TEE_TABS];
	CUIRect Remaining = SubTabs.m_TabBarRect;
	for(CUIRect &Slot : aTabs)
		Remaining.VSplitLeft(TabWidth, &Slot, &Remaining);
	static CButtonContainer s_aTabs[NUMBER_OF_TEE_TABS];
	const char *const apLabels[] = {Localize("Tee"), Localize("Character effects"), Localize("Profiles", "Settings tab")};
	static_assert(std::size(apLabels) == NUMBER_OF_TEE_TABS);
	const int ActiveTab = std::clamp(m_TeeSettingsSubTab, 0, NUMBER_OF_TEE_TABS - 1);
	const int SelectedTab = ui_widget::CapsuleTabBar(TabBarUiContext(), MakeUiScopeHash("settings_tee_sub_tabs_capsule"), aTabs, NUMBER_OF_TEE_TABS, ActiveTab, SettingsCapsuleTabBarStyle());
	const int Tab = RenderOnly ? ActiveTab : SelectedTab;
	if(!RenderOnly)
		m_TeeSettingsSubTab = Tab;
	for(int Index = 0; Index < NUMBER_OF_TEE_TABS; ++Index)
		DoButton_MenuTab(&s_aTabs[Index], apLabels[Index], Tab == Index, &aTabs[Index], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	if(!m_MenuTextPlanCollecting && !Ui()->MeasurementOnly())
	{
		const uint64_t DisplayKey = (static_cast<uint64_t>(SETTINGS_TEE) << 32) | static_cast<uint64_t>(m_TeeSettingsSubTab + 1);
		if(m_SettingsCardDeckDisplayState.EnterView(DisplayKey))
		{
			m_SettingsCardDeck.BeginDisplayCycle(++m_SettingsCardDeckDisplayCycle, true);
			m_TeeEntranceStartTime = time_get();
		}
	}
	if(Tab != TEE_TAB_TEE)
	{
		if(!RenderOnly)
			CommitSettingsTeeSkinEdits();
		if(Tab == TEE_TAB_EFFECTS)
			RenderSettingsCatalogPage(MainView, "tee-effects", RenderOnly);
		else
			RenderSettingsTClientProfiles(MainView, RenderOnly);
		return;
	}

	if(Client()->IsSixup())
	{
		RenderSettingsTee7(MainView);
		return;
	}

	const SSettingsPageLayoutFrame Page = SettingsPageLayout(MainView, Metrics.m_UiScale);
	const IUiContext CardCtx = SettingsUiContext("settings_tee", Metrics.m_UiScale);
	SSettingsCardDeckVisualOptions VisualOptions = SettingsCardDeckVisualOptions();
	VisualOptions.m_LeadingFullWidthCards = 2;
	qm_card_catalog::SQmCardBuildContext CardBuild;
	CardBuild.m_pMenus = this;
	CardBuild.m_ReadOnly = RenderOnly;
	CardBuild.m_Page = Page;
	CardBuild.m_Metrics = Metrics;
	CardBuild.m_LabelWidth = 142.0f * Metrics.m_UiScale;
	CardBuild.m_UiContext = CardCtx;
	const auto BuildDefinitions = [CardBuild](std::vector<SSettingsCardDefinition> &vCards) {
		qm_card_catalog::BuildCards(CardBuild, qm_card_catalog::CatalogPageStableIds("tee"), vCards);
	};
	const uint64_t ContentRevision = (static_cast<uint64_t>(MainView.h * 100.0f) << 1) | static_cast<uint64_t>(RenderOnly);
	const uint64_t DefinitionsRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, ContentRevision);
	static CScrollRegion s_ScrollRegion;
	const SQmScrollRequest ScrollRequest{EQmScrollProfile::SETTINGS_OUTER};
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(QmResolveScrollPolicy(ScrollRequest, Metrics.m_UiScale, 0.0f));
	SSettingsCardDeckInput InputState;
	InputState.m_MouseX = Ui()->MouseX();
	InputState.m_MouseY = Ui()->MouseY();
	InputState.m_MousePressed = Ui()->MouseButtonClicked(0);
	InputState.m_MouseDown = Ui()->MouseButton(0);
	InputState.m_MouseReleased = !InputState.m_MouseDown && Ui()->LastMouseButton(0);
	InputState.m_CtrlPressed = Input()->ModifierIsPressed();
	InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
	const SSettingsCardDeckResult Result = SettingsCardDeckForRenderPass().RenderCached(CardCtx, Page, "tee", DefinitionsRevision, BuildDefinitions, SettingsCardOrderModelForRenderPass(), Ui()->MeasurementOnly() ? nullptr : &s_ScrollRegion, InputState, SettingsCardMotionSpec(), VisualOptions);
	if(!RenderOnly && Result.m_OrderChanged)
		SaveSettingsCardOrderModel();
	LogSettingsSectionPerf(Client(), SETTINGS_TEE, -1, "tee_page", RenderTimer.ElapsedMs(), "static_text", TextStats.Stats().m_New, TextStats.Stats().m_Reused);
	LogPerfStage(Client(), "tee_page_total", RenderTimer.ElapsedMs(), false, "page=tee");
}

void CMenus::RenderSettingsGraphics(CUIRect MainView)
{
	// 图像页子页签：显示类卡片留在第一页，卡片自身的形状/外观与全局主题收进「视觉效果」。
	// 写法与外观页、DDNet 页同源：ResolveSettingsSubTabLayout 让出页签高度，
	// 胶囊滑块由 ui_widget::CapsuleTabBar 画、文字由 DoButton_MenuTab 画。
	const SSettingsSubTabLayoutFrame GraphicsSubTabs = ResolveSettingsSubTabLayout(MainView, ResolveSettingsContentMetrics(MainView.w).m_UiScale);
	MainView = GraphicsSubTabs.m_ContentRect;
	const CUIRect TabBar = GraphicsSubTabs.m_TabBarRect;
	static CButtonContainer s_aGraphicsPageTabs[NUMBER_OF_GRAPHICS_TABS] = {};
	static CQmLocalizedLabelCache s_GraphicsTabNames;
	s_GraphicsTabNames.Refresh(g_Config.m_ClLanguagefile,
		{
			// "Display" 是字体名（展示体）的既有 key，页签必须换个说法，
			// 否则中文界面下这个页签会显示字体名。
			Localizable("Display options"),
			Localizable("Visual effects"),
		});
	const float TabWidth = TabBar.w / (float)NUMBER_OF_GRAPHICS_TABS;
	CUIRect aGraphicsTabSlots[NUMBER_OF_GRAPHICS_TABS];
	CUIRect GraphicsTabsRemainder = TabBar;
	for(int Tab = GRAPHICS_TAB_DISPLAY; Tab < NUMBER_OF_GRAPHICS_TABS; ++Tab)
		GraphicsTabsRemainder.VSplitLeft(TabWidth, &aGraphicsTabSlots[Tab], &GraphicsTabsRemainder);
	const int ActiveGraphicsTab = std::clamp(g_Config.m_QmGraphicsTab, (int)GRAPHICS_TAB_DISPLAY, (int)NUMBER_OF_GRAPHICS_TABS - 1);
	if(g_Config.m_QmGraphicsTab != ActiveGraphicsTab)
		g_Config.m_QmGraphicsTab = ActiveGraphicsTab;
	const IUiContext GraphicsTabBarCtx = TabBarUiContext();
	const int SelectedGraphicsTab = ui_widget::CapsuleTabBar(GraphicsTabBarCtx, MakeUiScopeHash("settings_graphics_tabs_capsule"), aGraphicsTabSlots, NUMBER_OF_GRAPHICS_TABS, ActiveGraphicsTab, SettingsCapsuleTabBarStyle());
	// 预暖/测量趟只画不提交：页签切换必须由真实输入驱动。
	const int EffectiveGraphicsTab = SelectedGraphicsTab >= 0 && SelectedGraphicsTab < NUMBER_OF_GRAPHICS_TABS ? SelectedGraphicsTab : ActiveGraphicsTab;
	if(!Ui()->RenderOnly())
		g_Config.m_QmGraphicsTab = EffectiveGraphicsTab;
	for(int Tab = GRAPHICS_TAB_DISPLAY; Tab < NUMBER_OF_GRAPHICS_TABS; ++Tab)
		DoButton_MenuTab(&s_aGraphicsPageTabs[Tab], s_GraphicsTabNames.Get(Tab), EffectiveGraphicsTab == Tab, &aGraphicsTabSlots[Tab], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	// 子页签直接对应卡片目录页 key：卡片归属页由注册表决定，这里只决定渲染哪一页。
	RenderSettingsCatalogPage(MainView, EffectiveGraphicsTab == GRAPHICS_TAB_VISUAL ? "graphics-visual" : "graphics");
}

void CMenus::RenderSettingsSound(CUIRect MainView)
{
	if(m_AudioPackEditorState.m_Open)
	{
		RenderAudioPackEditorScreen(MainView);
		return;
	}
	RenderSettingsCatalogPage(MainView, "sound");
}

void CMenus::PrepareLanguagePageCache(float MainViewWidth, bool ForceComplete, const SSettingsContentMetrics *pMetrics)
{
	if(!UseLanguagePageCache())
	{
		gs_aLanguageCacheLanguageFile[0] = '\0';
		gs_LanguagePageCacheComplete = false;
		return;
	}
	const bool CollectingPlan = m_MenuTextPlanCollecting;
	// 这里既包含全语言预建，也包含仅查容器的校验趟；两者都不能把自己算成
	// 可见候选，否则语言页会把 20 多条不可见标签混进 candidates/pool_hit。
	const CScopedMenuTextCoverageSuppression CoverageSuppression(this);

	CUIRect List;
	LayoutLanguagePageBaseRects(MainViewWidth, List);
	// 调用方（常规页语言卡片 / 语言页）已经把它的度量传进来时必须以它为准：
	// 行内退、行高、字号都取自同一份 metrics，预热容器和可见绘制的行宽才会
	// 落在同一个缓存键与同一个尺寸上，否则首帧仍会逐行重建。
	const SSettingsContentMetrics Metrics = pMetrics != nullptr ? *pMetrics : ResolveSettingsContentMetrics(MainViewWidth);
	const SLanguageListRowLayout RowLayout = ResolveLanguageListRowLayout(Metrics);

	const float LabelWidth = LanguageListLabelWidth(List, Metrics);
	const bool LanguageChanged = str_comp(gs_aLanguageCacheLanguageFile, g_Config.m_ClLanguagefile) != 0;
	const bool LabelWidthChanged = absolute(gs_LanguageLabelWidth - LabelWidth) > 0.01f;
	const bool FontSizeChanged = absolute(gs_LanguageLabelFontSize - Metrics.m_BodySize) > 0.01f;
	const auto TextLayout = TextRender()->GetTextContainerLayout();
	if(LanguageChanged || LabelWidthChanged || FontSizeChanged || gs_LanguageTextLayout != TextLayout)
		gs_LanguagePageCacheComplete = false;
	const int NumRows = g_Localization.LanguageSelectionRowCount();
	bool LabelCacheInvalid = NumRows > (int)QM_LANGUAGE_ROW_CACHE_CAPACITY;
	if(ForceComplete && !LabelCacheInvalid)
	{
		// 「跟随系统语言」行与语言行共用同一份文本容器校验与预热循环。
		for(int Row = 0; Row < NumRows; ++Row)
		{
			const char *pTextId = Row == 0 ? LANGUAGE_SYSTEM_ROW_TEXT_ID : LanguageRowTextId(g_Localization.Languages()[Row - 1]);
			CUIElement &LabelElement = SettingsTextElement(SETTINGS_LANGUAGE, -1, pTextId);
			if(!LabelElement.Rect(0)->m_UITextContainer.Valid() || LabelElement.Rect(0)->m_TextLayout != TextLayout)
			{
				LabelCacheInvalid = true;
				break;
			}
		}
	}
	if(!CollectingPlan &&
		!LanguageChanged &&
		!LabelCacheInvalid &&
		!LabelWidthChanged &&
		!FontSizeChanged &&
		gs_LanguagePageCacheComplete)
	{
		return;
	}

	CUIRect Content = LanguageListRowRect(List, RowLayout);
	for(int Row = 0; Row < NumRows; ++Row)
	{
		const bool SystemRow = Row == 0;
		const CLanguage *pLanguage = SystemRow ? nullptr : &g_Localization.Languages()[Row - 1];
		const char *pTextId = SystemRow ? LANGUAGE_SYSTEM_ROW_TEXT_ID : LanguageRowTextId(*pLanguage);
		const char *pLabelText = SystemRow ? Localize("Follow system language") : pLanguage->m_Name.c_str();
		CUIRect ItemRect;
		Content.HSplitTop(RowLayout.m_RowHeight, &ItemRect, &Content);
		if(Row + 1 < NumRows)
			Content.HSplitTop(RowLayout.m_RowSpacing, nullptr, &Content);

		CUIRect Label;
		CUIRect RowContent = LanguageListRowContentRect(ItemRect, RowLayout);
		RowContent.VSplitLeft(RowLayout.m_FlagWidth, nullptr, &Label);
		CUIElement &LabelElement = SettingsTextElement(SETTINGS_LANGUAGE, -1, pTextId);
		CUIElement::SUIElementRect &RectEl = *LabelElement.Rect(0);
		const bool NeedsTextContainer = Ui()->LabelStreamedNeedsBuild(RectEl, Label, pLabelText, Metrics.m_BodySize, TEXTALIGN_ML, {}, -1, nullptr);
		if(!CollectingPlan && !ForceComplete && NeedsTextContainer && !SettingsWarmupConsumeBudget(*SettingsFrameBudget(), ESettingsWarmupCost::TEXT_CONTAINER))
			return;
		DoSettingsLabelStreamed(LabelElement, &Label, pLabelText, Metrics.m_BodySize, TEXTALIGN_ML, {}, -1, nullptr, false);
	}

	// 计划收集只负责产出 descriptor/矩形；缓存完成标记留给真实可见趟。
	if(CollectingPlan)
		return;
	gs_LanguageLabelWidth = LabelWidth;
	gs_LanguageLabelFontSize = Metrics.m_BodySize;
	gs_LanguageTextLayout = TextLayout;
	str_copy(gs_aLanguageCacheLanguageFile, g_Config.m_ClLanguagefile);
	gs_LanguagePageCacheComplete = true;
}

void CMenus::RenderLanguageSettings(CUIRect MainView)
{
	CPerfTimer RenderTimer;
	const char *pCreditsText = Localize("English translation by the DDNet Team", "Translation credits: Add your own name here when you update translations");
	const int NumLanguages = (int)g_Localization.Languages().size();
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);

	CUIRect Header, CreditsButton, List;
	MainView.HSplitTop(Metrics.m_ButtonHeight, &Header, &List);
	List.HSplitTop(Metrics.m_LineSpacing, nullptr, &List);
	Header.VSplitRight(130.0f * Metrics.m_UiScale, nullptr, &CreditsButton);
	PrepareLanguagePageCache(List.w, true);
	static CButtonContainer s_CreditsButton;
	static CUi::SMessagePopupContext s_CreditsPopup;
	if(DoSettingsButton_Menu(SETTINGS_LANGUAGE, -1, -1, &s_CreditsButton, "language-credits", Localize("Credits"), 0, &CreditsButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), 0.0f, Metrics.m_BodySize))
	{
		str_copy(s_CreditsPopup.m_aMessage, pCreditsText);
		s_CreditsPopup.DefaultColor(TextRender());
		Ui()->ShowPopupMessage(CreditsButton.x, CreditsButton.y + CreditsButton.h + 5.0f, &s_CreditsPopup);
	}

	{
		CPerfTimer StageTimer;
		RenderLanguageSelection(List);
		char aExtra[96];
		str_format(aExtra, sizeof(aExtra), "page=language languages=%d", NumLanguages);
		LogPerfStage(Client(), "language_list_total", StageTimer.ElapsedMs(), false, aExtra);
	}
	LogPerfStage(Client(), "language_page_total", RenderTimer.ElapsedMs(), false, "page=language");
}

bool CMenus::RenderLanguageSelection(CUIRect MainView, const SSettingsContentMetrics *pMetrics)
{
	const bool MenuUiPerfEnabled = QmPerfEnabled();
	const auto MenuUiStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	static bool s_ScrollToInitialSelection = true;
	const bool UseCache = UseLanguagePageCache();
	const SSettingsContentMetrics Metrics = pMetrics != nullptr ? *pMetrics : ResolveSettingsContentMetrics(MainView.w);
	// 计划收集/测高不能推进真实滚动区，也不能消费“首次滚动到当前语言”。
	// 否则预热跑过一遍后，玩家第一次打开语言列表时选中项不在视野里。
	const bool MeasurementPass = Ui()->MeasurementOnly();
	static CScrollRegion s_MeasurementLanguageScrollRegion;
	CScrollRegion &LanguageScrollRegion = MeasurementPass ? s_MeasurementLanguageScrollRegion : gs_LanguageScrollRegion;
	const CLanguage *pActivatedLanguage = nullptr;
	bool ActivatedSystem = false;
	bool FoundSelectedLanguage = false;

	vec2 ScrollOffset(0.0f, 0.0f);
	static float s_PrevLanguageScrollY = 0.0f;
	const SLanguageListRowLayout RowLayout = ResolveLanguageListRowLayout(Metrics);
	const int NumRows = g_Localization.LanguageSelectionRowCount();
	const bool FollowSystem = g_Config.m_QmLanguageFollowSystem != 0;
	const int VisibleRows = ResolveLanguageListVisibleRows(MainView.h, NumRows, RowLayout);
	// 容器高度按「完整行 + 上下两档内边距」反推（与 CListBox 同一条 PaddedRowsHeight）：
	// 首/末行胶囊既不会被容器圆角切掉，也不会因为让出内边距而少显示一行。父矩形连
	// 一行都放不下（窗口极窄）时按它的实际高度收敛，避免画到卡片外。
	const SLanguageListContainer Container = ResolveLanguageListContainer(MainView.h, VisibleRows, RowLayout);
	const float ContainerHeight = Container.m_Height;
	const float ContainerRadius = ui_token::list::ContainerRadius(MainView.w, ContainerHeight);
	// 首/末行胶囊按「容器圆角 − 行胶囊圆角 − 容器内边距」横向内缩：胶囊直边与容器圆角
	// 切点对齐，端头不会从容器圆角外侧探出来。容器内边距已经内缩过的那一档要扣掉，
	// 否则两边叠加会把行挤窄——与 CListBox 胶囊行的同一条公式。
	const float CapsuleInsetX = std::max(0.0f, ContainerRadius - ui_token::list::RowRadius(RowLayout.m_RowHeight) - RowLayout.m_ContainerPadding);
	if(VisibleRows > 0)
	{
		CUIRect ContainerRect = MainView;
		ContainerRect.h = ContainerHeight;
		DrawRoundedSurface(Ui(), ContainerRect, Ui()->ScaleBackgroundAlpha(ui_token::list::CONTAINER_BACKGROUND), ColorRGBA(), ContainerRadius);
	}
	// 行区（滚动裁剪区）落在容器内边距内侧：滚出视口的行不会画进容器上下的留白里。
	// 行区高度 = 容器高度 − 上下两档内边距，正好是可见行的整数范围。
	CUIRect RowsView = MainView;
	RowsView.y += Container.m_PaddingY;
	RowsView.h = std::max(0.0f, ContainerHeight - 2.0f * Container.m_PaddingY);
	CUIRect ScrollView = RowsView;
	// 裁剪区左右各让一档内边距（VMargin 收的是左右两条竖边）。
	ScrollView.VMargin(RowLayout.m_ContainerPadding, &ScrollView);
	SQmScrollRequest ScrollRequest;
	ScrollRequest.m_Profile = EQmScrollProfile::SETTINGS_INNER;
	ScrollRequest.m_RowExtent = RowLayout.m_RowHeight + RowLayout.m_RowSpacing;
	ScrollRequest.m_RowsPerStep = 3;
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	ScrollParams.m_WheelOwnerPriority = EUiWheelOwnerPriority::COMPOSITE_CONTROL;
	// 滚动条统一成列表胶囊行的细轨：覆盖式轨道不占内容宽度，粗细与外边距取列表
	// token，覆盖设置页内层策略自带的那一档（比列表粗）；行宽由下面的恒定预留列
	// 保证，滚动条显隐不会让行宽横跳。
	ScrollParams.m_ScrollbarOverlay = true;
	ScrollParams.m_ScrollbarThickness = ui_token::list::SCROLLBAR_WIDTH;
	ScrollParams.m_ScrollbarMargin = ui_token::list::SCROLLBAR_MARGIN;
	// 轨道两端按容器圆角内缩：细轨端头不会从容器圆角外侧探出来。行区已经按容器内边距
	// 内缩过一档，这里扣掉内边距，两者不叠加（与 CListBox 的轨道内缩同一条公式）。
	ScrollParams.m_ScrollbarTrackInset = std::max(0.0f, ContainerRadius - RowLayout.m_ContainerPadding);
	SSettingsScrollRegionFrame ScrollFrame = BeginSettingsScrollRegion(LanguageScrollRegion, &ScrollView, ScrollParams, s_PrevLanguageScrollY);
	ScrollOffset = ScrollFrame.m_BeginOffset;

	// 行宽按「恒定预留滚动条列」算：细轨 + 外边距 + 行与轨道之间的缝
	// （SCROLLBAR_ROW_GAP），与 CListBox 胶囊行同一公式；预热缓存的宽度键也走这里，
	// 所以滚动条显隐、内容是否溢出都不改变文字宽度。行的起点同样落在行区内边距内侧。
	CUIRect Content = LanguageListRowRect(RowsView, RowLayout);
	Content.y += ScrollOffset.y;
	int VisibleLanguages = 0;
	int CacheHits = 0;
	int CacheMisses = 0;
	// 整列同步淡入：与通用列表同一套入场语言，不逐行错开、不位移。
	// 语言卡片离开渲染超过间隙后重放。
	static CQmListEntryAnimation s_EntryAnimation;
	static CQmListRowFeedback s_SelectedFeedback;
	static CQmListRowFeedback s_HoverFeedback;
	static bool s_ScrollFeedbackSnap = false;
	// 语言列表里有多组共用国码的条目（如简体/繁体中文、塞尔维亚两种写法），
	// 必须按行维护入场周期，不能共用 CCountryFlag 的共享最近渲染时间。
	static std::vector<SCountryFlagCellEntryState> s_vFlagEntryStates;
	static std::vector<uint64_t> s_vFlagEntryKeys;
	s_vFlagEntryStates.resize(NumRows);
	s_vFlagEntryKeys.resize(NumRows);
	// 设置分类切换时显式重放：间隙启发在该页同样不可靠（后台趟持续渲染），
	// 与服务器列表同款序号制，保证每次切回设置页都重放。
	static int s_EntryRestartSeq = -1;
	if(s_EntryRestartSeq != m_SettingsListEntryRestartSeq)
	{
		s_EntryAnimation.Reset();
		s_SelectedFeedback.Reset();
		s_HoverFeedback.Reset();
		s_ScrollFeedbackSnap = false;
		s_EntryRestartSeq = m_SettingsListEntryRestartSeq;
	}
	const int64_t EntryNow = time_get();
	const int64_t EntryFreq = std::max<int64_t>(1, time_freq());
	const bool EntryEnabled = g_Config.m_QmUiMotionLevel > 0;
	const float EntryElapsed = s_EntryAnimation.Resolve(EntryNow, EntryFreq, EntryEnabled, g_Config.m_QmUiMotionLevel,
		Ui()->MeasurementOnly() ? EQmListEntryRenderPass::MEASUREMENT : EQmListEntryRenderPass::INTERACTIVE);
	const bool ScrollAnimating = LanguageScrollRegion.Animating();
	const bool SnapFeedback = g_Config.m_QmUiMotionLevel == 0 || ScrollAnimating || s_ScrollFeedbackSnap;
	s_ScrollFeedbackSnap = ScrollAnimating;
	const bool UpdateFeedback = !Ui()->AnimationsBlocked();
	const uint64_t FeedbackKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_language_row_feedback"), 0);
	s_SelectedFeedback.BeginFrame(Ui()->QmAnimationRuntime(), FeedbackKey, SnapFeedback, UpdateFeedback);
	s_HoverFeedback.BeginFrame(Ui()->QmAnimationRuntime(), FeedbackKey ^ 0x9E3779B97F4A7C15ULL, SnapFeedback, UpdateFeedback);
	const float EntryFadeValue = QmListEntryFade(EntryElapsed, g_Config.m_QmUiMotionLevel);
	const auto LanguageTextElement = [this](const CLanguage &Language) -> CUIElement & {
		return SettingsTextElement(SETTINGS_LANGUAGE, -1, LanguageRowTextId(Language));
	};
	for(int Row = 0; Row < NumRows; ++Row)
	{
		const bool SystemRow = Row == 0;
		const CLanguage *pLanguage = SystemRow ? nullptr : &g_Localization.Languages()[Row - 1];
		const char *pRowText = SystemRow ? Localize("Follow system language") : pLanguage->m_Name.c_str();
		CUIRect ItemRect;
		Content.HSplitTop(RowLayout.m_RowHeight, &ItemRect, &Content);
		if(Row + 1 < NumRows)
			Content.HSplitTop(RowLayout.m_RowSpacing, nullptr, &Content);
		const bool Selected = !FoundSelectedLanguage && (SystemRow ? FollowSystem : str_comp(pLanguage->m_Filename.c_str(), g_Config.m_ClLanguagefile) == 0);
		if(Selected)
			FoundSelectedLanguage = true;
		const bool Visible = LanguageScrollRegion.AddRect(ItemRect, s_ScrollToInitialSelection && Selected, Selected);
		if(!Visible)
			continue;
		++VisibleLanguages;

		std::optional<CUiScopedControlAlphaScale> EntryFade;
		if(EntryFadeValue < 0.999f)
			EntryFade.emplace(Ui(), EntryFadeValue);

		void *pRowId = UseCache ? static_cast<void *>(&gs_aLanguageRowIds[Row]) :
					  (SystemRow ? static_cast<void *>(const_cast<char *>(LANGUAGE_SYSTEM_ROW_BUTTON_ID)) : static_cast<void *>(const_cast<char *>(pLanguage->m_Filename.c_str())));
		Ui()->DoConfigTooltip(pRowId, &ItemRect, SystemRow ? static_cast<const void *>(&g_Config.m_QmLanguageFollowSystem) : static_cast<const void *>(g_Config.m_ClLanguagefile));
		CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
		const int ButtonResult = Ui()->DoButtonLogic(pRowId, 0, &ItemRect, BUTTONFLAG_LEFT);
		if(ButtonResult)
		{
			if(SystemRow)
				ActivatedSystem = true;
			else
				pActivatedLanguage = pLanguage;
		}

		if(Selected)
			s_SelectedFeedback.Observe(Row);
		const float SelectedAlpha = s_SelectedFeedback.Alpha(Row);
		if(Ui()->HotItem() == pRowId)
			s_HoverFeedback.Observe(Row);
		const float HoverAlpha = s_HoverFeedback.Alpha(Row);
		// 整行胶囊：圆角取自行高，宽高与绘制都走公共 DrawRoundedSurface。
		// 悬浮与选中同一份强调色（QmControlTheme().m_Selected 由 qm_ui_accent_color 派生，
		// 由强调色派生、alpha 0.22），都按 token 原色整行填充、不加描边；悬浮先画、
		// 选中后叠。白色 token（LIST_ITEM_HOVER）不再参与行反馈——实机反馈「悬浮颜色
		// 要跟强调色走，别硬编码成白的」。
		const ColorRGBA RowFeedback = Ui()->QmControlTheme().m_Selected;
		CUIRect CapsuleRect = ItemRect;
		CapsuleRect.x += CapsuleInsetX;
		CapsuleRect.w = std::max(0.0f, CapsuleRect.w - 2.0f * CapsuleInsetX);
		const float RowRadius = ui_token::list::RowRadius(RowLayout.m_RowHeight);
		if(HoverAlpha > 0.001f && !LanguageScrollRegion.Animating())
			DrawRoundedSurface(Ui(), CapsuleRect, RowFeedback.WithMultipliedAlpha(HoverAlpha), ColorRGBA(), RowRadius);
		if(SelectedAlpha > 0.001f)
			DrawRoundedSurface(Ui(), CapsuleRect, RowFeedback.WithMultipliedAlpha(SelectedAlpha), ColorRGBA(), RowRadius);

		CUIRect FlagRect, Label;
		CUIRect RowContent = LanguageListRowContentRect(ItemRect, RowLayout);
		RowContent.VSplitLeft(RowLayout.m_FlagWidth, &FlagRect, &Label);
		FlagRect.VMargin(6.0f, &FlagRect);
		FlagRect.HMargin(3.0f, &FlagRect);
		// 国旗是裸纹理 quad（不经过 CUi 显隐系数），行淡入系数单独传入。
		// 「跟随系统语言」行复用 countryflags 的 default（None）旗标。
		uint64_t FlagKey = static_cast<uint64_t>(str_quickhash(SystemRow ? LANGUAGE_SYSTEM_ROW_TEXT_ID : pLanguage->m_Filename.c_str()));
		FlagKey = FlagKey * 1099511628211ULL + static_cast<uint64_t>(SystemRow ? -1 : pLanguage->m_CountryCode);
		if(s_vFlagEntryKeys[Row] != FlagKey)
		{
			s_vFlagEntryKeys[Row] = FlagKey;
			s_vFlagEntryStates[Row] = SCountryFlagCellEntryState{};
		}
		const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vFlagEntryStates[Row], true, MeasurementPass, EntryNow, EntryFreq);
		GameClient()->m_CountryFlags.Render(SystemRow ? -1 : pLanguage->m_CountryCode, ColorRGBA(1.0f, 1.0f, 1.0f, Ui()->ControlAlphaScale()), FlagRect.x, FlagRect.y, FlagRect.w, FlagRect.h, FlagEntryStart);
		if(UseCache)
		{
			CUIElement &LabelElement = SystemRow ? SettingsTextElement(SETTINGS_LANGUAGE, -1, LANGUAGE_SYSTEM_ROW_TEXT_ID) : LanguageTextElement(*pLanguage);
			if(LabelElement.Rect(0)->m_UITextContainer.Valid())
				++CacheHits;
			else
				++CacheMisses;
			DoSettingsLabelStreamed(LabelElement, &Label, pRowText, Metrics.m_BodySize, TEXTALIGN_ML);
		}
		else
			Ui()->DoLabel(&Label, pRowText, Metrics.m_BodySize, TEXTALIGN_ML);
	}
	s_SelectedFeedback.EndFrame();
	s_HoverFeedback.EndFrame();
	if(!MeasurementPass)
		s_ScrollToInitialSelection = false;
	CUIRect ScrollRegion;
	ScrollRegion.x = MainView.x;
	ScrollRegion.y = Content.y;
	ScrollRegion.w = MainView.w;
	ScrollRegion.h = 0.0f;
	FinishSettingsScrollRegion(LanguageScrollRegion, ScrollFrame, MeasurementPass ? nullptr : &ScrollRegion, MeasurementPass ? -1 : SETTINGS_LANGUAGE, !MeasurementPass);
	if(!MeasurementPass)
		s_PrevLanguageScrollY = ScrollFrame.m_FinalOffsetY;
	const bool LanguageScrollActive = !MeasurementPass && QmMenuUiScrollPerfActive(LanguageScrollRegion.WheelConsumedThisFrame(), LanguageScrollRegion.Active(), LanguageScrollRegion.Animating());
	if(LanguageScrollActive)
	{
		StartSettingsPerfScrollWindow("language_list_scroll", SettingsPerfContextName(), "settings:language", "none");
		SQmMenuUiFramePerf MenuUiPerf;
		MenuUiPerf.m_pPage = "settings:language";
		MenuUiPerf.m_pOperation = "language_list_scroll";
		MenuUiPerf.m_ItemsTotal = NumRows;
		MenuUiPerf.m_ItemsVisible = VisibleLanguages;
		MenuUiPerf.m_ItemsProcessed = VisibleLanguages;
		MenuUiPerf.m_ItemsSkipped = std::max(0, MenuUiPerf.m_ItemsTotal - VisibleLanguages);
		MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? (float)std::chrono::duration<double, std::milli>(time_get_nanoseconds() - MenuUiStartTime).count() : -1.0f;
		MenuUiPerf.m_CacheHits = CacheHits;
		MenuUiPerf.m_CacheMisses = CacheMisses;
		QmLogMenuUiFramePerf(MenuUiPerf, Client());
	}

	if(ActivatedSystem)
	{
		g_Config.m_QmLanguageFollowSystem = 1;
		if(GameClient()->ResolveFollowSystemLanguage())
			GameClient()->OnLanguageChange();
		return true;
	}
	if(pActivatedLanguage != nullptr)
	{
		const bool Changed = str_comp(pActivatedLanguage->m_Filename.c_str(), g_Config.m_ClLanguagefile) != 0;
		g_Config.m_QmLanguageFollowSystem = 0;
		if(Changed)
		{
			str_copy(g_Config.m_ClLanguagefile, pActivatedLanguage->m_Filename.c_str());
			GameClient()->OnLanguageChange();
		}
		return true;
	}

	return false;
}

void CMenus::RenderSettings(CUIRect MainView)
{
	const ITextRender::CScopedDrawCache SettingsText(*TextRender(), !Ui()->DrawingSuppressed());
	const bool CollectingMenuTextPlan = m_MenuTextPlanCollecting;
	const bool Interactive = !CollectingMenuTextPlan && !Ui()->RenderOnly();
	const bool SettingsPerfEnabled = PerfDebugEnabled() && !CollectingMenuTextPlan;
	const int64_t SettingsRenderStartTime = PerfDebugStartTime();
	const int64_t SettingsFrameStartNs = time_get_nanoseconds().count();
	// This handles cases where old config files have an invalid page index
	if(!CollectingMenuTextPlan)
	{
		m_SettingsScrollActive = Input()->KeyPress(KEY_MOUSE_WHEEL_UP) ||
					 Input()->KeyPress(KEY_MOUSE_WHEEL_DOWN) ||
					 Input()->KeyPress(KEY_MOUSE_WHEEL_LEFT) ||
					 Input()->KeyPress(KEY_MOUSE_WHEEL_RIGHT);
	}
	if(g_Config.m_UiSettingsPage < 0 || g_Config.m_UiSettingsPage >= SETTINGS_LENGTH)
		g_Config.m_UiSettingsPage = SETTINGS_GENERAL;
	// 手机端不呈现的页签（键鼠绑键、资源包等）也不能成为落地页：旧配置或搜索跳转会回落到通用页。
	if(SettingsPageHiddenForMobile(g_Config.m_UiSettingsPage, SettingsMobilePlatform()) || !SettingsPageVisibleInBuild(g_Config.m_UiSettingsPage))
		g_Config.m_UiSettingsPage = SETTINGS_GENERAL;
	// 退出确认仍在素材页绘制，结束后再执行离页操作。
	struct SAssetsEditorExitRequest
	{
		std::optional<int> m_DestinationPage;
		bool m_Restart = false;
	};
	static SAssetsEditorExitRequest s_AssetsEditorExitRequest;
	const auto SelectSettingsPage = [this](int Page) {
		const int PreviousPage = g_Config.m_UiSettingsPage;
		if(Page != SETTINGS_ASSETS && (m_AssetsEditorState.m_Open || m_AssetsEditorState.m_Initialized))
		{
			if(m_AssetsEditorState.m_Open)
				AssetsEditorRequestAction({EAssetsEditorAction::CLOSE});
			else
				AssetsEditorCloseNow();
			if(m_AssetsEditorState.m_Open)
			{
				s_AssetsEditorExitRequest = {Page, false};
				Page = SETTINGS_ASSETS;
			}
		}
		g_Config.m_UiSettingsPage = Page;
		if(Page != PreviousPage)
			BeginSettingsTextVisibleLatencyProbe("page_click");
	};
	if(Interactive)
	{
		if(!m_AssetsEditorState.m_PendingAction)
			s_AssetsEditorExitRequest = {};
		SelectSettingsPage(g_Config.m_UiSettingsPage);
	}
	if(g_Config.m_UiSettingsPage == SETTINGS_CONFIGS)
		m_MenusSettingsControls.SetTab(CMenusSettingsControls::ETab::CONFIGS);
	else if(g_Config.m_UiSettingsPage == SETTINGS_PROFILES)
		m_TeeSettingsSubTab = TEE_TAB_PROFILES;
	else if(g_Config.m_UiSettingsPage == SETTINGS_PLAYER)
		m_TeeSettingsSubTab = TEE_TAB_TEE;
	g_Config.m_UiSettingsPage = SettingsCanonicalPage(g_Config.m_UiSettingsPage);
	if(!CollectingMenuTextPlan && g_Config.m_UiSettingsPage != SETTINGS_SOUND && (m_AudioPackEditorState.m_Open || m_AudioPackEditorState.m_Initialized))
		AudioPackEditorClose();

	static bool s_SettingsTransitionInitialized = false;
	static int s_PrevSettingsPage = SETTINGS_GENERAL;

	// render background
	const int64_t ShellLayoutStartTime = PerfDebugStartTime();
	CUIRect TabBar, RestartBar;
	const bool NeedRestart = m_NeedRestartGraphics || m_NeedRestartSound || m_NeedRestartUpdate;
	const bool SidebarOnLeft = g_Config.m_QmSettingsSidebarSide != 0;
	const bool SidebarCollapsed = g_Config.m_QmSettingsSidebarCollapsed != 0;
	// 低端机降级：在每次切换目标时锁定本次过渡是否采用步进布局，避免动画自身抬高的
	// 主线程耗时在中途翻转判定导致布局/动画路径突然切换。侧栏动画本身保留，只把
	// 内容页重排压缩到少量布局步进。
	static bool s_SidebarMotionTargetInitialized = false;
	static bool s_LastSidebarCollapsedTarget = SidebarCollapsed;
	static bool s_SidebarLowEndLatched = false;
	if(!s_SidebarMotionTargetInitialized)
	{
		s_SidebarMotionTargetInitialized = true;
		s_LastSidebarCollapsedTarget = SidebarCollapsed;
		s_SidebarLowEndLatched = QmUiCpuMsAverage() > 6.0f;
	}
	else if(SidebarCollapsed != s_LastSidebarCollapsedTarget)
	{
		s_LastSidebarCollapsedTarget = SidebarCollapsed;
		s_SidebarLowEndLatched = QmUiCpuMsAverage() > 6.0f;
	}
	const bool LowEndMotionBudget = s_SidebarLowEndLatched;
	const bool SidebarMotionEnabled = !CollectingMenuTextPlan && !Ui()->MeasurementOnly() && !Ui()->RenderOnly() && !Ui()->AnimationsBlocked() && g_Config.m_QmUiMotionLevel != 0;

	// 折叠/展开走逐帧实时布局插值：侧栏宽度、图标位置与文字透明度共享同一条动画进度，
	// 不再用两张不同排版的整屏快照交叉淡入（叠加拉伸会产生重影和文字错位）。
	float CollapseProgress = SidebarCollapsed ? 1.0f : 0.0f;
	if(SidebarMotionEnabled)
	{
		const uint64_t SidebarCollapseKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_sidebar_collapse"), 0);
		CollapseProgress = std::clamp(ResolveUiAnimValue(GameClient()->UiRuntimeV2()->AnimRuntime(), SidebarCollapseKey, EUiAnimProperty::ALPHA, CollapseProgress, 0.24f, EEasing::EASE_IN_OUT_CUBIC), 0.0f, 1.0f);
	}
	const bool SidebarAnimating = SidebarMotionEnabled && std::abs(CollapseProgress - (SidebarCollapsed ? 1.0f : 0.0f)) > 0.002f;
	// 宽度变化用二次曲线滞后于文字淡出：收起时文字先消失再收窄侧栏，展开时侧栏先撑开
	// 再淡入文字，避免文字被自身面板的裁剪边缘切掉半截。
	const float LayoutProgress = CollapseProgress * CollapseProgress;
	const float LabelFade = std::clamp(1.0f - CollapseProgress / 0.35f, 0.0f, 1.0f);
	const float TitleFade = std::clamp(1.0f - CollapseProgress / 0.22f, 0.0f, 1.0f);

	const SSettingsShellLayoutFrame Shell = ResolveSettingsShellLayoutAnimated(MainView, NeedRestart ? 30.0f : 0.0f, SidebarOnLeft, LayoutProgress);
	const SSettingsShellLayoutFrame ExpandedShell = ResolveSettingsShellLayout(MainView, NeedRestart ? 30.0f : 0.0f, SidebarOnLeft, false);
	// 侧栏本体与背景始终按平滑进度绘制；低端机只把内容页布局宽度吸附到少数几步，
	// 让 0.24s 过渡期间整页文本/卡片最多重建 4 次而不是每帧一次。
	SSettingsShellLayoutFrame LayoutShell = Shell;
	float LayoutQuantizedProgress = LayoutProgress;
	if(SidebarAnimating && LowEndMotionBudget)
	{
		constexpr float LOW_END_LAYOUT_STEPS = 4.0f;
		const float QuantizedProgress = ResolveSettingsShellQuantizedProgress(LayoutProgress, LOW_END_LAYOUT_STEPS);
		LayoutQuantizedProgress = QuantizedProgress;
		if(std::abs(QuantizedProgress - LayoutProgress) > 0.0001f)
		{
			const SSettingsShellLayoutFrame QuantizedShell = ResolveSettingsShellLayoutAnimated(MainView, NeedRestart ? 30.0f : 0.0f, SidebarOnLeft, QuantizedProgress);
			const float DeltaX = Shell.m_ContentRect.x - QuantizedShell.m_ContentRect.x;
			LayoutShell = QuantizedShell;
			LayoutShell.m_ContentRect.x = Shell.m_ContentRect.x;
			LayoutShell.m_ScrollViewport.x += DeltaX;
		}
	}
	m_SettingsShellLayout = LayoutShell;
	m_SettingsContentMetrics = ResolveSettingsContentMetrics(LayoutShell.m_ContentRect.w);
	m_SettingsShellLayoutValid = true;
	if(!CollectingMenuTextPlan)
	{
		QmOnboardingResetAnchors();
		QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_SIDEBAR, Shell.m_TabBarRect);
		QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_CONTENT, Shell.m_ContentPanelRect);
	}
	AddMenuHitRegion(Shell.m_TabBarRect);
	AddMenuHitRegion(Shell.m_ContentPanelRect);
	if(NeedRestart)
		AddMenuHitRegion(Shell.m_RestartBarRect);
	MainView = LayoutShell.m_ContentRect;
	TabBar = Shell.m_TabBarRect;
	if(NeedRestart)
		RestartBar = Shell.m_RestartBarRect;
	if(!CollectingMenuTextPlan)
	{
		TabBar.Draw(SettingsTabbarColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
		Shell.m_ContentPanelRect.Draw(MenuPanelColor(), IGraphics::CORNER_ALL, ui_token::radius::CARD);
	}
	const float PreviousDropDownFontSize = Ui()->DropDownFontSize();
	Ui()->SetDropDownFontSize(m_SettingsContentMetrics.m_BodySize);

	{
		// 标题与竖排页签都在页签栏表面上绘制；文本保持游戏 UI 的白字黑描边风格，
		// 若用户自定义成很亮的浅色底，则自动切换前景色保证可读。
		const ColorRGBA TabBarBg = SettingsTabbarColor();
		CUiScopedSurfaceText TabBarSurface(TextRender(), TabBarBg);
		const CUIRect TabBarClipRect = Shell.m_TabBarRect;
		if(!CollectingMenuTextPlan)
			Ui()->ClipEnable(&TabBarClipRect);
		const float SidePadH = mix(ui_token::panel::PADDING, 6.0f, LayoutProgress);
		TabBar.HMargin(SidePadH, &TabBar);
		TabBar.VMargin(ui_token::panel::PADDING, &TabBar);
		CUIRect HeaderRow;
		TabBar.HSplitTop(ui_token::page_title::HEIGHT, &HeaderRow, &TabBar);

		static CButtonContainer s_SidebarCollapseButton;
		const auto DrawSidebarToggleIcon = [this](const CUIRect &HitRect, bool OnLeft, float CollapsedT, float HoverT) {
			const ColorRGBA BaseFg = ResolveUiSurfaceForeground(SettingsTabbarColor());
			if(HoverT > 0.01f)
				DrawRoundedSurface(Ui(), HitRect, BaseFg.WithAlpha(0.12f * HoverT), ColorRGBA(), HitRect.h * 0.5f, 0.0f, IGraphics::CORNER_ALL);
			const float FrameW = 13.5f;
			const float FrameH = SETTINGS_SIDEBAR_TOGGLE_FRAME_HEIGHT;
			const CUIRect Frame{
				HitRect.x + (HitRect.w - FrameW) * 0.5f,
				HitRect.y + (HitRect.h - FrameH) * 0.5f,
				FrameW,
				FrameH};
			const float StrokeW = 1.2f;
			const ColorRGBA IconColor = BaseFg.WithAlpha(mix(0.76f, 0.96f, HoverT));
			// 精致圆角方框（无填充块）+ 悬浮时浮现方向尖括号。
			DrawRoundedSurface(Ui(), Frame, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), IconColor, 3.0f, StrokeW, IGraphics::CORNER_ALL);
			const float DividerInset = 3.2f;
			const float DividerX = OnLeft ? (Frame.x + DividerInset) : (Frame.x + Frame.w - DividerInset);
			const float DividerPadY = 2.6f;
			const CUIRect Divider{DividerX - 0.55f, Frame.y + DividerPadY, 1.1f, FrameH - DividerPadY * 2.0f};
			DrawRoundedSurface(Ui(), Divider, IconColor, ColorRGBA(), 0.55f, 0.0f, IGraphics::CORNER_ALL);
			// 方向规则：右栏展开→`>`、右栏收起→`<`；左栏镜像。
			// 尖括号走图标交换轨道（烘焙帧条形变 / 静止态字形），不再用自由四边形手绘，
			// 过渡与静止态都是同一套抗锯齿字形。
			const bool Collapsed = CollapsedT >= 0.5f;
			const bool PointRight = (!OnLeft && !Collapsed) || (OnLeft && Collapsed);
			const ui_widget::SIconSwapBinding Chevron = ui_widget::ResolveIconSwapBinding(
				TabBarUiContext(), EQmIconSwapPair::CHEVRON_HORIZONTAL,
				EQmIcon::CHEVRON_RIGHT, FontIcons::FONT_ICON_CHEVRON_RIGHT,
				EQmIcon::CHEVRON_LEFT, FontIcons::FONT_ICON_CHEVRON_LEFT,
				PointRight ? 0.0f : 1.0f, str_quickhash("settings-sidebar-toggle-chevron"), &s_SidebarCollapseButton);
			if(HoverT > 0.02f)
			{
				const float CenterY = Frame.y + Frame.h * 0.5f;
				const float MidX = OnLeft ? (DividerX + (Frame.x + Frame.w - DividerX) * 0.52f) : (Frame.x + (DividerX - Frame.x) * 0.48f);
				const float ChevSide = SETTINGS_SIDEBAR_TOGGLE_CHEVRON_BOX;
				const CUIRect ChevRect{MidX - ChevSide * 0.5f, CenterY - ChevSide * 0.5f, ChevSide, ChevSide};
				const ColorRGBA ChevColor = IconColor.WithMultipliedAlpha(HoverT);
				const ColorRGBA PrevOutline = TextRender()->GetTextOutlineColor();
				TextRender()->TextOutlineColor(PrevOutline.WithMultipliedAlpha(HoverT));
				Ui()->FlushQuadBatch();
				ui_widget::DrawIconSwapBinding(TabBarUiContext(), ChevRect, ChevColor, &Chevron);
				TextRender()->TextOutlineColor(PrevOutline);
			}
		};

		const char *pCollapseTooltip = SidebarCollapsed ? Localize("Expand sidebar") : Localize("Collapse sidebar");
		const float ToggleSize = 24.0f;
		// 页签在右侧时折叠按钮放左侧（靠内容区），页签在左侧时放右侧，并避免 Tooltip 贴屏边裁切。
		const float ExpandedToggleX = SidebarOnLeft ? (HeaderRow.x + HeaderRow.w - ToggleSize + 1.0f) : (HeaderRow.x - 1.0f);
		const float CollapsedToggleX = HeaderRow.x + (HeaderRow.w - ToggleSize) * 0.5f;
		// 与标题组前置图标共用同一视觉下沉量，避免自绘方框在高对比标题行里显得偏高。
		const CUIRect ToggleRect{
			mix(ExpandedToggleX, CollapsedToggleX, LayoutProgress),
			HeaderRow.y + (HeaderRow.h - ToggleSize) * 0.5f + ui_token::page_title::ICON_Y_OFFSET,
			ToggleSize,
			ToggleSize};
		if(SettingsPerfEnabled)
		{
			char aSettingsPerfTab[16];
			const char *pSettingsPerfTab = "none";
			if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_QmClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_TClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			char aShellExtra[192];
			str_format(aShellExtra, sizeof(aShellExtra), "context=%s page=%s tab=%s operation=%s restart=%d",
				SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), pSettingsPerfTab, SettingsPerfActiveOperation(), NeedRestart ? 1 : 0);
			LogPerfStage(Client(), "settings_shell_layout", PerfDebugElapsedMs(ShellLayoutStartTime), false, aShellExtra);
		}

		const float LayoutSidePadH = LowEndMotionBudget && SidebarAnimating ? mix(ui_token::panel::PADDING, 6.0f, LayoutQuantizedProgress) : SidePadH;
		const float SettingsTabBarButtonWidth = std::max(0.0f, (SidebarAnimating && LowEndMotionBudget ? (LayoutShell.m_TabBarRect.w - LayoutSidePadH * 2.0f) : TabBar.w) - 20.0f);
		if(!SidebarCollapsed || SidebarAnimating)
			PrepareSettingsTabLabelCache(MainView.w, SettingsTabBarButtonWidth);

		{
			CPerfTimer StageTimer;
			struct SSettingsSidebarEntry
			{
				int m_Page;
				int m_Group; // 0=搜索 1=基础 2=扩展 3=底部锚定
				EQmIcon m_Icon;
				const char *m_pFallbackIcon;
			};
			static constexpr SSettingsSidebarEntry s_aSettingsSidebarEntries[] = {
				{SETTINGS_SEARCH, 0, EQmIcon::SEARCH, FONT_ICON_MAGNIFYING_GLASS},
				{SETTINGS_GENERAL, 1, EQmIcon::GEAR, FONT_ICON_GEAR},
				{SETTINGS_TEE, 1, EQmIcon::USER, FONT_ICON_USER},
				{SETTINGS_APPEARANCE, 1, EQmIcon::EYE, FONT_ICON_EYE},
				{SETTINGS_CONTROLS, 1, EQmIcon::KEYBOARD, FONT_ICON_KEYBOARD},
				{SETTINGS_GRAPHICS, 1, EQmIcon::IMAGE, FONT_ICON_IMAGE},
				{SETTINGS_SOUND, 1, EQmIcon::SPEAKER_HIGH, FONT_ICON_MUSIC},
				{SETTINGS_ASSETS, 1, EQmIcon::FOLDER, FONT_ICON_FOLDER},
				{SETTINGS_DDNET, 2, EQmIcon::EARTH_AMERICAS, FONT_ICON_EARTH_AMERICAS},
				{SETTINGS_TCLIENT, 2, EQmIcon::TERMINAL, FONT_ICON_TERMINAL},
				{SETTINGS_QMCLIENT, 2, EQmIcon::COUNT, nullptr},
				{SETTINGS_CONTRIBUTORS, 3, EQmIcon::USERS, FONT_ICON_USERS},
#if defined(QMCLIENT_DEV_BUILD)
				{SETTINGS_DOGFOOD, 3, EQmIcon::TERMINAL, FONT_ICON_TERMINAL},
#endif
			};
			const ColorRGBA AccentColor = ResolveConfiguredAccentColor();
			// 胶囊选中底采用柔和强调色透明层：保持深色基底下「白字黑描边」的锐利对比。
			const ColorRGBA SettingsNavigationSelected = AccentColor.WithAlpha(0.22f);
			const ColorRGBA SettingsNavigationHover = AccentColor.WithAlpha(0.12f);
			const ColorRGBA DividerColor = ResolveUiSurfaceForeground(TabBarBg).WithAlpha(0.14f);

			std::array<CUIRect, SETTINGS_LENGTH> aSlots;
			std::array<SSettingsSidebarEntry, SETTINGS_LENGTH> aVisibleEntries;
			std::array<CUIRect, 4> aDividers;
			int DividerCount = 0;

			int VisibleCount = 0;
			int GroupTransitions = 0;
			int PrevGroup = -1;
			for(const auto &Entry : s_aSettingsSidebarEntries)
			{
				if(!SettingsPageVisibleInRightTabBar(Entry.m_Page))
					continue;
				if(PrevGroup != -1 && Entry.m_Group != PrevGroup)
					++GroupTransitions;
				PrevGroup = Entry.m_Group;
				++VisibleCount;
			}

			const float BaseRowHeight = ui_token::settings::TAB_HEIGHT;
			const float BaseRowGap = 4.0f;
			const float BaseDividerBlock = 11.0f;
			const float NeededHeight = VisibleCount * (BaseRowHeight + BaseRowGap) + GroupTransitions * BaseDividerBlock;
			const float Fit = (NeededHeight > TabBar.h && NeededHeight > 0.0f) ? (TabBar.h / NeededHeight) : 1.0f;
			const float RowHeight = BaseRowHeight * Fit;
			const float RowGap = BaseRowGap * Fit;
			const float DividerBlock = BaseDividerBlock * Fit;

			CUIRect ListRect = TabBar;
			const float TreeGroundY = Shell.m_TabBarRect.y + Shell.m_TabBarRect.h - 4.0f;
			int Count = 0;
			PrevGroup = -1;
			float LastRowBottom = TabBar.y;
			for(const auto &Entry : s_aSettingsSidebarEntries)
			{
				if(!SettingsPageVisibleInRightTabBar(Entry.m_Page))
					continue;
				if(PrevGroup != -1 && Entry.m_Group != PrevGroup)
				{
					CUIRect DivRow;
					ListRect.HSplitTop(DividerBlock, &DivRow, &ListRect);
					if(!CollectingMenuTextPlan && DividerCount < (int)aDividers.size())
						aDividers[DividerCount++] = DivRow;
				}
				else
				{
					ListRect.HSplitTop(RowGap, nullptr, &ListRect);
				}
				PrevGroup = Entry.m_Group;
				ListRect.HSplitTop(RowHeight, &aSlots[Count], &ListRect);
				LastRowBottom = aSlots[Count].y + aSlots[Count].h;
				aVisibleEntries[Count++] = Entry;
			}
			// 「贡献者」位于扩展页下方；开发构建的 Dogfood 紧接在「贡献者」下方。
			// 圣诞松林稳稳落在侧栏底部空白处，不与任何页签重叠。
			const float TreeMinTopY = LastRowBottom + 6.0f;
			if(!CollectingMenuTextPlan && Count > 0 && aVisibleEntries[0].m_Page == SETTINGS_SEARCH)
				QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_SEARCH, aSlots[0]);

			// 季节背景必须在布局算出分割线之后、绘制标题与胶囊页签之前绘制。
			if(!CollectingMenuTextPlan)
			{
				const auto *pAnimation = Ui()->QmAnimationRuntime();
				m_QmSeasonalSidebar.Render(Ui(), Graphics(), Shell.m_TabBarRect, pAnimation != nullptr ? pAnimation->TimeSec() : 0.0, TreeGroundY, TreeMinTopY);
			}

			// 标题按展开态宽度居中，比折叠按钮更早淡出，且描边衰减更快，避免黑边残影叠合。
			if(TitleFade > 0.02f)
			{
				const float ExpandedHeaderW = std::max(0.0f, ExpandedShell.m_TabBarRect.w - ui_token::panel::PADDING * 2.0f);
				const CUIRect ExpandedHeaderRow{
					HeaderRow.x + (HeaderRow.w - ExpandedHeaderW) * 0.5f,
					HeaderRow.y,
					ExpandedHeaderW,
					HeaderRow.h};
				const ColorRGBA PrevTitleColor = TextRender()->GetTextColor();
				const ColorRGBA PrevTitleOutline = TextRender()->GetTextOutlineColor();
				TextRender()->TextColor(PrevTitleColor.WithMultipliedAlpha(TitleFade));
				TextRender()->TextOutlineColor(PrevTitleOutline.WithMultipliedAlpha(TitleFade * TitleFade * TitleFade));
				const float TitleTextWidth = TextRender()->TextWidth(ui_token::page_title::FONT_SIZE, Localize("Settings"));
				const ui_token::page_title::STitleGroupLayout Group = ui_token::page_title::ResolveTitleGroup(ExpandedHeaderRow, TitleTextWidth);
				Ui()->DoLabel_QmIcon(&Group.m_Icon, EQmIcon::GEAR, FontIcons::FONT_ICON_GEAR, ui_token::page_title::ICON_SIZE, TEXTALIGN_MC);
				SLabelProperties TitleProps;
				TitleProps.m_EnableWidthCheck = false;
				DoSettingsMenuLabel(SETTINGS_GENERAL, -1, -1, "settings-shell-title", &Group.m_Text, Localize("Settings"), ui_token::page_title::FONT_SIZE, TEXTALIGN_MC, TitleProps);
				TextRender()->TextColor(PrevTitleColor);
				TextRender()->TextOutlineColor(PrevTitleOutline);
			}
			const bool ToggleHovered = Interactive && !Ui()->IsPopupOpen() && Ui()->MouseHovered(&ToggleRect);
			if(Interactive && Ui()->DoButtonLogic(&s_SidebarCollapseButton, 0, &ToggleRect, BUTTONFLAG_LEFT))
			{
				g_Config.m_QmSettingsSidebarCollapsed ^= 1;
			}
			float ToggleHoverAnim = ToggleHovered ? 1.0f : 0.0f;
			if(SidebarMotionEnabled)
			{
				const uint64_t ToggleHoverKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_sidebar_toggle_hover"), 0);
				ToggleHoverAnim = std::clamp(ResolveUiAnimValue(GameClient()->UiRuntimeV2()->AnimRuntime(), ToggleHoverKey, EUiAnimProperty::ALPHA, ToggleHoverAnim, 0.12f, EEasing::EASE_OUT), 0.0f, 1.0f);
			}
			if(!CollectingMenuTextPlan)
				DrawSidebarToggleIcon(ToggleRect, SidebarOnLeft, SidebarCollapsed ? 1.0f : 0.0f, ToggleHoverAnim);
			if(Interactive)
				GameClient()->m_Tooltips.DoToolTip(&s_SidebarCollapseButton, &ToggleRect, pCollapseTooltip);

			const int Pressed = ui_widget::CapsuleTabBarPressedIndex(TabBarUiContext(), aSlots.data(), Count, 0.0f);
			if(Interactive && Pressed >= 0)
				SelectSettingsPage(aVisibleEntries[Pressed].m_Page);

			if(!CollectingMenuTextPlan && DividerCount > 0)
			{
				// 中间粗、两头渐细渐隐的对称梭形分割线。
				const float DividerInset = mix(10.0f, 6.0f, LayoutProgress);
				const ColorRGBA PeakColor = DividerColor.WithAlpha(std::min(1.0f, DividerColor.a * 1.55f));
				Ui()->FlushQuadBatch();
				Graphics()->TextureClear();
				Graphics()->QuadsBegin();
				Graphics()->QuadsSetRotation(0.0f);
				constexpr int SEGMENTS = 14;
				const float MaxHalfH = 0.85f;
				for(int d = 0; d < DividerCount; ++d)
				{
					CUIRect Line = aDividers[d];
					Line.HMargin(DividerInset, &Line);
					if(Line.w <= 2.0f)
						continue;
					const float CenterY = Line.y + Line.h * 0.5f;
					for(int s = 0; s < SEGMENTS; ++s)
					{
						const float T0 = static_cast<float>(s) / SEGMENTS;
						const float T1 = static_cast<float>(s + 1) / SEGMENTS;
						const float P0 = std::sin(T0 * pi);
						const float P1 = std::sin(T1 * pi);
						const float W0 = P0 * P0;
						const float W1 = P1 * P1;
						const float X0 = Line.x + Line.w * T0;
						const float X1 = Line.x + Line.w * T1;
						const float H0 = MaxHalfH * (0.12f + 0.88f * P0);
						const float H1 = MaxHalfH * (0.12f + 0.88f * P1);
						const ColorRGBA C0 = PeakColor.WithMultipliedAlpha(W0);
						const ColorRGBA C1 = PeakColor.WithMultipliedAlpha(W1);
						const IGraphics::CColorVertex aVerts[4] = {
							IGraphics::CColorVertex(0, C0.r, C0.g, C0.b, C0.a),
							IGraphics::CColorVertex(1, C1.r, C1.g, C1.b, C1.a),
							IGraphics::CColorVertex(2, C0.r, C0.g, C0.b, C0.a),
							IGraphics::CColorVertex(3, C1.r, C1.g, C1.b, C1.a)};
						Graphics()->SetColorVertex(aVerts, 4);
						const IGraphics::CFreeformItem Item(
							vec2(X0, CenterY - H0),
							vec2(X1, CenterY - H1),
							vec2(X0, CenterY + H0),
							vec2(X1, CenterY + H1));
						Graphics()->QuadsDrawFreeform(&Item, 1);
					}
				}
				Graphics()->QuadsEnd();
				Graphics()->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
			}

			// 共享选中胶囊滑块：切换设置页签时带弹簧顺滑滑动，与顶部胶囊导航手感一致。
			int SelectedIndex = -1;
			for(int Index = 0; Index < Count; ++Index)
			{
				if(aVisibleEntries[Index].m_Page == g_Config.m_UiSettingsPage)
				{
					SelectedIndex = Index;
					break;
				}
			}
			if(!CollectingMenuTextPlan && SelectedIndex >= 0)
			{
				const CUIRect &TargetSlot = aSlots[SelectedIndex];
				CUIRect Indicator = TargetSlot;
				if(SidebarMotionEnabled)
				{
					const uint64_t ActivePillKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_sidebar_active_pill"), 0);
					auto &AnimRt = GameClient()->UiRuntimeV2()->AnimRuntime();
					Indicator.y = ResolveUiAnimSpringValue(AnimRt, ActivePillKey, EUiAnimProperty::POS_Y, TargetSlot.y, ui_token::motion::NAVIGATION_SPRING, 2);
					Indicator.h = ResolveUiAnimSpringValue(AnimRt, ActivePillKey, EUiAnimProperty::HEIGHT, TargetSlot.h, ui_token::motion::NAVIGATION_SPRING, 2);
				}
				DrawRoundedSurface(Ui(), Indicator, SettingsNavigationSelected, ColorRGBA(), ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL);
			}

			for(int Index = 0; Index < Count; ++Index)
			{
				const auto &Entry = aVisibleEntries[Index];
				const int Page = Entry.m_Page;
				const CUIRect &Slot = aSlots[Index];
				const bool Selected = g_Config.m_UiSettingsPage == Page;
				const bool Hovered = !SidebarAnimating && Interactive && !Ui()->IsPopupOpen() && Ui()->MouseHovered(&Slot);
				const char *pLabelText = m_SettingsTabLabels.Get(Page);
				const float HoverTarget = Hovered ? 1.0f : 0.0f;
				float HoverStrength = HoverTarget;
				if(!Ui()->RenderOnly() && !SidebarAnimating)
				{
					const uint64_t HoverKey = BuildUiAnimNodeKey(MakeUiScopeHash("settings_sidebar_hover"), static_cast<uint64_t>(Page + 1));
					HoverStrength = std::clamp(ResolveUiAnimValue(GameClient()->UiRuntimeV2()->AnimRuntime(), HoverKey, EUiAnimProperty::ALPHA, HoverTarget, 0.12f, EEasing::EASE_OUT), 0.0f, 1.0f);
				}

				if(!CollectingMenuTextPlan && !Selected && HoverStrength > 0.01f)
					DrawRoundedSurface(Ui(), Slot, SettingsNavigationHover.WithMultipliedAlpha(HoverStrength), ColorRGBA(), ui_token::radius::PILL, 0.0f, IGraphics::CORNER_ALL);

				const ColorRGBA ActiveComposited = CompositeUiSurface(Selected ? SettingsNavigationSelected : ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), TabBarBg);
				const bool ForceDarkText = Selected && UiSurfaceLuminance(ActiveComposited) > 0.45f;
				const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
				const ColorRGBA PreviousOutlineColor = TextRender()->GetTextOutlineColor();
				if(ForceDarkText)
				{
					const ColorRGBA DarkFg = ui_token::color::TEXT_FORCED_DARK;
					TextRender()->TextColor(DarkFg);
					TextRender()->TextOutlineColor(ResolveUiTextOutlineColor(DarkFg, QmUiTextOutlineFadeAlpha(PreviousOutlineColor)));
				}
				else if(!Selected)
				{
					const float IdleAlpha = 0.88f + 0.12f * HoverStrength;
					TextRender()->TextColor(PreviousTextColor.WithMultipliedAlpha(IdleAlpha));
					TextRender()->TextOutlineColor(PreviousOutlineColor.WithMultipliedAlpha(IdleAlpha));
				}

				const auto DrawEntryIcon = [&](const CUIRect &Box, float Size) {
					if(Page == SETTINGS_QMCLIENT)
					{
						// 复用栖梦客户端正式 SDF 兔耳 logo，不用收藏星标替代。
						if(!CollectingMenuTextPlan)
						{
							const CUIRect LogoRect{
								Box.x + (Box.w - Size) * 0.5f,
								Box.y + (Box.h - Size) * 0.5f,
								Size,
								Size};
							const ColorRGBA LogoColor = ConfiguredQmUiIconColor(TextRender()->GetTextColor());
							Ui()->FlushQuadBatch();
							GameClient()->m_QmClient.TitleBadge().RenderLogo(Graphics(), LogoRect, LogoColor);
						}
					}
					else
					{
						Ui()->DoLabel_QmIcon(&Box, Entry.m_Icon, Entry.m_pFallbackIcon, Size, TEXTALIGN_MC);
					}
				};

				// 图标尺寸在展开/动画/折叠全程保持恒定，避免途中触发字形重光栅化产生残影；
				// 仅平滑插值 X 坐标到居中位。
				const float IconBoxW = 18.0f;
				const float ExpandedIconX = Slot.x + 12.0f;
				const float CollapsedIconX = Slot.x + (Slot.w - IconBoxW) * 0.5f;
				const float IconX = mix(ExpandedIconX, CollapsedIconX, LayoutProgress);
				const CUIRect IconRect{SidebarAnimating ? IconX : std::round(IconX), Slot.y, IconBoxW, Slot.h};
				const float IconSize = std::min(13.5f, Slot.h * 0.56f);
				DrawEntryIcon(IconRect, IconSize);

				if(LabelFade > 0.02f)
				{
					const ColorRGBA IconTextColor = TextRender()->GetTextColor();
					const ColorRGBA IconOutlineColor = TextRender()->GetTextOutlineColor();
					TextRender()->TextColor(IconTextColor.WithMultipliedAlpha(LabelFade));
					// 描边比填充淡得更快，防止低透明度下黑色描边显露成暗灰残影。
					TextRender()->TextOutlineColor(IconOutlineColor.WithMultipliedAlpha(LabelFade * LabelFade * LabelFade));
					const float ExpandedSlotW = std::max(0.0f, ExpandedShell.m_TabBarRect.w - ui_token::panel::PADDING * 2.0f);
					const float LabelX = ExpandedIconX + IconBoxW + 8.0f;
					const float LabelW = std::max(0.0f, (Slot.x + ExpandedSlotW - 6.0f) - LabelX);
					const CUIRect LabelRect{LabelX, Slot.y, LabelW, Slot.h};
					SLabelProperties Props;
					// 折叠淡出期间禁用截断省略号，避免宽→窄瞬间文字闪成 "..."。
					Props.m_MaxWidth = SidebarAnimating ? -1.0f : LabelRect.w;
					Props.m_MinimumFontSize = ui_token::settings::TAB_FONT_SIZE;
					Props.m_EllipsisAtEnd = !SidebarAnimating;
					Ui()->DoLabel(&LabelRect, pLabelText, ui_token::settings::TAB_FONT_SIZE, TEXTALIGN_ML, Props);
					TextRender()->TextColor(IconTextColor);
					TextRender()->TextOutlineColor(IconOutlineColor);
				}

				if(LayoutProgress > 0.9f && Interactive)
					GameClient()->m_Tooltips.DoToolTip(&m_aSettingsTabButtons[Page], &Slot, pLabelText);

				TextRender()->TextColor(PreviousTextColor);
				TextRender()->TextOutlineColor(PreviousOutlineColor);
			}
			if(!CollectingMenuTextPlan)
				Ui()->ClipDisable();

			if(SettingsPerfEnabled)
			{
				char aSettingsPerfTab[16];
				const char *pSettingsPerfTab = "none";
				if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
				{
					str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_QmClientSettingsTab);
					pSettingsPerfTab = aSettingsPerfTab;
				}
				else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
				{
					str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_TClientSettingsTab);
					pSettingsPerfTab = aSettingsPerfTab;
				}
				char aTabBarExtra[128];
				str_format(aTabBarExtra, sizeof(aTabBarExtra), "context=%s page=%s tab=%s operation=%s", SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), pSettingsPerfTab, SettingsPerfActiveOperation());
				LogPerfStage(Client(), "settings_tabbar", StageTimer.ElapsedMs(), false, aTabBarExtra);
			}
		}
	}
	if(!CollectingMenuTextPlan && !Ui()->MeasurementOnly() && g_Config.m_UiSettingsPage != SETTINGS_TEE && m_SettingsCardDeckDisplayState.EnterView(CurrentSettingsCardDisplayViewKey()))
	{
		m_SettingsCardDeck.BeginDisplayCycle(++m_SettingsCardDeckDisplayCycle, true);
		if(g_Config.m_UiSettingsPage == SETTINGS_SEARCH)
			m_FocusSettingsSearchOnEntry = true;
	}

	if(!CollectingMenuTextPlan)
	{
		if(!s_SettingsTransitionInitialized)
		{
			s_PrevSettingsPage = g_Config.m_UiSettingsPage;
			s_SettingsTransitionInitialized = true;
			if(g_Config.m_UiSettingsPage == SETTINGS_TEE || g_Config.m_UiSettingsPage == SETTINGS_PLAYER)
				m_TeeEntranceStartTime = time_get();
		}
		else if(g_Config.m_UiSettingsPage != s_PrevSettingsPage)
		{
			Ui()->CancelTouchInput();
			CommitSettingsTeeSkinEdits();
			// 分类切换序号：主题/语言列表据此重放入场动画。
			m_SettingsListEntryRestartSeq++;
			if(s_PrevSettingsPage == SETTINGS_TEE && g_Config.m_UiSettingsPage != SETTINGS_TEE)
				FinalizeTeeListDrainPerfSession();
			if(g_Config.m_UiSettingsPage == SETTINGS_SEARCH)
				m_FocusSettingsSearchOnEntry = true;
			if(g_Config.m_UiSettingsPage == SETTINGS_TEE || g_Config.m_UiSettingsPage == SETTINGS_PLAYER)
				m_TeeEntranceStartTime = time_get();
			if(PerfDebugEnabled())
			{
				char aPayload[160];
				str_format(aPayload, sizeof(aPayload), "event=page_switch from=%s to=%s dur_ms=%.3f source=settings_page_switch",
					SettingsPageName(s_PrevSettingsPage), SettingsPageName(g_Config.m_UiSettingsPage), 0.0);
				QmPerfLogPayload("perf/interaction", aPayload, Client(), "settings");
			}
			char aWindowTab[16];
			const char *pWindowTab = "none";
			if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
			{
				str_format(aWindowTab, sizeof(aWindowTab), "%d", m_QmClientSettingsTab);
				pWindowTab = aWindowTab;
			}
			else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
			{
				str_format(aWindowTab, sizeof(aWindowTab), "%d", m_TClientSettingsTab);
				pWindowTab = aWindowTab;
			}
			if(m_SettingsPerfLastPage != -1)
				StartSettingsPerfFixedWindow("settings_tab_switch", SettingsPerfContextName(), CurrentQmUiPerfPage(), pWindowTab, 30);
			// 设置页卡片使用稳定位置呈现。整页位移会在半透明卡片移动时露出壳层底色，
			// 表现为仅在开启动效后出现的背景闪烁。
			s_PrevSettingsPage = g_Config.m_UiSettingsPage;
		}
	}

	CUIRect ContentView = MainView;
	m_SettingsPageSwitchActive = false;

	{
		CPerfTimer StageTimer;
		if(!CollectingMenuTextPlan && SidebarAnimating)
			Ui()->ClipEnable(&Shell.m_ContentPanelRect);
		std::optional<CScopedMenuTextVisibleGuard> TextVisibleGuard;
		if(!CollectingMenuTextPlan)
			TextVisibleGuard.emplace(this);
		const int PreviousTextContextPage = m_SettingsTextContextPage;
		const int PreviousTextContextTab = m_SettingsTextContextTab;
		const int PreviousTextContextSubtab = m_SettingsTextContextSubtab;
		m_SettingsTextContextPage = g_Config.m_UiSettingsPage;
		m_SettingsTextContextTab = SettingsTextPlanVisibleContext(false)[2];
		m_SettingsTextContextSubtab = m_SettingsTextContextTab;
		int NumSections = 0;
		int NumSectionsVisible = 0;
		if(g_Config.m_UiSettingsPage == SETTINGS_GENERAL)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_GENERAL);
			RenderSettingsGeneral(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_TEE)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_TEE);
			RenderSettingsTee(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_APPEARANCE)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_APPEARANCE);
			RenderSettingsAppearance(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_CONTROLS)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_CONTROLS);
			m_MenusSettingsControls.Render(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_GRAPHICS)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_GRAPHICS);
			RenderSettingsGraphics(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_SOUND)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_SOUND);
			RenderSettingsSound(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_DDNET)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_DDNET);
			RenderSettingsDDNet(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_ASSETS)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_ASSETS);
			RenderSettingsCustom(ContentView);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_SETTINGS_RESERVED0);
			RenderSettingsTClient(ContentView, CollectingMenuTextPlan);
			if(!CollectingMenuTextPlan)
				m_SettingsRuntimeMetadata.m_LastTClientTab = m_TClientSettingsTab;
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_RESERVED0);
			RenderSettingsQmClient(ContentView, CollectingMenuTextPlan);
			if(!CollectingMenuTextPlan)
				m_SettingsRuntimeMetadata.m_LastQmTab = m_QmClientSettingsTab;
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_SEARCH)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_RESERVED0);
			RenderSettingsGlobalSearch(ContentView, CollectingMenuTextPlan);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_CONTRIBUTORS)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_RESERVED1);
			RenderSettingsContributors(ContentView, CollectingMenuTextPlan);
		}
#if defined(QMCLIENT_DEV_BUILD)
		else if(g_Config.m_UiSettingsPage == SETTINGS_DOGFOOD)
		{
			if(!CollectingMenuTextPlan)
				GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_RESERVED1);
			RenderSettingsDogfood(ContentView, CollectingMenuTextPlan);
		}
#endif
		else
		{
			dbg_assert_failed("ui_settings_page invalid");
		}
		char aContentTab[16];
		const char *pTab = "none";
		if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
		{
			str_format(aContentTab, sizeof(aContentTab), "%d", m_QmClientSettingsTab);
			pTab = aContentTab;
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
		{
			str_format(aContentTab, sizeof(aContentTab), "%d", m_TClientSettingsTab);
			pTab = aContentTab;
		}
		if(SettingsPerfEnabled)
		{
			char aContentExtra[192];
			str_format(aContentExtra, sizeof(aContentExtra), "context=%s page=%s transition=0 sections=%d sections_visible=%d tab=%s operation=%s", SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), NumSections, NumSectionsVisible, pTab, SettingsPerfActiveOperation());
			LogPerfStage(Client(), "settings_page_content", StageTimer.ElapsedMs(), false, aContentExtra);
		}
		m_SettingsTextContextPage = PreviousTextContextPage;
		m_SettingsTextContextTab = PreviousTextContextTab;
		m_SettingsTextContextSubtab = PreviousTextContextSubtab;
		if(!CollectingMenuTextPlan && SidebarAnimating)
			Ui()->ClipDisable();
	}

	if(!CollectingMenuTextPlan && m_SettingsPerfLastPage == g_Config.m_UiSettingsPage)
	{
		if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT && m_SettingsPerfLastTClientTab != -1 && m_SettingsPerfLastTClientTab != m_TClientSettingsTab)
		{
			char aTab[16];
			str_format(aTab, sizeof(aTab), "%d", m_TClientSettingsTab);
			StartSettingsPerfFixedWindow("settings_subtab_switch", SettingsPerfContextName(), CurrentQmUiPerfPage(), aTab, 30);
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT && m_SettingsPerfLastQmClientTab != -1 && m_SettingsPerfLastQmClientTab != m_QmClientSettingsTab)
		{
			char aTab[16];
			str_format(aTab, sizeof(aTab), "%d", m_QmClientSettingsTab);
			StartSettingsPerfFixedWindow("settings_subtab_switch", SettingsPerfContextName(), CurrentQmUiPerfPage(), aTab, 30);
		}
	}
	if(!CollectingMenuTextPlan)
	{
		m_SettingsPerfLastPage = g_Config.m_UiSettingsPage;
		m_SettingsPerfLastTClientTab = m_TClientSettingsTab;
		m_SettingsPerfLastQmClientTab = m_QmClientSettingsTab;

		m_SettingsRuntimeMetadata.m_LastPage = g_Config.m_UiSettingsPage;
		m_SettingsRuntimeMetadata.m_Valid = true;
	}

	{
		const int64_t StageStartTime = PerfDebugStartTime();
		if(SettingsPerfEnabled)
		{
			char aSettingsPerfTab[16];
			const char *pSettingsPerfTab = "none";
			if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_QmClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_TClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			char aOverlayExtra[160];
			str_format(aOverlayExtra, sizeof(aOverlayExtra), "context=%s page=%s tab=%s operation=%s active=0",
				SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), pSettingsPerfTab, SettingsPerfActiveOperation());
			LogPerfStage(Client(), "settings_transition_overlay", PerfDebugElapsedMs(StageStartTime), false, aOverlayExtra);
		}
	}
	const auto RestartClient = [this] {
		if(Client()->State() == IClient::STATE_ONLINE || GameClient()->Editor()->HasUnsavedData())
			m_Popup = POPUP_RESTART;
		else
			Client()->Restart();
	};
	if(NeedRestart)
	{
		const int64_t StageStartTime = PerfDebugStartTime();
		const SSettingsContentMetrics RestartMetrics = ResolveSettingsContentMetrics(MainView.w);
		CUIRect RestartWarning, RestartButton;
		RestartBar.VSplitRight(125.0f * RestartMetrics.m_UiScale, &RestartWarning, &RestartButton);
		RestartWarning.VSplitRight(RestartMetrics.m_SectionGap, &RestartWarning, nullptr);
		if(m_NeedRestartUpdate)
		{
			TextRender()->TextColor(1.0f, 0.4f, 0.4f, 1.0f);
			DoSettingsMenuLabel(g_Config.m_UiSettingsPage, -1, -1, "settings-restart-update-warning", &RestartWarning, Localize("DDNet Client needs to be restarted to complete update!"), RestartMetrics.m_HeadlineSize, TEXTALIGN_ML);
			TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			DoSettingsMenuLabel(g_Config.m_UiSettingsPage, -1, -1, "settings-restart-required-warning", &RestartWarning, Localize("You must restart the game for all settings to take effect."), RestartMetrics.m_HeadlineSize, TEXTALIGN_ML);
		}

		static CButtonContainer s_RestartButton;
		if(DoSettingsButton_Menu(g_Config.m_UiSettingsPage, -1, -1, &s_RestartButton, "settings-restart-button", Localize("Restart"), 0, &RestartButton, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), 0.0f, RestartMetrics.m_BodySize))
		{
			if(m_AssetsEditorState.m_Open && m_AssetsEditorState.m_HasUnsavedChanges)
			{
				AssetsEditorRequestAction({EAssetsEditorAction::CLOSE});
				s_AssetsEditorExitRequest = {std::nullopt, true};
			}
			else
			{
				RestartClient();
			}
		}
		if(SettingsPerfEnabled)
		{
			char aSettingsPerfTab[16];
			const char *pSettingsPerfTab = "none";
			if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_QmClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
			{
				str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_TClientSettingsTab);
				pSettingsPerfTab = aSettingsPerfTab;
			}
			char aRestartExtra[160];
			str_format(aRestartExtra, sizeof(aRestartExtra), "context=%s page=%s tab=%s operation=%s",
				SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), pSettingsPerfTab, SettingsPerfActiveOperation());
			LogPerfStage(Client(), "settings_restart_bar", PerfDebugElapsedMs(StageStartTime), false, aRestartExtra);
		}
	}
	if(SettingsPerfEnabled)
	{
		char aSettingsPerfTab[16];
		const char *pSettingsPerfTab = "none";
		if(g_Config.m_UiSettingsPage == SETTINGS_QMCLIENT)
		{
			str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_QmClientSettingsTab);
			pSettingsPerfTab = aSettingsPerfTab;
		}
		else if(g_Config.m_UiSettingsPage == SETTINGS_TCLIENT)
		{
			str_format(aSettingsPerfTab, sizeof(aSettingsPerfTab), "%d", m_TClientSettingsTab);
			pSettingsPerfTab = aSettingsPerfTab;
		}
		char aRenderTotalExtra[160];
		str_format(aRenderTotalExtra, sizeof(aRenderTotalExtra), "context=%s page=%s tab=%s operation=%s",
			SettingsPerfContextName(), SettingsPageName(g_Config.m_UiSettingsPage), pSettingsPerfTab, SettingsPerfActiveOperation());
		LogPerfStage(Client(), "settings_render_total", PerfDebugElapsedMs(SettingsRenderStartTime), false, aRenderTotalExtra);
	}
	Ui()->SetDropDownFontSize(PreviousDropDownFontSize);
	m_SettingsShellLayoutValid = false;
	if(Interactive && !m_AssetsEditorState.m_PendingAction)
	{
		if(!m_AssetsEditorState.m_Open)
		{
			if(s_AssetsEditorExitRequest.m_DestinationPage)
				g_Config.m_UiSettingsPage = *s_AssetsEditorExitRequest.m_DestinationPage;
			else if(s_AssetsEditorExitRequest.m_Restart)
				RestartClient();
		}
		s_AssetsEditorExitRequest = {};
	}
	if(!CollectingMenuTextPlan)
	{
		// 子页签、主题页签等切换发生在内容渲染内部；在帧尾用最终上下文补探针，
		// 起点回填到本帧开头，避免把发生切换的这一帧漏出首屏延迟统计。
		const std::array<int, 3> VisibleContext = SettingsTextPlanVisibleContext(false);
		if(VisibleContext[1] != m_SettingsTextVisibleLatencyPage ||
			VisibleContext[2] != m_SettingsTextVisibleLatencyTab)
			BeginSettingsTextVisibleLatencyProbe("tab_switch", SettingsFrameStartNs);
	}
}

bool CMenus::RenderHslaScrollbars(CUIRect *pRect, unsigned int *pColor, bool Alpha, float DarkestLight, const SSettingsContentMetrics &Metrics)
{
	const unsigned PrevPackedColor = *pColor;
	ColorHSLA Color(*pColor, Alpha);
	const ColorHSLA OriginalColor = Color;
	const char *apLabels[] = {Localize("Hue"), Localize("Sat."), Localize("Lht."), Localize("Alpha")};
	const float SizePerEntry = Metrics.m_LineHeight;
	const float MarginPerEntry = Metrics.m_LineSpacing;
	const float PreviewMargin = std::max(1.0f, Metrics.m_LineSpacing * 0.5f);
	const float RowsHeight = ResolveSettingsHslaRowsHeight(Metrics, Alpha);
	const float PreviewHeight = ResolveSettingsHslaPreviewSize(Metrics, Alpha);
	const float OffY = std::max(0.0f, RowsHeight - PreviewHeight);

	CUIRect Preview;
	pRect->VSplitLeft(std::min(pRect->w, PreviewHeight), &Preview, nullptr);
	Preview.HSplitTop(OffY / 2.0f, nullptr, &Preview);
	Preview.HSplitTop(PreviewHeight, &Preview, nullptr);

	Preview.Draw(ColorRGBA(0.15f, 0.15f, 0.15f, 1.0f), IGraphics::CORNER_ALL, ui_token::radius::BASE + PreviewMargin);
	Preview.Margin(PreviewMargin, &Preview);
	Preview.Draw(color_cast<ColorRGBA>(Color.UnclampLighting(DarkestLight)), IGraphics::CORNER_ALL, ui_token::radius::BASE + PreviewMargin);

	const qm_picker_color::STrackOptions TrackOptions{DarkestLight, true};
	const auto RenderTrack = [&](CUIRect Rail, const qm_picker_color::SChannelTrack &Track) {
		if(Ui()->DrawingSuppressed() || Track.m_NumStops < 2 || Rail.w <= 0.0f || Rail.h <= 0.0f)
			return;
		SQmColorGradient Gradient;
		Gradient.m_NumColors = std::min(Track.m_NumStops, (int)Gradient.m_aColors.size());
		std::copy_n(Track.m_aStops.begin(), Gradient.m_NumColors, Gradient.m_aColors.begin());
		SRoundedSurfaceParams Params;
		Params.m_Radius = Rail.h * 0.5f;
		Params.m_PixelSize = Ui()->PixelSize();
		DrawRoundedGradientSurface(Graphics(), Rail, Gradient, 1.0f, ui_token::color::COLOR_TRANSPARENT, Params);
	};

	const int EntryCount = 3 + Alpha;
	for(int i = 0; i < EntryCount; i++)
	{
		CUIRect Button, Label;
		pRect->HSplitTop(SizePerEntry, &Button, pRect);
		if(i + 1 < EntryCount)
			pRect->HSplitTop(MarginPerEntry, nullptr, pRect);
		Button = ResolveSettingsHslaSliderRect(Button, Metrics, Alpha, &Label);
		Label.VMargin(Metrics.m_LineSpacing, &Label);

		CUIRect Rail;
		Button.HMargin(2.0f, &Rail);

		char aBuf[32];

		// Hue
		if(i == 0)
			str_format(aBuf, sizeof(aBuf), "%s: %.1f° (%03d)", apLabels[i], Color[i] * 360.0f, round_to_int(Color[i] * 255.0f));
		// Lht
		else if(i == 2)
		{
			// handle internal light clamping, see `UnclampLighting`
			float Lht = DarkestLight + Color[i] * (1.0f - DarkestLight);
			str_format(aBuf, sizeof(aBuf), "%s: %.1f%% (%03d)", apLabels[i], Lht * 100.0f, round_to_int(Color[i] * 255.0f));
		}
		// Sat and Alpha
		else
			str_format(aBuf, sizeof(aBuf), "%s: %.1f%% (%03d)", apLabels[i], Color[i] * 100.0f, round_to_int(Color[i] * 255.0f));
		Ui()->DoLabel(&Label, aBuf, Metrics.m_BodySize, TEXTALIGN_ML);

		const ColorRGBA DisplayedColor = color_cast<ColorRGBA>(Color.UnclampLighting(DarkestLight));
		const qm_picker_color::SChannelTrack Track = qm_picker_color::ResolveChannelTrack(
			qm_picker_color::ETrackSpace::HSLA,
			i,
			color_cast<ColorHSVA>(Color),
			DisplayedColor,
			Color,
			{},
			TrackOptions);
		RenderTrack(Rail, Track);

		ColorRGBA HandleColor = DisplayedColor;
		if(i == 0)
			HandleColor = color_cast<ColorRGBA>(ColorHSLA(Color.h, 1.0f, 0.5f, 1.0f));

		const void *pSliderId = &((char *)pColor)[i];
		Color[i] = Ui()->DoScrollbarHLogic(pSliderId, &Button, Color[i]);
		ui_widget::RenderHorizontalSlider(ui_widget::ControlContext(Ui()), pSliderId, Button, Color[i], &HandleColor, false);
	}

	if(OriginalColor != Color)
	{
		*pColor = Color.Pack(Alpha);
	}
	return PrevPackedColor != *pColor;
}

void CMenus::RenderSettingsAppearance(CUIRect MainView)
{
	const auto AppearanceMetrics = ResolveSettingsContentMetrics(MainView.w);
	const float AppearanceUiScale = AppearanceMetrics.m_UiScale;
	const SSettingsSubTabLayoutFrame AppearanceSubTabs = ResolveSettingsSubTabLayout(MainView, AppearanceUiScale);
	const CUIRect TabBar = AppearanceSubTabs.m_TabBarRect;
	MainView = AppearanceSubTabs.m_ContentRect;
	const float TabWidth = TabBar.w / (float)NUMBER_OF_APPEARANCE_TABS;
	static CButtonContainer s_aPageTabs[NUMBER_OF_APPEARANCE_TABS] = {};
	static CQmLocalizedLabelCache s_AppearanceTabNames;
	s_AppearanceTabNames.Refresh(g_Config.m_ClLanguagefile,
		{
			Localizable("HUD"),
			Localizable("Chat"),
			Localizable("Name Plate"),
			Localizable("Hook Collisions"),
			Localizable("Entity layer"),
			Localizable("Laser"),
		});

	CUIRect aAppearanceTabSlots[NUMBER_OF_APPEARANCE_TABS];
	float aLabelWidths[NUMBER_OF_APPEARANCE_TABS];
	float CombinedWidth = 0.0f;
	float LongestLabel = 0.0f;
	for(int Tab = APPEARANCE_TAB_HUD; Tab < NUMBER_OF_APPEARANCE_TABS; ++Tab)
	{
		const float Width = TextRender()->TextWidth(ui_token::settings::TAB_FONT_SIZE, s_AppearanceTabNames.Get(Tab)) + 2.0f * ui_token::spacing::SM;
		aLabelWidths[Tab] = Width;
		CombinedWidth += Width;
		LongestLabel = std::max(LongestLabel, Width);
	}
	// 长译名可使用短页签的余量，字号和描边继续与其它页面一致。
	const bool FitLabels = LongestLabel > TabWidth && CombinedWidth <= TabBar.w;
	const float ExtraWidth = (TabBar.w - CombinedWidth) / static_cast<float>(NUMBER_OF_APPEARANCE_TABS);
	CUIRect AppearanceTabsRemainder = TabBar;
	for(int Tab = APPEARANCE_TAB_HUD; Tab < NUMBER_OF_APPEARANCE_TABS; ++Tab)
	{
		const float Width = FitLabels ? aLabelWidths[Tab] + ExtraWidth : TabWidth;
		AppearanceTabsRemainder.VSplitLeft(Width, &aAppearanceTabSlots[Tab], &AppearanceTabsRemainder);
	}
	const int ActiveAppearanceTab = std::clamp(m_AppearanceSettingsTab, (int)APPEARANCE_TAB_HUD, (int)NUMBER_OF_APPEARANCE_TABS - 1);
	const IUiContext AppearanceTabBarCtx = TabBarUiContext();
	m_AppearanceSettingsTab = ui_widget::CapsuleTabBar(AppearanceTabBarCtx, MakeUiScopeHash("settings_appearance_tabs_capsule"), aAppearanceTabSlots, NUMBER_OF_APPEARANCE_TABS, ActiveAppearanceTab, SettingsCapsuleTabBarStyle());

	for(int Tab = APPEARANCE_TAB_HUD; Tab < NUMBER_OF_APPEARANCE_TABS; ++Tab)
	{
		DoButton_MenuTab(&s_aPageTabs[Tab], s_AppearanceTabNames.Get(Tab), m_AppearanceSettingsTab == Tab, &aAppearanceTabSlots[Tab], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	}

	static const char *const s_apTabs[] = {"appearance-hud", "appearance-chat", "appearance-name-plate", "appearance-hook-collision", "appearance-entity", "appearance-laser"};
	RenderSettingsCatalogPage(MainView, s_apTabs[std::clamp(m_AppearanceSettingsTab, 0, NUMBER_OF_APPEARANCE_TABS - 1)]);
}

void CMenus::RenderSettingsDDNet(CUIRect MainView)
{
	// DDNet 页内子页签（不是一级页签）：常规 / 网络补偿。
	// 写法与外观页同源：ResolveSettingsSubTabLayout 让出页签高度，胶囊页签条统一由
	// ui_widget::CapsuleTabBar 画滑块、DoButton_MenuTab 画文字，选中项写回 qm_ddnet_tab。
	const SSettingsSubTabLayoutFrame DDNetSubTabs = ResolveSettingsSubTabLayout(MainView, ResolveSettingsContentMetrics(MainView.w).m_UiScale);
	MainView = DDNetSubTabs.m_ContentRect;
	const CUIRect TabBar = DDNetSubTabs.m_TabBarRect;
	const float TabWidth = TabBar.w / (float)NUMBER_OF_DDNET_TABS;
	static CButtonContainer s_aDdnetPageTabs[NUMBER_OF_DDNET_TABS] = {};
	static CQmLocalizedLabelCache s_DdnetTabNames;
	s_DdnetTabNames.Refresh(g_Config.m_ClLanguagefile,
		{
			Localizable("General"),
			Localizable("Network compensation"),
		});
	CUIRect aDdnetTabSlots[NUMBER_OF_DDNET_TABS];
	CUIRect DdnetTabsRemainder = TabBar;
	for(int Tab = DDNET_TAB_GENERAL; Tab < NUMBER_OF_DDNET_TABS; ++Tab)
		DdnetTabsRemainder.VSplitLeft(TabWidth, &aDdnetTabSlots[Tab], &DdnetTabsRemainder);
	const int ActiveDdnetTab = std::clamp(g_Config.m_QmDdnetTab, (int)DDNET_TAB_GENERAL, (int)NUMBER_OF_DDNET_TABS - 1);
	if(g_Config.m_QmDdnetTab != ActiveDdnetTab)
		g_Config.m_QmDdnetTab = ActiveDdnetTab;
	const IUiContext DdnetTabBarCtx = TabBarUiContext();
	const int SelectedDdnetTab = ui_widget::CapsuleTabBar(DdnetTabBarCtx, MakeUiScopeHash("settings_ddnet_tabs_capsule"), aDdnetTabSlots, NUMBER_OF_DDNET_TABS, ActiveDdnetTab, SettingsCapsuleTabBarStyle());
	// 预暖/测量趟只画不提交：页签切换必须由真实输入驱动。
	const int EffectiveDdnetTab = SelectedDdnetTab >= 0 && SelectedDdnetTab < NUMBER_OF_DDNET_TABS ? SelectedDdnetTab : ActiveDdnetTab;
	if(!Ui()->RenderOnly())
		g_Config.m_QmDdnetTab = EffectiveDdnetTab;
	for(int Tab = DDNET_TAB_GENERAL; Tab < NUMBER_OF_DDNET_TABS; ++Tab)
		DoButton_MenuTab(&s_aDdnetPageTabs[Tab], s_DdnetTabNames.Get(Tab), EffectiveDdnetTab == Tab, &aDdnetTabSlots[Tab], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);
	// 子页签直接对应卡片目录页 key：卡片归属页由注册表决定，这里只决定渲染哪一页。
	RenderSettingsCatalogPage(MainView, EffectiveDdnetTab == DDNET_TAB_PREDICTION ? "ddnet-prediction" : "ddnet");
}

CUi::EPopupMenuFunctionResult CMenus::PopupMapPicker(void *pContext, CUIRect View, bool Active)
{
	CPopupMapPickerContext *pPopupContext = static_cast<CPopupMapPickerContext *>(pContext);
	CMenus *pMenus = pPopupContext->m_pMenus;

	static CListBox s_ListBox;
	s_ListBox.SetActive(Active);
	s_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::POPUP);
	s_ListBox.SetScrollProfile(EQmScrollProfile::POPUP_LIST);
	s_ListBox.DoStart(20.0f, pPopupContext->m_vMaps.size(), 1, 3, -1, &View, false);
	// 行内图标与文件名同一字号：图标盒传 IconBox(字号)，绘制出来字形才等于文字。
	const float MapRowTextSize = ResolveSettingsContentMetrics(View.w).m_SmallSize;
	const float MapRowIconBox = ui_token::control::IconBox(MapRowTextSize);

	int MapIndex = 0;
	for(auto &Map : pPopupContext->m_vMaps)
	{
		const int ItemIndex = MapIndex++;
		const CListboxItem Item = s_ListBox.DoNextItem(&Map, ItemIndex == pPopupContext->m_Selection);
		if(!Item.m_Visible)
			continue;

		CUIRect Label, Icon;
		Item.m_Rect.VSplitLeft(20.0f, &Icon, &Label);

		char aLabelText[IO_MAX_PATH_LENGTH];
		if(Map.m_aValuePrefix[0] != '\0')
			str_format(aLabelText, sizeof(aLabelText), "%s/%s", Map.m_aValuePrefix, Map.m_aFilename);
		else
			str_copy(aLabelText, Map.m_aFilename);
		if(Map.m_IsDirectory)
			str_append(aLabelText, "/");

		EQmIcon IconType;
		const char *pIconType;
		if(!Map.m_IsDirectory)
		{
			IconType = EQmIcon::MAP;
			pIconType = FONT_ICON_MAP;
		}
		else
		{
			if(!str_comp(Map.m_aFilename, ".."))
			{
				IconType = EQmIcon::FOLDER_TREE;
				pIconType = FONT_ICON_FOLDER_TREE;
			}
			else
			{
				IconType = EQmIcon::FOLDER;
				pIconType = FONT_ICON_FOLDER;
			}
		}

		pMenus->Ui()->DoLabel_QmIcon(&Icon, IconType, pIconType, MapRowIconBox, TEXTALIGN_ML);

		pMenus->Ui()->DoLabel(&Label, aLabelText, MapRowTextSize, TEXTALIGN_ML);
	}

	const int NewSelected = s_ListBox.DoEnd();
	pPopupContext->m_Selection = NewSelected >= 0 && NewSelected < (int)pPopupContext->m_vMaps.size() ? NewSelected : -1;
	if((s_ListBox.WasItemSelected() || s_ListBox.WasItemActivated()) && pPopupContext->m_Selection >= 0)
	{
		const CMapListItem &SelectedItem = pPopupContext->m_vMaps[pPopupContext->m_Selection];

		if(SelectedItem.m_IsDirectory)
		{
			if(!str_comp(SelectedItem.m_aFilename, ".."))
			{
				dbg_assert(fs_parent_dir(pPopupContext->m_aCurrentMapFolder) == 0, "Parent folder item selected but there is no parent folder");
			}
			else
			{
				str_append(pPopupContext->m_aCurrentMapFolder, "/");
				str_append(pPopupContext->m_aCurrentMapFolder, SelectedItem.m_aFilename);
			}
			pPopupContext->MapListPopulate();
		}
		else
		{
			char aSelectedValue[IO_MAX_PATH_LENGTH];
			char aRelativeValue[IO_MAX_PATH_LENGTH];
			if(pPopupContext->m_aCurrentMapFolder[0] != '\0')
				str_format(aRelativeValue, sizeof(aRelativeValue), "%s/%s", pPopupContext->m_aCurrentMapFolder, SelectedItem.m_aFilename);
			else
				str_copy(aRelativeValue, SelectedItem.m_aFilename);
			const char *pValuePrefix = SelectedItem.m_aValuePrefix[0] != '\0' ? SelectedItem.m_aValuePrefix : pPopupContext->m_aValuePrefix;
			if(pValuePrefix[0] != '\0')
				str_format(aSelectedValue, sizeof(aSelectedValue), "%s/%s", pValuePrefix, aRelativeValue);
			else
				str_copy(aSelectedValue, aRelativeValue);

			char *pTargetConfig = pPopupContext->m_pTargetConfig != nullptr ? pPopupContext->m_pTargetConfig : g_Config.m_ClBackgroundEntities;
			const int TargetConfigSize = pPopupContext->m_TargetConfigSize > 0 ? pPopupContext->m_TargetConfigSize : (int)sizeof(g_Config.m_ClBackgroundEntities);
			BuildBackgroundEntitiesValueFromInput(aSelectedValue, pTargetConfig, TargetConfigSize);
			pMenus->Ui()->SetActiveItem(nullptr);
			pMenus->GameClient()->m_Background.LoadBackground();
			return CUi::POPUP_CLOSE_CURRENT;
		}
	}

	return CUi::POPUP_KEEP_OPEN;
}

void CMenus::CPopupMapPickerContext::MapListPopulate()
{
	m_vMaps.clear();
	const auto ListRoot = [&](const char *pRootPath, const char *pValuePrefix) {
		if(pRootPath == nullptr || pRootPath[0] == '\0')
			return;
		str_copy(m_aListingValuePrefix, pValuePrefix != nullptr ? pValuePrefix : "");
		char aTemp[IO_MAX_PATH_LENGTH];
		if(m_aCurrentMapFolder[0] != '\0')
			str_format(aTemp, sizeof(aTemp), "%s/%s", pRootPath, m_aCurrentMapFolder);
		else
			str_copy(aTemp, pRootPath);
		m_pMenus->Storage()->ListDirectoryInfo(IStorage::TYPE_ALL, aTemp, MapListFetchCallback, this);
	};

	ListRoot(m_aRootPath[0] != '\0' ? m_aRootPath : "maps", m_aValuePrefix);
	m_aListingValuePrefix[0] = '\0';
	std::stable_sort(m_vMaps.begin(), m_vMaps.end(), CompareFilenameAscending);
	m_Selection = -1;
}

int CMenus::CPopupMapPickerContext::MapListFetchCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
{
	(void)StorageType;
	CPopupMapPickerContext *pRealUser = (CPopupMapPickerContext *)pUser;
	const bool IsBackgroundFile = FindBackgroundFileExtension(pInfo->m_pName) != nullptr;
	if((!IsDir && !IsBackgroundFile) || !str_comp(pInfo->m_pName, ".") || (!str_comp(pInfo->m_pName, "..") && (!str_comp(pRealUser->m_aCurrentMapFolder, ""))))
		return 0;
	for(const CMapListItem &ExistingItem : pRealUser->m_vMaps)
	{
		if(ExistingItem.m_IsDirectory == (bool)IsDir && str_comp(ExistingItem.m_aValuePrefix, pRealUser->m_aListingValuePrefix) == 0 && str_comp(ExistingItem.m_aFilename, pInfo->m_pName) == 0)
			return 0;
	}

	CMapListItem Item;
	str_copy(Item.m_aFilename, pInfo->m_pName);
	str_copy(Item.m_aValuePrefix, pRealUser->m_aListingValuePrefix);
	Item.m_IsDirectory = IsDir;

	pRealUser->m_vMaps.emplace_back(Item);

	return 0;
}
