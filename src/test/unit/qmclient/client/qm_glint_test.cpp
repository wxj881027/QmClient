#include <engine/image.h>
#include <engine/shared/config.h>

#include <game/client/components/qmclient/qm_glint.h>

#include <gtest/gtest.h>

using namespace qm_glint;

TEST(QmGlint, CapturesOnlyTheSelectedSpriteAndIgnoresTransparentRgb)
{
	unsigned char aPixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 0};
	CImageInfo Atlas;
	Atlas.m_Width = 3;
	Atlas.m_Height = 1;
	Atlas.m_Format = CImageInfo::FORMAT_RGBA;
	Atlas.m_pData = aPixels;
	const auto Source = Capture(Atlas, 1, 0, 2, 1);
	ASSERT_EQ(Source.m_Colors, 1);
	EXPECT_FLOAT_EQ(Source.m_aPalette[0].g, 1);
	EXPECT_FLOAT_EQ(Source.m_aPalette[0].r, 0);
	EXPECT_EQ(Source.m_vAlpha[1], 0);
	EXPECT_TRUE(Capture(Atlas, 2, 0, 2, 1).m_vAlpha.empty());
	EXPECT_TRUE(BuildMask(Capture(Atlas, 2, 0, 1, 1), {0, 25, 20, 20, 100, 1}).m_vRgba.empty());
}

namespace
{
	SSource Solid()
	{
		SSource Source;
		Source.m_Width = Source.m_Height = 64;
		Source.m_vAlpha.assign(64 * 64, 255);
		Source.m_Colors = 1;
		return Source;
	}

	int Alpha(const SMask &Mask, int X, int Y)
	{
		return Mask.m_vRgba.at(4 * ((Mask.m_Height / 2 + Y) * Mask.m_Width + Mask.m_Width / 2 + X) + 3);
	}
}

TEST(QmGlint, BloomDecaysOutsideWithoutFillingTheOriginalEvenAtTheAtlasEdge)
{
	const auto Mask = BuildMask(Solid(), {0, 50, 0, 20, 100, 0});
	EXPECT_EQ(Alpha(Mask, 0, 0), 0);
	EXPECT_EQ(Alpha(Mask, 31, 0), 0);
	EXPECT_GT(Alpha(Mask, 32, 0), Alpha(Mask, 36, 0));
	EXPECT_GT(Alpha(Mask, 36, 0), Alpha(Mask, 42, 0));
	EXPECT_GT(Alpha(Mask, 42, 0), 0);
	EXPECT_EQ(Alpha(Mask, Mask.m_Width / 2 - 1, 0), 0);
}

TEST(QmGlint, TheMaskFollowsInternalCutouts)
{
	auto Source = Solid();
	for(int y = 16; y < 48; ++y)
		for(int x = 16; x < 48; ++x)
			Source.m_vAlpha[y * 64 + x] = 0;
	const auto Mask = BuildMask(Source, {0, 50, 0, 0, 0, 0});
	EXPECT_EQ(Alpha(Mask, 0, 0), 0);
	EXPECT_GT(Alpha(Mask, 15, 0), 0);
	EXPECT_EQ(Alpha(Mask, 16, 0), 0);
}

TEST(QmGlint, SquareReachesCornersThatRoundLeavesClear)
{
	const auto Round = BuildMask(Solid(), {0, 80, 0, 0, 0, 0});
	const auto Square = BuildMask(Solid(), {1, 80, 0, 0, 0, 0});
	EXPECT_GT(Alpha(Square, 36, 36), Alpha(Round, 36, 36));
}

TEST(QmGlint, WeaponAndPointerOptionsAreIndependent)
{
	CConfig Config{};
	Style(Config, GUN).m_Enabled = 1;
	Style(Config, CURSOR).m_Blur = 1;
	Style(Config, GUN).m_Strength = 100;
	EXPECT_FALSE(Style(Config, HAMMER).Active());
	EXPECT_TRUE(Style(Config, GUN).Active());
	EXPECT_TRUE(Style(Config, CURSOR).Blur());
	EXPECT_FALSE(Style(Config, CURSOR).Adaptive());
	EXPECT_FALSE(Style(Config, CROSSHAIR).Active());
}

