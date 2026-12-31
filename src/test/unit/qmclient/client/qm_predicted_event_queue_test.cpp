#include <game/client/prediction/gameworld.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

namespace
{
	CGameWorld::CPredictedEvent MakeEvent(int Id, int Tick, bool Handled = false)
	{
		CGameWorld::CPredictedEvent Event(NETEVENTTYPE_SOUNDWORLD, vec2(64.0f, 128.0f), Id, Tick, 0);
		Event.m_Handled = Handled;
		return Event;
	}
}

TEST(QmPredictedEventQueue, SnapshotPruningRemovesExpiredHandledHistoryWithoutPrediction)
{
	auto Confirmed = MakeEvent(1, 100, true);
	Confirmed.m_ServerConfirmed = true;
	CPredictedEventQueue Events = {
		Confirmed,
		MakeEvent(2, 100, true),
		MakeEvent(3, 100),
		MakeEvent(4, 1000, true),
		MakeEvent(5, 1001, true)};

	Events.Prune(1000, SERVER_TICK_SPEED);

	ASSERT_EQ(Events.Entries().size(), 3u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 3);
	EXPECT_FALSE(Events.Entries()[0].m_Handled);
	EXPECT_EQ(Events.Entries()[1].m_Id, 4);
	EXPECT_EQ(Events.Entries()[2].m_Id, 5);
}

TEST(QmPredictedEventQueue, SnapshotPruningRetainsTheThreeSecondBoundary)
{
	const int Tick = 1000;
	const int BoundaryTick = Tick - 3 * SERVER_TICK_SPEED;
	CPredictedEventQueue Events = {
		MakeEvent(1, BoundaryTick - 1, true),
		MakeEvent(2, BoundaryTick, true),
		MakeEvent(3, BoundaryTick + 1, true)};

	Events.Prune(Tick, SERVER_TICK_SPEED);

	ASSERT_EQ(Events.Entries().size(), 2u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 2);
	EXPECT_EQ(Events.Entries()[1].m_Id, 3);

	Events.Prune(Tick, SERVER_TICK_SPEED);
	ASSERT_EQ(Events.Entries().size(), 2u);

	Events.Prune(Tick + 1, SERVER_TICK_SPEED);
	ASSERT_EQ(Events.Entries().size(), 1u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 3);
}

TEST(QmPredictedEventQueue, RepeatedSnapshotsKeepConfirmedHistoryBoundedWithoutPrediction)
{
	CPredictedEventQueue Events;
	for(int Tick = 1; Tick <= 60 * SERVER_TICK_SPEED; ++Tick)
	{
		Events.Prune(Tick, SERVER_TICK_SPEED);
		auto Event = MakeEvent(Tick, Tick, true);
		Event.m_ServerConfirmed = true;
		Events.Append(Event);
		ASSERT_LE(Events.Entries().size(), static_cast<size_t>(3 * SERVER_TICK_SPEED + 1));
	}

	ASSERT_EQ(Events.Entries().size(), static_cast<size_t>(3 * SERVER_TICK_SPEED + 1));
	EXPECT_EQ(Events.Entries().front().m_Tick, 57 * SERVER_TICK_SPEED);
	EXPECT_EQ(Events.Entries().back().m_Tick, 60 * SERVER_TICK_SPEED);
}

