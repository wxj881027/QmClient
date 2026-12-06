#include <base/str.h>

#include <game/client/QmUi/QmFinishSummaryPresentation.h>

#include <gtest/gtest.h>

namespace
{
	using namespace qm_finish_summary;

	TNumberTargets Targets()
	{
		TNumberTargets Result;
		Result.fill(-1.0);
		Result[static_cast<size_t>(ENumber::TIME)] = 6000.0;
		Result[static_cast<size_t>(ENumber::POINTS)] = 100.0;
		return Result;
	}
}

TEST(QmFinishSummaryPresentation, WaitsForExpandedShellBeforeRevealingDetails)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 10.0, false, 2, Values);
	Presentation.Update(1, 20.0, false, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::MAP), 0.0f);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), 0.0);
	EXPECT_FALSE(Presentation.Complete());
	Presentation.Update(1, 20.0, true, 2, Values);
	Presentation.Update(1, 20.3, true, 2, Values);
	EXPECT_GT(Presentation.Number(ENumber::TIME), 0.0);
}

TEST(QmFinishSummaryPresentation, LateRankGainPlaysOnceAndResetsForANewCard)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 4.0, true, 2, Values);
	EXPECT_FALSE(Presentation.RankGainTime());
	Presentation.Update(1, 4.1, true, 2, Values, -1, true);
	EXPECT_EQ(Presentation.RankGainTime(), 0.0f);
	Presentation.Update(1, 4.6, true, 2, Values, -1, true);
	EXPECT_EQ(Presentation.RankGainTime(), 0.5f);
	Presentation.Update(1, 7.0, true, 2, Values, -1, true);
	EXPECT_EQ(Presentation.RankGainTime(), 0.75f);
	Presentation.Update(2, 8.0, true, 2, Values);
	EXPECT_FALSE(Presentation.RankGainTime());
}

TEST(QmFinishSummaryPresentation, ReducedMotionKeepsRankGainStaticWhenMotionIsEnabledAgain)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 3.0, true, 0, Values, -1, true);
	EXPECT_EQ(Presentation.RankGainTime(), 0.75f);
	Presentation.Update(1, 3.1, true, 2, Values, -1, true);
	EXPECT_EQ(Presentation.RankGainTime(), 0.75f);
}

TEST(QmFinishSummaryPresentation, TimeCountsAtCenterBeforeMovingToTopLeft)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.05, true, 2, Values);
	EXPECT_GT(Presentation.TimeAppear(), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 0.0f);
	Presentation.Update(1, 0.38, true, 2, Values);
	EXPECT_GT(Presentation.TimePlacement(), 0.0f);
	EXPECT_LT(Presentation.TimePlacement(), 1.0f);
	Presentation.Update(1, 0.80, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 1.0f);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), 6000.0);
}

TEST(QmFinishSummaryPresentation, MetadataAppearsInFieldOrder)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.20, true, 2, Values);
	EXPECT_GT(Presentation.FieldAlpha(EField::MAP), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::MAPPER), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::POINTS), 0.0f);
	Presentation.Update(1, 0.35, true, 2, Values);
	EXPECT_GT(Presentation.FieldAlpha(EField::MAP), Presentation.FieldAlpha(EField::MAPPER));
	EXPECT_GT(Presentation.FieldAlpha(EField::MAPPER), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::LOCAL_RANK), 0.0f);
}

TEST(QmFinishSummaryPresentation, PointsWaitForTheirFieldThenCountFromZero)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.5, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 0.0);
	Presentation.Update(1, 0.9, true, 2, Values);
	EXPECT_GT(Presentation.Number(ENumber::POINTS), 0.0);
	EXPECT_LT(Presentation.Number(ENumber::POINTS), 100.0);
	EXPECT_FALSE(Presentation.Complete());
	Presentation.Update(1, 4.3, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 100.0);
	EXPECT_TRUE(Presentation.Complete());
}