TEST(QmGlint, ScopeSelectsMainDummyOthersOrAll)
{
	EXPECT_TRUE(ScopeAllows(SCOPE_MAIN, true, false));
	EXPECT_FALSE(ScopeAllows(SCOPE_MAIN, false, true));
	EXPECT_FALSE(ScopeAllows(SCOPE_MAIN, false, false));
	EXPECT_TRUE(ScopeAllows(SCOPE_DUMMY, false, true));
	EXPECT_FALSE(ScopeAllows(SCOPE_DUMMY, true, false));
	EXPECT_FALSE(ScopeAllows(SCOPE_DUMMY, false, false));
	EXPECT_TRUE(ScopeAllows(SCOPE_OTHERS, false, false));
	EXPECT_FALSE(ScopeAllows(SCOPE_OTHERS, true, false));
	EXPECT_FALSE(ScopeAllows(SCOPE_OTHERS, false, true));
	EXPECT_TRUE(ScopeAllows(SCOPE_ALL, true, false));
	EXPECT_TRUE(ScopeAllows(SCOPE_ALL, false, true));
	EXPECT_TRUE(ScopeAllows(SCOPE_ALL, false, false));
}

TEST(QmGlint, PreviewTrailMatchesNormalMoveSpeedAtPreviewScale)
{
	EXPECT_FLOAT_EQ(ReferenceTrailDistance(96.0f, 96.0f, 20), 10.0f);
	EXPECT_FLOAT_EQ(ReferenceTrailDistance(192.0f, 96.0f, 20), 20.0f);
	EXPECT_FLOAT_EQ(ReferenceTrailDistance(96.0f, 96.0f, 0), 0.0f);
	EXPECT_FLOAT_EQ(ReferenceTrailDistance(0.0f, 96.0f, 20), 0.0f);
	EXPECT_FLOAT_EQ(ReferenceTrailDistance(96.0f, 0.0f, 20), 0.0f);
}

TEST(QmGlint, MotionFollowsScreenVelocityAndReleasesOnStopOrDiscontinuity)
{
	SMotion Motion;
	EXPECT_EQ(Motion.Update(vec2(10, 10), 1, 20), vec2(0, 0));
	const auto Slow = Motion.Update(vec2(12, 10), 1.01, 20);
	const auto Fast = Motion.Update(vec2(32, 10), 1.02, 20);
	EXPECT_GT(Fast.x, Slow.x);
	EXPECT_EQ(Fast.y, 0);
	EXPECT_LT(Motion.Update(vec2(26, 10), 1.03, 20).x, 0);
	EXPECT_EQ(Motion.Update(vec2(26, 10), 1.12, 20), vec2(0, 0));
	EXPECT_EQ(Motion.Update(vec2(40, 10), 2, 20), vec2(0, 0));
	EXPECT_EQ(Motion.Update(vec2(800, 10), 2.01, 20), vec2(0, 0));
}

TEST(QmGlint, LowContrastPointersReceiveTheStrongerHighlight)
{
	const ColorRGBA Black(0, 0, 0, 1), White(1, 1, 1, 1);
	EXPECT_GT(ContrastColor(Black, Black).r, 0.9f);
	EXPECT_LT(ContrastColor(White, White).r, 0.1f);
	EXPECT_GT(ContrastColor(White, White).a, ContrastColor(White, Black).a);
}

TEST(QmGlint, AlmostInvisibleResidueDoesNotCreateASecondOutline)
{
	auto Source = Solid();
	for(int y = 0; y < 64; ++y)
		for(int x = 0; x < 64; ++x)
		{
			const int Radius2 = (x - 32) * (x - 32) + (y - 32) * (y - 32);
			Source.m_vAlpha[y * 64 + x] = Radius2 <= 9 ? 153 : Radius2 >= 169 && Radius2 <= 256 ? 230 :
													      0;
		}
	const SGeometry Geometry{0, 25, 35, 12, 85, 1};
	const auto Clean = BuildMask(Source, Geometry);
	ASSERT_FALSE(Clean.m_vRgba.empty());
	for(int x = 12; x < 46; ++x)
		Source.m_vAlpha[5 * 64 + x] = 1 + x % 6;
	EXPECT_EQ(BuildMask(Source, Geometry).m_vRgba, Clean.m_vRgba);
}

