#include <engine/shared/config.h>

#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/input_overlay.h>
#include <game/client/components/qmclient/input_overlay_bongo.h>
#include <game/client/components/qmclient/input_overlay_bongo_keys.h>
#include <game/client/render.h>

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

TEST(QmBongoTee, SpectatingHidesOnlyTheEnabledOnlineDeskAndStopsCountingUntilPlayResumes)
{
	EXPECT_TRUE(HiddenForSpectator(true, true, true, true));
	EXPECT_FALSE(HiddenForSpectator(true, true, true, false));
	EXPECT_FALSE(HiddenForSpectator(true, true, false, true));
	EXPECT_FALSE(HiddenForSpectator(true, false, true, true));
	EXPECT_FALSE(HiddenForSpectator(false, true, true, true));

	QmInputOverlay::CKeyPressCounter Counter;
	IInput::CEvent Key{};
	Key.m_Key = KEY_A;
	Key.m_Flags = IInput::FLAG_PRESS;
	const bool Visible = !HiddenForSpectator(true, true, true, true);
	Counter.Observe(Key, Visible, Visible);
	Counter.Observe(Key, true, true);
	EXPECT_EQ(Counter.Count(KEY_A), 0u);
	Key.m_Flags = IInput::FLAG_RELEASE;
	Counter.Observe(Key, true, true);
	Key.m_Flags = IInput::FLAG_PRESS;
	Counter.Observe(Key, true, true);
	EXPECT_EQ(Counter.Count(KEY_A), 1u);
}

TEST(QmBongoTee, RebindingReplacesTheDisplayedKeyAndRestoresTheOriginalLayoutWhenDisabled)
{
	CBindStorage Binds;
	ASSERT_TRUE(Binds.Bind(KEY_J, "+left"));
	ASSERT_TRUE(Binds.Bind(KEY_L, "+right"));
	ASSERT_TRUE(Binds.Bind(KEY_UP, "+jump"));
	CKeyboard Keyboard;
	ASSERT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_TRUE(Keyboard.Automatic());
	EXPECT_EQ(Keyboard.Keys()[KeyIndex(KEY_A)], KEY_J);
	EXPECT_EQ(Keyboard.Keys()[KeyIndex(KEY_D)], KEY_L);
	EXPECT_EQ(Keyboard.Keys()[KeyIndex(KEY_SPACE)], KEY_UP);
	EXPECT_FALSE(Keyboard.HasKey(KEY_A));
	EXPECT_FALSE(Keyboard.HasKey(KEY_UNKNOWN));
	EXPECT_FALSE(Keyboard.Update(Binds, true));
	ASSERT_TRUE(Binds.Bind(KEY_J, ""));
	ASSERT_TRUE(Binds.Bind(KEY_LEFT, "+left"));
	EXPECT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_TRUE(Keyboard.HasKey(KEY_LEFT));
	EXPECT_FALSE(Keyboard.HasKey(KEY_J));
	EXPECT_TRUE(Keyboard.Update(Binds, false));
	EXPECT_FALSE(Keyboard.Automatic());
	EXPECT_TRUE(Keyboard.HasKey(KEY_A));
	EXPECT_FALSE(Keyboard.HasKey(KEY_LEFT));
	EXPECT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_TRUE(Keyboard.HasKey(KEY_LEFT));
}

TEST(QmBongoTee, KeyLabelsFollowTheKeyFaceAndLongBindingsStayInsideItsBorder)
{
	SKeyLabels Labels;
	for(auto &Glyph : Labels.m_aGlyphs)
		Glyph.m_Size = vec2(20, 32);
	Labels.m_aGlyphs[0].m_Size = vec2(10, 0);
	const auto AreaOf = [](vec2 X, vec2 Y) { return std::abs(X.x * Y.y - X.y * Y.x); };
	for(const auto &Cap : s_aKeycaps)
	{
		Labels.m_vLetters.clear();
		Labels.Append(Cap, "Num Enter");
		ASSERT_EQ(Labels.m_vLetters.size(), 8u);
		EXPECT_GT(Labels.m_vLetters.front().m_aCorners[0].x, Labels.m_vLetters.back().m_aCorners[0].x);
		const auto &a = Cap.m_aCorners;
		const vec2 Across = (a[1] + a[3] - a[0] - a[2]) * 0.5f;
		const vec2 Down = (a[2] + a[3] - a[0] - a[1]) * 0.5f;
		const float Area = AreaOf(Across, Down);
		for(const auto &Letter : Labels.m_vLetters)
			for(const auto &Point : Letter.m_aCorners)
			{
				EXPECT_LT(AreaOf(Point - Cap.Center(), Down), Area * 0.4f);
				EXPECT_LT(AreaOf(Point - Cap.Center(), Across), Area * 0.4f);
			}
	}
	Labels.m_vLetters.clear();
	Labels.Append(s_aKeycaps[0], "");
	Labels.Append(s_aKeycaps[0], " ");
	EXPECT_TRUE(Labels.m_vLetters.empty());
}

