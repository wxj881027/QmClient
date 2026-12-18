#include <game/client/QmUi/UiIconActionStrip.h>

#include <gtest/gtest.h>

TEST(QmIconActionStrip, PresenceAndLayoutTransitionInAndOutTogether)
{
	ui_widget::CIconActionStrip<2> Strip;
	constexpr int64_t Freq = 1000;
	constexpr int64_t Start = 10000;
	constexpr float EaseSeconds = 0.12f;
	constexpr float IconSize = 20.0f;
	constexpr float Gap = 4.0f;

	Strip.Update(Start, Freq, true, 0b11u, EaseSeconds, true);
	EXPECT_FLOAT_EQ(Strip.Presence(0, Start, Freq, EaseSeconds), 0.0f);
	const int64_t Mid = Start + (int64_t)(Freq * EaseSeconds * 0.5f);
	const float MidPresence = Strip.Presence(0, Mid, Freq, EaseSeconds);
	EXPECT_GT(MidPresence, 0.0f);
	EXPECT_LT(MidPresence, 1.0f);
	EXPECT_FLOAT_EQ(Strip.Presence(1, Start + (int64_t)(Freq * EaseSeconds), Freq, EaseSeconds), 1.0f);

	CUIRect Row{0.0f, 0.0f, 200.0f, IconSize};
	CUIRect Rects[2];
	Strip.Layout(Row, IconSize, Gap, Mid, Freq, EaseSeconds, Rects);
	EXPECT_FLOAT_EQ(Rects[1].x + Rects[1].w, Row.x + Row.w);
	EXPECT_LT(Rects[0].w, IconSize);
	EXPECT_LT(Rects[1].w, IconSize);
	EXPECT_GT(Strip.ReserveWidth(IconSize, Gap, Mid, Freq, EaseSeconds), 0.0f);
	EXPECT_LT(Strip.ReserveWidth(IconSize, Gap, Mid, Freq, EaseSeconds), 2.0f * (IconSize + Gap));

	const int64_t ExitStart = Start + (int64_t)(Freq * EaseSeconds);
	Strip.Update(ExitStart, Freq, true, 0u, EaseSeconds, true);
	const int64_t ExitMid = ExitStart + (int64_t)(Freq * EaseSeconds * 0.5f);
	EXPECT_GT(Strip.Presence(0, ExitMid, Freq, EaseSeconds), 0.0f);
	EXPECT_LT(Strip.Presence(0, ExitMid, Freq, EaseSeconds), 1.0f);
	EXPECT_FLOAT_EQ(Strip.Presence(0, ExitStart + (int64_t)(Freq * EaseSeconds), Freq, EaseSeconds), 0.0f);
}

TEST(QmIconActionStrip, NonInteractiveFramesDoNotAdvanceStateAndZeroMotionSnaps)
{
	ui_widget::CIconActionStrip<2> Strip;
	constexpr int64_t Freq = 1000;
	constexpr int64_t Start = 5000;
	Strip.Update(Start, Freq, true, 0b0u, 0.12f, true);
	Strip.Update(Start + 60, Freq, true, 0b1u, 0.12f, false);
	EXPECT_FLOAT_EQ(Strip.Presence(0, Start + 60, Freq, 0.12f), 0.0f);

	Strip.Update(Start + 120, Freq, false, 0b11u, 0.12f, true);
	EXPECT_FLOAT_EQ(Strip.Presence(0, Start + 120, Freq, 0.12f), 1.0f);
	EXPECT_FLOAT_EQ(Strip.Presence(1, Start + 120, Freq, 0.12f), 1.0f);
}
