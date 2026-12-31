#include <game/client/components/qmclient/qm_hook_chain.h>

#include <gtest/gtest.h>

#include <cmath>

TEST(QmHookChain, StrictSpacingExcludesThePlayerAndKeepsTheLongHookLimit)
{
	CQmHookChain Chain;
	CQmHookChain::TScratch Scratch;
	const CScreenRect Screen(-1.f, -1.f, 26000.f, 2.f);
	const auto Draw = [&](float Length) {
		return Chain.Sample(vec2(Length, 0.f), vec2(0.f, 0.f), Screen, false, Scratch);
	};
	const auto Zero = Draw(0.f);
	EXPECT_TRUE(Zero.m_Links.empty());
	EXPECT_EQ(Zero.m_HandDirection, vec2(0.f, 0.f));
	EXPECT_TRUE(Draw(24.f).m_Links.empty());
	EXPECT_EQ(Draw(std::nextafter(24.f, 25.f)).m_Links.size(), 1u);
	EXPECT_EQ(Draw(48.f).m_Links.size(), 1u);
	EXPECT_EQ(Draw(380.f).m_Links.size(), 15u);
	EXPECT_EQ(Draw(24576.f).m_Links.size(), 1023u);
	EXPECT_EQ(Draw(24577.f).m_Links.size(), 1024u);
	EXPECT_EQ(Draw(25000.f).m_Links.size(), 1024u);
}

TEST(QmHookChain, EachViewSelectsItsOwnPartOfTheSameWorldSpaceChain)
{
	CQmHookChain Chain;
	CQmHookChain::TScratch Scratch;
	const vec2 Head(0.f, 0.f);
	const vec2 Player(384.f, 0.f);
	const CScreenRect Main(-1.f, -1.f, 400.f, 2.f);
	const CScreenRect Mini(160.f, -1.f, 40.f, 2.f);
	const auto Full = Chain.Sample(Player, Head, Main, false, Scratch);
	ASSERT_EQ(Full.m_Links.size(), 15u);
	const auto Small = Chain.Sample(Player, Head, Mini, false, Scratch);
	ASSERT_EQ(Small.m_Links.size(), 8u);
	EXPECT_EQ(Small.m_Links.data(), Full.m_Links.data() + 3);
	EXPECT_EQ(Small.m_Links.front().m_Pos, vec2(96.f, 0.f));
	EXPECT_EQ(Small.m_Links.back().m_Pos, vec2(264.f, 0.f));
	EXPECT_EQ(Small.m_EffectLinks.data(), Small.m_Links.data());
	EXPECT_EQ(Small.m_EffectLinks.size(), Small.m_Links.size());
	EXPECT_EQ(Small.m_HandDirection, normalize(Head - Player));

	const auto Moved = Chain.Sample(Player, vec2(8.f, 0.f), Main, false, Scratch);
	ASSERT_FALSE(Moved.m_Links.empty());
	// 376 的倒数乘回长度可能比 1 小一个浮点间隔。按实际手部朝向核对链节和钩头的关系。
	EXPECT_EQ(Moved.m_HandDirection, normalize(vec2(8.f, 0.f) - Player));
	EXPECT_EQ(Moved.m_Links.front().m_Pos, vec2(8.f, 0.f) - Moved.m_HandDirection * 24.f);
	const auto Reversed = Chain.Sample(vec2(-32.f, 0.f), vec2(8.f, 0.f), Main, false, Scratch);
	ASSERT_EQ(Reversed.m_Links.size(), 1u);
	EXPECT_EQ(Reversed.m_Links.front().m_Pos, vec2(-16.f, 0.f));
	EXPECT_EQ(Reversed.m_HandDirection, vec2(1.f, 0.f));
}

TEST(QmHookChain, LongHooksOnlyWriteVisibleCentersInHeadToPlayerOrder)
{
	CQmHookChain Chain;
	CQmHookChain::TScratch Scratch;
	Scratch.front().m_Scale = 7.f;
	const CScreenRect Screen(-1.f, 160.f, 2.f, 40.f);
	const vec2 Player(0.f, 0.f);
	const vec2 Head(0.f, 2400.f);
	const auto View = Chain.Sample(Player, Head, Screen, false, Scratch);
	ASSERT_EQ(View.m_Links.size(), 8u);
	EXPECT_EQ(View.m_Links.front().m_Pos, vec2(0.f, 264.f));
	EXPECT_EQ(View.m_Links.back().m_Pos, vec2(0.f, 96.f));
	EXPECT_EQ(View.m_Links.front().m_Rotation, angle(normalize(Player - Head)) + pi);
	EXPECT_EQ(Scratch.front().m_Scale, 7.f);

	const auto Capture = Chain.Sample(Player, Head, Screen, true, Scratch);
	ASSERT_EQ(Capture.m_Links.size(), 99u);
	EXPECT_EQ(Capture.m_Links.front().m_Pos, vec2(0.f, 2376.f));
	ASSERT_EQ(Capture.m_EffectLinks.size(), 8u);
	EXPECT_EQ(Capture.m_EffectLinks.front().m_Pos, vec2(0.f, 264.f));
	EXPECT_EQ(Capture.m_EffectLinks.back().m_Pos, vec2(0.f, 96.f));
}

TEST(QmHookChain, MissingViewportKeepsAllSpritesWithoutExpandingTheEffectMask)
{
	CQmHookChain Chain;
	CQmHookChain::TScratch Scratch;
	const auto Draw = Chain.Sample(vec2(384.f, 0.f), vec2(0.f, 0.f), CScreenRect(160.f, 0.f, 0.f, 0.f), false, Scratch);
	ASSERT_EQ(Draw.m_Links.size(), 15u);
	ASSERT_EQ(Draw.m_EffectLinks.size(), 6u);
	EXPECT_EQ(Draw.m_EffectLinks.front().m_Pos, vec2(96.f, 0.f));
	EXPECT_EQ(Draw.m_EffectLinks.back().m_Pos, vec2(216.f, 0.f));
}

TEST(QmHookChain, LongDiagonalChecksBothAxesEvenWhenTheBoundingBoxIntersects)
{
	CQmHookChain Chain;
	CQmHookChain::TScratch Scratch;
	const vec2 Player(900.f, 1200.f);
	const vec2 Head(0.f, 0.f);
	const auto Away = Chain.Sample(Player, Head, CScreenRect(720.f, 0.f, 100.f, 100.f), false, Scratch);
	EXPECT_TRUE(Away.m_Links.empty());
	EXPECT_TRUE(Away.m_EffectLinks.empty());
	const auto Near = Chain.Sample(Player, Head, CScreenRect(350.f, 470.f, 20.f, 20.f), false, Scratch);
	ASSERT_FALSE(Near.m_Links.empty());
	EXPECT_EQ(Near.m_Links.front().m_Pos, normalize(Player - Head) * 528.f);
	EXPECT_EQ(Near.m_Links.back().m_Pos, normalize(Player - Head) * 672.f);
}