TEST(QmBongoTee, GameplayKeysTakePrecedenceOverShortcutsWithoutConsumingMouseSlots)
{
	CBindStorage Binds;
	for(int Key = KEY_A; Key <= KEY_Z; ++Key)
		ASSERT_TRUE(Binds.Bind(Key, "echo \"+fire; +left\""));
	ASSERT_TRUE(Binds.Bind(KEY_RIGHT, "+right"));
	ASSERT_TRUE(Binds.Bind(KEY_UP, "+jump; +hook"));
	ASSERT_TRUE(Binds.Bind(KEY_KP_7, "mc; +fire; echo fired"));
	ASSERT_TRUE(Binds.Bind(KEY_F10, "+weapon5", false, 1 << KeyModifier::CTRL));
	ASSERT_TRUE(Binds.Bind(KEY_MOUSE_1, "+fire"));
	ASSERT_TRUE(Binds.Bind(KEY_MOUSE_WHEEL_UP, "+prevweapon"));
	CKeyboard Keyboard;
	ASSERT_TRUE(Keyboard.Update(Binds, true));
	for(int Key : {KEY_RIGHT, KEY_UP, KEY_KP_7, KEY_F10})
		EXPECT_EQ(std::count(Keyboard.Keys().begin(), Keyboard.Keys().end(), Key), 1);
	for(int Key : Keyboard.Keys())
	{
		EXPECT_GT(Key, KEY_UNKNOWN);
		EXPECT_LT(Key, KEY_MOUSE_1);
	}
	EXPECT_TRUE(Keyboard.HasKey(KEY_MOUSE_1));
	EXPECT_FALSE(Keyboard.HasKey(KEY_MOUSE_WHEEL_UP));
}

TEST(QmBongoTee, EachPrimaryActionKeepsAKeyEvenWithManyAlternateBindings)
{
	CBindStorage Binds;
	for(int Key = KEY_A; Key <= KEY_Z; ++Key)
		ASSERT_TRUE(Binds.Bind(Key, "+left"));
	ASSERT_TRUE(Binds.Bind(KEY_F9, "+hook"));
	ASSERT_TRUE(Binds.Bind(KEY_KP_0, "+weapon1"));
	CKeyboard Keyboard;
	ASSERT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_TRUE(Keyboard.HasKey(KEY_A));
	EXPECT_TRUE(Keyboard.HasKey(KEY_F9));
	EXPECT_TRUE(Keyboard.HasKey(KEY_KP_0));
	Binds.UnbindAll();
	EXPECT_TRUE(Keyboard.Update(Binds, true));
	EXPECT_FALSE(Keyboard.HasKey(KEY_F9));
	EXPECT_FALSE(Keyboard.HasKey(KEY_A));
	EXPECT_TRUE(Keyboard.HasKey(KEY_MOUSE_2));
}

TEST(QmBongoTee, MenuFadeReversesFromCurrentOpacityAndStopsWhenMotionIsDisabled)
{
	struct SMotionScope
	{
		int m_Level = g_Config.m_QmUiMotionLevel;
		~SMotionScope() { g_Config.m_QmUiMotionLevel = m_Level; }
	} Restore;
	g_Config.m_QmUiMotionLevel = 2;
	CUiV2AnimationRuntime Runtime;
	const auto Opacity = [&](bool Open, bool Closing = false) { return MenuOpacity(Runtime, &Runtime, Open, Closing); };
	EXPECT_FLOAT_EQ(Opacity(false), 1.0f);
	EXPECT_FLOAT_EQ(Opacity(true), 1.0f);
	Runtime.Advance(0.05f);
	const float Leaving = Opacity(true);
	EXPECT_LT(Leaving, 1.0f);
	EXPECT_GT(Leaving, 0.0f);
	EXPECT_FLOAT_EQ(Opacity(true, true), Leaving);
	Runtime.Advance(0.05f);
	EXPECT_GT(Opacity(false), Leaving);
	Opacity(true);
	for(int i = 0; i < 30; ++i)
		Runtime.Advance(0.02f);
	EXPECT_FLOAT_EQ(Opacity(true), 0.0f);
	Opacity(false);
	Runtime.Advance(0.05f);
	EXPECT_GT(Opacity(false), 0.0f);
	EXPECT_LT(Opacity(false), 1.0f);
	g_Config.m_QmUiMotionLevel = 0;
	EXPECT_FLOAT_EQ(Opacity(false), 1.0f);
	EXPECT_FLOAT_EQ(Opacity(true), 0.0f);
	EXPECT_EQ(Runtime.ActiveTrackCount(), 0);
}

