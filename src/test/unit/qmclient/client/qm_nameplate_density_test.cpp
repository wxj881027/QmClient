#include <game/client/components/qmclient/nameplate_density.h>

#include <gtest/gtest.h>

#include <limits>
#include <set>

namespace
{
	constexpr float GRID = 0.14384104f;
	struct CNameplateDensityTest : testing::Test
	{
		CQmNameplateDensity m_Density;
		int m_Budget = 16;
		bool Update(float Ratio, bool Zooming = false, int Cost = 6, float Pixels = 1.0f)
		{
			return m_Density.Update(Ratio, Pixels, GRID, Zooming, Cost, 16, m_Budget);
		}
	};
}

TEST_F(CNameplateDensityTest, FirstContentAppearsEvenWithExhaustedBudget)
{
	m_Budget = 0;
	ASSERT_TRUE(Update(1.0f, true));
	EXPECT_NEAR(m_Density.Ratio(), 1.1547f, 0.0001f);
	EXPECT_EQ(m_Budget, 0);
	EXPECT_EQ(m_Density.Revision(), 1u);
}

TEST_F(CNameplateDensityTest, SharedViewKeepsCostsAndDeferredRebuildsLocalToEachPlate)
{
	CQmNameplateDensity Second;
	ASSERT_TRUE(Update(1.0f));
	ASSERT_TRUE(Second.Update(1.0f, 1.0f, GRID, false, 6, 16, m_Budget));
	const CQmNameplateSampling View(1.3f, 1.0f, GRID, false, 0.0f, false);
	m_Budget = 16;
	int Charges = 0;
	const auto FirstCost = [&] {
		++Charges;
		return 7;
	};
	const auto SecondCost = [&] {
		++Charges;
		return 10;
	};
	EXPECT_TRUE(m_Density.Apply(View, FirstCost, 16, m_Budget));
	EXPECT_FALSE(Second.Apply(View, SecondCost, 16, m_Budget));
	EXPECT_EQ(m_Budget, 9);
	EXPECT_EQ(Second.Revision(), 1u);
	m_Budget = 16;
	EXPECT_FALSE(m_Density.Apply(View, FirstCost, 16, m_Budget));
	EXPECT_TRUE(Second.Apply(View, SecondCost, 16, m_Budget));
	EXPECT_FALSE(Second.Apply(View, SecondCost, 16, m_Budget));
	EXPECT_EQ(Charges, 3);
	EXPECT_EQ(m_Budget, 6);
	EXPECT_EQ(Second.Ratio(), m_Density.Ratio());
}

TEST_F(CNameplateDensityTest, AnimationWithinSamplingHeadroomRetainsAllPartsAndStopCommitsOneRevision)
{
	ASSERT_TRUE(Update(1.0f));
	const float Before = m_Density.Ratio();
	for(float Ratio : {1.1f, 0.9f, 0.8f, 1.1f})
		EXPECT_FALSE(Update(Ratio, true));
	EXPECT_EQ(m_Density.Ratio(), Before);
	EXPECT_EQ(m_Density.Revision(), 1u);
	m_Budget = 16;
	ASSERT_TRUE(Update(1.2f));
	EXPECT_EQ(m_Density.Revision(), 2u);
	EXPECT_EQ(m_Budget, 10);
	EXPECT_GT(m_Density.Ratio() / 1.2f, 1.05f);
	EXPECT_LT(m_Density.Ratio() / 1.2f, 1.27f);
	EXPECT_FALSE(Update(1.2f));
}

TEST_F(CNameplateDensityTest, InsufficientBudgetDefersWholeNameplate)
{
	ASSERT_TRUE(Update(1.0f));
	m_Budget = 5;
	EXPECT_FALSE(Update(1.3f));
	EXPECT_EQ(m_Density.Revision(), 1u);
	EXPECT_EQ(m_Budget, 5);
	m_Budget = 6;
	EXPECT_TRUE(Update(1.3f));
	EXPECT_EQ(m_Budget, 0);
	EXPECT_EQ(m_Density.Revision(), 2u);
}

