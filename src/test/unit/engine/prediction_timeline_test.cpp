#include <engine/client/graph.h>
#include <engine/client/prediction_timeline.h>

#include <gtest/gtest.h>

namespace
{
	constexpr int64_t MS = time_freq() / 1000;
	constexpr int64_t START = 10 * time_freq();

	class PredictionTimeline : public testing::Test
	{
	protected:
		CPredictionTimeline m_Timeline{START};
		CGraph m_Graph{16, 2, true};

		void SetUp() override
		{
			m_Timeline.ResetGame(0, 900 * MS, START);
			m_Timeline.ResetGame(1, 875 * MS, START);
			m_Timeline.ResetPrediction(1000 * MS, START, true);
		}

		auto Publish(int Conn, int64_t At, int64_t Margin, bool Smooth = false)
		{
			m_Timeline.BeginFrame(Conn, At, Smooth, [Margin](int64_t, int64_t) { return Margin; });
			return m_Timeline.FrameAt(Conn, At);
		}
	};
}

TEST_F(PredictionTimeline, NetworkEstimateDoesNotFeedBackItsOwnMargin)
{
	const auto Initial = Publish(0, START, 15 * MS);
	EXPECT_EQ(Initial.m_AppliedMargin, 15 * MS);
	EXPECT_EQ(Initial.m_Window.m_Predicted, 1015 * MS);
	const auto At = START + 7 * MS;
	m_Timeline.BeginFrame(0, At, false, [](int64_t Base, int64_t Game) {
		EXPECT_EQ(Base - Game, 100 * MS);
		return 20 * MS;
	});
	const auto Frame = m_Timeline.FrameAt(0, At);
	EXPECT_EQ(Frame.m_Window.m_At, At);
	EXPECT_EQ(Frame.m_Window.m_Predicted, 1027 * MS);
	EXPECT_EQ(Frame.m_AppliedMargin, 20 * MS);
	EXPECT_FLOAT_EQ(Frame.m_Window.LeadMs(), 120.0f);
}

TEST_F(PredictionTimeline, PlanningAnEarlyWakeCannotAdvanceThePublishedFrame)
{
	const auto Frame = Publish(0, START, 12 * MS);
	EXPECT_EQ(m_Timeline.PredictAt(START + 8 * MS), 1020 * MS);
	const auto Same = m_Timeline.FrameAt(0, START);
	EXPECT_EQ(Same.m_Window.m_At, START);
	EXPECT_EQ(Same.m_Window.m_Predicted, Frame.m_Window.m_Predicted);
	EXPECT_EQ(Same.m_AppliedMargin, Frame.m_AppliedMargin);
	EXPECT_EQ(m_Timeline.FrameAt(0, START + MS).m_Window.m_Predicted, 1013 * MS);
}

TEST_F(PredictionTimeline, SwitchingViewsSharesOnlyTheInputClock)
{
	const auto Main = Publish(0, START, 14 * MS);
	const auto Dummy = m_Timeline.FrameAt(1, START);
	EXPECT_EQ(Dummy.m_Connection, 1);
	EXPECT_EQ(Dummy.m_Window.m_Game, 875 * MS);
	EXPECT_EQ(Dummy.m_Window.m_Predicted, Main.m_Window.m_Predicted);
	EXPECT_EQ(Dummy.m_AppliedMargin, Main.m_AppliedMargin);
	m_Timeline.ResetGame(1, 450 * MS, START);
	EXPECT_EQ(m_Timeline.FrameAt(1, START).m_Window.m_Game, 450 * MS);
	EXPECT_EQ(m_Timeline.FrameAt(0, START).m_Window.m_Game, 900 * MS);
	m_Timeline.ResetGame(0, 640 * MS, START);
	EXPECT_EQ(m_Timeline.FrameAt(0, START).m_Window.m_Game, 640 * MS);
}

