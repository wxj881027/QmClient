/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "animstate.h"
#include "render.h"

#include <engine/shared/config.h>

#include <generated/client_data7.h>

CTeeRenderLayers::SFeet CTeeRenderLayers::ResolveFeet6(const IGraphics *pGraphics, bool WhiteFeet) const
{
	SFeet Feet;
	const bool DrawOutline = Has(TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE | TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE);
	if(!DrawOutline && !Has(TEE_PREVIEW_LAYER_FEET))
		return Feet;

	const auto &Colorable = m_Info.m_ColorableRenderSkin;
	const auto &Skin = m_Info.m_CustomColoredSkin ? Colorable : m_Info.m_OriginalRenderSkin;
	const bool UseColorable = WhiteFeet && !m_Info.m_CustomColoredSkin && CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Colorable.m_Feet);
	Feet.m_White = WhiteFeet && (m_Info.m_CustomColoredSkin || UseColorable);
	if(Has(TEE_PREVIEW_LAYER_FEET))
	{
		if(UseColorable)
			Feet.m_Fill = Colorable.m_Feet;
		else if(CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Skin.m_Feet))
			Feet.m_Fill = Skin.m_Feet;
	}
	if(DrawOutline)
	{
		// 白脚的填充和轮廓可能分别失效，保留原皮肤轮廓的独立回退。
		if(UseColorable && CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Colorable.m_FeetOutline))
			Feet.m_Outline = Colorable.m_FeetOutline;
		else if(CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Skin.m_FeetOutline))
			Feet.m_Outline = Skin.m_FeetOutline;
	}
	return Feet;
}

CTeeRenderLayers::SFeet CTeeRenderLayers::ResolveFeet7(const IGraphics *pGraphics, int SixupIndex, bool WhiteFeet) const
{
	SFeet Feet;
	if(!Has(TEE_PREVIEW_LAYER_FEET | TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE | TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE))
		return Feet;

	const auto &Sixup = m_Info.m_aSixup[SixupIndex];
	constexpr int Part = protocol7::SKINPART_FEET;
	const auto &Colorable = Sixup.m_aColorableTextures[Part];
	const bool UseColorable = WhiteFeet && !Sixup.m_aUseCustomColors[Part] && CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Colorable);
	Feet.m_White = WhiteFeet && (m_Info.m_CustomColoredSkin || Sixup.m_aUseCustomColors[Part] || UseColorable);
	if(UseColorable)
		Feet.m_Fill = Colorable;
	else if(CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Sixup.PartTexture(Part)))
		Feet.m_Fill = Sixup.PartTexture(Part);
	Feet.m_Outline = Feet.m_Fill;
	return Feet;
}

void CTeeRenderLayers::RenderBody7(IGraphics *pGraphics, int SixupIndex, const IGraphics::CQuadItem &Body, float Rotation, float Alpha, bool Outline) const
{
	const auto &Sixup = m_Info.m_aSixup[SixupIndex];
	const auto &BodyTexture = Sixup.PartTexture(protocol7::SKINPART_BODY);
	const IGraphics::CQuadItem Bounds(Body.m_X - Body.m_Width / 2, Body.m_Y - Body.m_Height / 2, Body.m_Width, Body.m_Height);
	const auto Begin = [&](IGraphics::CTextureHandle Texture) {
		pGraphics->TextureSet(Texture);
		pGraphics->QuadsBegin();
		pGraphics->QuadsSetRotation(Rotation);
	};
	const auto Draw = [&](int Sprite) {
		pGraphics->SelectSprite7(Sprite);
		pGraphics->QuadsDrawTL(&Bounds, 1);
	};

	Begin(BodyTexture);
	if(Outline)
	{
		pGraphics->SetColor(OutlineColor(ColorRGBA(1.0f, 1.0f, 1.0f), Alpha));
		Draw(client_data7::SPRITE_TEE_BODY_OUTLINE);
		pGraphics->QuadsEnd();
		return;
	}

	pGraphics->SetColor(Sixup.m_aColors[protocol7::SKINPART_BODY].WithAlpha(Alpha));
	Draw(client_data7::SPRITE_TEE_BODY);

	// 花纹夹在身体与阴影之间，只有实际绘制花纹时才需切换批次。
	const auto &MarkingTexture = Sixup.PartTexture(protocol7::SKINPART_MARKING);
	if(CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, MarkingTexture))
	{
		pGraphics->QuadsEnd();
		Begin(MarkingTexture);
		const ColorRGBA Color = Sixup.m_aColors[protocol7::SKINPART_MARKING];
		pGraphics->SetColor(ColorRGBA(Color.r * Color.a, Color.g * Color.a, Color.b * Color.a, Color.a * Alpha));
		Draw(client_data7::SPRITE_TEE_MARKING);
		pGraphics->QuadsEnd();
		Begin(BodyTexture);
	}
	pGraphics->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
	Draw(client_data7::SPRITE_TEE_BODY_SHADOW);
	Draw(client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
	pGraphics->QuadsEnd();
}