TEST_F(CNameplateDensityTest, StableDensitySkipsPartsAndRetryRecountsVisibleText)
{
	int Queries = 0;
	int VisibleText = 6;
	const auto Cost = [&] {
		++Queries;
		return VisibleText;
	};
	ASSERT_TRUE(m_Density.UpdateWithDeferredCost(1.0f, 1.0f, GRID, false, Cost, 16, m_Budget));
	EXPECT_EQ(Queries, 1);
	EXPECT_EQ(m_Budget, 10);
	EXPECT_FALSE(m_Density.UpdateWithDeferredCost(1.0f, 1.0f, GRID, false, Cost, 16, m_Budget));
	EXPECT_FALSE(m_Density.UpdateWithDeferredCost(1.07f, 1.0f, GRID, false, Cost, 16, m_Budget));
	EXPECT_FALSE(m_Density.UpdateWithDeferredCost(1.3f, 1.0f, GRID, true, Cost, 16, m_Budget));
	EXPECT_EQ(Queries, 1);
	EXPECT_EQ(m_Budget, 10);

	m_Budget = 4;
	EXPECT_FALSE(m_Density.UpdateWithDeferredCost(1.3f, 1.0f, GRID, false, Cost, 16, m_Budget));
	EXPECT_EQ(Queries, 2);
	EXPECT_EQ(m_Budget, 4);
	VisibleText = 3;
	EXPECT_TRUE(m_Density.UpdateWithDeferredCost(1.3f, 1.0f, GRID, false, Cost, 16, m_Budget));
	EXPECT_EQ(Queries, 3);
	EXPECT_EQ(m_Budget, 1);
	EXPECT_EQ(m_Density.Revision(), 2u);
}

TEST_F(CNameplateDensityTest, LargeNameplateWaitsForWholeFrameWithoutStarvation)
{
	ASSERT_TRUE(Update(1.0f));
	m_Budget = 15;
	EXPECT_FALSE(Update(1.3f, false, 20));
	m_Budget = 16;
	EXPECT_TRUE(Update(1.3f, false, 20));
	EXPECT_EQ(m_Budget, 0);
}

TEST_F(CNameplateDensityTest, SmallDriftAndReverseWithinDeadbandDoNotRebuild)
{
	ASSERT_TRUE(Update(1.0f));
	for(float Ratio : {1.01f, 0.99f, 1.04f, 0.96f, 1.0f})
		EXPECT_FALSE(Update(Ratio));
	EXPECT_EQ(m_Density.Revision(), 1u);
	m_Budget = 16;
	EXPECT_TRUE(Update(0.85f));
	EXPECT_FALSE(Update(0.86f));
}

TEST_F(CNameplateDensityTest, WindowOrDpiChangeRebuildsEvenAtSameZoom)
{
	ASSERT_TRUE(Update(1.0f));
	m_Budget = 16;
	ASSERT_TRUE(Update(1.0f, false, 6, 2.0f));
	EXPECT_EQ(m_Density.Revision(), 2u);
	EXPECT_FALSE(Update(1.0f, false, 6, 2.0f));
}