TEST_F(PredictionTimeline, RebaseInvalidatesThePacketClockEvenWithinTheSameFrame)
{
	const auto Before = Publish(0, START, 20 * MS);
	m_Timeline.ResetPrediction(960 * MS, START);
	const auto Reset = m_Timeline.FrameAt(0, START);
	EXPECT_EQ(Reset.m_AppliedMargin, 0);
	EXPECT_EQ(Reset.m_Window.m_Predicted, 960 * MS);
	EXPECT_EQ(Reset.m_Window.m_Game, Before.m_Window.m_Game);
	EXPECT_EQ(Before.m_Window.m_Predicted, 1020 * MS);
}

TEST_F(PredictionTimeline, SmoothModeStartsAtTheCurrentValueAndMovesOnlyWithElapsedTime)
{
	Publish(0, START, 12 * MS);
	const auto Start = Publish(0, START, 28 * MS, true);
	EXPECT_EQ(Start.m_AppliedMargin, 12 * MS);
	const auto Later = Publish(0, START + 5 * MS, 28 * MS, true);
	EXPECT_GT(Later.m_AppliedMargin, Start.m_AppliedMargin);
	EXPECT_LT(Later.m_AppliedMargin, 28 * MS);
	for(int i = 0; i < 100; ++i)
	{
		const auto Same = Publish(0, START + 5 * MS, 28 * MS, true);
		EXPECT_EQ(Same.m_AppliedMargin, Later.m_AppliedMargin);
		EXPECT_EQ(Same.m_Window.m_Predicted, Later.m_Window.m_Predicted);
	}
	EXPECT_EQ(Publish(0, START + 5 * MS, 7 * MS).m_AppliedMargin, 7 * MS);
	EXPECT_EQ(Publish(0, START + 5 * MS, 20 * MS, true).m_AppliedMargin, 7 * MS);
}

TEST_F(PredictionTimeline, SnapshotAndFeedbackAffectOnlyTheirOwnClocks)
{
	Publish(0, START, 10 * MS);
	m_Timeline.CorrectGame(1, m_Graph, 895 * MS, 5, START);
	const auto Status = m_Timeline.CorrectPrediction(m_Graph, 1010 * MS, 4, START);
	EXPECT_EQ(Status, CSmoothTime::EUpdateStatus::STABLE);
	const auto Next = Publish(1, START + 50 * MS, 10 * MS);
	EXPECT_GT(Next.m_Window.m_Game, 925 * MS);
	EXPECT_EQ(m_Timeline.GameAt(0, START + 50 * MS), 950 * MS);
	EXPECT_EQ(Next.m_Window.m_Predicted, 1070 * MS);
	EXPECT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1800 * MS, -100, START + 50 * MS), CSmoothTime::EUpdateStatus::IGNORED_SPIKE);
	EXPECT_EQ(m_Timeline.PredictAt(START + 51 * MS), 1071 * MS);
}

TEST_F(PredictionTimeline, LateInputAcceleratesOnlyTheRemainingPrediction)
{
	m_Timeline.ResetPrediction(1000 * MS, START);
	ASSERT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1040 * MS, 5, START), CSmoothTime::EUpdateStatus::STABLE);
	const auto At = START + 100 * MS;
	const auto Before = Publish(0, At, 0);
	ASSERT_EQ(Before.m_Window.m_Predicted, 1108 * MS);

	EXPECT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1148 * MS, -10, At), CSmoothTime::EUpdateStatus::UNSTABLE);
	EXPECT_EQ(m_Timeline.FrameAt(0, At).m_Window.m_Predicted, Before.m_Window.m_Predicted);
	EXPECT_EQ(m_Timeline.PredictAt(At + 125 * MS), 1253 * MS);
	EXPECT_EQ(m_Timeline.PredictAt(At + 250 * MS), 1398 * MS);
}

