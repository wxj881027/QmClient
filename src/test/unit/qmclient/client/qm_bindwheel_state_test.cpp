#include <game/client/components/qmclient/bind_menu_layout.h>
#include <game/client/components/qmclient/bind_menu_preview.h>
#include <game/client/components/qmclient/bindwheel_state.h>
#include <game/client/components/qmclient/practice_menu.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>

namespace
{
	bool RectsOverlap(const CUIRect &A, const CUIRect &B)
	{
		return A.x < B.x + B.w && A.x + A.w > B.x && A.y < B.y + B.h && A.y + A.h > B.y;
	}
}

TEST(QmBindMenu, ParsesAllMenuTypesAndBuildsTriggerCommands)
{
	ASSERT_EQ(qm_bind_menu::NUM_MENUS, 4);
	for(int Index = 0; Index < qm_bind_menu::NUM_MENUS; ++Index)
	{
		const auto Menu = static_cast<qm_bind_menu::EMenu>(Index);
		const auto Parsed = qm_bind_menu::Parse(qm_bind_menu::Name(Menu));
		ASSERT_TRUE(Parsed.has_value());
		EXPECT_EQ(*Parsed, Menu);
		EXPECT_STREQ(qm_bind_menu::TriggerCommand(Menu), qm_bind_menu::TriggerCommand(*Parsed));
	}
	EXPECT_STREQ(qm_bind_menu::LocalizedName(qm_bind_menu::EMenu::ASSETS), "Assets");
}

TEST(QmBindMenu, IdentityRowsDoNotRequestAHoverBubble)
{
	EXPECT_FALSE(qm_bind_menu::HasHoverDetails(qm_bind_menu::EMenu::IDENTITY));
	EXPECT_TRUE(qm_bind_menu::HasHoverDetails(qm_bind_menu::EMenu::CHAT));
	EXPECT_TRUE(qm_bind_menu::HasHoverDetails(qm_bind_menu::EMenu::ASSETS));
	EXPECT_TRUE(qm_bind_menu::HasHoverDetails(qm_bind_menu::EMenu::CUSTOM));
}

TEST(QmBindWheelState, ActiveMenuForwardsKeyboardPressRepeatAndRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CHAT);

	EXPECT_FALSE(State.CapturesMousePress({IInput::FLAG_PRESS, KEY_A, 0, {}}));
	EXPECT_FALSE(State.CapturesMousePress({IInput::FLAG_PRESS | IInput::FLAG_REPEAT, KEY_SPACE, 0, {}}));
	EXPECT_FALSE(State.CapturesMousePress({IInput::FLAG_RELEASE, KEY_A, 0, {}}));
}

TEST(QmBindWheelState, ActiveMenuCapturesMousePressAndForwardsTriggerRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);

	EXPECT_TRUE(State.CapturesMousePress({IInput::FLAG_PRESS, KEY_MOUSE_1, 0, {}}));
	EXPECT_TRUE(State.CapturesMousePress({IInput::FLAG_PRESS, KEY_MOUSE_2, 0, {}}));
	EXPECT_FALSE(State.CapturesMousePress({IInput::FLAG_RELEASE, KEY_MOUSE_4, 0, {}}));
}

TEST(QmBindWheelState, ActiveMenuCapturesWheelEventsWithBothPressAndRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CHAT);

	for(const int Key : {KEY_MOUSE_WHEEL_UP, KEY_MOUSE_WHEEL_DOWN, KEY_MOUSE_WHEEL_LEFT, KEY_MOUSE_WHEEL_RIGHT})
		EXPECT_TRUE(State.CapturesMousePress({IInput::FLAG_PRESS | IInput::FLAG_RELEASE, Key, 0, {}}));
}

TEST(QmBindWheelState, ClickingAnEntryKeepsMenuOpenUntilTriggerRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.ApplyClick(1);

	EXPECT_TRUE(State.IsActive());
	EXPECT_TRUE(State.CapturesMousePress({IInput::FLAG_PRESS, KEY_MOUSE_1, 0, {}}));
}

