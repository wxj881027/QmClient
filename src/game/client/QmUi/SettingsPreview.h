#ifndef GAME_CLIENT_QMUI_SETTINGSPREVIEW_H
#define GAME_CLIENT_QMUI_SETTINGSPREVIEW_H

#include "UiSurface.h"
#include "UiTokens.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/ui.h>

#include <algorithm>
#include <new>
#include <stdexcept>

namespace ui_widget
{
	// 设置卡片内预览区统一底板：半透明暗底，开启背景模糊时透出模糊后的页面背景。
	inline void DrawSettingsPreviewBackdrop(CUi *pUi, const CUIRect &Rect, float Radius = ui_token::radius::BASE)
	{
		if(pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f || pUi->DrawingSuppressed())
			return;
		const CUiScopedGaussianBlur BlurScope(pUi);
		if(g_Config.m_QmGaussianBlur != 0 && pUi->GaussianBlurScopeActive())
			pUi->RenderGaussianBlur(Rect, pUi->GaussianBlurScopeAlpha(), IGraphics::CORNER_ALL, Radius);
		DrawRoundedSurface(pUi, Rect, ui_token::color::PREVIEW_BACKDROP, ui_token::color::COLOR_TRANSPARENT, Radius);
	}

	// 统一预览框：底板 + 裁剪 + 内容内缩 + 异常保护，调用方只负责在内容区里绘制。
	template<typename TDrawContent>
	inline bool RenderSettingsPreviewBox(CUi *pUi, const CUIRect &Rect, float ContentInset, TDrawContent &&DrawContent)
	{
		if(pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f || pUi->DrawingSuppressed())
			return false;
		DrawSettingsPreviewBackdrop(pUi, Rect);
		try
		{
			const float Inset = std::max(0.0f, ContentInset);
			CUIRect ContentRect = Rect;
			ContentRect.x += Inset;
			ContentRect.y += Inset;
			ContentRect.w = std::max(0.0f, Rect.w - 2.0f * Inset);
			ContentRect.h = std::max(0.0f, Rect.h - 2.0f * Inset);
			// 用 RAII 保证内容绘制抛异常时也会恢复裁剪栈。
			struct SClipScope
			{
				CUi *m_pUi;

				explicit SClipScope(CUi *pUi) : m_pUi(pUi) {}
				~SClipScope() { m_pUi->ClipDisable(); }
			};
			pUi->ClipEnable(&Rect);
			const SClipScope ClipScope(pUi);
			DrawContent(pUi, ContentRect);
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		catch(const std::length_error &)
		{
			return false;
		}
		return true;
	}
} // namespace ui_widget

#endif
