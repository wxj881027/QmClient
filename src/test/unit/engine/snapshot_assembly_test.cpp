#include <engine/client/snapshot_assembly.h>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <utility>
#include <vector>

namespace
{
	using client_snapshot::CAssembly;
	using TPart = std::array<unsigned char, MAX_SNAPSHOT_PACKSIZE>;
}

TEST(SnapshotAssembly, InterleavedTicksCompleteInArrivalOrderWithoutWaitingForTheNewest)
{
	CAssembly Assembly;
	TPart A{}, B{};
	A.fill(1);
	B.fill(2);
	const unsigned char aLast[] = {7, 8, 9};
	ASSERT_FALSE(Assembly.Push({12, 9, 25, 2, 0, A}));
	ASSERT_FALSE(Assembly.Push({14, 9, 26, 2, 1, aLast}));
	auto First = Assembly.Push({12, 9, 25, 2, 1, aLast});
	ASSERT_TRUE(First);
	ASSERT_EQ(First->size(), A.size() + sizeof(aLast));
	EXPECT_EQ(First->front(), 1);
	EXPECT_EQ(First->back(), 9);
	Assembly.Publish(12);
	auto Second = Assembly.Push({14, 9, 26, 2, 0, B});
	ASSERT_TRUE(Second);
	EXPECT_EQ(Second->front(), 2);
	EXPECT_EQ(Second->back(), 9);
	Assembly.Publish(14);
	EXPECT_FALSE(Assembly.Push({12, 9, 25, 1, 0, A}));
	EXPECT_FALSE(Assembly.Push({14, 9, 26, 1, 0, B}));
}

TEST(SnapshotAssembly, ACompleteNewerSnapshotNeverWaitsForOldFragments)
{
	CAssembly Assembly;
	TPart Part{};
	const unsigned char aData[] = {19, 21};
	ASSERT_FALSE(Assembly.Push({10, -1, 9, 2, 0, Part}));
	auto Single = Assembly.Push({12, -1, 8, 1, 0, aData});
	ASSERT_TRUE(Single);
	EXPECT_EQ(Single->data(), aData);
	Assembly.Publish(12);
	EXPECT_FALSE(Assembly.Push({10, -1, 9, 2, 1, aData}));
	auto Empty = Assembly.Push({13, 12, 0, 1, 0, {}});
	ASSERT_TRUE(Empty);
	EXPECT_TRUE(Empty->empty());
	Assembly.Publish(13);
	Assembly.Publish(10);
	EXPECT_EQ(Assembly.PublishedTick(), 13);
}

TEST(SnapshotAssembly, FailedValidationDoesNotDiscardThePriorAssemblyOrPublishABadTick)
{
	CAssembly Assembly;
	TPart Part{};
	ASSERT_FALSE(Assembly.Push({21, 20, 1, 2, 0, Part}));
	ASSERT_FALSE(Assembly.Push({22, 20, 2, 2, 0, Part}));
	ASSERT_TRUE(Assembly.Push({22, 20, 2, 2, 1, Part}));
	EXPECT_EQ(Assembly.PublishedTick(), -1);
	ASSERT_TRUE(Assembly.Push({21, 20, 1, 2, 1, Part}));
	Assembly.Publish(21);
	ASSERT_FALSE(Assembly.Push({22, 20, 2, 2, 1, Part}));
	ASSERT_TRUE(Assembly.Push({22, 20, 2, 2, 0, Part}));
}

TEST(SnapshotAssembly, DuplicatesConflictingHeadersAndTruncatedNonfinalPartsCannotOverwriteTheFirstPart)
{
	CAssembly Assembly;
	TPart Original{}, Duplicate{};
	Original.fill(31);
	Duplicate.fill(42);
	const unsigned char aEnd[] = {4};
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, Original}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, Duplicate}));
	EXPECT_FALSE(Assembly.Push({18, 14, 6, 2, 1, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 12, 5, 2, 1, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 3, 2, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 1, {}}));
	const auto Result = Assembly.Push({18, 14, 5, 2, 1, aEnd});
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->front(), 31);
	EXPECT_EQ(Result->back(), 4);
}

