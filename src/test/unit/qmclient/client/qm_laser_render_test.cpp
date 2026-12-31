#include <generated/protocol.h>

#include <game/client/components/qmclient/qm_laser_render.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
	using namespace qm_laser;
	constexpr ColorRGBA DARK_RED(34.0f / 255.0f, 2.0f / 255.0f, 2.0f / 255.0f, 0.5f);
	constexpr ColorRGBA CYAN(0.1f, 0.9f, 1.0f, 0.75f);
	constexpr ColorRGBA WHITE(1, 1, 1, 1);
	constexpr SSettings DEFAULTS{EStyle::OPTICAL, 0.65f, 1.0f, 1.0f, 1.0f, 0.4f, true};

	SLaser Prepare(SSettings Settings = DEFAULTS, vec2 From = vec2(0, 0), vec2 Pos = vec2(200, 0), int Type = LASERTYPE_FREEZE, float Head = 25.0f)
	{
		return PrepareLaser({From, Pos, DARK_RED, CYAN, Head, Type}, 4.0f, 50, 0.5f, Settings).value();
	}

	std::vector<SQuad> Collect(const SLaser &Laser, EPass Pass)
	{
		std::vector<SQuad> vQuads;
		BuildLaserPass(Laser, Pass, {&vQuads, [](void *pContext, const SQuad &Quad) {
						     static_cast<std::vector<SQuad> *>(pContext)->push_back(Quad);
					     }});
		return vQuads;
	}
}

TEST(QmLaserRender, LiftsDefaultDarkOutlinesAlongTheirHueEvenWithWhiteCore)
{
	const auto Red = DeriveOpticalPalette(DARK_RED, WHITE);
	EXPECT_TRUE(Red.m_OuterIsDark);
	EXPECT_EQ(Red.m_BodyOuter, DARK_RED);
	EXPECT_EQ(Red.m_BodyInner, WHITE);
	EXPECT_GT(Red.m_Halo.r, 0.9f);
	EXPECT_LT(Red.m_Halo.g, 0.1f);
	EXPECT_LT(Red.m_Halo.b, 0.1f);
	EXPECT_FLOAT_EQ(Red.m_Halo.a, DARK_RED.a);

	const auto Blue = DeriveOpticalPalette(ColorRGBA(19.0f / 255.0f, 19.0f / 255.0f, 63.0f / 255.0f), WHITE);
	EXPECT_GT(Blue.m_Halo.b, 0.9f);
	EXPECT_GT(Blue.m_Halo.b, Blue.m_Halo.r * 3.0f);

	const auto Green = DeriveOpticalPalette(ColorRGBA(0.0f, 34.0f / 255.0f, 25.0f / 255.0f), WHITE);
	EXPECT_GT(Green.m_Halo.g, Green.m_Halo.r + 0.8f);
	EXPECT_GT(Green.m_Halo.b, Green.m_Halo.r + 0.55f);
}

TEST(QmLaserRender, KeepsBrightColorsAndTintsTheHotCoreWithoutLosingSourceAlpha)
{
	const ColorRGBA BrightOuter(1.0f, 0.6f, 0.1f, 0.2f);
	const auto Palette = DeriveOpticalPalette(BrightOuter, CYAN);
	EXPECT_FALSE(Palette.m_OuterIsDark);
	EXPECT_EQ(Palette.m_BodyOuter, BrightOuter);
	EXPECT_EQ(Palette.m_BodyInner, CYAN);
	EXPECT_GT(Palette.m_Halo.r, Palette.m_Halo.g);
	EXPECT_GT(Palette.m_Halo.g, Palette.m_Halo.b);
	EXPECT_FLOAT_EQ(Palette.m_HotCore.r, 0.658f);
	EXPECT_FLOAT_EQ(Palette.m_HotCore.g, 0.962f);
	EXPECT_FLOAT_EQ(Palette.m_HotCore.b, 1.0f);
	EXPECT_FLOAT_EQ(Palette.m_HotCore.a, CYAN.a);
}

