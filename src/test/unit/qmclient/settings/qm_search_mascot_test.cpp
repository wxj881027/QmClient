#include <game/client/QmUi/QmSearchMascot.h>

#include <gtest/gtest.h>

#include <cmath>

TEST(QmSearchMascot, FollowsPlayerBodyAndFeetColorsUntilDisabled)
{
	const CSkin Skin("default");
	CConfig Config{};
	Config.m_ClDummy = 1;
	Config.m_ClPlayerUseCustomColor = 1;
	// 皮肤配置用 HSL 存储，分别指定红色身体和蓝色脚部。
	Config.m_ClPlayerColorBody = 0x00ff00;
	Config.m_ClPlayerColorFeet = 0xaaff00;

	const CTeeRenderInfo Colored = qm_search_mascot::ResolveSkinInfo(&Skin, Config);
	EXPECT_TRUE(Colored.m_CustomColoredSkin);
	EXPECT_EQ(Colored.m_ColorBody.Pack(false), 0xff0000u);
	EXPECT_EQ(Colored.m_ColorFeet.Pack(false), 0x0000ffu);

	Config.m_ClPlayerUseCustomColor = 0;
	const CTeeRenderInfo Original = qm_search_mascot::ResolveSkinInfo(&Skin, Config);
	EXPECT_FALSE(Original.m_CustomColoredSkin);
	EXPECT_EQ(Original.m_ColorBody.Pack(false), 0xffffffu);
	EXPECT_EQ(Original.m_ColorFeet.Pack(false), 0xffffffu);
}

TEST(QmSearchMascot, LayoutAnchorsToBottomRight)
{
	const CUIRect Viewport{0.0f, 0.0f, 1000.0f, 700.0f};
	const CUIRect Rect = qm_search_mascot::ResolveLayout(Viewport, nullptr, 1.0f);
	const float Size = qm_search_mascot::MascotSize(Viewport, 1.0f);
	EXPECT_FLOAT_EQ(Rect.w, Size);
	EXPECT_FLOAT_EQ(Rect.h, Size);
	EXPECT_FLOAT_EQ(Rect.x + Rect.w, Viewport.w - ui_token::global_search::MASCOT_MARGIN);
	EXPECT_FLOAT_EQ(Rect.y + Rect.h, Viewport.h - ui_token::global_search::MASCOT_MARGIN);
}

TEST(QmSearchMascot, LayoutStaysInsideTinyViewport)
{
	const CUIRect Viewport{12.0f, 30.0f, 96.0f, 64.0f};
	const CUIRect Rect = qm_search_mascot::ResolveLayout(Viewport, nullptr, 1.0f);
	EXPECT_GE(Rect.w, 0.0f);
	EXPECT_GE(Rect.h, 0.0f);
	EXPECT_LE(Rect.w, Viewport.w);
	EXPECT_LE(Rect.h, Viewport.h);
	EXPECT_GE(Rect.x, Viewport.x);
	EXPECT_GE(Rect.y, Viewport.y);
	EXPECT_LE(Rect.x + Rect.w, Viewport.x + Viewport.w + 0.001f);
	EXPECT_LE(Rect.y + Rect.h, Viewport.y + Viewport.h + 0.001f);
}

TEST(QmSearchMascot, LayoutAvoidsHeroSearchField)
{
	const CUIRect Viewport{0.0f, 0.0f, 1000.0f, 700.0f};
	const CUIRect Field{100.0f, 560.0f, 800.0f, 60.0f};
	const CUIRect Rect = qm_search_mascot::ResolveLayout(Viewport, &Field, 1.0f);
	EXPECT_LE(Rect.y + Rect.h, Field.y - ui_token::global_search::MASCOT_FIELD_GAP + 0.001f);
}

TEST(QmSearchMascot, DockedLayoutSitsBesideField)
{
	const CUIRect Viewport{0.0f, 0.0f, 1000.0f, 700.0f};
	const CUIRect Hero = qm_search_mascot::ResolveLayout(Viewport, nullptr, 1.0f);
	const CUIRect Field{100.0f, 660.0f, 800.0f, 32.0f};
	const CUIRect Docked = qm_search_mascot::ResolveDockedLayout(Viewport, Field, 1.0f);
	EXPECT_LT(Docked.w, Hero.w);
	EXPECT_FLOAT_EQ(Docked.w, Docked.h);
	EXPECT_FLOAT_EQ(Docked.x, Field.x + Field.w + ui_token::global_search::MASCOT_FIELD_GAP_X);
	EXPECT_FLOAT_EQ(Docked.y + Docked.h, Viewport.h - ui_token::global_search::MASCOT_DOCKED_MARGIN);
}

TEST(QmSearchMascot, DockedLayoutHidesWhenNoRoom)
{
	const CUIRect Viewport{0.0f, 0.0f, 600.0f, 400.0f};
	const CUIRect Field{100.0f, 360.0f, 470.0f, 32.0f};
	const CUIRect Docked = qm_search_mascot::ResolveDockedLayout(Viewport, Field, 1.0f);
	EXPECT_FLOAT_EQ(Docked.w, 0.0f);
	EXPECT_FLOAT_EQ(Docked.h, 0.0f);
}