TEST(SnapshotAssembly, FullWidthMaskAcceptsTheLastSlotAndRejectsOutOfRangeIndices)
{
	CAssembly Assembly;
	TPart Bytes{};
	const int Count = CSnapshot::MAX_PARTS;
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, Count, Bytes}));
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count + 1, Count, Bytes}));
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, -1, Bytes}));
	for(int Index = Count - 1; Index > 0; --Index)
	{
		Bytes.fill((unsigned char)Index);
		EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, Index, Bytes}));
	}
	Bytes.fill(0);
	const auto Result = Assembly.Push({2, 1, 1, Count, 0, Bytes});
	ASSERT_TRUE(Result);
	ASSERT_EQ(Result->size(), Count * Bytes.size());
	for(int Index = 0; Index < Count; ++Index)
		EXPECT_EQ((*Result)[Index * Bytes.size()], Index);
}

TEST(SnapshotAssembly, BoundedWindowEvictsOldestAndMapChangeClearsAllSlots)
{
	CAssembly Assembly;
	TPart Bytes{};
	for(int Tick = 50; Tick <= 50 + CAssembly::WINDOW; ++Tick)
		ASSERT_FALSE(Assembly.Push({Tick, -1, 0, 2, 0, Bytes}));
	EXPECT_FALSE(Assembly.Push({50, -1, 0, 2, 1, Bytes}));
	for(int Tick = 51; Tick <= 50 + CAssembly::WINDOW; ++Tick)
		EXPECT_TRUE(Assembly.Push({Tick, -1, 0, 2, 1, Bytes}));
	Assembly.Publish(54);
	ASSERT_FALSE(Assembly.Push({55, -1, 0, 2, 0, Bytes}));
	Assembly.Reset();
	EXPECT_EQ(Assembly.PublishedTick(), -1);
	EXPECT_FALSE(Assembly.Push({55, -1, 0, 2, 1, Bytes}));
	EXPECT_TRUE(Assembly.Push({1, -1, 0, 1, 0, Bytes}));
}

namespace
{
	using client_snapshot::CStream;
	using EStore = CStream::EStore;

	int EmptyAlternate(CSnapshotBuffer &Output)
	{
		std::memcpy(Output.m_aData, CSnapshot::EmptySnapshot(), sizeof(CSnapshot));
		return sizeof(CSnapshot);
	}

	EStore StoreEmpty(CStream &Stream, int Tick, int DeltaTick)
	{
		return Stream.Store(Tick, DeltaTick, *CSnapshot::EmptySnapshot(), sizeof(CSnapshot), std::nullopt,
				     EmptyAlternate, [Tick] { return Tick * 20; })
			.m_Status;
	}
}

TEST(SnapshotStream, CountWirePartsSeparatelyFromAcceptedSnapshots)
{
	CStream Stream;
	TPart Part{};
	const unsigned char aLast[] = {7, 9};
	EXPECT_FALSE(Stream.Receive({10, -1, 0, 0, 0, Part}));
	EXPECT_FALSE(Stream.Receive({10, -1, 0, 2, 2, Part}));
	EXPECT_EQ(Stream.Stats().m_PartCount, 0u);
	EXPECT_FALSE(Stream.Receive({10, -1, 0, 2, 0, Part}));
	EXPECT_FALSE(Stream.Receive({10, -1, 0, 2, 0, Part}));
	ASSERT_TRUE(Stream.Receive({10, -1, 0, 2, 1, aLast}));
	EXPECT_EQ(Stream.Stats().m_SnapshotCount, 0u);

	int Translations = 0;
	auto Fail = [&](CSnapshotBuffer &) {
		++Translations;
		return -1;
	};
	const auto Now = [] { return 123; };
	const auto &Raw = *CSnapshot::EmptySnapshot();
	EXPECT_EQ(Stream.Store(10, -1, Raw, sizeof(CSnapshot) - 1, 0u, Fail, Now).m_Status, EStore::INVALID);
	const auto BadCrc = Stream.Store(10, -1, Raw, sizeof(CSnapshot), 7u, Fail, Now);
	EXPECT_EQ(BadCrc.m_Status, EStore::CRC_ERROR);
	EXPECT_EQ(BadCrc.m_ActualCrc, 0u);
	EXPECT_EQ(Translations, 0);
	EXPECT_EQ(Stream.Store(10, -1, Raw, sizeof(CSnapshot), 0u, Fail, Now).m_Status, EStore::INVALID_ALT);
	EXPECT_EQ(Translations, 1);
	EXPECT_EQ(Stream.Base(10), nullptr);
	EXPECT_EQ(Stream.PublishedTick(), -1);
	EXPECT_EQ(Stream.LastTime(), 0);
	EXPECT_EQ(Stream.Stats().m_SnapshotCount, 0u);

	ASSERT_EQ(Stream.Store(10, -1, Raw, sizeof(CSnapshot), 0u, EmptyAlternate, Now).m_Status, EStore::OK);
	EXPECT_FALSE(Stream.Receive({10, -1, 0, 2, 1, aLast}));
	EXPECT_EQ(StoreEmpty(Stream, 10, -1), EStore::STALE);
	EXPECT_NE(Stream.Base(10), nullptr);
	EXPECT_EQ(Stream.PublishedTick(), 10);
	EXPECT_EQ(Stream.LastTime(), 123);
	EXPECT_EQ(Stream.Stats().m_SnapshotCount, 1u);
	EXPECT_EQ(Stream.Stats().m_PartCount, 4u);
	EXPECT_EQ(Stream.Stats().m_PayloadBytes, 2 * (Part.size() + sizeof(aLast)));
}