TEST(QmLaserRender, GlowZeroKeepsFeatheredBodyGeometryAndOpacity)
{
	SSettings Settings = DEFAULTS;
	Settings.m_RoundCaps = false;
	Settings.m_Opacity = 0.4f;
	Settings.m_Size = 1.5f;
	const auto vWithGlow = Collect(Prepare(Settings), EPass::NORMAL);
	Settings.m_Glow = 0.0f;
	const auto vWithoutGlow = Collect(Prepare(Settings), EPass::NORMAL);

	ASSERT_EQ(vWithoutGlow.size(), 6u);
	ASSERT_EQ(vWithoutGlow.size(), vWithGlow.size());
	for(size_t i = 0; i < vWithoutGlow.size(); ++i)
	{
		EXPECT_EQ(vWithoutGlow[i].m_aPositions, vWithGlow[i].m_aPositions);
		EXPECT_EQ(vWithoutGlow[i].m_Color, vWithGlow[i].m_Color);
	}
	EXPECT_FLOAT_EQ(vWithoutGlow[0].m_Color.a, DARK_RED.a * 0.86f * 0.4f);
	EXPECT_FLOAT_EQ(vWithoutGlow[3].m_Color.a, CYAN.a * 0.94f * 0.4f);
	EXPECT_EQ(vWithoutGlow[0].m_aAlphaFactors, (std::array<float, 4>{0, 0, 1, 1}));
	EXPECT_EQ(vWithoutGlow[1].m_aAlphaFactors, (std::array<float, 4>{1, 1, 1, 1}));
	EXPECT_EQ(vWithoutGlow[2].m_aAlphaFactors, (std::array<float, 4>{1, 1, 0, 0}));

	Settings.m_Size = 0.75f;
	const auto vNarrower = Collect(Prepare(Settings), EPass::NORMAL);
	ASSERT_FALSE(vNarrower.empty());
	EXPECT_FLOAT_EQ(vWithoutGlow[0].m_aPositions[0].y, 2.0f * vNarrower[0].m_aPositions[0].y);
}

TEST(QmLaserRender, ZeroOpacityEmitsNoEnhancedGeometry)
{
	SSettings Settings = DEFAULTS;
	Settings.m_Opacity = 0.0f;
	const auto Laser = Prepare(Settings, vec2(0, 0), vec2(200, 0), LASERTYPE_RIFLE);
	EXPECT_TRUE(Collect(Laser, EPass::NORMAL).empty());
	EXPECT_TRUE(Collect(Laser, EPass::ADDITIVE).empty());
}

TEST(QmLaserRender, FlatGlowFadesPastTheBeamAndDisappearsAtZeroGlow)
{
	SSettings Settings = DEFAULTS;
	Settings.m_RoundCaps = false;
	Settings.m_PulseAmplitude = 0.0f;
	const auto Laser = Prepare(Settings, vec2(0, 0), vec2(200, 0), LASERTYPE_DRAGGER);
	float Extent = Laser.m_Pos.x;
	for(const auto &Quad : Collect(Laser, EPass::ADDITIVE))
	{
		for(size_t i = 0; i < Quad.m_aPositions.size(); ++i)
		{
			if(Quad.m_aPositions[i].x > Laser.m_Pos.x)
				EXPECT_FLOAT_EQ(Quad.m_aAlphaFactors[i], 0.0f);
			Extent = std::max(Extent, Quad.m_aPositions[i].x);
		}
	}
	EXPECT_GT(Extent, Laser.m_Pos.x);

	Settings.m_Glow = 0.0f;
	const auto vWithoutGlow = Collect(Prepare(Settings, Laser.m_From, Laser.m_Pos, LASERTYPE_DRAGGER), EPass::ADDITIVE);
	ASSERT_FALSE(vWithoutGlow.empty());
	for(const auto &Quad : vWithoutGlow)
		for(const vec2 P : Quad.m_aPositions)
			EXPECT_LE(P.x, Laser.m_Pos.x);
}

