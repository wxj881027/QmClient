#include "QmChatBubble.h"

#include <engine/graphics.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiTokens.h>

namespace qm_chat_bubble
{
	void Render(IGraphics *pGraphics, const SLayout &Layout, const SPalette &Colors)
	{
		if(Layout.m_Style == EStyle::DEFAULT)
		{
			pGraphics->TextureClear();
			pGraphics->DrawRect(Layout.m_Position.x, Layout.m_Position.y, Layout.m_Size.x, Layout.m_Size.y, Colors.m_Fill, IGraphics::CORNER_ALL, Layout.m_Radius);
			return;
		}
		if(Layout.m_Scale <= 0.0f || Colors.m_Outline.a <= 0.0f)
			return;
		const SContour Outer = Contour(Layout);
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		pGraphics->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		const float FeatherSize = AntialiasWidth(vec2(ScreenX1 - ScreenX0, ScreenY1 - ScreenY0), vec2(pGraphics->ScreenWidth(), pGraphics->ScreenHeight()));
		const float InnerFeather = std::min(FeatherSize * 0.5f, Layout.m_Stroke * 0.5f);
		const SContour Inner = Contour(Layout, Layout.m_Stroke + InnerFeather);
		const SContour BorderInner = Contour(Layout, Layout.m_Stroke - InnerFeather);
		const SContour Feather = Contour(Layout, -FeatherSize);
		// 每层至多一圈，复用同一块栈空间，保持半透明图元的绘制次序。
		std::array<IGraphics::TQuadVertices, MAX_CONTOUR_POINTS> aBatch;
		const auto WriteQuad = [&](int Index, vec2 A, vec2 B, vec2 C, vec2 D, GL_SColor Ca, GL_SColor Cb, GL_SColor Cc, GL_SColor Cd) {
			// 自由四边形的提交顺序为 0、1、3、2。这里按同一顺序直接写位置、纹理坐标和颜色。
			auto &Quad = aBatch[Index];
			Quad[0] = {A, {0, 0}, Ca};
			Quad[1] = {B, {1, 0}, Cb};
			Quad[2] = {C, {0, 1}, Cc};
			Quad[3] = {D, {1, 1}, Cd};
		};
		const vec2 Center = Layout.m_Position + Layout.m_Size * 0.5f;
		const vec2 ShadowOffset = vec2(2.5f, 3.0f) * Layout.m_Scale;
		const auto Shadow = IGraphics::NormalizeColor(Colors.m_Shadow);
		const auto ShadowEnd = IGraphics::NormalizeColor(Colors.m_Shadow.WithAlpha(0.0f));
		int ShadowCount = 0;
		for(int i = 0; i < Outer.m_Count; ++i)
		{
			const int Next = (i + 1) % Outer.m_Count;
			const vec2 Edge = Outer.m_aPoints[Next] - Outer.m_aPoints[i];
			if(Edge.x * ShadowOffset.y - Edge.y * ShadowOffset.x < 0.0f)
				WriteQuad(ShadowCount++, Outer.m_aPoints[i], Outer.m_aPoints[Next], Outer.m_aPoints[Next] + ShadowOffset, Outer.m_aPoints[i] + ShadowOffset, Shadow, Shadow, ShadowEnd, ShadowEnd);
		}
		const auto FillColor = [&](vec2 Point) {
			const float T = std::clamp((Point.y - Layout.m_Position.y) / Layout.m_Size.y, 0.0f, 1.0f);
			return IGraphics::NormalizeColor(ColorRGBA(mix(Colors.m_Fill.r, Colors.m_FillBottom.r, T), mix(Colors.m_Fill.g, Colors.m_FillBottom.g, T),
				mix(Colors.m_Fill.b, Colors.m_FillBottom.b, T), mix(Colors.m_Fill.a, Colors.m_FillBottom.a, T)));
		};
		// 填充和内沿共用同一圈颜色，纯色气泡只需转换一次。
		const auto CenterColor = FillColor(Center);
		std::array<GL_SColor, MAX_CONTOUR_POINTS> aFillColors;
		if(Colors.m_Fill == Colors.m_FillBottom)
			aFillColors.fill(CenterColor);
		else
		{
			for(int i = 0; i < Inner.m_Count; ++i)
				aFillColors[i] = FillColor(Inner.m_aPoints[i]);
		}
		const auto Outline = IGraphics::NormalizeColor(Colors.m_Outline);
		const auto FeatherEnd = IGraphics::NormalizeColor(Colors.m_Outline.WithAlpha(0.0f));
		const auto DrawRing = [&](const SContour &Outside, const SContour &Inside, auto InsideColor) {
			for(int i = 0; i < Outside.m_Count; ++i)
			{
				const int Next = (i + 1) % Outside.m_Count;
				WriteQuad(i, Outside.m_aPoints[i], Outside.m_aPoints[Next], Inside.m_aPoints[Next], Inside.m_aPoints[i], Outline, Outline, InsideColor(Next), InsideColor(i));
			}
			pGraphics->QuadsDrawVertices({aBatch.data(), static_cast<size_t>(Outside.m_Count)});
		};
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		// 阴影逐渐淡出，避免尾尖和圆角外侧留下第二层锯齿实线。
		if(ShadowCount > 0)
			pGraphics->QuadsDrawVertices({aBatch.data(), static_cast<size_t>(ShadowCount)});
		for(int i = 0; i < Inner.m_Count; ++i)
		{
			const int Next = (i + 1) % Inner.m_Count;
			const vec2 B = Inner.m_aPoints[Next];
			WriteQuad(i, Center, Inner.m_aPoints[i], B, B, CenterColor, aFillColors[i], aFillColors[Next], aFillColors[Next]);
		}
		pGraphics->QuadsDrawVertices({aBatch.data(), static_cast<size_t>(Inner.m_Count)});
		DrawRing(BorderInner, Inner, [&](int i) { return aFillColors[i]; });
		DrawRing(Outer, BorderInner, [&](int) { return Outline; });
		DrawRing(Outer, Feather, [&](int) { return FeatherEnd; });
		// 批量写顶点不修改当前颜色，补回原先最后一片羽化的四角状态。
		pGraphics->SetColor4(Colors.m_Outline, Colors.m_Outline, Colors.m_Outline.WithAlpha(0.0f), Colors.m_Outline.WithAlpha(0.0f));
		pGraphics->QuadsEnd();
		if(Layout.m_Style == EStyle::CANDY)
		{
			// 高光落在顶部留白内，避免覆盖文字。
			pGraphics->DrawRect(Layout.m_Position.x + Layout.m_Radius, Layout.m_Position.y + 4.0f * Layout.m_Scale,
				std::min(Layout.m_Size.x * 0.22f, 32.0f * Layout.m_Scale), 1.5f * Layout.m_Scale,
				ColorRGBA(1.0f, 1.0f, 1.0f, Colors.m_Fill.a * 0.65f), IGraphics::CORNER_ALL, Layout.m_Scale);
		}
	}