TEST(SnapshotStream, ImpossibleReferencesCannotEvictPendingPartsOrCancelAnAcknowledgement)
{
	CStream Stream;
	ASSERT_EQ(StoreEmpty(Stream, 10, -1), EStore::OK);
	ASSERT_TRUE(Stream.Acknowledge(Stream.Generation(), 10));
	TPart Bytes{};
	ASSERT_FALSE(Stream.Receive({12, 10, 0, 2, 0, Bytes}));
	for(int Tick = 20; Tick < 20 + CAssembly::WINDOW; ++Tick)
	{
		EXPECT_FALSE(Stream.Receive({Tick, Tick, 0, 2, 0, Bytes}));
		EXPECT_FALSE(Stream.Receive({Tick, Tick + 1, 0, 1, 0, {}}));
	}
	EXPECT_EQ(Stream.AckTick(), 10);
	EXPECT_EQ(Stream.PublishedTick(), 10);
	EXPECT_TRUE(Stream.Receive({12, 10, 0, 2, 1, Bytes}));
	EXPECT_EQ(Stream.Stats().m_PartCount, 2u + 2 * CAssembly::WINDOW);
}

TEST(SnapshotStream, ClockOnlyAccountsForKnownQueueTimeAfterTheLastRequiredFragment)
{
	CStream Stream;
	TPart Bytes{};
	ASSERT_FALSE(Stream.Receive({100, -1, 0, 2, 1, Bytes}));
	ASSERT_TRUE(Stream.Receive({100, -1, 0, 2, 0, Bytes}));
	const auto &Raw = *CSnapshot::EmptySnapshot();
	ASSERT_EQ(Stream.Store(100, -1, Raw, sizeof(CSnapshot), 0u, EmptyAlternate, [] { return 1020; }).m_Status, EStore::OK);
	// 本帧缓存时间早于实际出队时刻，不能提前把游戏时钟拨回去。
	const auto SameFrame = Stream.ClockSample(1017, 1000);
	EXPECT_EQ(SameFrame.m_Previous, 1980);
	EXPECT_EQ(SameFrame.m_Current, 2000);
	// 同一数据报的分块晚到下一帧才处理，校时目标只平移本地等待的 7 毫秒。
	const auto Buffered = Stream.ClockSample(1027, 1000);
	EXPECT_EQ(Buffered.m_Previous, 1987);
	EXPECT_EQ(Buffered.m_Current, 2007);
	EXPECT_EQ(Stream.LastTime(), 1020);
	EXPECT_FALSE(Stream.Receive({100, -1, 0, 1, 0, Bytes}));
	EXPECT_FALSE(Stream.Receive({101, 100, 0, 2, 0, Bytes}));
	EXPECT_EQ(Stream.Store(102, 100, Raw, sizeof(CSnapshot), 1u, EmptyAlternate, [] { return 1040; }).m_Status, EStore::CRC_ERROR);
	EXPECT_EQ(Stream.LastTime(), 1020);
	EXPECT_EQ(Stream.ClockSample(1040, 1000).m_Current, 2020);
	Stream.Reset();
	Stream.Reclaim();
	ASSERT_EQ(Stream.Store(2, -1, Raw, sizeof(CSnapshot), 0u, EmptyAlternate, [] { return 2000; }).m_Status, EStore::OK);
	EXPECT_EQ(Stream.ClockSample(2000, 1000).m_Current, 40);
}

