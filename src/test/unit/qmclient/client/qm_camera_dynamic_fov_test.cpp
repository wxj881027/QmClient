#include <game/client/components/camera.h>
#include <game/client/components/qmclient/practice_cursor.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using QmCameraEffects::CDynamicFovZoom;

TEST(QmDynamicFovZoom, InitialStateAndRepeatedRemovalLeaveBaseUntouched)
{
	CDynamicFovZoom Zoom;
	EXPECT_FALSE(Zoom.Active());
	EXPECT_FLOAT_EQ(Zoom.BaseZoom(1.75f), 1.75f);
	EXPECT_FLOAT_EQ(Zoom.Remove(1.75f), 1.75f);
	EXPECT_FLOAT_EQ(Zoom.Remove(1.75f), 1.75f);
}

TEST(QmDynamicFovZoom, NormalRangePreservesLegacyFloatMultiplicationAndDivision)
{
	CDynamicFovZoom Zoom;
	const float Effective = Zoom.Apply(1.6f, 1.25f);
	EXPECT_FLOAT_EQ(Effective, 2.0f);
	EXPECT_TRUE(Zoom.Active());
	EXPECT_FLOAT_EQ(Zoom.BaseZoom(Effective), 1.6f);
	EXPECT_FLOAT_EQ(Zoom.Remove(Effective), 1.6f);
	EXPECT_FALSE(Zoom.Active());
}

