#include "QmCardCatalog.h"
#include "QmKeywordReplyCardPersistence.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmEntryListEditor.h>
#include <game/client/QmUi/QmTextSwap.h>
#include <game/client/QmUi/QmUndo.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/SettingsSearchReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using qm_keyword_reply_card::ESaveResult;

using SAutoReplyRulePlain = QmKeywordReplyRules::SRule;

// NOLINTNEXTLINE(misc-use-internal-linkage)
struct SAutoReplyRuleInputRow
{
	std::unique_ptr<char[]> m_pExtendedTrigger;
	std::unique_ptr<char[]> m_pExtendedReply;
	int m_AutoRename = 0;
	int m_Regex = 0;
	CLineInputBuffered<512> m_TriggerInput;
	CLineInputBuffered<256> m_ReplyInput;
};

static std::vector<std::unique_ptr<SAutoReplyRuleInputRow>> s_vKeywordRuleRows;
static bool s_KeywordRuleRowsInited = false;

static uint64_t s_KeywordRulesLayoutRevision = 1;
static size_t s_KeywordRulesLayoutCount = 0;
static bool s_KeywordRulesLayoutHalfFilled = false;
static char s_aKeywordRulesConfigCache[sizeof(g_Config.m_QmKeywordReplyRules)] = {};
// 每条完整规则至少需要 a=>b 和两字节的换行转义，末行结尾只占一个 NUL。
static constexpr size_t MAX_KEYWORD_RULE_ROWS = (sizeof(g_Config.m_QmKeywordReplyRules) + 1) / (sizeof("a=>b\\n") - 1);

static void UpdateKeywordRulesLayoutState(size_t RuleCount, bool HalfFilled)
{
	if(s_KeywordRulesLayoutCount == RuleCount && s_KeywordRulesLayoutHalfFilled == HalfFilled)
		return;
	s_KeywordRulesLayoutCount = RuleCount;
	s_KeywordRulesLayoutHalfFilled = HalfFilled;
	++s_KeywordRulesLayoutRevision;
}

static void SetRuleInput(CLineInput &Input, std::unique_ptr<char[]> &pExtendedBuffer, const char *pText)
{
	const size_t RequiredSize = static_cast<size_t>(str_length(pText)) + 1;
	if(RequiredSize > Input.GetMaxSize())
	{
		// 外部配置可包含较长字段。只为需要的字段扩容，短字段仍使用行内缓冲区。
		pExtendedBuffer = std::make_unique<char[]>(RequiredSize);
		Input.SetBuffer(pExtendedBuffer.get(), RequiredSize);
	}
	Input.Set(pText);
}

static void ReleaseRuleInputs(CUi &Ui, SAutoReplyRuleInputRow &Rule)
{
	Ui.ReleaseActiveTextInput(&Rule.m_TriggerInput);
	Ui.ReleaseActiveTextInput(&Rule.m_ReplyInput);
}

static std::unique_ptr<SAutoReplyRuleInputRow> CreateAutoReplyRuleInputRow(const char *pTrigger = "", const char *pReply = "", bool AutoRename = false, bool Regex = false)
{
	auto pRow = std::make_unique<SAutoReplyRuleInputRow>();
	SetRuleInput(pRow->m_TriggerInput, pRow->m_pExtendedTrigger, pTrigger);
	SetRuleInput(pRow->m_ReplyInput, pRow->m_pExtendedReply, pReply);
	pRow->m_AutoRename = AutoRename ? 1 : 0;
	pRow->m_Regex = Regex ? 1 : 0;
	return pRow;
}

static std::vector<SAutoReplyRulePlain> CollectCompleteAutoReplyRules(const std::vector<std::unique_ptr<SAutoReplyRuleInputRow>> &vRows)
{
	std::vector<SAutoReplyRulePlain> vRules;
	vRules.reserve(vRows.size());
	for(const auto &pRow : vRows)
	{
		SAutoReplyRulePlain Rule{QmKeywordReplyRules::Trim(pRow->m_TriggerInput.GetString()), QmKeywordReplyRules::Trim(pRow->m_ReplyInput.GetString()), pRow->m_AutoRename != 0, pRow->m_Regex != 0};
		if(!Rule.m_Keywords.empty() && !Rule.m_Reply.empty())
			vRules.push_back(std::move(Rule));
	}
	return vRules;
}