TEST(SnapshotStream, ResetDuringTranslationCannotPublishTheOldConnection)
{
	CStream Stream;
	ASSERT_EQ(StoreEmpty(Stream, 30, -1), EStore::OK);
	ASSERT_TRUE(Stream.Acknowledge(Stream.Generation(), 30));
	for(int i = 0; i < 2; ++i)
		ASSERT_EQ(Stream.Store(31, 30, *CSnapshot::EmptySnapshot(), sizeof(CSnapshot), 1u, EmptyAlternate, [] { return 0; }).m_Status, EStore::CRC_ERROR);
	const auto Generation = Stream.Generation();
	const auto *pBorrowed = Stream.Base(30);
	ASSERT_NE(pBorrowed, nullptr);
	const auto Result = Stream.Store(31, 30, *pBorrowed, sizeof(CSnapshot), 0u, [&](CSnapshotBuffer &Output) {
		Stream.Reset();
		EXPECT_EQ(Stream.Base(30), nullptr);
		EXPECT_TRUE(pBorrowed->IsValid(sizeof(CSnapshot)));
		return EmptyAlternate(Output); }, [] { return 1000; });
	EXPECT_EQ(Result.m_Status, EStore::STALE);
	EXPECT_EQ(Stream.Stats().m_SnapshotCount, 0u);
	EXPECT_EQ(Stream.AckTick(), -1);
	EXPECT_EQ(Stream.CrcErrors(), 0);
	EXPECT_FALSE(Stream.HasNext());
	EXPECT_FALSE(Stream.BeginPlayback(1000));
	EXPECT_EQ(StoreEmpty(Stream, 31, -1), EStore::STALE);
	Stream.Reclaim();
	ASSERT_EQ(StoreEmpty(Stream, 31, -1), EStore::OK);
	EXPECT_FALSE(Stream.IsCurrent(Generation, 31));
	EXPECT_TRUE(Stream.IsCurrent(Stream.Generation(), 31));
	EXPECT_FALSE(Stream.Acknowledge(Generation, 31));
	EXPECT_EQ(Stream.AckTick(), -1);
	EXPECT_TRUE(Stream.Acknowledge(Stream.Generation(), 31));
}

TEST(SnapshotStream, PredictionWaitsForTheDummyPlaybackClockBeforeSwitching)
{
	CStream aStreams[NUM_DUMMIES];
	auto &Main = aStreams[IClient::CONN_MAIN];
	auto &Dummy = aStreams[IClient::CONN_DUMMY];
	const auto Selected = [&] { return client_snapshot::PredictionConnection(aStreams, IClient::CONN_DUMMY); };
	EXPECT_EQ(Selected(), IClient::CONN_MAIN);
	ASSERT_EQ(StoreEmpty(Main, 300, -1), EStore::OK);
	ASSERT_EQ(StoreEmpty(Main, 302, 300), EStore::OK);
	ASSERT_TRUE(Main.BeginPlayback(1000));

	ASSERT_EQ(StoreEmpty(Dummy, 303, -1), EStore::OK);
	EXPECT_EQ(Selected(), IClient::CONN_MAIN);
	ASSERT_EQ(StoreEmpty(Dummy, 305, 303), EStore::OK);
	EXPECT_EQ(Selected(), IClient::CONN_MAIN);
	ASSERT_TRUE(Dummy.BeginPlayback(1000));
	EXPECT_EQ(Selected(), IClient::CONN_DUMMY);
	EXPECT_EQ(client_snapshot::PredictionConnection(aStreams, IClient::CONN_MAIN), IClient::CONN_MAIN);
	Dummy.Reset();
	EXPECT_EQ(Selected(), IClient::CONN_MAIN);
	EXPECT_EQ(Main.Current()->m_Tick, 302);
}

TEST(SnapshotStream, ResetMainNeverSelectsTheOtherConnectionOnItsOwn)
{
	CStream aStreams[NUM_DUMMIES];
	for(auto &Stream : aStreams)
	{
		ASSERT_EQ(StoreEmpty(Stream, 100, -1), EStore::OK);
		ASSERT_EQ(StoreEmpty(Stream, 102, 100), EStore::OK);
		ASSERT_TRUE(Stream.BeginPlayback(1000));
	}
	aStreams[IClient::CONN_MAIN].Reset();
	EXPECT_EQ(client_snapshot::PredictionConnection(aStreams, IClient::CONN_MAIN), IClient::CONN_MAIN);
	EXPECT_EQ(client_snapshot::PredictionConnection(aStreams, IClient::CONN_DUMMY), IClient::CONN_DUMMY);
}

