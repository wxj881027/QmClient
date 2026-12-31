#include <engine/client/texture_slot_pool.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	struct SAllocationState
	{
		bool m_Fail = false;
		size_t m_Limit = 64;
		int m_Calls = 0;
	};

	// 只替换标准容器的分配边界，空闲链、代数与回滚执行生产实现。
	template<typename T>
	struct CFailingAllocator
	{
		using value_type = T;
		SAllocationState *m_pState;
		explicit CFailingAllocator(SAllocationState *pState) :
			m_pState(pState) {}
		template<typename U>
		CFailingAllocator(const CFailingAllocator<U> &Other) :
			m_pState(Other.m_pState)
		{
		}
		T *allocate(size_t Count)
		{
			++m_pState->m_Calls;
			if(m_pState->m_Fail)
				throw std::bad_alloc();
			return std::allocator<T>().allocate(Count);
		}
		void deallocate(T *pData, size_t Count) { std::allocator<T>().deallocate(pData, Count); }
		size_t max_size() const { return m_pState->m_Limit; }
		template<typename U>
		bool operator==(const CFailingAllocator<U> &Other) const
		{
			return m_pState == Other.m_pState;
		}
	};
	using CTestPool = CTextureSlotPool<CFailingAllocator<STextureSlot>>;
}

TEST(TextureCoverage, NonzeroAlphaAndSamplingMarginAreIndependentOfColorChannels)
{
	for(const size_t Stride : {1u, 2u, 4u})
	{
		std::array<uint8_t, 4 * 16 * 16> aPixels{};
		auto Pixels = std::span(aPixels).first(Stride * 16 * 16);
		for(size_t i = 0; i < Pixels.size(); ++i)
			Pixels[i] = i % Stride == Stride - 1 ? 0 : 255;
		EXPECT_TRUE(STextureCoverage::Inspect(Pixels, 16, 16, Stride, false).m_Empty);
		Pixels[(3 * 16 + 4) * Stride + Stride - 1] = 1;
		Pixels[(9 * 16 + 10) * Stride + Stride - 1] = 255;
		const auto Coverage = STextureCoverage::Inspect(Pixels, 16, 16, Stride, true);
		EXPECT_FALSE(Coverage.m_Empty);
		EXPECT_EQ(Coverage.m_Width, 16);
		EXPECT_EQ(Coverage.m_Height, 16);
		EXPECT_EQ(Coverage.m_Left, 2);
		EXPECT_EQ(Coverage.m_Top, 1);
		EXPECT_EQ(Coverage.m_Right, 3);
		EXPECT_EQ(Coverage.m_Bottom, 4);
		EXPECT_EQ(STextureCoverage::Inspect(Pixels, 16, 16, Stride, false).m_Width, 0);
	}
}

TEST(TextureCoverage, MissingOrUnsupportedPixelsCannotHideGeometry)
{
	const uint8_t aDark[4]{};
	EXPECT_FALSE(STextureCoverage::Inspect({}, 0, 1, 4, true).m_Empty);
	EXPECT_FALSE(STextureCoverage::Inspect(aDark, 2, 1, 4, true).m_Empty);
	EXPECT_FALSE(STextureCoverage::Inspect(std::span(aDark).first(3), 1, 1, 3, true).m_Empty);
	EXPECT_FALSE(STextureCoverage::Inspect(aDark, STextureCoverage::MAX_DIMENSION + 1, 1, 1, true).m_Empty);
}

