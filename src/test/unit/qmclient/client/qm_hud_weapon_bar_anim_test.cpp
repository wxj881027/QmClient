#include <game/client/components/qmclient/hud_weapon_bar_anim.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

class QmHudWeaponBarAnim : public testing::Test
{
protected:
	static constexpr int CLIENT_ID = 5;
	static constexpr float FRAME_DT = 1.0f / 240.0f;

	std::array<qm_hud_weapon_bar::SWeaponTarget, NUM_WEAPONS> m_aTargets{};
	qm_hud_weapon_bar::CAnimation m_Bar;

	QmHudWeaponBarAnim()
	{
		m_aTargets[WEAPON_HAMMER] = {true, 14.0f};
		m_aTargets[WEAPON_GUN] = {true, 30.0f};
		m_aTargets[WEAPON_GRENADE] = {true, 42.0f};
		m_aTargets[WEAPON_LASER] = {true, 54.0f};
		Step(WEAPON_HAMMER);
	}

	void Step(int Active, int MotionLevel = 2, float Dt = FRAME_DT)
	{
		m_Bar.Update(CLIENT_ID, Active, m_aTargets, MotionLevel, Dt);
	}

	void Settle(int Active, int MotionLevel = 2)
	{
		for(int Frame = 0; Frame < 240; ++Frame)
			Step(Active, MotionLevel);
	}

	struct SSwitchSample
	{
		float m_PeakScale = 1.0f;
		float m_PeakTime = 0.0f;
		float m_LowestAfterPeak = 1.2f;
		float m_FinalScale = 1.0f;
	};

	SSwitchSample SampleGunSwitch(int FramesPerSecond, int MotionLevel) const
	{
		auto Bar = m_Bar;
		SSwitchSample Sample;
		const float Dt = 1.0f / FramesPerSecond;
		for(int Frame = 1; Frame <= FramesPerSecond; ++Frame)
		{
			Bar.Update(CLIENT_ID, WEAPON_GUN, m_aTargets, MotionLevel, Dt);
			const float Scale = Bar.Slot(WEAPON_GUN).m_Scale;
			if(Scale > Sample.m_PeakScale)
			{
				Sample.m_PeakScale = Scale;
				Sample.m_PeakTime = Frame * Dt;
			}
			else
				Sample.m_LowestAfterPeak = std::min(Sample.m_LowestAfterPeak, Scale);
		}
		Sample.m_FinalScale = Bar.Slot(WEAPON_GUN).m_Scale;
		return Sample;
	}

	void ExpectSteady(int Weapon, float Scale, float Alpha) const
	{
		const auto &Slot = m_Bar.Slot(Weapon);
		EXPECT_FLOAT_EQ(Slot.m_PosX, m_aTargets[Weapon].m_PosX);
		EXPECT_FLOAT_EQ(Slot.m_Scale, Scale);
		EXPECT_FLOAT_EQ(Slot.m_Alpha, Alpha);
	}
};

TEST_F(QmHudWeaponBarAnim, FullMotionPeaksAroundFiftyMillisecondsAndSettles)
{
	const auto Sample = SampleGunSwitch(240, 2);
	RecordProperty("peak_scale", std::to_string(Sample.m_PeakScale));
	RecordProperty("peak_time_ms", std::to_string(Sample.m_PeakTime * 1000.0f));
	RecordProperty("lowest_scale_after_peak", std::to_string(Sample.m_LowestAfterPeak));
	EXPECT_GE(Sample.m_PeakScale, 1.30f);
	EXPECT_LE(Sample.m_PeakScale, 1.40f);
	EXPECT_GE(Sample.m_PeakTime, 0.045f);
	EXPECT_LE(Sample.m_PeakTime, 0.060f);
	EXPECT_GE(Sample.m_LowestAfterPeak, 1.19f);
	EXPECT_FLOAT_EQ(Sample.m_FinalScale, 1.20f);
}

