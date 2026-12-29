#include <base/borrowed_allocator.h>

#include <game/client/components/qmclient/skin_usage_tracking.h>

#include <gtest/gtest.h>

#include <iterator>
#include <list>
#include <new>
#include <string>

namespace
{
	class CTrackingMemory : public IAllocationResource
	{
		void *Allocate(size_t Bytes, size_t Alignment) override
		{
			if(m_Fail)
				throw std::bad_alloc();
			++m_Allocations;
			return IAllocationResource::AllocateDefault(Bytes, Alignment);
		}
		void Deallocate(void *pData, size_t Bytes, size_t Alignment) noexcept override
		{
			++m_Deallocations;
			IAllocationResource::DeallocateDefault(pData, Bytes, Alignment);
		}

	public:
		bool m_Fail = false;
		int m_Allocations = 0, m_Deallocations = 0;
	};
	using TList = std::list<std::string, CBorrowedAllocator<std::string>>;
}

TEST(SkinUsageTracking, ExistingEntryMovesToFrontWithoutAllocationOrInvalidatingReferences)
{
	CTrackingMemory Memory;
	TList Usage(&Memory), Background(&Memory);
	Usage.emplace_back("other");
	Usage.emplace_back("skin");
	std::optional<TList::iterator> Entry = std::prev(Usage.end()), BackgroundEntry;
	const auto *pName = &*Entry.value();
	const int Allocations = Memory.m_Allocations, Deallocations = Memory.m_Deallocations;
	Memory.m_Fail = true;
	QmTouchSkinUsageEntry(Usage, Entry, Background, BackgroundEntry, "skin");
	EXPECT_EQ(Usage.front(), "skin");
	EXPECT_EQ(Usage.back(), "other");
	EXPECT_EQ(&*Entry.value(), pName);
	EXPECT_EQ(Memory.m_Allocations, Allocations);
	EXPECT_EQ(Memory.m_Deallocations, Deallocations);
}

TEST(SkinUsageTracking, RepeatedTouchOfFrontEntryKeepsOneStableNode)
{
	CTrackingMemory Memory;
	TList Usage(&Memory), Background(&Memory);
	Usage.emplace_back("skin");
	std::optional<TList::iterator> Entry = Usage.begin(), BackgroundEntry;
	const auto *pName = &*Entry.value();
	const int Allocations = Memory.m_Allocations, Deallocations = Memory.m_Deallocations;
	Memory.m_Fail = true;
	for(int Attempt = 0; Attempt < 3; ++Attempt)
		QmTouchSkinUsageEntry(Usage, Entry, Background, BackgroundEntry, "skin");
	ASSERT_EQ(Usage.size(), 1u);
	EXPECT_EQ(&Usage.front(), pName);
	EXPECT_EQ(Memory.m_Allocations, Allocations);
	EXPECT_EQ(Memory.m_Deallocations, Deallocations);
}

TEST(SkinUsageTracking, FailedPromotionPreservesBackgroundNodeAndOtherUsageEntries)
{
	CTrackingMemory Memory;
	TList Usage(&Memory), Background(&Memory);
	Usage.emplace_back("other");
	Background.emplace_back("skin");
	std::optional<TList::iterator> Entry, BackgroundEntry = Background.begin();
	const auto *pBackgroundName = &*BackgroundEntry.value();
	Memory.m_Fail = true;
	EXPECT_THROW(QmTouchSkinUsageEntry(Usage, Entry, Background, BackgroundEntry, "skin"), std::bad_alloc);
	EXPECT_FALSE(Entry.has_value());
	ASSERT_TRUE(BackgroundEntry.has_value());
	EXPECT_EQ(&*BackgroundEntry.value(), pBackgroundName);
	ASSERT_EQ(Background.size(), 1u);
	EXPECT_EQ(Background.front(), "skin");
	ASSERT_EQ(Usage.size(), 1u);
	EXPECT_EQ(Usage.front(), "other");
}

TEST(SkinUsageTracking, PromotionAfterFailurePublishesUsageThenRemovesBackgroundIdentity)
{
	CTrackingMemory Memory;
	TList Usage(&Memory), Background(&Memory);
	Background.emplace_back("skin");
	std::optional<TList::iterator> Entry, BackgroundEntry = Background.begin();
	Memory.m_Fail = true;
	EXPECT_THROW(QmTouchSkinUsageEntry(Usage, Entry, Background, BackgroundEntry, "skin"), std::bad_alloc);
	Memory.m_Fail = false;
	QmTouchSkinUsageEntry(Usage, Entry, Background, BackgroundEntry, "skin");
	ASSERT_TRUE(Entry.has_value());
	EXPECT_EQ(Entry.value(), Usage.begin());
	ASSERT_EQ(Usage.size(), 1u);
	EXPECT_EQ(Usage.front(), "skin");
	EXPECT_TRUE(Background.empty());
	EXPECT_FALSE(BackgroundEntry.has_value());
}

