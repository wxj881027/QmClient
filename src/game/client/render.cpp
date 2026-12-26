/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "render.h"

#include "animstate.h"
#include "components/nameplate_text_effects.h"
#include "components/qmclient/qm_text_effect_render.h"

#include <base/math.h>

#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/shared/config.h>

#include <generated/client_data.h>
#include <generated/client_data7.h>
#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/components/qmclient/qm_skin_outline.h>
#include <game/client/gameclient.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>

CSkinDescriptor::CSkinDescriptor()
{
	Reset();
}

void CSkinDescriptor::Reset()
{
	m_Flags = 0;
	m_aSkinName[0] = '\0';
	for(auto &Sixup : m_aSixup)
	{
		Sixup.Reset();
	}
}

bool CSkinDescriptor::IsValid() const
{
	return (m_Flags & (FLAG_SIX | FLAG_SEVEN)) != 0;
}

bool CSkinDescriptor::operator==(const CSkinDescriptor &Other) const
{
	if(m_Flags != Other.m_Flags)
	{
		return false;
	}

	if(m_Flags & FLAG_SIX)
	{
		if(str_comp(m_aSkinName, Other.m_aSkinName) != 0)
		{
			return false;
		}
	}

	if(m_Flags & FLAG_SEVEN)
	{
		for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
		{
			if(m_aSixup[Dummy] != Other.m_aSixup[Dummy])
			{
				return false;
			}
		}
	}

	return true;
}

void CSkinDescriptor::CSixup::Reset()
{
	for(auto &aSkinPartName : m_aaSkinPartNames)
	{
		aSkinPartName[0] = '\0';
	}
	m_BotDecoration = false;
	m_XmasHat = false;
}

bool CSkinDescriptor::CSixup::operator==(const CSixup &Other) const
{
	for(int Part = 0; Part < protocol7::NUM_SKINPARTS; Part++)
	{
		if(str_comp(m_aaSkinPartNames[Part], Other.m_aaSkinPartNames[Part]) != 0)
		{
			return false;
		}
	}
	return m_BotDecoration == Other.m_BotDecoration &&
	       m_XmasHat == Other.m_XmasHat;
}

void CRenderTools::Init(IGraphics *pGraphics, ITextRender *pTextRender, CGameClient *pGameClient)
{
	m_pGraphics = pGraphics;
	m_pTextRender = pTextRender;
	m_pGameClient = pGameClient;
	m_TeeQuadContainerIndex = Graphics()->CreateQuadContainer(false);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f);

	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f * 0.4f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f * 0.4f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f * 0.4f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f * 0.4f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, 64.f * 0.4f);

	// Feet
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, -32.f, -16.f, 64.f, 32.f);
	Graphics()->QuadsSetSubset(0, 0, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, -32.f, -16.f, 64.f, 32.f);

	// Mirrored Feet
	Graphics()->QuadsSetSubsetFree(1, 0, 0, 0, 0, 1, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, -32.f, -16.f, 64.f, 32.f);
	Graphics()->QuadsSetSubsetFree(1, 0, 0, 0, 0, 1, 1, 1);
	Graphics()->QuadContainerAddSprite(m_TeeQuadContainerIndex, -32.f, -16.f, 64.f, 32.f);

	Graphics()->QuadContainerUpload(m_TeeQuadContainerIndex);
}

void CRenderTools::RenderCursor(vec2 Center, float Size, float Alpha) const
{
#if defined(CONF_PLATFORM_ANDROID)
	// 移动端直接操作触点，不绘制桌面鼠标指针。
	return;
#endif
	Graphics()->WrapClamp();
	Graphics()->TextureSet(g_pData->m_aImages[IMAGE_CURSOR].m_Id);
	Graphics()->QuadsBegin();
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	IGraphics::CQuadItem QuadItem(Center.x, Center.y, Size, Size);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
	Graphics()->WrapNormal();
}

void CRenderTools::RenderResizeCursor(vec2 Center, float Size, float Alpha) const
{
#if defined(CONF_PLATFORM_ANDROID)
	return;
#endif
	// 左右箭头以鼠标位置为中心，热点始终落在所拖动的列边界上。
	const float Scale = Size / 24.0f;
	auto DrawArrow = [&](float Tip, float Shoulder, float HeadHeight, float ShaftHeight) {
		const IGraphics::CQuadItem Shaft(Center.x - Shoulder * Scale, Center.y - ShaftHeight * Scale,
			2.0f * Shoulder * Scale, 2.0f * ShaftHeight * Scale);
		Graphics()->QuadsDrawTL(&Shaft, 1);
		const IGraphics::CFreeformItem aHeads[] = {
			{Center + vec2(-Tip, 0.0f) * Scale, Center + vec2(-Shoulder, -HeadHeight) * Scale,
				Center + vec2(-Shoulder, HeadHeight) * Scale, Center + vec2(-Shoulder, HeadHeight) * Scale},
			{Center + vec2(Shoulder, -HeadHeight) * Scale, Center + vec2(Tip, 0.0f) * Scale,
				Center + vec2(Shoulder, HeadHeight) * Scale, Center + vec2(Shoulder, HeadHeight) * Scale},
		};
		Graphics()->QuadsDrawFreeform(aHeads, 2);
	};

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(0.0f, 0.0f, 0.0f, Alpha);
	DrawArrow(12.0f, 5.0f, 7.0f, 2.0f);
	Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
	DrawArrow(10.0f, 6.0f, 4.0f, 0.75f);
	Graphics()->QuadsEnd();
}

