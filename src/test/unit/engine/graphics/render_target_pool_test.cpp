#include <engine/client/render_target_pool.h>

#include <gtest/gtest.h>

#include <new>
#include <vector>

TEST(RenderTargetWriteState, ResumeWithoutDroppedWritesPreservesCachedContent)
{
	CRenderTargetWriteState State;
	const auto Before = State.Revision();
	ASSERT_NE(Before, 0u);
	State.Pause();
	EXPECT_EQ(State.Revision(), 0u);
	State.Resume();
	EXPECT_EQ(State.Revision(), Before);
}

TEST(RenderTargetWriteState, SplitSubmissionsDuringOnePauseInvalidateOnlyOnce)
{
	CRenderTargetWriteState State;
	const auto Before = State.Revision();
	State.Pause();
	State.SkipWrite();
	State.Pause();
	State.SkipWrite();
	EXPECT_EQ(State.Revision(), 0u);
	State.Resume();
	const auto Resumed = State.Revision();
	EXPECT_NE(Resumed, 0u);
	EXPECT_NE(Resumed, Before);
	State.Resume();
	EXPECT_EQ(State.Revision(), Resumed);
	State.Pause();
	State.SkipWrite();
	State.Resume();
	EXPECT_NE(State.Revision(), Resumed);
}

TEST(RenderTargetPool, DeferredDestructionKeepsSlotReservedUntilPassEnds)
{
	CRenderTargetPool Pool;
	const int Target = Pool.Allocate(32, 16);
	std::vector<int> vDestroyed;
	const auto Destroy = [&](int Id) { vDestroyed.push_back(Id); };
	Pool.Release(Target, true, Destroy);
	EXPECT_FALSE(Pool.IsLive(Target));
	EXPECT_EQ(Pool.Size(Target), ivec2(0, 0));
	EXPECT_TRUE(vDestroyed.empty());
	const int Replacement = Pool.Allocate(64, 32);
	EXPECT_NE(Replacement, Target);
	Pool.FlushDeferred(Destroy);
	EXPECT_EQ(vDestroyed, (std::vector<int>{Target}));
	EXPECT_EQ(Pool.Allocate(128, 64), Target);
	EXPECT_EQ(Pool.Size(Replacement), ivec2(64, 32));
}

TEST(RenderTargetPool, OnlyBlurScratchSharesAndLastOwnerControlsDeferredLifetime)
{
	CRenderTargetPool Pool;
	const int Regular = Pool.Allocate(80, 60);
	ASSERT_GE(Regular, 0);
	uint32_t Second = 0, Third = 0;
	EXPECT_LT(Pool.ShareBlurIntermediate(ivec2(80, 60), Second), 0);
	const int Id = Pool.Allocate(80, 60, 1, true);
	ASSERT_GE(Id, 0);
	const uint32_t First = Pool.Generation(Id);
	EXPECT_LT(Pool.ShareBlurIntermediate(ivec2(81, 60), Second), 0);
	ASSERT_EQ(Pool.ShareBlurIntermediate(ivec2(80, 60), Second), Id);
	ASSERT_EQ(Pool.ShareBlurIntermediate(ivec2(80, 60), Third), Id);
	EXPECT_NE(First, Second);
	EXPECT_NE(Second, Third);
	std::vector<int> vDestroyed;
	const auto Destroy = [&](int Target) { vDestroyed.push_back(Target); };
	Pool.Release(Id, Second, true, Destroy);
	EXPECT_FALSE(Pool.IsLive(Id, Second));
	Pool.Release(Id, First, false, Destroy);
	Pool.Release(Id, First, false, Destroy);
	EXPECT_FALSE(Pool.IsLive(Id, First));
	EXPECT_TRUE(Pool.IsLive(Id, Third));
	Pool.Release(Id, Third, true, Destroy);
	EXPECT_FALSE(Pool.IsLive(Id, Third));
	EXPECT_LT(Pool.ShareBlurIntermediate(ivec2(80, 60), Second), 0);
	EXPECT_TRUE(vDestroyed.empty());
	Pool.FlushDeferred(Destroy);
	EXPECT_EQ(vDestroyed, (std::vector<int>{Id}));
	EXPECT_TRUE(Pool.IsLive(Regular));
	EXPECT_EQ(Pool.Allocate(80, 60), Id);
	EXPECT_FALSE(Pool.IsLive(Id, Third));
	EXPECT_LT(Pool.ShareBlurIntermediate(ivec2(80, 60), Second), 0);
}

TEST(RenderTargetPool, DeviceClearDoesNotReissueTheSameGeneration)
{
	CRenderTargetPool Pool;
	const int Id = Pool.Allocate(128, 64);
	const auto Old = Pool.Generation(Id);
	Pool.Clear();
	ASSERT_EQ(Pool.Allocate(128, 64), Id);
	EXPECT_FALSE(Pool.IsLive(Id, Old));
	Pool.Release(Id, Old, false, [](int) { ADD_FAILURE(); });
	EXPECT_TRUE(Pool.IsLive(Id, Pool.Generation(Id)));
}

TEST(RenderTargetPool, SampleCountSurvivesAllocationAndResetsOnReuse)
{
	CRenderTargetPool Pool;
	const int Multisampled = Pool.Allocate(64, 32, 4);
	ASSERT_TRUE(Pool.IsLive(Multisampled));
	EXPECT_EQ(Pool.SampleCount(Multisampled), 4);
	EXPECT_EQ(Pool.Size(Multisampled), ivec2(64, 32));
	Pool.Release(Multisampled, false, [](int) {});
	EXPECT_EQ(Pool.SampleCount(Multisampled), 1);
	const int Reused = Pool.Allocate(16, 16);
	EXPECT_EQ(Reused, Multisampled);
	EXPECT_EQ(Pool.SampleCount(Reused), 1);
}

