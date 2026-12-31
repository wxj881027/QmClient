#include <engine/shared/config.h>

#include <game/client/components/qmclient/jelly_tee.h>

#include <gtest/gtest.h>

#include <initializer_list>
#include <limits>

namespace
{
	class QmJellyTee : public testing::Test
	{
		const int m_SavedStrength = g_Config.m_QmJellyTeeStrength;
		const int m_SavedDuration = g_Config.m_QmJellyTeeDuration;

	protected:
		CQmJelly m_Jelly{nullptr};
		static constexpr vec2 LOOK{1.0f, 0.0f};

		void SetUp() override
		{
			g_Config.m_QmJellyTeeStrength = 100;
			g_Config.m_QmJellyTeeDuration = 30;
		}

		void TearDown() override
		{
			g_Config.m_QmJellyTeeStrength = m_SavedStrength;
			g_Config.m_QmJellyTeeDuration = m_SavedDuration;
		}

		static void ExpectPose(const SQmJellyDeform &Actual, const SQmJellyDeform &Expected, float Tolerance = 0.000002f)
		{
			EXPECT_NEAR(Actual.m_BodyScale.x, Expected.m_BodyScale.x, Tolerance);
			EXPECT_NEAR(Actual.m_BodyScale.y, Expected.m_BodyScale.y, Tolerance);
			EXPECT_NEAR(Actual.m_FeetScale.x, Expected.m_FeetScale.x, Tolerance);
			EXPECT_NEAR(Actual.m_FeetScale.y, Expected.m_FeetScale.y, Tolerance);
			EXPECT_NEAR(Actual.m_BodyAngle, Expected.m_BodyAngle, Tolerance);
			EXPECT_NEAR(Actual.m_FeetAngle, Expected.m_FeetAngle, Tolerance);
		}
	};
}

TEST_F(QmJellyTee, PreviewMovesOnTheFirstSubMillisecondFrame)
{
	const auto First = m_Jelly.GetPreviewDeform(0, true, true, LOOK, 1.0f / 6000);
	// 点击赋予 2.2 的压缩初速，第一小步就应有位移，不能等满 1/240 秒。
	EXPECT_NEAR(First.m_BodyScale.y, 1.0f - 0.34f * 2.2f / 6000, 0.000001f);
	EXPECT_LT(First.m_BodyScale.y, 1.0f);
	const auto Whole = m_Jelly.GetPreviewDeform(1, true, true, LOOK, 1.0f / 240);
	EXPECT_GT(First.m_BodyScale.y, Whole.m_BodyScale.y);
	auto Fine = First;
	for(int Frame = 1; Frame < 25; ++Frame)
		Fine = m_Jelly.GetPreviewDeform(0, true, false, LOOK, 1.0f / 6000);
	ExpectPose(Fine, Whole);
}

TEST_F(QmJellyTee, LongRecordingFrameKeepsAllElapsedTimeAcrossDurationSettings)
{
	for(int Duration : {1, 30, 53, 100, 500})
	{
		SCOPED_TRACE(Duration);
		m_Jelly.Reset();
		g_Config.m_QmJellyTeeDuration = Duration;
		const auto Whole = m_Jelly.GetPreviewDeform(0, true, true, LOOK, 0.25f);
		SQmJellyDeform Fine;
		for(int Frame = 0; Frame < 500; ++Frame)
			Fine = m_Jelly.GetPreviewDeform(1, true, Frame == 0, LOOK, 1.0f / 2000);
		EXPECT_GT(Whole.m_BodyScale.x, 1.0f);
		ExpectPose(Fine, Whole);
	}
}

TEST_F(QmJellyTee, DurationChangesTakeEffectEvenWhenFrameLengthDoesNot)
{
	const auto Fast = m_Jelly.GetPreviewDeform(0, true, true, LOOK, 0.1f);
	g_Config.m_QmJellyTeeDuration = 500;
	const auto Slow = m_Jelly.GetPreviewDeform(1, true, true, LOOK, 0.1f);
	EXPECT_GT(Slow.m_BodyScale.x, Fast.m_BodyScale.x);
	CQmJelly Fresh(nullptr);
	ExpectPose(Slow, Fresh.GetPreviewDeform(0, true, true, LOOK, 0.1f));
}