void CRenderTools::RenderIcon(int ImageId, int SpriteId, const CUIRect *pRect, const ColorRGBA *pColor) const
{
	Graphics()->TextureSet(g_pData->m_aImages[ImageId].m_Id);
	Graphics()->QuadsBegin();
	Graphics()->SelectSprite(SpriteId);
	if(pColor)
		Graphics()->SetColor(pColor->r * pColor->a, pColor->g * pColor->a, pColor->b * pColor->a, pColor->a);
	IGraphics::CQuadItem QuadItem(pRect->x, pRect->y, pRect->w, pRect->h);
	Graphics()->QuadsDrawTL(&QuadItem, 1);
	Graphics()->QuadsEnd();
}

void CRenderTools::RenderTextContainerWithEffects(const STextContainerIndex &TextContainerIndex, const SQmTextEffectRenderStyle &Style, float X, float Y) const
{
	QmRenderTextContainerWithEffects(*TextRender(), TextContainerIndex, Style, X, Y);
}

void CRenderTools::RenderTitleContainerWithPolishedEffects(const STextContainerIndex &Index, const SQmTitlePolishStyle &Style, float X, float Y) const
{
	if(!Index.Valid())
		return;
	const float Alpha = std::clamp(Style.m_TextAlpha, 0.0f, 1.0f);
	if(Alpha <= 0.0f)
		return;
	const ColorRGBA EmptyOutline(0.0f, 0.0f, 0.0f, 0.0f);
	const ColorRGBA Base(Style.m_TextColor.r, Style.m_TextColor.g, Style.m_TextColor.b, 1.0f);
	const auto Draw = [&](ColorRGBA Color, float OffsetX, float OffsetY) {
		TextRender()->RenderTextContainer(Index, Color, EmptyOutline, X + OffsetX, Y + OffsetY);
	};
	const float Luminance = std::clamp((Base.r + Base.g + Base.b) / 3.0f, 0.0f, 1.0f);
	if(Style.m_ShadowAlpha > 0.0f)
		Draw(Style.m_ShadowColor.WithAlpha(Style.m_ShadowAlpha * Luminance * Alpha), Style.m_ShadowOffset.x, Style.m_ShadowOffset.y);
	if(Style.m_GlowAlpha > 0.0f && Style.m_GlowRadius > 0.0f)
	{
		static constexpr vec2 s_aDirections[] = {vec2(1.0f, 0.0f), vec2(-1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(0.0f, -1.0f)};
		const ColorRGBA Tinted(Base.r, Base.g, Base.b, Style.m_GlowAlpha * Alpha);
		const float DarkAlpha = Style.m_GlowAlpha * 0.85f * std::clamp(0.5f * (Base.r + Base.g + Base.b), 0.0f, 1.0f) * Alpha;
		for(int Pass = 0; Pass < 2; ++Pass)
		{
			const float Radius = Style.m_GlowRadius * float(Pass + 1) * 0.5f;
			const float Fade = Pass == 0 ? 1.0f : 0.6f;
			for(const vec2 &Direction : s_aDirections)
			{
				Draw(ColorRGBA(0.0f, 0.0f, 0.0f, DarkAlpha * Fade), Direction.x * Radius, Direction.y * Radius);
				Draw(Tinted.WithMultipliedAlpha(Fade), Direction.x * Radius, Direction.y * Radius);
			}
		}
	}
	if(Style.m_HighlightAlpha > 0.0f)
		Draw(ColorRGBA(Base.r + (1.0f - Base.r) * 0.72f, Base.g + (1.0f - Base.g) * 0.72f, Base.b + (1.0f - Base.b) * 0.72f, Style.m_HighlightAlpha * Alpha), 0.0f, -1.0f);
	Draw(ColorRGBA(Base.r, Base.g, Base.b, Alpha), 0.0f, 0.0f);
}

void CRenderTools::RenderTitleContainerWithCalamityEffects(const STextContainerIndex &Index, const SQmTitleEffectStyle &Style, float X, float Y) const
{
	if(!Index.Valid())
		return;
	const ColorRGBA Empty(0.0f, 0.0f, 0.0f, 0.0f);
	if(Style.m_OutlineRadius > 0.0f && Style.m_OutlineColor.a > 0.0f)
	{
		static constexpr vec2 s_aDirections[] = {
			vec2(1.0f, 0.0f), vec2(-1.0f, 0.0f), vec2(0.0f, 1.0f), vec2(0.0f, -1.0f),
			vec2(0.70710677f, 0.70710677f), vec2(-0.70710677f, 0.70710677f),
			vec2(0.70710677f, -0.70710677f), vec2(-0.70710677f, -0.70710677f)};
		for(const vec2 &Direction : s_aDirections)
			TextRender()->RenderTextContainer(Index, Empty, Style.m_OutlineColor, X + Direction.x * Style.m_OutlineRadius, Y + Direction.y * Style.m_OutlineRadius);
	}
	const ColorRGBA BloomColor = QmTitleEffectBloomColor(Style);
	if(Style.m_BloomDraws > 0 && BloomColor.a > 0.0f)
	{
		const float Radius = Style.m_BloomRadius + Style.m_BloomPulse;
		Graphics()->BlendAdditive();
		for(int Pass = 0; Pass < Style.m_BloomDraws; ++Pass)
		{
			const float Angle = 2.0f * pi * float(Pass) / float(Style.m_BloomDraws) + Style.m_BloomRotation;
			TextRender()->RenderTextContainer(Index, BloomColor, Empty, X + std::cos(Angle) * Radius, Y + std::sin(Angle) * Radius);
		}
		Graphics()->BlendNormal();
	}
	TextRender()->RenderTextContainer(Index, Style.m_TextColor, Style.m_OutlineColor, X, Y);
}

void CRenderTools::RenderTee(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, float Alpha) const
{
	RenderTee(pAnim, pInfo, Emote, Dir, Pos, Alpha, vec2(1.0f, 1.0f), vec2(1.0f, 1.0f), 0.0f, 0.0f);
}

void CRenderTools::RenderIdleTeeAtCenter(const CTeeRenderInfo *pInfo, vec2 Center, int Emote, vec2 Dir, float Alpha) const
{
	const CAnimState *pIdleState = CAnimState::GetIdle();
	vec2 OffsetToMid;
	GetRenderTeeOffsetToRenderedTee(pIdleState, pInfo, OffsetToMid);
	RenderTee(pIdleState, pInfo, Emote, Dir, Center + vec2(0.0f, OffsetToMid.y), Alpha);
}

void CRenderTools::RenderTee(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, int TeeRenderFlags, float Alpha) const
{
	RenderTeeLayers(pAnim, CTeeRenderLayers(*pInfo, TeeRenderFlags), Emote, Dir, Pos, Alpha, vec2(1.0f, 1.0f), vec2(1.0f, 1.0f), 0.0f, 0.0f);
}

void CRenderTools::RenderTeeWithSkinChangeTransition(const CAnimState *pAnim, const CTeeRenderInfo *pPreviousInfo, const CTeeRenderInfo *pCurrentInfo, int Emote, vec2 Dir, vec2 Pos, float Progress, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	if(pCurrentInfo == nullptr)
	{
		return;
	}

	Progress = ClampSkinChangeTransitionProgress(Progress);
	if(pPreviousInfo == nullptr || !pPreviousInfo->Valid() || Progress >= 1.0f)
	{
		RenderTee(pAnim, pCurrentInfo, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
		return;
	}

	const SSkinChangeTransitionBlend Blend = ComputeSkinChangeTransitionBlend(Progress, BodyScale, FeetScale, g_Config.m_QmSkinChangeTransitionType, g_Config.m_QmSkinChangeTransitionEasing, g_Config.m_QmSkinChangeTransitionIntensity);
	if(Blend.m_PreviousAlpha > 0.0f)
	{
		RenderTee(pAnim, pPreviousInfo, Emote, Dir, Pos + Blend.m_PreviousPosOffset, Alpha * Blend.m_PreviousAlpha, Blend.m_PreviousBodyScale, Blend.m_PreviousFeetScale, BodyAngle + Blend.m_PreviousAngleOffset, FeetAngle + Blend.m_PreviousAngleOffset);
	}
	if(Blend.m_CurrentAlpha > 0.0f)
	{
		RenderTee(pAnim, pCurrentInfo, Emote, Dir, Pos + Blend.m_CurrentPosOffset, Alpha * Blend.m_CurrentAlpha, Blend.m_CurrentBodyScale, Blend.m_CurrentFeetScale, BodyAngle + Blend.m_CurrentAngleOffset, FeetAngle + Blend.m_CurrentAngleOffset);
	}
}

// 句柄失效（设备重建、槽位释放、皮肤贴图被卸载）后 TextureSet 会把它降级成「无贴图」，
// 画出来就是一块实心色块。渲染工具里所有皮肤纹理绘制前统一走这一层判断。
static bool IsDrawableTextureAlive(IGraphics *pGraphics, const IGraphics::CTextureHandle &Texture)
{
	return CTeeRenderInfo::IsLiveDrawableTexture(pGraphics, Texture);
}

bool CTeeRenderInfo::HasStaleTexture(const IGraphics *pGraphics) const
{
	if(pGraphics == nullptr)
	{
		return false;
	}
	// 只关心「看起来可绘制」的句柄：本来就不合法的句柄绘制期会直接跳过，不会画出白块。
	const auto IsStale = [pGraphics](const IGraphics::CTextureHandle &Texture) {
		return IsDrawableTexture(Texture) && !pGraphics->IsTextureHandleAllocated(Texture);
	};
	const auto HasStaleSkinTextures = [&IsStale](const CSkin::CSkinTextures &Textures) {
		if(IsStale(Textures.m_Body) || IsStale(Textures.m_BodyOutline) || IsStale(Textures.m_Feet) || IsStale(Textures.m_FeetOutline) ||
			IsStale(Textures.m_Hands) || IsStale(Textures.m_HandsOutline))
		{
			return true;
		}
		for(const IGraphics::CTextureHandle &Eye : Textures.m_aEyes)
		{
			if(IsStale(Eye))
			{
				return true;
			}
		}
		return false;
	};
	if(HasStaleSkinTextures(m_OriginalRenderSkin) || HasStaleSkinTextures(m_ColorableRenderSkin))
	{
		return true;
	}
	for(const CSixup &Sixup : m_aSixup)
	{
		for(const IGraphics::CTextureHandle &Texture : Sixup.m_aOriginalTextures)
		{
			if(IsStale(Texture))
			{
				return true;
			}
		}
		for(const IGraphics::CTextureHandle &Texture : Sixup.m_aColorableTextures)
		{
			if(IsStale(Texture))
			{
				return true;
			}
		}
		if(IsStale(Sixup.m_HatTexture) || IsStale(Sixup.m_BotTexture))
		{
			return true;
		}
	}
	return false;
}

void CRenderTools::RenderTee(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	RenderTeeLayers(pAnim, CTeeRenderLayers(*pInfo), Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
}

void CRenderTools::RenderTeeLayers(const CAnimState *pAnim, const CTeeRenderLayers &Layers, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const CTeeRenderInfo *pInfo = &Layers.m_Info;
	// 身体句柄失效时回退到另一套仍可绘制的皮肤。
	if(IsDrawableTextureAlive(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY)))
		RenderTee7(pAnim, Layers, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
	else if(IsDrawableTextureAlive(Graphics(), pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin.m_Body : pInfo->m_OriginalRenderSkin.m_Body))
		RenderTee6(pAnim, Layers, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);

	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0);
}

void CRenderTools::RenderTeeGlow(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, vec2 Dir, vec2 Pos, ColorRGBA GlowColor, int GlowRadius, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	if(pAnim == nullptr || pInfo == nullptr || GlowRadius <= 0)
		return;
	const float FinalAlpha = std::isfinite(Alpha) && std::isfinite(GlowColor.a) ? std::clamp(GlowColor.a * Alpha, 0.0f, 1.0f) : 0.0f;
	if(FinalAlpha <= 0.0f)
		return;

	const ColorRGBA Color = GlowColor.WithAlpha(FinalAlpha);
	// 使用皮肤纯白距离场光晕遮罩（CQmSkinOutline::RenderGlow），避免经典黑描边贴图乘色变黑。
	const auto &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
	const bool SixupBodyValid = IsDrawableTextureAlive(Graphics(), Sixup.PartTexture(protocol7::SKINPART_BODY));
	if(SixupBodyValid)
	{
		const float AnimScale = pInfo->m_Size / 64.0f;
		if(Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET])
		{
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(pInfo->m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET]->RenderGlow(Graphics(), Pos + vec2(pFoot->m_X, pFoot->m_Y) * AnimScale,
					FeetScale * (pInfo->m_Size / 2.1f), pFoot->m_Angle * pi * 2 + FeetAngle, Color, GlowRadius);
			}
		}
		if(HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			for(int Part : {protocol7::SKINPART_DECORATION, protocol7::SKINPART_BODY})
			{
				if(Sixup.m_apQmSkinOutlines[Part])
					Sixup.m_apQmSkinOutlines[Part]->RenderGlow(Graphics(), Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale,
						BodyScale * pInfo->m_Size, pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle, Color, GlowRadius);
			}
		}
	}
	else if(IsDrawableTextureAlive(Graphics(), pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin.m_Body : pInfo->m_OriginalRenderSkin.m_Body))
	{
		const float TinyBodyScale = 0.7f;
		const float TinyFeetScale = 0.85f;
		const float SizeMultiplier = g_Config.m_QmTinyTeeSize / 100.0f;
		bool TinyTee = g_Config.m_QmTinyTees != 0;
		if(!m_LocalTeeRender && !g_Config.m_QmTinyTeesOthers)
			TinyTee = false;

		float AnimScale, BaseSize;
		GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);
		const auto &pFeetOutline = pInfo->m_OriginalRenderSkin.m_QmFeetOutline;
		if(pFeetOutline)
		{
			const float FeetWidth = BaseSize * FeetScale.x * (TinyTee ? TinyFeetScale * SizeMultiplier : 1.0f);
			const float FeetHeight = (BaseSize * 0.5f) * FeetScale.y * (TinyTee ? TinyFeetScale * SizeMultiplier : 1.0f);
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(pInfo->m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				pFeetOutline->RenderGlow(Graphics(), Pos + vec2(pFoot->m_X, pFoot->m_Y) * AnimScale,
					vec2(FeetWidth, FeetHeight), pFoot->m_Angle * pi * 2 + FeetAngle, Color, GlowRadius, Dir.x < 0 && pInfo->m_FeetFlipped);
			}
		}
		if(pInfo->m_OriginalRenderSkin.m_QmBodyOutline && HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			const float BodyAnimScale = AnimScale * (TinyTee ? TinyBodyScale * SizeMultiplier : 1.0f);
			const float BodyBaseSize = BaseSize * (TinyTee ? TinyBodyScale * SizeMultiplier : 1.0f);
			float RenderBodyScale;
			GetRenderTeeBodyScale(BodyBaseSize, RenderBodyScale);
			pInfo->m_OriginalRenderSkin.m_QmBodyOutline->RenderGlow(Graphics(), Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * BodyAnimScale,
				BodyScale * (64.0f * RenderBodyScale), pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle, Color, GlowRadius);
		}
	}

	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0);
}