TEST(QmGlint, SolidSpritesIgnoreSeparatedAndAttachedShadows)
{
	auto Clean = Solid();
	for(int y = 0; y < 64; ++y)
		for(int x = 0; x < 64; ++x)
			Clean.m_vAlpha[y * 64 + x] = x >= 18 && x < 46 && y >= 20 && y < 44 ? 255 : 0;
	for(const auto Target : {HAMMER, NINJA, HOOK, CURSOR, CROSSHAIR})
	{
		auto Sprite = Clean;
		for(int y = 44; y < 50; ++y)
			for(int x = 19; x < 49; ++x)
				Sprite.m_vAlpha[y * 64 + x] = 124 - (y - 44) * 15;
		for(int x = 8; x < 56; ++x)
			Sprite.m_vAlpha[8 * 64 + x] = 102;
		PrepareCoverage(Sprite, Target);
		const SGeometry Geometry{0, 20, 35, 12, 85, 1};
		EXPECT_EQ(BuildMask(Sprite, Geometry).m_vRgba, BuildMask(Clean, Geometry).m_vRgba);
	}
}

TEST(QmGlint, DetachedSpeckIsRemovedButCenterDotAndThinRingSurvive)
{
	auto Sprite = Solid();
	for(int y = 0; y < 64; ++y)
		for(int x = 0; x < 64; ++x)
		{
			const int R2 = (x - 32) * (x - 32) + (y - 32) * (y - 32);
			Sprite.m_vAlpha[y * 64 + x] = R2 >= 225 && R2 < 256 ? 196 : 0;
		}
	Sprite.m_vAlpha[32 * 64 + 32] = 160;
	Sprite.m_vAlpha[3 * 64 + 5] = 255;
	PrepareCoverage(Sprite, CROSSHAIR);
	const auto Mask = BuildMask(Sprite, {0, 35, 10, 0, 0, 0});
	ASSERT_FALSE(Mask.m_vRgba.empty());
	EXPECT_EQ(Alpha(Mask, -26, -29), 0);
	EXPECT_GT(Alpha(Mask, 1, 0), 0);
	EXPECT_EQ(Alpha(Mask, 8, 0), 0);
	EXPECT_GT(Alpha(Mask, 16, 0), 0);
}

TEST(QmGlint, SoftSpritesKeepTranslucentDetailsAndFullyTranslucentArtRemainsVisible)
{
	for(const auto Target : {PARTICLES, EXTRAS, SLASH})
	{
		auto Sprite = Solid();
		Sprite.m_vAlpha[0] = 96;
		Sprite.m_vAlpha[1] = 128;
		PrepareCoverage(Sprite, Target);
		EXPECT_GT(Sprite.m_vAlpha[0], 0);
		EXPECT_LT(Sprite.m_vAlpha[0], Sprite.m_vAlpha[1]);
		EXPECT_LT(Sprite.m_vAlpha[1], Sprite.m_vAlpha[2]);
	}
	auto Dim = Solid();
	Dim.m_vAlpha.assign(64 * 64, 48);
	PrepareCoverage(Dim, GUN);
	const auto Mask = BuildMask(Dim, {0, 30, 10, 0, 0, 0});
	ASSERT_FALSE(Mask.m_vRgba.empty());
	EXPECT_GT(Alpha(Mask, 32, 0), 0);
	EXPECT_EQ(Alpha(Mask, 0, 0), 0);
}

TEST(QmGlint, DownsamplingRetainsSubpixelCoverageWithoutGrowingThinStrokes)
{
	std::vector<unsigned char> vPixels(2048 * 4, 0);
	for(int x = 0; x < 2048; x += 4)
		vPixels[x * 4 + 3] = 255;
	CImageInfo Image;
	Image.m_Width = 2048;
	Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = vPixels.data();
	const auto Sprite = Capture(Image, 0, 0, 2048, 1);
	ASSERT_FALSE(Sprite.m_vAlpha.empty());
	for(const auto A : Sprite.m_vAlpha)
	{
		EXPECT_GT(A, 0);
		EXPECT_LT(A, 255);
	}
}

TEST(QmGlint, HighQualityMaskKeepsTheOutlineAroundANarrowSprite)
{
	SSource Sprite;
	Sprite.m_Width = 1;
	Sprite.m_Height = 512;
	Sprite.m_Colors = 1;
	Sprite.m_vAlpha.assign(512, 255);
	const auto Mask = BuildMask(Sprite, {0, 20, 0, 0, 0, 2});
	ASSERT_GT(Mask.m_Height, Mask.m_Width);
	ASSERT_EQ(Mask.m_vRgba.size(), static_cast<size_t>(Mask.m_Width) * Mask.m_Height * 4);
	EXPECT_EQ(Alpha(Mask, 0, 0), 0);
	EXPECT_GT(Alpha(Mask, -1, 0), 0);
	EXPECT_EQ(Alpha(Mask, -1, 0), Alpha(Mask, 1, 0));
	EXPECT_EQ(Mask.m_vRgba.back(), 0);
}

