#include <game/client/QmUi/QmTextSwap.h>

#include <gtest/gtest.h>

TEST(QmTextSwap, FirstCallSnapsToCurrentText)
{
	qm_text_swap::SState State;
	EXPECT_FALSE(State.Update(1, "first"));
	EXPECT_EQ(State.m_CurrentText, "first");
	EXPECT_FALSE(State.m_Animating);
	EXPECT_TRUE(State.m_PreviousText.empty());
}

TEST(QmTextSwap, ContentChangeKeepsPreviousTextForCrossfade)
{
	qm_text_swap::SState State;
	State.Update(1, "gay");
	EXPECT_TRUE(State.Update(2, "DYL"));
	EXPECT_EQ(State.m_PreviousText, "gay");
	EXPECT_EQ(State.m_CurrentText, "DYL");
	EXPECT_TRUE(State.m_Animating);
	EXPECT_TRUE(State.m_PendingRestart);
}

TEST(QmTextSwap, SameContentEditsInPlaceWithoutTransition)
{
	qm_text_swap::SState State;
	State.Update(7, "abc");
	State.m_Animating = false;
	EXPECT_FALSE(State.Update(7, "abcd"));
	EXPECT_EQ(State.m_CurrentText, "abcd");
	EXPECT_FALSE(State.m_Animating);
	EXPECT_TRUE(State.m_PreviousText.empty());
}

TEST(QmTextSwap, SwitchingToIdenticalTextDoesNotAnimate)
{
	qm_text_swap::SState State;
	State.Update(1, "same");
	EXPECT_FALSE(State.Update(2, "same"));
	EXPECT_FALSE(State.m_Animating);
	EXPECT_TRUE(State.m_PreviousText.empty());
}

TEST(QmTextSwap, ResetClearsEverything)
{
	qm_text_swap::SState State;
	State.Update(1, "old");
	State.Update(2, "new");
	State.Reset();
	EXPECT_FALSE(State.m_Initialized);
	EXPECT_FALSE(State.m_Animating);
	EXPECT_EQ(State.m_ContentId, 0u);
	EXPECT_TRUE(State.m_CurrentText.empty());
	EXPECT_TRUE(State.m_PreviousText.empty());
}

TEST(QmTextSwap, SlideOffsetsMoveInOppositeDirections)
{
	qm_text_swap::SBinding Binding;
	Binding.m_Active = true;
	Binding.m_Progress = 0.5f;
	EXPECT_LT(qm_text_swap::FromOffsetY(Binding), 0.0f);
	EXPECT_GT(qm_text_swap::ToOffsetY(Binding), 0.0f);

	Binding.m_Progress = 0.0f;
	EXPECT_FLOAT_EQ(qm_text_swap::FromOffsetY(Binding), 0.0f);
	EXPECT_FLOAT_EQ(qm_text_swap::ToOffsetY(Binding), qm_text_swap::SlideDistance());

	Binding.m_Progress = 1.0f;
	EXPECT_FLOAT_EQ(qm_text_swap::FromOffsetY(Binding), -qm_text_swap::SlideDistance());
	EXPECT_FLOAT_EQ(qm_text_swap::ToOffsetY(Binding), 0.0f);
}
