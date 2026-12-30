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
#include <optional>

// 材质仅在本次同步提交期间借用贴图、轮廓和颜色，命令流只保存纹理句柄和最终参数。
struct CRenderTools::SClassicMaterial
{
	const CSkin::CSkinTextures &m_Original;
	const CSkin::CSkinTextures &m_Colorable;
	const ColorRGBA &m_Body;
	const ColorRGBA &m_Feet;
	const ColorRGBA &m_Outline;
	bool m_CustomColors;
};

static ColorRGBA TeeOutlineRenderColor(const STeeDrawParams &Draw, const ColorRGBA &Outline, ColorRGBA DefaultColor, float Alpha)
{
	if(Draw.m_TeeRenderFlags & TEE_CUSTOM_OUTLINE_COLOR)
		return Outline.WithAlpha(Alpha);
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

void CRenderTools::RenderIdleClassicTeeAtCenter(const CSkin &Skin, float Size, bool CustomColors, int BodyColor, int FeetColor, vec2 Center, int Emote) const
{
	const CAnimState *pIdle = CAnimState::GetIdle();
	Center.y += ClassicTeeCenterOffset(pIdle, Skin.m_Metrics, Size);
	const ColorRGBA Body = CTeeRenderInfo::ClassicTint(CustomColors, BodyColor);
	const ColorRGBA Feet = CTeeRenderInfo::ClassicTint(CustomColors, FeetColor);
	const ColorRGBA Outline(1.f, 1.f, 1.f, 1.f);
	STeeDrawParams Draw;
	Draw.m_Size = Size;
	RenderTee6(pIdle, Draw, {Skin.m_OriginalSkin, Skin.m_ColorableSkin, Body, Feet, Outline, CustomColors}, Emote, vec2(1.f, 0.f), Center);
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0);
}

void CRenderTools::RenderIdleTeeAtCenter(const STeeDrawInfo &Draw, vec2 Center, int Emote, vec2 Dir, float Alpha) const
{
	const CAnimState *pIdleState = CAnimState::GetIdle();
	vec2 OffsetToMid;
	GetRenderTeeOffsetToRenderedTee(pIdleState, Draw, OffsetToMid);
	RenderTee(pIdleState, Draw, Emote, Dir, Center + vec2(0.0f, OffsetToMid.y), Alpha);
}

void CRenderTools::RenderTee(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, int Emote, vec2 Dir, vec2 Pos, int TeeRenderFlags, float Alpha) const
{
	STeeDrawInfo Info(*pInfo);
	Info.m_TeeRenderFlags = (Info.m_TeeRenderFlags & ~TEE_PREVIEW_LAYER_ALL) | TeeRenderFlags;
	RenderTee(pAnim, Info, Emote, Dir, Pos, Alpha, vec2(1.f, 1.f), vec2(1.f, 1.f), 0.f, 0.f);
}

