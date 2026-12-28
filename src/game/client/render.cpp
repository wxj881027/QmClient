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

static ColorRGBA TeeOutlineRenderColor(const CTeeRenderInfo *pInfo, ColorRGBA DefaultColor, float Alpha)
{
	if(pInfo->m_TeeRenderFlags & TEE_CUSTOM_OUTLINE_COLOR)
		return pInfo->m_OutlineColor.WithAlpha(Alpha);
	return DefaultColor.WithAlpha(Alpha);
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
	if(GameClient() && qm_glint::Style(g_Config, qm_glint::CURSOR).Active())
	{
		const vec2 Extent(Size, Size);
		GameClient()->m_Glint.Pointer(*Graphics(), qm_glint::CURSOR, 0, g_pData->m_aImages[IMAGE_CURSOR].m_Id,
			{Center + Extent * 0.5f, Extent, 0, Alpha}, GameClient()->Client()->GlobalTime());
	}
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
	CTeeRenderInfo Info = *pInfo;
	Info.m_TeeRenderFlags = (Info.m_TeeRenderFlags & ~TEE_PREVIEW_LAYER_ALL) | TeeRenderFlags;
	RenderTee(pAnim, &Info, Emote, Dir, Pos, Alpha);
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
	// 句柄失效时必须当成不可绘制：否则会把 Tee 画成没有贴图的实心块。
	const bool SixupBodyValid = IsDrawableTextureAlive(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY));
	const bool SixBodyValid = IsDrawableTextureAlive(Graphics(), pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin.m_Body : pInfo->m_OriginalRenderSkin.m_Body);
	if(SixupBodyValid)
		RenderTee7(pAnim, pInfo, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
	else if(SixBodyValid)
		RenderTee6(pAnim, pInfo, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);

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
	const bool SixBodyValid = IsDrawableTextureAlive(Graphics(), pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin.m_Body : pInfo->m_OriginalRenderSkin.m_Body);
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
	else if(SixBodyValid)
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

void CRenderTools::RenderTee7(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	vec2 Direction = Dir;
	vec2 Position = Pos;
	const bool IsBot = IsDrawableTextureAlive(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].m_BotTexture);

	if(pInfo->m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const auto &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
		const float OutlineAnimScale = pInfo->m_Size / 64.0f;
		const ColorRGBA OutlineColor = pInfo->m_QmSkinOutlineColor.WithAlpha(pInfo->m_QmSkinOutlineColor.a * Alpha);
		if(HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			for(int Part : {protocol7::SKINPART_DECORATION, protocol7::SKINPART_BODY})
			{
				if(Sixup.m_apQmSkinOutlines[Part])
					Sixup.m_apQmSkinOutlines[Part]->Render(Graphics(), Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * OutlineAnimScale,
						BodyScale * pInfo->m_Size, pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle, OutlineColor, pInfo->m_QmSkinOutlineWidth);
			}
		}
		if(Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET])
		{
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(pInfo->m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET]->Render(Graphics(), Pos + vec2(pFoot->m_X, pFoot->m_Y) * OutlineAnimScale,
					FeetScale * (pInfo->m_Size / 2.1f), pFoot->m_Angle * pi * 2 + FeetAngle, OutlineColor, pInfo->m_QmSkinOutlineWidth);
			}
		}
	}

	// first pass we draw the outline
	// second pass we draw the filling
	for(int Pass = 0; Pass < 2; Pass++)
	{
		bool OutLine = Pass == 0;
		if(OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_OUTLINE))
			continue;

		for(int Filling = 0; Filling < 2; Filling++)
		{
			float AnimScale = pInfo->m_Size * 1.0f / 64.0f;
			float BaseSize = pInfo->m_Size;
			if(Filling == 1)
			{
				vec2 BodyPos = Position + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale;
				IGraphics::CQuadItem BodyItem(BodyPos.x, BodyPos.y, BaseSize * BodyScale.x, BaseSize * BodyScale.y);
				IGraphics::CQuadItem Item;
				const bool DrawBody = HasTeePreviewLayer(pInfo->m_TeeRenderFlags, OutLine ? TEE_PREVIEW_LAYER_BODY_OUTLINE : TEE_PREVIEW_LAYER_BODY);
				const bool DrawEyes = !OutLine && HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_EYES);

				if(DrawBody && IsBot && !OutLine)
				{
					IGraphics::CQuadItem BotItem(BodyPos.x + (2.f / 3.f) * AnimScale, BodyPos.y + (-16 + 2.f / 3.f) * AnimScale, BaseSize * BodyScale.x, BaseSize * BodyScale.y); // x+0.66, y+0.66 to correct some rendering bug

					// draw bot visuals (background)
					Graphics()->TextureSet(pInfo->m_aSixup[g_Config.m_ClDummy].m_BotTexture);
					Graphics()->QuadsBegin();
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_BACKGROUND);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();

					// draw bot visuals (foreground)
					Graphics()->TextureSet(pInfo->m_aSixup[g_Config.m_ClDummy].m_BotTexture);
					Graphics()->QuadsBegin();
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_FOREGROUND);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_BotColor.WithAlpha(Alpha));
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BOT_GLOW);
					Item = BotItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				// draw decoration
				const IGraphics::CTextureHandle &DecorationTexture = pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_DECORATION);
				if(DrawBody && IsDrawableTextureAlive(Graphics(), DecorationTexture))
				{
					Graphics()->TextureSet(DecorationTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					const ColorRGBA DecorationColor = pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_DECORATION];
					Graphics()->SetColor(OutLine ? TeeOutlineRenderColor(pInfo, DecorationColor, Alpha) : DecorationColor.WithAlpha(Alpha));
					Graphics()->SelectSprite7(OutLine ? client_data7::SPRITE_TEE_DECORATION_OUTLINE : client_data7::SPRITE_TEE_DECORATION);
					Item = BodyItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				// draw body (behind marking)
				const IGraphics::CTextureHandle &BodyTexture = pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY);
				if(DrawBody)
				{
					Graphics()->TextureSet(BodyTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					if(OutLine)
					{
						Graphics()->SetColor(TeeOutlineRenderColor(pInfo, ColorRGBA(1.0f, 1.0f, 1.0f), Alpha));
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BODY_OUTLINE);
					}
					else
					{
						Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_BODY].WithAlpha(Alpha));
						Graphics()->SelectSprite7(client_data7::SPRITE_TEE_BODY);
					}
					Item = BodyItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				// draw marking
				const IGraphics::CTextureHandle &MarkingTexture = pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_MARKING);
				if(DrawBody && IsDrawableTextureAlive(Graphics(), MarkingTexture) && !OutLine)
				{
					Graphics()->TextureSet(MarkingTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					ColorRGBA MarkingColor = pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_MARKING];
					Graphics()->SetColor(MarkingColor.r * MarkingColor.a, MarkingColor.g * MarkingColor.a, MarkingColor.b * MarkingColor.a, MarkingColor.a * Alpha);
					Graphics()->SelectSprite7(client_data7::SPRITE_TEE_MARKING);
					Item = BodyItem;
					Graphics()->QuadsDraw(&Item, 1);
					Graphics()->QuadsEnd();
				}

				// draw body (in front of marking)
				if(DrawBody && !OutLine)
				{
					Graphics()->TextureSet(BodyTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					for(int t = 0; t < 2; t++)
					{
						Graphics()->SelectSprite7(t == 0 ? client_data7::SPRITE_TEE_BODY_SHADOW : client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE);
						Item = BodyItem;
						Graphics()->QuadsDraw(&Item, 1);
					}
					Graphics()->QuadsEnd();
				}

				// draw eyes
				const IGraphics::CTextureHandle &EyesTexture = pInfo->m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_EYES);
				if(DrawEyes && IsDrawableTextureAlive(Graphics(), EyesTexture))
				{
					Graphics()->TextureSet(EyesTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					if(IsBot)
					{
						Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_BotColor.WithAlpha(Alpha));
						Emote = EMOTE_SURPRISE;
					}
					else
					{
						Graphics()->SetColor(pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_EYES].WithAlpha(Alpha));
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
					vec2 Offset = vec2(Direction.x * 0.125f, -0.05f + Direction.y * 0.10f) * BaseSize;
					IGraphics::CQuadItem QuadItem(BodyPos.x + Offset.x, BodyPos.y + Offset.y, EyeScale, h);
					Graphics()->QuadsDraw(&QuadItem, 1);
					Graphics()->QuadsEnd();
				}

				// draw xmas hat
				if(DrawBody && !OutLine && IsDrawableTextureAlive(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].m_HatTexture))
				{
					Graphics()->TextureSet(pInfo->m_aSixup[g_Config.m_ClDummy].m_HatTexture);
					Graphics()->QuadsBegin();
					Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
					Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
					int Flag = Direction.x < 0.0f ? IGraphics::SPRITE_FLAG_FLIP_X : 0;
					switch(pInfo->m_aSixup[g_Config.m_ClDummy].m_HatSpriteIndex)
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
			if((OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, FootOutlineLayer)) ||
				(!OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, FootLayer)))
				continue;
			const CTeeRenderInfo::CSixup &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
			const IGraphics::CTextureHandle &FeetTexture = (g_Config.m_QmWhiteFeet && !Sixup.m_aUseCustomColors[protocol7::SKINPART_FEET] &&
									       IsDrawableTextureAlive(Graphics(), Sixup.m_aColorableTextures[protocol7::SKINPART_FEET])) ?
									       Sixup.m_aColorableTextures[protocol7::SKINPART_FEET] :
									       Sixup.PartTexture(protocol7::SKINPART_FEET);
			if(!IsDrawableTextureAlive(Graphics(), FeetTexture))
				continue;
			Graphics()->TextureSet(FeetTexture);
			Graphics()->QuadsBegin();
			const CAnimKeyframe *pFoot = Filling ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();

			float w = (BaseSize / 2.1f) * FeetScale.x;
			float h = (BaseSize / 2.1f) * FeetScale.y;

			Graphics()->QuadsSetRotation(pFoot->m_Angle * pi * 2 + FeetAngle);

			if(OutLine)
			{
				Graphics()->SetColor(TeeOutlineRenderColor(pInfo, ColorRGBA(1.0f, 1.0f, 1.0f), Alpha));
				Graphics()->SelectSprite7(client_data7::SPRITE_TEE_FOOT_OUTLINE);
			}
			else
			{
				bool Indicate = !pInfo->m_GotAirJump && g_Config.m_ClAirjumpindicator;
				float ColorScale = 1.0f;
				if(Indicate)
					ColorScale = 0.5f;
				const bool WhiteFeet = g_Config.m_QmWhiteFeet && (pInfo->m_CustomColoredSkin || Sixup.m_aUseCustomColors[protocol7::SKINPART_FEET] ||
											 IsDrawableTextureAlive(Graphics(), Sixup.m_aColorableTextures[protocol7::SKINPART_FEET]));
				if(WhiteFeet)
					Graphics()->SetColor(ColorScale, ColorScale, ColorScale, Alpha);
				else
					Graphics()->SetColor(
						pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_FEET].r * ColorScale,
						pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_FEET].g * ColorScale,
						pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_FEET].b * ColorScale,
						pInfo->m_aSixup[g_Config.m_ClDummy].m_aColors[protocol7::SKINPART_FEET].a * Alpha);
				Graphics()->SelectSprite7(client_data7::SPRITE_TEE_FOOT);
			}

			IGraphics::CQuadItem QuadItem(Position.x + pFoot->m_X * AnimScale, Position.y + pFoot->m_Y * AnimScale, w, h);
			Graphics()->QuadsDraw(&QuadItem, 1);
			Graphics()->QuadsEnd();
		}
	}
}