void CRenderTools::GetRenderTeeAnimScaleAndBaseSize(const CTeeRenderInfo *pInfo, float &AnimScale, float &BaseSize)
{
	AnimScale = pInfo->m_Size * 1.0f / 64.0f;
	BaseSize = pInfo->m_Size;
}

void CRenderTools::GetRenderTeeBodyScale(float BaseSize, float &BodyScale)
{
	BodyScale = g_Config.m_ClFatSkins ? BaseSize * 1.3f : BaseSize;
	BodyScale /= 64.0f;
}

void CRenderTools::GetRenderTeeFeetScale(float BaseSize, float &FeetScaleWidth, float &FeetScaleHeight)
{
	FeetScaleWidth = BaseSize / 64.0f;
	FeetScaleHeight = (BaseSize / 2) / 32.0f;
}

void CRenderTools::GetRenderTeeBodySize(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, vec2 &BodyOffset, float &Width, float &Height)
{
	float AnimScale, BaseSize;
	GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);

	float BodyScale;
	GetRenderTeeBodyScale(BaseSize, BodyScale);

	Width = pInfo->m_SkinMetrics.m_Body.WidthNormalized() * 64.0f * BodyScale;
	Height = pInfo->m_SkinMetrics.m_Body.HeightNormalized() * 64.0f * BodyScale;
	BodyOffset.x = pInfo->m_SkinMetrics.m_Body.OffsetXNormalized() * 64.0f * BodyScale;
	BodyOffset.y = pInfo->m_SkinMetrics.m_Body.OffsetYNormalized() * 64.0f * BodyScale;
}

void CRenderTools::GetRenderTeeFeetSize(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, vec2 &FeetOffset, float &Width, float &Height)
{
	float AnimScale, BaseSize;
	GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);

	float FeetScaleWidth, FeetScaleHeight;
	GetRenderTeeFeetScale(BaseSize, FeetScaleWidth, FeetScaleHeight);

	Width = pInfo->m_SkinMetrics.m_Feet.WidthNormalized() * 64.0f * FeetScaleWidth;
	Height = pInfo->m_SkinMetrics.m_Feet.HeightNormalized() * 32.0f * FeetScaleHeight;
	FeetOffset.x = pInfo->m_SkinMetrics.m_Feet.OffsetXNormalized() * 64.0f * FeetScaleWidth;
	FeetOffset.y = pInfo->m_SkinMetrics.m_Feet.OffsetYNormalized() * 32.0f * FeetScaleHeight;
}

void CRenderTools::GetRenderTeeBodyBounds(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, float AnimScale, float &MinX, float &MinY, float &MaxX, float &MaxY)
{
	float BodyScale;
	GetRenderTeeBodyScale(pInfo->m_Size, BodyScale);
	const vec2 BodyPos = vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale;
	vec2 BodyOffset;
	float BodyWidth, BodyHeight;
	GetRenderTeeBodySize(pAnim, pInfo, BodyOffset, BodyWidth, BodyHeight);
	MinX = -32.0f * BodyScale + BodyPos.x + BodyOffset.x;
	MinY = -32.0f * BodyScale + BodyPos.y + BodyOffset.y;
	MaxX = MinX + BodyWidth;
	MaxY = MinY + BodyHeight;
}

void CRenderTools::ExpandRenderTeeFeetBounds(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, float AssumedScale, float AnimScale, float &MinX, float &MaxX, float &MaxY)
{
	vec2 FeetOffset;
	float FeetWidth, FeetHeight;
	GetRenderTeeFeetSize(pAnim, pInfo, FeetOffset, FeetWidth, FeetHeight);
	const vec2 FeetPos[2] = {
		vec2(pAnim->GetFrontFoot()->m_X, pAnim->GetFrontFoot()->m_Y) * AnimScale,
		vec2(pAnim->GetBackFoot()->m_X, pAnim->GetBackFoot()->m_Y) * AnimScale,
	};
	for(const vec2 &FootPos : FeetPos)
	{
		const float FootMinX = -32.0f * AssumedScale + FootPos.x + FeetOffset.x;
		MinX = std::min(MinX, FootMinX);
		MaxX = std::max(MaxX, FootMinX + FeetWidth);
		MaxY = std::max(MaxY, -16.0f * AssumedScale + FootPos.y + FeetOffset.y + FeetHeight);
	}
}
void CRenderTools::GetRenderTeeOffsetToRenderedTee(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, vec2 &TeeOffsetToMid)
{
	if(pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid())
	{
		TeeOffsetToMid = vec2(0.0f, pInfo->m_Size * 0.12f);
		return;
	}

	float AnimScale, BaseSize;
	GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);
	const float AssumedScale = BaseSize / 64.0f;
	float MinX, MinY, MaxX, MaxY;
	GetRenderTeeBodyBounds(pAnim, pInfo, AnimScale, MinX, MinY, MaxX, MaxY);
	ExpandRenderTeeFeetBounds(pAnim, pInfo, AssumedScale, AnimScale, MinX, MaxX, MaxY);
	TeeOffsetToMid.x = 0.0f;
	TeeOffsetToMid.y = -(MinY + (MaxY - MinY) / 2.0f);
}