	void RenderText(ITextRender *pTextRender, CTextCursor &Cursor, const char *pText, ColorRGBA Color, ColorRGBA Outline)
	{
		struct SRestoreTextState
		{
			ITextRender &m_TextRender;
			unsigned m_RenderFlags;
			ColorRGBA m_TextColor;
			~SRestoreTextState()
			{
				m_TextRender.TextColor(m_TextColor);
				m_TextRender.SetRenderFlags(m_RenderFlags);
			}
		};
		const SRestoreTextState Restore{*pTextRender, pTextRender->GetRenderFlags(), pTextRender->GetTextColor()};
		pTextRender->SetRenderFlags(Restore.m_RenderFlags | TEXT_RENDER_FLAG_ONE_TIME_USE);
		pTextRender->TextColor(ui_token::color::NEUTRAL_WHITE);
		if(const auto *pCached = pTextRender->CachedDrawContainer(&Cursor, pText))
		{
			pTextRender->RenderTextContainer(*pCached, Color, Outline);
			return;
		}
		STextContainerIndex Container;
		try
		{
			// 气泡显式提交自己的文字与描边颜色。
			if(pTextRender->CreateTextContainer(Container, &Cursor, pText))
				pTextRender->RenderTextContainer(Container, Color, Outline);
			pTextRender->DeleteTextContainer(Container);
		}
		catch(...)
		{
			pTextRender->ReleaseTemporaryTextContainer(Container);
			throw;
		}
	}
}