TEST(TextureSlotPool, TransparencyCanNeverOutliveItsTexture)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Slot = Pool.Allocate();
	ASSERT_GE(Slot, 0);
	const auto Generation = Pool.Generation(Slot);
	const uint8_t aEmpty[4]{};
	const auto Empty = STextureCoverage::Inspect(aEmpty, 1, 1, 4, false);
	Pool.SetCoverage(Slot, Empty);
	EXPECT_TRUE(Pool.Coverage(Slot).m_Empty);
	ASSERT_GE(Pool.Allocate(), 0);
	EXPECT_TRUE(Pool.Coverage(Slot).m_Empty);
	Pool.Release(Slot, Generation);
	EXPECT_FALSE(Pool.Coverage(Slot).m_Empty);
	ASSERT_EQ(Pool.Allocate(), Slot);
	EXPECT_FALSE(Pool.Coverage(Slot).m_Empty);
	Pool.SetCoverage(Slot, Empty);
	ASSERT_TRUE(Pool.Reset(1));
	ASSERT_EQ(Pool.Allocate(), Slot);
	EXPECT_FALSE(Pool.Coverage(Slot).m_Empty);
	EXPECT_FALSE(Pool.Coverage(-1).m_Empty);
	EXPECT_FALSE(Pool.Coverage(1).m_Empty);
}

TEST(TextureSlotPool, GrowthKeepsExistingHandlesAllocated)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const uint64_t Revision = Pool.InvalidationRevision();
	ASSERT_NE(Revision, 0u);
	std::array<int, 8> aIds;
	std::array<uint32_t, 8> aGenerations;
	for(size_t Index = 0; Index < aIds.size(); ++Index)
	{
		aIds[Index] = Pool.Allocate();
		ASSERT_GE(aIds[Index], 0);
		aGenerations[Index] = Pool.Generation(aIds[Index]);
		for(size_t Previous = 0; Previous < Index; ++Previous)
			EXPECT_NE(aIds[Index], aIds[Previous]);
	}
	for(size_t Index = 0; Index < aIds.size(); ++Index)
		EXPECT_TRUE(Pool.IsAllocated(aIds[Index], aGenerations[Index]));
	EXPECT_EQ(Pool.InvalidationRevision(), Revision);
}

TEST(TextureSlotPool, FailedGrowthPreservesLiveHandlesAndCanRetry)
{
	SAllocationState State;
	CTestPool Pool{CFailingAllocator<STextureSlot>(&State)};
	ASSERT_TRUE(Pool.Reset(1));
	const int First = Pool.Allocate();
	ASSERT_GE(First, 0);
	const uint32_t Generation = Pool.Generation(First);
	State.m_Fail = true;
	EXPECT_EQ(Pool.Allocate(), -1);
	EXPECT_TRUE(Pool.IsAllocated(First, Generation));
	State.m_Fail = false;
	const int Second = Pool.Allocate();
	ASSERT_GE(Second, 0);
	EXPECT_NE(Second, First);
	EXPECT_TRUE(Pool.IsAllocated(First, Generation));
}

TEST(TextureSlotPool, StaleReleaseCannotFreeAReusedSlot)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int First = Pool.Allocate();
	ASSERT_GE(First, 0);
	const uint32_t OldGeneration = Pool.Generation(First);
	const uint64_t BeforeRelease = Pool.InvalidationRevision();
	Pool.Release(First, OldGeneration);
	const uint64_t AfterRelease = Pool.InvalidationRevision();
	ASSERT_NE(AfterRelease, BeforeRelease);
	const int Reused = Pool.Allocate();
	ASSERT_EQ(Reused, First);
	const uint32_t NewGeneration = Pool.Generation(Reused);
	EXPECT_NE(NewGeneration, OldGeneration);
	Pool.Release(First, OldGeneration);
	Pool.Release(-1, 0);
	Pool.Release(std::numeric_limits<int>::max(), 0);
	EXPECT_EQ(Pool.InvalidationRevision(), AfterRelease);
	EXPECT_TRUE(Pool.IsAllocated(Reused, NewGeneration));
	EXPECT_NE(Pool.Allocate(), Reused);
}

