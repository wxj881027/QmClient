#ifndef GAME_CLIENT_QMUI_SETTINGSCARDCONTENTBRIDGE_H
#define GAME_CLIENT_QMUI_SETTINGSCARDCONTENTBRIDGE_H

#include "SettingsCardDeck.h"
#include "UiTokens.h"

#include <engine/textrender.h>

#include <game/client/ui.h>

#include <algorithm>
#include <optional>

namespace qm_settings_content
{
	// 只读绘制的状态随栈退出；仅在内容完整返回后发布消费高度。
	template<typename TDraw>
	inline void RenderLayoutContent(const CSettingsContentLayout &Layout, CUIRect &Content, CUi *pUi, const TDraw &Draw)
	{
		const CUIRect Origin = Content;
		{
			std::optional<CUiScopedBackgroundRender> Guard;
			if(pUi != nullptr)
				Guard.emplace(pUi, true);
			Draw(Layout, Origin);
		}
		Content.y = Origin.y + Layout.Height();
		Content.h = Origin.h - Layout.Height();
	}

	class CContentDeclarationUiGuard
	{
		CUi *m_pUi;

	public:
		explicit CContentDeclarationUiGuard(CUi *pUi) : m_pUi(pUi)
		{
			if(m_pUi)
				m_pUi->BeginRenderOnly();
		}
		~CContentDeclarationUiGuard()
		{
			if(m_pUi)
				m_pUi->EndRenderOnly();
		}
	};

	inline float ResolveSettingsCardRowSpacing(float DefaultRowSpacing)
	{
		return DefaultRowSpacing >= 0.0f ? DefaultRowSpacing : ui_token::settings::ROW_GAP;
	}

	// 普通卡片与模块卡片共用显式声明桥，弹层结果的 pending 信号由来源保留。
	// 未传页面默认行距时使用设置页基础档，不能让新卡片漏参后退化成 0 间距。
	inline void UseDeclaredContent(SSettingsCardDefinition &Out, CUi *pUi, ITextRender *pText, float DefaultRowSpacing = -1.0f)
	{
		const float ResolvedRowSpacing = ResolveSettingsCardRowSpacing(DefaultRowSpacing);
		const auto Content = Out.m_RenderMeasured;
		Out.m_ResolveContentLayout = [Content, pText, pUi, ResolvedRowSpacing](CSettingsContentLayoutCache &Cache, float Width) {
			// 复用缓存持有的声明缓冲，避免每帧每卡新建 vector。
			bool HasTextRows;
			{
				CContentDeclarationUiGuard Guard(pUi);
				CSettingsContentLayoutScope Scope(Cache);
				Scope.m_DefaultRowSpacing = std::max(0.0f, ResolvedRowSpacing);
				CUIRect Rect{0, 0, Width, 0};
				Content(Rect);
				HasTextRows = Scope.m_HasTextRows;
			}
			const auto MeasureText = [pText](const char *pValue, float TextWidth, float FontSize) {
				return pText ? pText->TextBoundingBox(FontSize, pValue, -1, TextWidth).m_H + FontSize * 0.25f : FontSize;
			};
			const auto MeasureControlText = [pText](const SSettingsContentRowDeclaration &Row, float TextWidth) {
				const char *pValue = Row.m_Text.empty() ? " " : Row.m_Text.c_str();
				const float HorizontalInset = Row.m_TextHorizontalInset >= 0.0f ? Row.m_TextHorizontalInset : Row.m_TextPadding;
				return pText ? pText->TextBoundingBox(Row.m_FontSize, pValue, -1, std::max(1.0f, TextWidth - 2.0f * HorizontalInset), Row.m_TextLineSpacing).m_H + 2.0f * Row.m_TextPadding : Row.m_MinimumHeight;
			};
			const auto TextLayout = HasTextRows && pText ? std::optional{pText->GetTextContainerLayout()} : std::nullopt;
			return Cache.Resolve(Cache.Declarations(), Width, pText ? pText->GlyphAtlasRevision() : 0, MeasureText, MeasureControlText, TextLayout);
		};
		Out.m_ContentLayoutInput = [Content](const CSettingsContentLayout &Layout, CUIRect Rect) {
			CSettingsContentLayoutScope Scope(Layout, ESettingsContentPass::INPUT);
			Content(Rect);
		};
		Out.m_ContentLayoutDraw = [Content, pUi](const CSettingsContentLayout &Layout, CUIRect Rect) {
			std::optional<CUiScopedBackgroundRender> Guard;
			if(pUi)
				Guard.emplace(pUi, true);
			CSettingsContentLayoutScope Scope(Layout, ESettingsContentPass::DRAW);
			Content(Rect);
		};
		Out.m_Measure = {};
		Out.m_MeasureRevision = 0;
		Out.m_MeasureEachFrame = false;
		// 全部控件在同一个 INPUT 回放中提交，禁止旧的手工行号回调再消费一次。
		Out.m_PreLayoutInput = {};
		// 保留弹层待提交信号；源卡片滚出视口后仍由同一个 INPUT 回放消费。
	}

	// 预览、网格与二维编辑器发布专用布局的真实块高度，保留其内部坐标与原尺寸。
	// Measure 必须只计算几何，不能通过执行控件回调探测高度。
	inline void UseDeclaredBlockContent(SSettingsCardDefinition &Out, CUi *pUi, ITextRender *pText, FSettingsCardMeasure Measure, float DefaultRowSpacing = -1.0f)
	{
		const float ResolvedRowSpacing = ResolveSettingsCardRowSpacing(DefaultRowSpacing);
		const auto Render = Out.m_Render;
		const auto Input = Out.m_PreLayoutInput;
		const std::string Id = Out.m_Spec.m_pStableId;
		Out.m_RenderMeasured = [Render, Input, MeasureBlock = std::move(Measure), Id, ResolvedRowSpacing](CUIRect &Content) {
			CSettingsContentLayoutFlow Flow(Content, ResolvedRowSpacing);
			CUIRect Block;
			if(!Flow.Control(Id.c_str(), MeasureBlock(Content.w), Block))
				return;
			const bool ProcessInput = Flow.Input();
			CSettingsContentLayoutScope InternalGeometry;
			if(ProcessInput && Input)
				Input(Block);
			if(Render)
				Render(Block);
		};
		UseDeclaredContent(Out, pUi, pText, ResolvedRowSpacing);
	}

	// Deck 的离屏延续入口：弹层提交即使没有鼠标输入也必须先消费，再发布最终布局。
	inline bool ExecuteInput(SSettingsCardDefinition const &Definition, std::shared_ptr<const CSettingsContentLayout> &pLayout, CSettingsContentLayoutCache &Cache, CUIRect Content, bool Visible, bool ActiveContinuation, bool Collapsed, CUi *pUi)
	{
		const bool Pending = (Definition.m_HasPendingPreLayoutInput && Definition.m_HasPendingPreLayoutInput()) || (pUi && pUi->HasPendingInteractionSelection());
		if(Collapsed || !pLayout || !Definition.m_ContentLayoutInput || !Definition.m_ResolveContentLayout ||
			(!Visible && !ActiveContinuation && !Pending) || (pUi && pUi->RenderOnly()))
			return false;
		const auto pPreviousLayout = pLayout;
		return ExecuteSettingsContentInputThenResolve(pPreviousLayout, Content, Definition.m_ContentLayoutInput,
			[&](float Width) {
				pLayout = Definition.m_ResolveContentLayout(Cache, Width);
				return pLayout;
			});
	}
}

#endif
