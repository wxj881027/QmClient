// 缩略图调度与请求入队策略：通过生产接口检查边界和失败恢复，不依赖图形设备。
#include <base/borrowed_allocator.h>

#include <game/client/components/qmclient/screenshot_manager.h>

#include <gtest/gtest.h>

#include <new>
#include <string>
#include <vector>

namespace
{
	class CRequestMemory : public IAllocationResource
	{
		void *Allocate(size_t Bytes, size_t Alignment) override
		{
			if(m_Reject)
				throw std::bad_alloc();
			return IAllocationResource::AllocateDefault(Bytes, Alignment);
		}
		void Deallocate(void *pData, size_t Bytes, size_t Alignment) noexcept override
		{
			IAllocationResource::DeallocateDefault(pData, Bytes, Alignment);
		}

	public:
		bool m_Reject = false;
	};
}

TEST(QmScreenshotImagePolicy, StartsJobsOnlyForVisibleRequests)
{
	EXPECT_EQ(QmScreenshotImageJobsToStart(0, 0, 4), 0);
	EXPECT_EQ(QmScreenshotImageJobsToStart(0, 6, 4), 4);
	EXPECT_EQ(QmScreenshotImageJobsToStart(3, 6, 4), 1);
	EXPECT_EQ(QmScreenshotImageJobsToStart(4, 6, 4), 0);
	EXPECT_EQ(QmScreenshotImageJobsToStart(2, 0, 4), 0);
}

TEST(QmScreenshotImagePolicy, IgnoresInvalidConcurrencyInput)
{
	EXPECT_EQ(QmScreenshotImageJobsToStart(-1, 3, 4), 0);
	EXPECT_EQ(QmScreenshotImageJobsToStart(0, 3, 0), 0);
	EXPECT_EQ(QmScreenshotImageJobsToStart(0, -3, 4), 0);
}

TEST(QmScreenshotImagePolicy, LargeBudgetJobOccupiesAllSlots)
{
	EXPECT_EQ(QmScreenshotImageJobSlotCost(false, 4), 1);
	EXPECT_EQ(QmScreenshotImageJobSlotCost(true, 4), 4);
	EXPECT_EQ(QmScreenshotImageJobSlotCost(true, 0), 0);
	EXPECT_EQ(QmScreenshotImageJobSlotCost(false, -1), 0);
}

TEST(QmScreenshotImagePolicy, PendingLargeJobDrainsOtherSlotsBeforeStarting)
{
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(0, 5, true, 4), 1);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(1, 5, true, 4), 0);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(4, 5, true, 4), 0);
	// 没有待处理大图时沿用并发上限，不改变普通缩略图调度。
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(0, 6, false, 4), 4);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(3, 6, false, 4), 1);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(4, 6, false, 4), 0);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(0, 3, true, 0), 0);
	EXPECT_EQ(QmScreenshotImageAdmissionBudget(-1, 3, true, 4), 0);
}

TEST(QmScreenshotImagePolicy, PreviewResolutionMatchesCanvasPhysicalPixels)
{
	EXPECT_EQ(QmScreenshotPreviewEdge(0, 0), 1);
	EXPECT_EQ(QmScreenshotPreviewEdge(1280, 720), 1280);
	EXPECT_EQ(QmScreenshotPreviewEdge(1920, 1080), 1920);
	EXPECT_EQ(QmScreenshotPreviewEdge(7680, 4320), QM_SCREENSHOT_PREVIEW_MAX_EDGE);
	// 源图已知时按画布内 fit 后的实际显示尺寸取长边，保证纹理 1:1。
	EXPECT_EQ(QmScreenshotPreviewEdge(3200, 1800, 3840, 2160), 3200);
	EXPECT_EQ(QmScreenshotPreviewEdge(1920, 1080, 3840, 2160), 1920);
	EXPECT_EQ(QmScreenshotPreviewEdge(2560, 1440, 3840, 2160), 2560);
	// 竖图放在横画布时按高度 fit，不能按画布宽度放大。
	EXPECT_EQ(QmScreenshotPreviewEdge(1920, 1080, 1080, 1920), 1080);
	EXPECT_EQ(QmScreenshotPreviewEdge(5120, 2880, 3840, 2160), QM_SCREENSHOT_PREVIEW_MAX_EDGE);
}

TEST(QmScreenshotImagePolicy, EvictsOnlyEntriesAboveResidentCap)
{
	EXPECT_EQ(QmScreenshotImageEvictionCount(0, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT), 0);
	EXPECT_EQ(QmScreenshotImageEvictionCount(10, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT), 0);
	EXPECT_EQ(QmScreenshotImageEvictionCount(QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT), 0);
	EXPECT_EQ(QmScreenshotImageEvictionCount(QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT + 1, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT), 1);
	EXPECT_EQ(QmScreenshotImageEvictionCount(QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT + 7, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT), 7);
	EXPECT_EQ(QmScreenshotImageEvictionCount(3, 0), 3);
	EXPECT_EQ(QmScreenshotImageEvictionCount(-1, 64), 0);
}

TEST(QmScreenshotImagePolicy, QueuesRequestAndPublishesFlag)
{
	std::vector<std::string> Requests;
	bool Requested = false;
	ASSERT_TRUE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("image.png")));
	ASSERT_EQ(Requests.size(), 1u);
	EXPECT_EQ(Requests.front(), "image.png");
	EXPECT_TRUE(Requested);
}

TEST(QmScreenshotImagePolicy, AlreadyQueuedRequestDoesNotAllocateOrDuplicate)
{
	CRequestMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Requests(&Memory);
	bool Requested = false;
	ASSERT_TRUE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("image.png")));
	Memory.m_Reject = true;
	EXPECT_TRUE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("image.png")));
	ASSERT_EQ(Requests.size(), 1u);
	EXPECT_EQ(Requests.front(), "image.png");
}

TEST(QmScreenshotImagePolicy, FailedRequestKeepsFlagClearAndCanRetry)
{
	CRequestMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Requests(&Memory);
	bool Requested = false;
	Memory.m_Reject = true;
	EXPECT_FALSE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("image.png")));
	EXPECT_FALSE(Requested);
	EXPECT_TRUE(Requests.empty());

	Memory.m_Reject = false;
	ASSERT_TRUE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("image.png")));
	EXPECT_TRUE(Requested);
	ASSERT_EQ(Requests.size(), 1u);
	EXPECT_EQ(Requests.front(), "image.png");
}

TEST(QmScreenshotImagePolicy, FailedGrowthPreservesOtherQueuedRequests)
{
	CRequestMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Requests(&Memory);
	Requests.emplace_back("other.png");
	while(Requests.size() < Requests.capacity())
		Requests.emplace_back("other.png");
	const auto Before = std::vector<std::string>(Requests.begin(), Requests.end());
	Memory.m_Reject = true;
	bool Requested = false;
	EXPECT_FALSE(QmTryQueueScreenshotThumbnailRequest(Requests, Requested, std::string("new.png")));
	EXPECT_FALSE(Requested);
	EXPECT_EQ(std::vector<std::string>(Requests.begin(), Requests.end()), Before);
}