void CRenderTools::RenderTeeWithSkinChangeTransition(const CAnimState *pAnim, const CTeeRenderInfo *pPreviousInfo, const CTeeRenderInfo *pCurrentInfo, int Emote, vec2 Dir, vec2 Pos, float Progress, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	if(!pCurrentInfo)
		return;
	std::optional<STeeDrawInfo> Previous;
	if(pPreviousInfo)
		Previous.emplace(*pPreviousInfo);
	RenderTeeWithSkinChangeTransition(pAnim, Previous ? &*Previous : nullptr, STeeDrawInfo(*pCurrentInfo), Emote, Dir, Pos, Progress, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
}

void CRenderTools::RenderTeeWithSkinChangeTransition(const CAnimState *pAnim, const STeeDrawInfo *pPrevious, const STeeDrawInfo &Current, int Emote, vec2 Dir, vec2 Pos, float Progress, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	Progress = ClampSkinChangeTransitionProgress(Progress);
	if(pPrevious == nullptr || !pPrevious->m_Skin.Valid() || Progress >= 1.0f)
	{
		RenderTee(pAnim, Current, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
		return;
	}

	const SSkinChangeTransitionBlend Blend = ComputeSkinChangeTransitionBlend(Progress, BodyScale, FeetScale, g_Config.m_QmSkinChangeTransitionType, g_Config.m_QmSkinChangeTransitionEasing, g_Config.m_QmSkinChangeTransitionIntensity);
	if(Blend.m_PreviousAlpha > 0.0f)
	{
		RenderTee(pAnim, *pPrevious, Emote, Dir, Pos + Blend.m_PreviousPosOffset, Alpha * Blend.m_PreviousAlpha, Blend.m_PreviousBodyScale, Blend.m_PreviousFeetScale, BodyAngle + Blend.m_PreviousAngleOffset, FeetAngle + Blend.m_PreviousAngleOffset);
	}
	if(Blend.m_CurrentAlpha > 0.0f)
	{
		RenderTee(pAnim, Current, Emote, Dir, Pos + Blend.m_CurrentPosOffset, Alpha * Blend.m_CurrentAlpha, Blend.m_CurrentBodyScale, Blend.m_CurrentFeetScale, BodyAngle + Blend.m_CurrentAngleOffset, FeetAngle + Blend.m_CurrentAngleOffset);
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
	RenderTee(pAnim, STeeDrawInfo(*pInfo), Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
}

void CRenderTools::RenderTee(const CAnimState *pAnim, const STeeDrawInfo &Draw, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const auto &Skin = Draw.m_Skin;
	if(IsDrawableTextureAlive(Graphics(), Skin.m_aSixup[g_Config.m_ClDummy].PartTexture(protocol7::SKINPART_BODY)))
		RenderTee7(pAnim, Draw, Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
	else
		RenderTee6(pAnim, Draw, {Skin.m_OriginalRenderSkin, Skin.m_ColorableRenderSkin, Skin.m_ColorBody, Skin.m_ColorFeet, Skin.m_OutlineColor, Skin.m_CustomColoredSkin},
			Emote, Dir, Pos, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);

	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0);
}

void CRenderTools::RenderTeeGlow(const CAnimState *pAnim, const CTeeRenderInfo *pInfo, vec2 Dir, vec2 Pos, ColorRGBA GlowColor, int GlowRadius, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	if(pInfo)
		RenderTeeGlow(pAnim, STeeDrawInfo(*pInfo), Dir, Pos, GlowColor, GlowRadius, Alpha, BodyScale, FeetScale, BodyAngle, FeetAngle);
}

void CRenderTools::RenderTeeGlow(const CAnimState *pAnim, const STeeDrawInfo &Draw, vec2 Dir, vec2 Pos, ColorRGBA GlowColor, int GlowRadius, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const auto *pInfo = &Draw.m_Skin;
	if(pAnim == nullptr || GlowRadius <= 0)
		return;
	const float FinalAlpha = std::isfinite(Alpha) && std::isfinite(GlowColor.a) ? std::clamp(GlowColor.a * Alpha, 0.0f, 1.0f) : 0.0f;
	if(FinalAlpha <= 0.0f)
		return;

	const ColorRGBA Color = GlowColor.WithAlpha(FinalAlpha);
	// 光晕先画双脚再画身体，保留纯白距离场遮罩和每一层的原始透明度。
	CQmSkinOutline::CBatch Glow(Graphics(), CQmSkinOutline::EMask::GLOW, Color, GlowRadius);
	const auto &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
	const bool SixupBodyValid = IsDrawableTextureAlive(Graphics(), Sixup.PartTexture(protocol7::SKINPART_BODY));
	const bool SixBodyValid = !SixupBodyValid && IsDrawableTextureAlive(Graphics(), pInfo->m_CustomColoredSkin ? pInfo->m_ColorableRenderSkin.m_Body : pInfo->m_OriginalRenderSkin.m_Body);
	if(SixupBodyValid)
	{
		const float AnimScale = Draw.m_Size / 64.0f;
		if(Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET])
		{
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(Draw.m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Glow.Add(*Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET], Pos + vec2(pFoot->m_X, pFoot->m_Y) * AnimScale,
					FeetScale * (Draw.m_Size / 2.1f), pFoot->m_Angle * pi * 2 + FeetAngle);
			}
		}
		if(HasTeePreviewLayer(Draw.m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			for(int Part : {protocol7::SKINPART_DECORATION, protocol7::SKINPART_BODY})
			{
				if(Sixup.m_apQmSkinOutlines[Part])
					Glow.Add(*Sixup.m_apQmSkinOutlines[Part], Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * AnimScale,
						BodyScale * Draw.m_Size, pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
			}
		}
	}
	else if(SixBodyValid)
	{
		const auto Classic = Draw.ClassicScale(g_Config.m_QmTinyTees, g_Config.m_QmTinyTeesOthers, g_Config.m_QmTinyTeeSize);
		const float AnimScale = Draw.AnimScale();
		const float BaseSize = Draw.m_Size;
		const auto &pFeetOutline = pInfo->m_OriginalRenderSkin.m_QmFeetOutline;
		if(pFeetOutline)
		{
			const float FeetWidth = BaseSize * FeetScale.x * Classic.m_Feet;
			const float FeetHeight = (BaseSize * 0.5f) * FeetScale.y * Classic.m_Feet;
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(Draw.m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Glow.Add(*pFeetOutline, Pos + vec2(pFoot->m_X, pFoot->m_Y) * AnimScale,
					vec2(FeetWidth, FeetHeight), pFoot->m_Angle * pi * 2 + FeetAngle, Dir.x < 0 && Draw.m_FeetFlipped);
			}
		}
		if(pInfo->m_OriginalRenderSkin.m_QmBodyOutline && HasTeePreviewLayer(Draw.m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			const float BodyAnimScale = AnimScale * Classic.m_Body;
			const float BodyBaseSize = BaseSize * Classic.m_Body;
			float RenderBodyScale;
			GetRenderTeeBodyScale(BodyBaseSize, RenderBodyScale);
			Glow.Add(*pInfo->m_OriginalRenderSkin.m_QmBodyOutline, Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * BodyAnimScale,
				BodyScale * (64.0f * RenderBodyScale), pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
		}
	}

	Glow.Submit();
	Graphics()->SetColor(1.f, 1.f, 1.f, 1.f);
	Graphics()->QuadsSetRotation(0);
}

void CRenderTools::RenderTee7(const CAnimState *pAnim, const STeeDrawInfo &Draw, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const auto *pInfo = &Draw.m_Skin;
	vec2 Direction = Dir;
	vec2 Position = Pos;
	const bool IsBot = IsDrawableTextureAlive(Graphics(), pInfo->m_aSixup[g_Config.m_ClDummy].m_BotTexture);

	if(Draw.m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const auto &Sixup = pInfo->m_aSixup[g_Config.m_ClDummy];
		const float OutlineAnimScale = Draw.m_Size / 64.0f;
		const ColorRGBA OutlineColor = Draw.m_QmSkinOutlineColor.WithAlpha(Draw.m_QmSkinOutlineColor.a * Alpha);
		CQmSkinOutline::CBatch Outline(Graphics(), CQmSkinOutline::EMask::OUTLINE, OutlineColor, Draw.m_QmSkinOutlineWidth);
		if(HasTeePreviewLayer(Draw.m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			for(int Part : {protocol7::SKINPART_DECORATION, protocol7::SKINPART_BODY})
			{
				if(Sixup.m_apQmSkinOutlines[Part])
					Outline.Add(*Sixup.m_apQmSkinOutlines[Part], Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * OutlineAnimScale,
						BodyScale * Draw.m_Size, pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
			}
		}
		if(Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET])
		{
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(Draw.m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Outline.Add(*Sixup.m_apQmSkinOutlines[protocol7::SKINPART_FEET], Pos + vec2(pFoot->m_X, pFoot->m_Y) * OutlineAnimScale,
					FeetScale * (Draw.m_Size / 2.1f), pFoot->m_Angle * pi * 2 + FeetAngle);
			}
		}
		Outline.Submit();
	}

	const auto &Skin = pInfo->m_aSixup[g_Config.m_ClDummy];
	const float Size = Draw.m_Size;
	const float Scale = Size / 64.0f;
	const vec2 BodyPos = Position + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * Scale;
	const vec2 BodySize = BodyScale * Size;
	const float Rotation = pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle;
	const auto &Body = Skin.PartTexture(protocol7::SKINPART_BODY);
	const auto &Decoration = Skin.PartTexture(protocol7::SKINPART_DECORATION);
	const auto &Marking = Skin.PartTexture(protocol7::SKINPART_MARKING);
	const auto &Eyes = Skin.PartTexture(protocol7::SKINPART_EYES);
	const auto &ColorableFeet = Skin.m_aColorableTextures[protocol7::SKINPART_FEET];
	const bool HasWhiteFeet = g_Config.m_QmWhiteFeet && IsDrawableTextureAlive(Graphics(), ColorableFeet);
	const auto &Feet = HasWhiteFeet && !Skin.m_aUseCustomColors[protocol7::SKINPART_FEET] ?
		ColorableFeet : Skin.PartTexture(protocol7::SKINPART_FEET);
	const bool HasFeet = IsDrawableTextureAlive(Graphics(), Feet);
	const bool HasDecoration = IsDrawableTextureAlive(Graphics(), Decoration);
	const ColorRGBA White(1.f, 1.f, 1.f, Alpha);
	const auto OutlineTint = TeeOutlineRenderColor(Draw, Draw.m_Skin.m_OutlineColor, ColorRGBA(1.f, 1.f, 1.f), Alpha);
	const auto Visible = [&](int Layer) { return HasTeePreviewLayer(Draw.m_TeeRenderFlags, Layer); };

	// 图集布局是生成期常量。每个角色只写本次可见的图层，保持后脚、身体、前脚的混合顺序。
	static const auto s_aUv = [] {
		std::array<vec4, client_data7::NUM_SPRITES> aUv;
		for(int i = 0; i < client_data7::NUM_SPRITES; ++i)
			aUv[i] = IGraphics::SpriteUv(client_data7::g_pData->m_aSprites[i]);
		return aUv;
	}();
	IGraphics::SSpriteRect aLayers[16];
	size_t Count = 0;
	const auto Add = [&](IGraphics::CTextureHandle Texture, int Sprite, vec2 Center, vec2 Dimensions, ColorRGBA Color, float Angle, bool Flip = false) {
		dbg_assert(Count < std::size(aLayers), "tee layer limit");
		auto Uv = Sprite < 0 ? vec4(0.f, 0.f, 1.f, 1.f) : s_aUv[Sprite];
		if(Flip && Sprite >= 0)
			std::swap(Uv.x, Uv.z);
		aLayers[Count++] = {Texture, Center, Dimensions, Color, Angle, Uv};
	};
	const auto Foot = [&](bool Front, bool Outline) {
		const int Layer = Outline ? (Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE) :
					    (Front ? TEE_PREVIEW_LAYER_FRONT_FEET : TEE_PREVIEW_LAYER_BACK_FEET);
		if(!HasFeet || !Visible(Layer))
			return;
		const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
		ColorRGBA Color = OutlineTint;
		if(!Outline)
		{
			const float Brightness = !Draw.m_GotAirJump && g_Config.m_ClAirjumpindicator ? 0.5f : 1.0f;
			const bool WhiteFeet = HasWhiteFeet || (g_Config.m_QmWhiteFeet && (pInfo->m_CustomColoredSkin || Skin.m_aUseCustomColors[protocol7::SKINPART_FEET]));
			const auto Tint = Skin.m_aColors[protocol7::SKINPART_FEET];
			Color = WhiteFeet ? ColorRGBA(Brightness, Brightness, Brightness, Alpha) :
					    ColorRGBA(Tint.r * Brightness, Tint.g * Brightness, Tint.b * Brightness, Tint.a * Alpha);
		}
		Add(Feet, Outline ? client_data7::SPRITE_TEE_FOOT_OUTLINE : client_data7::SPRITE_TEE_FOOT,
			Position + vec2(pFoot->m_X, pFoot->m_Y) * Scale, FeetScale * (Size / 2.1f), Color, pFoot->m_Angle * pi * 2 + FeetAngle);
	};

	if(Visible(TEE_PREVIEW_LAYER_OUTLINE))
	{
		Foot(false, true);
		if(Visible(TEE_PREVIEW_LAYER_BODY_OUTLINE))
		{
			if(HasDecoration)
				Add(Decoration, client_data7::SPRITE_TEE_DECORATION_OUTLINE, BodyPos, BodySize,
					TeeOutlineRenderColor(Draw, Draw.m_Skin.m_OutlineColor, Skin.m_aColors[protocol7::SKINPART_DECORATION], Alpha), Rotation);
			Add(Body, client_data7::SPRITE_TEE_BODY_OUTLINE, BodyPos, BodySize, OutlineTint, Rotation);
		}
		Foot(true, true);
	}

	Foot(false, false);
	if(Visible(TEE_PREVIEW_LAYER_BODY))
	{
		if(IsBot)
		{
			const vec2 BotPos = BodyPos + vec2(2.f / 3.f, -16 + 2.f / 3.f) * Scale;
			Add(Skin.m_BotTexture, client_data7::SPRITE_TEE_BOT_BACKGROUND, BotPos, BodySize, White, 0.f);
			Add(Skin.m_BotTexture, client_data7::SPRITE_TEE_BOT_FOREGROUND, BotPos, BodySize, White, 0.f);
			Add(Skin.m_BotTexture, client_data7::SPRITE_TEE_BOT_GLOW, BotPos, BodySize, Skin.m_BotColor.WithAlpha(Alpha), 0.f);
		}
		if(HasDecoration)
			Add(Decoration, client_data7::SPRITE_TEE_DECORATION, BodyPos, BodySize, Skin.m_aColors[protocol7::SKINPART_DECORATION].WithAlpha(Alpha), Rotation);
		Add(Body, client_data7::SPRITE_TEE_BODY, BodyPos, BodySize, Skin.m_aColors[protocol7::SKINPART_BODY].WithAlpha(Alpha), Rotation);
		if(IsDrawableTextureAlive(Graphics(), Marking))
		{
			const auto Tint = Skin.m_aColors[protocol7::SKINPART_MARKING];
			Add(Marking, client_data7::SPRITE_TEE_MARKING, BodyPos, BodySize, ColorRGBA(Tint.r * Tint.a, Tint.g * Tint.a, Tint.b * Tint.a, Tint.a * Alpha), Rotation);
		}
		Add(Body, client_data7::SPRITE_TEE_BODY_SHADOW, BodyPos, BodySize, White, Rotation);
		Add(Body, client_data7::SPRITE_TEE_BODY_UPPER_OUTLINE, BodyPos, BodySize, White, Rotation);
	}
	if(Visible(TEE_PREVIEW_LAYER_EYES) && IsDrawableTextureAlive(Graphics(), Eyes))
	{
		if(IsBot)
			Emote = EMOTE_SURPRISE;
		int Sprite = client_data7::SPRITE_TEE_EYES_NORMAL;
		switch(Emote)
		{
		case EMOTE_PAIN: Sprite = client_data7::SPRITE_TEE_EYES_PAIN; break;
		case EMOTE_HAPPY: Sprite = client_data7::SPRITE_TEE_EYES_HAPPY; break;
		case EMOTE_SURPRISE: Sprite = client_data7::SPRITE_TEE_EYES_SURPRISE; break;
		case EMOTE_ANGRY: Sprite = client_data7::SPRITE_TEE_EYES_ANGRY; break;
		}
		const float Width = Size * 0.60f;
		const float Height = Emote == EMOTE_BLINK ? Size * 0.15f / 2.0f : Width / 2.0f;
		const vec2 Offset = vec2(Direction.x * 0.125f, -0.05f + Direction.y * 0.10f) * Size;
		const auto Tint = IsBot ? Skin.m_BotColor : Skin.m_aColors[protocol7::SKINPART_EYES];
		Add(Eyes, Sprite, BodyPos + Offset, vec2(Width, Height), Tint.WithAlpha(Alpha), Rotation);
	}
	if(Visible(TEE_PREVIEW_LAYER_BODY) && IsDrawableTextureAlive(Graphics(), Skin.m_HatTexture))
	{
		static constexpr int s_aHats[] = {client_data7::SPRITE_TEE_HATS_TOP1, client_data7::SPRITE_TEE_HATS_TOP2,
			client_data7::SPRITE_TEE_HATS_SIDE1, client_data7::SPRITE_TEE_HATS_SIDE2};
		const int Sprite = static_cast<size_t>(Skin.m_HatSpriteIndex) < std::size(s_aHats) ? s_aHats[Skin.m_HatSpriteIndex] : -1;
		Add(Skin.m_HatTexture, Sprite, BodyPos, BodySize, White, Rotation, Direction.x < 0.f);
	}
	Foot(true, false);
	Graphics()->RenderSpriteRects({aLayers, Count});
}

void CRenderTools::RenderTee6(const CAnimState *pAnim, const STeeDrawParams &Draw, const SClassicMaterial &Material, int Emote, vec2 Dir, vec2 Pos, float Alpha, vec2 BodyScale, vec2 FeetScale, float BodyAngle, float FeetAngle) const
{
	const auto Classic = Draw.ClassicScale(g_Config.m_QmTinyTees, g_Config.m_QmTinyTeesOthers, g_Config.m_QmTinyTeeSize);
	const CSkin::CSkinTextures *pSkinTextures = Material.m_CustomColors ? &Material.m_Colorable : &Material.m_Original;
	// 角色和头像共用纹理存活检查，避免窗口重建后把无效贴图画成色块。
	if(!IsDrawableTextureAlive(Graphics(), pSkinTextures->m_Body))
		return;
	// 白脚映射：只要当前皮肤存在可着色的脚部贴图，就允许用白色乘色显示。
	// 不要求整套皮肤已经切到自定义颜色，否则未开自定义色的预览里开关完全看不出变化。
	const bool WhiteFeet = g_Config.m_QmWhiteFeet && (Material.m_CustomColors ||
								 IsDrawableTextureAlive(Graphics(), Material.m_Colorable.m_Feet));
	// 描边在贴图之前画：整皮肤描边只有身体与脚两处，与经典皮肤的 Pass/Filling 无关。
	if(Draw.m_QmSkinOutlineWidth > 0 && Alpha > 0.0f)
	{
		const ColorRGBA Color = Draw.m_QmSkinOutlineColor.WithAlpha(Draw.m_QmSkinOutlineColor.a * Alpha);
		CQmSkinOutline::CBatch Outline(Graphics(), CQmSkinOutline::EMask::OUTLINE, Color, Draw.m_QmSkinOutlineWidth);
		const float BodySize = Draw.m_Size * Classic.m_Body;
		float BodyRenderScale;
		GetRenderTeeBodyScale(BodySize, BodyRenderScale);
		if(Material.m_Original.m_QmBodyOutline && HasTeePreviewLayer(Draw.m_TeeRenderFlags, TEE_PREVIEW_LAYER_BODY_OUTLINE))
			Outline.Add(*Material.m_Original.m_QmBodyOutline, Pos + vec2(pAnim->GetBody()->m_X, pAnim->GetBody()->m_Y) * (BodySize / 64.0f),
				BodyScale * (64.0f * BodyRenderScale), pAnim->GetBody()->m_Angle * pi * 2 + BodyAngle);
		const auto &pFeetOutline = Material.m_Original.m_QmFeetOutline;
		if(pFeetOutline)
		{
			const float FeetSize = Draw.m_Size * Classic.m_Feet;
			for(int Front = 0; Front < 2; ++Front)
			{
				if(!HasTeePreviewLayer(Draw.m_TeeRenderFlags, Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE))
					continue;
				const CAnimKeyframe *pFoot = Front ? pAnim->GetFrontFoot() : pAnim->GetBackFoot();
				Outline.Add(*pFeetOutline, Pos + vec2(pFoot->m_X, pFoot->m_Y) * (Draw.m_Size / 64.0f),
					vec2(FeetSize * FeetScale.x, FeetSize * 0.5f * FeetScale.y), pFoot->m_Angle * pi * 2 + FeetAngle, Dir.x < 0 && Draw.m_FeetFlipped);
			}
		}
		Outline.Submit();
	}
	// 各层共享姿态。小角色的脚沿用原始乘除顺序，避免位移和尺寸发生舍入变化。
	const int Mask = ResolveTeePreviewLayers(Draw.m_TeeRenderFlags);
	const float BodyFactor = Classic.m_Body;
	float AnimScale = Draw.AnimScale();
	float BaseSize = Draw.m_Size;
	if(Classic.m_Tiny)
	{
		BaseSize *= BodyFactor;
		AnimScale *= BodyFactor;
	}
	const auto &Body = *pAnim->GetBody();
	const vec2 BodyPos = Pos + vec2(Body.m_X, Body.m_Y) * AnimScale;
	const float BodyRotation = Body.m_Angle * pi * 2 + BodyAngle;
	float RenderBodyScale;
	GetRenderTeeBodyScale(BaseSize, RenderBodyScale);
	const vec2 BodyDimensions = BodyScale * RenderBodyScale;

	const float FootSize = Classic.m_Tiny ? BaseSize / BodyFactor : BaseSize;
	const float FootAnimScale = Classic.m_Tiny ? AnimScale / BodyFactor : AnimScale;
	vec2 FootDimensions(FootSize * FeetScale.x, (FootSize / 2) * FeetScale.y);
	if(Classic.m_Tiny)
		FootDimensions *= Classic.m_Feet;
	FootDimensions = FootDimensions / vec2(64.f, 32.f);
	const int FootQuad = Dir.x < 0 && Draw.m_FeetFlipped ? 9 : 7;
	const auto FootPosition = [&](const CAnimKeyframe *pFoot) {
		return Pos + vec2(pFoot->m_X, pFoot->m_Y) * FootAnimScale;
	};
	const vec2 BackPos = FootPosition(pAnim->GetBackFoot());
	const vec2 FrontPos = FootPosition(pAnim->GetFrontFoot());
	const float BackRotation = pAnim->GetBackFoot()->m_Angle * pi * 2 + FeetAngle;
	const float FrontRotation = pAnim->GetFrontFoot()->m_Angle * pi * 2 + FeetAngle;
	const ColorRGBA FeetTint = WhiteFeet ? ColorRGBA(1.f, 1.f, 1.f, 1.f) : Draw.ClassicColor(Material.m_Feet);
	const ColorRGBA BodyTint = Draw.ClassicColor(Material.m_Body);

	// 背脚、身体、前脚各两层，另有两只眼睛。所有预览掩码都从同一有序序列筛选。
	IGraphics::SSpriteLayer aLayers[8];
	size_t Count = 0;
	ColorRGBA Color(1.f, 1.f, 1.f, 1.f);
	float Rotation = 0.f;
	bool InheritStyle = true;
	const auto Add = [&](IGraphics::CTextureHandle Texture, int Quad, vec2 Center, vec2 Scale) {
		aLayers[Count++] = {Texture, Quad, Center, Scale, Color, Rotation, InheritStyle};
	};

	for(const bool Outline : {true, false})
	{
		if(Outline && !(Mask & TEE_PREVIEW_LAYER_OUTLINE))
			continue;
		auto Feet = Outline ? pSkinTextures->m_FeetOutline : pSkinTextures->m_Feet;
		if(WhiteFeet && !Material.m_CustomColors)
		{
			const auto White = Outline ? Material.m_Colorable.m_FeetOutline : Material.m_Colorable.m_Feet;
			if(IsDrawableTextureAlive(Graphics(), White))
				Feet = White;
		}
		const bool FeetValid = IsDrawableTextureAlive(Graphics(), Feet);
		const float Tint = !Draw.m_GotAirJump && g_Config.m_ClAirjumpindicator ? 0.5f : 1.f;
		const ColorRGBA FootColor = Outline ? TeeOutlineRenderColor(Draw, Material.m_Outline, FeetTint, Alpha) :
						      ColorRGBA(FeetTint.r * Tint, FeetTint.g * Tint, FeetTint.b * Tint, Alpha);
		const auto AddFoot = [&](bool Front) {
			const int Bit = Outline ? (Front ? TEE_PREVIEW_LAYER_FRONT_FEET_OUTLINE : TEE_PREVIEW_LAYER_BACK_FEET_OUTLINE) :
				(Front ? TEE_PREVIEW_LAYER_FRONT_FEET : TEE_PREVIEW_LAYER_BACK_FEET);
			if(!(Mask & Bit))
				return;
			InheritStyle = false;
			Color = FootColor;
			Rotation = Front ? FrontRotation : BackRotation;
			if(FeetValid)
				Add(Feet, FootQuad + !Outline, Front ? FrontPos : BackPos, FootDimensions);
		};

		AddFoot(false);
		if(Mask & (Outline ? TEE_PREVIEW_LAYER_BODY_OUTLINE : TEE_PREVIEW_LAYER_BODY))
		{
			const auto Texture = Outline ? pSkinTextures->m_BodyOutline : pSkinTextures->m_Body;
			if(IsDrawableTextureAlive(Graphics(), Texture))
			{
				InheritStyle = false;
				Color = Outline ? TeeOutlineRenderColor(Draw, Material.m_Outline, BodyTint, Alpha) : BodyTint.WithAlpha(Alpha);
				Rotation = BodyRotation;
				Add(Texture, Outline ? 1 : 0, BodyPos, BodyDimensions);
			}
		}

		if(!Outline && (Mask & TEE_PREVIEW_LAYER_EYES))
		{
			int EyeQuad = 6;
			int Eye = 0;
			switch(Emote)
			{
			case EMOTE_PAIN:
				EyeQuad = 2;
				Eye = SPRITE_TEE_EYE_PAIN - SPRITE_TEE_EYE_NORMAL;
				break;
			case EMOTE_HAPPY:
				EyeQuad = 3;
				Eye = SPRITE_TEE_EYE_HAPPY - SPRITE_TEE_EYE_NORMAL;
				break;
			case EMOTE_SURPRISE:
				EyeQuad = 4;
				Eye = SPRITE_TEE_EYE_SURPRISE - SPRITE_TEE_EYE_NORMAL;
				break;
			case EMOTE_ANGRY:
				EyeQuad = 5;
				Eye = SPRITE_TEE_EYE_ANGRY - SPRITE_TEE_EYE_NORMAL;
				break;
			}
			const auto Texture = pSkinTextures->m_aEyes[Eye];
			if(IsDrawableTextureAlive(Graphics(), Texture))
			{
				const float Width = BaseSize * 0.40f * BodyScale.x / (64.f * 0.4f);
				const float Height = (Emote == EMOTE_BLINK ? BaseSize * 0.15f : BaseSize * 0.40f) * BodyScale.y / (64.f * 0.4f);
				const float Separation = (0.075f - 0.010f * absolute(Dir.x)) * BaseSize * BodyScale.x;
				const vec2 Offset = vec2(Dir.x * 0.125f * BodyScale.x, (-0.05f + Dir.y * 0.10f) * BodyScale.y) * BaseSize;
				Add(Texture, EyeQuad, vec2(BodyPos.x - Separation + Offset.x, BodyPos.y + Offset.y), vec2(Width, Height));
				Add(Texture, EyeQuad, vec2(BodyPos.x + Separation + Offset.x, BodyPos.y + Offset.y), vec2(-Width, Height));
			}
		}
		AddFoot(true);
	}
	Graphics()->RenderSpriteLayers(m_TeeQuadContainerIndex, {aLayers, Count});
}

ColorRGBA CRenderTools::GetPingTextColor(int Latency)
{
	return color_cast<ColorRGBA>(ColorHSLA((300.0f - std::clamp(Latency, 0, 300)) / 1000.0f, 1.0f, 0.5f));
}