TEST(QmBindWheelState, ReleaseCommitsSelectionOnce)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::IDENTITY);
	State.TriggerRelease(qm_bind_menu::EMenu::IDENTITY, 3);
	State.TriggerRelease(qm_bind_menu::EMenu::IDENTITY, 4);
	EXPECT_FALSE(State.IsActive());
	EXPECT_EQ(State.TakePendingBind(), 3);
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, GlobalReleaseCancelsSelection)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CHAT);
	State.Cancel();
	State.TriggerRelease(qm_bind_menu::EMenu::CHAT, 2);
	EXPECT_FALSE(State.IsActive());
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, CancelDiscardsPendingCommand)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.TriggerRelease(qm_bind_menu::EMenu::CUSTOM, 2);
	State.Cancel();
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, BindMutationDiscardsPendingIndex)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::IDENTITY);
	State.TriggerRelease(qm_bind_menu::EMenu::IDENTITY, 2);
	State.InvalidateSelection();
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, ReopeningDoesNotExecutePreviousSelection)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::IDENTITY);
	State.TriggerRelease(qm_bind_menu::EMenu::IDENTITY, 2);
	State.Open(qm_bind_menu::EMenu::IDENTITY);
	EXPECT_TRUE(State.IsActive());
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, ResolvesLatestCursorPositionAndEmptyCenter)
{
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(0, 0), 4), -1);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(110, 0), 4), -1);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(170, 0), 0), -1);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(170, 0), 4), 0);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(0, 170), 4), 1);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(-170, 0), 4), 2);
	EXPECT_EQ(CQmBindWheelState::SelectedWheel(vec2(0, -170), 4), 3);
}

TEST(QmBindWheelState, CenterReleaseStillRequestsMouseReset)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.TriggerRelease(qm_bind_menu::EMenu::CUSTOM, -1);
	const auto Pending = State.TakePendingBind();
	ASSERT_TRUE(Pending.has_value());
	EXPECT_EQ(*Pending, -1);
}

TEST(QmBindWheelState, BothLayoutsReleaseOnTriggerKey)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::IDENTITY);
	State.TriggerRelease(qm_bind_menu::EMenu::IDENTITY, 2);
	EXPECT_FALSE(State.IsActive());
	EXPECT_EQ(State.TakePendingBind(), 2);
}

TEST(QmBindWheelState, ReleaseActiveClosesEvenWhenMenuArgumentIsMissing)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CHAT);
	State.ReleaseActive(4);
	EXPECT_FALSE(State.IsActive());
	EXPECT_EQ(State.TakePendingBind(), 4);
	State.ReleaseActive(5);
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, ClickAppliesSelectionAndStaysOpenUntilRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CHAT);
	State.ApplyClick(1);
	EXPECT_TRUE(State.IsActive());
	EXPECT_EQ(State.TakePendingBind(), 1);
	State.TriggerRelease(qm_bind_menu::EMenu::CHAT, 2);
	EXPECT_FALSE(State.IsActive());
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, RepeatedPressDoesNotResetSelection)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.ApplyClick(1);
	EXPECT_EQ(State.TakePendingBind(), 1);
}

TEST(QmBindWheelState, RepeatedPressAfterClickKeepsPanelOpenAndDoesNotCommitOnRelease)
{
	CQmBindWheelState State;
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	State.ApplyClick(1);
	State.Open(qm_bind_menu::EMenu::CUSTOM);
	EXPECT_TRUE(State.IsActive());
	State.TriggerRelease(qm_bind_menu::EMenu::CUSTOM, 2);
	EXPECT_FALSE(State.IsActive());
	EXPECT_EQ(State.TakePendingBind(), 1);
	EXPECT_FALSE(State.TakePendingBind().has_value());
}