TEST_F(CNameplateDensityTest, InvalidInputsPreserveStateAndCanRecover)
{
	for(float Value : {0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		EXPECT_FALSE(Update(Value));
		EXPECT_FALSE(Update(1.0f, false, 6, Value));
	}
	EXPECT_FALSE(Update(1.0f, false, -1));
	EXPECT_EQ(m_Budget, 16);
	EXPECT_EQ(m_Density.Revision(), 0u);
	EXPECT_TRUE(Update(1.0f));
	m_Density.Reset();
	EXPECT_EQ(m_Density.Revision(), 0u);
	EXPECT_EQ(m_Density.Ratio(), 0.0f);
	EXPECT_TRUE(Update(0.9f));
}

TEST_F(CNameplateDensityTest, EmptyOrHiddenPartsDoNotConsumeOrBlockBudget)
{
	m_Budget = 0;
	ASSERT_TRUE(Update(1.0f, false, 0));
	EXPECT_EQ(m_Budget, 0);
	ASSERT_TRUE(Update(1.3f, false, 0));
	EXPECT_EQ(m_Density.Revision(), 2u);
	EXPECT_EQ(m_Budget, 0);
}

TEST_F(CNameplateDensityTest, BoundaryJitterKeepsExistingRasterBucket)
{
	ASSERT_TRUE(Update(1.0f));
	EXPECT_FALSE(Update(1.07f));
	m_Budget = 16;
	ASSERT_TRUE(Update(1.11f));
	const float Selected = m_Density.Ratio();
	for(float Ratio : {1.08f, 1.07f, 1.08f, 1.075f})
		EXPECT_FALSE(Update(Ratio));
	EXPECT_EQ(m_Density.Ratio(), Selected);
}

TEST_F(CNameplateDensityTest, ResizeAndZoomShareTheSamePhysicalRasterBucket)
{
	ASSERT_TRUE(Update(1.3f, false, 6, 1.0f));
	const float Physical = m_Density.Ratio();
	m_Budget = 16;
	ASSERT_TRUE(Update(0.65f, false, 6, 2.0f));
	EXPECT_NEAR(m_Density.Ratio() * 2.0f, Physical, 0.000001f);
}

TEST_F(CNameplateDensityTest, RepeatedTraversalUsesAFiniteSetOfRasterBuckets)
{
	std::set<float> First, Second;
	for(int Round = 0; Round < 2; ++Round)
		for(int Step = 0; Step <= 80; ++Step)
		{
			m_Budget = 16;
			Update(0.5f + Step / 80.0f);
			(Round == 0 ? First : Second).insert(m_Density.Ratio());
		}
	EXPECT_EQ(First, Second);
	EXPECT_LE(First.size(), 9u);
}

TEST(QmNameplateSmallTextSampling, OnlySmallPhysicalTextGetsBoundedExtraSampling)
{
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(24.0f, 0.5f), 1.0f);
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(24.0f, 1.0f), 1.0f);
	const float Mid = QmNameplateSmallTextSamplingScale(20.0f, 0.5f);
	EXPECT_GT(Mid, 1.0f);
	EXPECT_LT(Mid, 1.25f);
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(16.0f, 0.5f), 1.25f);
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(1.0f, 0.1f), 1.25f);
}

TEST(QmNameplateSmallTextSampling, ResolutionAndUserFontSizeDeterminePhysicalThreshold)
{
	const float LowResolution = QmNameplateSmallTextSamplingScale(20.0f, 0.5f);
	EXPECT_FLOAT_EQ(LowResolution, QmNameplateSmallTextSamplingScale(10.0f, 1.0f));
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(20.0f, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(28.0f, 0.5f), 1.0f);
}

TEST(QmNameplateSmallTextSampling, InvalidInputsLeaveSamplingUnchanged)
{
	for(float Value : {0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(Value, 1.0f), 1.0f);
		EXPECT_FLOAT_EQ(QmNameplateSmallTextSamplingScale(20.0f, Value), 1.0f);
	}
}

TEST_F(CNameplateDensityTest, SmallTextCompensationRetainsAnimationCacheAndBudgetedRecovery)
{
	ASSERT_TRUE(Update(1.0f));
	const float Original = m_Density.Ratio();
	const float SmallRatio = 0.3f * QmNameplateSmallTextSamplingScale(24.0f, 0.3f);
	EXPECT_FALSE(Update(SmallRatio, true));
	EXPECT_EQ(m_Density.Ratio(), Original);
	m_Budget = 5;
	EXPECT_FALSE(Update(SmallRatio));
	m_Budget = 16;
	ASSERT_TRUE(Update(SmallRatio));
	EXPECT_GT(m_Density.Ratio(), 0.3f);
	EXPECT_EQ(m_Budget, 10);
	EXPECT_FALSE(Update(SmallRatio));
	m_Budget = 16;
	ASSERT_TRUE(Update(1.0f));
	EXPECT_FLOAT_EQ(m_Density.Ratio(), Original);
}