TEST(QmSearchMascot, PokesRepeatEachStageBeforeAdvancing)
{
	qm_search_mascot::SState State;
	const unsigned Bits = 8u; // (8 >> 3) % 3 == 1 → 每段 2 次
	const int aExpected[] = {EMOTE_HAPPY, EMOTE_HAPPY, EMOTE_SURPRISE, EMOTE_SURPRISE, EMOTE_BLINK, EMOTE_BLINK};
	for(const int Emote : aExpected)
		EXPECT_EQ(qm_search_mascot::NextPokeEmote(State, Bits), Emote);
	EXPECT_EQ(State.m_EmoteStage, 3);
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(State, Bits), EMOTE_PAIN); // (8 >> 1) % 5 == 4
}

TEST(QmSearchMascot, StageLengthsVaryWithRandomBits)
{
	qm_search_mascot::SState ShortStage;
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(ShortStage, 0u), EMOTE_HAPPY); // 1 次
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(ShortStage, 0u), EMOTE_SURPRISE);
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(ShortStage, 0u), EMOTE_BLINK);

	qm_search_mascot::SState LongStage;
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(LongStage, 16u), EMOTE_HAPPY); // (16 >> 3) % 3 == 2 → 3 次
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(LongStage, 16u), EMOTE_HAPPY);
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(LongStage, 16u), EMOTE_HAPPY);
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(LongStage, 16u), EMOTE_SURPRISE);
}

TEST(QmSearchMascot, IdleResetsStageAfterTwoMinutes)
{
	qm_search_mascot::SState State;
	for(int Poke = 0; Poke < 3; ++Poke)
		qm_search_mascot::NextPokeEmote(State, 0u); // 每段 1 次，直接进入随机阶段
	EXPECT_EQ(State.m_EmoteStage, 3);

	const int FramesPerSecond = 20;
	for(int Frame = 0; Frame < 119 * FramesPerSecond; ++Frame)
		qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, false, true);
	EXPECT_EQ(State.m_EmoteStage, 3);

	for(int Frame = 0; Frame < 2 * FramesPerSecond; ++Frame)
		qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, false, true);
	EXPECT_EQ(State.m_EmoteStage, 0);
	EXPECT_FLOAT_EQ(State.m_IdleTime, qm_search_mascot::POKE_RESET_SECONDS);
	EXPECT_EQ(qm_search_mascot::NextPokeEmote(State, 0u), EMOTE_HAPPY);
}

TEST(QmSearchMascot, PokeRestartsIdleTimer)
{
	qm_search_mascot::SState State;
	qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, true, true, 0u);
	EXPECT_EQ(State.m_EmoteStage, 1);
	for(int Frame = 0; Frame < 60 * 20; ++Frame)
		qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, false, true);
	EXPECT_LT(State.m_IdleTime, qm_search_mascot::POKE_RESET_SECONDS);
	qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, true, true, 0u);
	EXPECT_EQ(State.m_EmoteStage, 2);
	EXPECT_FLOAT_EQ(State.m_IdleTime, 0.0f);
}

TEST(QmSearchMascot, BubbleAnchorStaysInsideViewport)
{
	const CUIRect Viewport{0.0f, 0.0f, 1000.0f, 700.0f};
	const CUIRect Mascot{896.0f, 596.0f, 88.0f, 88.0f};
	const vec2 BubbleSize(220.0f, 44.0f);
	const float TailHeight = 11.0f;
	const vec2 Anchor = qm_search_mascot::ResolveBubbleAnchor(Viewport, Mascot, BubbleSize, TailHeight, 1.0f);
	const float Margin = ui_token::global_search::MASCOT_MARGIN;
	EXPECT_GE(Anchor.x - BubbleSize.x * 0.5f, Margin - 0.001f);
	EXPECT_LE(Anchor.x + BubbleSize.x * 0.5f, Viewport.w - Margin + 0.001f);
	EXPECT_GE(Anchor.y - BubbleSize.y - TailHeight, Margin - 0.001f);
	EXPECT_LE(Anchor.y, Mascot.y);
}

TEST(QmSearchMascot, BubbleAnchorCentersWhenBubbleIsWiderThanViewport)
{
	const CUIRect Viewport{0.0f, 0.0f, 300.0f, 240.0f};
	const CUIRect Mascot{212.0f, 136.0f, 72.0f, 72.0f};
	const vec2 Anchor = qm_search_mascot::ResolveBubbleAnchor(Viewport, Mascot, vec2(400.0f, 44.0f), 11.0f, 1.0f);
	EXPECT_FLOAT_EQ(Anchor.x, Viewport.w * 0.5f);
	EXPECT_GE(Anchor.y, 44.0f + 11.0f);
}