TEST(QmFinishSummaryPresentation, RevisedTargetContinuesFromCurrentNumber)
{
	CPresentation Presentation;
	auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.25, true, 2, Values);
	const double Before = Presentation.Number(ENumber::TIME);
	Values[static_cast<size_t>(ENumber::TIME)] = 8000.0;
	Presentation.Update(1, 0.25, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), Before);
	Presentation.Update(1, 0.5, true, 2, Values);
	EXPECT_GT(Presentation.Number(ENumber::TIME), Before);
	EXPECT_LT(Presentation.Number(ENumber::TIME), 8000.0);
	Presentation.Update(1, 1.0, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), 8000.0);
}

TEST(QmFinishSummaryPresentation, FirstFinishStartsAtPreviousTotalWithFullMapAward)
{
	CPresentation Presentation;
	auto Values = Targets();
	Values[static_cast<size_t>(ENumber::POINTS)] = 5371;
	Values[static_cast<size_t>(ENumber::GAIN)] = 5;
	Presentation.Update(1, 0.0, true, 2, Values, -1, false, 5366);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 5366);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::GAIN), 5);
	Presentation.Update(1, 3.0, true, 2, Values, -1, false, 5366);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 5371);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::GAIN), 5);
}

TEST(QmFinishSummaryPresentation, AsyncUpdateKeepsCompletedEntrance)
{
	CPresentation Presentation;
	auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 4.5, true, 2, Values);
	Values[static_cast<size_t>(ENumber::POINTS)] = 150.0;
	Presentation.Update(1, 5.0, true, 2, Values);
	EXPECT_TRUE(Presentation.Complete());
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::MAP), 1.0f);
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 1.0f);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 100.0);
	Presentation.Update(1, 5.7, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 150.0);
}

TEST(QmFinishSummaryPresentation, LateRanksRevealIndependentlyWithoutRestartingTheCard)
{
	CPresentation Presentation;
	auto Values = Targets();
	Values[static_cast<size_t>(ENumber::LOCAL_RANK)] = 4.0;
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.6, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::LOCAL_RANK), Presentation.FieldAlpha(EField::LOCAL_RANK));

	Values[static_cast<size_t>(ENumber::RANK)] = 120.0;
	Presentation.Update(1, 5.0, true, 2, Values);
	EXPECT_TRUE(Presentation.Complete());
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::LOCAL_RANK), 1.0f);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::RANK), 0.0f);

	Values[static_cast<size_t>(ENumber::CHINA_RANK)] = 30.0;
	Presentation.Update(1, 5.2, true, 2, Values);
	EXPECT_GT(Presentation.RankValueReveal(EField::RANK), 0.0f);
	EXPECT_LT(Presentation.RankValueReveal(EField::RANK), 1.0f);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::CHINA_RANK), 0.0f);

	Presentation.Update(1, 5.4, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::RANK), 1.0f);
	EXPECT_GT(Presentation.RankValueReveal(EField::CHINA_RANK), 0.0f);
	EXPECT_LT(Presentation.RankValueReveal(EField::CHINA_RANK), 1.0f);

	Presentation.Update(1, 5.6, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::CHINA_RANK), 1.0f);
}

TEST(QmFinishSummaryPresentation, LateRanksRemainStaticAfterAnimationWasDisabled)
{
	CPresentation Presentation;
	auto Values = Targets();
	Presentation.Update(1, 0.0, true, 0, Values);

	Values[static_cast<size_t>(ENumber::RANK)] = 120.0;
	Presentation.Update(1, 5.0, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.RankValueReveal(EField::RANK), 1.0f);
}

TEST(QmFinishSummaryPresentation, DisablingMotionSettlesAllFieldsAndNumbers)
{
	CPresentation Presentation;
	auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.2, true, 0, Values);
	EXPECT_TRUE(Presentation.Complete());
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 1.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::POINTS), 1.0f);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 100.0);
	Values[static_cast<size_t>(ENumber::POINTS)] = 150.0;
	Presentation.Update(1, 0.3, true, 0, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 150.0);
	Presentation.Update(1, 0.4, true, 2, Values);
	EXPECT_TRUE(Presentation.Complete());
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::POINTS), 150.0);
}

