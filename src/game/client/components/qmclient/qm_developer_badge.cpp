#include "qm_developer_badge.h"

#include "qm_title_badge.h"

#include <engine/shared/config.h>
#include <engine/storage.h>

namespace Badge = ui_token::developer_badge;

void CQmDeveloperBadge::Init(IGraphics *pGraphics, const CQmTitleBadge &TitleBadge)
{
	Shutdown(pGraphics);
	m_Surface.Init(pGraphics);
	m_Lettering.Init(pGraphics);
	m_LetteringGraphicsVersion = pGraphics->GraphicsResourcesResetVersion();
	static const char *s_apPaths[] = {"qmclient/title_badges/developer_wordmark_sdf.png", "qmclient/title_badges/developer_code_sdf.png"};
	for(size_t i = 0; i < m_aLetteringDistance.size(); ++i)
	{
		CImageInfo Image;
		if(pGraphics->LoadPng(Image, s_apPaths[i], IStorage::TYPE_ALL))
			m_aLetteringDistance[i] = pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, s_apPaths[i]);
	}
	m_pTitleBadge = &TitleBadge;
}

void CQmDeveloperBadge::Shutdown(IGraphics *pGraphics)
{
	m_Surface.Shutdown(pGraphics);
	m_Lettering.Shutdown(pGraphics);
	for(auto &Texture : m_aLetteringDistance)
		if(Texture.IsValid())
			pGraphics->UnloadTexture(&Texture);
	m_pTitleBadge = nullptr;
}

bool CQmDeveloperBadge::RenderDistanceLettering(IGraphics *pGraphics, const CUIRect &Rect, float Alpha) const
{
	if(!m_aLetteringDistance[0].IsValid() || !m_aLetteringDistance[1].IsValid() ||
		m_LetteringGraphicsVersion != pGraphics->GraphicsResourcesResetVersion() ||
		!pGraphics->HasRoundedRectSdf() || !pGraphics->HasRoundedRectSdfTexture())
		return false;
	float X0, Y0, X1, Y1;
	pGraphics->GetScreen(&X0, &Y0, &X1, &Y1);
	if(pGraphics->ScreenWidth() <= 0 || pGraphics->ScreenHeight() <= 0 || X1 <= X0 || Y1 <= Y0)
		return false;

	// 与 generate_developer_badge_sdf.cjs 的裁剪窗口、[-2, 2] 编码范围一致。
	static const CUIRect s_aFields[] = {{34.0f, -4.0f, 32.0f, 32.0f}, {65.0f, 2.0f, 20.0f, 20.0f}};
	const ColorRGBA aColors[] = {Badge::WORDMARK.WithAlpha(Alpha), Badge::CODE.WithAlpha(Alpha)};
	const vec2 Scale(Rect.w / QM_DEVELOPER_BADGE_WIDTH, Rect.h / QM_DEVELOPER_BADGE_HEIGHT);
	for(size_t i = 0; i < m_aLetteringDistance.size(); ++i)
	{
		const CUIRect &Design = s_aFields[i];
		const CUIRect Field{Rect.x + Design.x * Scale.x, Rect.y + Design.y * Scale.y, Design.w * Scale.x, Design.h * Scale.y};
		const ColorRGBA &Color = aColors[i];
		IGraphics::SRoundedRectSdfParams Params;
		Params.m_Rect = vec4(Field.x, Field.y, Field.w, Field.h);
		Params.m_FillColor = vec4(Color.r, Color.g, Color.b, Color.a);
		Params.m_Params.y = std::max((X1 - X0) / pGraphics->ScreenWidth(), (Y1 - Y0) / pGraphics->ScreenHeight());
		Params.m_TextureParams0 = vec4(IGraphics::ROUNDED_RECT_SDF_TEXTURE_DISTANCE, 1.0f / Field.w, 1.0f / Field.h, 0.5f);
		Params.m_TextureParams1 = vec4(0.5f, 1.0f, 4.0f / Design.w, 0.0f);
		pGraphics->TextureSet(m_aLetteringDistance[i]);
		pGraphics->RenderRoundedRectSdf(Params);
	}
	pGraphics->TextureClear();
	return true;
}

void CQmDeveloperBadge::Render(IGraphics *pGraphics, const CUIRect &Rect, float Alpha, double TimeSec) const
{
	if(!Available() || Rect.w <= 0.0f || Rect.h <= 0.0f || Alpha <= 0.0f)
		return;
	Alpha = std::clamp(Alpha, 0.0f, 1.0f);
	QmDrawBadgeCapsuleGeometry(pGraphics, Rect, Badge::BACKGROUND.WithAlpha(Alpha), Badge::BORDER.WithAlpha(Alpha));
	m_Surface.Render(pGraphics, Rect, ColorRGBA(1, 1, 1, Alpha));
	if(!RenderDistanceLettering(pGraphics, Rect, Alpha))
		m_Lettering.Render(pGraphics, Rect, ColorRGBA(1, 1, 1, Alpha));
	m_pTitleBadge->RenderLogo(pGraphics, QmDeveloperBadgeLogoRect(Rect), Badge::LOGO.WithAlpha(Alpha));
	const auto Motion = QmSampleDeveloperBadgeMotion(TimeSec, g_Config.m_QmUiMotionLevel);
	if(Motion.m_Alpha > 0.0f)
	{
		const vec2 Scale(Rect.w / QM_DEVELOPER_BADGE_WIDTH, Rect.h / QM_DEVELOPER_BADGE_HEIGHT);
		const vec2 Center = vec2(Rect.x, Rect.y) + Motion.m_Center * Scale;
		const vec2 Along = vec2(-5.0f / 22.0f, 1.0f) * Badge::GLINT_HEIGHT * Scale;
		const vec2 Across = vec2(1.0f, 5.0f / 22.0f) * Badge::GLINT_WIDTH * Scale;
		const vec2 Core = Across * 0.26f;
		const vec2 Middle = Along * 0.17f;
		IGraphics::CFreeformItem aGlint[] = {
			{Center - Along, Center - Along, Center - Core - Middle, Center + Core - Middle},
			{Center - Core - Middle, Center + Core - Middle, Center - Across, Center + Across},
			{Center - Across, Center + Across, Center - Core + Middle, Center + Core + Middle},
			{Center - Core + Middle, Center + Core + Middle, Center + Along, Center + Along},
		};
		pGraphics->TextureClear();
		pGraphics->QuadsBegin();
		pGraphics->SetColor(Badge::GLINT.WithAlpha(Alpha * Motion.m_Alpha));
		pGraphics->QuadsDrawFreeform(aGlint, std::size(aGlint));
		pGraphics->QuadsEnd();
	}
	pGraphics->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}