TEST(QmBindWheelState, PanelHitTestRespectsScrollAndBounds)
{
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 25), 100, 0, 200, 50, 4, 0), 0);
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 75), 100, 0, 200, 50, 4, 1), 2);
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(90, 25), 100, 0, 200, 50, 4, 0), -1);
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 225), 100, 0, 200, 50, 4, 0), -1);
}

TEST(QmBindWheelState, PanelHitTestSkipsRowSpacing)
{
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 20), 100, 0, 200, 40, 4, 0, 10), 0);
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 60), 100, 0, 200, 40, 4, 0, 10), 1);
	EXPECT_EQ(CQmBindWheelState::SelectedPanel(vec2(110, 45), 100, 0, 200, 40, 4, 0, 10), -1);
}

TEST(QmBindWheelState, IdentityColumnsKeepMainAndDummyClansSeparate)
{
	const auto Layout = qm_bind_menu_preview::BuildIdentityLayout(CUIRect{0.0f, 0.0f, 320.0f, 56.0f}, true, true, 1.0f);
	ASSERT_EQ(Layout.m_TeeCount, 2);
	EXPECT_FALSE(Layout.m_Compact);
	for(int Tee = 0; Tee < Layout.m_TeeCount; ++Tee)
	{
		EXPECT_GT(Layout.m_aRows[Tee].m_Avatar.w, 0.0f);
		EXPECT_GT(Layout.m_aRows[Tee].m_Name.w, 0.0f);
		EXPECT_GT(Layout.m_aRows[Tee].m_Name.h, 0.0f);
		EXPECT_GT(Layout.m_aRows[Tee].m_Clan.w, 0.0f);
		EXPECT_GT(Layout.m_aRows[Tee].m_Clan.h, 0.0f);
	}
	EXPECT_LE(Layout.m_aRows[0].m_Name.x + Layout.m_aRows[0].m_Name.w, Layout.m_aRows[1].m_Avatar.x);
}

TEST(QmBindWheelState, IdentityCompactLayoutReservesAvatarsAndLabelLines)
{
	const auto Layout = qm_bind_menu_preview::BuildIdentityLayout(CUIRect{0.0f, 0.0f, 84.0f, 40.0f}, true, true, 1.0f);
	ASSERT_EQ(Layout.m_TeeCount, 2);
	EXPECT_TRUE(Layout.m_Compact);
	for(int Tee = 0; Tee < Layout.m_TeeCount; ++Tee)
		EXPECT_GT(Layout.m_aRows[Tee].m_Avatar.w, 0.0f);
	EXPECT_GT(Layout.m_CompactNames.w, 0.0f);
	EXPECT_GT(Layout.m_CompactNames.h, 0.0f);
	EXPECT_GT(Layout.m_CompactClans.w, 0.0f);
	EXPECT_GT(Layout.m_CompactClans.h, 0.0f);
	EXPECT_LE(Layout.m_CompactNames.y + Layout.m_CompactNames.h, Layout.m_CompactClans.y);
}

TEST(QmBindWheelState, WheelCardsRemainSeparatedForTenEntries)
{
	const CUIRect Area{0.0f, 0.0f, 740.0f, 500.0f};
	const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 10, 0, 1.0f, false);
	EXPECT_FALSE(Layout.m_WheelDoubleRing);
	EXPECT_GE(Layout.m_WheelCardWidth, 85.0f);
	EXPECT_GE(Layout.m_WheelCardHeight, 50.0f);
	for(int First = 0; First < 10; ++First)
	{
		const CUIRect FirstRect = qm_bind_menu_preview::WheelItemRect(Layout, First, 10);
		EXPECT_GE(FirstRect.x, Area.x);
		EXPECT_GE(FirstRect.y, Area.y);
		EXPECT_LE(FirstRect.x + FirstRect.w, Area.x + Area.w);
		EXPECT_LE(FirstRect.y + FirstRect.h, Area.y + Area.h);
		for(const vec2 Corner : {vec2(FirstRect.x, FirstRect.y), vec2(FirstRect.x + FirstRect.w, FirstRect.y),
			    vec2(FirstRect.x, FirstRect.y + FirstRect.h), vec2(FirstRect.x + FirstRect.w, FirstRect.y + FirstRect.h)})
			EXPECT_LE(length(Corner - Layout.m_Center), Layout.m_WheelBackgroundOuterRadius);
		for(int Second = First + 1; Second < 10; ++Second)
			EXPECT_FALSE(RectsOverlap(FirstRect, qm_bind_menu_preview::WheelItemRect(Layout, Second, 10)));
	}
}