TEST(QmFinishSummaryPresentation, MotionDisabledStartsInFinalState)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, false, 0, Values);
	EXPECT_TRUE(Presentation.Complete());
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), 6000.0);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::MAP), 1.0f);
}

TEST(QmFinishSummaryPresentation, NewFinishStartsItsOwnPresentation)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 3.0, true, 2, Values);
	Presentation.Update(2, 4.0, true, 2, Values);
	EXPECT_FALSE(Presentation.Complete());
	EXPECT_FLOAT_EQ(Presentation.TimePlacement(), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.FieldAlpha(EField::MAP), 0.0f);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), 0.0);
}

TEST(QmFinishSummaryPresentation, RepeatedFrameDoesNotAdvanceOrRestart)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 0.3, true, 2, Values);
	const double Before = Presentation.Number(ENumber::TIME);
	Presentation.Update(1, 0.3, true, 2, Values);
	EXPECT_DOUBLE_EQ(Presentation.Number(ENumber::TIME), Before);
}

TEST(QmFinishSummaryPresentation, NumberColorProgressFollowsCountAndKeepsFinalGradient)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 10.0, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 0.0f);
	Presentation.Update(1, 10.25, true, 2, Values);
	EXPECT_GT(Presentation.NumberColorProgress(ENumber::TIME), 0.0f);
	EXPECT_LT(Presentation.NumberColorProgress(ENumber::TIME), 1.0f);
	Presentation.Update(1, 12.0, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 1.0f);
	Presentation.Update(1, 14.0, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 1.0f);
}

TEST(QmFinishSummaryPresentation, RetargetKeepsCurrentNumberColor)
{
	CPresentation Presentation;
	auto Values = Targets();
	Presentation.Update(1, 10.0, true, 2, Values);
	Presentation.Update(1, 10.25, true, 2, Values);
	const float Before = Presentation.NumberColorProgress(ENumber::TIME);
	Values[static_cast<size_t>(ENumber::TIME)] = 12000.0;
	Presentation.Update(1, 10.25, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), Before);
	Presentation.Update(1, 10.5, true, 2, Values);
	EXPECT_GT(Presentation.NumberColorProgress(ENumber::TIME), Before);
}

TEST(QmFinishSummaryPresentation, DisabledMotionSettlesNumberColorImmediately)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 10.0, true, 0, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 1.0f);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::POINTS), 1.0f);
	Presentation.Update(1, 10.1, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 1.0f);
	Presentation.Update(2, 11.0, true, 2, Values);
	EXPECT_FLOAT_EQ(Presentation.NumberColorProgress(ENumber::TIME), 0.0f);
}

TEST(QmFinishSummaryPresentation, LateRatingRevealsStarsInOrderAndReducedMotionShowsAll)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	Presentation.Update(1, 4.0, true, 2, Values, 3);
	EXPECT_FLOAT_EQ(Presentation.StarAppearance(0), 0.0f);
	// 4.09 时只有前两颗星开始，第三颗仍在 0.05s 的错峰等待内。
	Presentation.Update(1, 4.09, true, 2, Values, 3);
	EXPECT_GT(Presentation.StarAppearance(0), Presentation.StarAppearance(1));
	EXPECT_FLOAT_EQ(Presentation.StarAppearance(2), 0.0f);
	Presentation.Update(1, 4.13, true, 0, Values, 3);
	EXPECT_FLOAT_EQ(Presentation.StarAppearance(4), 1.0f);
	Presentation.Update(2, 10.0, true, 2, Values, 3);
	EXPECT_FLOAT_EQ(Presentation.StarAppearance(0), 0.0f);
}