TEST_F(QmHudWeaponBarAnim, PreviousWeaponFadesAndShrinksToInactive)
{
	Step(WEAPON_GUN);
	const auto &Previous = m_Bar.Slot(WEAPON_HAMMER);
	EXPECT_LT(Previous.m_Scale, 1.2f);
	EXPECT_GT(Previous.m_Scale, 1.0f);
	EXPECT_LT(Previous.m_Alpha, 1.0f);
	EXPECT_GT(Previous.m_Alpha, 0.4f);
	EXPECT_GT(m_Bar.Slot(WEAPON_GUN).m_Alpha, 0.4f);
	EXPECT_LT(m_Bar.Slot(WEAPON_GUN).m_Alpha, 1.0f);

	Settle(WEAPON_GUN);
	ExpectSteady(WEAPON_HAMMER, 1.0f, 0.4f);
	ExpectSteady(WEAPON_GUN, 1.2f, 1.0f);
}

TEST_F(QmHudWeaponBarAnim, FullMotionHasComparablePeaksAt60And240Hertz)
{
	const auto Low = SampleGunSwitch(60, 2);
	const auto High = SampleGunSwitch(240, 2);
	EXPECT_NEAR(Low.m_PeakScale, High.m_PeakScale, 0.01f);
	EXPECT_FLOAT_EQ(Low.m_FinalScale, 1.2f);
	EXPECT_FLOAT_EQ(High.m_FinalScale, 1.2f);
}

TEST_F(QmHudWeaponBarAnim, SwitchingDuringAFramePreservesTheCurrentPose)
{
	Step(WEAPON_GUN);
	const auto Before = m_Bar.Slot(WEAPON_GUN);

	Step(WEAPON_GRENADE, 2, 0.0f);
	const auto &After = m_Bar.Slot(WEAPON_GUN);
	EXPECT_FLOAT_EQ(After.m_Scale, Before.m_Scale);
	EXPECT_FLOAT_EQ(After.m_Alpha, Before.m_Alpha);
	EXPECT_FLOAT_EQ(After.m_ScaleVelocity, Before.m_ScaleVelocity);
	EXPECT_FLOAT_EQ(After.m_AlphaVelocity, Before.m_AlphaVelocity);
	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GRENADE).m_Scale, 1.0f);
}

TEST_F(QmHudWeaponBarAnim, RepeatedFastSwitchesStayBoundedAndSettle)
{
	constexpr std::array aWeapons = {WEAPON_HAMMER, WEAPON_GUN, WEAPON_GRENADE, WEAPON_LASER};
	for(int Repeat = 0; Repeat < 60; ++Repeat)
	{
		for(const int Active : aWeapons)
		{
			Step(Active);
			for(const int Weapon : aWeapons)
			{
				SCOPED_TRACE(Weapon);
				const auto &Slot = m_Bar.Slot(Weapon);
				EXPECT_TRUE(std::isfinite(Slot.m_Scale));
				EXPECT_GE(Slot.m_Scale, 0.9f);
				EXPECT_LE(Slot.m_Scale, 1.4f);
				EXPECT_GE(Slot.m_Alpha, 0.0f);
				EXPECT_LE(Slot.m_Alpha, 1.0f);
			}
		}
	}

	Settle(WEAPON_LASER);
	for(const int Weapon : aWeapons)
		ExpectSteady(Weapon, Weapon == WEAPON_LASER ? 1.2f : 1.0f, Weapon == WEAPON_LASER ? 1.0f : 0.4f);
}

TEST_F(QmHudWeaponBarAnim, SwitchingClientSnapsTheNewBarToItsOwnInventory)
{
	Step(WEAPON_GUN);
	m_aTargets[WEAPON_HAMMER] = {};
	m_aTargets[WEAPON_GUN].m_PosX = 13.0f;
	m_aTargets[WEAPON_NINJA] = {true, 63.0f};

	m_Bar.Update(CLIENT_ID + 1, WEAPON_NINJA, m_aTargets, 2, FRAME_DT);

	EXPECT_EQ(m_Bar.ActiveWeapon(), WEAPON_NINJA);
	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_HAMMER).m_Alpha, 0.0f);
	ExpectSteady(WEAPON_GUN, 1.0f, 0.4f);
	ExpectSteady(WEAPON_NINJA, 1.2f, 1.0f);
}