TEST(QmBindWheelState, WheelUsesTwoOrbitsWhenSingleRingWouldCrowd)
{
	const CUIRect Area{0.0f, 0.0f, 740.0f, 500.0f};
	const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 14, 0, 1.0f, false);
	EXPECT_TRUE(Layout.m_WheelDoubleRing);
	EXPECT_LT(Layout.m_WheelInnerRadius, Layout.m_WheelRadius);
	for(int First = 0; First < 14; ++First)
		for(int Second = First + 1; Second < 14; ++Second)
			EXPECT_FALSE(RectsOverlap(qm_bind_menu_preview::WheelItemRect(Layout, First, 14),
				qm_bind_menu_preview::WheelItemRect(Layout, Second, 14)));
}

TEST(QmBindWheelState, ScreenWheelUsesSmallerRadiusThanSettingsPreview)
{
	const CUIRect Area{0.0f, 0.0f, 1920.0f, 1080.0f};
	const auto Preview = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 10, 0, 1.0f, false);
	const auto Overlay = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 10, 0, 1.0f, true);
	EXPECT_LT(Overlay.m_WheelRadius, Preview.m_WheelRadius);
}

TEST(QmBindWheelState, RevealScaleStartsSmallAndSettlesAtFullSize)
{
	EXPECT_FLOAT_EQ(qm_bind_menu_preview::RevealScaleFor(qm_bind_menu::ELayout::WHEEL, 0.0f),
		ui_token::bind_menu::WHEEL_ENTER_SCALE);
	EXPECT_FLOAT_EQ(qm_bind_menu_preview::RevealScaleFor(qm_bind_menu::ELayout::PANEL, 0.0f),
		ui_token::bind_menu::PANEL_ENTER_SCALE);
	EXPECT_FLOAT_EQ(qm_bind_menu_preview::RevealScaleFor(qm_bind_menu::ELayout::WHEEL, 1.0f), 1.0f);
	EXPECT_FLOAT_EQ(qm_bind_menu_preview::RevealScaleFor(qm_bind_menu::ELayout::PANEL, 1.0f), 1.0f);
}

