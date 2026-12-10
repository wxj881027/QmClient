#include <game/client/components/qmclient/team_tee_glow.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
	const ColorRGBA s_TeeColor(0.2f, 0.3f, 0.4f, 0.1f);
	const ColorRGBA s_TeamColor(0.8f, 0.1f, 0.6f, 0.75f);
	bool Resolve(int Team, int Mode, unsigned Custom, ColorRGBA &Color, double Seconds = 0.0, int ClientId = 2)
	{
		return QmResolveTeamTeeGlowColor(true, true, Team, false, Mode, Custom, s_TeeColor, s_TeamColor, Seconds, ClientId, Color);
	}
}

TEST(QmTeamTeeGlow, LegacyCustomColorWithoutAlphaRemainsVisible)
{
	ColorRGBA Color;
	const unsigned Red = ColorHSLA(0.0f, 1.0f, 0.5f).Pack(false);
	ASSERT_TRUE(Resolve(0, 2, Red, Color));
	EXPECT_NEAR(Color.r, 1.0f, 0.01f);
	EXPECT_NEAR(Color.g, 0.0f, 0.01f);
	EXPECT_NEAR(Color.b, 0.0f, 0.01f);
	EXPECT_FLOAT_EQ(Color.a, 1.0f);
	ColorRGBA OldAlpha;
	ASSERT_TRUE(Resolve(0, 2, Red | 0x80000000u, OldAlpha));
	EXPECT_EQ(Color, OldAlpha);
}

TEST(QmTeamTeeGlow, TeamZeroOffAndInvalidModesDoNotDraw)
{
	ColorRGBA Color;
	for(const int Mode : {0, -1, 4})
	{
		SCOPED_TRACE(Mode);
		EXPECT_FALSE(Resolve(0, Mode, 0, Color));
	}
}

TEST(QmTeamTeeGlow, TeeModeUsesBodyRgbWithIndependentIntensity)
{
	ColorRGBA Color;
	ASSERT_TRUE(Resolve(0, 1, 0, Color));
	EXPECT_EQ(Color, s_TeeColor.WithAlpha(1.0f));
}

TEST(QmTeamTeeGlow, TeamedPlayersKeepTeamColorInEveryTeamZeroMode)
{
	for(const int Mode : {0, 1, 2, 3})
	{
		SCOPED_TRACE(Mode);
		ColorRGBA Color;
		ASSERT_TRUE(Resolve(3, Mode, 0, Color));
		EXPECT_EQ(Color, s_TeamColor.WithAlpha(1.0f));
	}
}

TEST(QmTeamTeeGlow, DisabledInactiveAndSuperPlayersDoNotDraw)
{
	ColorRGBA Color;
	EXPECT_FALSE(QmResolveTeamTeeGlowColor(false, true, 1, false, 2, 0, s_TeeColor, s_TeamColor, 0, 2, Color));
	EXPECT_FALSE(QmResolveTeamTeeGlowColor(true, false, 1, false, 2, 0, s_TeeColor, s_TeamColor, 0, 2, Color));
	EXPECT_FALSE(QmResolveTeamTeeGlowColor(true, true, 1, true, 2, 0, s_TeeColor, s_TeamColor, 0, 2, Color));
	EXPECT_FALSE(Resolve(-1, 2, 0, Color));
	EXPECT_FALSE(Resolve(0, 2, 0, Color, 0, -1));
}

TEST(QmTeamTeeGlow, RainbowIsDeterministicPeriodicAndChangesWithTimeAndPlayer)
{
	ColorRGBA First, Repeated, Periodic, Later, Other;
	ASSERT_TRUE(Resolve(0, 3, 0, First, 1000000000.0));
	ASSERT_TRUE(Resolve(0, 3, 0, Repeated, 1000000000.0));
	ASSERT_TRUE(Resolve(0, 3, 0, Periodic, 1000000010.0));
	ASSERT_TRUE(Resolve(0, 3, 0, Later, 1000000000.25));
	ASSERT_TRUE(Resolve(0, 3, 0, Other, 1000000000.0, 3));
	EXPECT_EQ(First, Repeated);
	EXPECT_NEAR(First.r, Periodic.r, 0.00001f);
	EXPECT_NEAR(First.g, Periodic.g, 0.00001f);
	EXPECT_NEAR(First.b, Periodic.b, 0.00001f);
	EXPECT_NE(First, Later);
	EXPECT_NE(First, Other);
}

