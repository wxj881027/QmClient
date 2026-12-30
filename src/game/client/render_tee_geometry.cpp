/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "animstate.h"
#include "render.h"

#include <engine/shared/config.h>

#include <algorithm>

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

void CRenderTools::GetRenderTeeBodySize(const CAnimState *pAnim, const STeeDrawInfo &Draw, vec2 &BodyOffset, float &Width, float &Height)
{
	const float BaseSize = Draw.m_Size;

	float BodyScale;
	GetRenderTeeBodyScale(BaseSize, BodyScale);

	Width = Draw.m_Skin.m_SkinMetrics.m_Body.WidthNormalized() * 64.0f * BodyScale;
	Height = Draw.m_Skin.m_SkinMetrics.m_Body.HeightNormalized() * 64.0f * BodyScale;
	BodyOffset.x = Draw.m_Skin.m_SkinMetrics.m_Body.OffsetXNormalized() * 64.0f * BodyScale;
	BodyOffset.y = Draw.m_Skin.m_SkinMetrics.m_Body.OffsetYNormalized() * 64.0f * BodyScale;
}

void CRenderTools::GetRenderTeeFeetSize(const CAnimState *pAnim, const STeeDrawInfo &Draw, vec2 &FeetOffset, float &Width, float &Height)
{
	const float BaseSize = Draw.m_Size;

	float FeetScaleWidth, FeetScaleHeight;
	GetRenderTeeFeetScale(BaseSize, FeetScaleWidth, FeetScaleHeight);

	Width = Draw.m_Skin.m_SkinMetrics.m_Feet.WidthNormalized() * 64.0f * FeetScaleWidth;
	Height = Draw.m_Skin.m_SkinMetrics.m_Feet.HeightNormalized() * 32.0f * FeetScaleHeight;
	FeetOffset.x = Draw.m_Skin.m_SkinMetrics.m_Feet.OffsetXNormalized() * 64.0f * FeetScaleWidth;
	FeetOffset.y = Draw.m_Skin.m_SkinMetrics.m_Feet.OffsetYNormalized() * 32.0f * FeetScaleHeight;
}

float CRenderTools::ClassicTeeCenterOffset(const CAnimState *pAnim, const CSkin::CSkinMetrics &Metrics, float Size)
{
	// 水平居中始终以角色原点为准，只计算身体顶端和身体、两脚的最低点。
	const float AnimScale = Size / 64.0f;
	float BodyScale;
	GetRenderTeeBodyScale(Size, BodyScale);
	const float Top = -32.0f * BodyScale + pAnim->GetBody()->m_Y * AnimScale +
			  Metrics.m_Body.OffsetYNormalized() * 64.0f * BodyScale;
	float Bottom = Top + Metrics.m_Body.HeightNormalized() * 64.0f * BodyScale;
	const float FootScale = (Size / 2) / 32.0f;
	const float FootOffset = Metrics.m_Feet.OffsetYNormalized() * 32.0f * FootScale;
	const float FootHeight = Metrics.m_Feet.HeightNormalized() * 32.0f * FootScale;
	for(const CAnimKeyframe *pFoot : {pAnim->GetFrontFoot(), pAnim->GetBackFoot()})
		Bottom = std::max(Bottom, -16.0f * AnimScale + pFoot->m_Y * AnimScale + FootOffset + FootHeight);
	return -(Top + (Bottom - Top) / 2.0f);
}

void CRenderTools::GetRenderTeeOffsetToRenderedTee(const CAnimState *pAnim, const STeeDrawInfo &Draw, vec2 &TeeOffsetToMid)
{
	if(Draw.m_Skin.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY).IsValid())
	{
		TeeOffsetToMid = vec2(0.0f, Draw.m_Size * 0.12f);
		return;
	}

	TeeOffsetToMid = vec2(0.f, ClassicTeeCenterOffset(pAnim, Draw.m_Skin.m_SkinMetrics, Draw.m_Size));
}