TEST(QmBindWheelState, TeeEntranceUsesConfiguredSkinTransitionAndSettles)
{
	for(int Type = 0; Type < SKIN_CHANGE_TRANSITION_TYPE_COUNT; ++Type)
	{
		const auto Start = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(0.0f, Type,
			SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
		const auto Mid = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(0.5f, Type,
			SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
		const auto Full = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(1.0f, Type,
			SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
		const auto Overshoot = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(1.2f, Type,
			SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
		EXPECT_GE(Start.m_Alpha, 0.0f);
		EXPECT_LE(Start.m_Alpha, 1.0f);
		EXPECT_GE(Mid.m_Alpha, 0.0f);
		EXPECT_LE(Mid.m_Alpha, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_Alpha, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_BodyScale.x, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_BodyScale.y, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_FeetScale.x, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_FeetScale.y, 1.0f);
		EXPECT_FLOAT_EQ(Full.m_PosOffset.x, 0.0f);
		EXPECT_FLOAT_EQ(Full.m_PosOffset.y, 0.0f);
		EXPECT_FLOAT_EQ(Full.m_AngleOffset, 0.0f);
		EXPECT_FLOAT_EQ(Overshoot.m_Alpha, Full.m_Alpha);
		EXPECT_FLOAT_EQ(Overshoot.m_BodyScale.x, Full.m_BodyScale.x);
		EXPECT_FLOAT_EQ(Overshoot.m_PosOffset.x, Full.m_PosOffset.x);
		EXPECT_FLOAT_EQ(Overshoot.m_AngleOffset, Full.m_AngleOffset);
	}

	const auto Ghost = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(0.0f, SKIN_CHANGE_TRANSITION_GHOST_POP,
		SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
	EXPECT_LT(Ghost.m_Alpha, 1.0f);
	EXPECT_LT(Ghost.m_BodyScale.x, 1.0f);
	const auto Slide = qm_bind_menu_preview::ResolveBindMenuTeeEntrance(0.5f, SKIN_CHANGE_TRANSITION_SLIDE_LEFT,
		SKIN_CHANGE_TRANSITION_EASING_EASE_OUT_CUBIC, 100);
	EXPECT_GT(Slide.m_PosOffset.x, 0.0f);
}

TEST(QmBindWheelState, FullMotionOpensWithVisibleOvershootAndSettles)
{
	float Progress = 0.0f;
	float Velocity = 0.0f;
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, true, 250, 2, 0.04f);
	EXPECT_GT(Progress, 0.0f);
	EXPECT_LT(Progress, 1.0f);
	EXPECT_GT(Velocity, 0.0f);
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, true, 250, 2, 0.16f);
	EXPECT_GT(qm_bind_menu_preview::RevealScaleFor(qm_bind_menu::ELayout::WHEEL, Progress), 1.0f);
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, true, 250, 2, 0.6f);
	EXPECT_FLOAT_EQ(Progress, 1.0f);
	EXPECT_FLOAT_EQ(Velocity, 0.0f);
}

TEST(QmBindWheelState, InterruptedRevealKeepsPositionAndVelocityBeforeTurningBack)
{
	float Progress = 0.0f;
	float Velocity = 0.0f;
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, true, 250, 2, 0.04f);
	const float BeforeClose = Progress;
	const float OpeningVelocity = Velocity;
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, false, 250, 2, 0.0f);
	EXPECT_FLOAT_EQ(Progress, BeforeClose);
	EXPECT_FLOAT_EQ(Velocity, OpeningVelocity);
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, false, 250, 2, 0.002f);
	EXPECT_GT(Progress, BeforeClose);
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, false, 250, 2, 0.08f);
	EXPECT_LT(Progress, BeforeClose);
	EXPECT_LT(Velocity, 0.0f);
	qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, false, 250, 2, 0.6f);
	EXPECT_FLOAT_EQ(Progress, 0.0f);
	EXPECT_FLOAT_EQ(Velocity, 0.0f);
}

TEST(QmBindWheelState, ReducedMotionApproachesFullSizeWithoutOvershooting)
{
	float Progress = 0.0f;
	float Velocity = 0.0f;
	for(int Frame = 0; Frame < 60; ++Frame)
	{
		const float Before = Progress;
		qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, true, 250, 1, 1.0f / 120.0f);
		EXPECT_GE(Progress, Before);
		EXPECT_LE(Progress, 1.0f);
	}
	EXPECT_FLOAT_EQ(Progress, 1.0f);
	EXPECT_FLOAT_EQ(Velocity, 0.0f);
}

TEST(QmBindWheelState, DisabledMotionOrZeroDurationSnapsImmediately)
{
	for(int MotionLevel : {0, 2})
	{
		const int DurationMs = MotionLevel == 0 ? 250 : 0;
		for(bool Active : {false, true})
		{
			float Progress = 0.5f;
			float Velocity = 5.0f;
			qm_bind_menu_preview::AdvanceBindWheelReveal(Progress, Velocity, Active, DurationMs, MotionLevel, 0.0f);
			EXPECT_FLOAT_EQ(Progress, Active ? 1.0f : 0.0f);
			EXPECT_FLOAT_EQ(Velocity, 0.0f);
		}
	}
}

