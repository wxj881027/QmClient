#include <game/client/components/nameplate_text_effects.h>
#include <game/client/components/nameplates.h>
#include <game/client/components/qmclient/qm_text_effect_render.h>

#include <gtest/gtest.h>

TEST(QmNameplateTextEffects, PhysicalAlignmentRequiresBothHighDensityAndMacOS)
{
	EXPECT_FALSE(QmNameplateUsesPhysicalPixelAlignment(1.0f, true));
	EXPECT_TRUE(QmNameplateUsesPhysicalPixelAlignment(1.5f, true));
	EXPECT_TRUE(QmNameplateUsesPhysicalPixelAlignment(2.0f, true));
	EXPECT_FALSE(QmNameplateUsesPhysicalPixelAlignment(2.0f, false));
}

TEST(QmNameplateTextEffects, DisabledEffectsReserveNoPadding)
{
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(0, 4, 12), 0.0f);
}

TEST(QmNameplateTextEffects, BorderPaddingUsesItsClampedRenderedExtent)
{
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_BORDER, 0, 12), 1.0f);
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_BORDER, 1, 12), 1.0f);
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_BORDER, 8, 12), 4.0f);
}

TEST(QmNameplateTextEffects, GlowPaddingUsesItsClampedRenderedExtent)
{
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_GLOW, 4, 0), 1.0f);
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_GLOW, 4, 7), 7.0f);
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_GLOW, 4, 20), 12.0f);
}

TEST(QmNameplateTextEffects, CombinedEffectsReserveTheLargerExtent)
{
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_BORDER | QM_TEXT_EFFECT_GLOW, 3, 7), 7.0f);
	EXPECT_FLOAT_EQ(QmNameplateTextEffectPadding(QM_TEXT_EFFECT_BORDER | QM_TEXT_EFFECT_GLOW, 4, 2), 4.0f);
}

TEST(QmNameplateTextEffects, GradientBakeIgnoresVisibilityButKeepsExactRgbAndEnabledState)
{
	const ColorRGBA Color(0.251f, 0.5f, 0.7f, 0.4f);
	const auto Gradient = SQmNameplateGradient::From(true, Color, 0x50112233);
	EXPECT_EQ(Gradient, SQmNameplateGradient::From(true, Color.WithAlpha(0.1f), 0x00112233));
	EXPECT_NE(Gradient, SQmNameplateGradient::From(true, ColorRGBA(0.252f, 0.5f, 0.7f, 0.4f), 0x50112233));
	EXPECT_NE(Gradient, SQmNameplateGradient::From(true, Color, 0x50112234));
	EXPECT_NE(Gradient, SQmNameplateGradient::From(false, Color, 0x50112233));
	EXPECT_EQ(SQmNameplateGradient::From(false, Color, 0x50112233), SQmNameplateGradient::From(false, ColorRGBA(), 0));
}

TEST(QmNameplateTextEffects, PackedEffectColorsTrackOpacityAndZeroAfterAnOverride)
{
	CQmNameplateEffectColor Color;
	for(unsigned Packed : {0u, 0xff002277u, 0xff002277u, 0x60002277u, 0u})
		EXPECT_EQ(Color.Resolve(Packed), color_cast<ColorRGBA>(ColorHSLA(Packed, true)));
}