TEST_F(CNameplateDensityTest, ZoomFromTinyRasterRestoresNativeSamplingAfterAnimationStops)
{
	const float TinyRatio = 0.1f;
	ASSERT_TRUE(Update(TinyRatio * QmNameplateSmallTextSamplingScale(24.0f, TinyRatio)));
	const auto TinyRevision = m_Density.Revision();
	m_Budget = 5;
	EXPECT_FALSE(Update(1.0f, true));
	EXPECT_EQ(m_Density.Revision(), TinyRevision);
	EXPECT_EQ(m_Budget, 5);
	m_Budget = 16;
	EXPECT_FALSE(Update(1.0f, true));
	EXPECT_EQ(m_Budget, 16);
	ASSERT_TRUE(Update(1.0f));
	EXPECT_GE(m_Density.Ratio(), 1.0f);
	EXPECT_LT(m_Density.Ratio(), 1.27f);
	EXPECT_EQ(m_Density.Revision(), TinyRevision + 1);
	EXPECT_EQ(m_Budget, 10);
	EXPECT_FALSE(Update(1.0f, true));
	EXPECT_FALSE(Update(1.0f));
}

TEST_F(CNameplateDensityTest, SamplingFloorOverridesDeadbandWithoutUnboundedOversampling)
{
	ASSERT_TRUE(Update(1.0f));
	const float Before = m_Density.Ratio();
	m_Budget = 16;
	ASSERT_TRUE(Update(Before * 1.001f));
	EXPECT_GE(m_Density.Ratio(), Before * 1.001f);
	EXPECT_LT(m_Density.Ratio(), Before * 1.27f);
	EXPECT_EQ(m_Budget, 10);
}

TEST_F(CNameplateDensityTest, ExtraSmallTextSamplingWaitsDuringAnimationWhenNativeFloorIsSatisfied)
{
	ASSERT_TRUE(Update(1.0f));
	const float Before = m_Density.Ratio();
	m_Budget = 16;
	EXPECT_FALSE(m_Density.Update(1.25f, 1.0f, GRID, true, 6, 16, m_Budget, 1.0f));
	EXPECT_EQ(m_Density.Ratio(), Before);
	EXPECT_EQ(m_Budget, 16);
	ASSERT_TRUE(m_Density.Update(1.25f, 1.0f, GRID, false, 6, 16, m_Budget, 1.0f));
	EXPECT_GE(m_Density.Ratio(), 1.25f);
}

TEST_F(CNameplateDensityTest, DpiIncreaseDuringZoomDefersPhysicalSamplingUntilSettled)
{
	ASSERT_TRUE(Update(1.0f));
	m_Budget = 5;
	EXPECT_FALSE(Update(1.0f, true, 6, 2.0f));
	m_Budget = 16;
	EXPECT_FALSE(Update(1.0f, true, 6, 2.0f));
	EXPECT_EQ(m_Budget, 16);
	ASSERT_TRUE(Update(1.0f, false, 6, 2.0f));
	EXPECT_GE(m_Density.Ratio() * 2.0f, 2.0f);
	EXPECT_EQ(m_Budget, 10);
}

TEST_F(CNameplateDensityTest, RepeatedTinyViewAndNativeViewRecoveryDoesNotAccumulateSampling)
{
	float NativeRaster = 0.0f;
	for(int Cycle = 0; Cycle < 8; ++Cycle)
	{
		m_Budget = 16;
		ASSERT_TRUE(Update(0.1f));
		const auto TinyRevision = m_Density.Revision();
		m_Budget = 0;
		EXPECT_FALSE(Update(1.0f, true));
		EXPECT_EQ(m_Density.Revision(), TinyRevision);
		m_Budget = 16;
		EXPECT_FALSE(Update(1.0f, true));
		ASSERT_TRUE(Update(1.0f, false));
		EXPECT_EQ(m_Density.Revision(), TinyRevision + 1);
		if(Cycle == 0)
			NativeRaster = m_Density.Ratio();
		EXPECT_FLOAT_EQ(m_Density.Ratio(), NativeRaster);
		EXPECT_GE(m_Density.Ratio(), 1.0f);
		EXPECT_LT(m_Density.Ratio(), 1.27f);
		EXPECT_EQ(m_Budget, 10);
		EXPECT_FALSE(Update(1.0f));
	}
}