TEST(QmBindWheelState, PanelIsCenteredInScreenAndPreview)
{
	const CUIRect Area{100.0f, 50.0f, 1200.0f, 800.0f};
	for(const bool ScreenOverlay : {false, true})
	{
		const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL, 4, 0, 1.0f, ScreenOverlay);
		EXPECT_FLOAT_EQ(Layout.m_Panel.Center().x, Area.Center().x);
		EXPECT_FLOAT_EQ(Layout.m_Panel.Center().y, Area.Center().y);
		EXPECT_GE(Layout.m_Panel.x, Area.x);
		EXPECT_GE(Layout.m_Panel.y, Area.y);
		EXPECT_LE(Layout.m_Panel.x + Layout.m_Panel.w, Area.x + Area.w);
		EXPECT_LE(Layout.m_Panel.y + Layout.m_Panel.h, Area.y + Area.h);
		EXPECT_GE(Layout.m_Rows.y, Layout.m_Panel.y);
		EXPECT_LE(Layout.m_Rows.y + Layout.m_Rows.h, Layout.m_Panel.y + Layout.m_Panel.h);
	}
}

TEST(QmBindWheelState, PanelOpenCursorStartsOutsideRows)
{
	const CUIRect Area{0.0f, 0.0f, 1920.0f, 1080.0f};
	const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL, 4, 0, 1.0f, true);
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, Layout.m_Title.Center(), 4, 0), -1);
	const vec2 FirstRowCenter{Layout.m_Rows.x + Layout.m_Rows.w * 0.5f, Layout.m_Rows.y + Layout.m_RowHeight * 0.5f};
	EXPECT_GE(qm_bind_menu_preview::HitTest(Layout, FirstRowCenter, 4, 0), 0);
}

TEST(QmBindWheelState, AssetMenuReservesMorePreviewHeight)
{
	const CUIRect Area{0.0f, 0.0f, 1200.0f, 800.0f};
	const auto Panel = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL, 4, 0, 1.0f, true,
		qm_bind_menu::EMenu::CUSTOM);
	const auto AssetPanel = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL, 4, 0, 1.0f, true,
		qm_bind_menu::EMenu::ASSETS);
	EXPECT_GT(AssetPanel.m_RowHeight, Panel.m_RowHeight);

	const auto Wheel = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 4, 0, 1.0f, true,
		qm_bind_menu::EMenu::CUSTOM);
	const auto AssetWheel = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::WHEEL, 4, 0, 1.0f, true,
		qm_bind_menu::EMenu::ASSETS);
	EXPECT_GT(AssetWheel.m_WheelCardHeight, Wheel.m_WheelCardHeight);
}

TEST(QmPracticeMenu, FastPracticeIsSupersetOfCommonPracticeOptions)
{
	EXPECT_GT(std::size(qm_practice_menu::s_aFastPracticeEntries), std::size(qm_practice_menu::s_aPracticeEntries));
	for(const auto &Common : qm_practice_menu::s_aPracticeEntries)
	{
		const bool InFast = std::any_of(std::begin(qm_practice_menu::s_aFastPracticeEntries),
			std::end(qm_practice_menu::s_aFastPracticeEntries), [&](const auto &Entry) {
				return str_comp(Entry.m_pCommand, Common.m_pCommand) == 0;
			});
		EXPECT_TRUE(InFast) << Common.m_pCommand;
	}
	for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
	{
		EXPECT_TRUE(qm_practice_menu::IsOptionAvailable(Index, true, 0));
		EXPECT_EQ(qm_practice_menu::IsOptionAvailable(Index, false, 0), !qm_practice_menu::s_aOptions[Index].m_FastOnly);
	}
}