TEST(QmGlint, RoundGlowHasEqualFalloffAtEqualEuclideanDistances)
{
	const auto Mask = BuildMask(Solid(), {0, 15, 0, 20, 160, 0});
	EXPECT_GT(Alpha(Mask, 36, 31), 0);
	EXPECT_NEAR(Alpha(Mask, 36, 31), Alpha(Mask, 35, 34), 2);
}

TEST(QmGlint, HollowShellStaysClearOverMixedOpacityBodyAtEveryQuality)
{
	auto Sprite = Solid();
	for(int y = 16; y < 48; ++y)
		for(int x = 16; x < 48; ++x)
			Sprite.m_vAlpha[y * 64 + x] = 174;
	PrepareCoverage(Sprite, GUN);
	for(int Quality : {0, 1, 2})
	{
		const auto Mask = BuildMask(Sprite, {0, 30, 50, 20, 120, Quality});
		ASSERT_FALSE(Mask.m_vRgba.empty());
		EXPECT_EQ(Alpha(Mask, 0, 0), 0);
	}
}

TEST(QmGlint, PresetsPreserveTheIndependentSwitchesAndExistingColors)
{
	CConfig Config{};
	auto S = Style(Config, HOOK);
	S.m_Strength = 62;
	S.m_Blur = 1;
	S.m_Enabled = 0;
	S.m_Primary = 0x123456;
	for(auto Preset : {CLASSIC, SOFT, RAINBOW, MATERIAL})
	{
		ApplyPreset(S, Preset);
		EXPECT_EQ(CurrentPreset(S), Preset);
		EXPECT_EQ(S.m_Strength, 62);
		EXPECT_TRUE(S.Active());
		EXPECT_FALSE(S.m_Enabled);
		EXPECT_EQ(S.m_Primary, 0x123456u);
	}
	S.m_Width++;
	EXPECT_EQ(CurrentPreset(S), CUSTOM);
	S.m_Strength = 0;
	EXPECT_FALSE(S.Active());
}

TEST(QmGlint, HookTrailsUseTheShortArcAndResetWhenTheHookDisappears)
{
	STrackedPose Track;
	SPose Head{vec2(50, 0), vec2(24, 16), pi - 0.02f, 1};
	EXPECT_EQ(Track.Update(Head, 1, 20, 1).m_Delta, vec2(0, 0));
	Head.m_Angle = -pi + 0.02f;
	Head.m_Center.x += 2;
	const STrail Trail = Track.Update(Head, 1.01, 20, 2);
	EXPECT_GT(Trail.m_Rotation, 0.0f);
	EXPECT_LT(Trail.m_Rotation, 0.1f);
	EXPECT_GT(Trail.m_Delta.x, 0.0f);
	EXPECT_GT(Trail.AtOffset(vec2(100, 0)).m_Delta.y, 0.0f);
	Head.m_Center.x += 100;
	const STrail Restart = Track.Update(Head, 1.03, 20, 4);
	EXPECT_EQ(Restart.m_Delta, vec2(0, 0));
	EXPECT_FLOAT_EQ(Restart.m_Rotation, 0);
}

TEST(QmGlint, HighlightIgnoresThresholdNoiseAndAdaptsToASustainedChange)
{
	const ColorRGBA Black(0, 0, 0, 1), White(1, 1, 1, 1);
	SContrast Contrast;
	Contrast.Update(Black, White, 0);
	for(int i = 1; i <= 20; ++i)
		EXPECT_GT(Contrast.Update(i % 2 ? White : Black, White, i * 0.1).r, 0.9f);
	for(int i = 21; i <= 30; ++i)
		Contrast.Update(White, White, i * 0.1);
	EXPECT_LT(Contrast.Update(White, White, 3.01).r, 0.1f);
	for(int i = 31; i <= 40; ++i)
		Contrast.Update(Black, White, i * 0.1);
	EXPECT_GT(Contrast.Update(Black, White, 4.01).r, 0.9f);
}