TEST_F(QmJellyTee, ReversalLandingAndSustainedWallPressureUseTheSameElapsedTime)
{
	const auto At = [&](int Frames) {
		CQmJelly::CState State;
		const vec2 Before{10, 13};
		const vec2 After{-6, 0};
		m_Jelly.GetDeform(State, Before, Before, LOOK, true, false, 0.0f);
		SQmJellyDeform Pose;
		for(int Frame = 0; Frame < Frames; ++Frame)
			Pose = m_Jelly.GetDeform(State, Before, After, LOOK, false, false, 0.1f / Frames, {0.39f, -0.1f}, 0.75f);
		return Pose;
	};
	const auto Recorded = At(1);
	EXPECT_LT(Recorded.m_FeetScale.y, 1.0f);
	EXPECT_GT(Recorded.m_BodyScale.x, 1.0f);
	ExpectPose(At(6), Recorded);
	ExpectPose(At(24), Recorded);
	ExpectPose(At(600), Recorded);
}

TEST_F(QmJellyTee, RepeatingTheLandingSnapshotDoesNotKeepPressingTheTeeDown)
{
	CQmJelly::CState Held;
	const vec2 Before{0, 16};
	m_Jelly.GetDeform(Held, Before, Before, LOOK, true, false, 0.01f);
	const auto Landed = m_Jelly.GetDeform(Held, Before, {}, LOOK, false, false, 0.02f);
	ASSERT_LT(Landed.m_FeetScale.y, 1.0f);
	auto Released = Held;
	for(int Frame = 0; Frame < 10; ++Frame)
	{
		const auto Repeated = m_Jelly.GetDeform(Held, Before, {}, LOOK, false, false, 0.01f);
		const auto NextTick = m_Jelly.GetDeform(Released, {}, {}, LOOK, false, false, 0.01f);
		ExpectPose(Repeated, NextTick);
	}
	ExpectPose(m_Jelly.GetDeform(Held, Before, {}, LOOK, false, false, 8.0f), {});
}

TEST_F(QmJellyTee, InterpolatedBrakingAndLandingKeepTheImpulseAcrossTheTickBoundary)
{
	g_Config.m_QmJellyTeeDuration = 100;
	const vec2 Before{10, 18};
	const auto Stop = [&](int Frames, bool NextSnapshot) {
		CQmJelly::CState State;
		m_Jelly.GetDeform(State, Before, Before, LOOK, true, false, 0.0f);
		for(int Frame = 1; Frame <= Frames; ++Frame)
		{
			const vec2 Start = NextSnapshot && Frame == Frames ? vec2{} : Before;
			const vec2 Velocity = Before * (1.0f - static_cast<float>(Frame) / Frames);
			m_Jelly.GetDeform(State, Start, Velocity, LOOK, false, false, 0.02f / Frames);
		}
		return m_Jelly.GetDeform(State, {}, {}, LOOK, false, false, 0.08f);
	};
	const auto Direct = Stop(1, false);
	ASSERT_GT(Direct.m_BodyScale.x, 1.003f);
	ExpectPose(Stop(1, true), Direct);
	// 逐渐刹停与瞬间刹停的受力时刻相差至多一个 tick，允许对应的相位差。
	ExpectPose(Stop(120, true), Direct, 0.002f);
	ExpectPose(Stop(120, true), Stop(120, false));
}

