// 媒体会话选源与时间轴新鲜度：Windows SMTC 的「当前会话」不会随浏览器视频
// 停下自动让位，必须自己按播放状态挑。
// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/system_media_controls.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	int Priority(SystemMediaControls::ESessionActivity Activity)
	{
		return SystemMediaControls::SessionActivityPriority(Activity, true);
	}
}

TEST(QmMediaSessionPick, PlayingBeatsPausedAndStopped)
{
	using Activity = SystemMediaControls::ESessionActivity;
	const int aPriorities[] = {Priority(Activity::PAUSED), Priority(Activity::PLAYING), Priority(Activity::STOPPED)};
	// 当前会话（暂停的浏览器）不该压过另一个正在播放的播放器。
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities, 3, 0), 1);
}

TEST(QmMediaSessionPick, TiesKeepCurrentSession)
{
	using Activity = SystemMediaControls::ESessionActivity;
	const int aPriorities[] = {Priority(Activity::PLAYING), Priority(Activity::PLAYING)};
	// 两个都在播：保留系统当前会话，不要为了「换而换」来回跳。
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities, 2, 1), 1);
	const int aPaused[] = {Priority(Activity::PAUSED), Priority(Activity::PAUSED), Priority(Activity::STOPPED)};
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPaused, 3, 0), 0);
}

TEST(QmMediaSessionPick, InvalidCurrentFallsBackToFirstBest)
{
	using Activity = SystemMediaControls::ESessionActivity;
	const int aPriorities[] = {Priority(Activity::STOPPED), Priority(Activity::PLAYING), Priority(Activity::PLAYING)};
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities, 3, -1), 1);
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities, 3, 99), 1);
}

TEST(QmMediaSessionPick, EmptySessionListHasNoSelection)
{
	EXPECT_EQ(SystemMediaControls::PickMediaSession(nullptr, 0, -1), -1);
}

TEST(QmMediaSessionPick, CurrentSessionMayAppearAfterTheFirstEightCandidates)
{
	std::array<int, 12> aPriorities;
	aPriorities.fill(Priority(SystemMediaControls::ESessionActivity::PLAYING));
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities.data(), aPriorities.size(), 11), 11);
}

TEST(QmMediaSessionPick, TabsWithTheSameAppIdHaveDistinctSessions)
{
	int FirstTab = 0;
	int SecondTab = 0;
	EXPECT_TRUE(SystemMediaControls::SameSmtcSession(&FirstTab, "Chrome", &FirstTab, "Chrome"));
	EXPECT_FALSE(SystemMediaControls::SameSmtcSession(&FirstTab, "Chrome", &SecondTab, "Chrome"));
	EXPECT_FALSE(SystemMediaControls::SameSmtcSession(&FirstTab, "Chrome", &FirstTab, "Edge"));
	EXPECT_FALSE(SystemMediaControls::SameSmtcSession(&FirstTab, "", &FirstTab, "Chrome"));
	EXPECT_FALSE(SystemMediaControls::SameSmtcSession(nullptr, "Chrome", nullptr, "Chrome"));
}

TEST(QmMediaSessionPick, RejectsClosedAndEmptyStoppedSessions)
{
	using Activity = SystemMediaControls::ESessionActivity;
	const int aPriorities[] = {
		SystemMediaControls::SessionActivityPriority(Activity::STOPPED, false),
		SystemMediaControls::SessionActivityPriority(Activity::CLOSED, true),
	};
	EXPECT_EQ(SystemMediaControls::PickMediaSession(aPriorities, 2, 1), -1);
}

TEST(QmMediaSessionPick, PlayerStillWithinTrackRemainsPreferredWithoutTimelineEvents)
{
	using namespace SystemMediaControls;
	constexpr int64_t Now = 100'000'000'000LL;
	constexpr STimelineProperties Timeline{0, 180 * HUNDRED_NS_PER_SECOND, 20 * HUNDRED_NS_PER_SECOND, Now - 60 * HUNDRED_NS_PER_SECOND};
	const int aPriorities[] = {Priority(ESessionActivity::PAUSED), Priority(SmtcPlayingActivity(Timeline, Now, 1.0))};
	EXPECT_EQ(PickMediaSession(aPriorities, 2, 0), 1);
}

TEST(QmMediaSessionPick, ProjectsToEndUsingPlaybackRateAndAllowingGrace)
{
	using namespace SystemMediaControls;
	constexpr int64_t Now = 100'000'000'000LL;
	constexpr int64_t Second = HUNDRED_NS_PER_SECOND;
	constexpr STimelineProperties Timeline{10 * Second, 190 * Second, 188 * Second, Now - 4 * Second};

	EXPECT_EQ(SmtcPlayingActivity(Timeline, Now, 1.0), ESessionActivity::PLAYING);
	EXPECT_EQ(SmtcPlayingActivity(Timeline, Now, 2.0), ESessionActivity::PAUSED);
	EXPECT_EQ(SmtcPlayingActivity({}, Now, 1.0), ESessionActivity::PLAYING);
}
