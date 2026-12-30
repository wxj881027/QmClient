#include <game/client/QmUi/QmListEntryAnimation.h>
#include <game/client/QmUi/QmMotion.h>

#include <gtest/gtest.h>

namespace
{
	constexpr auto INTERACTIVE = EQmListEntryRenderPass::INTERACTIVE;
	constexpr auto BACKGROUND = EQmListEntryRenderPass::BACKGROUND;
	constexpr auto MEASUREMENT = EQmListEntryRenderPass::MEASUREMENT;
}

// Resolve 返回入场生命周期已流逝秒数（-1 = 未在动画中）；整列透明度由
// QmListEntryFade 计算，不逐行错开、不位移。断言分两层：生命周期与淡入曲线。
TEST(QmMotionAppearFade, TextureFadeWaitsForFirstVisibleFrameAndHonorsMotionLevel)
{
	SUiAnimTransition Full;
	Full.m_DurationSec = 0.25f;
	SUiAnimTransition Reduced;
	Reduced.m_DurationSec = 0.15f;
	int64_t Start = 0;
	// 关动效直接就位，不记录起点。
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1000, 1000, 0, Full, Reduced), 1.0f);
	EXPECT_EQ(Start, 0);
	// 首次可见帧才开始计时，半程 smoothstep = 0.5，结束钉到 1。
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1000, 1000, 2, Full, Reduced), 0.0f);
	EXPECT_EQ(Start, 1000);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1125, 1000, 2, Full, Reduced), 0.5f);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1250, 1000, 2, Full, Reduced), 1.0f);
	int64_t ReducedStart = 0;
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&ReducedStart, 1000, 1000, 1, Full, Reduced), 0.0f);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&ReducedStart, 1075, 1000, 1, Full, Reduced), 0.5f);
}

TEST(QmMotionAppearFade, MeasurementDoesNotStartOrAdvanceFade)
{
	SUiAnimTransition Full;
	Full.m_DurationSec = 0.25f;
	SUiAnimTransition Reduced;
	Reduced.m_DurationSec = 0.15f;
	int64_t Start = 0;
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1000, 1000, 2, Full, Reduced, true), 1.0f);
	EXPECT_EQ(Start, 0);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1200, 1000, 2, Full, Reduced), 0.0f);
	EXPECT_EQ(Start, 1200);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1325, 1000, 2, Full, Reduced, true), 1.0f);
	EXPECT_EQ(Start, 1200);
	EXPECT_FLOAT_EQ(qm_motion::ResolveSmoothAppearFade(&Start, 1325, 1000, 2, Full, Reduced), 0.5f);
}

TEST(QmListEntryAnimation, LongConsoleOverlayDoesNotReplayOnReturn)
{
	CQmListEntryAnimation Animation;
	EXPECT_FLOAT_EQ(Animation.Resolve(1000, 1000, true, 2, INTERACTIVE), 0.0f);
	EXPECT_FLOAT_EQ(Animation.Resolve(1180, 1000, true, 2, INTERACTIVE), 0.18f);
	for(int64_t Now = 1196; Now <= 2400; Now += 16)
	{
		const float Elapsed = Animation.Resolve(Now, 1000, true, 2, BACKGROUND);
		// 遮盖期喂帧不重置生命周期：要么续播（elapsed 递增），要么已自然结束。
		EXPECT_TRUE(Elapsed < 0.0f || Elapsed >= 0.18f);
	}
	// 全程无失联 gap，返回交互渲染时不再重放。
	EXPECT_FLOAT_EQ(Animation.Resolve(2416, 1000, true, 2, INTERACTIVE), -1.0f);
}

TEST(QmListEntryAnimation, ConsoleDuringEntryKeepsTheVisibleTrajectory)
{
	for(const int Level : {1, 2})
	{
		SCOPED_TRACE(Level);
		CQmListEntryAnimation Animation;
		CQmListEntryAnimation Reference;
		Animation.Resolve(1000, 1000, true, Level, INTERACTIVE);
		Reference.Resolve(1000, 1000, true, Level, INTERACTIVE);
		for(int64_t Now = 1016; Now < 1160; Now += 16)
		{
			const auto Pass = (Now - 1000) % 32 == 0 ? INTERACTIVE : BACKGROUND;
			EXPECT_FLOAT_EQ(Animation.Resolve(Now, 1000, true, Level, Pass), Reference.Resolve(Now, 1000, true, Level, INTERACTIVE));
		}
		// Full 档0.20s 未满，仍在续播；Reduced 档 0.10s 已自然结束。
		const float Expected = Level == 1 ? -1.0f : 0.18f;
		EXPECT_FLOAT_EQ(Animation.Resolve(1180, 1000, true, Level, INTERACTIVE), Expected);
	}
}

TEST(QmListEntryAnimation, FirstVisibleFrameBehindConsoleStartsEntry)
{
	CQmListEntryAnimation Animation;
	EXPECT_FLOAT_EQ(Animation.Resolve(1000, 1000, true, 2, BACKGROUND), 0.0f);
	// 启动帧整列透明度为 0，随后 ease-out 淡入。
	EXPECT_FLOAT_EQ(QmListEntryFade(0.0f, 2), 0.0f);
	EXPECT_GT(Animation.Resolve(1080, 1000, true, 2, BACKGROUND), 0.0f);
	EXPECT_GT(QmListEntryFade(0.08f, 2), 0.0f);
	EXPECT_LT(QmListEntryFade(0.08f, 2), 1.0f);
	EXPECT_FLOAT_EQ(Animation.Resolve(1180, 1000, true, 2, INTERACTIVE), 0.18f);
}