TEST(QmLaserRender, RoundedCapsStayOutsideDiagonalBeamAndMeetBothDiameters)
{
	const auto Laser = Prepare(DEFAULTS, vec2(3.0f, -17.0f), vec2(123.0f, 83.0f));
	const auto vNormal = Collect(Laser, EPass::NORMAL);
	ASSERT_FALSE(vNormal.empty());
	constexpr float EPSILON = 0.0001f;
	float Start = 0.0f;
	float End = Laser.m_Length;
	int StartOuterSeams = 0;
	int EndOuterSeams = 0;
	for(const auto &Quad : vNormal)
	{
		float Min = Laser.m_Length;
		float Max = 0.0f;
		for(const vec2 P : Quad.m_aPositions)
		{
			const float Along = dot(P - Laser.m_From, Laser.m_Direction);
			Min = std::min(Min, Along);
			Max = std::max(Max, Along);
		}
		Start = std::min(Start, Min);
		End = std::max(End, Max);
		if(Min < -EPSILON)
		{
			EXPECT_LE(Max, EPSILON);
			for(const vec2 P : Quad.m_aPositions)
			{
				if(std::abs(dot(P - Laser.m_From, Laser.m_Direction)) < EPSILON &&
					std::abs(std::abs(dot(P - Laser.m_From, Laser.m_Normal)) - Laser.m_OuterRadius) < EPSILON)
					++StartOuterSeams;
			}
		}
		else if(Max > Laser.m_Length + EPSILON)
		{
			EXPECT_GE(Min, Laser.m_Length - EPSILON);
			for(const vec2 P : Quad.m_aPositions)
			{
				if(std::abs(dot(P - Laser.m_Pos, Laser.m_Direction)) < EPSILON &&
					std::abs(std::abs(dot(P - Laser.m_Pos, Laser.m_Normal)) - Laser.m_OuterRadius) < EPSILON)
					++EndOuterSeams;
			}
		}
	}
	EXPECT_NEAR(Start, -Laser.m_OuterRadius, EPSILON);
	EXPECT_NEAR(End, Laser.m_Length + Laser.m_OuterRadius, EPSILON);
	EXPECT_EQ(StartOuterSeams, 2);
	EXPECT_EQ(EndOuterSeams, 2);
}

TEST(QmLaserRender, DoorReachesTheHeadAtFullWidthWithoutAnEndCap)
{
	const auto Laser = Prepare(DEFAULTS, vec2(0, 0), vec2(160, 0), LASERTYPE_DOOR);
	float EndRadius = 0.0f;
	for(const auto &Quad : Collect(Laser, EPass::NORMAL))
	{
		for(const vec2 P : Quad.m_aPositions)
		{
			EXPECT_LE(P.x, Laser.m_Pos.x);
			if(P.x == Laser.m_Pos.x)
				EndRadius = std::max(EndRadius, std::abs(P.y));
		}
	}
	EXPECT_FLOAT_EQ(EndRadius, Laser.m_OuterRadius);
}

TEST(QmLaserRender, WeaponMuzzleDoesNotSpillPastTheStartAtMaximumSize)
{
	SSettings Settings = DEFAULTS;
	Settings.m_Style = EStyle::PRISM;
	Settings.m_Size = 2.0f;
	Settings.m_Glow = 1.0f;
	const auto Laser = Prepare(Settings, vec2(12, 18), vec2(254, 116), LASERTYPE_SHOTGUN);
	const auto vEmission = Collect(Laser, EPass::ADDITIVE);
	ASSERT_FALSE(vEmission.empty());
	for(const auto &Quad : vEmission)
		for(const vec2 P : Quad.m_aPositions)
			EXPECT_GE(dot(P - Laser.m_From, Laser.m_Direction), -0.0001f);
}