TEST(QmDynamicFovZoom, IdentityAndInvalidFactorsLeaveBaseUnchanged)
{
	for(float Factor : {1.0f, 0.0f, -1.0f, 0.5f, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		SCOPED_TRACE(Factor);
		CDynamicFovZoom Zoom;
		Zoom.Apply(std::numeric_limits<float>::max(), 5.0f);
		EXPECT_FLOAT_EQ(Zoom.Apply(2.0f, Factor), 2.0f);
		EXPECT_FALSE(Zoom.Active());
		EXPECT_FLOAT_EQ(Zoom.Remove(2.0f), 2.0f);
	}
}

TEST(QmDynamicFovZoom, LargestFiniteBaseIsKeptWhenEffectiveZoomClips)
{
	CDynamicFovZoom Zoom;
	const float Base = std::numeric_limits<float>::max();
	const float Effective = Zoom.Apply(Base, 5.0f);
	EXPECT_EQ(Effective, Base);
	EXPECT_TRUE(std::isfinite(Effective));
	EXPECT_TRUE(Zoom.Active());
	EXPECT_EQ(Zoom.BaseZoom(Effective), Base);
	EXPECT_EQ(Zoom.Remove(Effective), Base);
	EXPECT_FALSE(Zoom.Active());
	EXPECT_EQ(Zoom.Remove(Base), Base);
}

TEST(QmDynamicFovZoom, NonPowerOfTwoClippedBaseIsRestoredExactly)
{
	CDynamicFovZoom Zoom;
	const float Base = std::nextafter(std::numeric_limits<float>::max() * 0.6f, 0.0f);
	const float Effective = Zoom.Apply(Base, 2.0f);
	EXPECT_EQ(Effective, std::numeric_limits<float>::max());
	EXPECT_EQ(Zoom.BaseZoom(Effective), Base);
	EXPECT_EQ(Zoom.Remove(Effective), Base);
}

TEST(QmDynamicFovZoom, SmallestRepresentableExpansionAtMaximumDoesNotCreateInfinity)
{
	CDynamicFovZoom Zoom;
	const float Base = std::numeric_limits<float>::max();
	const float Factor = std::nextafter(1.0f, std::numeric_limits<float>::infinity());
	ASSERT_GT(Factor, 1.0f);
	const float Effective = Zoom.Apply(Base, Factor);
	EXPECT_EQ(Effective, Base);
	EXPECT_TRUE(std::isfinite(Effective));
	EXPECT_EQ(Zoom.Remove(Effective), Base);
}

TEST(QmDynamicFovZoom, RepresentableNearMaximumKeepsOriginalFloatPath)
{
	CDynamicFovZoom Zoom;
	const float Base = std::numeric_limits<float>::max() / 4.0f;
	const float Effective = Zoom.Apply(Base, 2.0f);
	EXPECT_EQ(Effective, std::numeric_limits<float>::max() / 2.0f);
	EXPECT_EQ(Zoom.BaseZoom(Effective), Base);
	EXPECT_EQ(Zoom.Remove(Effective), Base);
}

TEST(QmDynamicFovZoom, RepeatedClippedFramesDoNotAccumulateLoss)
{
	CDynamicFovZoom Zoom;
	const float Base = std::nextafter(std::numeric_limits<float>::max() * 0.75f, 0.0f);
	float Current = Base;
	for(int Frame = 0; Frame < 64; ++Frame)
	{
		SCOPED_TRACE(Frame);
		Current = Zoom.Apply(Current, 2.0f + Frame % 4);
		ASSERT_TRUE(std::isfinite(Current));
		EXPECT_EQ(Current, std::numeric_limits<float>::max());
		EXPECT_EQ(Zoom.BaseZoom(Current), Base);
		Current = Zoom.Remove(Current);
		EXPECT_EQ(Current, Base);
		EXPECT_FALSE(Zoom.Active());
	}
}

TEST(QmDynamicFovZoom, NewExplicitBaseReplacesAnEarlierClippedState)
{
	CDynamicFovZoom Zoom;
	Zoom.Apply(std::numeric_limits<float>::max(), 5.0f);
	const float Effective = Zoom.Apply(3.0f, 2.0f);
	EXPECT_FLOAT_EQ(Effective, 6.0f);
	EXPECT_FLOAT_EQ(Zoom.BaseZoom(Effective), 3.0f);
	EXPECT_FLOAT_EQ(Zoom.Remove(Effective), 3.0f);
}

TEST(QmDynamicFovZoom, ResetDiscardsClippedBaseBeforeNewView)
{
	CDynamicFovZoom Zoom;
	Zoom.Apply(std::numeric_limits<float>::max(), 5.0f);
	Zoom.Reset();
	EXPECT_FALSE(Zoom.Active());
	EXPECT_FLOAT_EQ(Zoom.BaseZoom(1.25f), 1.25f);
	EXPECT_FLOAT_EQ(Zoom.Remove(1.25f), 1.25f);
}

TEST(QmDynamicFovZoom, ResetDiscardsOrdinaryAppliedFactor)
{
	CDynamicFovZoom Zoom;
	Zoom.Apply(2.0f, 2.0f);
	Zoom.Reset();
	EXPECT_FALSE(Zoom.Active());
	EXPECT_FLOAT_EQ(Zoom.BaseZoom(1.25f), 1.25f);
	EXPECT_FLOAT_EQ(Zoom.Remove(1.25f), 1.25f);
}

TEST(QmDynamicFovZoom, RepeatedNormalRemovalDoesNotDivideAgain)
{
	CDynamicFovZoom Zoom;
	const float Base = Zoom.Remove(Zoom.Apply(1.6f, 1.25f));
	EXPECT_FLOAT_EQ(Base, 1.6f);
	EXPECT_FLOAT_EQ(Zoom.Remove(Base), Base);
	EXPECT_FALSE(Zoom.Active());
}

TEST(QmDynamicFovZoom, PreexistingInvalidBaseIsNotReplacedByOlderState)
{
	for(float Base : {0.0f, -1.0f, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		CDynamicFovZoom Zoom;
		Zoom.Apply(std::numeric_limits<float>::max(), 5.0f);
		const float Effective = Zoom.Apply(Base, 2.0f);
		EXPECT_FALSE(Zoom.Active());
		if(std::isnan(Base))
			EXPECT_TRUE(std::isnan(Effective));
		else
			EXPECT_EQ(Effective, Base);
	}
}

TEST(QmDynamicFovZoom, EnteringFngDropsSmoothedZoomImmediatelyAndKeepsTheBase)
{
	CDynamicFovZoom Zoom;
	const float Base = 1.25f;
	const float Previous = Zoom.Apply(Base, 2.0f);
	const float Factor = QmCameraEffects::UpdateDynamicFovFactor(2.0f, 1.0f, 0.0f, 100, true);
	EXPECT_FLOAT_EQ(Factor, 1.0f);
	const float FngZoom = Zoom.Apply(Zoom.Remove(Previous), Factor);
	EXPECT_FLOAT_EQ(FngZoom, Base);
	EXPECT_FALSE(Zoom.Active());
	EXPECT_FLOAT_EQ(QmCameraEffects::UpdateDynamicFovFactor(Factor, 3.0f, 0.1f, 0, true), 1.0f);
	EXPECT_FLOAT_EQ(QmCameraEffects::UpdateDynamicFovFactor(Factor, 3.0f, 0.1f, 50, false), 2.0f);
}

TEST(QmFollowMotion, CameraDriftChangesTheViewWithoutChangingAimOrPersistingThroughReset)
{
	QmCameraEffects::SFollowMotion Motion;
	Motion.m_Offset = {10, 8};
	Motion.m_TargetOffset = vec2(24, -10);
	Motion.m_Drift = {-13, 0};
	Motion.m_DynamicFov = 1.5f;
	const auto During = Motion.View(vec2(100, 50), 2.0f);
	const vec2 Mouse(30, 80);
	EXPECT_EQ(During.Center(), vec2(97, 58));
	const auto WorldCursor = [&](const QmCameraEffects::SLocalView &View) {
		return QmPracticeCursorWorldPosition(View.Cursor(Mouse), View.Center(), View.m_Zoom, false);
	};
	EXPECT_EQ(WorldCursor(During), vec2(136, 220));
	Motion.ResetEffects();
	const auto After = Motion.View(vec2(100, 50), 2.0f);
	EXPECT_EQ(After.Center(), vec2(110, 58));
	EXPECT_EQ(After.Cursor(Mouse), vec2(123, 139));
	EXPECT_EQ(WorldCursor(After), WorldCursor(During));
	EXPECT_FLOAT_EQ(Motion.m_DynamicFov, 1.0f);
}

TEST(QmFollowMotion, VerticalAimStaysOnTheHookLineAcrossDriftAndZoom)
{
	QmCameraEffects::SFollowMotion Motion;
	Motion.m_Offset = {12, -6};
	Motion.m_TargetOffset = vec2(0, -24);
	const vec2 Mouse(0, -80);
	const vec2 Tee(100.25f, 200);
	for(float Zoom : {0.5f, 1.0f, 2.0f, 3.0f})
	{
		Motion.ResetEffects();
		const auto Still = Motion.View(Tee, Zoom);
		const auto Target = QmPracticeCursorWorldPosition(Still.Cursor(Mouse), Still.Center(), Zoom, false);
		ASSERT_FLOAT_EQ(Target.x, Tee.x);
		for(float Drift : {-24.0f, 24.0f})
		{
			Motion.m_Drift = {Drift, 0};
			const auto View = Motion.View(Tee, Zoom);
			EXPECT_EQ(QmPracticeCursorWorldPosition(View.Cursor(Mouse), View.Center(), Zoom, false), Target);
			if(Zoom == 1.0f)
				EXPECT_EQ(View.Cursor(Mouse), Still.Cursor(Mouse));
		}
	}
}

TEST(QmFollowMotion, ExtremeZoomKeepsCursorAtTheRenderedTeeColumn)
{
	QmCameraEffects::SFollowMotion Motion;
	Motion.m_Drift = {24, 0};
	const vec2 Tee(128, 64);
	for(float Zoom : {0.01f, 2000.0f, 10000.0f})
	{
		const auto View = Motion.View(Tee, Zoom);
		const vec2 Target = View.Cursor(vec2(0, -100));
		ASSERT_TRUE(std::isfinite(Target.x) && std::isfinite(Target.y));
		EXPECT_NEAR(Target.x - View.Center().x, (Tee.x - View.Center().x) / Zoom, 0.00001f);
	}
}

TEST(QmFollowMotion, SwitchingTeeKeepsIndependentOffsetAndSpeedHistory)
{
	QmCameraEffects::SFollowMotion aTee[2]{};
	aTee[0].m_Offset = {-10, 4};
	aTee[0].m_SpeedBias = 7.0f;
	aTee[0].m_Drift = {-50, 0};
	const vec2 Origin(30, 40);
	EXPECT_EQ(aTee[1].View(Origin, 1).Center(), Origin);
	EXPECT_FLOAT_EQ(aTee[1].m_SpeedBias, 0.5f);
	aTee[1].m_Offset = {9, 8};
	EXPECT_EQ(aTee[0].View(Origin, 1).Center(), vec2(-30, 44));
}

TEST(QmFollowMotion, AccumulatesSmallCorrectionsBeforePublishingTheView)
{
	QmCameraEffects::SFollowMotion Motion;
	Motion.m_Offset = {200.0, -200.0};
	Motion.m_Drift = {40.0, 0.0};
	Motion.m_DynamicFov = 1.002;
	constexpr float FrameTime = 1.0f / 6000;
	for(int Frame = 0; Frame < 6000; ++Frame)
	{
		Motion.Approach(Motion.m_Offset, vec2(200.05f, -200.05f), FrameTime * 0.5f);
		Motion.Approach(Motion.m_Drift, vec2(40.05f, 0), FrameTime * 0.1f);
		Motion.m_DynamicFov = QmCameraEffects::UpdateDynamicFovFactor(Motion.m_DynamicFov, 1.0f, FrameTime, 100, false);
	}
	const auto View = Motion.View(vec2(0, 0), 1.0f);
	EXPECT_NEAR(View.m_Follow.x, 200.01967f, 0.00002f);
	EXPECT_EQ(View.m_Follow.y, -View.m_Follow.x);
	EXPECT_NEAR(View.m_Drift.x, 40.00476f, 0.00001f);
	EXPECT_NEAR(Motion.DynamicFov(), 1.00181f, 0.000001f);
	Motion.Approach(Motion.m_Offset, vec2(-80, 8), 1.5f);
	Motion.Approach(Motion.m_Offset, vec2(50, 50), 0.0f);
	EXPECT_EQ(Motion.Offset(), vec2(-80, 8));
}
