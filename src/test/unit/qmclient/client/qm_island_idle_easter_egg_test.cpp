#include <game/client/QmUi/QmIslandIdleEasterEgg.h>

#include <gtest/gtest.h>

namespace
{
	using EKind = CQmIslandIdleEasterEgg::EKind;
	constexpr float DT = 0.0625f;

	void Advance(CQmIslandIdleEasterEgg &Egg, int Frames, bool ServerAfk, float Roll, float Choice)
	{
		for(int i = 0; i < Frames; ++i)
			Egg.Update(true, false, ServerAfk, DT, 2, Roll, Choice);
	}
}

TEST(QmIslandIdleEasterEgg, LocalThresholdStartsAnIndependentCooldown)
{
	CQmIslandIdleEasterEgg Egg;
	Advance(Egg, 45 * 16 - 1, false, 0, 0);
	EXPECT_LT(Egg.IdleSeconds(), 45.0);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 18 * 16, false, 0, 0);
	EXPECT_EQ(Egg.IdleSeconds(), 45.0);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 1, false, 0, 0);
	EXPECT_EQ(Egg.Kind(), EKind::LIQUID_DRIP);
}

TEST(QmIslandIdleEasterEgg, ServerAfkBypassesOnlyIdleThresholdAndFailedRollRestartsCooldown)
{
	CQmIslandIdleEasterEgg Egg;
	Advance(Egg, 30 * 16 - 1, true, 0, 1);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 1, true, 0.42f, 1);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 18 * 16 - 1, true, 0, 0);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 1, true, 0.41f, 0.5f);
	EXPECT_EQ(Egg.Kind(), EKind::DOZE_ZZZ);
}

TEST(QmIslandIdleEasterEgg, EachScenePlaysToCompletionBeforeAnotherRoll)
{
	struct SScene
	{
		float m_Choice;
		EKind m_Kind;
		float m_Seconds;
	};
	for(const SScene Scene : {SScene{0.499f, EKind::LIQUID_DRIP, 3.6f}, SScene{0.5f, EKind::DOZE_ZZZ, 5.6f}})
	{
		CQmIslandIdleEasterEgg Egg;
		Advance(Egg, 18 * 16 - 1, true, 0, 0);
		Advance(Egg, 1, true, 0, Scene.m_Choice);
		ASSERT_EQ(Egg.Kind(), Scene.m_Kind);
		Advance(Egg, static_cast<int>(Scene.m_Seconds / DT), true, 0, 0);
		EXPECT_EQ(Egg.Kind(), Scene.m_Kind);
		Advance(Egg, 1, true, 0, 0);
		EXPECT_EQ(Egg.Kind(), EKind::NONE);
		EXPECT_FLOAT_EQ(Egg.ShellScaleOffset(), 0);
		Advance(Egg, 17 * 16, true, 0, 0);
		EXPECT_EQ(Egg.Kind(), EKind::NONE);
	}
}

TEST(QmIslandIdleEasterEgg, InputStartsReturnAtTheCurrentPoseAndRepeatedInputDoesNotRestartIt)
{
	for(const float Choice : {0.0f, 0.9f})
	{
		CQmIslandIdleEasterEgg Egg;
		Advance(Egg, 18 * 16 - 1, true, 0, 0);
		Advance(Egg, 1, true, 0, Choice);
		Advance(Egg, 22, true, 0, 0);
		const EKind Kind = Choice == 0.0f ? EKind::LIQUID_DRIP : EKind::DOZE_ZZZ;
		ASSERT_EQ(Egg.Kind(), Kind);
		const float Breath = Egg.ShellScaleOffset();
		Egg.Update(true, true, true, 0, 2, 0, 0);
		EXPECT_TRUE(Egg.Returning());
		EXPECT_EQ(Egg.IdleSeconds(), 0.0);
		EXPECT_FLOAT_EQ(Egg.Extension(), 1);
		EXPECT_FLOAT_EQ(Egg.ShellScaleOffset(), Breath);
		Egg.Update(true, true, true, DT, 2, 0, 0);
		EXPECT_EQ(Egg.Kind(), Kind);
		EXPECT_GT(Egg.Extension(), 0);
		EXPECT_LT(Egg.Extension(), 1);
		for(int i = 0; i < 7; ++i)
			Egg.Update(true, true, true, DT, 2, 0, 0);
		EXPECT_EQ(Egg.Kind(), EKind::NONE);
	}
}

TEST(QmIslandIdleEasterEgg, BlockedHudAndDisabledMotionCannotStartAScene)
{
	CQmIslandIdleEasterEgg Egg;
	for(int i = 0; i < 65 * 16; ++i)
		Egg.Update(false, false, true, DT, 2, 0, 0);
	EXPECT_EQ(Egg.IdleSeconds(), 0.0);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	Advance(Egg, 18 * 16, true, 0, 0);
	ASSERT_EQ(Egg.Kind(), EKind::LIQUID_DRIP);
	Egg.Update(false, false, true, DT, 2, 0, 0);
	EXPECT_TRUE(Egg.Returning());
	Egg.Update(true, false, true, DT, 0, 0, 0);
	EXPECT_EQ(Egg.Kind(), EKind::NONE);
	EXPECT_EQ(Egg.IdleSeconds(), 0.0);
}
