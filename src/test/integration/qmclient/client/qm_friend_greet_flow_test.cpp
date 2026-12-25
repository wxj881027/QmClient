#include <engine/client/friends.h>
#include <engine/shared/config.h>

#include <game/client/components/qmclient/friend_enter_tracker.h>
#include <game/client/components/qmclient/pending_chat_messages.h>

#include <gtest/gtest.h>

#include <memory>

using namespace std::chrono_literals;

namespace
{
	constexpr auto GREETING = [](std::string_view) { return std::string_view("hi"); };
	class CQmFriendGreetFlow : public testing::Test
	{
	protected:
		int m_PreviousIgnoreClan = g_Config.m_ClFriendsIgnoreClan;
		std::unique_ptr<CFriends> m_pFriends = std::make_unique<CFriends>();
		qm_friend_notify::CEnterTracker m_Tracker;
		qm_friend_notify::CGreetQueue m_Queue;
		qm_friend_notify::CGreetQueue::CClock::time_point m_Now{};

		void SetUp() override
		{
			g_Config.m_ClFriendsIgnoreClan = 0;
			m_pFriends->AddFriend("Alice", "SavedClan");
		}
		void TearDown() override { g_Config.m_ClFriendsIgnoreClan = m_PreviousIgnoreClan; }

		qm_friend_notify::CPresenceMessage Handle(const char *pText, const char *pMain = "Main", const char *pDummy = "Dummy")
		{
			const auto Message = m_Tracker.OnMessage(-1, 0, pText, *m_pFriends, pMain, pDummy);
			if(Message.m_Event == qm_friend_notify::EPresenceEvent::ENTER)
				m_Queue.Add(Message.m_Name, m_Now);
			else if(Message.m_Event == qm_friend_notify::EPresenceEvent::LEAVE)
				m_Queue.Remove(Message.m_Name);
			return Message;
		}
	};
}

TEST_F(CQmFriendGreetFlow, JoinIsReportedImmediatelyAndChatWaitsOneSecond)
{
	const auto Join = Handle("'Alice' 已进入并加入了 game");
	ASSERT_EQ(Join.m_Event, qm_friend_notify::EPresenceEvent::ENTER);
	EXPECT_EQ(Join.m_Name, "Alice");
	EXPECT_FALSE(m_Queue.TrySend(m_Now, GREETING, [](const std::string &) { ADD_FAILURE(); return true; }));
	EXPECT_TRUE(m_Queue.TrySend(m_Now + 1s, GREETING, [](const std::string &Message) {
		EXPECT_EQ(Message, "Alice: hi");
		return true;
	}));
	EXPECT_EQ(Handle("'Alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::NONE);
	EXPECT_FALSE(m_Queue.TrySend(m_Now + 2s, GREETING, [](const std::string &) { ADD_FAILURE(); return true; }));
}

TEST_F(CQmFriendGreetFlow, ExactNicknameMatchesRegardlessOfSavedClanOrGlobalClanSetting)
{
	for(const int IgnoreClan : {0, 1})
	{
		g_Config.m_ClFriendsIgnoreClan = IgnoreClan;
		m_Tracker.Reset();
		EXPECT_EQ(Handle("'alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::NONE);
		EXPECT_EQ(Handle("'Ali' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::NONE);
		EXPECT_EQ(Handle("'Alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::ENTER);
	}
}

TEST_F(CQmFriendGreetFlow, ClanOnlyFriendsAndOwnConnectionsDoNotGreet)
{
	m_pFriends->AddFriend("", "Clan");
	EXPECT_EQ(Handle("'Stranger' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::NONE);
	EXPECT_EQ(Handle("'Alice' entered and joined the game", "Alice", "Dummy").m_Event, qm_friend_notify::EPresenceEvent::NONE);
	EXPECT_EQ(Handle("'Alice' entered and joined the game", "Main", "Alice").m_Event, qm_friend_notify::EPresenceEvent::NONE);
}

TEST_F(CQmFriendGreetFlow, BusyChatRetainsGreetingUntilExistingAdmissionAllowsSend)
{
	Handle("'Alice' entered and joined the game");
	const auto TryChat = [&](int64_t NowMs) {
		return m_Queue.TrySend(m_Now + std::chrono::milliseconds(NowMs), GREETING, [&](const std::string &Message) {
			EXPECT_EQ(Message, "Alice: hi");
			int PendingCount = 0;
			return CPendingChatMessages::Reserve(500, NowMs, 1000, PendingCount) == CPendingChatMessages::EAdmission::SENT;
		});
	};
	EXPECT_FALSE(TryChat(1000));
	EXPECT_TRUE(TryChat(1501));
	EXPECT_FALSE(TryChat(3000));
}

TEST_F(CQmFriendGreetFlow, ReentryStartsANewOneSecondDelay)
{
	Handle("'Alice' entered and joined the game");
	m_Now += 600ms;
	Handle("'Alice' has left the game (Timeout)");
	EXPECT_EQ(Handle("'Alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::ENTER);
	EXPECT_FALSE(m_Queue.TrySend(m_Now + 400ms, GREETING, [](const std::string &) { ADD_FAILURE(); return true; }));
	EXPECT_TRUE(m_Queue.TrySend(m_Now + 1s, GREETING, [](const std::string &Message) { return Message == "Alice: hi"; }));
}

TEST_F(CQmFriendGreetFlow, ResetCancelsOldGreetingAndAcceptsTheNextJoinMessage)
{
	Handle("'Alice' entered and joined the game");
	m_Tracker.Reset();
	m_Queue.Reset();
	EXPECT_FALSE(m_Queue.TrySend(m_Now + 1s, GREETING, [](const std::string &) { ADD_FAILURE(); return true; }));
	EXPECT_EQ(Handle("'Alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::ENTER);
}

TEST_F(CQmFriendGreetFlow, RenamingCancelsOldGreetingAndReleasesTheOldNickname)
{
	for(const char *pText : {"'Alice' changed name to 'Bob'", "'Alice' 改名为 'Bob'"})
	{
		Handle("'Alice' entered and joined the game");
		EXPECT_EQ(Handle(pText).m_Event, qm_friend_notify::EPresenceEvent::LEAVE);
		EXPECT_FALSE(m_Queue.TrySend(m_Now + 1s, GREETING, [](const std::string &) { ADD_FAILURE(); return true; }));
		EXPECT_EQ(Handle("'Alice' entered and joined the game").m_Event, qm_friend_notify::EPresenceEvent::ENTER);
		m_Tracker.Reset();
		m_Queue.Reset();
	}
}