TEST(QmPracticeMenu, HiddenMaskRemovesAnOptionFromBothModes)
{
	const unsigned Hidden = 1u << 0;
	for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
		EXPECT_EQ(qm_practice_menu::IsOptionAvailable(Index, true, Hidden), Index != 0);
	EXPECT_FALSE(qm_practice_menu::IsOptionAvailable(qm_practice_menu::NUM_OPTIONS, true, 0));
}

TEST(QmPracticeMenu, ToggleEntriesSwitchNameCommandAndPoolLabel)
{
	size_t ToggleCount = 0;
	for(const auto &Entry : qm_practice_menu::s_aOptions)
	{
		if(Entry.m_pActiveName == nullptr)
			continue;
		++ToggleCount;
		EXPECT_NE(Entry.m_pPoolName, nullptr);
		EXPECT_STRNE(Entry.m_pName, Entry.m_pActiveName);
		EXPECT_NE(Entry.m_pActiveCommand, nullptr);
		EXPECT_EQ(str_comp(qm_practice_menu::DisplayName(Entry, 0), Entry.m_pName), 0);
		EXPECT_EQ(str_comp(qm_practice_menu::Command(Entry, 0), Entry.m_pCommand), 0);
		EXPECT_EQ(str_comp(qm_practice_menu::DisplayName(Entry, Entry.m_Toggle), Entry.m_pActiveName), 0);
		EXPECT_EQ(str_comp(qm_practice_menu::Command(Entry, Entry.m_Toggle), Entry.m_pActiveCommand), 0);
		EXPECT_EQ(str_comp(qm_practice_menu::PoolName(Entry), Entry.m_pPoolName), 0);
	}
	EXPECT_GT(ToggleCount, 0u);

	const auto FastPractice = std::find_if(std::begin(qm_practice_menu::s_aOptions), std::end(qm_practice_menu::s_aOptions),
		[](const auto &Entry) { return Entry.m_Toggle == static_cast<qm_practice_menu::TToggleMask>(qm_practice_menu::EToggle::FAST_PRACTICE); });
	ASSERT_NE(FastPractice, std::end(qm_practice_menu::s_aOptions));
	EXPECT_FALSE(FastPractice->m_FastOnly);
}

TEST(QmPracticeMenu, CompactPanelFitsAllOptionsInAGrid)
{
	const CUIRect Area{0.0f, 0.0f, 600.0f, 520.0f};
	const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL,
		(int)qm_practice_menu::NUM_OPTIONS, 0, 1.0f, false, qm_bind_menu::EMenu::PRACTICE);
	EXPECT_GT(Layout.m_Columns, 1);
	EXPECT_EQ(Layout.m_TotalRows, ((int)qm_practice_menu::NUM_OPTIONS + Layout.m_Columns - 1) / Layout.m_Columns);
	EXPECT_EQ(Layout.m_VisibleRows, Layout.m_TotalRows);
	EXPECT_GT(Layout.m_CellWidth, 0.0f);

	const vec2 FirstCell{Layout.m_Rows.x + Layout.m_CellWidth * 0.5f, Layout.m_Rows.y + Layout.m_RowHeight * 0.5f};
	const vec2 SecondColumnCell{FirstCell.x + Layout.m_CellWidth + Layout.m_ColumnSpacing, FirstCell.y};
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, FirstCell, (int)qm_practice_menu::NUM_OPTIONS, 0), 0);
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, SecondColumnCell, (int)qm_practice_menu::NUM_OPTIONS, 0), 1);
	const vec2 ColumnGap{Layout.m_Rows.x + Layout.m_CellWidth + Layout.m_ColumnSpacing * 0.5f, FirstCell.y};
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, ColumnGap, (int)qm_practice_menu::NUM_OPTIONS, 0), -1);
}