namespace
{
	struct STeeFootPose
	{
		vec2 m_Pos;
		float m_Rotation;

		STeeFootPose(const CAnimKeyframe *pFoot, vec2 Pos, float AnimScale, float FeetAngle) :
			m_Pos(Pos.x + pFoot->m_X * AnimScale, Pos.y + pFoot->m_Y * AnimScale),
			m_Rotation(pFoot->m_Angle * pi * 2 + FeetAngle) {}
	};
}

void CRenderTools::RenderTee7(const CAnimState *pAnim, const CTeeRenderLayers &Layers, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const CTeeRenderInfo *pInfo = &Layers.m_Info;
	const auto &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
	const bool IsBot = IsDrawableTextureAlive(Graphics(), Sixup.m_BotTexture);
	const float BaseSize = pInfo->m_Size;
	const float AnimScale = BaseSize / 64.0f;
	const vec2 BodyPos = Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale;
	const float BodyRotation = pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle;
	const IGraphics::CQuadItem BodyItem(BodyPos.x, BodyPos.y, BaseSize * BodyScale.x, BaseSize * BodyScale.y);
	const auto &DecorationTexture = Sixup.PartTexture(protocol7::SKINPART_DECORATION);
	const bool HasDecoration = Layers.Has(TEE_PREVIEW_LAYER_BODY_OUTLINE | TEE_PREVIEW_LAYER_BODY) && IsDrawableTextureAlive(Graphics(), DecorationTexture);
	const auto Feet = Layers.ResolveFeet7(Graphics(), g_Config.m_ClDummy, g_Config.m_QmWhiteFeet != 0);
	const vec2 FootSize = FeetScale * (BaseSize / 2.1f);
	const STeeFootPose aFeet[] = {
		{pAnim->GetBackFoot(), Pos, AnimScale, FeetAngle},
		{pAnim->GetFrontFoot(), Pos, AnimScale, FeetAngle},
	};
	const float ColorScale = !pInfo->m_GotAirJump && g_Config.m_ClAirjumpindicator ? 0.5f : 1.0f;
	const ColorRGBA Tint = Sixup.m_aColors[protocol7::SKINPART_FEET];
	const ColorRGBA FeetColor = Feet.m_White ? ColorRGBA(ColorScale, ColorScale, ColorScale, Alpha) :
						  ColorRGBA(Tint.r * ColorScale, Tint.g * ColorScale, Tint.b * ColorScale, Tint.a * Alpha);

	if(pInfo->m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const ColorRGBA OutlineColor = pInfo->m_QmSkinOutlineColor.WithAlpha(pInfo->m_QmSkinOutlineColor.a * Alpha);
		if(Layers.Has(TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			for(int Part : {protocol7::SKINPART_DECORATION, protocol7::SKINPART_BODY})
			{
				if(Sixup.m_apQmSkinOutlines[Part])
					Sixup.m_apQmSkinOutlines[Part]->Render(Graphics(), BodyPos,
						BodyScale * pInfo->m_Size, BodyRotation, OutlineColor, pInfo->m_QmSkinOutlineWidth);
			}
		}
		if(Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET])
		{
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!Layers.Has(Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET]->Render(Graphics(), aFeet[Front].m_Pos,
					FootSize, aFeet[Front].m_Rotation, OutlineColor, pInfo->m_QmSkinOutlineWidth);
			}
		}
	}

	// first pass we draw the outline
	// second pass we draw the filling
	for(int Pass = 0; Pass < 2; Pass++)
	{
		bool OutLine = Pass == 0;
		if(OutLine && !Layers.Has(TEE_PREVIEW_LAYER_OUTLINE))
			continue;

		for(int Filling = 0; Filling < 2; Filling++)
		{
			if(Filling == 1)
			{
				IGraphics::CQuadItem Item;
				const bool DrawBody = Layers.Has(OutLine ? TEE_PREVIEW_LAYER_BODY_OUTLINE : TEE_PREVIEW_LAYER_BODY);
				const bool DrawEyes = !OutLine && Layers.Has(TEE_PREVIEW_LAYER_EYES);

				if(DrawBody && IsBot && !OutLine)
				{
					IGraphics::CQuadItem BotItem(BodyPos.x + (2.f / 3.f) * AnimScale, BodyPos.y + (-16 + 2.f / 3.f) * AnimScale, BaseSize * BodyScale.x, BaseSize * BodyScale.y); // x+0.66, y+0.66 to correct some rendering bug

					// 机器人背景、前景与发光共用贴图和旋转。
					Graphics()->TextureSet(Sixup.m_BotTexture);
					Graphics()->QuadsBegin();
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_BACKGROUND);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_FOREGROUND);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->SetColor(Sixup.m_BotColor.WithAlpha(Alpha));
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_GLOW);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				// draw decoration
				if(DrawBody && HasDecoration)
				{
					Graphics()->TextureSet(DecorationTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(BodyRotation);
					const ColorRGBA DecorationColor = Sixup.m_aColors[protocol7::SKINPART_DECORATION];
					Graphics()->SetColor(OutLine ? Layers.OutlineColor(DecorationColor, Alpha) : DecorationColor.WithAlpha(Alpha));
					Graphics()->SelectSprite7(OutLine ? client_data7::SPRITE_TEE_DECORATION_OUTLINE : client_data7::SPRITE_TEE_DECORATION);
					Item = BodyItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				if(DrawBody)
					Layers.RenderBody7(Graphics(), g_Config.m_ClDummy, BodyItem, BodyRotation, Alpha, OutLine);

				// draw eyes
				const IGraphics::CTextureHandle &EyesTexture = Sixup.PartTexture(protocol7::SKINPART_EYES);
				if(DrawEyes && IsDrawableTextureAlive(Graphics(), EyesTexture))
				{
					Graphics()->TextureSet(EyesTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(BodyRotation);
					if(IsBot)
					{
						Graphics()->SetColor(Sixup.m_BotColor.WithAlpha(Alpha));
						Emote = EMOTE_SURPRISE;
					}
					else
					{
						Graphics()->SetColor(Sixup.m_aColors[protocol7::SKINPART_EYES].WithAlpha(Alpha));
					}
					switch(Emote)
					{
					case EMOTE_PAIN:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_EYES_PAIN);
						break;
					case EMOTE_HAPPY:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_EYES_HAPPY);
						break;
					case EMOTE_SURPRISE:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_EYES_SURPRISE);
						break;
					case EMOTE_ANGRY:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_EYES_ANGRY);
						break;
					default:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_EYES_NORMAL);
						break;
					}

					float EyeScale = BaseSize * 0.60f;
					float h = Emote == EMOTE_BLINK ? BaseSize * 0.15f / 2.0f : EyeScale / 2.0f;
					vec2 Offset = vec2(Dir.x * 0.125f, -0.05f + Dir.y * 0.10f) * BaseSize;
					IGraphics::CQuadItem QuadItem(BodyPos.x + Offset.x, BodyPos.y + Offset.y, EyeScale, h);
					Graphics()->QuadsDraw(&QuadItem, 1);
					Graphics()->QuadsEnd();
				}

				// draw xmas hat
				if(DrawBody && !OutLine && IsDrawableTextureAlive(Graphics(), Sixup.m_HatTexture))
				{
					Graphics()->TextureSet(Sixup.m_HatTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(BodyRotation);
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					int Flag = Dir.x < 0.0f ? IGraphics::SPRITE_FLAG_FLIP_X : 0;
					switch(Sixup.m_HatSpriteIndex)
					{
					case 0:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HATS_TOP1, Flag);
						break;
					case 1:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HATS_TOP2, Flag);
						break;
					case 2:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HATS_SIDE1, Flag);
						break;
					case 3:
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_HATS_SIDE2, Flag);
					}
					Item = BodyItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}
			}

			// draw feet
			const int FootLayer = Filling ? TEE_PREVIEW_LAYER_FRONT_FEET : TEE_PREVIEW_LAYER_BACK_FEET;
			const int FootOutlineLayer = Filling ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE;
			if(!Layers.Has(OutLine ? FootOutlineLayer : FootLayer) || !Feet.m_Fill.IsValid())
				continue;

			const auto &Foot = aFeet[Filling];
			Graphics()->TextureSet(Feet.m_Fill);
			Graphics()->QuadsBegin();
			Graphics()->QuadsSetRotation(Foot.m_Rotation);
			Graphics()->SetColor(OutLine ? Layers.OutlineColor(ColorRGBA(1.0f, 1.0f, 1.0f), Alpha) : FeetColor);
			Graphics()->SelectSprite7(OutLine ? client_data7::SPRITE_TEE_FOOT_OUTLINE : client_data7::SPRITE_TEE_FOOT);
			IGraphics::CQuadItem QuadItem(Foot.m_Pos, FootSize);
			Graphics()->QuadsDraw(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}
	}
}