TEST(QmLaserRender, DraggerPacketsTravelTowardThePulleyWithReversedSpin)
{
	SSettings Settings = DEFAULTS;
	Settings.m_Style = EStyle::PULSE;
	Settings.m_Glow = 0.0f;
	Settings.m_RoundCaps = false;
	const auto PacketCenter = [Settings](float Head) {
		const auto Laser = Prepare(Settings, vec2(0, 0), vec2(80, 0), LASERTYPE_DRAGGER, Head);
		// 此帧只有一个未触及端点的流光包，日冕色的最高亮度点在它的中心。
		for(const auto &Quad : Collect(Laser, EPass::ADDITIVE))
		{
			if(Quad.m_Color.WithAlpha(1.0f) == Laser.m_Palette.m_Corona.WithAlpha(1.0f))
				return Quad.m_aPositions[0].x;
		}
		return -1.0f;
	};
	const float First = PacketCenter(-12.0f);
	const float Second = PacketCenter(-14.0f);
	EXPECT_GT(First, 0.0f);
	EXPECT_GT(Second, 0.0f);
	EXPECT_LT(Second, First);
}

TEST(QmLaserRender, PlasmaStrandsStayAnchoredAndFreezeAtTheSameViewTick)
{
	SSettings Settings = DEFAULTS;
	Settings.m_Style = EStyle::PLASMA;
	const vec2 From(-33.5f, 19.0f);
	const vec2 Pos(240.0f, -90.0f);
	const auto Laser = Prepare(Settings, From, Pos);
	const auto Later = Prepare(Settings, From, Pos, LASERTYPE_FREEZE, 30.0f);
	for(int Strand : {0, 1})
	{
		const auto Arc = BuildPlasmaArc(Laser, Strand);
		const auto Repeat = BuildPlasmaArc(Laser, Strand);
		const auto Advanced = BuildPlasmaArc(Later, Strand);
		ASSERT_GT(Arc.m_Count, 2);
		EXPECT_EQ(Arc.m_Count, Repeat.m_Count);
		EXPECT_EQ(Arc.m_aPoints[0], From);
		EXPECT_EQ(Arc.m_aPoints[Arc.m_Count - 1], Pos);
		EXPECT_EQ(Advanced.m_aPoints[0], From);
		EXPECT_EQ(Advanced.m_aPoints[Advanced.m_Count - 1], Pos);
		for(int i = 0; i < Arc.m_Count; ++i)
			EXPECT_EQ(Arc.m_aPoints[i], Repeat.m_aPoints[i]);
		EXPECT_NE(Arc.m_aPoints[Arc.m_Count / 2], Advanced.m_aPoints[Arc.m_Count / 2]);
	}
	EXPECT_NE(BuildPlasmaArc(Laser, 0).m_aPoints[1], BuildPlasmaArc(Laser, 1).m_aPoints[1]);
}