TEST(SnapshotStream, EachConnectionAdvancesInOrderOnlyAfterItsCurrentTick)
{
	CStream Main;
	CStream Dummy;
	for(CStream *pStream : {&Main, &Dummy})
	{
		ASSERT_EQ(StoreEmpty(*pStream, 10, -1), EStore::OK);
		ASSERT_EQ(StoreEmpty(*pStream, 12, 10), EStore::OK);
		ASSERT_TRUE(pStream->BeginPlayback(1000));
		ASSERT_EQ(StoreEmpty(*pStream, 17, 12), EStore::OK);
		ASSERT_EQ(StoreEmpty(*pStream, 20, 17), EStore::OK);
	}
	EXPECT_EQ(Main.PreviousStart(), 200);
	EXPECT_EQ(Main.CurrentStart(), 240);
	EXPECT_FALSE(Main.Advance(240, 1000));
	ASSERT_TRUE(Main.Advance(241, 1000));
	EXPECT_EQ(Main.Previous()->m_Tick, 12);
	EXPECT_EQ(Main.Current()->m_Tick, 17);
	EXPECT_EQ(Main.PreviousStart(), 240);
	EXPECT_EQ(Main.CurrentStart(), 340);
	EXPECT_EQ(Main.Stats().m_LastTickGap, 3);
	EXPECT_EQ(Dummy.Current()->m_Tick, 12);
	Dummy.Reset();
	Dummy.Reclaim();
	EXPECT_FALSE(Dummy.Advance(999, 1000));
	EXPECT_TRUE(Main.Advance(999, 1000));
	EXPECT_EQ(Main.Current()->m_Tick, 20);
	EXPECT_FALSE(Main.HasNext());
	EXPECT_FALSE(Main.Advance(999, 1000));
}

TEST(SnapshotStream, InterleavedFuturePartsRetainOnlyTheBaseTheyStillNeed)
{
	CStream Stream;
	ASSERT_EQ(StoreEmpty(Stream, 10, -1), EStore::OK);
	ASSERT_EQ(StoreEmpty(Stream, 12, 10), EStore::OK);
	ASSERT_TRUE(Stream.BeginPlayback(1000));
	TPart Bytes{};
	EXPECT_FALSE(Stream.Receive({20, 10, 0, 2, 0, Bytes}));
	for(int Tick : {14, 16, 18})
	{
		ASSERT_EQ(StoreEmpty(Stream, Tick, Tick - 2), EStore::OK);
		ASSERT_TRUE(Stream.Advance(999, 1000));
	}
	EXPECT_EQ(Stream.Base(12), nullptr);
	ASSERT_TRUE(Stream.Receive({20, 10, 0, 2, 1, Bytes}));
	ASSERT_NE(Stream.Base(10), nullptr);
	ASSERT_EQ(StoreEmpty(Stream, 20, 10), EStore::OK);
	ASSERT_TRUE(Stream.Advance(999, 1000));
	ASSERT_EQ(StoreEmpty(Stream, 22, 20), EStore::OK);
	EXPECT_EQ(Stream.Base(10), nullptr);
	EXPECT_NE(Stream.Base(18), nullptr);
	EXPECT_NE(Stream.Base(20), nullptr);
}

TEST(SnapshotStream, RepeatedFullOrOldBaseUpdatesReleaseUnrelatedHistory)
{
	for(const int Base : {-1, 1})
	{
		CStream Stream;
		ASSERT_EQ(StoreEmpty(Stream, 1, -1), EStore::OK);
		ASSERT_EQ(StoreEmpty(Stream, 2, Base), EStore::OK);
		ASSERT_TRUE(Stream.BeginPlayback(1000));
		const int Last = 3 * SERVER_TICK_SPEED + 20;
		for(int Tick = 3; Tick <= Last; ++Tick)
		{
			ASSERT_EQ(StoreEmpty(Stream, Tick, Base), EStore::OK);
			ASSERT_TRUE(Stream.Advance(100000, 1000));
		}
		EXPECT_EQ(Stream.Base(1) != nullptr, Base == 1);
		EXPECT_EQ(Stream.Base(19), nullptr);
		EXPECT_NE(Stream.Base(20), nullptr);
		ASSERT_EQ(StoreEmpty(Stream, Last + 1, Last), EStore::OK);
		EXPECT_EQ(Stream.Base(1), nullptr);
		EXPECT_NE(Stream.Base(Last - 1), nullptr);
		EXPECT_NE(Stream.Base(Last), nullptr);
	}
}

