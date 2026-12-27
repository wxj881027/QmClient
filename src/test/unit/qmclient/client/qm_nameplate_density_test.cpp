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

TEST(QmNameplateDensityFrame, SmallTextCompensationKeepsTheNativeSamplingFloor)
{
	const SQmNameplateDensityFrame Frame(20.0f, 1600.0f, 800, 800.0f, false, false);
	EXPECT_FLOAT_EQ(Frame.m_PixelsPerUnit, 0.5f);
	EXPECT_FLOAT_EQ(Frame.m_ReferencePixels, 1.0f);
	EXPECT_FLOAT_EQ(Frame.m_MinimumRatio, 0.5f);
	EXPECT_FLOAT_EQ(Frame.m_RequestedRatio, 0.5625f);
	const SQmNameplateDensityFrame LargerFont(24.0f, 1600.0f, 800, 800.0f, false, false);
	EXPECT_FLOAT_EQ(LargerFont.m_RequestedRatio, 0.5f);
}

TEST(QmNameplateDensityFrame, SharedViewportKeepsSeparateRevisionsAndRecountsDeferredRows)
{
	CQmNameplateDensity First, Second;
	int Budget = 0;
	const auto Cost = [] { return 2; };
	const SQmNameplateDensityFrame Far(24.0f, 2000.0f, 1000, 1000.0f, false, false);
	ASSERT_TRUE(Far.Update(First, GRID, Cost, 1, Budget));
	ASSERT_TRUE(Far.Update(Second, GRID, Cost, 1, Budget));
	Budget = 1;
	const SQmNameplateDensityFrame Zooming(24.0f, 1000.0f, 1000, 1000.0f, true, false);
	EXPECT_FALSE(Zooming.Update(First, GRID, Cost, 1, Budget));
	EXPECT_EQ(Budget, 1);
	const SQmNameplateDensityFrame Near(24.0f, 1000.0f, 1000, 1000.0f, true, true);
	ASSERT_TRUE(Near.Update(First, GRID, Cost, 1, Budget));
	EXPECT_EQ(Budget, 0);
	EXPECT_FALSE(Near.Update(Second, GRID, Cost, 1, Budget));
	EXPECT_EQ(First.Revision(), 2u);
	EXPECT_EQ(Second.Revision(), 1u);
	// 待重建名牌本次已没有可见文字，允许零成本换档。
	EXPECT_TRUE(Near.Update(Second, GRID, [] { return 0; }, 1, Budget));
	EXPECT_EQ(Second.Ratio(), First.Ratio());
	EXPECT_EQ(Second.Revision(), 2u);
}

TEST(QmNameplateDensityFrame, InvalidViewportPreservesThePreviousDensityAndBudget)
{
	CQmNameplateDensity Density;
	int Budget = 1;
	const SQmNameplateDensityFrame Initial(24.0f, 1000.0f, 1000, 1000.0f, false, false);
	ASSERT_TRUE(Initial.Update(Density, GRID, [] { return 0; }, 1, Budget));
	const float Ratio = Density.Ratio();
	for(const auto &Frame : {SQmNameplateDensityFrame(24.0f, 0.0f, 1000, 1000.0f, false, false),
		    SQmNameplateDensityFrame(24.0f, 500.0f, 1000, 0.0f, false, false),
		    SQmNameplateDensityFrame(24.0f, 500.0f, 0, 1000.0f, false, false)})
	{
		EXPECT_FALSE(Frame.Update(Density, GRID, [] { return 1; }, 1, Budget));
		EXPECT_EQ(Density.Ratio(), Ratio);
		EXPECT_EQ(Density.Revision(), 1u);
		EXPECT_EQ(Budget, 1);
	}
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