static bool IsAutoReplyRuleRowHalfFilled(const SAutoReplyRuleInputRow &Row)
{
	const bool HasTrigger = *str_utf8_skip_whitespaces(Row.m_TriggerInput.GetString()) != '\0';
	const bool HasReply = *str_utf8_skip_whitespaces(Row.m_ReplyInput.GetString()) != '\0';
	return HasTrigger != HasReply;
}

static ESaveResult SaveAutoReplyRulesFromRows(const std::vector<std::unique_ptr<SAutoReplyRuleInputRow>> &vRows)
try
{
	return qm_keyword_reply_card::SaveRules(CollectCompleteAutoReplyRules(vRows), g_Config.m_QmKeywordReplyRules);
}
catch(const std::bad_alloc &)
{
	return ESaveResult::UNAVAILABLE;
}
catch(const std::length_error &)
{
	return ESaveResult::UNAVAILABLE;
}

static ESaveResult s_KeywordRulesSaveResult = ESaveResult::SAVED;

static bool CommitKeywordRuleRows()
{
	const ESaveResult SaveResult = SaveAutoReplyRulesFromRows(s_vKeywordRuleRows);
	if(s_KeywordRulesSaveResult != SaveResult)
		++s_KeywordRulesLayoutRevision;
	s_KeywordRulesSaveResult = SaveResult;
	if(SaveResult != ESaveResult::SAVED)
		return false;
	str_copy(s_aKeywordRulesConfigCache, g_Config.m_QmKeywordReplyRules, sizeof(s_aKeywordRulesConfigCache));
	return true;
}

static void RefreshKeywordRulesLayoutState()
{
	const bool HalfFilled = std::any_of(s_vKeywordRuleRows.begin(), s_vKeywordRuleRows.end(), [](const auto &pRule) { return IsAutoReplyRuleRowHalfFilled(*pRule); });
	UpdateKeywordRulesLayoutState(s_vKeywordRuleRows.size(), HalfFilled);
}

static int s_KeywordRuleSelected = -1;
static qm_entry_list_editor::SState s_KeywordRuleListState;
static std::vector<qm_entry_list_editor::SItem> s_vKeywordRuleItems;
static CButtonContainer s_KeywordRuleRegexButton;
static qm_text_swap::SState s_KeywordRuleTitleSwap;
static qm_text_swap::SState s_KeywordRuleReplySwap;

struct SKeywordRuleDeletion
{
	std::unique_ptr<SAutoReplyRuleInputRow> m_pRemovedRule;
	const SAutoReplyRuleInputRow *m_pRule;
	int m_Index;
};

static bool RemoveKeywordRule(CUi &Ui, SKeywordRuleDeletion &Deletion, int Index)
{
	Deletion.m_pRemovedRule = std::move(s_vKeywordRuleRows[Index]);
	s_vKeywordRuleRows.erase(s_vKeywordRuleRows.begin() + Index);
	if(!CommitKeywordRuleRows())
	{
		s_vKeywordRuleRows.insert(s_vKeywordRuleRows.begin() + Index, std::move(Deletion.m_pRemovedRule));
		return false;
	}
	Deletion.m_Index = Index;
	ReleaseRuleInputs(Ui, *Deletion.m_pRemovedRule);
	if(s_KeywordRuleSelected > Index)
		--s_KeywordRuleSelected;
	else if(s_KeywordRuleSelected == Index)
		s_KeywordRuleSelected = std::min(Index, (int)s_vKeywordRuleRows.size() - 1);
	RefreshKeywordRulesLayoutState();
	return true;
}