TEST(SnapshotStream, DecodeHandlesSingleAndMultiplePartsAroundAnInvalidPacket)
{
	CStream Stream;
	CSnapshotDelta Delta;
	CSnapshotBuffer Raw;
	for(const int Count : {1, 1100, 7000, 1000, 2})
	{
		std::vector<int> vWords(6 + Count);
		vWords[1] = 1;
		vWords[3] = 3;
		vWords[4] = 17;
		vWords[5] = Count;
		vWords.back() = Count;
		std::vector<unsigned char> vCompressed(vWords.size() * CVariableInt::MAX_BYTES_PACKED);
		const auto Size = CVariableInt::Compress(vWords.data(), static_cast<int>(vWords.size() * sizeof(int)), vCompressed.data(), static_cast<int>(vCompressed.size()));
		ASSERT_GT(Size, 0);
		vCompressed.resize(Size);

		const auto Decoded = Stream.Decode(Delta, -1, vCompressed, Raw);
		ASSERT_GT(Decoded.m_Size, 0);
		ASSERT_TRUE(Raw.AsSnapshot()->IsValid(Decoded.m_Size));
		ASSERT_EQ(Raw.AsSnapshot()->NumItems(), 1);
		ASSERT_EQ(Raw.AsSnapshot()->GetItemSize(0), Count * static_cast<int>(sizeof(int)));
		EXPECT_EQ(Raw.AsSnapshot()->GetItem(0)->Data()[Count - 1], Count);
		vCompressed.back() = 0x80;
		EXPECT_LT(Stream.Decode(Delta, -1, vCompressed, Raw).m_Size, 0);
	}
}

TEST(SnapshotStream, OversizedExpandedDeltaLeavesThePreviousBaseUsable)
{
	CStream Stream;
	CSnapshotDelta Delta;
	CSnapshotBuffer Raw;
	ASSERT_EQ(StoreEmpty(Stream, 10, -1), EStore::OK);
	const std::vector<unsigned char> vCompressed(sizeof(CSnapshotDeltaBuffer) / sizeof(int) + 1, 0);
	EXPECT_LT(Stream.Decode(Delta, 10, vCompressed, Raw).m_DeltaSize, 0);
	EXPECT_EQ(Stream.PublishedTick(), 10);
	EXPECT_EQ(Stream.Decode(Delta, 10, {}, Raw).m_Size, sizeof(CSnapshot));
}

TEST(SnapshotStream, MissingBaseRequestsResyncWithoutDiscardingOtherValidSnapshots)
{
	CStream Stream;
	CSnapshotDelta Delta;
	CSnapshotBuffer Raw;
	ASSERT_EQ(StoreEmpty(Stream, 9, -1), EStore::OK);
	ASSERT_TRUE(Stream.Acknowledge(Stream.Generation(), 9));
	const auto Missing = Stream.Decode(Delta, 10, {}, Raw);
	EXPECT_TRUE(Missing.m_MissingBase);
	EXPECT_EQ(Stream.AckTick(), -1);
	EXPECT_EQ(Stream.PublishedTick(), 9);
	const auto Recovered = Stream.Decode(Delta, 9, {}, Raw);
	EXPECT_FALSE(Recovered.m_MissingBase);
	EXPECT_EQ(Recovered.m_Size, sizeof(CSnapshot));
	EXPECT_TRUE(Raw.AsSnapshot()->IsValid(Recovered.m_Size));
}

TEST(SnapshotStream, CrcRecoveryUsesTheOriginalThresholdAndSuccessfulPacketDecay)
{
	CStream Stream;
	ASSERT_EQ(StoreEmpty(Stream, 9, -1), EStore::OK);
	ASSERT_TRUE(Stream.Acknowledge(Stream.Generation(), 9));
	const auto Corrupt = [&](int Tick) {
		return Stream.Store(Tick, 9, *CSnapshot::EmptySnapshot(), sizeof(CSnapshot), 1u, EmptyAlternate, [] { return 1000; });
	};
	for(int i = 0; i < 10; ++i)
	{
		const auto Result = Corrupt(10);
		ASSERT_EQ(Result.m_Status, EStore::CRC_ERROR);
		EXPECT_FALSE(Result.m_Resync);
	}
	ASSERT_EQ(StoreEmpty(Stream, 10, 9), EStore::OK);
	EXPECT_FALSE(Corrupt(11).m_Resync);
	EXPECT_EQ(Stream.AckTick(), 9);
	EXPECT_TRUE(Corrupt(11).m_Resync);
	EXPECT_EQ(Stream.AckTick(), -1);
	EXPECT_EQ(Stream.CrcErrors(), 0);
	EXPECT_EQ(Stream.PublishedTick(), 10);
	EXPECT_EQ(Stream.Stats().m_SnapshotCount, 2u);
}