TEST(QmPracticeMenu, GroupedPanelDrawsCategoryHeadersAndAllOptions)
{
	std::array<const char *, qm_practice_menu::NUM_OPTIONS> aCategories{};
	for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
		aCategories[Index] = qm_practice_menu::CategoryName(qm_practice_menu::s_aOptions[Index].m_Category);

	// 卡片预览的典型可用尺寸：分类标题 + 全部快速练习条目应能一次显示完。
	const CUIRect Area{0.0f, 0.0f, 500.0f, 520.0f};
	const auto Layout = qm_bind_menu_preview::BuildLayout(Area, qm_bind_menu::ELayout::PANEL,
		(int)qm_practice_menu::NUM_OPTIONS, 0, 1.0f, false, qm_bind_menu::EMenu::PRACTICE, aCategories.data());
	EXPECT_FALSE(Layout.m_PanelRows.empty());
	EXPECT_EQ(Layout.m_VisibleRows, Layout.m_TotalRows);
	int HeaderCount = 0;
	int OptionCount = 0;
	for(const auto &Row : Layout.m_PanelRows)
	{
		if(Row.m_Header)
		{
			++HeaderCount;
			EXPECT_NE(Row.m_pCategory, nullptr);
			continue;
		}
		for(int Column = 0; Column < Row.m_OptionCount; ++Column)
			EXPECT_GE(Row.m_aOptions[Column], 0);
		OptionCount += Row.m_OptionCount;
	}
	EXPECT_GT(HeaderCount, 1);
	EXPECT_EQ(OptionCount, (int)qm_practice_menu::NUM_OPTIONS);

	// 分类标题不触发选择；标题下第一条可用。
	const vec2 HeaderMouse{Layout.m_Rows.x + 4.0f, Layout.m_Rows.y + Layout.m_HeaderRowHeight * 0.5f};
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, HeaderMouse, (int)qm_practice_menu::NUM_OPTIONS, 0), -1);
	const vec2 FirstOptionMouse{Layout.m_Rows.x + Layout.m_CellWidth * 0.5f,
		Layout.m_Rows.y + Layout.m_HeaderRowHeight + Layout.m_RowSpacing + Layout.m_RowHeight * 0.5f};
	EXPECT_EQ(qm_bind_menu_preview::HitTest(Layout, FirstOptionMouse, (int)qm_practice_menu::NUM_OPTIONS, 0), 0);
}

TEST(QmPracticeMenu, GroupedPanelFitsNarrowThreeColumnPreview)
{
	std::array<const char *, qm_practice_menu::NUM_OPTIONS> aCategories{};
	for(size_t Index = 0; Index < qm_practice_menu::NUM_OPTIONS; ++Index)
		aCategories[Index] = qm_practice_menu::CategoryName(qm_practice_menu::s_aOptions[Index].m_Category);

	const float Width = 380.0f;
	const float Height = qm_bind_menu_preview::MeasurePanelHeight(CUIRect{0.0f, 0.0f, Width, 0.0f},
		(int)qm_practice_menu::NUM_OPTIONS, 1.0f, false, qm_bind_menu::EMenu::PRACTICE, aCategories.data());
	const auto Layout = qm_bind_menu_preview::BuildLayout(CUIRect{0.0f, 0.0f, Width, Height},
		qm_bind_menu::ELayout::PANEL, (int)qm_practice_menu::NUM_OPTIONS, 0, 1.0f, false,
		qm_bind_menu::EMenu::PRACTICE, aCategories.data());
	EXPECT_EQ(Layout.m_Columns, 3);
	EXPECT_EQ(Layout.m_VisibleRows, Layout.m_TotalRows);
	int OptionCount = 0;
	for(const auto &Row : Layout.m_PanelRows)
	{
		if(!Row.m_Header)
			OptionCount += Row.m_OptionCount;
	}
	EXPECT_EQ(OptionCount, (int)qm_practice_menu::NUM_OPTIONS);
}
