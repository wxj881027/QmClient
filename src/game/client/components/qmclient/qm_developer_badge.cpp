#include "qm_developer_badge.h"

#include <engine/shared/config.h>
#include <engine/storage.h>

namespace Badge = ui_token::developer_badge;

void CQmDeveloperBadge::Init(IGraphics *pGraphics)
{
	Shutdown(pGraphics);
	m_Icon.Init(pGraphics);
	m_Lettering.Init(pGraphics);
	m_DistanceGraphicsVersion = pGraphics->GraphicsResourcesResetVersion();
	static const char *s_apPaths[] = {"qmclient/title_badges/developer_wordmark_sdf.png", "qmclient/title_badges/developer_icon_sdf.png"};
	for(size_t i = 0; i < m_aDistanceTextures.size(); ++i)
	{
		CImageInfo Image;
		if(pGraphics->LoadPng(Image, s_apPaths[i], IStorage::TYPE_ALL))
			m_aDistanceTextures[i] = pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, s_apPaths[i]);
	}
}

void CQmDeveloperBadge::Shutdown(IGraphics *pGraphics)
{
	m_Icon.Shutdown(pGraphics);
	m_Lettering.Shutdown(pGraphics);
	for(auto &Texture : m_aDistanceTextures)
		if(Texture.IsValid())
			pGraphics->UnloadTexture(&Texture);
}

bool CQmDeveloperBadge::RenderDistanceFields(IGraphics *pGraphics, const CUIRect &Rect, float IconOffset, float Alpha) const
{
	if(!m_aDistanceTextures[0].IsValid() || !m_aDistanceTextures[1].IsValid() ||
		m_DistanceGraphicsVersion != pGraphics->GraphicsResourcesResetVersion() ||
		!pGraphics->HasRoundedRectSdf() || !pGraphics->HasRoundedRectSdfTexture())
		return false;
	float X0, Y0, X1, Y1;
	pGraphics->GetScreen(&X0, &Y0, &X1, &Y1);
	if(pGraphics->ScreenWidth() <= 0 || pGraphics->ScreenHeight() <= 0 || X1 <= X0 || Y1 <= Y0)
		return false;

	// 与 generate_developer_badge_sdf.cjs 的裁剪窗口、[-2, 2] 编码范围一致。
	const CUIRect aFields[] = {{22.0f, -8.0f, 40.0f, 40.0f}, {2.0f, IconOffset, 24.0f, 24.0f}};
	const ColorRGBA aColors[] = {Badge::WORDMARK.WithAlpha(Alpha), Badge::ICON.WithAlpha(Alpha)};
	const vec2 Scale(Rect.w / Badge::WIDTH, Rect.h / Badge::HEIGHT);
	for(size_t i = 0; i < m_aDistanceTextures.size(); ++i)
	{
		const CUIRect &Design = aFields[i];
		const CUIRect Field{Rect.x + Design.x * Scale.x, Rect.y + Design.y * Scale.y, Design.w * Scale.x, Design.h * Scale.y};
		const ColorRGBA &Color = aColors[i];
		IGraphics::SRoundedRectSdfParams Params;
		Params.m_Rect = vec4(Field.x, Field.y, Field.w, Field.h);
		Params.m_FillColor = vec4(Color.r, Color.g, Color.b, Color.a);
		Params.m_Params.y = std::max((X1 - X0) / pGraphics->ScreenWidth(), (Y1 - Y0) / pGraphics->ScreenHeight());
		Params.m_TextureParams0 = vec4(IGraphics::ROUNDED_RECT_SDF_TEXTURE_DISTANCE, 1.0f / Field.w, 1.0f / Field.h, 0.5f);
		Params.m_TextureParams1 = vec4(0.5f, 1.0f, 4.0f / Design.w, 0.0f);
		pGraphics->TextureSet(m_aDistanceTextures[i]);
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
	const float IconOffset = QmDeveloperBadgeIconOffset(TimeSec, g_Config.m_QmUiMotionLevel);
	if(!RenderDistanceFields(pGraphics, Rect, IconOffset, Alpha))
	{
		const ColorRGBA Tint(1.0f, 1.0f, 1.0f, Alpha);
		CUIRect Icon = Rect;
		Icon.y += IconOffset * Rect.h / Badge::HEIGHT;
		m_Icon.Render(pGraphics, Icon, Tint);
		m_Lettering.Render(pGraphics, Rect, Tint);
	}
	pGraphics->SetColor(1.0f, 1.0f, 1.0f, 1.0f);
}