TEST(RenderTargetPool, DuplicateReleaseCannotQueueTwoDestructions)
{
	CRenderTargetPool Pool;
	const int Target = Pool.Allocate(16, 16);
	int DestroyCount = 0;
	const auto Destroy = [&](int) { ++DestroyCount; };
	Pool.Release(Target, true, Destroy);
	Pool.Release(Target, true, Destroy);
	Pool.Release(Target, false, Destroy);
	Pool.FlushDeferred(Destroy);
	Pool.FlushDeferred(Destroy);
	EXPECT_EQ(DestroyCount, 1);
	EXPECT_EQ(Pool.Allocate(32, 32), Target);
	EXPECT_NE(Pool.Allocate(32, 32), Target);
}

TEST(RenderTargetPool, ImmediateReleaseQueuesDestructionBeforeSlotReuse)
{
	CRenderTargetPool Pool;
	const int Target = Pool.Allocate(16, 16);
	int DuringDestruction = -1;
	Pool.Release(Target, false, [&](int Id) {
		EXPECT_EQ(Id, Target);
		DuringDestruction = Pool.Allocate(32, 32);
		EXPECT_NE(DuringDestruction, Target);
	});
	EXPECT_EQ(Pool.Allocate(16, 32), Target);
	EXPECT_TRUE(Pool.IsLive(DuringDestruction));
}

TEST(RenderTargetPool, MultipleDeferredSlotsSurvivePoolGrowth)
{
	CRenderTargetPool Pool;
	const int First = Pool.Allocate(8, 8);
	const int Second = Pool.Allocate(16, 16);
	std::vector<int> vDestroyed;
	const auto Destroy = [&](int Id) { vDestroyed.push_back(Id); };
	Pool.Release(First, true, Destroy);
	Pool.Release(Second, true, Destroy);
	for(int i = 0; i < 100; ++i)
	{
		const int Id = Pool.Allocate(i + 1, i + 2);
		EXPECT_NE(Id, First);
		EXPECT_NE(Id, Second);
		EXPECT_EQ(Pool.Size(Id), ivec2(i + 1, i + 2));
	}
	Pool.FlushDeferred(Destroy);
	EXPECT_EQ(vDestroyed, (std::vector<int>{First, Second}));
}

TEST(RenderTargetPool, FailedImmediateDestructionLeavesTargetAvailableToRetry)
{
	CRenderTargetPool Pool;
	const int Target = Pool.Allocate(32, 16);
	ASSERT_GE(Target, 0);
	EXPECT_THROW(Pool.Release(Target, false, [](int) { throw std::bad_alloc(); }), std::bad_alloc);
	EXPECT_EQ(Pool.Size(Target), ivec2(32, 16));
	Pool.Release(Target, false, [&](int Id) { EXPECT_EQ(Id, Target); });
	EXPECT_EQ(Pool.Allocate(64, 32), Target);
}

TEST(RenderTargetPool, RetryingDeferredDestructionDoesNotDestroyReusedSlot)
{
	CRenderTargetPool Pool;
	const int First = Pool.Allocate(8, 8);
	const int Second = Pool.Allocate(16, 16);
	ASSERT_GE(First, 0);
	ASSERT_GE(Second, 0);
	std::vector<int> vDestroyed;
	const auto Destroy = [&](int Id) { vDestroyed.push_back(Id); };
	Pool.Release(First, true, Destroy);
	Pool.Release(Second, true, Destroy);
	EXPECT_THROW(Pool.FlushDeferred([&](int Id) {
		if(Id == Second)
			throw std::bad_alloc();
		Destroy(Id);
	}),
		std::bad_alloc);
	ASSERT_EQ(Pool.Allocate(64, 32), First);

	Pool.FlushDeferred(Destroy);
	EXPECT_EQ(vDestroyed, (std::vector<int>{First, Second}));
	EXPECT_EQ(Pool.Size(First), ivec2(64, 32));
	EXPECT_EQ(Pool.Allocate(32, 16), Second);
}

TEST(RenderTargetPool, InvalidRequestsDoNotConsumeSlotsOrDestroyResources)
{
	CRenderTargetPool Pool;
	EXPECT_EQ(Pool.Allocate(0, 1), -1);
	EXPECT_EQ(Pool.Allocate(1, -1), -1);
	EXPECT_FALSE(Pool.IsLive(-1));
	EXPECT_FALSE(Pool.IsLive(0));
	EXPECT_EQ(Pool.Size(100), ivec2(0, 0));
	Pool.Release(-1, false, [](int) { ADD_FAILURE(); });
	Pool.Release(100, true, [](int) { ADD_FAILURE(); });
	Pool.FlushDeferred([](int) { ADD_FAILURE(); });
	EXPECT_EQ(Pool.Allocate(1, 1), 0);
}

TEST(RenderTargetPool, ResetDiscardsDestructionsBelongingToOldDevice)
{
	CRenderTargetPool Pool;
	const int Old = Pool.Allocate(16, 16);
	Pool.Release(Old, true, [](int) { ADD_FAILURE(); });
	Pool.Clear();
	const int Current = Pool.Allocate(32, 32);
	EXPECT_EQ(Current, Old);
	Pool.FlushDeferred([](int) { ADD_FAILURE(); });
	EXPECT_EQ(Pool.Size(Current), ivec2(32, 32));
}
