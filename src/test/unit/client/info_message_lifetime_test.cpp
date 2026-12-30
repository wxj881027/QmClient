#include <engine/shared/protocol.h>

#include <game/client/components/infomessages.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

namespace
{
	struct SMessage
	{
		int m_Tick = -1;
	};
}

TEST(InfoMessageLifetime, ExpiresOnlyAfterTenSeconds)
{
	EXPECT_FALSE(InfoMessageExpired(1000, 500, SERVER_TICK_SPEED));
	EXPECT_TRUE(InfoMessageExpired(1001, 500, SERVER_TICK_SPEED));
}

TEST(InfoMessageLifetime, RecentMessagesNearTheTickLimitStayVisible)
{
	constexpr int LAST_TICK = std::numeric_limits<int>::max();
	EXPECT_FALSE(InfoMessageExpired(LAST_TICK, LAST_TICK - 300, SERVER_TICK_SPEED));
	EXPECT_TRUE(InfoMessageExpired(LAST_TICK, LAST_TICK - 501, SERVER_TICK_SPEED));
}

TEST(InfoMessageLifetime, TickRollbackKeepsLiveRowsInRingOrderWhenNewestExpires)
{
	SMessage aMessages[QmInfoMessages::MAX_ROWS]{{100}, {750}, {900}, {-1}, {500}};
	std::vector<int> vTicks;
	const auto Release = [](SMessage &Message) { Message.m_Tick = -1; };
	const auto Visit = [&](const SMessage &Message) { vTicks.push_back(Message.m_Tick); };
	EXPECT_TRUE(QmInfoMessages::VisitLive(aMessages, 0, 1000, SERVER_TICK_SPEED, Release, Visit));
	EXPECT_EQ(vTicks, (std::vector<int>{750, 900, 500}));
	EXPECT_EQ(aMessages[0].m_Tick, -1);

	vTicks.clear();
	EXPECT_TRUE(QmInfoMessages::VisitLive(aMessages, 0, 350, SERVER_TICK_SPEED, Release, Visit));
	EXPECT_EQ(vTicks, (std::vector<int>{750, 900, 500}));
}

TEST(InfoMessageLifetime, HiddenRowsRemainActiveUntilTheLastOneExpires)
{
	SMessage aMessages[QmInfoMessages::MAX_ROWS]{{10}, {20}};
	int Releases = 0;
	const auto Release = [&](SMessage &Message) {
		++Releases;
		Message.m_Tick = -1;
	};
	const auto Hide = [](const SMessage &) {};
	EXPECT_TRUE(QmInfoMessages::VisitLive(aMessages, 1, 520, SERVER_TICK_SPEED, Release, Hide));
	EXPECT_EQ(Releases, 1);
	EXPECT_FALSE(QmInfoMessages::VisitLive(aMessages, 1, 521, SERVER_TICK_SPEED, Release, Hide));
	EXPECT_EQ(Releases, 2);
	EXPECT_FALSE(QmInfoMessages::VisitLive(aMessages, 1, 525, SERVER_TICK_SPEED, Release, Hide));
	EXPECT_EQ(Releases, 2);
}

TEST(InfoMessageLifetime, EnqueueDuringCleanupKeepsTheNextFrameAwake)
{
	SMessage aMessages[QmInfoMessages::MAX_ROWS]{{10}};
	const auto Release = [&](SMessage &Message) {
		Message.m_Tick = -1;
		aMessages[1].m_Tick = 700;
	};
	int Seen = 0;
	const auto Visit = [&](const SMessage &Message) { Seen = Message.m_Tick; };
	EXPECT_TRUE(QmInfoMessages::VisitLive(aMessages, 0, 700, SERVER_TICK_SPEED, Release, Visit));
	EXPECT_EQ(Seen, 0);
	EXPECT_TRUE(QmInfoMessages::VisitLive(aMessages, 1, 701, SERVER_TICK_SPEED, Release, Visit));
	EXPECT_EQ(Seen, 700);
}
