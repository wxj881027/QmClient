#include <game/client/components/touch_controls.h>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace
{
	class CTestTouchBehavior : public CTouchControls::CTouchButtonBehavior
	{
	public:
		int m_Deactivations = 0;
		std::optional<bool> m_LastByFinger;

		CTouchControls::CButtonLabel GetLabel() const override { return {CTouchControls::CButtonLabel::EType::PLAIN, ""}; }
		void WriteToConfiguration(CJsonWriter *pWriter) override {}
		const char *GetBehaviorType() const override { return "test"; }
		void OnDeactivate(bool ByFinger) override
		{
			++m_Deactivations;
			m_LastByFinger = ByFinger;
		}
	};

	IInput::CTouchFingerState PressAt(int Time)
	{
		IInput::CTouchFingerState State{};
		State.m_PressTime = std::chrono::nanoseconds(Time);
		return State;
	}
}

TEST(QmTouchControlsState, VisibilitySharesEachConditionOnlyWithinOnePass)
{
	using EFlag = CTouchControls::EButtonVisibility;
	bool Open = false;
	int Reads = 0;
	const std::function<bool()> Read = [&] {
		++Reads;
		return Open;
	};
	CTouchControls::CVisibilityPass InputPass;
	EXPECT_FALSE(InputPass.Get(EFlag::EXTRA_MENU_1, Read));
	EXPECT_FALSE(InputPass.Get(EFlag::EXTRA_MENU_1, Read));
	EXPECT_EQ(Reads, 1);
	EXPECT_FALSE(InputPass.Get(EFlag::EXTRA_MENU_2, Read));
	EXPECT_EQ(Reads, 2);
	Open = true;
	CTouchControls::CVisibilityPass DrawPass;
	EXPECT_TRUE(DrawPass.Get(EFlag::EXTRA_MENU_1, Read));
	EXPECT_TRUE(DrawPass.Get(EFlag::EXTRA_MENU_1, Read));
	EXPECT_EQ(Reads, 3);
}

TEST(QmTouchControlsState, NeighborVisibilityAndShapeInvalidateTheWholeLayout)
{
	using EShape = CTouchControls::EButtonShape;
	CTouchControls::CGameLayout Layout;
	CTouchControls::CGameLayout::SButton Left;
	CTouchControls::CGameLayout::SButton Right;
	CTouchControls::CUnitRect RightRect{50000, 0, 50000, 50000};
	const auto Draw = [&](bool Visible, EShape Shape) {
		Layout.Begin(2, vec2(2000, 1200));
		Layout.Observe(Left, {0, 0, 50000, 50000}, EShape::RECT, true);
		Layout.Observe(Right, RightRect, Shape, Visible);
		return Layout.Changed();
	};
	EXPECT_TRUE(Draw(true, EShape::RECT));
	EXPECT_FALSE(Draw(true, EShape::RECT));
	EXPECT_TRUE(Draw(false, EShape::RECT));
	EXPECT_FALSE(Draw(false, EShape::RECT));
	EXPECT_TRUE(Draw(true, EShape::RECT));
	EXPECT_TRUE(Draw(true, EShape::CIRCLE));
	EXPECT_FALSE(Draw(true, EShape::CIRCLE));
	++RightRect.m_X;
	EXPECT_TRUE(Draw(true, EShape::CIRCLE));
}

TEST(QmTouchControlsState, LayoutRefreshesOnResizeDeletionAndSameSlotReplacement)
{
	CTouchControls::CGameLayout Layout;
	CTouchControls::CGameLayout::SButton First;
	CTouchControls::CGameLayout::SButton Last;
	const auto Draw = [&](bool WithLast, vec2 Size) {
		Layout.Begin(WithLast ? 2 : 1, Size);
		Layout.Observe(First, {0, 0, 50000, 50000}, CTouchControls::EButtonShape::RECT, true);
		if(WithLast)
			Layout.Observe(Last, {50000, 0, 50000, 50000}, CTouchControls::EButtonShape::RECT, true);
		return Layout.Changed();
	};
	const vec2 Portrait(800, 1200);
	const vec2 Landscape(1800, 1200);
	EXPECT_TRUE(Draw(true, Portrait));
	EXPECT_FALSE(Draw(true, Portrait));
	EXPECT_TRUE(Draw(true, Landscape));
	EXPECT_FALSE(Draw(true, Landscape));
	EXPECT_TRUE(Draw(false, Landscape));
	EXPECT_FALSE(Draw(false, Landscape));
	First = {};
	EXPECT_TRUE(Draw(false, Landscape));
	EXPECT_FALSE(Draw(false, Landscape));
}

TEST(QmTouchControlsState, NewBehaviorStartsInactive)
{
	CTestTouchBehavior Behavior;
	EXPECT_FALSE(Behavior.IsActive());
	Behavior.Reset();
	EXPECT_EQ(Behavior.m_Deactivations, 0);
}

TEST(QmTouchControlsState, ResetReleasesHeldBehaviorOnceWithoutAFingerRelease)
{
	CTestTouchBehavior Behavior;
	Behavior.m_Active = true;
	Behavior.Reset();
	Behavior.Reset();

	EXPECT_FALSE(Behavior.IsActive());
	EXPECT_EQ(Behavior.m_Deactivations, 1);
	EXPECT_EQ(Behavior.m_LastByFinger, false);
}

TEST(QmTouchControlsState, HoldingTwoPressesDoesNotGrowLongPressExclusions)
{
	std::vector<IInput::CTouchFingerState> vExcluded;
	const std::array aPresses{PressAt(1), PressAt(2)};
	for(int Frame = 0; Frame < 200; ++Frame)
	{
		ASSERT_TRUE(qm_touch_controls::UpdateLongPressExclusions(vExcluded, aPresses));
	}

	ASSERT_EQ(vExcluded.size(), 1u);
	EXPECT_TRUE(qm_touch_controls::SamePress(vExcluded.front(), aPresses.back()));
}

TEST(QmTouchControlsState, SecondaryPressStaysExcludedUntilItsFingerIsReused)
{
	std::vector<IInput::CTouchFingerState> vExcluded;
	const std::array aPresses{PressAt(1), PressAt(2)};
	ASSERT_TRUE(qm_touch_controls::UpdateLongPressExclusions(vExcluded, aPresses));

	EXPECT_FALSE(qm_touch_controls::UpdateLongPressExclusions(vExcluded, std::span(aPresses).last(1)));
	const std::array aNewPress{PressAt(3)};
	ASSERT_EQ(aNewPress.front().m_Finger, aPresses.back().m_Finger);
	EXPECT_TRUE(qm_touch_controls::UpdateLongPressExclusions(vExcluded, aNewPress));
	EXPECT_TRUE(vExcluded.empty());
}
