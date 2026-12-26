#include "graphics_threaded.h"

#include <engine/graphics.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>

void CGraphics_Threaded::SelectSprite(const CDataSprite *pSprite, int Flags)
{
	const auto Selection = m_SpriteCache.Select(
		{pSprite->m_X, pSprite->m_Y, pSprite->m_W, pSprite->m_H, pSprite->m_pSet->m_Gridx, pSprite->m_pSet->m_Gridy},
		(Flags & SPRITE_FLAG_FLIP_X) != 0, (Flags & SPRITE_FLAG_FLIP_Y) != 0);
	m_SpriteScale = Selection.m_Scale;
	QuadsSetSubset(Selection.m_TopLeft.x, Selection.m_TopLeft.y, Selection.m_BottomRight.x, Selection.m_BottomRight.y);
}

void CGraphics_Threaded::SelectSprite(int Id, int Flags)
{
	dbg_assert(Id >= 0 && Id < g_pData->m_NumSprites, "Id invalid");
	SelectSprite(&g_pData->m_aSprites[Id], Flags);
}

void CGraphics_Threaded::SelectSprite7(int Id, int Flags)
{
	dbg_assert(Id >= 0 && Id < client_data7::g_pData->m_NumSprites, "Id invalid");
	SelectSprite(&client_data7::g_pData->m_aSprites[Id], Flags);
}

void CGraphics_Threaded::GetSpriteScale(const CDataSprite *pSprite, float &ScaleX, float &ScaleY) const
{
	int w = pSprite->m_W;
	int h = pSprite->m_H;
	GetSpriteScaleImpl(w, h, ScaleX, ScaleY);
}

void CGraphics_Threaded::GetSpriteScale(int Id, float &ScaleX, float &ScaleY) const
{
	GetSpriteScale(&g_pData->m_aSprites[Id], ScaleX, ScaleY);
}

void CGraphics_Threaded::GetSpriteScaleImpl(int Width, int Height, float &ScaleX, float &ScaleY) const
{
	const float f = length(vec2(Width, Height));
	ScaleX = Width / f;
	ScaleY = Height / f;
}

void CGraphics_Threaded::DrawSprite(float x, float y, float Size)
{
	IGraphics::CQuadItem QuadItem(x, y, Size * m_SpriteScale.x, Size * m_SpriteScale.y);
	QuadsDraw(&QuadItem, 1);
}

void CGraphics_Threaded::DrawSprite(float x, float y, float ScaledWidth, float ScaledHeight)
{
	IGraphics::CQuadItem QuadItem(x, y, ScaledWidth, ScaledHeight);
	QuadsDraw(&QuadItem, 1);
}

int CGraphics_Threaded::QuadContainerAddSprite(int QuadContainerIndex, float x, float y, float Size)
{
	IGraphics::CQuadItem QuadItem(x, y, Size, Size);
	return QuadContainerAddQuads(QuadContainerIndex, &QuadItem, 1);
}

int CGraphics_Threaded::QuadContainerAddSprite(int QuadContainerIndex, float Size)
{
	IGraphics::CQuadItem QuadItem(-Size / 2.f, -Size / 2.f, Size, Size);
	return QuadContainerAddQuads(QuadContainerIndex, &QuadItem, 1);
}

int CGraphics_Threaded::QuadContainerAddSprite(int QuadContainerIndex, float Width, float Height)
{
	IGraphics::CQuadItem QuadItem(-Width / 2.f, -Height / 2.f, Width, Height);
	return QuadContainerAddQuads(QuadContainerIndex, &QuadItem, 1);
}

int CGraphics_Threaded::QuadContainerAddSprite(int QuadContainerIndex, float X, float Y, float Width, float Height)
{
	IGraphics::CQuadItem QuadItem(X, Y, Width, Height);
	return QuadContainerAddQuads(QuadContainerIndex, &QuadItem, 1);
}