TEST(QmTeamTeeGlow, TeeBodyColorFallsBackToSkinBloodColorAndIsolatesSixup)
{
	const ColorRGBA SixupBody(0.9f, 0.2f, 0.1f, 0.5f);
	const ColorRGBA SixupBlood(0.1f, 0.8f, 0.3f, 0.5f);
	const ColorRGBA SixBody(0.2f, 0.3f, 0.9f, 0.5f);
	const ColorRGBA SixBlood(0.7f, 0.5f, 0.2f, 0.5f);

	EXPECT_EQ(QmResolveTeeBodyGlowColor(false, false, SixupBody, SixupBlood, false, SixBody, SixBlood), SixBlood.WithAlpha(1.0f));
	EXPECT_EQ(QmResolveTeeBodyGlowColor(false, false, SixupBody, SixupBlood, true, SixBody, SixBlood), SixBody.WithAlpha(1.0f));
	EXPECT_EQ(QmResolveTeeBodyGlowColor(true, false, SixupBody, SixupBlood, true, SixBody, SixBlood), SixupBlood.WithAlpha(1.0f));
	EXPECT_EQ(QmResolveTeeBodyGlowColor(true, true, SixupBody, SixupBlood, false, SixBody, SixBlood), SixupBody.WithAlpha(1.0f));
}

TEST(QmTeamTeeGlow, TeamPlayUsesRedAndBlueAndSkipsSpectators)
{
	ColorRGBA Red, Blue, Spec;
	ASSERT_TRUE(QmResolveTeamPlayTeeGlowColor(true, true, 0, 0, 1, Red));
	ASSERT_TRUE(QmResolveTeamPlayTeeGlowColor(true, true, 1, 0, 1, Blue));
	EXPECT_GT(Red.r, Red.b);
	EXPECT_GT(Blue.b, Blue.r);
	EXPECT_FALSE(QmResolveTeamPlayTeeGlowColor(true, true, -1, 0, 1, Spec));
	EXPECT_FALSE(QmResolveTeamPlayTeeGlowColor(false, true, 0, 0, 1, Spec));
	EXPECT_FALSE(QmResolveTeamPlayTeeGlowColor(true, false, 1, 0, 1, Spec));
}

TEST(QmTeamTeeGlow, StrengthAndSizeAreIndependentAndSkipZeroParams)
{
	const auto Default = QmResolveTeamTeeGlowParams(80, 40, 1.0f);
	const auto Strong = QmResolveTeamTeeGlowParams(100, 40, 1.0f);
	const auto Large = QmResolveTeamTeeGlowParams(80, 100, 1.0f);
	const auto HiddenStrength = QmResolveTeamTeeGlowParams(0, 100, 1.0f);
	const auto HiddenSize = QmResolveTeamTeeGlowParams(80, 0, 1.0f);

	EXPECT_GT(Default.m_Radius, 0);
	EXPECT_GT(Default.m_Alpha, 0.0f);
	EXPECT_GT(Strong.m_Alpha, Default.m_Alpha);
	EXPECT_EQ(Strong.m_Radius, Default.m_Radius);
	EXPECT_GT(Large.m_Radius, Default.m_Radius);
	EXPECT_FLOAT_EQ(Large.m_Alpha, Default.m_Alpha);
	EXPECT_EQ(HiddenStrength.m_Radius, 0);
	EXPECT_FLOAT_EQ(HiddenStrength.m_Alpha, 0.0f);
	EXPECT_EQ(HiddenSize.m_Radius, 0);
	EXPECT_FLOAT_EQ(HiddenSize.m_Alpha, 0.0f);
}

TEST(QmTeamTeeGlow, ParamsClampInputsAndRespectPlayerTransparency)
{
	const auto Max = QmResolveTeamTeeGlowParams(100, 100, 1.0f);
	const auto Oversized = QmResolveTeamTeeGlowParams(300, 300, 2.0f);
	const auto Half = QmResolveTeamTeeGlowParams(100, 100, 0.5f);
	const auto Negative = QmResolveTeamTeeGlowParams(-1, -1, -1.0f);
	const auto Invalid = QmResolveTeamTeeGlowParams(100, 100, std::numeric_limits<float>::quiet_NaN());
	EXPECT_FLOAT_EQ(Oversized.m_Alpha, Max.m_Alpha);
	EXPECT_EQ(Oversized.m_Radius, Max.m_Radius);
	EXPECT_FLOAT_EQ(Half.m_Alpha, Max.m_Alpha * 0.5f);
	EXPECT_EQ(Half.m_Radius, Max.m_Radius);
	EXPECT_EQ(Negative.m_Radius, 0);
	EXPECT_FLOAT_EQ(Negative.m_Alpha, 0.0f);
	EXPECT_EQ(Invalid.m_Radius, 0);
	EXPECT_FLOAT_EQ(Invalid.m_Alpha, 0.0f);

	const auto WarListFull = QmWarListTeeGlowParams(1.0f);
	const auto WarListHalf = QmWarListTeeGlowParams(0.5f);
	const auto WarListZero = QmWarListTeeGlowParams(0.0f);
	EXPECT_GT(WarListFull.m_Radius, 0);
	EXPECT_FLOAT_EQ(WarListHalf.m_Alpha, WarListFull.m_Alpha * 0.5f);
	EXPECT_EQ(WarListZero.m_Radius, 0);
	EXPECT_FLOAT_EQ(WarListZero.m_Alpha, 0.0f);
}
