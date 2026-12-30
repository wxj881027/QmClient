/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include <base/log.h>
#include <base/math.h>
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

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsIconOptions.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogInternal.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeMetrics.h>
#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/message_gradient.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/settings_resource_preview.h>
#include <game/client/components/qmclient/tee_color_code.h>
#include <game/client/components/qmclient/tee_hue_cycle.h>
#include <game/client/components/qmclient/tee_skin_apply.h>
#include <game/client/components/skins.h>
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
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace std::chrono_literals;

uint64_t CMenus::BuildPlayerSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards)
{
	CPerfTimer RenderTimer;

	const SSettingsContentMetrics PlayerMetrics = Ctx.m_Metrics;
	const float UiScale = PlayerMetrics.m_UiScale;
	const float BodySize = PlayerMetrics.m_BodySize;
	const qm_card_registry::SCardDefault *pIdentityDefault = qm_card_registry::FindByStableId("deck:player-identity");
	const qm_card_registry::SCardDefault *pCountryDefault = qm_card_registry::FindByStableId("deck:player-country");
	dbg_assert(pIdentityDefault != nullptr && pCountryDefault != nullptr, "player settings cards must be registered");
	if(pIdentityDefault == nullptr || pCountryDefault == nullptr)
		return 0;

	// 子 Tab 已由设置壳层的 Card Deck 统一处理入场；页面内部不再叠加横向位移动效。
	const auto DrawAnimatedContent = [](CUIRect Content, auto &&DrawContent) { DrawContent(Content); };

	int *pCountry = m_Dummy ? &g_Config.m_ClDummyCountry : &g_Config.m_PlayerCountry;
	static CLineInput s_NameInput;
	static CLineInput s_ClanInput;
	const IUiContext PlayerIdentityTextInputCtx = SettingsUiContext("settings_player_identity_text_inputs", UiScale);
	if(!m_Dummy)
	{
		s_NameInput.SetBuffer(g_Config.m_PlayerName, sizeof(g_Config.m_PlayerName));
		s_NameInput.SetEmptyText(Client()->PlayerName());
		s_ClanInput.SetBuffer(g_Config.m_PlayerClan, sizeof(g_Config.m_PlayerClan));
	}
	else
	{
		s_NameInput.SetBuffer(g_Config.m_ClDummyName, sizeof(g_Config.m_ClDummyName));
		s_NameInput.SetEmptyText(Client()->DummyName());
		s_ClanInput.SetBuffer(g_Config.m_ClDummyClan, sizeof(g_Config.m_ClDummyClan));
	}

	const IUiContext PlayerFlagSearchCtx = SettingsUiContext("settings_player_flag_search", UiScale);

	const bool RenderOnly = Ctx.m_ReadOnly;
	const auto BuildDefinitions = [this, Ctx, pIdentityDefault, pCountryDefault, DrawAnimatedContent, PlayerIdentityTextInputCtx, PlayerFlagSearchCtx, pCountry, UiScale, BodySize, PlayerMetrics](std::vector<SSettingsCardDefinition> &vCards) {
		vCards.reserve(2);
		const SSettingsCardSpec IdentitySpec{pIdentityDefault->m_pStableId, Localize(pIdentityDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pIdentityDefault)};
		const SSettingsCardSpec CountrySpec{pCountryDefault->m_pStableId, Localize(pCountryDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pCountryDefault)};
		const auto AddCard = [&vCards, &Ctx](const SSettingsCardSpec &Spec, const FSettingsCardRender &Render) {
			SSettingsCardDefinition Definition;
			Definition.m_Spec = Spec;
			Definition.m_Render = Render;
			Definition.m_RenderMeasured = [Render](CUIRect &Content) { Render(Content); };
			qm_card_catalog::UseDeclaredModuleContent(Ctx, Definition);
			vCards.push_back(Definition);
		};
		AddCard(IdentitySpec, [this, DrawAnimatedContent, PlayerIdentityTextInputCtx, BodySize, PlayerMetrics](CUIRect Content) {
			CSettingsContentLayoutFlow Flow(Content);
			CUIRect Label, NameRow, ClanRow;
			char aBuf[128];
			if(Flow.Control("player-name", PlayerMetrics.m_LineHeight, NameRow))
				DrawAnimatedContent(NameRow, [this, &Label, &PlayerIdentityTextInputCtx, &aBuf, PlayerMetrics, BodySize](CUIRect Row) {
					SplitSettingsControlRow(Row, PlayerMetrics, &Label, &Row);
					str_format(aBuf, sizeof(aBuf), "%s:", Localize("Name"));
					Ui()->DoLabel(&Label, aBuf, BodySize, TEXTALIGN_ML, {.m_MaxWidth = Label.w, .m_EllipsisAtEnd = true});
					if(ui_widget::InputField(PlayerIdentityTextInputCtx, &s_NameInput, Row, s_NameInput.GetEmptyText(), BodySize, nullptr, true))
						SetNeedSendInfo(m_Dummy);
				});
			if(Flow.Control("player-clan", PlayerMetrics.m_LineHeight, ClanRow))
				DrawAnimatedContent(ClanRow, [this, &Label, &PlayerIdentityTextInputCtx, &aBuf, PlayerMetrics, BodySize](CUIRect Row) {
					SplitSettingsControlRow(Row, PlayerMetrics, &Label, &Row);
					str_format(aBuf, sizeof(aBuf), "%s:", Localize("Clan"));
					Ui()->DoLabel(&Label, aBuf, BodySize, TEXTALIGN_ML, {.m_MaxWidth = Label.w, .m_EllipsisAtEnd = true});
					if(ui_widget::InputField(PlayerIdentityTextInputCtx, &s_ClanInput, Row, "", BodySize, nullptr, true))
						SetNeedSendInfo();
				});
		});
		AddCard(CountrySpec, [this, pCountry, PlayerFlagSearchCtx, UiScale, BodySize, PlayerMetrics](CUIRect Content) {
			CSettingsContentLayoutFlow Flow(Content);
			CUIRect Grid;
			// 国旗网格保留原先的专用高度，内部行距由列表组件管理。
			if(!Flow.Control("player-country-grid", 520.0f * UiScale, Grid) || Ui()->MeasurementOnly())
				return;
			Content = Grid;

			static CLineInputBuffered<25> s_FlagFilterInput;
			class CCountryFlagEntry
			{
			public:
				const CCountryFlags::CCountryFlag *m_pFlag;
				std::optional<std::pair<int, int>> m_NameMatch;
			};
			static std::vector<CCountryFlagEntry> s_vFilteredFlags;
			s_vFilteredFlags.clear();
			const size_t NumFlags = GameClient()->m_CountryFlags.Num();
			s_vFilteredFlags.reserve(NumFlags);
			for(size_t i = 0; i < NumFlags; ++i)
			{
				const CCountryFlags::CCountryFlag &Entry = GameClient()->m_CountryFlags.GetByIndex(i);
				if(!s_FlagFilterInput.IsEmpty())
				{
					const char *pNameMatchEnd;
					const char *pNameMatchStart = str_utf8_find_nocase(Entry.m_aCountryCodeString, s_FlagFilterInput.GetString(), &pNameMatchEnd);
					if(pNameMatchStart != nullptr)
					{
						s_vFilteredFlags.push_back({&Entry, std::make_pair<int, int>(pNameMatchStart - Entry.m_aCountryCodeString, pNameMatchEnd - pNameMatchStart)});
					}
				}
				else
				{
					s_vFilteredFlags.push_back({&Entry, std::nullopt});
				}
			}

			const bool MenuUiPerfEnabled = QmPerfEnabled();
			const auto MenuUiStartTime = MenuUiPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
			CUIRect QuickSearch, Label;
			Content.HSplitBottom(20.0f * UiScale, &Content, &QuickSearch);
			Content.HSplitBottom(5.0f * UiScale, &Content, nullptr);
			int SelectedOld = -1;
			static CListBox s_ListBox;
			static std::vector<SCountryFlagCellEntryState> s_vFlagEntryStates;
			static std::vector<uint64_t> s_vFlagEntryKeys;
			s_vFlagEntryStates.resize(s_vFilteredFlags.size());
			s_vFlagEntryKeys.resize(s_vFilteredFlags.size());
			const int64_t FlagNow = time_get();
			const int64_t FlagFrequency = std::max<int64_t>(1, time_freq());
			s_ListBox.SetScrollProfile(EQmScrollProfile::SETTINGS_GRID);
			s_ListBox.SetWheelOwnerPriority(EUiWheelOwnerPriority::COMPOSITE_CONTROL);
			s_ListBox.DoStart(48.0f * UiScale, s_vFilteredFlags.size(), 10, 2, SelectedOld, &Content);
			int VisibleFlags = 0;
			for(size_t i = 0; i < s_vFilteredFlags.size(); i++)
			{
				const CCountryFlagEntry &Entry = s_vFilteredFlags[i];
				if(Entry.m_pFlag->m_CountryCode == *pCountry)
					SelectedOld = i;
				const CListboxItem Item = s_ListBox.DoNextItem(&Entry.m_pFlag->m_CountryCode, SelectedOld >= 0 && (size_t)SelectedOld == i);
				if(!Item.m_Visible)
					continue;
				++VisibleFlags;
				CUIRect FlagRect;
				Item.m_Rect.Margin(5.0f * UiScale, &FlagRect);
				FlagRect.HSplitBottom(12.0f * UiScale, &FlagRect, &Label);
				Label.HSplitTop(2.0f * UiScale, nullptr, &Label);
				const float OldWidth = FlagRect.w;
				FlagRect.w = FlagRect.h * 2.0f;
				FlagRect.x += (OldWidth - FlagRect.w) / 2.0f;
				const uint64_t FlagKey = static_cast<uint64_t>(str_quickhash(Entry.m_pFlag->m_aCountryCodeString)) * 1099511628211ULL + static_cast<uint64_t>(Entry.m_pFlag->m_CountryCode);
				if(s_vFlagEntryKeys[i] != FlagKey)
				{
					s_vFlagEntryKeys[i] = FlagKey;
					s_vFlagEntryStates[i] = SCountryFlagCellEntryState{};
				}
				const int64_t FlagEntryStart = ResolveCountryFlagCellEntryStart(s_vFlagEntryStates[i], true, Ui()->MeasurementOnly(), FlagNow, FlagFrequency);
				GameClient()->m_CountryFlags.Render(Entry.m_pFlag->m_CountryCode, ui_token::color::NEUTRAL_WHITE, FlagRect.x, FlagRect.y, FlagRect.w, FlagRect.h, FlagEntryStart);
				if(Entry.m_pFlag->m_Texture.IsValid() || Entry.m_pFlag->m_CountryCode == -1)
				{
					SLabelProperties Props;
					Props.m_MaxWidth = Label.w - 5.0f;
					if(Entry.m_NameMatch.has_value())
					{
						const auto [MatchStart, MatchLength] = Entry.m_NameMatch.value();
						Props.m_vColorSplits.emplace_back(MatchStart, MatchLength, ColorRGBA(0.4f, 0.4f, 1.0f, 1.0f));
					}
					Ui()->DoLabel(&Label, Entry.m_pFlag->m_aCountryCodeString, PlayerMetrics.m_SmallSize, TEXTALIGN_MC, Props);
				}
			}
			const int NewSelected = s_ListBox.DoEnd();
			const bool FlagListScrollActive = QmMenuUiScrollPerfActive(s_ListBox.WheelConsumedThisFrame(), s_ListBox.ScrollbarActive(), s_ListBox.ScrollbarAnimating());
			if(FlagListScrollActive)
			{
				StartSettingsPerfScrollWindow("flags_grid_scroll", SettingsPerfContextName(), "settings:player", "none");
				SQmMenuUiFramePerf MenuUiPerf;
				MenuUiPerf.m_pPage = "settings:player";
				MenuUiPerf.m_pOperation = "flags_grid_scroll";
				MenuUiPerf.m_ItemsTotal = (int)s_vFilteredFlags.size();
				MenuUiPerf.m_ItemsVisible = VisibleFlags;
				MenuUiPerf.m_ItemsProcessed = VisibleFlags;
				MenuUiPerf.m_ItemsSkipped = std::max(0, (int)s_vFilteredFlags.size() - VisibleFlags);
				MenuUiPerf.m_UiMs = MenuUiPerfEnabled ? (float)std::chrono::duration<double, std::milli>(time_get_nanoseconds() - MenuUiStartTime).count() : -1.0f;
				QmLogMenuUiFramePerf(MenuUiPerf, Client());
			}
			if(SelectedOld != NewSelected && NewSelected >= 0 && (size_t)NewSelected < s_vFilteredFlags.size() &&
				QmCommitCountrySelection(pCountry, s_vFilteredFlags[NewSelected].m_pFlag->m_CountryCode))
				SetNeedSendInfo();
			ui_widget::SInputFieldOptions FlagSearchOptions;
			FlagSearchOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
			FlagSearchOptions.m_Clearable = true;
			// Ctrl+F 由上层搜索入口处理。
			FlagSearchOptions.m_FontSize = BodySize;
			ui_widget::InputField(PlayerFlagSearchCtx, &s_FlagFilterInput, QuickSearch, FlagSearchOptions);
		});
	};
	const uint64_t PlayerLayoutRevision =
		((uint64_t)(RenderOnly ? 1 : 0) << 63) |
		((uint64_t)(m_Dummy ? 1 : 0) << 62);
	if(pCards != nullptr)
	{
		BuildDefinitions(*pCards);
	}
	return PlayerLayoutRevision;
}