TEST(TextureSlotPool, FailedDeviceResetStillInvalidatesOldHandles)
{
	SAllocationState State;
	CTestPool Pool{CFailingAllocator<STextureSlot>(&State)};
	ASSERT_TRUE(Pool.Reset(1));
	const int Old = Pool.Allocate();
	ASSERT_GE(Old, 0);
	const uint32_t Generation = Pool.Generation(Old);
	const uint64_t BeforeReset = Pool.InvalidationRevision();
	State.m_Fail = true;
	EXPECT_FALSE(Pool.Reset(32));
	EXPECT_NE(Pool.InvalidationRevision(), BeforeReset);
	EXPECT_FALSE(Pool.IsAllocated(Old, Generation));
	State.m_Fail = false;
	ASSERT_TRUE(Pool.Reset(32));
	const int Current = Pool.Allocate();
	ASSERT_EQ(Current, Old);
	EXPECT_FALSE(Pool.IsAllocated(Current, Generation));
	EXPECT_TRUE(Pool.IsAllocated(Current, Pool.Generation(Current)));
}

TEST(TextureSlotPool, FailedSecondReservationReturnsTheFirstSlot)
{
	SAllocationState State;
	CTestPool Pool{CFailingAllocator<STextureSlot>(&State)};
	ASSERT_TRUE(Pool.Reset(1));
	State.m_Fail = true;
	const uint64_t BeforeReservation = Pool.InvalidationRevision();
	{
		auto Slots = Pool.Reserve<2>();
		EXPECT_FALSE(Slots.IsValid());
	}
	// 仍禁止扩容；成功说明刚才申请的第一个槽位已归还。
	EXPECT_NE(Pool.InvalidationRevision(), BeforeReservation);
	EXPECT_EQ(Pool.Allocate(), 0);
}

TEST(TextureSlotPool, ExceptionBeforeCommitReturnsBothReservedSlots)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(2));
	std::array<int, 2> aIds;
	std::array<uint32_t, 2> aGenerations;
	try
	{
		auto Slots = Pool.Reserve<2>();
		ASSERT_TRUE(Slots.IsValid());
		for(size_t Index = 0; Index < 2; ++Index)
		{
			aIds[Index] = Slots.Id(Index);
			aGenerations[Index] = Slots.Generation(Index);
		}
		throw std::bad_alloc();
	}
	catch(const std::bad_alloc &)
	{
	}
	for(size_t Index = 0; Index < 2; ++Index)
		EXPECT_FALSE(Pool.IsAllocated(aIds[Index], aGenerations[Index]));
	const int First = Pool.Allocate(), Second = Pool.Allocate();
	EXPECT_NE(First, Second);
	EXPECT_TRUE(First == aIds[0] || First == aIds[1]);
	EXPECT_TRUE(Second == aIds[0] || Second == aIds[1]);
}

TEST(TextureSlotPool, CommittedReservationKeepsSlotsAllocated)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(2));
	std::array<int, 2> aIds;
	std::array<uint32_t, 2> aGenerations;
	{
		auto Slots = Pool.Reserve<2>();
		ASSERT_TRUE(Slots.IsValid());
		for(size_t Index = 0; Index < 2; ++Index)
		{
			aIds[Index] = Slots.Id(Index);
			aGenerations[Index] = Slots.Generation(Index);
		}
		Slots.Commit();
	}
	for(size_t Index = 0; Index < 2; ++Index)
		EXPECT_TRUE(Pool.IsAllocated(aIds[Index], aGenerations[Index]));
}

TEST(TextureSlotPool, OldReservationCannotReleaseSlotsFromANewDevice)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	int Current;
	uint32_t Generation;
	{
		auto Old = Pool.Reserve<1>();
		ASSERT_TRUE(Old.IsValid());
		ASSERT_TRUE(Pool.Reset(1));
		Current = Pool.Allocate();
		ASSERT_GE(Current, 0);
		Generation = Pool.Generation(Current);
	}
	EXPECT_TRUE(Pool.IsAllocated(Current, Generation));
}