TEST(QmNameplateTextEffects, ReusesAllRingsWithFreshColorOpacityAndPosition)
{
	CQmTextOutlineLayout Layout;
	IGraphics::STextOutlineLayer aLayers[IGraphics::MAX_TEXT_OUTLINES];
	const ColorRGBA Glow(0.8f, 0.2f, 0.3f, 0.7f);
	const ColorRGBA Border(0.1f, 0.4f, 0.5f, 0.55f);
	ASSERT_TRUE(Layout.Prepare(4.f, 12.f, QM_TEXT_EFFECT_DRAWS_UNLIMITED));
	ASSERT_EQ(Layout.Place(1.f, -2.f, Glow, Border, aLayers), 56u);
	EXPECT_EQ(aLayers[0].m_Offset, vec2(3.f, -2.f));
	EXPECT_EQ(aLayers[1].m_Offset, vec2(-1.f, -2.f));
	EXPECT_EQ(aLayers[23].m_Offset, vec2(1.f, -14.f));
	EXPECT_EQ(aLayers[23].m_Color, Glow.WithMultipliedAlpha(1.f - 5.f / 7.f));
	EXPECT_EQ(aLayers[24].m_Offset, vec2(2.f, -2.f));
	EXPECT_EQ(aLayers[24].m_Color, Border);
	EXPECT_EQ(aLayers[55].m_Offset, vec2(1.f - 4.f * 0.70710677f, -2.f - 4.f * 0.70710677f));
	EXPECT_EQ(aLayers[55].m_Color, Border.WithMultipliedAlpha(1.f - 3.f / 5.f));

	ASSERT_FALSE(Layout.Prepare(4.f, 12.f, QM_TEXT_EFFECT_DRAWS_UNLIMITED));
	ASSERT_EQ(Layout.Place(6.25f, 3.f, Border, Glow, aLayers), 56u);
	EXPECT_EQ(aLayers[0].m_Offset, vec2(8.25f, 3.f));
	EXPECT_EQ(aLayers[0].m_Color, Border);
	EXPECT_EQ(aLayers[24].m_Color, Glow);
}

TEST(QmNameplateTextEffects, RecomputesFractionalRadiusAndBudgetWithoutRenormalizingInnerRings)
{
	CQmTextOutlineLayout Layout;
	IGraphics::STextOutlineLayer aLayers[IGraphics::MAX_TEXT_OUTLINES];
	const ColorRGBA White(1.f, 1.f, 1.f, 1.f);
	EXPECT_TRUE(Layout.Prepare(2.f, 3.25f, 24));
	ASSERT_EQ(Layout.Place(0.f, 0.f, White, White, aLayers), 24u);
	EXPECT_EQ(aLayers[4].m_Offset.x, 6.5f / 3.f);
	EXPECT_EQ(aLayers[4].m_Color.a, 0.75f);
	EXPECT_TRUE(Layout.Prepare(2.f, 3.375f, 24));
	ASSERT_EQ(Layout.Place(0.f, 0.f, White, White, aLayers), 24u);
	EXPECT_EQ(aLayers[4].m_Offset.x, 6.75f / 3.f);
	EXPECT_TRUE(Layout.Prepare(2.f, 3.375f, 8));
	ASSERT_EQ(Layout.Place(0.f, 0.f, White, White, aLayers), 8u);
	EXPECT_EQ(aLayers[0].m_Offset.x, 1.f);
	EXPECT_TRUE(Layout.Prepare(1.f, 3.375f, 8));
	EXPECT_EQ(Layout.Place(0.f, 0.f, White, White, aLayers), 0u);
}

TEST(QmNameplateTextEffects, TitleSurfaceAndOpacityCanChangeWithoutRebakingTheLetters)
{
	SQmTitleAppearance Appearance;
	const auto Baked = QmNameplateTitleTextAppearance(Appearance);
	Appearance.m_Opacity = 33;
	Appearance.m_ShowLogo = false;
	Appearance.m_BackdropShape = EQmTitleBackdropShape::HORIZON;
	Appearance.m_TextBrackets = false;
	EXPECT_EQ(Baked, QmNameplateTitleTextAppearance(Appearance));
	EXPECT_FLOAT_EQ(QmTitleOpacity(Appearance, 1.f), 0.33f);
	Appearance.m_TextShimmer = false;
	EXPECT_NE(Baked, QmNameplateTitleTextAppearance(Appearance));
	Appearance.m_TextShimmer = true;
	Appearance.m_BackdropEnabled = false;
	const auto Plain = QmNameplateTitleTextAppearance(Appearance);
	EXPECT_NE(Baked, Plain);
	Appearance.m_TextBrackets = true;
	EXPECT_NE(Plain, QmNameplateTitleTextAppearance(Appearance));
	Appearance.m_TextBrackets = false;
	Appearance.m_Color ^= 0x0000ffu;
	EXPECT_NE(Plain, QmNameplateTitleTextAppearance(Appearance));
}