void CRenderTools::RenderTee6(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	vec2 Direction = Dir;
	vec2 Position = Pos;

	const float TinyBodyScale = 0.7f;
	const float TinyFeetScale = 0.85f;
	float SizeMultiplier = (g_Config.m_QmTinyTeeSize / 100.0f);
	bool TinyTee = g_Config.m_QmTinyTees;
	if(!m_LocalTeeRender && !g_Config.m_QmTinyTeesOthers)
		TinyTee = false;

	const CSkin::CSkinTextures *pSkinTextures = pInfo->m_CustomColoredSkin ? &pInfo->m_ColorableRenderSkin : &pInfo->m_OriginalRenderSkin;
	// 白脚映射：只要当前皮肤存在可着色的脚部贴图，就允许用白色乘色显示。
	// 不要求整套皮肤已经切到自定义颜色，否则未开自定义色的预览里开关完全看不出变化。
	const bool WhiteFeet = g_Config.m_QmWhiteFeet && (pInfo->m_CustomColoredSkin ||
								 IsDrawableTextureAlive(Graphics(), pInfo->m_ColorableRenderSkin.m_Feet));
	// 描边在贴图之前画：整皮肤描边只有身体与脚两处，与经典皮肤的 Pass/Filling 无关。
	if(pInfo->m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const ColorRGBA Color = pInfo->m_QmSkinOutlineColor.WithAlpha(pInfo->m_QmSkinOutlineColor.a * Alpha);
		const float BodySize = pInfo->m_Size * (TinyTee ? TinyBodyScale * SizeMultiplier : 1.0f);
		float BodyRenderScale;
		GetRenderTeeBodyScale(BodySize, BodyRenderScale);
		if(pInfo->m_OriginalRenderSkin.m_QmBodyOutline && HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
			pInfo->m_OriginalRenderSkin.m_QmBodyOutline->Render(Graphics(), Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * (BodySize / 64.0f),
				BodyScale * (64.0f * BodyRenderScale), pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle, Color, pInfo->m_QmSkinOutlineWidth);
		const auto &pFeetOutline = pInfo->m_OriginalRenderSkin.m_QmFeetOutline;
		if(pFeetOutline)
		{
			const float FeetSize = pInfo->m_Size * (TinyTee ? TinyFeetScale * SizeMultiplier : 1.0f);
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(pInfo->m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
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
		if(OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_OUTLINE))
			continue;

		for(int Filling = 0; Filling < 2; Filling++)
		{
			float AnimScale, BaseSize;
			GetRenderTeeAnimScaleAndBaseSize(pInfo, AnimScale, BaseSize);

			if(TinyTee)
			{
				BaseSize *= TinyBodyScale * SizeMultiplier;
				AnimScale *= TinyBodyScale * SizeMultiplier;
			}

			if(Filling == 1)
			{
				vec2 BodyPos = Position + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale;
				float RenderBodyScale;
				GetRenderTeeBodyScale(BaseSize, RenderBodyScale);
				if(HasTeePreviewLayer(pInfo->m_TeeRenderFlags, OutLine ? TEE_PREVIEW_LAYER_BODY_OUTLINE : TEE_PREVIEW_LAYER_BODY))
				{
					const IGraphics::CTextureHandle &BodyTexture = OutLine == 1 ? pSkinTextures->m_BodyOutline : pSkinTextures->m_Body;
					if(IsDrawableTextureAlive(Graphics(), BodyTexture))
					{
						Graphics()->QuadsSetRotation(pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
						Graphics()->SetColor(OutLine ? TeeOutlineRenderColor(pInfo, pInfo->m_ColorBody, Alpha) : pInfo->m_ColorBody.WithAlpha(Alpha));
						Graphics()->TextureSet(BodyTexture);
						Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, OutLine, BodyPos.x, BodyPos.y, RenderBodyScale * BodyScale.x, RenderBodyScale * BodyScale.y);
					}
				}

				// draw eyes
				if(Pass == 1 && HasTeePreviewLayer(pInfo->m_TeeRenderFlags, TEE_PREVIEW_LAYER_EYES))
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
					float EyeSeparation = (0.075f - 0.010f * absolute(Direction.x)) * BaseSize * BodyScale.x;
					vec2 Offset = vec2(Direction.x * 0.125f * BodyScale.x, (-0.05f + Direction.y * 0.10f) * BodyScale.y) * BaseSize;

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
			if((OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, FootOutlineLayer)) ||
				(!OutLine && !HasTeePreviewLayer(pInfo->m_TeeRenderFlags, FootLayer)))
				continue;

			if(TinyTee)
			{
				BaseSize /= TinyBodyScale * SizeMultiplier;
				AnimScale /= TinyBodyScale * SizeMultiplier;
			}

			// draw feet
			const CAnimKeyframe *pFoot = Filling ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();

			float w = BaseSize * FeetScale.x;
			float h = (BaseSize / 2) * FeetScale.y;

			if(TinyTee)
			{
				w *= TinyFeetScale * SizeMultiplier;
				h *= TinyFeetScale * SizeMultiplier;
			}

			int QuadOffset = 7;
			if(Dir.x < 0 && pInfo->m_FeetFlipped)
			{
				QuadOffset += 2;
			}

			Graphics()->QuadsSetRotation(pFoot->m_Angle * pi * 2 + FeetAngle);

			bool Indicate = !pInfo->m_GotAirJump && g_Config.m_ClAirjumpindicator;
			float ColorScale = 1.0f;

			if(!OutLine)
			{
				++QuadOffset;
				if(Indicate)
					ColorScale = 0.5f;
			}

			// 白脚映射：保留当前皮肤自己的脚部色度贴图，只把乘色改成白色。
			// 这样形状、锚点和脚部裁剪都与皮肤本身一致，不再借用 x_ninja 的脚部贴图。
			const ColorRGBA FeetTint = WhiteFeet ? ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f) : pInfo->m_ColorFeet;
			Graphics()->SetColor(OutLine ?
						     TeeOutlineRenderColor(pInfo, FeetTint, Alpha) :
						     (WhiteFeet ? ColorRGBA(ColorScale, ColorScale, ColorScale, Alpha) :
								  ColorRGBA(pInfo->m_ColorFeet.r * ColorScale, pInfo->m_ColorFeet.g * ColorScale, pInfo->m_ColorFeet.b * ColorScale, Alpha)));

			const IGraphics::CTextureHandle *pFeetTexture = OutLine == 1 ? &pSkinTextures->m_FeetOutline : &pSkinTextures->m_Feet;
			if(WhiteFeet && !pInfo->m_CustomColoredSkin)
			{
				const IGraphics::CTextureHandle *pWhiteFeetTexture = OutLine == 1 ? &pInfo->m_ColorableRenderSkin.m_FeetOutline : &pInfo->m_ColorableRenderSkin.m_Feet;
				if(IsDrawableTextureAlive(Graphics(), *pWhiteFeetTexture))
					pFeetTexture = pWhiteFeetTexture;
			}
			if(!IsDrawableTextureAlive(Graphics(), *pFeetTexture))
				continue;
			Graphics()->TextureSet(*pFeetTexture);

			Graphics()->RenderQuadContainerAsSprite(m_TeeQuadContainerIndex, QuadOffset, Position.x + pFoot->m_X * AnimScale, Position.y + pFoot->m_Y * AnimScale, w / 64.f, h / 32.f);
		}
	}
}

ColorRGBA CRenderTools::GetPingTextColor(int Latency)
{
	return color_cast<ColorRGBA>(ColorHSLA((300.0f - std::clamp(Latency, 0, 300)) / 1000.0f, 1.0f, 0.5f));
}