TEST_F(PredictionTimeline, LateSnapshotCannotRewindAnAlreadySampledGameClock)
{
	m_Timeline.CorrectGame(0, m_Graph, 860 * MS, 5, START);
	const auto At = START + 100 * MS;
	const auto Before = Publish(0, At, 12 * MS);
	ASSERT_EQ(Before.m_Window.m_Game, 992 * MS);

	m_Timeline.CorrectGame(0, m_Graph, 952 * MS, -10, At);
	const auto Same = m_Timeline.FrameAt(0, At);
	EXPECT_EQ(Same.m_Window.m_Game, Before.m_Window.m_Game);
	EXPECT_EQ(Same.m_Window.m_Predicted, Before.m_Window.m_Predicted);
	EXPECT_EQ(m_Timeline.GameAt(0, At + 125 * MS), 1097 * MS);
	EXPECT_EQ(m_Timeline.GameAt(1, At + 125 * MS), 1100 * MS);
}

TEST_F(PredictionTimeline, StableAndRepeatedCorrectionsKeepTheSameTimeAndUseTheLatestTarget)
{
	m_Timeline.ResetPrediction(1000 * MS, START);
	m_Timeline.CorrectPrediction(m_Graph, 1040 * MS, 5, START);
	m_Timeline.CorrectPrediction(m_Graph, 1040 * MS, -10, START);
	const auto At = START + 125 * MS;
	const auto Before = m_Timeline.PredictAt(At);
	ASSERT_EQ(Before, 1145 * MS);
	EXPECT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1185 * MS, 8, At), CSmoothTime::EUpdateStatus::STABLE);
	EXPECT_EQ(m_Timeline.PredictAt(At), Before);
	EXPECT_EQ(m_Timeline.PredictAt(At + 125 * MS), 1289 * MS);
	m_Timeline.CorrectPrediction(m_Graph, 1195 * MS, 8, At);
	EXPECT_EQ(m_Timeline.PredictAt(At), Before);
	EXPECT_EQ(m_Timeline.PredictAt(At + 500 * MS), 1695 * MS);
}

TEST_F(PredictionTimeline, IgnoredSpikesKeepTheEntireTrajectoryUntilTheThirdSample)
{
	m_Timeline.ResetPrediction(1000 * MS, START);
	m_Timeline.CorrectPrediction(m_Graph, 1040 * MS, 5, START);
	const auto At = START + 125 * MS;
	const auto Before = m_Timeline.PredictAt(At);
	const auto Later = m_Timeline.PredictAt(At + 125 * MS);
	for(int i = 0; i < 2; ++i)
	{
		EXPECT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1200 * MS, -51, At), CSmoothTime::EUpdateStatus::IGNORED_SPIKE);
		EXPECT_EQ(m_Timeline.PredictAt(At), Before);
		EXPECT_EQ(m_Timeline.PredictAt(At + 125 * MS), Later);
	}
	EXPECT_EQ(m_Timeline.CorrectPrediction(m_Graph, 1200 * MS, -51, At), CSmoothTime::EUpdateStatus::UNSTABLE);
	EXPECT_EQ(m_Timeline.PredictAt(At), Before);
	EXPECT_EQ(m_Timeline.PredictAt(At + 250 * MS), 1450 * MS);
}

TEST_F(PredictionTimeline, CorrectingWhileTheMarginRisesKeepsItsProgressSeparateFromTheBaseClock)
{
	m_Timeline.ResetPrediction(1000 * MS, START);
	Publish(0, START, 12 * MS);
	Publish(0, START, 28 * MS, true);
	m_Timeline.CorrectPrediction(m_Graph, 1052 * MS, 5, START);
	const auto At = START + 125 * MS;
	const auto Before = m_Timeline.FrameAt(0, At);
	ASSERT_EQ(Before.m_AppliedMargin, 14 * MS);
	ASSERT_EQ(Before.m_Window.m_Predicted, 1149 * MS);
	m_Timeline.CorrectPrediction(m_Graph, 1189 * MS, -10, At);
	const auto Same = m_Timeline.FrameAt(0, At);
	EXPECT_EQ(Same.m_AppliedMargin, Before.m_AppliedMargin);
	EXPECT_EQ(Same.m_Window.m_Predicted, Before.m_Window.m_Predicted);
	const auto Later = m_Timeline.FrameAt(0, At + 250 * MS);
	EXPECT_EQ(Later.m_AppliedMargin, 18 * MS);
	EXPECT_EQ(Later.m_Window.m_Predicted, 1443 * MS);
}
