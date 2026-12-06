#include "qm_title_badge.h"

#include "qm_title_badge_motion.h"

#include <engine/storage.h>

std::string QmTitleDisplayText(const char *pTitle, const SQmTitleAppearance &Appearance)
{
	if(!pTitle || !pTitle[0])
		return {};
	if(Appearance.m_BackdropEnabled || !Appearance.m_TextBrackets)
		return pTitle;
	return "[" + std::string(pTitle) + "]";
}

void CQmTitleBadge::Init(IGraphics *pGraphics)
{
	Shutdown(pGraphics);
	m_LogoGraphicsVersion = pGraphics->GraphicsResourcesResetVersion();
	m_Logo.Init(pGraphics);
	CImageInfo Image;
	if(pGraphics->LoadPng(Image, "qmclient/title_badges/logo_sdf.png", IStorage::TYPE_ALL))
	{
		// 距离值不能经过普通颜色 mipmap 平均，否则小尺寸下耳朵和眼睛的轮廓会消失。
		m_LogoDistance = pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "qm_title_logo_sdf");
	}
}

void CQmTitleBadge::Shutdown(IGraphics *pGraphics)
{
	m_Logo.Shutdown(pGraphics);
	if(m_LogoDistance.IsValid())
		pGraphics->UnloadTexture(&m_LogoDistance);
}

bool CQmTitleBadge::RenderDistanceLogo(IGraphics *pGraphics, const CUIRect &Rect, ColorRGBA Color) const
{
	if(!m_LogoDistance.IsValid() || m_LogoGraphicsVersion != pGraphics->GraphicsResourcesResetVersion() ||
		!pGraphics->HasRoundedRectSdf() || !pGraphics->HasRoundedRectSdfTexture())
		return false;
	float X0, Y0, X1, Y1;
	pGraphics->GetScreen(&X0, &Y0, &X1, &Y1);
	if(pGraphics->ScreenWidth() <= 0 || pGraphics->ScreenHeight() <= 0 || X1 <= X0 || Y1 <= Y0)
		return false;

	// 与 generate_title_logo_sdf.cjs 一致：16 单位原图外留 2 单位，编码范围为 [-2, 2]。
	const float Padding = Rect.w * (2.0f / 16.0f);
	const CUIRect Field{Rect.x - Padding, Rect.y - Padding, Rect.w + Padding * 2.0f, Rect.h + Padding * 2.0f};
	IGraphics::SRoundedRectSdfParams Params;
	Params.m_Rect = vec4(Field.x, Field.y, Field.w, Field.h);
	Params.m_FillColor = vec4(Color.r, Color.g, Color.b, Color.a);
	Params.m_Params.y = std::max((X1 - X0) / pGraphics->ScreenWidth(), (Y1 - Y0) / pGraphics->ScreenHeight());
	Params.m_TextureParams0 = vec4(IGraphics::ROUNDED_RECT_SDF_TEXTURE_DISTANCE, 1.0f / Field.w, 1.0f / Field.h, 0.5f);
	Params.m_TextureParams1 = vec4(0.5f, 1.0f, 4.0f / 20.0f, 0.0f);
	pGraphics->TextureSet(m_LogoDistance);
	pGraphics->RenderRoundedRectSdf(Params);
	pGraphics->TextureClear();
	return true;
}

void CQmTitleBadge::RenderLogo(IGraphics *pGraphics, const CUIRect &Rect, ColorRGBA Color) const
{
	if(!RenderDistanceLogo(pGraphics, Rect, Color))
		m_Logo.Render(pGraphics, Rect, Color);
}

void CQmTitleBadge::RenderSurface(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec) const
{
	if(!Appearance.m_BackdropEnabled || Rect.w < Rect.h || Rect.h <= 0.0f || QmTitleOpacity(Appearance, Alpha) <= 0.0f)
		return;
	QmDrawTitleBadgeSurface(pGraphics, Rect, Appearance, Alpha, TimeSec);
	if(Appearance.m_ShowLogo)
	{
		const float Scale = Rect.h / QM_TITLE_BADGE_HEIGHT;
		const CUIRect Logo{Rect.x + 8.2f * Scale, Rect.y + 5.0f * Scale, 14.0f * Scale, 14.0f * Scale};
		RenderLogo(pGraphics, Logo, QmTitleBadgePalette(Appearance, Alpha).m_Accent.WithMultipliedAlpha(0.96f));
	}
}

void CQmTitleBadge::RenderSweepOverlay(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec, uint32_t SweepSeed) const
{
	if(Appearance.m_BackdropEnabled && Rect.w >= Rect.h && Rect.h > 0.0f && QmTitleOpacity(Appearance, Alpha) > 0.0f)
		QmDrawTitleBadgeSweep(pGraphics, Rect, Appearance, Alpha, TimeSec, SweepSeed);
}

void CQmTitleBadge::Render(IGraphics *pGraphics, ITextRender *pTextRender, const SQmTitleBadgePlacement &Placement, float Alpha, vec2 Offset, double TimeSec, double SweepTimeSec) const
{
	if(!Placement.m_TextContainerIndex.Valid())
		return;
	CUIRect Rect = Placement.m_Rect;
	Rect.x += Offset.x;
	Rect.y += Offset.y;
	RenderSurface(pGraphics, Rect, Placement.m_Appearance, Alpha, TimeSec);
	QmRenderTitleText(*pTextRender, Placement.m_TextContainerIndex, Rect, Placement.m_TextVisualBounds, Placement.m_Appearance, Alpha);
	RenderSweepOverlay(pGraphics, Rect, Placement.m_Appearance, Alpha, SweepTimeSec, Placement.m_SweepSeed);
}