TEST_F(QmHudWeaponBarAnim, ResetDropsMomentumForTheSameClient)
{
	Step(WEAPON_GUN);
	m_Bar.Reset();
	Step(WEAPON_LASER);
	ExpectSteady(WEAPON_GUN, 1.0f, 0.4f);
	ExpectSteady(WEAPON_LASER, 1.2f, 1.0f);

	Step(WEAPON_LASER);
	ExpectSteady(WEAPON_LASER, 1.2f, 1.0f);
}

TEST_F(QmHudWeaponBarAnim, DisablingMotionImmediatelySettlesAndClearsExits)
{
	Step(WEAPON_GUN);
	m_aTargets[WEAPON_GUN] = {};
	m_aTargets[WEAPON_GRENADE].m_PosX = 30.0f;
	Step(WEAPON_LASER, 0, 0.0f);

	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GUN).m_Alpha, 0.0f);
	ExpectSteady(WEAPON_HAMMER, 1.0f, 0.4f);
	ExpectSteady(WEAPON_GRENADE, 1.0f, 0.4f);
	ExpectSteady(WEAPON_LASER, 1.2f, 1.0f);
	Step(WEAPON_LASER);
	ExpectSteady(WEAPON_LASER, 1.2f, 1.0f);
}

TEST_F(QmHudWeaponBarAnim, ReducedMotionKeepsASmallerPeak)
{
	const auto Reduced = SampleGunSwitch(240, 1);
	const auto Full = SampleGunSwitch(240, 2);
	RecordProperty("reduced_peak_scale", std::to_string(Reduced.m_PeakScale));
	EXPECT_GT(Reduced.m_PeakScale, 1.20f);
	EXPECT_LT(Reduced.m_PeakScale, Full.m_PeakScale - 0.08f);
	EXPECT_FLOAT_EQ(Reduced.m_FinalScale, 1.20f);
}

TEST_F(QmHudWeaponBarAnim, InvalidAndUnheldActiveWeaponsLeaveEveryHeldSlotInactive)
{
	for(const int Active : std::array<int, 3>{-1, NUM_WEAPONS, WEAPON_NINJA})
	{
		SCOPED_TRACE(Active);
		Settle(Active);
		EXPECT_EQ(m_Bar.ActiveWeapon(), -1);
		ExpectSteady(WEAPON_HAMMER, 1.0f, 0.4f);
		ExpectSteady(WEAPON_GUN, 1.0f, 0.4f);
		EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_NINJA).m_Alpha, 0.0f);
	}
}

TEST_F(QmHudWeaponBarAnim, PickupFadesInAndMovesTheFollowingWeapon)
{
	m_aTargets[WEAPON_SHOTGUN] = {true, 42.0f};
	m_aTargets[WEAPON_GRENADE].m_PosX = 54.0f;
	m_aTargets[WEAPON_LASER].m_PosX = 66.0f;
	Step(WEAPON_HAMMER);

	const auto &Pickup = m_Bar.Slot(WEAPON_SHOTGUN);
	EXPECT_FLOAT_EQ(Pickup.m_PosX, 42.0f);
	EXPECT_GT(Pickup.m_Alpha, 0.0f);
	EXPECT_LT(Pickup.m_Alpha, 0.4f);
	EXPECT_LT(Pickup.m_Scale, 1.0f);
	EXPECT_GT(m_Bar.Slot(WEAPON_GRENADE).m_PosX, 42.0f);
	EXPECT_LT(m_Bar.Slot(WEAPON_GRENADE).m_PosX, 54.0f);

	Settle(WEAPON_HAMMER);
	ExpectSteady(WEAPON_SHOTGUN, 1.0f, 0.4f);
	ExpectSteady(WEAPON_GRENADE, 1.0f, 0.4f);
}