static bool SyncKeywordRuleRows(CUi &Ui)
{
	if(!QmKeywordReplyRules::EditorConfigChanged(s_KeywordRuleRowsInited, s_aKeywordRulesConfigCache, g_Config.m_QmKeywordReplyRules))
		return true;

	char aDecodedRules[sizeof(g_Config.m_QmKeywordReplyRules)];
	QmKeywordReplyRules::DecodeFromConfig(g_Config.m_QmKeywordReplyRules, aDecodedRules, sizeof(aDecodedRules));
	const auto vParsedRules = QmKeywordReplyRules::ParseDecoded(aDecodedRules);
	if(!s_KeywordRuleRowsInited || !qm_keyword_reply_card::CompleteRulesMatch(CollectCompleteAutoReplyRules(s_vKeywordRuleRows), vParsedRules))
	{
		const bool HasActiveInput = std::any_of(s_vKeywordRuleRows.begin(), s_vKeywordRuleRows.end(), [](const auto &pRule) {
			return pRule->m_TriggerInput.IsActive() || pRule->m_ReplyInput.IsActive();
		});
		// 等焦点释放后载入外部配置，这期间旧表单不能写回。
		if(HasActiveInput)
			return false;

		std::vector<std::unique_ptr<SAutoReplyRuleInputRow>> vReplacement;
		vReplacement.reserve(vParsedRules.size());
		for(const auto &Rule : vParsedRules)
			vReplacement.push_back(CreateAutoReplyRuleInputRow(Rule.m_Keywords.c_str(), Rule.m_Reply.c_str(), Rule.m_AutoRename, Rule.m_Regex));
		for(const auto &pRule : s_vKeywordRuleRows)
			ReleaseRuleInputs(Ui, *pRule);
		qm_ui_undo::Clear();
		s_vKeywordRuleRows.swap(vReplacement);
		s_KeywordRuleSelected = s_vKeywordRuleRows.empty() ? -1 : std::clamp(s_KeywordRuleSelected, -1, (int)s_vKeywordRuleRows.size() - 1);
		s_KeywordRuleRowsInited = true;
		if(s_KeywordRulesSaveResult != ESaveResult::SAVED)
			++s_KeywordRulesLayoutRevision;
		s_KeywordRulesSaveResult = ESaveResult::SAVED;
		RefreshKeywordRulesLayoutState();
	}

	str_copy(s_aKeywordRulesConfigCache, g_Config.m_QmKeywordReplyRules, sizeof(s_aKeywordRulesConfigCache));
	return true;
}

static SAutoReplyRuleInputRow *SelectedKeywordRule()
{
	if(s_KeywordRuleSelected < 0 || s_KeywordRuleSelected >= (int)s_vKeywordRuleRows.size())
		return nullptr;
	return s_vKeywordRuleRows[s_KeywordRuleSelected].get();
}

static void SelectKeywordRule(CUi &Ui, const int Index)
{
	if(Index == s_KeywordRuleSelected)
		return;
	if(auto *pPrevious = SelectedKeywordRule())
		ReleaseRuleInputs(Ui, *pPrevious);
	s_KeywordRuleSelected = Index;
}

static void FocusKeywordRuleTitle(CUi &Ui, SAutoReplyRuleInputRow &Rule)
{
	// DoEditBox 依据 m_pLastActiveItem 判定焦点；只 SetActiveItem + Activate
	// 不会更新这个指针，下一帧输入框会立刻失焦。走统一的 FocusTextInput。
	Ui.FocusTextInput(&Rule.m_TriggerInput);
}

void qm_card_catalog::FillKeywordReplyLayoutState(SQmFunctionCardLayoutState &State)
{
	State.m_KeywordRulesRevision = s_KeywordRulesLayoutRevision;
	State.m_KeywordRulesCount = s_KeywordRulesLayoutCount;
	State.m_KeywordRulesHalfFilled = s_KeywordRulesLayoutHalfFilled;
}

