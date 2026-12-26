#include "QmCardCatalogFunctionMetrics.h"
#include "QmCardCatalogInternal.h"

#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowInput.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/word_filter_list.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <cmath>

void CMenus::RenderQmFunctionBlockWordsContent(CUIRect &Content, float UiScale, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row, LabelColumn, ControlColumn;
	// 行距由每行自己声明（声明阶段记到上一行末尾），行后不再补 Space。
	// 条件块是否声明由展开状态决定，所以块前那一档也由块内第一行自己带；
	// 块收起时这一档改由块后面的行声明，两条路径都只有一档。
	auto RenderToggle = [this, &Flow, LineHeight, PrewarmOnly](const void *pId, const char *pText, int *pValue) {
		DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pId, pText, Localize(pText), pValue, LineHeight, SLabelProperties{}, !PrewarmOnly);
	};
	RenderToggle(&g_Config.m_QmBlockWordsShowConsole, Localizable("Show blocked words in console"), &g_Config.m_QmBlockWordsShowConsole);
	static CButtonContainer s_BlockWordsConsoleColorId;
	// 色块行只按按钮高度占位、行距自己声明：ConsumedHeight 自带的那档行尾间距会和下一行叠成双倍。
	qm_settings_row::SettingsColorRow(this, Flow, &s_BlockWordsConsoleColorId, "console-color", CurrentSettingsContentMetrics(), Localize("Console color"), &g_Config.m_QmBlockWordsConsoleColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmBlockWordsConsoleColor)), CurrentSettingsContentMetrics().m_ButtonHeight, qm_settings_row::AUTO_SPACING, false);
	RenderToggle(&g_Config.m_QmPublicBlockWords, Localizable("Use public word filter"), &g_Config.m_QmPublicBlockWords);
	// 公共词表的计数与状态说明：开关关掉就整块不声明，打开时按展开进度长高、下面的行让位。
	if(const auto PublicWordFilterRevealScope = qm_settings_row::RevealGroup("public-word-filter", this, Flow, g_Config.m_QmPublicBlockWords))
	{
		const auto &PublicWords = GameClient()->m_Chat.PublicWordFilter();
		char aCount[128];
		str_format(aCount, sizeof(aCount), Localize("Public words: %d"), static_cast<int>(PublicWords.Words().size() + PublicWords.BuiltinWords().size()));
		const char *pStatus = PublicWords.Refreshing()     ? Localize("Updating public word list...") :
				      !PublicWords.Error().empty() ? Localize(PublicWords.Error().c_str()) :
								     Localize("Public words match literal text in incoming player chat.");

		// 说明行统一取小字档；测量与绘制共用同一个字号变量，不再借正文字号。
		const float HintSize = CurrentSettingsContentMetrics().m_SmallSize;
		// 高层说明行组件统一测量与绘制，卡片只声明文本和字号。
		qm_settings_row::TextNoteRow(Flow, *Ui(), *TextRender(), "public-word-filter-count", aCount, 0.0f, HintSize, LineHeight);
		qm_settings_row::TextNoteRow(Flow, *Ui(), *TextRender(), "public-word-filter-status", pStatus, 0.0f, HintSize, LineHeight);
	}
	RenderToggle(&g_Config.m_QmBlockWordsEnabled, Localizable("Enable word filter list"), &g_Config.m_QmBlockWordsEnabled);

	const int BlockWordsAction = g_Config.m_QmBlockWordsAction;
	{
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_SOCIAL;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_SOCIAL;
		RowOptions.m_pLabel = Localize("Behavior");
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "qmclient-word-filter-action", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			static CButtonContainer s_aBlockWordsActionButtons[2];
			const char *apActionLabels[] = {Localize("Replace mode"), Localize("Hide player messages")};
			const int NewAction = DoSegmentedChoice(s_aBlockWordsActionButtons, apActionLabels, std::size(apActionLabels), BlockWordsAction, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmBlockWordsAction);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && NewAction >= 0 && NewAction != BlockWordsAction)
				g_Config.m_QmBlockWordsAction = NewAction;
		});
	}
	// 块前这一档改由块内第一行自己声明：文件行 helper 也自带行距了，
	// 块外再留一档会在块收起时叠成双倍。
	if(const auto BlockWordsReplaceRevealScope = qm_settings_row::RevealGroup("block-words-replace", this, Flow, g_Config.m_QmBlockWordsAction == 0))
	{
		RenderToggle(&g_Config.m_QmBlockWordsMultiReplace, Localizable("Use multi-char replacement based on word length"), &g_Config.m_QmBlockWordsMultiReplace);

		{
			static CLineInputBuffered<8> s_BlockWordsReplaceInput;
			static bool s_BlockWordsReplaceInited = false;
			// 声明趟只登记行，不提前同步输入框状态。
			if(!Flow.Declaring())
			{
				if(!s_BlockWordsReplaceInited)
				{
					s_BlockWordsReplaceInput.Set(g_Config.m_QmBlockWordsReplacementChar);
					s_BlockWordsReplaceInited = true;
				}
				else if(!s_BlockWordsReplaceInput.IsActive() && str_comp(s_BlockWordsReplaceInput.GetString(), g_Config.m_QmBlockWordsReplacementChar) != 0)
				{
					s_BlockWordsReplaceInput.Set(g_Config.m_QmBlockWordsReplacementChar);
				}
			}
			IUiContext ReplacementInputCtx = SettingsUiContext("settings_qmclient_block_words_text_inputs", UiScale);
			qm_settings_row::SSettingsInputRowOptions InputRowOptions;
			InputRowOptions.m_Height = LineHeight;
			InputRowOptions.m_Page = SETTINGS_QMCLIENT;
			InputRowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_SOCIAL;
			InputRowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_SOCIAL;
			InputRowOptions.m_pTextId = "qmclient-word-filter-replacement-chars";
			InputRowOptions.m_pLabel = Localize("Replacement chars");
			InputRowOptions.m_LabelFontSize = BodySize;
			InputRowOptions.m_Input.m_pPlaceholder = "*";
			InputRowOptions.m_Input.m_FontSize = BodySize;
			const auto InputRow = qm_settings_row::SettingsInputRow(this, ReplacementInputCtx, Flow, "qmclient-word-filter-replacement-chars", &s_BlockWordsReplaceInput, CurrentSettingsContentMetrics(), InputRowOptions);
			if(InputRow.m_Field.m_Changed)
			{
				char aReplacement[8];
				str_utf8_truncate(aReplacement, sizeof(aReplacement), s_BlockWordsReplaceInput.GetString(), 1);
				if(aReplacement[0] == '\0')
					str_copy(aReplacement, "*", sizeof(aReplacement));
				str_copy(g_Config.m_QmBlockWordsReplacementChar, aReplacement, sizeof(g_Config.m_QmBlockWordsReplacementChar));
			}
		}

		{
			qm_settings_row::SSettingsControlRowOptions RowOptions;
			RowOptions.m_Height = LineHeight;
			RowOptions.m_Page = SETTINGS_QMCLIENT;
			RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_SOCIAL;
			RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_SOCIAL;
			RowOptions.m_pLabel = Localize("Mode");
			RowOptions.m_LabelFontSize = BodySize;
			qm_settings_row::SettingsControlRow(this, Flow, "qmclient-word-filter-match-mode", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
				static CButtonContainer s_aBlockWordsModeButtons[3];
				const char *apModeLabels[] = {Localize("Regular expression"), Localize("Literal"), Localize("Both")};
				const int NewMode = DoSegmentedChoice(s_aBlockWordsModeButtons, apModeLabels, std::size(apModeLabels), g_Config.m_QmBlockWordsMode, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmBlockWordsMode);
				if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && NewMode >= 0 && NewMode != g_Config.m_QmBlockWordsMode)
					g_Config.m_QmBlockWordsMode = NewMode;
			});
		}
	}

	// 单词表文件 helper 与词表输入行都走布局流默认行距，末尾是否有状态行都不会贴行。
	RenderQmWordFilterFileContent(Content, false, LineHeight, BodySize);
	static CLineInputBuffered<QmWordFilterList::INLINE_CAPACITY> s_BlockWordsInput;
	static bool s_BlockWordsInited = false;
	if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && !s_BlockWordsInited)
	{
		s_BlockWordsInput.Set(g_Config.m_QmBlockWordsList);
		s_BlockWordsInited = true;
	}
	else if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && !s_BlockWordsInput.IsActive() && str_comp(s_BlockWordsInput.GetString(), g_Config.m_QmBlockWordsList) != 0)
	{
		s_BlockWordsInput.Set(g_Config.m_QmBlockWordsList);
	}
	s_BlockWordsInput.SetEmptyText(Localize("Separate with commas"));
	const float InputLineSpacing = std::clamp(2.0f * UiScale, 1.0f, 2.0f);
	const auto InputLayout = ResolveSettingsControlRowLayout(Content, CurrentSettingsContentMetrics());
	const char *pWords = s_BlockWordsInited ? s_BlockWordsInput.GetString() : g_Config.m_QmBlockWordsList;
	const float InputControlWidth = std::max(0.0f, InputLayout.m_ControlRect.w);
	const float TextHorizontalInset = qm_card_catalog::ResolveQiaFenInputLayout(TextRender(), pWords, InputControlWidth, BodySize, InputLineSpacing, LineHeight, UiScale).m_TextHorizontalInset;
	// 将多行输入框的真实文本一并登记到 MeasuredControl：文本变化会进入布局声明键，
	// 布局每次都会按当前实际宽高重算，不再依赖手动声明的行高留在旧缓存里。
	const auto MeasureWords = [this](const SSettingsContentRowDeclaration &Declaration, float TextWidth) {
		const char *pValue = Declaration.m_Text.empty() ? " " : Declaration.m_Text.c_str();
		const float Inset = Declaration.m_TextHorizontalInset >= 0.0f ? Declaration.m_TextHorizontalInset : Declaration.m_TextPadding;
		return TextRender()->TextBoundingBox(Declaration.m_FontSize, pValue, -1, std::max(1.0f, TextWidth - 2.0f * Inset), Declaration.m_TextLineSpacing).m_H + 2.0f * Declaration.m_TextPadding;
	};
	if(Flow.MeasuredControl("qmclient-word-filter-label", pWords, LineHeight, BodySize, InputLayout.m_ControlRect.x, InputLineSpacing, ui_token::cfg_editor::EDITBOX_V_SPACING, Row, MeasureWords, TextHorizontalInset))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-word-filter-label", &LabelColumn, Localize("Word Filter"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		IUiContext ListInputCtx = SettingsUiContext("qmclient_block_words_input", UiScale);
		ui_widget::SInputFieldOptions InputOptions;
		InputOptions.m_Mode = ui_widget::EInputFieldMode::MULTILINE;
		// 多行词表是整块可替换内容：宽输入框保留清除叉，走「再点确认」链路。
		InputOptions.m_Clearable = true;
		InputOptions.m_pPlaceholder = Localize("Separate with commas");
		InputOptions.m_FontSize = BodySize;
		InputOptions.m_LineSpacing = InputLineSpacing;
		InputOptions.m_TextAlign = TEXTALIGN_ML;
		InputOptions.m_ActionSlotHeight = LineHeight;
		if(ui_widget::InputField(ListInputCtx, &s_BlockWordsInput, ControlColumn, InputOptions).m_Changed)
		{
			str_copy(g_Config.m_QmBlockWordsList, s_BlockWordsInput.GetString(), sizeof(g_Config.m_QmBlockWordsList));
		}
	}
}

void CMenus::RenderQmFunctionHJAssistContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 行距由行自己声明，行后不再补 Space：卡底和下一行的间距都由下一行自己给出。
	// 从属行必须紧跟各自父开关声明，不能统一堆到卡底，否则会排在无关开关下面。
	auto RenderToggle = [this, &Flow, LineHeight, PrewarmOnly](const char *pTextId, int *pValue) {
		DoSettingsFlowToggleRow(Flow, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pValue, pTextId, Localize(pTextId), pValue, LineHeight, SLabelProperties{}, !PrewarmOnly);
	};
	RenderToggle(Localizable("Auto unspec on unfreeze"), &g_Config.m_QmAutoUnspecOnUnfreeze);
	RenderToggle(Localizable("Auto unspec both tees when either is hammered awake"), &g_Config.m_QmAutoUnspecBothOnUnfreeze);
	RenderToggle(Localizable("Auto switch to the tee that got unfrozen"), &g_Config.m_QmAutoSwitchOnUnfreeze);
	RenderToggle(Localizable("Automatically close the current chat after waking from freeze"), &g_Config.m_QmAutoCloseChatOnUnfreeze);
	RenderToggle(Localizable("Show wake-up popup on the other tee"), &g_Config.m_QmFreezeWakeupPopup);
	RenderToggle(Localizable("Auto-lock after joining lockable team"), &g_Config.m_QmAutoTeamLock);

	if(const auto AutoTeamLockRevealScope = qm_settings_row::RevealGroup("auto-team-lock", this, Flow, g_Config.m_QmAutoTeamLock))
	{
		static int s_QmAutoTeamLockDelayInputId;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_pLabel = Localize("Auto-lock delay (seconds)");
		RowOptions.m_pTextId = "qmclient-hj-assist-lock-delay";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "hj-assist-1", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			RenderQmSettingsSliderWithValueInput(&s_QmAutoTeamLockDelayInputId, Declared.m_ControlRect, &g_Config.m_QmAutoTeamLockDelay, 0, 30, "s", PrewarmOnly);
		});
	}
	RenderToggle("Fade spectators in water", &g_Config.m_QmPausedSpectatorFade);
	if(const auto PausedSpectatorFadeRevealScope = qm_settings_row::RevealGroup("paused-spectator-fade", this, Flow, g_Config.m_QmPausedSpectatorFade))
	{
		static int s_QmPausedSpectatorAlphaInputId;
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_pLabel = Localize("Spectator opacity");
		RowOptions.m_pTextId = "qmclient-hj-assist-spectator-alpha";
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "hj-assist-2", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			RenderQmSettingsSliderWithValueInput(&s_QmPausedSpectatorAlphaInputId, Declared.m_ControlRect, &g_Config.m_QmPausedSpectatorAlpha, 0, 100, "%", PrewarmOnly);
		});
	}
	RenderToggle(Localizable("Show dummy distance link"), &g_Config.m_QmDummyDistanceLink);
	if(const auto RevealScope = qm_settings_row::RevealGroup("distance-link", this, Flow, g_Config.m_QmDummyDistanceLink))
	{
		static CButtonContainer s_aStyleButtons[2];
		qm_settings_row::SSettingsControlRowOptions RowOptions;
		RowOptions.m_Height = LineHeight;
		RowOptions.m_Page = SETTINGS_QMCLIENT;
		RowOptions.m_Tab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_Subtab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
		RowOptions.m_pLabel = Localize("Link style");
		RowOptions.m_LabelFontSize = BodySize;
		qm_settings_row::SettingsControlRow(this, Flow, "hj-assist-link-style", CurrentSettingsContentMetrics(), RowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
			const char *apLabels[] = {Localize("Line"), Localize("Droplet")};
			const int Style = DoSegmentedChoice(s_aStyleButtons, apLabels, std::size(apLabels), g_Config.m_QmDummyDistanceLinkStyle, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmDummyDistanceLinkStyle);
			if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && Style >= 0)
				g_Config.m_QmDummyDistanceLinkStyle = Style;
		});
	}
}