TEST(QmLaserRender, PlasmaKeepsBothWidthsCenteredOnEachBendAndDrawsHaloFirst)
{
	SSettings Settings = DEFAULTS;
	Settings.m_Style = EStyle::PLASMA;
	Settings.m_Glow = 0.0f;
	Settings.m_RoundCaps = false;
	Settings.m_Size = 2.0f;
	for(const float Length : {14.0f, 400.0f})
	{
		SCOPED_TRACE(Length);
		const auto Laser = Prepare(Settings, vec2(0, 0), vec2(Length, 0), LASERTYPE_DRAGGER);
		const auto vBoth = Collect(Laser, EPass::ADDITIVE);
		auto SingleLayer = Laser;
		SingleLayer.m_Palette.m_HotCore.a = 0.0f;
		const auto vHalo = Collect(SingleLayer, EPass::ADDITIVE);
		SingleLayer = Laser;
		SingleLayer.m_Palette.m_Halo.a = 0.0f;
		const auto vCore = Collect(SingleLayer, EPass::ADDITIVE);
		ASSERT_EQ(vBoth.size(), vHalo.size() + vCore.size());
		ASSERT_GE(vCore.size(), vHalo.size());
		// 关闭辉光和圆角后，牵引器只在电弧前多画一条使用亮芯色的直线。
		const size_t Prefix = vCore.size() - vHalo.size();
		const size_t Segments = vHalo.size() / 2;
		for(size_t Strand = 0; Strand < 2; ++Strand)
		{
			const auto Arc = BuildPlasmaArc(Laser, static_cast<int>(Strand));
			ASSERT_EQ(Arc.m_Count, static_cast<int>(Segments + 1));
			bool WiderHalo = false;
			for(size_t i = 0; i < Segments; ++i)
			{
				const size_t Index = Prefix + 2 * Strand * Segments + i;
				const auto &Halo = vBoth[Index].m_aPositions;
				const auto &Core = vBoth[Index + Segments].m_aPositions;
				EXPECT_EQ(Halo, vHalo[Strand * Segments + i].m_aPositions);
				EXPECT_EQ(Core, vCore[Prefix + Strand * Segments + i].m_aPositions);
				EXPECT_LT(distance((Halo[0] + Halo[2]) * 0.5f, Arc.m_aPoints[i]), 0.0001f);
				EXPECT_LT(distance((Core[0] + Core[2]) * 0.5f, Arc.m_aPoints[i]), 0.0001f);
				const float HaloWidth = distance(Halo[0], Halo[2]);
				const float CoreWidth = distance(Core[0], Core[2]);
				EXPECT_GE(HaloWidth + 0.0001f, CoreWidth);
				WiderHalo = WiderHalo || HaloWidth > CoreWidth + 0.01f;
			}
			EXPECT_TRUE(WiderHalo);
		}
	}
}

TEST(QmLaserRender, CoincidentEndpointsKeepAHeadWithoutBuildingABeam)
{
	const vec2 Pos(18.0f, -4.0f);
	const auto Laser = Prepare(DEFAULTS, Pos, Pos, LASERTYPE_RIFLE);
	EXPECT_TRUE(Collect(Laser, EPass::NORMAL).empty());
	EXPECT_EQ(BuildPlasmaArc(Laser, 0).m_Count, 0);
	const auto vHead = Collect(Laser, EPass::ADDITIVE);
	ASSERT_FALSE(vHead.empty());
	for(const auto &Quad : vHead)
		for(const vec2 P : Quad.m_aPositions)
			EXPECT_TRUE(std::isfinite(P.x) && std::isfinite(P.y));
}

TEST(QmLaserRender, RejectsNonFiniteGeometryAndAnimationInputs)
{
	constexpr float NAN_VALUE = std::numeric_limits<float>::quiet_NaN();
	constexpr float INFINITY_VALUE = std::numeric_limits<float>::infinity();
	EXPECT_FALSE(PrepareLaser({vec2(NAN_VALUE, 0), vec2(50, 20), DARK_RED, CYAN, 0.0f, LASERTYPE_RIFLE}, 0.0f, 50, 1.0f, DEFAULTS));
	EXPECT_FALSE(PrepareLaser({vec2(0, 0), vec2(50, 20), DARK_RED, CYAN, INFINITY_VALUE, LASERTYPE_RIFLE}, 0.0f, 50, 1.0f, DEFAULTS));
	EXPECT_FALSE(PrepareLaser({vec2(0, 0), vec2(50, 20), DARK_RED, CYAN, 0.0f, LASERTYPE_RIFLE}, 0.0f, 50, NAN_VALUE, DEFAULTS));
	SSettings Settings = DEFAULTS;
	Settings.m_Glow = INFINITY_VALUE;
	EXPECT_FALSE(PrepareLaser({vec2(0, 0), vec2(50, 20), DARK_RED, CYAN, 0.0f, LASERTYPE_RIFLE}, 0.0f, 50, 1.0f, Settings));
}