void CMenus::RenderQmFunctionKeywordReplyContent(CUIRect &Content, float UiScale, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 绘制趟同样要按「可编辑」外观出图；PrewarmOnly 同时覆盖背景出图趟
	// （Ctx.m_ReadOnly）和真正的预布局/测量趟。背景出图趟必须按可编辑外观画，
	// 否则加号/垃圾桶会整排消失；真正输入提交仍只由 CanCommit 放行。
	const bool BackgroundContentDraw = Ui()->BackgroundRender() && !Ui()->MeasurementOnly() && !m_MenuTextPlanCollecting;
	const bool CanEdit = !PrewarmOnly || BackgroundContentDraw;
	const bool CanCommit = CanEdit && Flow.Input() && !Ui()->RenderOnly();
	const auto &Metrics = CurrentSettingsContentMetrics();
	const float SmallSize = Metrics.m_SmallSize;
	const float RowGap = ui_token::settings::RowGap(LineSpacing);
	IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_keyword_reply_text_inputs", UiScale);
	CUIRect Row, LabelColumn, ControlColumn;
	const auto StatusReply = [&](const char *pToggleId, const char *pInputId, const char *pLabel, int &Enabled, CLineInput &Reply, const char *pDefaultText) {
		if(Flow.Control(pToggleId, LineHeight, Row, RowGap))
			RenderQmFunctionCheckbox(&Enabled, pToggleId, pLabel, &Enabled, &Row, !CanEdit);
		if(const auto ReplyRows = SettingsDependentRows::Reveal(pToggleId, this, Flow, Enabled))
		{
			if(Flow.Control(pInputId, Metrics.m_InputHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			{
				Reply.SetEmptyText(pDefaultText);
				const bool Highlight = !m_MenuTextPlanCollecting && qm_settings_reveal::OnRow(pInputId, pDefaultText, Row);
				ui_widget::InputField(TextInputCtx, &Reply, Row, nullptr, BodySize, nullptr, true);
				if(Highlight)
					DrawRoundedSurface(Ui(), Row, ColorRGBA(), ResolveConfiguredAccentColor(), ui_token::radius::BASE, Ui()->PixelSize());
			}
		}
	};
	static CLineInput s_MutedReply(g_Config.m_QmAutoReplyMutedMessage, sizeof(g_Config.m_QmAutoReplyMutedMessage));
	static CLineInput s_MinimizedReply(g_Config.m_QmAutoReplyMinimizedMessage, sizeof(g_Config.m_QmAutoReplyMinimizedMessage));
	StatusReply("tclient-auto-reply-muted", "tclient-auto-reply-muted-message", Localize("Automatically reply to muted players"), g_Config.m_QmAutoReplyMuted, s_MutedReply, Localize("I muted you"));
	StatusReply("tclient-auto-reply-minimized", "tclient-auto-reply-minimized-message", Localize("Automatically reply while the window is unfocused"), g_Config.m_QmAutoReplyMinimized, s_MinimizedReply, Localize("I am away from the game window"));
	// 关键词回复总开关紧贴规则列表，不再藏在「触发限制」里；卡片顶部也不再有
	// 「自动回复」分区标题，避免把状态回复和关键词回复混成同一段。
	if(Flow.Control("keyword-enabled", LineHeight, Row, RowGap))
		RenderQmFunctionCheckbox(&g_Config.m_QmKeywordReplyEnabled, "keyword-enabled", Localize("Enable keyword reply"), &g_Config.m_QmKeywordReplyEnabled, &Row, !CanEdit);
	const bool CanSaveRules = CanCommit && SyncKeywordRuleRows(*Ui());
	QmKeywordReplyRules::SEditorChanges Changes;
	s_vKeywordRuleItems.clear();
	s_vKeywordRuleItems.reserve(s_vKeywordRuleRows.size());
	for(const auto &pRule : s_vKeywordRuleRows)
	{
		const char *pTrigger = pRule->m_TriggerInput.GetString();
		const char *pReply = pRule->m_ReplyInput.GetString();
		s_vKeywordRuleItems.push_back({
			pTrigger[0] != '\0' ? pTrigger : Localize("Keyword"),
			pReply[0] != '\0' ? pReply : Localize("Reply content"),
		});
	}

	const qm_entry_list_editor::SMetrics EntryMetrics{
		.m_UiScale = UiScale,
		.m_HeaderHeight = Metrics.m_ButtonHeight,
		.m_RowHeight = Metrics.m_ListRowHeight * 2.0f,
		.m_BodySize = BodySize,
		.m_SmallSize = SmallSize,
		.m_HeaderGap = RowGap,
	};
	qm_entry_list_editor::SOptions EntryOptions;
	EntryOptions.m_MaxVisibleRows = 4;
	EntryOptions.m_AllowAdd = CanEdit && s_vKeywordRuleRows.size() < MAX_KEYWORD_RULE_ROWS;
	EntryOptions.m_pEmptyText = Localize("No entries yet");
	EntryOptions.m_pAddTooltip = Localize("Add");
	EntryOptions.m_pDeleteTooltip = Localize("Delete");
	if(Flow.Control("keyword-rule-list", qm_entry_list_editor::ResolveHeight(EntryMetrics, (int)s_vKeywordRuleRows.size(), EntryOptions), Row,
		   RowGap))
	{
		IUiContext RulesCtx = SettingsUiContext("settings_qmclient_keyword_reply_rules", UiScale);
		const qm_entry_list_editor::SResult Result = qm_entry_list_editor::Do(RulesCtx, s_KeywordRuleListState, Row, EntryMetrics,
			Localize("Keyword rules"), s_vKeywordRuleItems, s_KeywordRuleSelected, CanEdit, EntryOptions);
		bool RulesMutated = false;
		if(CanCommit && Result.m_AddClicked && s_vKeywordRuleRows.size() < MAX_KEYWORD_RULE_ROWS)
		{
			s_vKeywordRuleRows.push_back(CreateAutoReplyRuleInputRow());
			s_KeywordRuleSelected = (int)s_vKeywordRuleRows.size() - 1;
			s_KeywordRuleListState.ScrollToSelected();
			FocusKeywordRuleTitle(*Ui(), *s_vKeywordRuleRows.back());
			Changes.m_Added = true;
			RulesMutated = true;
		}
		if(CanSaveRules && Result.m_Delete >= 0 && Result.m_Delete < (int)s_vKeywordRuleRows.size())
		{
			const int Removed = Result.m_Delete;
			auto pDeletion = std::make_shared<SKeywordRuleDeletion>();
			pDeletion->m_pRule = s_vKeywordRuleRows[Removed].get();
			RulesMutated = RemoveKeywordRule(*Ui(), *pDeletion, Removed);
			if(RulesMutated)
			{
				qm_ui_undo::Push(Localize("Delete entry"), [this, pDeletion]() {
					if(s_vKeywordRuleRows.size() >= MAX_KEYWORD_RULE_ROWS ||
						QmKeywordReplyRules::EditorConfigChanged(s_KeywordRuleRowsInited, s_aKeywordRulesConfigCache, g_Config.m_QmKeywordReplyRules))
						return false;
					const int Index = std::min(pDeletion->m_Index, (int)s_vKeywordRuleRows.size());
					auto *pPrevious = SelectedKeywordRule();
					s_vKeywordRuleRows.reserve(s_vKeywordRuleRows.size() + 1);
					const auto It = s_vKeywordRuleRows.insert(s_vKeywordRuleRows.begin() + Index, std::move(pDeletion->m_pRemovedRule));
					if(!CommitKeywordRuleRows())
					{
						pDeletion->m_pRemovedRule = std::move(*It);
						s_vKeywordRuleRows.erase(It);
						return false;
					}
					if(pPrevious != nullptr)
						ReleaseRuleInputs(*Ui(), *pPrevious);
					s_KeywordRuleSelected = Index;
					s_KeywordRuleListState.ScrollToSelected();
					RefreshKeywordRulesLayoutState();
					return true; }, [this, pDeletion]() {
					if(QmKeywordReplyRules::EditorConfigChanged(s_KeywordRuleRowsInited, s_aKeywordRulesConfigCache, g_Config.m_QmKeywordReplyRules))
						return false;
					const auto It = std::find_if(s_vKeywordRuleRows.begin(), s_vKeywordRuleRows.end(), [&](const auto &pRow) { return pRow.get() == pDeletion->m_pRule; });
					return It != s_vKeywordRuleRows.end() && RemoveKeywordRule(*Ui(), *pDeletion, (int)(It - s_vKeywordRuleRows.begin())); });
			}
		}
		// 增删条目时 Result.m_Selected 仍是操作前的选中项；再走一次选择会把
		// 刚加出来的新行切回旧行，并释放它的输入焦点。只有列表本身发生
		// 选中变化时才提交选择。
		if(CanCommit && !RulesMutated && Result.m_Delete < 0 && Result.m_Selected >= 0 &&
			Result.m_Selected < (int)s_vKeywordRuleRows.size())
			SelectKeywordRule(*Ui(), Result.m_Selected);
	}

	// 选中规则变化时，详情输入框的旧值淡出上移、新值从下方淡入；
	// 同一规则内逐字编辑不触发换字动画。
	qm_text_swap::SBinding TitleSwapBinding;
	qm_text_swap::SBinding ReplySwapBinding;
	{
		const uint64_t SwapSalt = reinterpret_cast<uint64_t>(&s_KeywordRuleListState);
		const uint64_t TitleSwapKey = BuildUiAnimNodeKey(TextInputCtx.m_ScopeHash ^ 0x54535741u, SwapSalt);
		const uint64_t ReplySwapKey = BuildUiAnimNodeKey(TextInputCtx.m_ScopeHash ^ 0x54535742u, SwapSalt);
		if(const auto *pSelected = SelectedKeywordRule())
		{
			const uint64_t ContentId = static_cast<uint64_t>(s_KeywordRuleSelected) + 1;
			TitleSwapBinding = qm_text_swap::Resolve(TextInputCtx, s_KeywordRuleTitleSwap, TitleSwapKey, ContentId,
				pSelected->m_TriggerInput.GetString());
			ReplySwapBinding = qm_text_swap::Resolve(TextInputCtx, s_KeywordRuleReplySwap, ReplySwapKey, ContentId,
				pSelected->m_ReplyInput.GetString());
		}
		else
		{
			// 无选中项时推进到空文本：下一次选中不会拿上一条规则的旧值做假过渡。
			qm_text_swap::Resolve(TextInputCtx, s_KeywordRuleTitleSwap, TitleSwapKey, 0, "");
			qm_text_swap::Resolve(TextInputCtx, s_KeywordRuleReplySwap, ReplySwapKey, 0, "");
		}
	}

	if(auto *pRule = SelectedKeywordRule())
	{
		if(Flow.Control("keyword-rule-title", Metrics.m_InputHeight, Row, RowGap))
		{
			SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-keyword-reply-rule-title", &LabelColumn, Localize("Keyword"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			pRule->m_TriggerInput.SetEmptyText(Localize("Keyword reply"));
			ui_widget::SInputFieldOptions Options;
			Options.m_pPlaceholder = Localize("Keyword reply");
			Options.m_FontSize = BodySize;
			Options.m_Clearable = true;
			Options.m_AllowClearWithTrailingAction = true;
			Options.m_TextAlpha = pRule->m_TriggerInput.IsActive() ? 1.0f : TitleSwapBinding.m_Progress;
			Options.m_TextOffsetY = pRule->m_TriggerInput.IsActive() ? 0.0f : qm_text_swap::ToOffsetY(TitleSwapBinding);
			// 正则只作用于关键词，不作用于回复内容；用输入框右侧的星号图标切换，
			// 不再单独占一行「模式」。
			Options.m_pTrailingActionId = &s_KeywordRuleRegexButton;
			Options.m_pTrailingActionIcon = FontIcons::FONT_ICON_TERMINAL;
			Options.m_TrailingActionQmIcon = static_cast<int>(EQmIcon::ASTERISK);
			Options.m_TrailingActionSelected = pRule->m_Regex != 0;
			ui_widget::SInputFieldLayout FieldLayout;
			const ui_widget::SInputFieldResult FieldResult = ui_widget::InputField(TextInputCtx, &pRule->m_TriggerInput, ControlColumn, Options, &FieldLayout);
			Changes.m_TriggerText |= FieldResult.m_Changed;
			if(CanCommit && FieldResult.m_TrailingAction)
			{
				pRule->m_Regex ^= 1;
				Changes.m_Regex = true;
			}
			qm_text_swap::DrawInputEcho(*Ui(), FieldLayout, BodySize, TitleSwapBinding, pRule->m_TriggerInput.IsActive());
			GameClient()->m_Tooltips.DoToolTipForRectDelayed(&s_KeywordRuleRegexButton, &FieldLayout.m_TrailingRect,
				Localize("Separate keywords with , ; or |. Each must match the whole message, ignoring case and surrounding spaces. Regex applies only to the trigger."));
		}
		if(Flow.Control("keyword-rule-reply", Metrics.m_InputHeight, Row, RowGap))
		{
			SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-keyword-reply-rule-reply", &LabelColumn, Localize("Reply content"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			pRule->m_ReplyInput.SetEmptyText(Localize("Reply content"));
			ui_widget::SInputFieldOptions Options;
			Options.m_pPlaceholder = Localize("Reply content");
			Options.m_FontSize = BodySize;
			Options.m_Clearable = true;
			Options.m_TextAlpha = pRule->m_ReplyInput.IsActive() ? 1.0f : ReplySwapBinding.m_Progress;
			Options.m_TextOffsetY = pRule->m_ReplyInput.IsActive() ? 0.0f : qm_text_swap::ToOffsetY(ReplySwapBinding);
			ui_widget::SInputFieldLayout FieldLayout;
			const bool Changed = ui_widget::InputField(TextInputCtx, &pRule->m_ReplyInput, ControlColumn, Options, &FieldLayout).m_Changed;
			Changes.m_ReplyText |= Changed;
			qm_text_swap::DrawInputEcho(*Ui(), FieldLayout, BodySize, ReplySwapBinding, pRule->m_ReplyInput.IsActive());
		}
		if(Flow.Control("keyword-rule-rename", LineHeight, Row, RowGap))
		{
			Changes.m_Rename |= RenderQmFunctionCheckbox(&pRule->m_AutoRename, "keyword-rule-rename",
				Localize("Append Qia to my name after replying"), &pRule->m_AutoRename, &Row, !CanEdit,
				Localize("Only the account that sends this rule's reply is renamed: you, or your dummy when Reply with dummy is on. The player who triggered the keyword is not renamed."));
		}
	}

	DoSettingsSectionHeading(Ui(), Flow, "keyword-trigger-limits", Localize("Trigger limits"), Metrics);
	if(Flow.Control("keyword-cooldown", LineHeight, Row, RowGap))
	{
		SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-keyword-reply-auto-reply-cooldown", &LabelColumn, Localize("Auto reply cooldown"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		static int s_QmAutoReplyCooldownInputId;
		RenderQmSettingsSliderWithValueInput(&s_QmAutoReplyCooldownInputId, ControlColumn, &g_Config.m_QmAutoReplyCooldown, 0, 30, "s", !CanEdit);
	}
	Flow.Space(ui_token::settings::SubRowGap(LineSpacing));
	Flow.Text("keyword-cooldown-hint", Localize("All keyword replies share a 300-second cooldown. Rules that append Qia also share a 600-second cooldown."), 0.0f, SmallSize, 0.0f,
		[this](const char *pText, float Width, float Size) { return TextRender()->TextBoundingBox(Size, pText, -1, Width).m_H; },
		[this, SmallSize](const CUIRect &Rect, const char *pText) {
			SLabelProperties Props;
			Props.m_MaxWidth = Rect.w;
			Props.m_EnableWidthCheck = false;
			Props.SetColor(ui_token::color::TEXT_TIP);
			Ui()->DoLabel(&Rect, pText, SmallSize, TEXTALIGN_ML, Props);
		});
	if(Flow.Control("keyword-dummy", LineHeight, Row, RowGap))
		RenderQmFunctionCheckbox(&g_Config.m_QmKeywordReplyUseDummy, "keyword-dummy", Localize("Reply with dummy"), &g_Config.m_QmKeywordReplyUseDummy, &Row, !CanEdit);

	if(CanSaveRules && Changes.ShouldCommit(false))
		CommitKeywordRuleRows();
	if(CanCommit && Changes.Any())
	{
		qm_ui_undo::ClearRedo();
		RefreshKeywordRulesLayoutState();
	}
	const char *pValidation = nullptr;
	switch(s_KeywordRulesSaveResult)
	{
	case ESaveResult::SAVED:
		if(s_KeywordRulesLayoutHalfFilled)
			pValidation = Localize("Both sides of keyword rules must be filled");
		break;
	case ESaveResult::TOO_LONG:
		pValidation = Localize("Keyword rules are too long. Changes were not saved; shorten or remove a rule.");
		break;
	case ESaveResult::UNREPRESENTABLE:
		pValidation = Localize("A keyword rule could not be saved. Check the trigger for => or a reserved prefix.");
		break;
	case ESaveResult::UNAVAILABLE:
		pValidation = Localize("Could not save keyword rules. Edit a rule to retry.");
		break;
	}
	if(pValidation)
	{
		Flow.Space(RowGap);
		Flow.Text("keyword-validation", pValidation, 0.0f, SmallSize, 0.0f, [this](const char *pText, float Width, float Size) { return TextRender()->TextBoundingBox(Size, pText, -1, Width).m_H; }, [this, SmallSize](const CUIRect &Rect, const char *pText) {
				TextRender()->TextColor(ui_token::color::DANGER);
				DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-keyword-reply-rule-validation", &Rect, pText, SmallSize, TEXTALIGN_ML, {}, (int)Rect.w);
				TextRender()->TextColor(TextRender()->DefaultTextColor()); }, LineHeight);
	}
}