// 功能分类卡片统一声明内容行；原页面与搜索页共享同帧输入、最终布局和绘制。
namespace qm_card_catalog
{
	uint64_t BlockWordsLayoutRevision()
	{
		// 原页面和搜索页都从配置同步，不依赖先打开功能页来刷新高度。
		static std::string s_PreviousWords;
		static uint64_t s_Revision = 1;
		if(s_PreviousWords != g_Config.m_QmBlockWordsList)
		{
			s_PreviousWords = g_Config.m_QmBlockWordsList;
			++s_Revision;
		}
		return s_Revision;
	}

	bool BuildFunctionCard(const SQmCardBuildContext &Ctx, const qm_module::EQmModuleId Id, SSettingsCardDefinition &Out)
	{
		using qm_module::EQmModuleId;
		CMenus *pMenus = Ctx.m_pMenus;
		const SSettingsContentMetrics Metrics = Ctx.m_Metrics;
		const float LineHeight = Metrics.m_LineHeight;
		const float BodySize = Metrics.m_BodySize;
		const float LineSpacing = Metrics.m_LineSpacing;
		const float LabelWidth = Ctx.m_LabelWidth;
		const float UiScale = Metrics.m_UiScale;
		const float ButtonHeight = Metrics.m_ButtonHeight;
		const float CardPadding = Ctx.m_Padding;
		const float CardCornerRadius = Ctx.m_CornerRadius;
		const bool ReadOnly = Ctx.m_ReadOnly;

		const auto Add = [&](const EQmModuleId ModuleId, const char *pStableId, const char *pTitle, const char *pSubtitle, const FSettingsCardRenderMeasured &Render) {
			MakeModuleCard(
				Ctx,
				ModuleId,
				pStableId,
				pTitle,
				pSubtitle,
				Render,
				Out);
			UseDeclaredModuleContent(Ctx, Out);
		};

		switch(Id)
		{
		case EQmModuleId::Voice:
			Add(Id, "qm:voice", "Voice", "Voice chat settings and diagnostics", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) { QmCardRenderHook::RenderQmHudVoiceContent(pMenus, Content, Metrics, LabelWidth, ReadOnly); });
			Out.m_HasPendingPreLayoutInput = VoiceHasPendingInput;
			return true;
		case EQmModuleId::GoresActor:
			Add(Id, "qm:gores_actor", "Gores rescue and emoticons", "Whisper the nearest unfrozen teammate in Gores", [pMenus, LineHeight, LineSpacing, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionGoresActorContent(pMenus, Content, LineHeight, LineSpacing, ReadOnly); });
			return true;
		case EQmModuleId::Gores:
			Add(Id, "qm:gores", "Gores Mode", "Gores auto weapon switch", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionGoresContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::AxiomGores:
			Add(Id, "qm:axiom_gores", "Axiom Server (Gores)", "Axiom server moving tiles and login", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionAxiomGoresContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::Emoticons:
			Add(Id, "qm:emoticons", "Emoticons", "Large emoticons and launch mode", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionEmoticonsContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth); });
			return true;
		case EQmModuleId::Ime:
			Add(Id, "qm:ime", "IME", "Input method candidate bar", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionImeContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::MiniFeatures:
		{
			const auto RenderMiniFeatures = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) {
				QmCardRenderHook::RenderQmFunctionMiniFeaturesContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly);
			};
			Add(Id, "qm:mini_features", "Dream Features", "Only what you can't imagine, nothing Dream can't do",
				[RenderMiniFeatures, ReadOnly](CUIRect &Content) { RenderMiniFeatures(Content, ReadOnly); });
			return true;
		}
		case EQmModuleId::BetterScoreboard:
			Add(Id, "qm:better_scoreboard", "Better scoreboard", "Scoreboard", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionBetterScoreboardContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::JumpHint:
		{
			const auto RenderJumpHint = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionJumpHintContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly); };
			Add(Id, "qm:jump_hint", "Position jump hint", "Jump hint text",
				[RenderJumpHint, ReadOnly](CUIRect &Content) { RenderJumpHint(Content, ReadOnly); });
			return true;
		}
		case EQmModuleId::WeaponTrajectory:
		{
			const auto RenderWeaponTrajectory = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionWeaponTrajectoryContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly); };
			Add(Id, "qm:weapon_trajectory", "Weapon Trajectory", "Show grenade and laser trajectory preview",
				[RenderWeaponTrajectory, ReadOnly](CUIRect &Content) { RenderWeaponTrajectory(Content, ReadOnly); });
			return true;
		}
		case EQmModuleId::FriendNotify:
		{
			const auto RenderFriendNotify = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) {
				CSettingsContentLayoutFlow Flow(Content);
				// 行距由行自己声明；这是本卡第一行，声明阶段会自动归零。
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = g_Config.m_QmSpectatorFriendsFirst != 0;
				Spec.m_pFlipValue = &g_Config.m_QmSpectatorFriendsFirst;
				Spec.m_pConfigValue = &g_Config.m_QmSpectatorFriendsFirst;
				Spec.m_pOverrideValue = &g_Config.m_QmSpectatorFriendsFirst;
				Spec.m_pRowId = "spectator-friends-first";
				Spec.m_ProcessInput = !PrewarmOnly;
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_QMCLIENT, CMenus::QMCLIENT_SETTINGS_TAB_GAMEPLAY, CMenus::QMCLIENT_SETTINGS_TAB_GAMEPLAY, &g_Config.m_QmSpectatorFriendsFirst, "List friends first in the spectator menu", Localize("List friends first in the spectator menu"), LineHeight, Spec);
				QmCardRenderHook::RenderQmFunctionFriendNotifyContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly);
			};
			Add(Id, "qm:friend_notify", "Friend Notifications", "Friend online and join notifications",
				[RenderFriendNotify, ReadOnly](CUIRect &Content) { RenderFriendNotify(Content, ReadOnly); });
			return true;
		}
		case EQmModuleId::BlockWords:
			Add(Id, "qm:block_words", "Word Filter", "Chat word filtering", [pMenus, UiScale, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionBlockWordsContent(pMenus, Content, UiScale, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::Translate:
		{
			Add(Id, "qm:translate", "Translate", "Chat translation settings", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionTranslateContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		}
		case EQmModuleId::QiaFen:
			Add(Id, "qm:qiafen", "Auto reply", "Status replies and Qiafen invitations", [pMenus, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionAutoReplyContent(pMenus, Content, ReadOnly); });
			return true;
		case EQmModuleId::PieMenu:
			Add(Id, "qm:pie_menu", "Pie Menu", "Quick action menu for players", [pMenus, UiScale, LineHeight, BodySize, LineSpacing, LabelWidth, ButtonHeight, CardPadding, CardCornerRadius, ReadOnly](CUIRect &Content) {
				qm_card_catalog::QmCardRenderHook::RenderQmFunctionPieMenuContent(pMenus, Content, UiScale, LineHeight, BodySize, LineSpacing, LabelWidth, ButtonHeight, CardPadding, CardCornerRadius, ReadOnly);
			});
			return true;
		case EQmModuleId::MapUpload:
			Add(Id, "qm:map_upload", "Map upload", "Upload a saved map to the public test server", [pMenus, LineHeight, BodySize, LineSpacing, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionMapUploadContent(pMenus, Content, LineHeight, BodySize, LineSpacing, ReadOnly); });
			return true;
		case EQmModuleId::HJAssist:
		{
			const auto RenderHJAssist = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionHJAssistContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly); };
			Add(Id, "qm:hj_assist", "HJ Assist", "What's done is done, no use saying more",
				[RenderHJAssist, ReadOnly](CUIRect &Content) { RenderHJAssist(Content, ReadOnly); });
			return true;
		}
		case EQmModuleId::SoloSplit:
		{
			const auto RenderSoloSplit = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) { qm_card_catalog::QmCardRenderHook::RenderQmFunctionSoloSplitContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly); };
			Add(Id, "qm:solo_split", "Solo Split", "Split main and dummy into different teams for solo-play",
				[RenderSoloSplit, ReadOnly](CUIRect &Content) { RenderSoloSplit(Content, ReadOnly); });
			return true;
		}
		default:
			return false;
		}
	}
} // namespace qm_card_catalog