namespace
{
	struct SUpload
	{
		int m_Id;
		CQmSkinUploads<SUpload>::SEntry m_Upload{};
		bool m_Ready = true;
	};
}

TEST(SkinUsageTracking, CurrentViewportWinsTheUploadSlotAndPriorityChangesWaitForTheNextSnapshot)
{
	SUpload Older{1}, Visible{2}, Later{3}, OtherVisible{4}, Background{5};
	CQmSkinUploads<SUpload> Queue;
	for(auto *pItem : {&OtherVisible, &Later, &Visible, &Older, &Background})
	{
		Queue.Add(pItem);
		Queue.Touch(pItem, pItem != &Background);
	}
	std::vector<int> Visits;
	const auto Ready = [](SUpload *pItem) { return pItem->m_Ready; };
	const auto First = [&](SUpload *pItem) { return pItem == &Visible || pItem == &OtherVisible; };
	const auto Stop = [&](SUpload *pItem, bool) {
		Visits.push_back(pItem->m_Id);
		return false;
	};
	Queue.Signal().Post();
	ASSERT_TRUE(Queue.Pending());
	EXPECT_FALSE(Queue.Visit(Ready, First, Stop, [] { return false; }));
	EXPECT_EQ(Visits, (std::vector<int>{2}));
	Visits.clear();
	const auto Visit = [&](SUpload *pItem, bool) {
		Visits.push_back(pItem->m_Id);
		if(pItem == &Visible)
			Queue.ClearOrder(&OtherVisible);
		Queue.Remove(pItem);
		return true;
	};
	ASSERT_TRUE(Queue.Pending());
	EXPECT_TRUE(Queue.Visit(Ready, First, Visit, [] { return false; }));
	EXPECT_EQ(Visits, (std::vector<int>{2, 4, 1, 3, 5}));
	EXPECT_FALSE(Queue.Pending());
}

TEST(SkinUsageTracking, LateDecodeAfterCancellationCannotPublishAReplacementAndUntrackedSkinsStillLoad)
{
	SUpload Cancelled{1}, Replacement{2}, Untracked{3};
	CQmSkinUploads<SUpload> Queue;
	Queue.Add(&Cancelled);
	const auto Late = Queue.Signal();
	Queue.Remove(&Cancelled);
	Replacement.m_Ready = false;
	Queue.Touch(&Replacement, true);
	Queue.Add(&Replacement);
	EXPECT_FALSE(Queue.Pending());
	Late.Post();
	ASSERT_TRUE(Queue.Pending());
	std::vector<int> Visits;
	const auto Ready = [](SUpload *pItem) { return pItem->m_Ready; };
	const auto First = [](SUpload *) { return false; };
	const auto Visit = [&](SUpload *pItem, bool) {
		Visits.push_back(pItem->m_Id);
		Queue.Remove(pItem);
		return true;
	};
	EXPECT_TRUE(Queue.Visit(Ready, First, Visit, [] { return false; }));
	EXPECT_TRUE(Visits.empty());
	EXPECT_FALSE(Queue.Pending());
	Queue.Add(&Untracked);
	Queue.Signal().Post();
	Replacement.m_Ready = true;
	Queue.Signal().Post();
	ASSERT_TRUE(Queue.Pending());
	EXPECT_TRUE(Queue.Visit(Ready, First, Visit, [] { return false; }));
	EXPECT_EQ(Visits, (std::vector<int>{2, 3}));
	EXPECT_FALSE(Queue.Pending());
}

TEST(SkinUsageTracking, ActiveNamesMatchTheSamePlayersBeforeAndAfterBatchIndexing)
{
	struct SPlayer
	{
		bool m_Active;
		const char *m_aSkinName;
	};
	SPlayer aPlayers[16]{};
	for(auto &Player : aPlayers)
		Player = {true, "default"};
	aPlayers[1] = {true, "kitty"};
	aPlayers[5] = {false, "redstripe"};
	aPlayers[12] = {true, ""};
	aPlayers[15] = {true, "zebra"};

	CQmActiveSkinNames<16> Batch;
	EXPECT_FALSE(Batch.Contains(aPlayers, nullptr));
	EXPECT_TRUE(Batch.Contains(aPlayers, "Kitty"));
	EXPECT_TRUE(Batch.Contains(aPlayers, "KITTY"));
	EXPECT_TRUE(Batch.Contains(aPlayers, "ZeBrA"));
	EXPECT_TRUE(Batch.Contains(aPlayers, "default"));
	EXPECT_FALSE(Batch.Contains(aPlayers, "redstripe"));
	EXPECT_FALSE(Batch.Contains(aPlayers, ""));

	aPlayers[1].m_Active = false;
	aPlayers[5].m_Active = true;
	CQmActiveSkinNames<16> Next;
	EXPECT_FALSE(Next.Contains(aPlayers, "kitty"));
	EXPECT_TRUE(Next.Contains(aPlayers, "RedStripe"));
}