TEST(QmListEntryAnimation, ActualPageAbsenceStillReplaysEntry)
{
	CQmListEntryAnimation Animation;
	Animation.Resolve(1000, 1000, true, 2, INTERACTIVE);
	EXPECT_FLOAT_EQ(Animation.Resolve(1180, 1000, true, 2, INTERACTIVE), 0.18f);
	// 失联超过 gap 后实际重放：重启动帧 elapsed 归零，整列回到淡入起点。
	EXPECT_FLOAT_EQ(Animation.Resolve(1700, 1000, true, 2, INTERACTIVE), 0.0f);
	EXPECT_FLOAT_EQ(QmListEntryFade(0.0f, 2), 0.0f);
}

TEST(QmListEntryAnimation, MeasurementDoesNotKeepAnAbsentPageAlive)
{
	CQmListEntryAnimation Animation;
	Animation.Resolve(1000, 1000, true, 2, INTERACTIVE);
	for(int64_t Now = 1016; Now <= 2400; Now += 16)
		EXPECT_FLOAT_EQ(Animation.Resolve(Now, 1000, true, 2, MEASUREMENT), -1.0f);
	// 测量趟既不推进也不保活：失联 gap 仍按最后一次可见渲染计算，实际重放。
	EXPECT_FLOAT_EQ(Animation.Resolve(2416, 1000, true, 2, INTERACTIVE), 0.0f);
}

TEST(QmListEntryAnimation, MeasurementDoesNotInitializeOrCancelVisibleEntry)
{
	CQmListEntryAnimation Animation;
	EXPECT_FLOAT_EQ(Animation.Resolve(1000, 1000, true, 2, MEASUREMENT), -1.0f);
	EXPECT_FLOAT_EQ(Animation.Resolve(1100, 1000, true, 2, INTERACTIVE), 0.0f);
	const float Before = Animation.Resolve(1140, 1000, true, 2, INTERACTIVE);
	EXPECT_FLOAT_EQ(Animation.Resolve(1140, 1000, false, 0, MEASUREMENT), -1.0f);
	EXPECT_FLOAT_EQ(Animation.Resolve(1140, 1000, true, 2, INTERACTIVE), Before);
}

TEST(QmListEntryAnimation, DisablingMotionBehindConsoleCancelsTheOldEntry)
{
	CQmListEntryAnimation Animation;
	Animation.Resolve(1000, 1000, true, 2, INTERACTIVE);
	EXPECT_FLOAT_EQ(Animation.Resolve(1040, 1000, false, 0, BACKGROUND), -1.0f);
	EXPECT_FLOAT_EQ(Animation.Resolve(1080, 1000, true, 2, INTERACTIVE), -1.0f);
}

TEST(QmListEntryAnimation, ResetStartsANewDisplayCycle)
{
	CQmListEntryAnimation Animation;
	Animation.Resolve(1000, 1000, true, 2, INTERACTIVE);
	Animation.Resolve(1200, 1000, true, 2, INTERACTIVE);
	Animation.Reset();
	EXPECT_FLOAT_EQ(Animation.Resolve(1216, 1000, true, 1, INTERACTIVE), 0.0f);
	// Reduced 档同样从全透明起步，只是更快收尾。
	EXPECT_FLOAT_EQ(QmListEntryFade(0.0f, 1), 0.0f);
}

TEST(QmListEntryAnimation, WholeColumnFadesTogetherWithoutStaggerOrOffset)
{
	// 未在动画中（-1）与动效关闭时不淡入。
	EXPECT_FLOAT_EQ(QmListEntryFade(-1.0f, 2), 1.0f);
	EXPECT_FLOAT_EQ(QmListEntryFade(0.05f, 0), 1.0f);
	// Full 档 0.20s、Reduced 档 0.10s，两档都从 0 到 1 单调收尾；无行号入参，
	// 不存在逐行错开——深处行与首行同步出现。
	EXPECT_FLOAT_EQ(QmListEntryFade(0.0f, 2), 0.0f);
	EXPECT_FLOAT_EQ(QmListEntryFade(0.20f, 2), 1.0f);
	EXPECT_FLOAT_EQ(QmListEntryFade(0.10f, 1), 1.0f);
	float Previous = 0.0f;
	for(int Step = 0; Step <= 19; ++Step)
	{
		const float Fade = QmListEntryFade(Step * 0.01f, 2);
		EXPECT_GE(Fade, Previous);
		EXPECT_LE(Fade, 1.0f);
		Previous = Fade;
	}
	// 生命周期总时长与淡入时长一致，不再有错峰铺满段。
	EXPECT_FLOAT_EQ(QmListEntryDurationSeconds(2), 0.20f);
	EXPECT_FLOAT_EQ(QmListEntryDurationSeconds(1), 0.10f);
}
