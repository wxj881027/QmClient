#include <engine/client/backend/vulkan/vulkan_multi_draw.h>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <limits>
#include <vector>

namespace
{
	struct SDraw
	{
		uint32_t m_First;
		uint32_t m_Count;
		int32_t m_Base;
		bool operator==(const SDraw &) const = default;
	};
}

TEST(VulkanMultiDraw, OrdinaryPathPreservesLargeByteOffsetsAndSignedBaseVertex)
{
	CVulkanMultiDraw Commands;
	constexpr uintptr_t Offset = sizeof(uintptr_t) > 4 ? static_cast<uintptr_t>(7'200'000'000ULL) : 72u;
	const void *apOffsets[] = {reinterpret_cast<const void *>(Offset), nullptr};
	const unsigned aCounts[] = {6, 18};
	const auto First = static_cast<uint32_t>(Offset / sizeof(uint32_t));
	std::vector<SDraw> vDraws;
	ASSERT_TRUE(Commands.Record(VK_NULL_HANDLE, apOffsets, aCounts, 2, First + 6, -29, [&](uint32_t Start, uint32_t Count, int32_t Base) {
		vDraws.push_back({Start, Count, Base});
	}));
	EXPECT_EQ(vDraws, (std::vector<SDraw>{{First, 6, -29}, {0, 18, -29}}));
}

TEST(VulkanMultiDraw, InvalidOrOverflowingRangesNeverReachTheDriver)
{
	CVulkanMultiDraw Commands;
	const auto Draw = [](uint32_t, uint32_t, int32_t) { ADD_FAILURE() << "Invalid range was submitted"; };
	const unsigned Count = 12;
	const void *pOffset = reinterpret_cast<const void *>(1u);
	EXPECT_TRUE(Commands.Record(VK_NULL_HANDLE, nullptr, nullptr, 0, 0, 0, Draw));
	EXPECT_FALSE(Commands.Record(VK_NULL_HANDLE, nullptr, &Count, 1, 6, 0, Draw));
	EXPECT_FALSE(Commands.Record(VK_NULL_HANDLE, &pOffset, nullptr, 1, 6, 0, Draw));
	EXPECT_FALSE(Commands.Record(VK_NULL_HANDLE, &pOffset, &Count, 1, 24, 0, Draw));
	pOffset = reinterpret_cast<const void *>(24u);
	EXPECT_FALSE(Commands.Record(VK_NULL_HANDLE, &pOffset, &Count, 1, 17, 0, Draw));
	if constexpr(sizeof(uintptr_t) > 4)
	{
		pOffset = reinterpret_cast<const void *>(static_cast<uintptr_t>(1ULL << 34));
		EXPECT_FALSE(Commands.Record(VK_NULL_HANDLE, &pOffset, &Count, 1, std::numeric_limits<uint32_t>::max(), 0, Draw));
	}
}

#ifdef VK_EXT_multi_draw
namespace
{
	// 只替代 Vulkan 入口。特性链、限制选择、回退和绘制拆分均经生产代码。
	struct SDriver
	{
		bool m_MissingQuery = false;
		bool m_MissingDraw = false;
		VkBool32 m_Supported = VK_TRUE;
		uint32_t m_Limit = 3;
		unsigned m_DeviceLookups = 0;
		std::vector<unsigned> m_vBatches;
		std::vector<SDraw> m_vDraws;
		CVulkanMultiDraw m_Commands;

		static VKAPI_ATTR void VKAPI_CALL Features(VkPhysicalDevice Device, VkPhysicalDeviceFeatures2 *pFeatures)
		{
			EXPECT_EQ(pFeatures->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
			auto *pFeature = static_cast<VkPhysicalDeviceMultiDrawFeaturesEXT *>(pFeatures->pNext);
			ASSERT_NE(pFeature, nullptr);
			EXPECT_EQ(pFeature->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT);
			pFeature->multiDraw = reinterpret_cast<SDriver *>(Device)->m_Supported;
		}

		static VKAPI_ATTR void VKAPI_CALL Properties(VkPhysicalDevice Device, VkPhysicalDeviceProperties2 *pProperties)
		{
			EXPECT_EQ(pProperties->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
			auto *pLimits = static_cast<VkPhysicalDeviceMultiDrawPropertiesEXT *>(pProperties->pNext);
			ASSERT_NE(pLimits, nullptr);
			EXPECT_EQ(pLimits->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_PROPERTIES_EXT);
			pLimits->maxMultiDrawCount = reinterpret_cast<SDriver *>(Device)->m_Limit;
		}

		static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Query(VkInstance Instance, const char *pName)
		{
			if(std::strcmp(pName, "vkGetPhysicalDeviceFeatures2") == 0)
				return reinterpret_cast<PFN_vkVoidFunction>(Features);
			if(std::strcmp(pName, "vkGetPhysicalDeviceProperties2") == 0 && !reinterpret_cast<SDriver *>(Instance)->m_MissingQuery)
				return reinterpret_cast<PFN_vkVoidFunction>(Properties);
			return nullptr;
		}

		static VKAPI_ATTR void VKAPI_CALL Draw(VkCommandBuffer Buffer, uint32_t Count, const VkMultiDrawIndexedInfoEXT *pCalls,
			uint32_t Instances, uint32_t FirstInstance, uint32_t Stride, const int32_t *pBase)
		{
			auto &Driver = *reinterpret_cast<SDriver *>(Buffer);
			ASSERT_NE(pCalls, nullptr);
			ASSERT_GT(Count, 1u);
			ASSERT_LE(Count, Driver.m_Limit);
			ASSERT_EQ(Stride, sizeof(VkMultiDrawIndexedInfoEXT));
			EXPECT_EQ(Stride % 4, 0u);
			EXPECT_EQ(Instances, 1u);
			EXPECT_EQ(FirstInstance, 0u);
			EXPECT_EQ(pBase, nullptr);
			Driver.m_vBatches.push_back(Count);
			for(uint32_t i = 0; i < Count; ++i)
				Driver.m_vDraws.push_back({pCalls[i].firstIndex, pCalls[i].indexCount, pCalls[i].vertexOffset});
		}

		static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Lookup(VkDevice Device, const char *pName)
		{
			auto &Driver = *reinterpret_cast<SDriver *>(Device);
			++Driver.m_DeviceLookups;
			EXPECT_STREQ(pName, "vkCmdDrawMultiIndexedEXT");
			return Driver.m_MissingDraw ? nullptr : reinterpret_cast<PFN_vkVoidFunction>(Draw);
		}

		void Configure(uint32_t Version = VK_API_VERSION_1_1, bool Advertise = true)
		{
			std::array<VkExtensionProperties, 1> aAvailable{};
			if(Advertise)
				std::memcpy(aAvailable[0].extensionName, VK_EXT_MULTI_DRAW_EXTENSION_NAME, sizeof(VK_EXT_MULTI_DRAW_EXTENSION_NAME));
			m_Commands.Configure(Version, reinterpret_cast<VkInstance>(this), reinterpret_cast<VkPhysicalDevice>(this), aAvailable, Query);
		}

		void Bind() { m_Commands.Bind(reinterpret_cast<VkDevice>(this), Lookup); }

		void Create(bool Enabled = true)
		{
			std::vector<const char *> vNames;
			ASSERT_EQ(m_Commands.CreateWithFallback({}, vNames, [&](const VkDeviceCreateInfo &Info) {
				EXPECT_EQ(Info.enabledExtensionCount, Enabled ? 1u : 0u);
				EXPECT_EQ(Info.pNext != nullptr, Enabled);
				return VK_SUCCESS;
			}), VK_SUCCESS);
			EXPECT_TRUE(vNames.empty());
			Bind();
		}

		bool Record(const void *const *ppOffsets, const unsigned *pCounts, uint32_t Count, uint32_t Capacity = 256)
		{
			return m_Commands.Record(reinterpret_cast<VkCommandBuffer>(this), ppOffsets, pCounts, Count, Capacity, 71, [&](uint32_t First, uint32_t Size, int32_t Base) {
				m_vBatches.push_back(1);
				m_vDraws.push_back({First, Size, Base});
			});
		}
	};
}

TEST(VulkanMultiDraw, DeviceLimitKeepsHolesOverlapsAndTheSingleTailInOrder)
{
	SDriver Driver;
	Driver.Configure();
	Driver.Create();
	const void *apOffsets[] = {nullptr, reinterpret_cast<const void *>(96u), reinterpret_cast<const void *>(48u),
		nullptr, reinterpret_cast<const void *>(48u), reinterpret_cast<const void *>(120u), reinterpret_cast<const void *>(240u)};
	const unsigned aCounts[] = {12, 6, 6, 18, 12, 6, 18};
	ASSERT_TRUE(Driver.Record(apOffsets, aCounts, 7));
	EXPECT_EQ(Driver.m_vBatches, (std::vector<unsigned>{3, 3, 1}));
	EXPECT_EQ(Driver.m_vDraws, (std::vector<SDraw>{{0, 12, 71}, {24, 6, 71}, {12, 6, 71}, {0, 18, 71}, {12, 12, 71}, {30, 6, 71}, {60, 18, 71}}));
}

TEST(VulkanMultiDraw, OversizedLayerDoesNotDependOnTheDriversMaximumForScratchSpace)
{
	SDriver Driver;
	Driver.m_Limit = std::numeric_limits<uint32_t>::max();
	Driver.Configure();
	Driver.Create();
	constexpr uint32_t Rows = 1025;
	std::vector<const void *> vpOffsets(Rows);
	std::vector<unsigned> vCounts(Rows, 6u);
	for(uint32_t i = 0; i < Rows; ++i)
		vpOffsets[i] = reinterpret_cast<const void *>(static_cast<uintptr_t>(i) * 48);
	ASSERT_TRUE(Driver.Record(vpOffsets.data(), vCounts.data(), Rows, Rows * 12));
	ASSERT_EQ(Driver.m_vDraws.size(), Rows);
	EXPECT_GT(Driver.m_vBatches.size(), 1u);
	for(uint32_t i = 0; i < Rows; ++i)
		EXPECT_EQ(Driver.m_vDraws[i].m_First, i * 12);
}

TEST(VulkanMultiDraw, MissingFeatureLimitQueryOrEntryRetainsTheOrdinaryDrawPath)
{
	const void *apOffsets[] = {nullptr, reinterpret_cast<const void *>(48u)};
	const unsigned aCounts[] = {12, 6};
	for(int Case = 0; Case < 6; ++Case)
	{
		SCOPED_TRACE(Case);
		SDriver Driver;
		Driver.m_Supported = Case == 0 ? VK_FALSE : VK_TRUE;
		Driver.m_Limit = Case == 1 ? 1 : 3;
		Driver.m_MissingQuery = Case == 2;
		Driver.m_MissingDraw = Case == 3;
		Driver.Configure(Case == 4 ? VK_API_VERSION_1_0 : VK_API_VERSION_1_1, Case != 5);
		Driver.Create(Case == 3);
		EXPECT_EQ(Driver.m_DeviceLookups, Case == 3 ? 1u : 0u);
		ASSERT_TRUE(Driver.Record(apOffsets, aCounts, 2));
		EXPECT_EQ(Driver.m_vBatches, (std::vector<unsigned>{1, 1}));
		EXPECT_EQ(Driver.m_vDraws, (std::vector<SDraw>{{0, 12, 71}, {12, 6, 71}}));
	}
}

TEST(VulkanMultiDraw, HighOffsetsRetainTheirByteOriginInTheMultiDrawPacket)
{
	if constexpr(sizeof(uintptr_t) <= 4)
		GTEST_SKIP() << "Offsets above 4 GiB require a 64-bit address space";
	SDriver Driver;
	Driver.Configure();
	Driver.Create();
	const void *apOffsets[] = {reinterpret_cast<const void *>(static_cast<uintptr_t>(7'200'000'000ULL)), nullptr};
	const unsigned aCounts[] = {6, 12};
	ASSERT_TRUE(Driver.Record(apOffsets, aCounts, 2, 1'800'000'006));
	EXPECT_EQ(Driver.m_vBatches, (std::vector<unsigned>{2}));
	EXPECT_EQ(Driver.m_vDraws, (std::vector<SDraw>{{1'800'000'000, 6, 71}, {0, 12, 71}}));
}

TEST(VulkanMultiDraw, InvalidSecondRangeIsRejectedBeforeSubmittingTheBatch)
{
	SDriver Driver;
	Driver.Configure();
	Driver.Create();
	const void *apOffsets[] = {nullptr, reinterpret_cast<const void *>(48u)};
	const unsigned aCounts[] = {6, 18};
	EXPECT_FALSE(Driver.Record(apOffsets, aCounts, 2, 29));
	EXPECT_TRUE(Driver.m_vDraws.empty());
}
TEST(VulkanMultiDraw, RejectedExtensionRestoresTheDeviceChainAndOtherRequestedNames)
{
	for(const auto Rejection : {VK_ERROR_EXTENSION_NOT_PRESENT, VK_ERROR_FEATURE_NOT_PRESENT, VK_ERROR_INITIALIZATION_FAILED})
	{
		SCOPED_TRACE(Rejection);
		SDriver Driver;
		Driver.Configure();
		VkPhysicalDeviceFeatures2 Existing{};
		Existing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		VkDeviceCreateInfo Base{};
		Base.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		Base.pNext = &Existing;
		std::vector<const char *> vNames{"VK_KHR_swapchain", "VK_EXT_calibrated_timestamps"};
		const auto vOriginal = vNames;
		unsigned Attempts = 0;
		const auto Create = [&](const VkDeviceCreateInfo &Info) {
			++Attempts;
			EXPECT_EQ(Info.sType, VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
			EXPECT_EQ(Info.enabledExtensionCount, Attempts == 1 ? 3u : 2u);
			EXPECT_STREQ(Info.ppEnabledExtensionNames[1], vOriginal.back());
			if(Attempts == 1)
			{
				if(Info.enabledExtensionCount == 3)
					EXPECT_STREQ(Info.ppEnabledExtensionNames[2], VK_EXT_MULTI_DRAW_EXTENSION_NAME);
				const auto *pFeature = static_cast<const VkPhysicalDeviceMultiDrawFeaturesEXT *>(Info.pNext);
				if(!pFeature || Info.pNext == &Existing)
					return VK_ERROR_UNKNOWN;
				EXPECT_EQ(pFeature->sType, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT);
				EXPECT_EQ(pFeature->multiDraw, VK_TRUE);
				EXPECT_EQ(pFeature->pNext, &Existing);
				return Rejection;
			}
			EXPECT_EQ(Info.pNext, &Existing);
			return VK_SUCCESS;
		};
		ASSERT_EQ(Driver.m_Commands.CreateWithFallback(Base, vNames, Create), VK_SUCCESS);
		EXPECT_EQ(vNames, vOriginal);
		EXPECT_EQ(Attempts, 2u);
		Driver.Bind();
		EXPECT_EQ(Driver.m_DeviceLookups, 0u);
	}
}

TEST(VulkanMultiDraw, ClockRejectionDoesNotDisableMultiDrawOnTheClocklessRetry)
{
	SDriver Driver;
	Driver.Configure();
	std::vector<const char *> vNames{"VK_KHR_swapchain", "VK_EXT_calibrated_timestamps"};
	unsigned Attempts = 0;
	const auto Create = [&](const VkDeviceCreateInfo &Info) {
		++Attempts;
		for(uint32_t i = 0; i < Info.enabledExtensionCount; ++i)
		{
			if(std::strcmp(Info.ppEnabledExtensionNames[i], "VK_EXT_calibrated_timestamps") == 0)
				return VK_ERROR_EXTENSION_NOT_PRESENT;
		}
		EXPECT_NE(Info.pNext, nullptr);
		EXPECT_EQ(Info.enabledExtensionCount, 2u);
		return VK_SUCCESS;
	};
	ASSERT_EQ(Driver.m_Commands.CreateWithFallback({}, vNames, Create), VK_ERROR_EXTENSION_NOT_PRESENT);
	ASSERT_EQ(vNames.size(), 2u);
	EXPECT_STREQ(vNames.back(), "VK_EXT_calibrated_timestamps");
	vNames.pop_back();
	ASSERT_EQ(Driver.m_Commands.CreateWithFallback({}, vNames, Create), VK_SUCCESS);
	EXPECT_EQ(Attempts, 3u);
	Driver.Bind();
	const void *apOffsets[] = {nullptr, reinterpret_cast<const void *>(48u)};
	const unsigned aCounts[] = {6, 12};
	ASSERT_TRUE(Driver.Record(apOffsets, aCounts, 2));
	EXPECT_EQ(Driver.m_vBatches, (std::vector<unsigned>{2}));
}

TEST(VulkanMultiDraw, AllocationFailureIsReportedWithoutRetryingOrLeavingAnExtraName)
{
	SDriver Driver;
	Driver.Configure();
	std::vector<const char *> vNames{"VK_KHR_swapchain"};
	unsigned Attempts = 0;
	const VkResult Result = Driver.m_Commands.CreateWithFallback({}, vNames, [&](const VkDeviceCreateInfo &) {
		++Attempts;
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	});
	EXPECT_EQ(Result, VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_EQ(Attempts, 1u);
	ASSERT_EQ(vNames.size(), 1u);
	EXPECT_STREQ(vNames.front(), "VK_KHR_swapchain");
}

TEST(VulkanMultiDraw, ReplacingTheDeviceForgetsThePreviousProcedure)
{
	SDriver Driver;
	Driver.Configure();
	Driver.Create();
	Driver.Configure(VK_API_VERSION_1_1, false);
	Driver.Create(false);
	const void *apOffsets[] = {nullptr, reinterpret_cast<const void *>(48u)};
	const unsigned aCounts[] = {6, 12};
	ASSERT_TRUE(Driver.Record(apOffsets, aCounts, 2));
	EXPECT_EQ(Driver.m_vBatches, (std::vector<unsigned>{1, 1}));
	EXPECT_EQ(Driver.m_DeviceLookups, 1u);
}
#endif