TEST_F(CNameplateDensityTest, InvalidSamplingFloorCannotConsumeBudgetOrChangeRevision)
{
	ASSERT_TRUE(Update(1.0f));
	const auto Revision = m_Density.Revision();
	const float Before = m_Density.Ratio();
	m_Budget = 16;
	for(float Minimum : {-1.0f, 2.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		EXPECT_FALSE(m_Density.Update(1.3f, 1.0f, GRID, true, 6, 16, m_Budget, Minimum));
		EXPECT_EQ(m_Density.Revision(), Revision);
		EXPECT_EQ(m_Density.Ratio(), Before);
		EXPECT_EQ(m_Budget, 16);
	}
	EXPECT_TRUE(m_Density.Update(1.3f, 1.0f, GRID, false, 6, 16, m_Budget, 1.3f));
}

TEST(QmNameplateMultiView, PlayersFirstSeenAtDifferentZoomsRecoverAcrossFrames)
{
	CQmNameplateDensity Close, Far, Farthest;
	int Budget = 1;
	auto Update = [&](CQmNameplateDensity &Density, float NativeRatio) {
		return Density.Update(NativeRatio, 1.0f, GRID, true, 3, 1, Budget, NativeRatio, true);
	};
	ASSERT_TRUE(Update(Close, 1.0f));
	ASSERT_TRUE(Update(Far, 0.3f));
	ASSERT_TRUE(Update(Farthest, 0.1f));

	Budget = 1;
	EXPECT_FALSE(Update(Close, 1.0f));
	EXPECT_TRUE(Update(Far, 1.0f));
	EXPECT_FALSE(Update(Farthest, 1.0f));
	EXPECT_GE(Far.Ratio(), 1.0f);
	EXPECT_LT(Farthest.Ratio(), 1.0f);

	Budget = 1;
	EXPECT_FALSE(Update(Close, 1.0f));
	EXPECT_FALSE(Update(Far, 1.0f));
	EXPECT_TRUE(Update(Farthest, 1.0f));
	EXPECT_FLOAT_EQ(Farthest.Ratio(), Close.Ratio());
}

TEST_F(CNameplateDensityTest, MultiViewRetainsSufficientSamplingWhileZooming)
{
	ASSERT_TRUE(Update(1.0f));
	m_Budget = 16;
	// 拉远和小字额外采样均可等待；物理像素需求超过缓存时才占用预算。
	EXPECT_FALSE(m_Density.Update(0.3f, 1.0f, GRID, true, 6, 16, m_Budget, 0.25f, true));
	EXPECT_FALSE(m_Density.Update(1.25f, 1.0f, GRID, true, 6, 16, m_Budget, 1.0f, true));
	EXPECT_EQ(m_Budget, 16);
	EXPECT_TRUE(m_Density.Update(1.0f, 2.0f, GRID, true, 6, 16, m_Budget, 1.0f, true));
	EXPECT_GE(m_Density.Ratio() * 2.0f, 2.0f);
	EXPECT_EQ(m_Budget, 10);
}

TEST(QmNameplateMultiView, SharingFollowsPhysicalSamplingInsteadOfLocalRevision)
{
	CQmNameplateDensity Primary, Frame;
	int Budget = 1;
	const float Grid = std::log(2.f);
	ASSERT_TRUE(Primary.Update(1.f, 1.f, Grid, false, 1, 1, Budget));
	ASSERT_TRUE(Frame.Update(1.f, 2.f, Grid, false, 1, 1, Budget));
	ASSERT_FLOAT_EQ(Primary.Ratio(), Frame.Ratio());
	EXPECT_EQ(Primary.Revision(), Frame.Revision());
	EXPECT_FALSE(Primary.SameSampling(Frame));

	EXPECT_FALSE(Primary.Update(1.f, 2.f, Grid, false, 1, 1, Budget));
	EXPECT_FALSE(Primary.SameSampling(Frame));
	Budget = 1;
	ASSERT_TRUE(Primary.Update(1.f, 2.f, Grid, false, 1, 1, Budget));
	EXPECT_NE(Primary.Revision(), Frame.Revision());
	EXPECT_TRUE(Primary.SameSampling(Frame));
}
