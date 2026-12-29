#include <game/client/components/sounds.h>

#include <gtest/gtest.h>

#include <vector>

namespace
{
	class SoundQueue : public ::testing::Test
	{
	protected:
		CSounds::CQueue m_Queue;
		std::vector<int> m_vPlayed;

		void Dispatch(int64_t Now, bool Ready = true)
		{
			m_Queue.Dispatch(Now, [this, Ready](int, int SetId) {
				if(Ready)
					m_vPlayed.push_back(SetId);
				return Ready;
			});
		}
	};
}

TEST_F(SoundQueue, FirstAnnouncementIsImmediateAndNextOneHonorsTheIntervalAfterEmptying)
{
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 7));
	Dispatch(0);
	EXPECT_TRUE(m_Queue.Empty());
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 8));
	Dispatch(299 * time_freq() / 1000);
	EXPECT_EQ(m_vPlayed, (std::vector<int>{7}));
	Dispatch(300 * time_freq() / 1000);
	EXPECT_EQ(m_vPlayed, (std::vector<int>{7, 8}));
}

TEST_F(SoundQueue, UnreadySetKeepsItsPlaceWithoutStartingTheCooldown)
{
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 3));
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 4));
	Dispatch(0, false);
	EXPECT_TRUE(m_vPlayed.empty());
	Dispatch(1);
	EXPECT_EQ(m_vPlayed, (std::vector<int>{3}));
	Dispatch(time_freq());
	EXPECT_EQ(m_vPlayed, (std::vector<int>{3, 4}));
}

TEST_F(SoundQueue, RepeatedMenuRequestsDoNotStackButSeparateFlagEventsRemain)
{
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_MUSIC, 9));
	EXPECT_FALSE(m_Queue.Push(CSounds::CHN_MUSIC, 9));
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 2));
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 2));
	Dispatch(0);
	Dispatch(time_freq());
	Dispatch(2 * time_freq());
	EXPECT_EQ(m_vPlayed, (std::vector<int>{9, 2, 2}));
	EXPECT_TRUE(m_Queue.Empty());
}

TEST_F(SoundQueue, NewSessionClearsPendingSoundsAndThePreviousClock)
{
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 1));
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 2));
	Dispatch(60 * time_freq());
	m_Queue.Clear();
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 3));
	Dispatch(0);
	EXPECT_EQ(m_vPlayed, (std::vector<int>{1, 3}));
}

TEST_F(SoundQueue, LeavingAnAdvancedRecorderClockDoesNotBlockLiveAnnouncements)
{
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 1));
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 2));
	Dispatch(60 * time_freq());
	Dispatch(time_freq());
	EXPECT_EQ(m_vPlayed, (std::vector<int>{1, 2}));
}

TEST_F(SoundQueue, FullQueueKeepsOrderWhenSpaceIsReused)
{
	for(int i = 0; i < 32; ++i)
		ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, i));
	EXPECT_FALSE(m_Queue.Push(CSounds::CHN_GLOBAL, 99));
	Dispatch(0);
	ASSERT_TRUE(m_Queue.Push(CSounds::CHN_GLOBAL, 32));
	for(int i = 1; i <= 32; ++i)
		Dispatch(i * time_freq());
	ASSERT_EQ(m_vPlayed.size(), 33u);
	for(int i = 0; i <= 32; ++i)
		EXPECT_EQ(m_vPlayed[i], i);
	EXPECT_TRUE(m_Queue.Empty());
}
