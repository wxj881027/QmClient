#include <game/map/qm_outline_gradient.h>

#include <gtest/gtest.h>

TEST(QmOutlineRegions, RegionBoundsIncludeConnectedTilesInOtherRows)
{
	const int aTiles[] = {
		1,
		1,
		0,
		1,
		1,
		0,
		1,
		1,
		0,
		0,
		2,
		2,
		1,
		0,
		0,
	};
	qm_outline::CRegions Regions;
	Regions.Ensure(5, 3, [&](size_t Index) { return aTiles[Index]; });

	EXPECT_EQ(Regions.At(0, 0), (qm_outline::SRegion{0, 3}));
	EXPECT_EQ(Regions.At(12, 2), (qm_outline::SRegion{0, 3}));
	EXPECT_EQ(Regions.At(3, 3), (qm_outline::SRegion{3, 5}));
	EXPECT_EQ(Regions.At(10, 0), (qm_outline::SRegion{0, 2}));
}

TEST(QmOutlineRegions, LoadingAnotherMapDiscardsThePreviousRegionBounds)
{
	qm_outline::CRegions Regions;
	Regions.Ensure(4, 2, [](size_t) { return 1; });
	ASSERT_EQ(Regions.At(1, 1), (qm_outline::SRegion{0, 4}));

	Regions.Clear();
	Regions.Ensure(4, 2, [](size_t Index) { return Index % 4 == 1 ? 1 : 0; });

	EXPECT_EQ(Regions.At(1, 1), (qm_outline::SRegion{1, 2}));
	EXPECT_EQ(Regions.At(5, 1), (qm_outline::SRegion{1, 2}));
}

TEST(QmOutlineGradient, EachOfFiveStopsKeepsItsConfiguredColor)
{
	const std::array<unsigned, qm_outline::MAX_COLORS> aColors = {0x00ff80, 0x2bff80, 0x55ff80, 0x80ff80, 0xaaff80};
	qm_outline::CGradient Gradient;
	Gradient.Update(aColors, (int)aColors.size());

	for(int i = 0; i < (int)aColors.size(); ++i)
	{
		SCOPED_TRACE(i);
		const ColorRGBA Expected = color_cast<ColorRGBA>(ColorHSLA(aColors[i]));
		EXPECT_EQ(Gradient.Sample(i / 4.0f), Expected);
	}
}

TEST(QmOutlineGradient, CyanToOrangeKeepsAChromaticMiddle)
{
	const unsigned Cyan = color_cast<ColorHSLA>(ColorRGBA(0x00ffff, false)).Pack(false);
	const unsigned Orange = color_cast<ColorHSLA>(ColorRGBA(0xff8000, false)).Pack(false);
	qm_outline::CGradient Gradient;
	Gradient.Update({Cyan, Orange}, 2);

	const auto Middle = qm_picker_color::FromRgba(Gradient.Sample(0.5f));
	EXPECT_GT(Middle.m_C, 0.1f);
	EXPECT_GT(Middle.m_L, 0.7f);
}