TEST(SnapshotStream, DemoViewsRotateWithoutOwningOrResettingTheBorrowedSlots)
{
	CSnapshotStorage::CHolder aHolders[IClient::NUM_SNAPSHOT_TYPES]{};
	aHolders[IClient::SNAP_CURRENT].m_Tick = 92;
	aHolders[IClient::SNAP_PREV].m_Tick = 91;
	CStream Stream;
	Stream.BindDemo(aHolders);
	EXPECT_EQ(Stream.Current(), &aHolders[IClient::SNAP_CURRENT]);
	EXPECT_EQ(Stream.Previous(), &aHolders[IClient::SNAP_PREV]);
	const uint64_t Generation = Stream.Generation();
	auto *pNext = Stream.NextDemo(Generation);
	ASSERT_NE(pNext, nullptr);
	pNext->m_Tick = 93;
	EXPECT_EQ(Stream.Current()->m_Tick, 93);
	EXPECT_EQ(Stream.Previous()->m_Tick, 92);
	Stream.Reset();
	Stream.Reclaim();
	EXPECT_EQ(Stream.Current(), nullptr);
	EXPECT_EQ(Stream.NextDemo(Generation), nullptr);
	Stream.BindDemo(aHolders);
	EXPECT_EQ(Stream.NextDemo(Generation), nullptr);
	EXPECT_EQ(aHolders[IClient::SNAP_PREV].m_Tick, 93);
}

TEST(SnapshotStream, ReusingDemoBuffersCannotLeakAnEarlierItemsIndexIntoAnotherView)
{
	constexpr int Type = 1;
	CSnapshotStorage::CHolder aHolders[IClient::NUM_SNAPSHOT_TYPES]{};
	CSnapshotBuffer aBuffers[IClient::NUM_SNAPSHOT_TYPES];
	for(int i = 0; i < IClient::NUM_SNAPSHOT_TYPES; ++i)
		aHolders[i].m_pAltSnap = aBuffers[i].AsSnapshot();
	auto Fill = [](CSnapshotBuffer &Buffer, int Start) {
		CSnapshotBuilder Builder;
		Builder.Init();
		for(int Id = Start; Id < Start + 16; ++Id)
		{
			if(!Builder.NewItem(Type, Id, &Id, sizeof(Id)))
				return false;
		}
		return Builder.Finish(&Buffer) > 0;
	};
	auto Check = [](const CStream &Stream, int Current, int Previous) {
		for(const auto &[pHolder, Start] : {std::pair{Stream.Current(), Current}, std::pair{Stream.Previous(), Previous}})
		{
			const auto &Snapshot = *pHolder->m_pAltSnap;
			for(int i : {Start, Start + 15, Start - 1, Start + 16})
				EXPECT_EQ(Stream.Lookup().Find(Snapshot, Type, i), Snapshot.FindItem(Type, i));
		}
	};
	CStream Stream;
	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_PREV], 0));
	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_CURRENT], 16));
	Stream.BindDemo(aHolders);
	Check(Stream, 16, 0);
	const auto Generation = Stream.Generation();
	ASSERT_EQ(Stream.NextDemo(Generation), &aHolders[IClient::SNAP_PREV]);
	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_PREV], 32));
	Check(Stream, 32, 16);
	ASSERT_EQ(Stream.NextDemo(Generation), &aHolders[IClient::SNAP_CURRENT]);
	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_CURRENT], 48));
	Check(Stream, 48, 32);

	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_PREV], 64));
	ASSERT_TRUE(Fill(aBuffers[IClient::SNAP_CURRENT], 80));
	Stream.BindDemo(aHolders);
	EXPECT_EQ(Stream.NextDemo(Generation), nullptr);
	Check(Stream, 80, 64);
}