TEST(TextureSlotPool, CapacityLimitRejectsGrowthWithoutCallingAllocator)
{
	SAllocationState State;
	State.m_Limit = 2;
	CTestPool Pool{CFailingAllocator<STextureSlot>(&State)};
	ASSERT_TRUE(Pool.Reset(2));
	ASSERT_GE(Pool.Allocate(), 0);
	ASSERT_GE(Pool.Allocate(), 0);
	const int Calls = State.m_Calls;
	EXPECT_EQ(Pool.Allocate(), -1);
	EXPECT_FALSE(Pool.Reset(std::numeric_limits<size_t>::max()));
	EXPECT_EQ(State.m_Calls, Calls);
}

TEST(TextureSlotPool, ReusingOneSlotThroughTheOldSixteenBitCycleDoesNotReviveSavedIdentity)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Id = Pool.Allocate();
	ASSERT_GE(Id, 0);
	const uint32_t Saved = Pool.Generation(Id);
	for(int i = 0; i < 65536; ++i)
	{
		Pool.Release(Id, Pool.Generation(Id));
		ASSERT_EQ(Pool.Allocate(), Id);
	}
	EXPECT_FALSE(Pool.IsAllocated(Id, Saved));
	EXPECT_TRUE(Pool.IsAllocated(Id, Pool.Generation(Id)));
}

TEST(TextureSlotPool, StaleReleaseAfterOldSixteenBitCycleCannotFreeTheCurrentTexture)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Id = Pool.Allocate();
	ASSERT_GE(Id, 0);
	const uint32_t Saved = Pool.Generation(Id);
	for(int i = 0; i < 65536; ++i)
	{
		Pool.Release(Id, Pool.Generation(Id));
		ASSERT_EQ(Pool.Allocate(), Id);
	}
	const uint32_t Current = Pool.Generation(Id);
	Pool.Release(Id, Saved);
	EXPECT_TRUE(Pool.IsAllocated(Id, Current));
	EXPECT_NE(Pool.Allocate(), Id);
}

TEST(TextureSlotPool, RepeatedDeviceResetDoesNotWrapBackToAnOldTextureIdentity)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Id = Pool.Allocate();
	ASSERT_GE(Id, 0);
	const uint32_t Saved = Pool.Generation(Id);
	for(int i = 0; i < 65536; ++i)
		ASSERT_TRUE(Pool.Reset(1));
	ASSERT_EQ(Pool.Allocate(), Id);
	EXPECT_FALSE(Pool.IsAllocated(Id, Saved));
}

TEST(TextureSlotPool, ResetToEmptyDoesNotRestartGenerationIssuance)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Id = Pool.Allocate();
	ASSERT_GE(Id, 0);
	const uint32_t Saved = Pool.Generation(Id);
	ASSERT_TRUE(Pool.Reset(0));
	ASSERT_EQ(Pool.Allocate(), Id);
	EXPECT_FALSE(Pool.IsAllocated(Id, Saved));
}

TEST(TextureSlotGeneration, LastRepresentableTagIsIssuedOnceAndExhaustionDoesNotWrap)
{
	constexpr uint64_t Last = std::numeric_limits<uint32_t>::max();
	uint64_t Next = Last;
	const auto Tag = TextureSlotGeneration::Take(Next);
	ASSERT_TRUE(Tag);
	EXPECT_EQ(*Tag, Last);
	EXPECT_EQ(Next, Last + 1);
	EXPECT_FALSE(TextureSlotGeneration::Take(Next));
	EXPECT_FALSE(TextureSlotGeneration::Take(Next));
	EXPECT_EQ(Next, Last + 1);
}

TEST(TextureSlotGeneration, UnissuedZeroStateDoesNotCreateAValidTag)
{
	uint64_t Next = 0;
	EXPECT_FALSE(TextureSlotGeneration::Take(Next));
	EXPECT_EQ(Next, 0U);
}

TEST(TextureSlotPool, DefaultZeroTagDoesNotValidateAnAllocatedSlot)
{
	CTextureSlotPool<> Pool;
	ASSERT_TRUE(Pool.Reset(1));
	const int Id = Pool.Allocate();
	ASSERT_GE(Id, 0);
	EXPECT_FALSE(Pool.IsAllocated(Id, 0));
}
