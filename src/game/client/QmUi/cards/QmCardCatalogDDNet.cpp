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

#include <game/client/QmUi/AntiPingPlayersSettings.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsIconOptions.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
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

namespace
{
	bool CommitBackgroundEntitiesInput(CUi &Ui, CLineInput &Input, const char *pLastBackgroundPath)
	{
		if(Input.IsActive())
			Ui.ReleaseActiveTextInput(&Input);

		// 输入框直接写入配置，用背景最近尝试加载的路径判断是否需要重载。
		char aNormalized[IO_MAX_PATH_LENGTH];
		const bool Changed = BuildBackgroundEntitiesCommitValueFromInput(Input.GetString(), pLastBackgroundPath, aNormalized, sizeof(aNormalized));
		if(str_comp(Input.GetString(), aNormalized) != 0)
			Input.Set(aNormalized);
		return Changed;
	}

	void LogPerfStage(IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}
}

uint64_t CMenus::BuildDDNetSettingsCards(const qm_card_catalog::SQmCardBuildContext &Ctx, std::vector<SSettingsCardDefinition> *pCards)
{
	CPerfTimer ShellTimer;
	LogPerfStage(Client(), "ddnet_tab_shell", ShellTimer.ElapsedMs(), false, "page=ddnet");

	const SSettingsContentMetrics DDNetMetrics = Ctx.m_Metrics;
	const float BodySize = DDNetMetrics.m_BodySize;
	const IUiContext DDNetCardCtx = Ctx.m_UiContext;
	const auto DoDDNetNumericField = [this, DDNetCardCtx, BodySize](const char *pTextId, const void *pId, int *pOption, const CUIRect &Rect, const char *pLabel, int Min, int Max, const IScrollbarScale *pScale = &CUi::ms_LinearScrollbarScale, unsigned Flags = 0u, const char *pSuffix = "", const char *pMaxText = nullptr) {
		ui_widget::SNumericFieldOptions Options;
		Options.m_pLabel = pLabel;
		Options.m_pSuffix = pSuffix;
		Options.m_pScale = pScale;
		Options.m_Flags = Flags;
		Options.m_pMaxText = pMaxText;
		Options.m_FontSize = BodySize;
		Options.m_LabelAlign = TEXTALIGN_ML;
		Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;
		if(PrepareSettingsNumericFieldLabel(SETTINGS_DDNET, -1, -1, pTextId, Rect, pLabel, Flags, Options))
			return;
		ui_widget::NumericField(DDNetCardCtx, GetSettingsNumericFieldState(pId), pId, pOption, Min, Max, Rect, Options);
	};
	const qm_card_registry::SCardDefault *pDemoDefault = qm_card_registry::FindByStableId("deck:ddnet-demo");
	const qm_card_registry::SCardDefault *pGameplayDefault = qm_card_registry::FindByStableId("deck:ddnet-gameplay");
	const qm_card_registry::SCardDefault *pBackgroundDefault = qm_card_registry::FindByStableId("deck:ddnet-background");
	const qm_card_registry::SCardDefault *pMiscellaneousDefault = qm_card_registry::FindByStableId("deck:ddnet-miscellaneous");
	// DDNet 页「网络补偿」子页签的预测主卡（与常规子页签同属 DDNet 页）。
	const qm_card_registry::SCardDefault *pPredictionDefault = qm_card_registry::FindByStableId("deck:ddnet-prediction");
	dbg_assert(pDemoDefault != nullptr && pGameplayDefault != nullptr && pBackgroundDefault != nullptr && pMiscellaneousDefault != nullptr && pPredictionDefault != nullptr, "DDNet settings cards must be registered");
	if(pDemoDefault == nullptr || pGameplayDefault == nullptr || pBackgroundDefault == nullptr || pMiscellaneousDefault == nullptr || pPredictionDefault == nullptr)
		return 0;
	const bool RenderOnly = Ctx.m_ReadOnly;
	const auto BuildDefinitions = [=, this](std::vector<SSettingsCardDefinition> &vCards) {
		vCards.reserve(5);
		const SSettingsCardSpec DemoSpec{pDemoDefault->m_pStableId, Localize(pDemoDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pDemoDefault)};
		const SSettingsCardSpec GameplaySpec{pGameplayDefault->m_pStableId, Localize(pGameplayDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pGameplayDefault)};
		const SSettingsCardSpec BackgroundSpec{pBackgroundDefault->m_pStableId, Localize(pBackgroundDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pBackgroundDefault)};
		const SSettingsCardSpec MiscellaneousSpec{pMiscellaneousDefault->m_pStableId, Localize(pMiscellaneousDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pMiscellaneousDefault)};
		const SSettingsCardSpec PredictionSpec{pPredictionDefault->m_pStableId, Localize(pPredictionDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pPredictionDefault)};
		const auto AddCard = [this, &vCards, RenderOnly, LineSpacing = Ctx.m_Metrics.m_LineSpacing](const SSettingsCardSpec &Spec, FSettingsCardRenderMeasured Render) {
			SSettingsCardDefinition Definition;
			Definition.m_Spec = Spec;
			Definition.m_RenderMeasured = std::move(Render);
			qm_settings_content::UseDeclaredContent(Definition, Ui(), TextRender(), LineSpacing);
			if(RenderOnly)
				Definition.m_ContentLayoutInput = {};
			vCards.push_back(std::move(Definition));
		};
		const auto RawToggle = [this](CSettingsContentLayoutFlow &Flow, const char *pRowId, const void *pId, const char *pTextId, const char *pText, int *pValue, float Height, bool ProcessInput, const char *pTooltip = nullptr, CMenus::FSettingsFlowToggleCallback pfnToggle = nullptr, void *pUser = nullptr) {
			CMenus::SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = *pValue != 0;
			Spec.m_pFlipValue = pValue;
			Spec.m_pConfigValue = pValue;
			Spec.m_pOverrideValue = pValue;
			Spec.m_pRowId = pRowId;
			Spec.m_pTooltip = pTooltip;
			Spec.m_pfnToggle = pfnToggle;
			Spec.m_pUser = pUser;
			Spec.m_ProcessInput = ProcessInput;
			return DoSettingsFlowToggleRow(Flow, SETTINGS_DDNET, -1, -1, pId, pTextId, pText, Height, Spec);
		};
		AddCard(DemoSpec, [=, this](CUIRect &ContentRect) {
			CSettingsContentLayoutFlow Flow(ContentRect);
			const bool CanCommit = Flow.Input() && !RenderOnly && !Ui()->RenderOnly();
			CUIRect Button;
			CPerfTimer DemoSectionTimer;

			RawToggle(Flow, "replays", &g_Config.m_ClReplays, "Enable replays", Localize("Enable replays"), &g_Config.m_ClReplays, DDNetMetrics.m_LineHeight, CanCommit, nullptr, [](void *pUser) {
				auto *pMenus = static_cast<CMenus *>(pUser);
				if(pMenus->Client()->State() == IClient::STATE_ONLINE)
					pMenus->Client()->DemoRecorder_UpdateReplayRecorder(); }, this);
			Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			if(const auto ReplayOptionsRevealScope = SettingsDependentRows::Reveal("replay-options", this, Flow, g_Config.m_ClReplays))
			{
				if(Flow.Control("replay-length", DDNetMetrics.m_LineHeight, Button))
				{
					DoDDNetNumericField("ddnet-replay-default-length", &g_Config.m_ClReplayLength, &g_Config.m_ClReplayLength, Button, Localize("Default length"), 10, 600, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE);
				}
				if(Flow.Control("esc-replay-length", DDNetMetrics.m_LineHeight, Button))
				{
					DoDDNetNumericField("ddnet-esc-replay-minutes", &g_Config.m_ClEscReplayLengthMinutes, &g_Config.m_ClEscReplayLengthMinutes, Button, Localize("ESC replay minutes"), 1, 60, &CUi::ms_LinearScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE);
				}
				Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			}

			// 回放与幽灵选项属于同一组，沿同一列排列，避免窄列截断中文标签。

			RawToggle(Flow, "race-ghost", &g_Config.m_ClRaceGhost, "Enable ghost", Localize("Enable ghost"), &g_Config.m_ClRaceGhost, DDNetMetrics.m_LineHeight, CanCommit, Localize("Show a ghost of your best time after crossing the start line"));
			Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			if(const auto RaceGhostRevealScope = SettingsDependentRows::Reveal("race-ghost", this, Flow, g_Config.m_ClRaceGhost))
			{
				RawToggle(Flow, "show-ghost", &g_Config.m_ClRaceShowGhost, "Show ghost", Localize("Show ghost"), &g_Config.m_ClRaceShowGhost, DDNetMetrics.m_LineHeight, CanCommit);
				if(Flow.Control("ghost-opacity", DDNetMetrics.m_LineHeight, Button))
				{
					DoDDNetNumericField("ddnet-race-ghost-opacity", &g_Config.m_ClRaceGhostAlpha, &g_Config.m_ClRaceGhostAlpha, Button, Localize("Opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
				}
				RawToggle(Flow, "ghost-show-direction", &g_Config.m_QmRankGhostShowDirection, "Rank ghost direction", Localize("Show ghost direction"), &g_Config.m_QmRankGhostShowDirection, DDNetMetrics.m_LineHeight, CanCommit);
				RawToggle(Flow, "save-ghost", &g_Config.m_ClRaceSaveGhost, "Save ghost", Localize("Save ghost"), &g_Config.m_ClRaceSaveGhost, DDNetMetrics.m_LineHeight, CanCommit);
				// 组边界这一档保持无条件声明（同文件其它开关块同写法）：收起时它照样占位，
				// 展开那一帧不会先少一档再补回来；块内子选项关掉就整块不声明，打开时走行展开动画。
				if(const auto RaceSaveGhostRevealScope = SettingsDependentRows::Reveal("race-save-ghost", this, Flow, g_Config.m_ClRaceSaveGhost))
				{
					RawToggle(Flow, "ghost-save-best", &g_Config.m_ClRaceGhostSaveBest, "Only save improvements", Localize("Only save improvements"), &g_Config.m_ClRaceGhostSaveBest, DDNetMetrics.m_LineHeight, CanCommit);
					Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
				}
			}
			if(CanCommit)
				LogPerfStage(Client(), "ddnet_demo_section", DemoSectionTimer.ElapsedMs(), false, "page=ddnet section=demo");
		});

		AddCard(GameplaySpec, [=, this](CUIRect &ContentRect) {
			CSettingsContentLayoutFlow Flow(ContentRect);
			const bool CanCommit = Flow.Input() && !RenderOnly && !Ui()->RenderOnly();
			CUIRect Button;
			CPerfTimer GameplaySectionTimer;

			// 显示其他玩家独占一行：它是主控行，影子不透明度是它的从属行。
			{
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_ClShowOthers == SHOW_OTHERS_ON;
				Spec.m_pConfigValue = &g_Config.m_ClShowOthers;
				Spec.m_pOverrideValue = &g_Config.m_ClShowOthers;
				Spec.m_pRowId = "show-others";
				Spec.m_pfnToggle = [](void *pUser) {
					auto *pValue = static_cast<int *>(pUser);
					*pValue = *pValue != SHOW_OTHERS_ON ? SHOW_OTHERS_ON : SHOW_OTHERS_OFF;
				};
				Spec.m_pUser = &g_Config.m_ClShowOthers;
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRow(Flow, SETTINGS_DDNET, -1, -1, &g_Config.m_ClShowOthers, "Show others", Localize("Show others"), DDNetMetrics.m_LineHeight, Spec);
			}
			Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			// 影子不透明度只归属「显示其他玩家」这一主控行：仅显示同队伍时该行会关闭，
			// 不再显示其他队伍影子，因此从属行也随主控关闭一起收起。
			if(const auto ShowOthersOpacityRows = SettingsDependentRows::Reveal("show-others-opacity", this, Flow, g_Config.m_ClShowOthers == SHOW_OTHERS_ON))
			{
				if(Flow.Control("show-others-opacity", DDNetMetrics.m_LineHeight, Button))
				{
					DoDDNetNumericField("ddnet-show-others-opacity", &g_Config.m_ClShowOthersAlpha, &g_Config.m_ClShowOthersAlpha, Button, Localize("Other players' shadow opacity"), 0, 100, &CUi::ms_LinearScrollbarScale, 0u, "%");
					GameClient()->m_Tooltips.DoToolTip(&g_Config.m_ClShowOthersAlpha, &Button, Localize("Opacity of other teams' tees and name plates"));
				}
				Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			}
			// 行距由上面那一档 Space 与从属行的收尾 Space 二选一给出（同回放卡写法），
			// 这里不再声明行前间距，否则从属行隐藏/显示两个分支会各多出一档。
			{
				static int s_ShowOwnTeamId = 0;
				// 本行显式退出「标签缩略」：既不进 SettingsLabelMetadata 的缩略表，也不做括号拆分。
				// 标签源串与上一行同源，缩略后的主标签就是同一个「Show others」→「显示其他玩家」，
				// 同一张卡里两行同名，玩家分不清第三个开关到底管什么；整句「仅显示同队伍」才是正题。
				// 搜索/高亮仍按 pTextId 定位，不受显示文案影响。
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_ClShowOthers == SHOW_OTHERS_ONLY_TEAM;
				Spec.m_pOverrideValue = &g_Config.m_ClShowOthers;
				Spec.m_pRowId = "own-team";
				Spec.m_AllowHintSplit = false;
				Spec.m_pTooltip = Localize("Show only players on your own team; other teams are hidden.");
				Spec.m_ImmediateTooltip = true;
				Spec.m_pfnToggle = [](void *pUser) {
					auto *pValue = static_cast<int *>(pUser);
					*pValue = *pValue != SHOW_OTHERS_ONLY_TEAM ? SHOW_OTHERS_ONLY_TEAM : SHOW_OTHERS_OFF;
				};
				Spec.m_pUser = &g_Config.m_ClShowOthers;
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRow(Flow, SETTINGS_DDNET, -1, -1, &s_ShowOwnTeamId, "Show others (own team only)", Localize("Show others (own team only)"), DDNetMetrics.m_LineHeight, Spec);
			}

			if(Flow.Control("default-zoom", DDNetMetrics.m_LineHeight, Button))
			{
				const int PreviousZoom = g_Config.m_ClDefaultZoom;
				DoDDNetNumericField("ddnet-default-zoom", &g_Config.m_ClDefaultZoom, &g_Config.m_ClDefaultZoom, Button, Localize("Default zoom"), 0, 20);
				if(CanCommit && g_Config.m_ClDefaultZoom != PreviousZoom)
					GameClient()->m_Camera.SetZoom(CCamera::ZoomStepsToValue(g_Config.m_ClDefaultZoom - 10), g_Config.m_ClSmoothZoomTime, true);
			}
			if(CanCommit)
				LogPerfStage(Client(), "ddnet_gameplay_section", GameplaySectionTimer.ElapsedMs(), false, "page=ddnet section=gameplay");
		});

		// 「网络补偿」子页签的客户端预测卡：预测余量 + 延迟补偿（主控）+ 预测事件 + 上行冗余。
		// 这些行原来在「游戏玩法」卡里，按用户要求整组搬到独立卡片，语义与控件不变。
		AddCard(PredictionSpec, [=, this](CUIRect &ContentRect) {
			CSettingsContentLayoutFlow Flow(ContentRect);
			const bool CanCommit = Flow.Input() && !RenderOnly && !Ui()->RenderOnly();
			CUIRect Button;
			CPerfTimer PredictionSectionTimer;
			const float AntiPingPlayersHeight = ResolveSettingsRadioRowLayout(ContentRect, 3, DDNetMetrics).m_Height;

			// 预测余量：标签用新名，旧名「预测边距 / prediction margin」与配置名进 tooltip，
			// 玩家按旧文档搜索时仍能对上号。
			if(Flow.Control("prediction-margin", DDNetMetrics.m_LineHeight, Button))
			{
				DoDDNetNumericField("ddnet-prediction-margin", &g_Config.m_ClPredictionMargin, &g_Config.m_ClPredictionMargin, Button, Localize("Prediction margin"), 1, 300, &CUi::ms_LinearScrollbarScale, 0u, "");
				GameClient()->m_Tooltips.DoToolTip(&g_Config.m_ClPredictionMargin, &Button, Localize("Formerly \"prediction margin\" (cl_prediction_margin)"));
			}

			// 平滑预测余量：削弱 ping 抖动带来的修正跳变，默认关（与旧版本行为一致）。
			RawToggle(Flow, "prediction-margin-smooth", &g_Config.m_QmSmoothPredictionMargin, "Prediction margin smoothing", Localize("Smooth prediction margin"), &g_Config.m_QmSmoothPredictionMargin, DDNetMetrics.m_LineHeight, CanCommit);

			// 主控行：延迟补偿。关掉时三个「延迟补偿：预测…」开关整组不存在（约定 A）。
			// 这张卡没有分区标题，所有顶级行统一走 RowGap；行距只由行自己声明，
			// 行尾不再补 Flow.Space。
			RawToggle(Flow, "anti-ping", &g_Config.m_ClAntiPing, "AntiPing (latency compensation)", Localize("AntiPing (latency compensation)"), &g_Config.m_ClAntiPing, DDNetMetrics.m_LineHeight, CanCommit);
			if(const auto AntiPingRows = SettingsDependentRows::Reveal("anti-ping", this, Flow, g_Config.m_ClAntiPing != 0))
			{
				if(Flow.Control("anti-ping-players", AntiPingPlayersHeight, Button))
				{
					int Choice = QmAntiPingPlayersSettings::BaseChoice(g_Config.m_ClAntiPingPlayers);
					if(DoSettingsLine_RadioMenu(SETTINGS_DDNET, -1, -1, Button, "anti-ping-players-label", Localize("AntiPing: predict other players"),
						   m_vButtonContainersAntiPingPlayers,
						   {"anti-ping-players-off", "anti-ping-players-all", "anti-ping-players-interact"},
						   {Localize("Off", "AntiPing: predict other players"), Localize("All", "AntiPing: predict other players"), Localize("Interact", "AntiPing: predict other players")},
						   {QmAntiPingPlayersSettings::OFF, QmAntiPingPlayersSettings::ALL, QmAntiPingPlayersSettings::INTERACT},
						   Choice, DDNetMetrics, nullptr, &g_Config.m_ClAntiPingPlayers) &&
						CanCommit)
					{
						g_Config.m_ClAntiPingPlayers = QmAntiPingPlayersSettings::ApplyBaseChoice(g_Config.m_ClAntiPingPlayers, Choice);
					}
				}
				// 冻结玩家是 Interact 档的从属行：选 Off / All 时不参与布局、不占高。
				if(const auto AntiPingFrozenRows = SettingsDependentRows::Reveal("anti-ping-frozen", this, Flow, QmAntiPingPlayersSettings::ShowsFrozenOption(g_Config.m_ClAntiPingPlayers)))
				{
					static CButtonContainer s_AntiPingFrozenId;
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = QmAntiPingPlayersSettings::FrozenOptionEnabled(g_Config.m_ClAntiPingPlayers);
					Spec.m_pConfigValue = &g_Config.m_ClAntiPingPlayers;
					Spec.m_pOverrideValue = &g_Config.m_ClAntiPingPlayers;
					Spec.m_pRowId = "anti-ping-players-frozen";
					Spec.m_pfnToggle = [](void *pUser) {
						auto *pValue = static_cast<int *>(pUser);
						const bool Frozen = QmAntiPingPlayersSettings::FrozenOptionEnabled(*pValue);
						*pValue = QmAntiPingPlayersSettings::ApplyFrozenOption(*pValue, !Frozen);
					};
					Spec.m_pUser = &g_Config.m_ClAntiPingPlayers;
					Spec.m_ProcessInput = CanCommit;
					DoSettingsFlowToggleRow(Flow, SETTINGS_DDNET, -1, -1, &s_AntiPingFrozenId, "anti-ping-players-frozen", Localize("Always predict frozen players", "AntiPing: predict other players"), DDNetMetrics.m_LineHeight, Spec);
				}
				RawToggle(Flow, "anti-ping-weapons", &g_Config.m_ClAntiPingWeapons, "AntiPing: predict weapons", Localize("AntiPing: predict weapons"), &g_Config.m_ClAntiPingWeapons, DDNetMetrics.m_LineHeight, CanCommit);
				RawToggle(Flow, "anti-ping-grenade", &g_Config.m_ClAntiPingGrenade, "AntiPing: predict grenade path", Localize("AntiPing: predict grenade path"), &g_Config.m_ClAntiPingGrenade, DDNetMetrics.m_LineHeight, CanCommit);
			}
			// 预测事件：常显行 + 行尾说明（约定 B）。行尾说明是常显短提示，
			// 完整解释仍走 tooltip/配置说明，不占独立行高。
			if(Flow.Control("predict-events", DDNetMetrics.m_LineHeight, Button))
			{
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_ClPredictEvents != 0;
				Spec.m_pFlipValue = &g_Config.m_ClPredictEvents;
				Spec.m_pConfigValue = &g_Config.m_ClPredictEvents;
				Spec.m_pOverrideValue = &g_Config.m_ClPredictEvents;
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRect(Button, SETTINGS_DDNET, -1, -1, &g_Config.m_ClPredictEvents, "Predict events (experimental)", Localize("Predict events (experimental)"), Spec);
				// 行尾说明贴标签列右端（开关左侧），不贴整行右缘——那正好是开关的位置。
				if(Flow.Drawing())
					DoSettingsInlineHint(Ui(), "predict-events", ui_widget::ResolveSwitchRowLabelColumn(Button, DDNetMetrics.m_BodySize), 0.0f, Localize("Sounds and particles"), DDNetMetrics.m_SmallSize);
			}
			RawToggle(Flow, "upstream-redundancy", &g_Config.m_QmUpstreamRedundancy, "Upstream redundancy (experimental)", Localize("Upstream redundancy (experimental)"), &g_Config.m_QmUpstreamRedundancy, DDNetMetrics.m_LineHeight, CanCommit);
			// 约定 A：最大包份数是上行冗余发送的从属行。
			if(const auto UpstreamRedundancyRows = SettingsDependentRows::Reveal("upstream-redundancy", this, Flow, g_Config.m_QmUpstreamRedundancy != 0))
			{
				if(Flow.Control("upstream-redundancy-copies", DDNetMetrics.m_LineHeight, Button))
					DoDDNetNumericField("ddnet-upstream-redundancy-copies", &g_Config.m_QmUpstreamRedundancyMaxCopies, &g_Config.m_QmUpstreamRedundancyMaxCopies, Button, Localize("Maximum packet copies"), 2, 3);
			}
			// 优先游戏流量：属于传输层，不参与预测，所以放在本卡末尾。
			// 它只做 DSCP/802.1p 标记（Windows qWave），不预留带宽；路由器不认标记时没有效果。
			RawToggle(Flow, "net-qos", &g_Config.m_QmNetQos, "net-qos", Localize("Prioritize game traffic (QoS, Windows only)"), &g_Config.m_QmNetQos, DDNetMetrics.m_LineHeight, CanCommit, Localize("Best-effort DSCP marking of the game connection; may be ignored by routers"));
			if(CanCommit)
				LogPerfStage(Client(), "ddnet_prediction_section", PredictionSectionTimer.ElapsedMs(), false, "page=ddnet section=prediction");
		});

		AddCard(BackgroundSpec, [=, this](CUIRect &ContentRect) {
			CSettingsContentLayoutFlow Flow(ContentRect);
			const bool CanCommit = Flow.Input() && !RenderOnly && !Ui()->RenderOnly();
			bool BackgroundChanged = false;
			CUIRect Button, Label;
			const float ColorHeight = ResolveSettingsColorRowLayout(ContentRect, DDNetMetrics, false).m_ConsumedHeight;

			// background
			static CButtonContainer s_ResetId1;
			qm_settings_row::SettingsColorRow(this, Flow, &s_ResetId1, "background-color", DDNetMetrics, Localize("Regular background color"), &g_Config.m_ClBackgroundColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClBackgroundColor)), ColorHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

			static CButtonContainer s_ResetId2;
			qm_settings_row::SettingsColorRow(this, Flow, &s_ResetId2, "background-entities-color", DDNetMetrics, Localize("Entities background color"), &g_Config.m_ClBackgroundEntitiesColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_ClBackgroundEntitiesColor)), ColorHeight, qm_settings_row::AUTO_SPACING, false, nullptr, false, true);

			CUIRect EditBox, ReloadButton, MapRowRect, CurrentMapRow, TileLayersRow, BackgroundQuadsRow;
			const bool HasMapRow = Flow.Control("background-map", DDNetMetrics.m_LineHeight, MapRowRect);
			const bool HasCurrentMapRow = Flow.Control("background-current-map", DDNetMetrics.m_LineHeight, CurrentMapRow);
			const bool HasTileLayersRow = Flow.Control("background-tile-layers", DDNetMetrics.m_LineHeight, TileLayersRow);
			const bool HasBackgroundQuadsRow = Flow.Control("background-quads", DDNetMetrics.m_LineHeight, BackgroundQuadsRow);
			Flow.Space(ui_token::settings::RowGap(DDNetMetrics.m_LineSpacing));
			if(Flow.Declaring())
				return;
			static CLineInput s_BackgroundEntitiesInput(g_Config.m_ClBackgroundEntities, sizeof(g_Config.m_ClBackgroundEntities));
			const char *pLastBackgroundPath = GameClient()->m_Background.MapName();

			if(HasMapRow)
			{
				Label = MapRowRect;
				SplitSettingsControlRow(Label, DDNetMetrics, &Label, &EditBox);
				const auto MapRow = ResolveSettingsInputActionsLayout(EditBox, 2, DDNetMetrics);
				EditBox = MapRow.m_Input;
				ReloadButton = MapRow.m_Actions.m_aButtons[0];
				Button = MapRow.m_Actions.m_aButtons[1];

				DoSettingsMenuLabel(SETTINGS_DDNET, -1, -1, "ddnet-background-map-label", &Label, Localize("Map"), BodySize, TEXTALIGN_ML);

				IUiContext DDNetBackgroundEntitiesTextInputCtx;
				DDNetBackgroundEntitiesTextInputCtx.m_pUi = Ui();
				DDNetBackgroundEntitiesTextInputCtx.m_ScopeHash = MakeUiScopeHash("settings_ddnet_background_entities_text_input");
				ui_widget::SInputFieldOptions InputOptions;
				InputOptions.m_FontSize = BodySize;
				InputOptions.m_Clearable = true;
				const auto InputResult = ui_widget::InputField(DDNetBackgroundEntitiesTextInputCtx, &s_BackgroundEntitiesInput, EditBox, InputOptions);
				if(CanCommit && InputResult.m_Committed)
					BackgroundChanged = CommitBackgroundEntitiesInput(*Ui(), s_BackgroundEntitiesInput, pLastBackgroundPath);

				static CButtonContainer s_BackgroundEntitiesMapPicker, s_BackgroundEntitiesReload;

				if(Ui()->DoButton_QmIcon(&s_BackgroundEntitiesReload, EQmIcon::ARROW_ROTATE_RIGHT, FONT_ICON_ARROW_ROTATE_RIGHT, 0, &ReloadButton, BUTTONFLAG_LEFT) && CanCommit)
				{
					if(s_BackgroundEntitiesInput.IsActive())
						Ui()->ReleaseActiveTextInput(&s_BackgroundEntitiesInput);
					s_BackgroundEntitiesInput.Set("");
					BackgroundChanged = true;
				}

				if(Ui()->DoButton_QmIcon(&s_BackgroundEntitiesMapPicker, EQmIcon::FOLDER, FONT_ICON_FOLDER, 0, &Button, BUTTONFLAG_LEFT) && CanCommit)
				{
					if(s_BackgroundEntitiesInput.IsActive())
						BackgroundChanged |= CommitBackgroundEntitiesInput(*Ui(), s_BackgroundEntitiesInput, pLastBackgroundPath);
					static SPopupMenuId s_PopupMapPickerId;
					static CPopupMapPickerContext s_PopupMapPickerContext;
					s_PopupMapPickerContext.m_pMenus = this;
					s_PopupMapPickerContext.m_aCurrentMapFolder[0] = '\0';
					str_copy(s_PopupMapPickerContext.m_aRootPath, "maps", sizeof(s_PopupMapPickerContext.m_aRootPath));
					str_copy(s_PopupMapPickerContext.m_aFallbackRootPath, "mapres", sizeof(s_PopupMapPickerContext.m_aFallbackRootPath));
					s_PopupMapPickerContext.m_aValuePrefix[0] = '\0';
					str_copy(s_PopupMapPickerContext.m_aFallbackValuePrefix, "mapres", sizeof(s_PopupMapPickerContext.m_aFallbackValuePrefix));
					s_PopupMapPickerContext.m_pTargetConfig = g_Config.m_ClBackgroundEntities;
					s_PopupMapPickerContext.m_TargetConfigSize = sizeof(g_Config.m_ClBackgroundEntities);
					s_PopupMapPickerContext.MapListPopulate();
					const SQmDropdownPopupPolicy PopupPolicy = QmResolveDropdownPopupPolicy((int)s_PopupMapPickerContext.m_vMaps.size(), 20.0f, 0.0f, false, 0.0f, CUi::PopupMenuContentInset(), 1);
					SPopupMenuProperties PopupProps = ui_widget::SecondaryPanelProperties(ui_widget::ESecondaryPanelPlacement::ANCHORED);
					Ui()->DoPopupMenu(&s_PopupMapPickerId, Ui()->MouseX(), Ui()->MouseY(), 300.0f, PopupPolicy.m_PreferredHeight, &s_PopupMapPickerContext, PopupMapPicker, PopupProps);
				}
			}
			if(HasCurrentMapRow)
			{
				const bool UseCurrentMap = IsCurrentMapBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities);
				static int s_UseCurrentMapId = 0;
				struct SUseCurrentMapContext
				{
					CUi *m_pUi;
					CLineInput *m_pInput;
					bool *m_pChanged;
				} Context{Ui(), &s_BackgroundEntitiesInput, &BackgroundChanged};
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = UseCurrentMap;
				Spec.m_pConfigValue = &g_Config.m_ClBackgroundEntities;
				Spec.m_pTooltip = Localize("Check to set the background map name to %current%. Uncheck to clear the name.");
				Spec.m_pfnToggle = [](void *pUser) {
					auto *p = static_cast<SUseCurrentMapContext *>(pUser);
					if(p->m_pInput->IsActive())
						p->m_pUi->ReleaseActiveTextInput(p->m_pInput);
					const bool UseCurrent = IsCurrentMapBackgroundEntitiesValue(g_Config.m_ClBackgroundEntities);
					p->m_pInput->Set(UseCurrent ? "" : CURRENT_MAP);
					*p->m_pChanged = true;
				};
				Spec.m_pUser = &Context;
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRect(CurrentMapRow, SETTINGS_DDNET, -1, -1, &s_UseCurrentMapId, "Use current map as background", Localize("Use current map as background"), Spec);
			}
			if(CanCommit && BackgroundChanged)
				GameClient()->m_Background.LoadBackground();

			if(HasTileLayersRow)
			{
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_ClBackgroundShowTilesLayers != 0;
				Spec.m_pFlipValue = &g_Config.m_ClBackgroundShowTilesLayers;
				Spec.m_pConfigValue = &g_Config.m_ClBackgroundShowTilesLayers;
				Spec.m_pOverrideValue = &g_Config.m_ClBackgroundShowTilesLayers;
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRect(TileLayersRow, SETTINGS_DDNET, -1, -1, &g_Config.m_ClBackgroundShowTilesLayers, "Show tiles layers from BG map", Localize("Show tiles layers from BG map"), Spec);
			}
			if(HasBackgroundQuadsRow)
			{
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_ClShowQuads != 0;
				Spec.m_pFlipValue = &g_Config.m_ClShowQuads;
				Spec.m_pConfigValue = &g_Config.m_ClShowQuads;
				Spec.m_pOverrideValue = &g_Config.m_ClShowQuads;
				Spec.m_pTooltip = Localize("Quads are used for background decoration");
				Spec.m_ProcessInput = CanCommit;
				DoSettingsFlowToggleRect(BackgroundQuadsRow, SETTINGS_DDNET, -1, -1, &g_Config.m_ClShowQuads, "Show background quads", Localize("Show background quads"), Spec);
			}
		});

		AddCard(MiscellaneousSpec, [=, this](CUIRect &ContentRect) {
			CSettingsContentLayoutFlow Flow(ContentRect);
			const bool CanCommit = Flow.Input() && !RenderOnly && !Ui()->RenderOnly();
			CUIRect Button;
			static CButtonContainer s_ButtonTimeout;
			if(Flow.Control("timeout-code", DDNetMetrics.m_LineHeight, Button))
			{
				if(DoSettingsButton_Menu(SETTINGS_DDNET, -1, -1, &s_ButtonTimeout, "ddnet-new-random-timeout-code", Localize("New random timeout code"), 0, &Button) && CanCommit)
					Client()->GenerateTimeoutSeed();
			}
			RenderDDNetJoinCommands(Flow, DDNetMetrics);
#if defined(CONF_FAMILY_WINDOWS)
			// 加入后执行区 → 文件扩展名注册：真分区，间距由这一行自己声明（原来先补 1× 再补 2×，叠成 3×）。
			if(Flow.Control("unregister-shell", DDNetMetrics.m_LineHeight, Button, ui_token::settings::SectionGap(DDNetMetrics.m_LineSpacing)))
			{
				static CButtonContainer s_ButtonUnregisterShell;
				if(DoSettingsButton_Menu(SETTINGS_DDNET, -1, -1, &s_ButtonUnregisterShell, "ddnet-unregister-protocol-file-extensions", Localize("Unregister protocol and file extensions"), 0, &Button) && CanCommit)
					Client()->ShellUnregister();
			}
#endif
		});
	};
	const uint64_t DDNetLayoutRevision = RenderOnly;
	if(pCards != nullptr)
	{
		BuildDefinitions(*pCards);
	}
	return DDNetLayoutRevision;
}