TEST(QmFinishSummaryPresentation, OdometerGainPreReservesSlotAndCarriesLowestToHighest)
{
	const auto Plan = BuildOdometerPlan(9992, 10007);
	EXPECT_EQ(Plan.m_MaxDigits, 5);
	EXPECT_EQ(Plan.m_FromLen, 4);
	EXPECT_EQ(Plan.m_ToLen, 5);
	EXPECT_EQ(Plan.m_Dir, 1);
	EXPECT_EQ(Plan.m_aColumns[4].m_FromDigit, -1);
	EXPECT_EQ(Plan.m_aColumns[4].m_ToDigit, 1);
	// 最低位先定，高位逐级更慢且在低位之后接力完成
	for(int p = 1; p < 5; ++p)
	{
		const float PrevDur = Plan.m_aColumns[p - 1].m_End - Plan.m_aColumns[p - 1].m_Start;
		const float CurDur = Plan.m_aColumns[p].m_End - Plan.m_aColumns[p].m_Start;
		EXPECT_GT(CurDur, PrevDur);
		EXPECT_GT(Plan.m_aColumns[p].m_End, Plan.m_aColumns[p - 1].m_End);
	}
}

TEST(QmFinishSummaryPresentation, OdometerLossRollsLowestFirstAndClearsLeadingDigits)
{
	const auto Plan = BuildOdometerPlan(105, 9);
	EXPECT_EQ(Plan.m_MaxDigits, 3);
	EXPECT_EQ(Plan.m_Dir, -1);
	EXPECT_EQ(Plan.m_aColumns[0].m_FromDigit, 5);
	EXPECT_EQ(Plan.m_aColumns[0].m_ToDigit, 9);
	EXPECT_EQ(Plan.m_aColumns[1].m_ToDigit, -1);
	EXPECT_EQ(Plan.m_aColumns[2].m_ToDigit, -1);
	EXPECT_LT(Plan.m_aColumns[0].m_End, Plan.m_aColumns[1].m_End);
	EXPECT_LT(Plan.m_aColumns[1].m_End, Plan.m_aColumns[2].m_End);
}

TEST(QmFinishSummaryPresentation, ScrambleInAndOutPreserveValidUtf8AndBoundaries)
{
	const std::string Zh = "完成时间 Kobra 4";
	EXPECT_TRUE(ScrambleIn(Zh, 0.0f, 17u, 1.0).empty());
	EXPECT_EQ(ScrambleIn(Zh, 1.0f, 17u, 1.0), Zh);
	const std::string MidIn = ScrambleIn(Zh, 0.45f, 17u, 1.5);
	EXPECT_FALSE(MidIn.empty());
	EXPECT_NE(MidIn, Zh);
	EXPECT_TRUE(str_utf8_check(MidIn.c_str()));

	EXPECT_EQ(ScrambleOut("Congratulations!", 0.0f, 99u, 1.0), "Congratulations!");
	EXPECT_TRUE(ScrambleOut("Congratulations!", 1.0f, 99u, 1.0).empty());
	const std::string MidOut = ScrambleOut("Congratulations!", 0.5f, 99u, 1.5);
	EXPECT_EQ(MidOut.size(), std::string("Congratulations!").size());
	EXPECT_TRUE(str_utf8_check(MidOut.c_str()));
}

TEST(QmFinishSummaryPresentation, PointsEnlargeOnlyAfterOdometerCompletes)
{
	CPresentation Presentation;
	const auto Values = Targets();
	Presentation.Update(1, 0.0, true, 2, Values);
	const auto Plan = BuildOdometerPlan(9992, 10007);
	EXPECT_FLOAT_EQ(Presentation.PointsEnlargeClamp(Plan.m_TotalDuration * 0.5f, Plan.m_TotalDuration), 0.0f);
	EXPECT_GT(Presentation.PointsEnlargeClamp(Plan.m_TotalDuration + 0.2f, Plan.m_TotalDuration), 0.0f);
	EXPECT_FLOAT_EQ(Presentation.PointsEnlargeClamp(Plan.m_TotalDuration + 0.5f, Plan.m_TotalDuration), 1.0f);
}
