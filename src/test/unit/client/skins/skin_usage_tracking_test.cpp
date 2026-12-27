#include <base/borrowed_allocator.h>

#include <game/client/components/qmclient/skin_usage_tracking.h>
#include <game/client/components/skins.h>

#include <gtest/gtest.h>

#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <vector>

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
	class SkinFinalizeQueues : public ::testing::Test
	{
	protected:
		using EState = CSkins::CSkinContainer::EState;
		using EResult = CSkins::ESkinProcessResult;
		using TNames = std::list<std::string>;
		enum class EQueue
		{
			USAGE,
			BACKGROUND,
			DIRECT,
		};

		struct SEntry
		{
			std::string m_Name;
			EState m_State = EState::LOADING;
			EResult m_Result = EResult::CONTINUE;
			bool m_AlwaysLoaded = false;
			bool m_Ready = true;
			bool m_Fail = false;
			TNames *m_pUsage = nullptr;
			std::optional<TNames::iterator> m_UsageEntryIterator;
			std::optional<TNames::iterator> m_BackgroundEntryIterator;

			void ClearUsage()
			{
				m_pUsage->erase(*m_UsageEntryIterator);
				m_UsageEntryIterator.reset();
			}
		};

		CSkins::CSkinLoadingStats m_Stats;
		TNames m_Usage;
		TNames m_Background;
		std::map<std::string, std::unique_ptr<SEntry>> m_Skins;
		std::vector<std::string> m_vSnapshot;
		std::vector<std::string> m_vTrace;

		SEntry &Add(const char *pName, EQueue Queue, EState State = EState::LOADING)
		{
			auto &pSkin = m_Skins[pName];
			pSkin = std::make_unique<SEntry>();
			pSkin->m_Name = pName;
			pSkin->m_State = State;
			pSkin->m_pUsage = &m_Usage;
			if(Queue == EQueue::USAGE)
				pSkin->m_UsageEntryIterator = m_Usage.emplace(m_Usage.end(), pName);
			else if(Queue == EQueue::BACKGROUND)
				pSkin->m_BackgroundEntryIterator = m_Background.emplace(m_Background.end(), pName);
			m_Stats.AddState(State);
			return *pSkin;
		}

		void FinishFrame(int MaxPerFrame, bool Refresh = false)
		{
			m_vTrace.clear();
			// 记录每次访问时已经消耗的额度，只替代单项加载和等待日志。
			const auto Process = [&](SEntry *pSkin, int &Processed) {
				m_vTrace.push_back(pSkin->m_Name + "@" + std::to_string(Processed));
				if(pSkin->m_Result != EResult::CONTINUE || !pSkin->m_Ready || pSkin->m_State != EState::LOADING)
					return pSkin->m_Result;
				++Processed;
				if(pSkin->m_Fail)
				{
					pSkin->m_State = m_Stats.FinishLoadingFailure(pSkin->m_State, false, false);
					if(pSkin->m_UsageEntryIterator)
						pSkin->ClearUsage();
				}
				else
				{
					--m_Stats.m_NumLoading;
					++m_Stats.m_NumLoaded;
					pSkin->m_State = EState::LOADED;
				}
				return EResult::CONTINUE;
			};
			const auto Wait = [&](const char *pName, const char *pReason) {
				m_vTrace.push_back(std::string(pReason) + ":" + pName);
			};
			CSkins::FinalizeSkinQueues(m_Stats, Refresh, MaxPerFrame, m_Skins, m_Usage, m_Background, m_vSnapshot, Process, Wait);
		}
	};
}

TEST_F(SkinFinalizeQueues, VisibleWorkDefersBothLaterStagesOnlyWhileMakingProgress)
{
	Add("visible-z", EQueue::USAGE);
	Add("visible-a", EQueue::USAGE);
	Add("background", EQueue::BACKGROUND);
	Add("direct", EQueue::DIRECT);
	FinishFrame(4);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible-z@0", "visible-a@1"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 2u);

	FinishFrame(4);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible-z@0", "visible-a@0", "background@0", "direct@1"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 0u);
}

