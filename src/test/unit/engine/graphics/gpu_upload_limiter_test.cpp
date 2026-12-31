#include <engine/client/gpu_upload_limiter.h>

#include <gtest/gtest.h>

#include <initializer_list>

TEST(GpuUploadLimiter, InitialFrameUsesDefaultAllowance)
{
	CGpuUploadLimiter Limiter;
	EXPECT_EQ(Limiter.UploadsThisFrame(), 0);
	EXPECT_EQ(Limiter.RemainingUploads(), CGpuUploadLimiter::DEFAULT_MAX_UPLOADS_PER_FRAME);
	EXPECT_TRUE(Limiter.CanUpload(CGpuUploadLimiter::DEFAULT_MAX_UPLOADS_PER_FRAME));
	EXPECT_FALSE(Limiter.CanUpload(CGpuUploadLimiter::DEFAULT_MAX_UPLOADS_PER_FRAME + 1));
}

TEST(GpuUploadLimiter, BatchCheckDoesNotReserveAndCommittedUploadsReduceAllowance)
{
	CGpuUploadLimiter Limiter;
	Limiter.OnFrameStart(4);
	EXPECT_TRUE(Limiter.CanUpload(2));
	EXPECT_TRUE(Limiter.CanUpload(2));
	EXPECT_EQ(Limiter.UploadsThisFrame(), 0);
	Limiter.OnUploaded();
	Limiter.OnUploaded();
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.CanUpload(2));
	EXPECT_TRUE(Limiter.CanUpload());
	EXPECT_EQ(Limiter.RemainingUploads(), 1);
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.CanUpload());
	EXPECT_EQ(Limiter.RemainingUploads(), 0);
}

TEST(GpuUploadLimiter, NonpositiveFrameAllowanceBlocksUploads)
{
	for(int Limit : {0, -1})
	{
		SCOPED_TRACE(Limit);
		CGpuUploadLimiter Limiter;
		Limiter.OnFrameStart(Limit);
		EXPECT_FALSE(Limiter.CanUpload());
		EXPECT_FALSE(Limiter.CanUpload(2));
		EXPECT_TRUE(Limiter.CanUpload(0));
		EXPECT_EQ(Limiter.RemainingUploads(), 0);
	}
}

TEST(GpuUploadLimiter, NegativeBatchCannotBeAdmittedOrIncreaseAllowance)
{
	CGpuUploadLimiter Limiter;
	Limiter.OnFrameStart(2);
	EXPECT_FALSE(Limiter.CanUpload(-1));
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.CanUpload(-1));
	EXPECT_EQ(Limiter.RemainingUploads(), 1);
}

TEST(GpuUploadLimiter, NewFrameRestoresAllowanceAfterExhaustion)
{
	CGpuUploadLimiter Limiter;
	Limiter.OnFrameStart(2);
	Limiter.OnUploaded();
	Limiter.OnUploaded();
	ASSERT_FALSE(Limiter.CanUpload());
	Limiter.OnFrameStart(3);
	EXPECT_EQ(Limiter.UploadsThisFrame(), 0);
	EXPECT_EQ(Limiter.RemainingUploads(), 3);
	EXPECT_TRUE(Limiter.CanUpload(3));
}

TEST(GpuUploadLimiter, IndependentClientsChargeRealPreviewAttemptsAndAllowAnOversizedImageToAdvance)
{
	using namespace std::chrono_literals;
	CGpuUploadLimiter First, Second;
	First.OnFrameStart(4);
	EXPECT_TRUE(First.TryPreview(16 * 1024 * 1024, 1ms));
	EXPECT_FALSE(First.TryPreview(1, 1001us));
	EXPECT_EQ(First.UploadsThisFrame(), 1);
	EXPECT_TRUE(Second.TryPreview(5, 1ms));
	EXPECT_TRUE(Second.TryPreview(5, 1499us));
	EXPECT_FALSE(Second.TryPreview(1, 1500us));
	EXPECT_EQ(Second.UploadsThisFrame(), 2);
	First.OnFrameStart(1);
	EXPECT_TRUE(First.TryPreview(1, 2ms));
	EXPECT_FALSE(First.TryPreview(1, 2ms));
	EXPECT_FALSE(First.CanUpload());
}

TEST(GpuUploadLimiter, BlockedPairAndPreviewEachGetATurnWithoutPermanentlyReservingSlots)
{
	CGpuUploadLimiter Limiter;
	Limiter.OnFrameStart(2);
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.AdmitPart(2));
	EXPECT_EQ(Limiter.UploadsThisFrame(), 1);
	Limiter.OnUploaded();
	Limiter.OnFrameStart(2);
	EXPECT_FALSE(Limiter.CanUpload());
	EXPECT_TRUE(Limiter.AdmitPart(2));
	Limiter.OnUploaded();
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.AdmitPart(2));
	EXPECT_FALSE(Limiter.TryPreview(1024));
	Limiter.OnFrameStart(2);
	EXPECT_EQ(Limiter.RemainingUploads(), 1);
	Limiter.OnUploaded();
	EXPECT_TRUE(Limiter.TryPreview(1024));
	EXPECT_EQ(Limiter.UploadsThisFrame(), 2);
	Limiter.OnFrameStart(2);
	EXPECT_EQ(Limiter.RemainingUploads(), 2);
	EXPECT_FALSE(Limiter.CanUpload(std::numeric_limits<int>::max()));
}

TEST(GpuUploadLimiter, CancelledReservationsExpireEvenIfThePreviousRequesterDisappears)
{
	CGpuUploadLimiter Limiter;
	Limiter.OnFrameStart(3);
	Limiter.OnUploaded();
	Limiter.OnUploaded();
	EXPECT_FALSE(Limiter.AdmitPart(2));
	Limiter.OnFrameStart(3);
	EXPECT_EQ(Limiter.RemainingUploads(), 1);
	Limiter.OnFrameStart(3);
	EXPECT_EQ(Limiter.RemainingUploads(), 3);
	Limiter.SetLimit(0);
	EXPECT_FALSE(Limiter.TryPreview(1));
	EXPECT_EQ(Limiter.UploadsThisFrame(), 0);
}
