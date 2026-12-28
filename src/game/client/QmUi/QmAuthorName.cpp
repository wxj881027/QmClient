#include "QmAuthorName.h"

#include <engine/client.h>
#include <engine/textrender.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/qmclient/qm_sponsor_authors.h>
#include <game/client/ui.h>

#include <algorithm>
#include <cmath>
#include <new>

void CQmAuthorName::Reset(IGraphics *pGraphics)
{
	m_Blur.Release(pGraphics);
	m_GraphicsVersion = pGraphics->GraphicsResourcesResetVersion();
	m_Redacted = false;
}

void CQmAuthorName::Render(CUi *pUi, IGraphics *pGraphics, const QmSponsorAuthors::SAuthor &Author, const CUIRect &Label, float FontSize, bool PointerActive)
try
{
	if(pUi->DrawingSuppressed() || Label.w <= 0.0f || Label.h <= 0.0f)
		return;
	if(m_GraphicsVersion != pGraphics->GraphicsResourcesResetVersion())
		Reset(pGraphics);
	if(!pUi->AnimationsBlocked())
	{
		// 用 UI 帧时钟而不是主循环 PerfFrame：异步渲染会让两次可见绘制
		// 相隔多个主循环帧，旧判断会把正常的连续悬停误判成隔了一帧。
		const uint64_t Frame = pUi->PopupSourceFrame();
		if(Frame != m_LastRenderFrame && Frame != m_LastRenderFrame + 1)
			m_Redacted = false;
		m_LastRenderFrame = Frame;
	}
	ITextRender *pTextRender = pUi->TextRender();
	const auto Bounds = [&](const char *pText) {
		const float Width = std::min(Label.w, pTextRender->TextWidth(FontSize, pText));
		return CUIRect{Label.x + (Label.w - Width) * 0.5f, Label.y, Width, Label.h};
	};
	const auto Presentation = QmSponsorAuthors::NamePresentation(Author, Bounds(Author.m_pName), Bounds("[数据删除]"), pUi->MousePos(), PointerActive, m_Redacted);
	if(!pUi->AnimationsBlocked())
		m_Redacted = Presentation.m_Redacted;
	SLabelProperties Props;
	Props.m_MaxWidth = Label.w;
	Props.m_DisallowNewline = true;
	Props.m_StopAtEnd = true;
	const auto DrawLabel = [&] { pUi->DoLabel(&Label, Presentation.m_pText, FontSize, TEXTALIGN_MC, Props); };
	if(Presentation.m_Redacted)
	{
		DrawLabel();
		return;
	}
	const CScreenRect Screen = pGraphics->GetScreen();
	const float X0 = Screen.m_TopLeft.x, Y0 = Screen.m_TopLeft.y;
	const float X1 = Screen.m_BottomRight.x, Y1 = Screen.m_BottomRight.y;
	const vec2 PixelSize((X1 - X0) / std::max(pGraphics->ScreenWidth(), 1), (Y1 - Y0) / std::max(pGraphics->ScreenHeight(), 1));
	const float Radius = FontSize * (0.035f + 0.20f * Presentation.m_Blur);
	// 固定最大留白并对齐屏幕像素，鼠标距离只改变卷积核，不改变文字纹理的位置。
	const float Padding = FontSize * (0.035f + 0.20f) * 3.0f + std::max(PixelSize.x, PixelSize.y) * 2.0f;
	const CUIRect Name = Bounds(Author.m_pName);
	CUIRect Area{Name.x - Padding, Label.y - Padding, 0.0f, 0.0f};
	if(PixelSize.x > 0.0f)
		Area.x = X0 + std::floor((Area.x - X0) / PixelSize.x) * PixelSize.x;
	if(PixelSize.y > 0.0f)
		Area.y = Y0 + std::floor((Area.y - Y0) / PixelSize.y) * PixelSize.y;
	Area.w = Name.x + Name.w + Padding - Area.x;
	Area.h = Label.y + Label.h + Padding - Area.y;
	const int Width = PixelSize.x > 0.0f ? static_cast<int>(std::ceil(Area.w / PixelSize.x)) : 0;
	const int Height = PixelSize.y > 0.0f ? static_cast<int>(std::ceil(Area.h / PixelSize.y)) : 0;
	// 先按屏幕的字号与像素比例排版；小纹理的投影只用于绘制已有字形。
	CUIElement::SUIElementRect Text;
	struct STextCleanup
	{
		ITextRender &m_TextRender;
		STextContainerIndex &m_Container;
		ColorRGBA m_Color;
		ColorRGBA m_OutlineColor;
		bool m_Complete = false;

		~STextCleanup()
		{
			if(m_Complete)
				return;
			// 排版失败时默认色可能尚未恢复，已分配的容器交给文字引擎回收。
			m_TextRender.TextColor(m_Color);
			m_TextRender.TextOutlineColor(m_OutlineColor);
			m_TextRender.ReleaseTemporaryTextContainer(m_Container);
		}
	} TextCleanup{*pTextRender, Text.m_UITextContainer, pTextRender->GetTextColor(), pTextRender->GetTextOutlineColor()};
	pUi->DoLabel(Text, &Label, Presentation.m_pText, FontSize, TEXTALIGN_MC, Props);
	pUi->FlushQuadBatch();

	bool Rendered = false;
	if(pGraphics->IsRenderTargetGaussianBlurSupported() && Width > 0 && Height > 0 && Width <= 1024 && Height <= 512)
	{
		// 只在原容量不够时扩容，半径和鼠标悬停变化均不会使字形投影漂移。
		const ivec2 Capacity = m_Blur.SourceSize();
		const ivec2 Size(std::max(Capacity.x, (Width + 31) / 32 * 32), std::max(Capacity.y, (Height + 15) / 16 * 16));
		const CScreenRect Projection(Area.x, Area.y, Size.x * PixelSize.x, Size.y * PixelSize.y);
		IGraphics::SGaussianBlurParams Params;
		Params.m_Radius = std::clamp(static_cast<int>(std::ceil(Radius * 3.0f / PixelSize.y)), 1, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS);
		Params.m_Sigma = std::max(0.5f, Radius / PixelSize.y);
		Rendered = m_Blur.Execute(*pGraphics, Size, Size, material::CBlurFilter::ESource::REUSE, Params, [&](IGraphics::CRenderTargetHandle Source) {
			return material::DrawToTarget(*pGraphics, Source, Screen, Projection, [&] {
				pTextRender->RenderTextContainer(Text.m_UITextContainer, Text.m_TextColor, Text.m_TextOutlineColor);
			});
		});
		if(Rendered)
		{
			IGraphics::SRenderTargetDrawParams Draw;
			Draw.m_CornerSmoothing = QmEffectiveCornerSmoothing();
			Draw.m_CornerCurve = (float)g_Config.m_QmUiCornerCurve;
			Draw.m_CornerSeam = QmEffectiveCapsuleSeam();
			Draw.m_X = Area.x;
			Draw.m_Y = Area.y;
			Draw.m_W = Size.x * PixelSize.x;
			Draw.m_H = Size.y * PixelSize.y;
			pGraphics->DrawRenderTarget(m_Blur.Output(*pGraphics), Draw);
		}
	}
	if(!Rendered)
	{
		struct SRestoreProjection
		{
			IGraphics &m_Graphics;
			const CScreenRect &m_Screen;
			~SRestoreProjection() { m_Graphics.MapScreen(m_Screen); }
		} Restore{*pGraphics, Screen};
		// 回退也复用同一份排版，避免每个采样点独立像素取整后让名字偏移。
		for(int Y = -1; Y <= 1; ++Y)
			for(int X = -1; X <= 1; ++X)
			{
				pGraphics->MapScreen(X0 - X * Radius, Y0 - Y * Radius, X1 - X * Radius, Y1 - Y * Radius);
				pTextRender->RenderTextContainer(Text.m_UITextContainer, Text.m_TextColor.WithMultipliedAlpha(1.0f / 9.0f), Text.m_TextOutlineColor.WithMultipliedAlpha(1.0f / 9.0f));
			}
	}
	pTextRender->DeleteTextContainer(Text.m_UITextContainer);
	TextCleanup.m_Complete = true;
}
catch(const std::bad_alloc &)
{
	// 跳过本帧的名字绘制，让赞助卡继续渲染。
}
