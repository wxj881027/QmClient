#include "QmCardCatalogInternal.h"

#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

void CMenus::RenderQmFastPracticeContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;

	// 主控行：主世界影子是分支世界之外的另一条时间线，服务器眼中的自己停在
	// 开练习那一刻。关掉它可以从画面里彻底去掉这个“另一个我”。
	static const void *s_ShowMainWorldCheckboxId = &s_ShowMainWorldCheckboxId;
	if(Flow.Control("fast-practice-show-main-world", LineHeight, Row))
		RenderQmFunctionCheckbox(s_ShowMainWorldCheckboxId, "fast-practice-show-main-world", Localize("Show main-world ghost"), &g_Config.m_QmFastPracticeShowMainWorld, &Row, PrewarmOnly);

	// 约定 A：不透明度只在影子可见时存在，隐藏时不占高、不可交互。
	// 它必须紧跟影子开关：中间插一行别的配置会让"这个滑杆调的是谁"变得费解。
	static SettingsDependentRows s_MainWorldAlphaRows;
	if(const auto MainWorldAlphaRows = s_MainWorldAlphaRows.Reveal(Ui(), Flow, g_Config.m_QmFastPracticeShowMainWorld != 0, GameClient()->UiRuntimeV2()->FrameDt(), g_Config.m_QmUiMotionLevel))
	{
		static int s_MainWorldAlphaInputId;
		CUIRect LabelColumn, ControlColumn;
		if(Flow.Control("fast-practice-main-world-alpha", LineHeight, Row))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_FUNCTION, QMCLIENT_SETTINGS_TAB_FUNCTION, "fast-practice-main-world-alpha", &LabelColumn, Localize("Main-world ghost opacity"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_MainWorldAlphaInputId, &Row, &g_Config.m_QmFastPracticeMainWorldAlpha, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(&s_MainWorldAlphaInputId, ControlColumn, &g_Config.m_QmFastPracticeMainWorldAlpha, 0, 100, "%", PrewarmOnly);
		}
		Flow.Space(ui_token::settings::RowGap(LineSpacing));
	}

	// 计时与 HUD 上那一行共用 qm_fast_practice_timer：卡片只管开关，时间本身由
	// 分支世界推进的 tick 累计。
	static const void *s_TimerCheckboxId = &s_TimerCheckboxId;
	if(Flow.Control("fast-practice-timer", LineHeight, Row))
		RenderQmFunctionCheckbox(s_TimerCheckboxId, "fast-practice-timer", Localize("Show practice timer"), &g_Config.m_QmFastPracticeTimer, &Row, PrewarmOnly);
}

namespace qm_card_catalog
{
	bool BuildFastPracticeCard(const SQmCardBuildContext &Ctx, SSettingsCardDefinition &Out)
	{
		if(Ctx.m_pMenus == nullptr)
			return false;

		CMenus *pMenus = Ctx.m_pMenus;
		const float LineHeight = Ctx.m_Metrics.m_LineHeight;
		const float BodySize = Ctx.m_Metrics.m_BodySize;
		const float LineSpacing = Ctx.m_Metrics.m_LineSpacing;
		const bool ReadOnly = Ctx.m_ReadOnly;
		const auto Render = [pMenus, LineHeight, BodySize, LineSpacing](CUIRect &Content, const bool PrewarmOnly) {
			QmCardRenderHook::RenderQmFastPracticeContent(pMenus, Content, LineHeight, BodySize, LineSpacing, PrewarmOnly);
		};

		Out = {};
		Out.m_Spec = {"qm:fast_practice", Localize("Fast practice"), qm_card_registry::ResolveLocalizedDescription("qm:fast_practice")};
		Out.m_Render = [Render, ReadOnly](CUIRect Content) { Render(Content, ReadOnly); };
		Out.m_RenderMeasured = [Render, ReadOnly](CUIRect &Content) { Render(Content, ReadOnly); };
		UseDeclaredModuleContent(Ctx, Out);
		return true;
	}
} // namespace qm_card_catalog
