#include <engine/client/texture_slot_pool.h>

#include <game/client/render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

namespace
{
	class CHandleFactory : public CIconBenchmarkGraphics
	{
	public:
		using IGraphics::CreateTextureHandle;
	};

	class CTrackedGraphics : public CHandleFactory
	{
	public:
		CTextureSlotPool<> m_Pool;
		uint64_t TextureInvalidationRevision() const override { return m_Pool.InvalidationRevision(); }
		bool IsTextureHandleAllocated(CTextureHandle Handle) const override
		{
			return m_Pool.IsAllocated(Handle.Id(), Handle.Generation());
		}
	};
}

TEST(TextureHandleLifetime, TeeValidationRechecksReleasedAndReusedHandlesAndDeviceReset)
{
	CTrackedGraphics Graphics;
	CTeeTextureValidation Validation;
	ASSERT_TRUE(Graphics.m_Pool.Reset(2));
	ASSERT_EQ(Graphics.m_Pool.Allocate(), 0);
	const int Id = Graphics.m_Pool.Allocate();
	ASSERT_EQ(Id, 1);
	const auto Body = Graphics.CreateTextureHandle(Id, Graphics.m_Pool.Generation(Id));
	ASSERT_TRUE(Validation.BeginCheck(&Graphics));
	ASSERT_TRUE(Graphics.IsTextureHandleAllocated(Body));
	EXPECT_FALSE(Validation.BeginCheck(&Graphics));

	Graphics.m_Pool.Release(Id, Body.Generation());
	ASSERT_EQ(Graphics.m_Pool.Allocate(), Id);
	EXPECT_TRUE(Validation.BeginCheck(&Graphics));
	EXPECT_FALSE(Graphics.IsTextureHandleAllocated(Body));
	EXPECT_FALSE(Validation.BeginCheck(&Graphics));
	ASSERT_TRUE(Graphics.m_Pool.Reset(0));
	EXPECT_TRUE(Validation.BeginCheck(&Graphics));
}

TEST(TextureHandleLifetime, TeeReplacementDuringRepairSchedulesAnotherCheckWithoutARelease)
{
	CTrackedGraphics Graphics;
	CTeeTextureValidation Validation;
	ASSERT_TRUE(Validation.BeginCheck(&Graphics));
	Validation.Invalidate();
	Validation.Invalidate();
	EXPECT_TRUE(Validation.BeginCheck(&Graphics));
	EXPECT_FALSE(Validation.BeginCheck(&Graphics));
}

TEST(TextureHandleLifetime, TeeValidationDoesNotShareResultsAcrossDevicesOrUntrackedBackends)
{
	CTrackedGraphics First, Second;
	CHandleFactory Untracked;
	CTeeTextureValidation Validation;
	ASSERT_TRUE(Validation.BeginCheck(&First));
	EXPECT_TRUE(Validation.BeginCheck(&Second));
	EXPECT_FALSE(Validation.BeginCheck(&Second));
	EXPECT_TRUE(Validation.BeginCheck(&Untracked));
	EXPECT_TRUE(Validation.BeginCheck(&Untracked));
	EXPECT_TRUE(Validation.BeginCheck(nullptr));
	EXPECT_TRUE(Validation.BeginCheck(&Second));
}

TEST(TextureHandleLifetime, ActualHandleKeepsFullGenerationAcrossTheOldReuseCycle)
{
	CTextureSlotPool<> Pool;
	CHandleFactory Factory;
	ASSERT_TRUE(Pool.Reset(3));
	ASSERT_EQ(Pool.Allocate(), 0);
	ASSERT_EQ(Pool.Allocate(), 1);
	const int Id = Pool.Allocate();
	ASSERT_EQ(Id, 2);
	const auto Old = Factory.CreateTextureHandle(Id, Pool.Generation(Id));
	for(int i = 0; i < 65536; ++i)
	{
		Pool.Release(Id, Pool.Generation(Id));
		ASSERT_EQ(Pool.Allocate(), Id);
	}
	const auto Current = Factory.CreateTextureHandle(Id, Pool.Generation(Id));
	EXPECT_GT(Current.Generation(), 0xffffU);
	EXPECT_FALSE(Pool.IsAllocated(Old.Id(), Old.Generation()));
	EXPECT_TRUE(Pool.IsAllocated(Current.Id(), Current.Generation()));
}

TEST(TextureHandleLifetime, OldReservationCannotReleaseAHandleCreatedAfterDeviceReset)
{
	CTextureSlotPool<> Pool;
	CHandleFactory Factory;
	ASSERT_TRUE(Pool.Reset(3));
	ASSERT_EQ(Pool.Allocate(), 0);
	ASSERT_EQ(Pool.Allocate(), 1);
	IGraphics::CTextureHandle Current;
	{
		auto Old = Pool.Reserve<1>();
		ASSERT_TRUE(Old.IsValid());
		ASSERT_EQ(Old.Id(), 2);
		ASSERT_TRUE(Pool.Reset(3));
		ASSERT_EQ(Pool.Allocate(), 0);
		ASSERT_EQ(Pool.Allocate(), 1);
		const int Id = Pool.Allocate();
		ASSERT_EQ(Id, 2);
		Current = Factory.CreateTextureHandle(Id, Pool.Generation(Id));
	}
	EXPECT_TRUE(Pool.IsAllocated(Current.Id(), Current.Generation()));
	EXPECT_NE(Pool.Allocate(), Current.Id());
}

TEST(TextureHandleLifetime, CommittedPairSurvivesDuplicateAndStaleReleaseOfTheOtherHandle)
{
	CTextureSlotPool<> Pool;
	CHandleFactory Factory;
	ASSERT_TRUE(Pool.Reset(4));
	ASSERT_EQ(Pool.Allocate(), 0);
	ASSERT_EQ(Pool.Allocate(), 1);
	IGraphics::CTextureHandle First, Second;
	{
		auto Pair = Pool.Reserve<2>();
		ASSERT_TRUE(Pair.IsValid());
		First = Factory.CreateTextureHandle(Pair.Id(0), Pair.Generation(0));
		Second = Factory.CreateTextureHandle(Pair.Id(1), Pair.Generation(1));
		Pair.Commit();
	}
	Pool.Release(First.Id(), First.Generation());
	Pool.Release(First.Id(), First.Generation());
	const int Reused = Pool.Allocate();
	ASSERT_EQ(Reused, First.Id());
	const auto New = Factory.CreateTextureHandle(Reused, Pool.Generation(Reused));
	Pool.Release(First.Id(), First.Generation());
	EXPECT_TRUE(Pool.IsAllocated(New.Id(), New.Generation()));
	EXPECT_TRUE(Pool.IsAllocated(Second.Id(), Second.Generation()));
}

TEST(TextureHandleLifetime, HandleFactoryDefaultGenerationDoesNotOwnALiveTexture)
{
	CTextureSlotPool<> Pool;
	CHandleFactory Factory;
	ASSERT_TRUE(Pool.Reset(3));
	ASSERT_EQ(Pool.Allocate(), 0);
	ASSERT_EQ(Pool.Allocate(), 1);
	const int Id = Pool.Allocate();
	ASSERT_EQ(Id, 2);
	const auto WithoutTag = Factory.CreateTextureHandle(Id);
	ASSERT_TRUE(WithoutTag.IsValid());
	EXPECT_FALSE(Pool.IsAllocated(WithoutTag.Id(), WithoutTag.Generation()));
	EXPECT_TRUE(Pool.IsAllocated(Id, Pool.Generation(Id)));
}