TEST(QmBongoTee, ClearingFixedSkinFollowsCurrentTeeOrConfiguredSkin)
{
	EXPECT_EQ(ResolveSkinName(""), nullptr);
	EXPECT_STREQ(ResolveSkinName("twinbop"), "twinbop");
	// 明确填写 default 与留空跟随当前角色有不同的语义。
	EXPECT_STREQ(ResolveSkinName("default"), "default");
	EXPECT_EQ(ResolveSkinName("   "), nullptr);
}

TEST(QmBongoTee, ConfiguredFallbackUsesSelectedTeeSkinAndAppliesCustomColors)
{
	const SConfiguredBongoSkin Main{"twinbop", true, 123456, 654321};
	const SConfiguredBongoSkin Dummy{"default", true, 222, 333};

	const auto MainSelection = ResolveConfiguredBongoSkin(false, Main, Dummy);
	EXPECT_STREQ(MainSelection.m_pSkin, "twinbop");
	EXPECT_TRUE(MainSelection.m_UseCustomColor);
	EXPECT_EQ(MainSelection.m_ColorBody, 123456);
	EXPECT_EQ(MainSelection.m_ColorFeet, 654321);

	const auto DummySelection = ResolveConfiguredBongoSkin(true, Main, Dummy);
	EXPECT_STREQ(DummySelection.m_pSkin, "default");
	EXPECT_TRUE(DummySelection.m_UseCustomColor);
	EXPECT_EQ(DummySelection.m_ColorBody, 222);
	EXPECT_EQ(DummySelection.m_ColorFeet, 333);

	CSkin Skin("default");
	struct SFakeSkins
	{
		CSkin *m_pSkin;
		const char *m_pRequested = nullptr;
		CSkin *FindUnprefixed(const char *pName)
		{
			m_pRequested = pName;
			return m_pSkin;
		}
	} Skins{&Skin};
	CTeeRenderInfo Info;
	ApplyConfiguredBongoSkin(Info, Skins, DummySelection);
	EXPECT_STREQ(Skins.m_pRequested, "default");
	EXPECT_TRUE(Info.m_CustomColoredSkin);
	EXPECT_EQ(Info.m_ColorBody, color_cast<ColorRGBA>(ColorHSLA(222).UnclampLighting(ColorHSLA::DARKEST_LGT)));
	EXPECT_EQ(Info.m_ColorFeet, color_cast<ColorRGBA>(ColorHSLA(333).UnclampLighting(ColorHSLA::DARKEST_LGT)));

	Info.ApplyColors(false, 222, 333);
	EXPECT_FALSE(Info.m_CustomColoredSkin);
	EXPECT_EQ(Info.m_ColorBody, ColorRGBA(1, 1, 1, 1));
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

TEST(QmBongoTee, CrossingTheCenterDoesNotFlipTheEyesFromOneExtremeToTheOther)
{
	const vec2 Center = FaceDirection(ResolveAim(vec2(0, 0), 100).m_Gaze);
	const vec2 Left = FaceDirection(ResolveAim(vec2(-1, 0), 100).m_Gaze);
	const vec2 Right = FaceDirection(ResolveAim(vec2(1, 0), 100).m_Gaze);
	EXPECT_LT(Left.x, Center.x);
	EXPECT_GT(Right.x, Center.x);
	EXPECT_LT(distance(Left, Right), 0.1f);
}

TEST(QmBongoTee, PreviewAimTracksCursorDirectionAndClampsOutsideTheCanvasRadius)
{
	const vec2 Anchor(100, 100);
	EXPECT_EQ(ResolvePreviewAim(Anchor, Anchor, 50), vec2(0, 0));
	EXPECT_EQ(ResolvePreviewAim(vec2(150, 100), Anchor, 0), vec2(0, 0));
	const vec2 HalfRight = ResolvePreviewAim(vec2(125, 100), Anchor, 50);
	EXPECT_FLOAT_EQ(HalfRight.x, 0.5f);
	EXPECT_FLOAT_EQ(HalfRight.y, 0.0f);
	const vec2 FarRight = ResolvePreviewAim(vec2(1000, 100), Anchor, 50);
	EXPECT_FLOAT_EQ(FarRight.x, 1.0f);
	EXPECT_FLOAT_EQ(FarRight.y, 0.0f);
	const vec2 Top = ResolvePreviewAim(vec2(100, 0), Anchor, 50);
	EXPECT_FLOAT_EQ(Top.x, 0.0f);
	EXPECT_FLOAT_EQ(Top.y, -1.0f);

	const auto Aim = ResolveAim(FarRight, 1.0f);
	EXPECT_EQ(Aim.m_Gaze, vec2(1, 0));
	EXPECT_LT(Aim.m_Mouse.x, MOUSE_HOME.x);
}

TEST(QmBongoTee, EyeTravelStaysInsideTheVisibleFaceEvenAfterAnOvershoot)
{
	const vec2 Up = FaceDirection(vec2(0, -1));
	const vec2 Down = FaceDirection(vec2(0, 1));
	EXPECT_LT(Up.y, 0);
	EXPECT_GT(Down.y, 0);
	EXPECT_GT(Up.y, -0.5f);
	EXPECT_LT(Down.y, 0.6f);
	EXPECT_EQ(FaceDirection(vec2(0, -1.2f)), Up);
	EXPECT_EQ(FaceDirection(vec2(0, 1.2f)), Down);
	const vec2 Left = FaceDirection(vec2(-1, 0));
	const vec2 Right = FaceDirection(vec2(1, 0));
	EXPECT_GT(Right.x, 0);
	EXPECT_LT(Right.x, 0.7f);
	EXPECT_FLOAT_EQ(Left.x, -Right.x);
}

TEST(QmBongoTee, DeskFacesThePlayerAndCountsOnlyRepresentedKeys)
{
	const CKeyboard Keyboard;
	const auto Space = KeyIndex(KEY_SPACE);
	const auto Number = KeyIndex(KEY_1);
	ASSERT_LT(Space, std::size(s_aKeycaps));
	ASSERT_LT(Number, std::size(s_aKeycaps));
	EXPECT_LT(s_aKeycaps[Space].Center().y, s_aKeycaps[Number].Center().y);
	for(int Key : {KEY_W, KEY_A, KEY_S, KEY_D, KEY_TAB, KEY_LSHIFT, KEY_LALT, KEY_5})
		EXPECT_TRUE(Keyboard.HasKey(Key));
	EXPECT_FALSE(Keyboard.HasKey(KEY_6));
	EXPECT_FALSE(Keyboard.HasKey(KEY_BACKSPACE));
	for(const auto &Cap : s_aKeycaps)
	{
		EXPECT_LT(MOUSE_HOME.x, Cap.Center().x);
		EXPECT_TRUE(Keyboard.HasKey(Cap.m_Key));
	}
	EXPECT_TRUE(Keyboard.HasKey(KEY_MOUSE_5));
	EXPECT_FALSE(Keyboard.HasKey(KEY_F12));
	EXPECT_FALSE(Keyboard.HasKey(KEY_UNKNOWN));
	EXPECT_FALSE(Keyboard.HasKey(KEY_MOUSE_WHEEL_DOWN));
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
	EXPECT_TRUE(Anim.KeyVisible(A));
	EXPECT_TRUE(Anim.ButtonVisible(0));
}

TEST(QmBongoTee, RapidMouseClicksPreserveBodyMotionAndKeyboardHandWhileHoldingAKey)
{
	const auto A = KeyIndex(KEY_A);
	ASSERT_LT(A, std::size(s_aKeycaps));
	CBongoAnimation KeyboardOnly;
	CBongoAnimation Combined;
	CBongoAnimation::SInput Held;
	Held.m_aKeys[A] = true;
	const auto Aim = ResolveAim(vec2(40, -20), 100);
	for(size_t Button : {0u, 1u, 0u, 1u})
	{
		// 每次轻点都跨过高亮的最短持续时间，按下和松开都不能打断身体动画。
		for(int Frame = 0; Frame < 14; ++Frame)
		{
			auto Input = Held;
			Input.m_aButtons[Button] = Frame == 0;
			KeyboardOnly.Advance(Held, Aim, 0.01f, 2);
			Combined.Advance(Input, Aim, 0.01f, 2);
			const auto Pose = Combined.BodyPose(136.0f);
			const auto Reference = KeyboardOnly.BodyPose(136.0f);
			EXPECT_EQ(Pose.m_Position, Reference.m_Position);
			EXPECT_EQ(Pose.m_Direction, Reference.m_Direction);
			EXPECT_EQ(Combined.KeyboardHand(), KeyboardOnly.KeyboardHand());
			EXPECT_TRUE(Combined.KeyVisible(A));
			if(Frame == 0)
			{
				EXPECT_TRUE(Combined.ButtonVisible(Button));
				EXPECT_NE(Combined.MouseHand(), KeyboardOnly.MouseHand());
			}
		}
		EXPECT_FALSE(Combined.ButtonVisible(Button));
	}
}

TEST(QmBongoTee, SwitchingKeysAndClickingAfterReleaseMatchTheIdleBodyTrajectory)
{
	const auto A = KeyIndex(KEY_A);
	const auto D = KeyIndex(KEY_D);
	ASSERT_LT(A, std::size(s_aKeycaps));
	ASSERT_LT(D, std::size(s_aKeycaps));
	CBongoAnimation Anim;
	CBongoAnimation Idle;
	CBongoAnimation::SInput Input;
	auto Advance = [&](float AimX) {
		const auto Aim = ResolveAim(vec2(AimX, 0), 100);
		for(int i = 0; i < 15; ++i)
		{
			Idle.Advance({}, Aim, 0.01f, 2);
			Anim.Advance(Input, Aim, 0.01f, 2);
			const auto Reference = Idle.BodyPose(149.0f);
			const auto Pose = Anim.BodyPose(149.0f);
			EXPECT_EQ(Pose.m_Position, Reference.m_Position);
			EXPECT_EQ(Pose.m_Direction, Reference.m_Direction);
		}
	};

	Input.m_aKeys[A] = true;
	Advance(-100);
	const vec2 FirstHand = Anim.KeyboardHand();
	EXPECT_LT(Anim.BodyPose(149.0f).m_Direction.x, 0.0f);
	Input.m_aKeys[A] = false;
	Input.m_aKeys[D] = true;
	Advance(100);
	EXPECT_NE(Anim.KeyboardHand(), FirstHand);
	EXPECT_GT(Anim.BodyPose(149.0f).m_Direction.x, 0.0f);
	Input.m_aKeys[D] = false;
	Advance(100);
	ASSERT_EQ(Anim.m_KeyboardIndex, -1);
	Input.m_aButtons[0] = true;
	Advance(100);
	EXPECT_TRUE(Anim.ButtonVisible(0));
	Input.m_aButtons[0] = false;
	Advance(100);
	EXPECT_FALSE(Anim.ButtonVisible(0));
}

TEST(QmBongoTee, BodyBreathesAndFollowsAimWhileBothHandsAreBusyOnlyWithFullMotion)
{
	CBongoAnimation Anim;
	CBongoAnimation::SInput Held;
	Held.m_aKeys[0] = true;
	Held.m_aButtons[0] = true;
	const vec2 Center = Anim.BodyPose(136.0f).m_Position;
	const auto Right = ResolveAim(vec2(100, 0), 100);
	Anim.Advance(Held, Right, 0.02f, 2);
	const auto First = Anim.BodyPose(136.0f);
	EXPECT_GT(First.m_Position.x, Center.x);
	Anim.Advance(Held, Right, 0.02f, 2);
	EXPECT_NE(Anim.BodyPose(136.0f).m_Position.y, First.m_Position.y);

	for(int Motion : {1, 0})
	{
		Anim.Advance(Held, Right, 0.02f, Motion);
		const auto Pose = Anim.BodyPose(136.0f);
		EXPECT_EQ(Pose.m_Position, Center);
		EXPECT_GT(Pose.m_Direction.x, 0.0f);
	}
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
	EXPECT_TRUE(Anim.KeyVisible(0));
	for(int i = 0; i < 120; ++i)
		Anim.Advance({}, Aim, 0.02f, 1);
	EXPECT_FALSE(Anim.KeyVisible(0));
	EXPECT_FALSE(Anim.WheelVisible());
	EXPECT_EQ(Anim.m_KeyboardIndex, -1);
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