TEST_F(QmHudWeaponBarAnim, LostWeaponFadesOutAndReleasesItsSlot)
{
	m_aTargets[WEAPON_GUN] = {};
	m_aTargets[WEAPON_GRENADE].m_PosX = 30.0f;
	m_aTargets[WEAPON_LASER].m_PosX = 42.0f;
	Step(WEAPON_HAMMER);

	const auto &Exit = m_Bar.Slot(WEAPON_GUN);
	EXPECT_FLOAT_EQ(Exit.m_PosX, 30.0f);
	EXPECT_GT(Exit.m_Alpha, 0.0f);
	EXPECT_LT(Exit.m_Alpha, 0.4f);
	EXPECT_GT(m_Bar.Slot(WEAPON_GRENADE).m_PosX, 30.0f);
	EXPECT_LT(m_Bar.Slot(WEAPON_GRENADE).m_PosX, 42.0f);

	Settle(WEAPON_HAMMER);
	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GUN).m_Alpha, 0.0f);
	ExpectSteady(WEAPON_GRENADE, 1.0f, 0.4f);

	m_aTargets[WEAPON_GUN] = {true, 48.0f};
	Step(WEAPON_HAMMER);
	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GUN).m_PosX, 48.0f);
	EXPECT_GT(m_Bar.Slot(WEAPON_GUN).m_Alpha, 0.0f);
}

TEST_F(QmHudWeaponBarAnim, ReacquiringAnExitingWeaponContinuesFromTheVisiblePose)
{
	m_aTargets[WEAPON_GUN] = {};
	Step(WEAPON_HAMMER);
	const auto Before = m_Bar.Slot(WEAPON_GUN);
	ASSERT_GT(Before.m_Alpha, 0.0f);

	m_aTargets[WEAPON_GUN] = {true, 44.0f};
	Step(WEAPON_HAMMER, 2, 0.0f);
	const auto &After = m_Bar.Slot(WEAPON_GUN);
	EXPECT_FLOAT_EQ(After.m_PosX, Before.m_PosX);
	EXPECT_FLOAT_EQ(After.m_Alpha, Before.m_Alpha);
	EXPECT_FLOAT_EQ(After.m_AlphaVelocity, Before.m_AlphaVelocity);

	Settle(WEAPON_HAMMER);
	ExpectSteady(WEAPON_GUN, 1.0f, 0.4f);
}

TEST_F(QmHudWeaponBarAnim, OversizedFrameStepsLikeOneHundredMilliseconds)
{
	auto Reference = m_Bar;
	Reference.Update(CLIENT_ID, WEAPON_GUN, m_aTargets, 2, 0.1f);
	Step(WEAPON_GUN, 2, 10.0f);

	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GUN).m_Scale, Reference.Slot(WEAPON_GUN).m_Scale);
	EXPECT_FLOAT_EQ(m_Bar.Slot(WEAPON_GUN).m_Alpha, Reference.Slot(WEAPON_GUN).m_Alpha);
	EXPECT_GT(m_Bar.Slot(WEAPON_GUN).m_Scale, 1.2f);
}

TEST(QmHudWeaponLayout, OnlyFirstHeldWeaponOffsetsTheRowAndMediaAnchor)
{
	struct SWeapon
	{
		bool m_Got = false;
	};
	std::array<SWeapon, NUM_WEAPONS> aWeapons{};
	EXPECT_FLOAT_EQ(qm_hud_weapon_bar::SLayout::Build(aWeapons).m_Right, 17.0f);
	aWeapons[WEAPON_GUN].m_Got = true;
	aWeapons[WEAPON_GRENADE].m_Got = true;
	const auto WithoutHammer = qm_hud_weapon_bar::SLayout::Build(aWeapons);
	EXPECT_FALSE(WithoutHammer.m_aTargets[WEAPON_HAMMER].m_Held);
	EXPECT_FLOAT_EQ(WithoutHammer.m_aTargets[WEAPON_GUN].m_PosX, 13.0f);
	EXPECT_FLOAT_EQ(WithoutHammer.m_aTargets[WEAPON_GRENADE].m_PosX, 25.0f);
	EXPECT_FLOAT_EQ(WithoutHammer.m_Right, 37.0f);

	aWeapons[WEAPON_HAMMER].m_Got = true;
	const auto WithHammer = qm_hud_weapon_bar::SLayout::Build(aWeapons);
	EXPECT_FLOAT_EQ(WithHammer.m_aTargets[WEAPON_HAMMER].m_PosX, 14.0f);
	EXPECT_FLOAT_EQ(WithHammer.m_aTargets[WEAPON_GUN].m_PosX, 30.0f);
	EXPECT_FLOAT_EQ(WithHammer.m_aTargets[WEAPON_GRENADE].m_PosX, 42.0f);
	EXPECT_FLOAT_EQ(WithHammer.m_Right, 54.0f);
}