void CRenderTools::RenderTee6(const CAnimState *pAnim, const CTeeRenderLayers &Layers, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const CTeeRenderInfo *pInfo = &Layers.m_Info;
	const float TinyBodyScale = 0.7f;
	const float TinyFeetScale = 0.85f;
	const float SizeMultiplier = g_Config.m_QmTinyTeeSize / 100.0f;
	const bool TinyTee = g_Config.m_QmTinyTees && (m_LocalTeeRender || g_Config.m_QmTinyTeesOthers);
	const CSkin::CSkinTextures *pSkinTextures = pInfo->m_CustomColoredSkin ? &pInfo->m_ColorableRenderSkin : &pInfo->m_OriginalRenderSkin;
	const auto Feet = Layers.ResolveFeet6(Graphics(), g_Config.m_QmWhiteFeet != 0);
	float AnimScale, BaseSize;
	GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);
	if(TinyTee)
	{
		BaseSize *= TinyBodyScale * SizeMultiplier;
		AnimScale *= TinyBodyScale * SizeMultiplier;
	}
	float RenderBodyScale;
	GetRenderTeeBodyScale(BaseSize, RenderBodyScale);
	const vec2 BodyPos = Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale;
	const float BodyRotation = pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle;

	// 保留迷你 Tee 先缩放再还原的计算顺序，轮廓和填充共用同一组脚部坐标。
	const float FootBaseSize = TinyTee ? BaseSize / (TinyBodyScale * SizeMultiplier) : BaseSize;
	const float FootAnimScale = TinyTee ? AnimScale / (TinyBodyScale * SizeMultiplier) : AnimScale;
	float Width = FootBaseSize * FeetScale.x;
	float Height = (FootBaseSize / 2) * FeetScale.y;
	if(TinyTee)
	{
		Width *= TinyFeetScale * SizeMultiplier;
		Height *= TinyFeetScale * SizeMultiplier;
	}
	const STeeFootPose aFeet[] = {
		{pAnim->GetBackFoot(), Pos, FootAnimScale, FeetAngle},
		{pAnim->GetFrontFoot(), Pos, FootAnimScale, FeetAngle},
	};
	const int FeetOffset = Dir.x < 0 && pInfo->m_FeetFlipped ? 9 : 7;
	const float ColorScale = !pInfo->m_GotAirJump && g_Config.m_ClAirjumpindicator ? 0.5f : 1.0f;
	const ColorRGBA Tint = Feet.m_White ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : pInfo->m_ColorFeet;
	const ColorRGBA OutlineColor = Layers.OutlineColor(Tint, Alpha);
	const ColorRGBA FeetColor(Tint.r * ColorScale, Tint.g * ColorScale, Tint.b * ColorScale, Alpha);

	// 描边在贴图之前画：整皮肤描边只有身体与脚两处，与经典皮肤的 Pass/Filling 无关。
	if(pInfo->m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const ColorRGBA Color = pInfo->m_QmSkinOutlineColor.WithAlpha(pInfo->m_QmSkinOutlineColor.a * Alpha);
		if(pInfo->m_OriginalRenderSkin.m_QmBodyOutline && Layers.Has(TEE_PREVIEW_LAYER_BODY_OUTLINE))
			pInfo->m_OriginalRenderSkin.m_QmBodyOutline->Render(Graphics(), Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * (BaseSize / 64.0f),
				BodyScale * (64.0f * RenderBodyScale), BodyRotation, Color, pInfo->m_QmSkinOutlineWidth);
		const auto &pFeetOutline = pInfo->m_OriginalRenderSkin.m_QmFeetOutline;
		if(pFeetOutline)
		{
			const float FeetSize = pInfo->m_Size * (TinyTee ? TinyFeetScale * SizeMultiplier : 1.0f);
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!Layers.Has(Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				pFeetOutline->Render(Graphics(), Pos + vec2(pFoot->m_X, pFoot->m_Y) * (pInfo->m_Size / 64.0f),
					vec2(FeetSize * FeetScale.x, FeetSize * 0.5f * FeetScale.y), pFoot->m_Angle * pi * 2 + FeetAngle, Color, pInfo->m_QmSkinOutlineWidth, Dir.x < 0 && pInfo->m_FeetFlipped);
			}
		}
	}
	// first pass we draw the outline
	// second pass we draw the filling
	for(int Pass = 0; Pass < 2; Pass++)
	{
		int OutLine = Pass == 0 ? 1 : 0;
		if(OutLine && !Layers.Has(TEE_PREVIEW_LAYER_OUTLINE))
			continue;

		for(int Filling = 0; Filling < 2; Filling++)
		{
			if(Filling == 1)
			{
				if(Layers.Has(OutLine ? TEE_PREVIEW_LAYER_BODY_OUTLINE : TEE_PREVIEW_LAYER_BODY))
				{
					const IGraphics::CTextureHandle &BodyTexture = OutLine == 1 ? pSkinTextures->m_BodyOutline : pSkinTextures->m_Body;
					if(!OutLine || IsDrawableTextureAlive(Graphics(), BodyTexture))
					{
						Graphics()->QuadsSetRotation(BodyRotation);
						Graphics()->SetColor(OutLine ? Layers.OutlineColor(pInfo->m_ColorBody, Alpha) : pInfo->m_ColorBody.WithAlpha(Alpha));
						Graphics()->TextureSet(BodyTexture);
						Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, OutLine, BodyPos.x, BodyPos.y, RenderBodyScale * BodyScale.x, RenderBodyScale * BodyScale.y);
					}
				}

				// draw eyes
				if(Pass == 1 && Layers.Has(TEE_PREVIEW_LAYER_EYES))
				{
					int QuadOffset = 2;
					int EyeQuadOffset = 0;
					int TeeEye = 0;

					switch(Emote)
					{
					case EMOTE_PAIN:
						EyeQuadOffset = 0;
						TeeEye = SPRITE_TEE_EYE_PAIN - SPRITE_TEE_EYE_NORMAL;
						break;
					case EMOTE_HAPPY:
						EyeQuadOffset = 1;
						TeeEye = SPRITE_TEE_EYE_HAPPY - SPRITE_TEE_EYE_NORMAL;
						break;
					case EMOTE_SURPRISE:
						EyeQuadOffset = 2;
						TeeEye = SPRITE_TEE_EYE_SURPRISE - SPRITE_TEE_EYE_NORMAL;
						break;
					case EMOTE_ANGRY:
						EyeQuadOffset = 3;
						TeeEye = SPRITE_TEE_EYE_ANGRY - SPRITE_TEE_EYE_NORMAL;
						break;
					default:
						EyeQuadOffset = 4;
						break;
					}

					float EyeScale = BaseSize * 0.40f * BodyScale.x;
					float h = (Emote == EMOTE_BLINK ? BaseSize * 0.15f : BaseSize * 0.40f) * BodyScale.y;
					float EyeSeparation = (0.075f - 0.010f * absolute(Dir.x)) * BaseSize * BodyScale.x;
					vec2 Offset = vec2(Dir.x * 0.125f * BodyScale.x, (-0.05f + Dir.y * 0.10f) * BodyScale.y) * BaseSize;

					const IGraphics::CTextureHandle &EyesTexture = pSkinTextures->m_aEyes[TeeEye];
					if(IsDrawableTextureAlive(Graphics(), EyesTexture))
					{
						Graphics()->TextureSet(EyesTexture);
						Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, QuadOffset + EyeQuadOffset, BodyPos.x - EyeSeparation + Offset.x, BodyPos.y + Offset.y, EyeScale / (64.f * 0.4f), h / (64.f * 0.4f));
						Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, QuadOffset + EyeQuadOffset, BodyPos.x + EyeSeparation + Offset.x, BodyPos.y + Offset.y, -EyeScale / (64.f * 0.4f), h / (64.f * 0.4f));
					}
				}
			}

			const int FootLayer = Filling ? TEE_PREVIEW_LAYER_FRONT_FEET : TEE_PREVIEW_LAYER_BACK_FEET;
			const int FootOutlineLayer = Filling ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE;
			if(!Layers.Has(OutLine ? FootOutlineLayer : FootLayer))
				continue;

			const auto &Foot = aFeet[Filling];
			Graphics()->QuadsSetRotation(Foot.m_Rotation);
			Graphics()->SetColor(OutLine ? OutlineColor : FeetColor);
			const auto &Texture = OutLine ? Feet.m_Outline : Feet.m_Fill;
			if(!Texture.IsValid())
				continue;
			Graphics()->TextureSet(Texture);
			Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, FeetOffset + Pass, Foot.m_Pos.x, Foot.m_Pos.y, Width / 64.f, Height / 32.f);
		}
	}
}

ColorRGBA CRenderTools::GetPingTextColor(int Latency)
{
	return color_cast<ColorRGBA>(ColorHSLA((300.0f - std::clamp(Latency, 0, 300)) / 1000.0f, 1.0f, 0.5f));
}