TEST(QmSearchMascot, MotionDisabledKeepsStaticPose)
{
	qm_search_mascot::SState State;
	for(int Frame = 0; Frame < 120; ++Frame)
		qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, 1.0f, true, false, false);
	EXPECT_FLOAT_EQ(State.m_Visibility, 1.0f);
	EXPECT_FLOAT_EQ(State.m_Bob, 0.0f);
	EXPECT_FLOAT_EQ(State.m_Lean, 0.0f);
	const qm_search_mascot::SPose Pose = qm_search_mascot::ResolvePose(State, 88.0f, false, false);
	ASSERT_TRUE(Pose.m_Draw);
	EXPECT_FLOAT_EQ(Pose.m_OffsetY, 0.0f);
	EXPECT_FLOAT_EQ(Pose.m_BodyScaleX, 1.0f);
	EXPECT_FLOAT_EQ(Pose.m_BodyScaleY, 1.0f);
	EXPECT_EQ(Pose.m_Emote, EMOTE_NORMAL);
}

TEST(QmSearchMascot, PokeLiftsAndSettles)
{
	qm_search_mascot::SState State;
	for(int Frame = 0; Frame < 120; ++Frame)
		qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, 0.0f, true, false, true);
	qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, 0.0f, true, true, true, 0u);
	EXPECT_LT(State.m_Bob, 0.0f);
	EXPECT_EQ(State.m_EmoteOverride, EMOTE_HAPPY);
	EXPECT_GT(State.m_EmoteTimer, 0.0f);
	EXPECT_EQ(qm_search_mascot::ResolvePose(State, 88.0f, true, false).m_Emote, EMOTE_HAPPY);
	for(int Frame = 0; Frame < 120; ++Frame)
		qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, 0.0f, true, false, true);
	EXPECT_NEAR(State.m_Bob, 0.0f, 1.0f);
	EXPECT_FLOAT_EQ(State.m_EmoteTimer, 0.0f);
	EXPECT_EQ(qm_search_mascot::ResolvePose(State, 88.0f, true, false).m_Emote, EMOTE_NORMAL);
}

TEST(QmSearchMascot, EyesFollowTheCursorToEitherSide)
{
	const vec2 UpperLeft = qm_search_mascot::ResolveLookDirection(vec2(-30.0f, -40.0f));
	EXPECT_FLOAT_EQ(UpperLeft.x, -0.6f);
	EXPECT_FLOAT_EQ(UpperLeft.y, -0.8f);
	const vec2 LowerRight = qm_search_mascot::ResolveLookDirection(vec2(30.0f, 40.0f));
	EXPECT_FLOAT_EQ(LowerRight.x, 0.6f);
	EXPECT_FLOAT_EQ(LowerRight.y, 0.8f);
}

TEST(QmSearchMascot, EyesCenterWhenTheCursorIsAtTheMascot)
{
	const vec2 Look = qm_search_mascot::ResolveLookDirection(vec2(0.0f, 0.0f));
	EXPECT_EQ(Look, vec2(0.0f, 0.0f));
}

TEST(QmSearchMascot, LeanFollowsCursorAndStaysBounded)
{
	qm_search_mascot::SState State;
	for(int Frame = 0; Frame < 120; ++Frame)
		qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, 4.0f, true, false, true);
	EXPECT_GT(State.m_Lean, 0.9f);
	EXPECT_LE(State.m_Lean, 1.0f);
	const qm_search_mascot::SPose Pose = qm_search_mascot::ResolvePose(State, 88.0f, true, false);
	EXPECT_GT(Pose.m_BodyAngle, 0.0f);
	EXPECT_LT(Pose.m_FeetAngle, 0.0f);
}

TEST(QmSearchMascot, VisibilityFadesWhenSearching)
{
	qm_search_mascot::SState State;
	qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, false, true);
	EXPECT_NEAR(State.m_Visibility, 0.4f, 0.001f);
	for(int Frame = 0; Frame < 20; ++Frame)
		qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, true, false, true);
	EXPECT_FLOAT_EQ(State.m_Visibility, 1.0f);
	qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, false, false, true);
	EXPECT_NEAR(State.m_Visibility, 0.6f, 0.001f);
	for(int Frame = 0; Frame < 20; ++Frame)
		qm_search_mascot::Advance(State, 0.05f, 88.0f, 0.0f, false, false, true);
	EXPECT_FLOAT_EQ(State.m_Visibility, 0.0f);
	EXPECT_FALSE(qm_search_mascot::ResolvePose(State, 88.0f, true, false).m_Draw);
}

TEST(QmSearchMascot, IdlePoseStaysWithinBounds)
{
	qm_search_mascot::SState State;
	for(int Frame = 0; Frame < 600; ++Frame)
	{
		qm_search_mascot::Advance(State, 1.0f / 60.0f, 88.0f, std::sin(Frame * 0.05f), true, false, true);
		const qm_search_mascot::SPose Pose = qm_search_mascot::ResolvePose(State, 88.0f, true, false);
		ASSERT_LE(std::fabs(Pose.m_OffsetY), 88.0f * 0.6f);
		ASSERT_GT(Pose.m_BodyScaleX, 0.9f);
		ASSERT_LT(Pose.m_BodyScaleX, 1.1f);
		ASSERT_GT(Pose.m_BodyScaleY, 0.9f);
		ASSERT_LT(Pose.m_BodyScaleY, 1.1f);
	}
}