TEST_F(SkinFinalizeQueues, FullUsageBudgetReportsBothWaitingNamesWithoutCopyingBackground)
{
	Add("first", EQueue::USAGE);
	Add("next", EQueue::USAGE);
	Add("background-z", EQueue::BACKGROUND);
	Add("background-a", EQueue::BACKGROUND);
	Add("direct", EQueue::DIRECT);
	FinishFrame(1);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"first@0", "max_per_frame:next", "max_per_frame:background-z"}));
	EXPECT_EQ(m_vSnapshot, (std::vector<std::string>{"first", "next"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 4u);
}

TEST_F(SkinFinalizeQueues, LastUsageItemAtCapReportsBackgroundOnlyWhileWorkRemains)
{
	Add("first", EQueue::USAGE);
	Add("background", EQueue::BACKGROUND, EState::LOADED);
	FinishFrame(1);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"first@0"}));

	Add("last", EQueue::USAGE);
	FinishFrame(1, true);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"first@0", "last@0", "max_per_frame:background"}));
	EXPECT_EQ(m_vSnapshot, (std::vector<std::string>{"first", "last"}));
}

TEST_F(SkinFinalizeQueues, FailedUsageConsumesASlotWithoutDeferringBackground)
{
	Add("failed", EQueue::USAGE).m_Fail = true;
	Add("background-z", EQueue::BACKGROUND);
	Add("background-a", EQueue::BACKGROUND);
	Add("direct", EQueue::DIRECT);
	FinishFrame(2);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"failed@0", "background-z@1", "max_per_frame:background-a"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 2u);
}

TEST_F(SkinFinalizeQueues, FallbackSkipsTrackedEntriesAndUsesOnlyRemainingSlots)
{
	Add("a-visible", EQueue::USAGE).m_Ready = false;
	Add("b-background", EQueue::BACKGROUND);
	Add("c-direct", EQueue::DIRECT);
	Add("d-direct", EQueue::DIRECT);
	FinishFrame(2);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"a-visible@0", "b-background@0", "c-direct@1"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 2u);
}

TEST_F(SkinFinalizeQueues, PendingTrackedLoadsSkipFallbackUnlessRefreshing)
{
	Add("visible", EQueue::USAGE).m_Ready = false;
	Add("background", EQueue::BACKGROUND).m_Ready = false;
	Add("direct", EQueue::DIRECT, EState::LOADED);
	FinishFrame(3);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible@0", "background@0"}));
	FinishFrame(3, true);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible@0", "background@0", "direct@0"}));
}

TEST_F(SkinFinalizeQueues, StaleUsageEntriesAreRemovedAndBackgroundSkipsPromotedNames)
{
	m_Usage.emplace_back("missing");
	auto &Evicted = Add("evicted", EQueue::USAGE, EState::UNLOADED);
	Add("visible", EQueue::USAGE).m_Ready = false;
	m_Background.emplace_back("visible");
	Add("waiting", EQueue::BACKGROUND);
	FinishFrame(2);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible@0", "waiting@0"}));
	EXPECT_EQ(m_Usage, (TNames{"visible"}));
	EXPECT_FALSE(Evicted.m_UsageEntryIterator.has_value());
}

TEST_F(SkinFinalizeQueues, FullBudgetWithEmptyBackgroundDoesNotReportUntrackedNames)
{
	Add("first", EQueue::USAGE);
	Add("direct", EQueue::DIRECT);
	FinishFrame(1);
	EXPECT_EQ(m_vTrace, (std::vector<std::string>{"first@0"}));
	EXPECT_EQ(m_Stats.m_NumLoading, 1u);
}

TEST_F(SkinFinalizeQueues, StopSignalsPreventLaterVisitsAndWaitEvents)
{
	auto &Visible = Add("visible", EQueue::USAGE);
	auto &Background = Add("background", EQueue::BACKGROUND);
	Add("direct", EQueue::DIRECT);
	for(const auto Result : {EResult::BREAK_GPU_LIMIT, EResult::BREAK_TIME_EXCEEDED, EResult::BREAK_UPLOAD})
	{
		Visible.m_Result = Result;
		FinishFrame(3);
		EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible@0"}));
		Visible.m_Result = EResult::CONTINUE;
		Visible.m_Ready = false;
		Background.m_Result = Result;
		FinishFrame(3);
		EXPECT_EQ(m_vTrace, (std::vector<std::string>{"visible@0", "background@0"}));
	}
}
