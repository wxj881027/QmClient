#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/input_overlay.h>
#include <game/client/components/qmclient/input_overlay_bongo.h>

#include <gtest/gtest.h>

namespace
{
	using namespace QmInputOverlay::Bongo;

	size_t KeyIndex(int Key)
	{
		for(size_t i = 0; i < std::size(s_aKeycaps); ++i)
		{
			if(s_aKeycaps[i].m_Key == Key)
				return i;
		}
		return std::size(s_aKeycaps);
	}
}

TEST(QmBongoTee, GazeFacesTheCrosshairAndMouseMovesOnTheOppositeSide)
{
	const auto Right = ResolveAim(vec2(25, 0), 100);
	EXPECT_EQ(Right.m_Gaze, vec2(1, 0));
	EXPECT_LT(Right.m_Mouse.x, MOUSE_HOME.x);
	const auto Far = ResolveAim(vec2(100, 0), 100);
	EXPECT_LT(Far.m_Mouse.x, Right.m_Mouse.x);
	EXPECT_EQ(ResolveAim(vec2(400, 0), 100).m_Mouse, Far.m_Mouse);
	EXPECT_EQ(ResolveAim(vec2(0, 0), 0).m_Gaze, vec2(0, 0));
	EXPECT_EQ(ResolveAim(vec2(0, -50), 0).m_Mouse, MOUSE_HOME);
	EXPECT_LT(ResolveAim(vec2(0, -50), 100).m_Gaze.y, 0);
}

TEST(QmBongoTee, DeskFacesThePlayerAndCountsOnlyRepresentedKeys)
{
	const auto Space = KeyIndex(KEY_SPACE);
	const auto Number = KeyIndex(KEY_1);
	ASSERT_LT(Space, std::size(s_aKeycaps));
	ASSERT_LT(Number, std::size(s_aKeycaps));
	EXPECT_LT(s_aKeycaps[Space].Center().y, s_aKeycaps[Number].Center().y);
	for(const auto &Cap : s_aKeycaps)
	{
		EXPECT_LT(MOUSE_HOME.x, Cap.Center().x);
		EXPECT_TRUE(HasKey(Cap.m_Key));
	}
	EXPECT_TRUE(HasKey(KEY_MOUSE_5));
	EXPECT_FALSE(HasKey(KEY_F12));
	EXPECT_FALSE(HasKey(KEY_UNKNOWN));
	EXPECT_FALSE(HasKey(KEY_MOUSE_WHEEL_DOWN));
}

TEST(QmBongoTee, NewKeyTakesPriorityThenHandReturnsToHeldKey)
{
	const auto A = KeyIndex(KEY_A);
	const auto D = KeyIndex(KEY_D);
	ASSERT_LT(A, std::size(s_aKeycaps));
	ASSERT_LT(D, std::size(s_aKeycaps));
	CBongoAnimation Anim;
	CBongoAnimation::SInput Frame;
	const auto Aim = ResolveAim(vec2(0, 0), 100);
	Frame.m_aKeys[A] = true;
	Anim.Advance(Frame, Aim, 0.02f, 0);
	const vec2 First = Anim.KeyboardHand();
	Frame.m_aKeys[D] = true;
	Frame.m_aButtons[0] = true;
	Anim.Advance(Frame, Aim, 0.02f, 0);
	EXPECT_TRUE(Anim.KeyVisible(A));
	EXPECT_TRUE(Anim.KeyVisible(D));
	EXPECT_TRUE(Anim.ButtonVisible(0));
	EXPECT_NE(First, Anim.KeyboardHand());
	Frame.m_aKeys[D] = false;
	Anim.Advance(Frame, Aim, 0.02f, 0);
	EXPECT_TRUE(Anim.KeyVisible(D));
	for(int i = 0; i < 10; ++i)
		Anim.Advance(Frame, Aim, 0.02f, 0);
	EXPECT_EQ(First, Anim.KeyboardHand());
	EXPECT_FALSE(Anim.KeyVisible(D));
	EXPECT_EQ(Anim.RecentPresses(), 3);
}

TEST(QmBongoTee, RecordedRightClickLightsTheSameButtonAsTheLiveMouse)
{
	CBongoAnimation::SInput Frame;
	for(size_t i = 0; i < std::size(s_aMouseButtons); ++i)
	{
		const auto &Button = s_aMouseButtons[i];
		EXPECT_EQ(QmInputOverlay::NativeMouseButtonKey(Button.m_NativeButton), Button.m_Key);
		// 录像将原生右键放在第三个鼠标位。
		Frame.m_aButtons[i] = Button.DemoKey() == KEY_MOUSE_3;
	}
	CBongoAnimation Anim;
	Anim.Advance(Frame, ResolveAim(vec2(0, 0), 0), 0.01f, 0);
	ASSERT_GE(Anim.m_ButtonIndex, 0);
	EXPECT_EQ(s_aMouseButtons[Anim.m_ButtonIndex].m_Key, KEY_MOUSE_2);
	EXPECT_FALSE(Anim.ButtonVisible(0));
	EXPECT_LT(Anim.MouseHand().x, Anim.Mouse().x + 14.0f);
}

TEST(QmBongoTee, RapidTapsSettleWithoutStickingAndTurningMotionOffSnapsToAim)
{
	CBongoAnimation Anim;
	CBongoAnimation::SInput Frame;
	const auto Aim = ResolveAim(vec2(100, 0), 100);
	for(int i = 0; i < 12; ++i)
	{
		Frame.m_aKeys[0] = i % 2 == 0;
		Frame.m_Wheel = true;
		Anim.Advance(Frame, Aim, 0.016f, 2);
	}
	EXPECT_TRUE(Anim.WheelVisible());
	EXPECT_EQ(Anim.RecentPresses(), 6);
	for(int i = 0; i < 120; ++i)
		Anim.Advance({}, Aim, 0.02f, 1);
	EXPECT_FALSE(Anim.KeyVisible(0));
	EXPECT_FALSE(Anim.WheelVisible());
	EXPECT_EQ(Anim.RecentPresses(), 0);
	EXPECT_NEAR(distance(Anim.KeyboardHand(), HAND_REST), 0.0f, 0.01f);
	Anim.Advance({}, ResolveAim(vec2(-100, 0), 100), 0.01f, 0);
	EXPECT_EQ(Anim.Gaze(), vec2(-1, 0));
}

TEST(QmBongoTee, ScalingPreservesAspectAndHudPositionIsIndependent)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Half = Layout(Screen, 27, 80, 50);
	const auto Full = Layout(Screen, 27, 80, 100);
	EXPECT_FLOAT_EQ(Full.w, Half.w * 2);
	EXPECT_FLOAT_EQ(Full.h, Half.h * 2);
	const auto Narrow = Layout({0, 0, 140, 130}, 100, 100, 200);
	EXPECT_NEAR(Narrow.x + Narrow.w, 140.0f, 0.001f);
	EXPECT_NEAR(Narrow.y + Narrow.h, 130.0f, 0.001f);
	EXPECT_NEAR(Narrow.w / Narrow.h, Full.w / Full.h, 0.001f);
	EXPECT_EQ(QmHudEditor::ElementFromToken("input_overlay"), static_cast<int>(EHudEditorElement::InputOverlay));
	EXPECT_EQ(QmHudEditor::ElementFromToken(QmHudEditor::ElementToken(EHudEditorElement::BongoTee)), static_cast<int>(EHudEditorElement::BongoTee));
}
