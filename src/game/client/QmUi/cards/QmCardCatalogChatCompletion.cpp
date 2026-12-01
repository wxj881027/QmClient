#include "QmCardCatalogInternal.h"

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/chat_command_hud_render.h>
#include <game/client/ui.h>
#include <game/localization.h>

void CMenus::RenderQmChatCompletionContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, bool PrewarmOnly)
{
	const CUiScopedMeasurement Measurement(Ui(), PrewarmOnly && !Ui()->RenderOnly());
	const bool ReadOnly = Ui()->RenderOnly();
	CSettingsContentLayoutFlow Flow(Content);
	// 预览使用实际补全布局和渲染，选中项与普通项共享聊天中的配色语义。
	CQmChatCommandHud Preview = qm_card_catalog::PrepareChatCompletionPreview(Localize("Weapon"), Localize("Info"));
	const float FontSize = Metrics.m_BodySize / CQmChatCommandHud::UI_SCALE;
	const float Width = Content.w / CQmChatCommandHud::UI_SCALE;
	Preview.SetLayout(Content.x, Content.y, Width, 1000.0f, FontSize, Content.x, Content.x + Content.w);
	CUIRect Row;
	if(Flow.Control("completion-preview", Preview.Layout().m_H, Row))
	{
		Preview.SetLayout(Row.x, Row.y + Row.h, Width, Row.h + Metrics.m_LineHeight, FontSize, Row.x, Row.x + Row.w);
		if(Flow.Drawing() && (!ReadOnly || Ui()->BackgroundRender()))
			QmRenderChatCommandHud(Preview, Ui(), TextRender(), Ui()->MousePos());
	}
	Flow.Space(ui_token::settings::RowGap(Metrics.m_LineSpacing));
}

namespace qm_card_catalog
{
	bool BuildChatCompletionCard(const SQmCardBuildContext &Ctx, SSettingsCardDefinition &Out)
	{
		const auto RenderChatCompletion = [pMenus = Ctx.m_pMenus, Metrics = Ctx.m_Metrics](CUIRect &Content, const bool PrewarmOnly) {
			QmCardRenderHook::RenderQmChatCompletionContent(pMenus, Content, Metrics, PrewarmOnly);
		};
		MakeModuleCard(Ctx, qm_module::EQmModuleId::ChatCompletion, "qm:chat_completion", "Chat completion appearance", "Colors for chat command and emoji completion", [RenderChatCompletion, ReadOnly = Ctx.m_ReadOnly](CUIRect &Content) { RenderChatCompletion(Content, ReadOnly); }, Out);
		UseDeclaredModuleContent(Ctx, Out);
		return true;
	}
}