TEST_F(QmJellyTee, ReversalKeepsTheStopBetweenOppositeVelocities)
{
	g_Config.m_QmJellyTeeDuration = 100;
	const vec2 Before{10, 0};
	const auto Reverse = [&](int Frames) {
		CQmJelly::CState State;
		m_Jelly.GetDeform(State, Before, Before, LOOK, false, false, 0.0f);
		for(int Frame = 1; Frame <= Frames; ++Frame)
		{
			const vec2 Velocity = Before * (1.0f - 2.0f * Frame / Frames);
			m_Jelly.GetDeform(State, Before, Velocity, -LOOK, false, false, 0.02f / Frames);
		}
		return m_Jelly.GetDeform(State, -Before, -Before, -LOOK, false, false, 0.08f);
	};
	const auto Direct = Reverse(1);
	ASSERT_LT(Direct.m_FeetScale.y, 0.999f);
	ExpectPose(Reverse(120), Direct, 0.00085f);
}

TEST_F(QmJellyTee, PauseDoesNotConsumeInputOrAlterTheRunningSpring)
{
	CQmJelly::CState State;
	const auto Moving = m_Jelly.GetDeform(State, {}, {6, -9}, LOOK, true, true, 0.04f);
	auto Uninterrupted = State;
	for(float Delta : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
	{
		const auto Paused = m_Jelly.GetDeform(State, {6, -9}, {-11, 0}, -LOOK, false, false, Delta, {1, 1}, 1.0f);
		ExpectPose(Paused, Moving, 0.0f);
	}
	const auto Resumed = m_Jelly.GetDeform(State, {6, -9}, {}, LOOK, false, false, 0.02f);
	ExpectPose(Resumed, m_Jelly.GetDeform(Uninterrupted, {6, -9}, {}, LOOK, false, false, 0.02f));
}

TEST_F(QmJellyTee, IndependentBodyGhostAndPreviewStatesSurviveOtherRoutesResetting)
{
	CQmJelly::CState Body;
	CQmJelly::CState Ghost;
	const auto First = m_Jelly.GetDeform(Body, {}, {}, LOOK, false, false, 0.03f, {1, 0}, 1.0f);
	EXPECT_LT(First.m_FeetScale.y, 1.0f);
	auto Alone = Body;
	ExpectPose(m_Jelly.GetDeform(Ghost, {}, {}, LOOK, false, false, 0.03f), {});
	m_Jelly.GetDeform(Ghost, {}, {-8, 7}, -LOOK, true, true, 0.03f);
	m_Jelly.GetPreviewDeform(0, true, true, LOOK, 0.03f);
	ExpectPose(m_Jelly.GetPreviewDeform(1, true, false, LOOK, 0.03f), {});
	ExpectPose(m_Jelly.GetPreviewDeform(3, true, true, LOOK, 0.03f), {});
	m_Jelly.Reset();
	ExpectPose(m_Jelly.GetPreviewDeform(0, true, false, LOOK, 0.03f), {});
	Ghost = {};
	ExpectPose(m_Jelly.GetDeform(Ghost, {}, {}, LOOK, false, false, 0.03f), {});
	const auto Reference = m_Jelly.GetDeform(Alone, {}, {}, LOOK, false, false, 0.02f);
	ExpectPose(m_Jelly.GetDeform(Body, {}, {}, LOOK, false, false, 0.02f), Reference);
}

TEST_F(QmJellyTee, DisabledPreviewForgetsItsClickAndZeroTimeDefersItsMovement)
{
	ExpectPose(m_Jelly.GetPreviewDeform(2, true, true, LOOK, 0.0f), {});
	EXPECT_LT(m_Jelly.GetPreviewDeform(2, true, false, LOOK, 0.01f).m_BodyScale.y, 1.0f);
	ExpectPose(m_Jelly.GetPreviewDeform(2, false, false, LOOK, 0.01f), {});
	ExpectPose(m_Jelly.GetPreviewDeform(2, true, false, LOOK, 0.01f), {});
	m_Jelly.GetPreviewDeform(2, true, true, LOOK, 0.01f);
	g_Config.m_QmJellyTeeStrength = 0;
	ExpectPose(m_Jelly.GetPreviewDeform(2, true, true, LOOK, 0.01f), {});
	g_Config.m_QmJellyTeeStrength = 100;
	ExpectPose(m_Jelly.GetPreviewDeform(2, true, false, LOOK, 0.01f), {});
}