TEST(QmPredictedEventQueue, ProcessingPlaysDueEventsOnceInQueueOrder)
{
	CPredictedEventQueue Events = {
		MakeEvent(1, 99),
		MakeEvent(2, 100, true),
		MakeEvent(3, 101),
		MakeEvent(4, 100)};
	std::vector<int> vPlayed;
	auto Play = [&vPlayed](const CGameWorld::CPredictedEvent &Event) {
		vPlayed.push_back(Event.m_Id);
		return true;
	};

	Events.Process(100, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(vPlayed, (std::vector<int>{1, 4}));
	ASSERT_EQ(Events.Entries().size(), 4u);
	EXPECT_TRUE(Events.Entries()[0].m_Handled);
	EXPECT_FALSE(Events.Entries()[2].m_Handled);
	EXPECT_TRUE(Events.Entries()[3].m_Handled);

	Events.Process(100, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(vPlayed, (std::vector<int>{1, 4}));

	Events.Process(101, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(vPlayed, (std::vector<int>{1, 4, 3}));
}

TEST(QmPredictedEventQueue, ProcessingKeepsNewlyHandledOldEventsUntilTheNextPass)
{
	CPredictedEventQueue Events = {MakeEvent(1, 1)};
	int Played = 0;
	auto Play = [&Played](const CGameWorld::CPredictedEvent &) {
		++Played;
		return true;
	};

	Events.Process(1000, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, 1);
	ASSERT_EQ(Events.Entries().size(), 1u);
	EXPECT_TRUE(Events.Entries().front().m_Handled);

	Events.Process(1000, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, 1);
	EXPECT_TRUE(Events.Entries().empty());
}

TEST(QmPredictedEventQueue, ProcessingDiscardsRejectedEventsAndKeepsSurvivorsInOrder)
{
	CPredictedEventQueue Events = {
		MakeEvent(1, 100),
		MakeEvent(2, 101),
		MakeEvent(3, 100),
		MakeEvent(4, 100, true),
		MakeEvent(5, 100)};
	std::vector<int> vVisited;

	Events.Process(100, SERVER_TICK_SPEED, [&vVisited](const CGameWorld::CPredictedEvent &Event) {
		vVisited.push_back(Event.m_Id);
		return Event.m_Id == 3;
	});

	EXPECT_EQ(vVisited, (std::vector<int>{1, 3, 5}));
	ASSERT_EQ(Events.Entries().size(), 3u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 2);
	EXPECT_FALSE(Events.Entries()[0].m_Handled);
	EXPECT_EQ(Events.Entries()[1].m_Id, 3);
	EXPECT_TRUE(Events.Entries()[1].m_Handled);
	EXPECT_EQ(Events.Entries()[2].m_Id, 4);
}

TEST(QmPredictedEventQueue, ProcessingCompactsLargeExpiredBacklogsWithoutReplayingHistory)
{
	CPredictedEventQueue Events;
	for(int Id = 0; Id < 100000; ++Id)
		Events.Append(MakeEvent(Id, 1, true));
	Events.Append(MakeEvent(100000, 1000, true));
	Events.Append(MakeEvent(100001, 1000));
	Events.Append(MakeEvent(100002, 1001));
	std::vector<int> vPlayed;

	Events.Process(1000, SERVER_TICK_SPEED, [&vPlayed](const CGameWorld::CPredictedEvent &Event) {
		vPlayed.push_back(Event.m_Id);
		return true;
	});

	EXPECT_EQ(vPlayed, (std::vector<int>{100001}));
	ASSERT_EQ(Events.Entries().size(), 3u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 100000);
	EXPECT_EQ(Events.Entries()[1].m_Id, 100001);
	EXPECT_TRUE(Events.Entries()[1].m_Handled);
	EXPECT_EQ(Events.Entries()[2].m_Id, 100002);
	EXPECT_FALSE(Events.Entries()[2].m_Handled);
}

TEST(QmPredictedEventQueue, EmptyAndExpiredQueuesAcceptNewEvents)
{
	CPredictedEventQueue Events;
	int Played = 0;
	auto Play = [&Played](const CGameWorld::CPredictedEvent &) {
		++Played;
		return true;
	};

	Events.Prune(1000, SERVER_TICK_SPEED);
	Events.Process(1000, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, 0);

	Events.Append(MakeEvent(1, 1, true));
	Events.Prune(1000, SERVER_TICK_SPEED);
	EXPECT_TRUE(Events.Entries().empty());

	Events.Append(MakeEvent(2, 1001));
	Events.Process(1001, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, 1);
	ASSERT_EQ(Events.Entries().size(), 1u);
	EXPECT_TRUE(Events.Entries().front().m_Handled);
}

TEST(QmPredictedEventQueue, SnapshotPruningDiscardsInvalidFutureEventsWithoutTouchingValidFutureEvent)
{
	auto Invalid = MakeEvent(1, 1001);
	Invalid.m_Pos.x = std::numeric_limits<float>::infinity();
	auto HandledInvalid = Invalid;
	HandledInvalid.m_Handled = true;
	CPredictedEventQueue Events{Invalid, MakeEvent(2, 1001), HandledInvalid};
	Events.Prune(1000, SERVER_TICK_SPEED);
	ASSERT_EQ(Events.Entries().size(), 1u);
	EXPECT_EQ(Events.Entries()[0].m_Id, 2);
	EXPECT_FALSE(Events.Entries()[0].m_Handled);
	EXPECT_EQ(Events.Entries()[0].m_Tick, 1001);
}

TEST(QmPredictedEventQueue, InvalidDueEventsDoNotReachCallbackOrDisturbValidPlaybackOrder)
{
	auto Invalid = MakeEvent(2, 100);
	Invalid.m_Pos.y = std::numeric_limits<float>::quiet_NaN();
	CPredictedEventQueue Events{MakeEvent(1, 100), Invalid, MakeEvent(3, 100)};
	std::vector<int> Played;
	auto Play = [&Played](const CGameWorld::CPredictedEvent &Event) { Played.push_back(Event.m_Id); return true; };
	Events.Process(100, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, (std::vector<int>{1, 3}));
	ASSERT_EQ(Events.Entries().size(), 2u);
	Events.Append(MakeEvent(4, 101));
	Events.Process(101, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(Played, (std::vector<int>{1, 3, 4}));
}

TEST(QmPredictedEventQueue, OutOfOrderArrivalAndRollbackKeepEarliestDeadlineAndOrder)
{
	CPredictedEventQueue Events;
	for(int Tick = 300; Tick < 400; ++Tick)
		Events.Append(MakeEvent(Tick, Tick, true));
	Events.Append(MakeEvent(10, 415));
	Events.Append(MakeEvent(11, 409));
	Events.Append(MakeEvent(12, 406));
	ASSERT_FALSE(Events.HasDue(405));
	ASSERT_TRUE(Events.HasDue(406));
	std::vector<int> vPlayed;
	const auto Play = [&](const CPredictedEvent &Event) {
		vPlayed.push_back(Event.m_Id);
		return Event.m_Id != 11;
	};
	Events.Process(409, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(vPlayed, (std::vector<int>{11, 12}));
	ASSERT_FALSE(Events.HasDue(409));
	ASSERT_FALSE(Events.CanResume(409, SERVER_TICK_SPEED));
	Events.Process(415, SERVER_TICK_SPEED, Play);
	EXPECT_TRUE(Events.CanResume(415, SERVER_TICK_SPEED));
	Events.Process(412, SERVER_TICK_SPEED, Play);
	EXPECT_EQ(vPlayed, (std::vector<int>{11, 12, 10}));
	EXPECT_TRUE(Events.CanResume(450, SERVER_TICK_SPEED));
	EXPECT_FALSE(Events.CanResume(451, SERVER_TICK_SPEED));
	Events.Prune(451, SERVER_TICK_SPEED);
	EXPECT_EQ(Events.Entries().front().m_Tick, 301);
}

TEST(QmPredictedEventQueue, PracticeShiftRejectsOverflowWithoutMovingTheFirstDeadline)
{
	CPredictedEventQueue Events{MakeEvent(0, 104), MakeEvent(1, std::numeric_limits<int>::max())};
	EXPECT_FALSE(Events.ShiftTicks(1, QmTickShift::EMode::CHECK));
	EXPECT_FALSE(Events.ShiftTicks(1, QmTickShift::EMode::COMMIT));
	EXPECT_EQ(Events.Entries().front().m_Tick, 104);
	EXPECT_FALSE(Events.HasDue(103));
	EXPECT_TRUE(Events.HasDue(104));
	ASSERT_TRUE(Events.ShiftTicks(-2, QmTickShift::EMode::COMMIT));
	EXPECT_TRUE(Events.HasDue(102));
	Events.DropThrough(102);
	EXPECT_FALSE(Events.HasDue(104));
	CPredictedEventQueue Other{MakeEvent(2, 80, true)};
	Events.Swap(Other);
	EXPECT_FALSE(Events.HasDue(std::numeric_limits<int>::max()));
	EXPECT_TRUE(Other.HasDue(std::numeric_limits<int>::max() - 2));
}
