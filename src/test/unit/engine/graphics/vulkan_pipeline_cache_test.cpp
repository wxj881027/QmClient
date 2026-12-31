#include <engine/client/backend/vulkan/vulkan_pipeline_cache.h>
#include <engine/client/backend/vulkan/vulkan_pipeline_library.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <limits>
#include <type_traits>
#include <vector>

namespace
{
	template<typename T>
	T FakeCache(uintptr_t Id = 1)
	{
		if constexpr(std::is_pointer_v<T>)
			return reinterpret_cast<T>(Id);
		else
			return static_cast<T>(Id);
	}

	struct SCacheFixture
	{
		VkPhysicalDeviceProperties m_Properties{};
		std::vector<uint8_t> m_vData;

		SCacheFixture()
		{
			m_Properties.deviceID = 5;
			m_Properties.vendorID = 7;
			m_Properties.driverVersion = 11;
			m_Properties.pipelineCacheUUID[0] = 13;
			VkPipelineCacheHeaderVersionOne Driver{};
			Driver.headerSize = sizeof(Driver);
			Driver.headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
			Driver.deviceID = m_Properties.deviceID;
			Driver.vendorID = m_Properties.vendorID;
			std::memcpy(Driver.pipelineCacheUUID, m_Properties.pipelineCacheUUID, VK_UUID_SIZE);
			m_vData.resize(sizeof(Driver) + 32, 64);
			std::memcpy(m_vData.data(), &Driver, sizeof(Driver));
		}
	};
}

TEST(VulkanVertexAddress, AdjacentTextContainersShareTheBindingAndKeepTheirByteOrigin)
{
	const auto Text = SQmVulkanVertexAddress::Split<20>(176);
	const auto Sprite = SQmVulkanVertexAddress::Split<20>(256);
	EXPECT_EQ(Text.m_BindingOffset, 16u);
	EXPECT_EQ(Sprite.m_BindingOffset, Text.m_BindingOffset);
	EXPECT_EQ(Text.m_First, 8);
	EXPECT_EQ(Sprite.m_First, 12);
	EXPECT_EQ(Sprite.m_BindingOffset + 20u * (Sprite.m_First + 7), 256u + 7u * 20u);
}

TEST(VulkanVertexAddress, TileStrideHandlesTexturedAndPositionOnlyStorage)
{
	EXPECT_EQ(SQmVulkanVertexAddress::TileStride(false), 8u);
	EXPECT_EQ(SQmVulkanVertexAddress::TileStride(true), 12u);
	const auto Plain = SQmVulkanVertexAddress::Tiles(160, false);
	const auto Textured = SQmVulkanVertexAddress::Tiles(160, true);
	EXPECT_EQ(Plain.m_BindingOffset, 0u);
	EXPECT_EQ(Plain.m_First, 20);
	EXPECT_EQ(Textured.m_BindingOffset, 4u);
	EXPECT_EQ(Textured.m_First, 13);
}

TEST(VulkanVertexAddress, LargeOffsetsKeepEveryBitAndFallbackBeforeSignedIndexOverflow)
{
	constexpr VkDeviceSize High = (VkDeviceSize{1} << 32) + 16;
	const auto Large = SQmVulkanVertexAddress::Split<40>(High);
	EXPECT_EQ(Large.m_BindingOffset + 40u * static_cast<VkDeviceSize>(Large.m_First), High);

	constexpr VkDeviceSize Limit = std::numeric_limits<int32_t>::max();
	constexpr VkDeviceSize Last = (Limit - 3) * 20 + 4;
	const auto Fits = SQmVulkanVertexAddress::Split<20>(Last, 3);
	EXPECT_EQ(Fits.m_BindingOffset, 4u);
	EXPECT_EQ(Fits.m_First, std::numeric_limits<int32_t>::max() - 3);
	const auto Overflow = SQmVulkanVertexAddress::Split<20>(Last, 4);
	EXPECT_EQ(Overflow.m_BindingOffset, Last);
	EXPECT_EQ(Overflow.m_First, 0);
	const auto Max = SQmVulkanVertexAddress::Split<20>(std::numeric_limits<VkDeviceSize>::max());
	EXPECT_EQ(Max.m_BindingOffset, std::numeric_limits<VkDeviceSize>::max());
	EXPECT_EQ(Max.m_First, 0);
}

TEST(VulkanVertexAddress, QuadChunksSelectTheirOwnParametersAfterRebasing)
{
	for(const bool Textured : {false, true})
	{
		const VkDeviceSize Stride = Textured ? 28 : 20;
		const VkDeviceSize Offset = Textured ? 816 : 576;
		const auto Range = SQmVulkanQuadRange::Make(Offset, Textured, 13, 515);
		ASSERT_TRUE(Range);
		EXPECT_EQ(SQmVulkanQuadRange::Stride(Textured), Stride);
		EXPECT_EQ(Range->m_FirstIndex, 78u);
		EXPECT_EQ(Range->m_FirstParameter, 20);
		EXPECT_EQ(Range->m_Vertices.m_First, 28);
		EXPECT_EQ(Range->m_Vertices.m_BindingOffset, Textured ? 32u : 16u);
		// 着色器在每段内从零取参数。第二段中的第四个四边形须使用本段第三号参数。
		for(const int Corner : {0, 1, 2, 3})
		{
			const int LocalVertex = 4 * (13 + 256 + 3) + Corner;
			const int VertexIndex = LocalVertex + Range->m_Vertices.m_First;
			EXPECT_EQ(VertexIndex / 4 - (Range->m_FirstParameter + 256), 3);
			EXPECT_EQ(Range->m_Vertices.m_BindingOffset + Stride * VertexIndex, Offset + Stride * LocalVertex);
		}
	}
}

TEST(VulkanVertexAddress, InvalidMapRangesAreRejectedAndHugeBasesStayInBytes)
{
	EXPECT_FALSE(SQmVulkanQuadRange::Make(0, true, -1, 1));
	EXPECT_FALSE(SQmVulkanQuadRange::Make(0, true, 0, 0));
	EXPECT_FALSE(SQmVulkanQuadRange::Make(0, false, 1, GRAPHICS_MAX_CONTAINER_QUADS));
	EXPECT_FALSE(SQmVulkanQuadRange::Make(0, false, 0, std::numeric_limits<size_t>::max()));
	EXPECT_TRUE(SQmVulkanQuadRange::Make(0, false, 1, GRAPHICS_MAX_CONTAINER_QUADS - 1));

	constexpr VkDeviceSize Offset = (VkDeviceSize{1} << 31) * 20 - 80;
	const auto Range = SQmVulkanQuadRange::Make(Offset, false, 0, 2);
	ASSERT_TRUE(Range);
	EXPECT_EQ(Range->m_Vertices.m_First, 0);
	EXPECT_EQ(Range->m_Vertices.m_BindingOffset, Offset);
	EXPECT_EQ(Range->m_FirstParameter, 0);
}

TEST(VulkanDrawConstants, SubrangesRespectBothLayoutAndStageVisibility)
{
	CQmVulkanPushState State;
	const auto First = FakeCache<VkPipelineLayout>();
	const auto Second = FakeCache<VkPipelineLayout>(2);
	std::array<uint32_t, 32> aData{};
	constexpr VkShaderStageFlags Both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	EXPECT_TRUE(State.Update(First, Both, 0, sizeof(aData), aData.data()));
	EXPECT_FALSE(State.Update(First, Both, 0, sizeof(aData), aData.data()));
	aData.back() = 3;
	EXPECT_TRUE(State.Update(First, Both, 124, 4, &aData.back()));
	EXPECT_FALSE(State.Update(First, Both, 0, sizeof(aData), aData.data()));
	EXPECT_TRUE(State.Update(First, VK_SHADER_STAGE_VERTEX_BIT, 48, 16, aData.data() + 12));
	EXPECT_FALSE(State.Update(First, Both, 0, 48, aData.data()));
	EXPECT_TRUE(State.Update(First, VK_SHADER_STAGE_FRAGMENT_BIT, 48, 16, aData.data() + 12));
	EXPECT_TRUE(State.Update(Second, Both, 0, 48, aData.data()));
	EXPECT_FALSE(State.Update(Second, Both, 0, 48, aData.data()));
}

TEST(VulkanPipelineLibrary, OptionalPipelineRecognizesNewLocationsOnlyAtInstructionBoundaries)
{
	// 头部和接口注解片段。第二条装饰是 Binding，不属于输入输出位置。
	std::vector<uint32_t> vCode = {0x07230203, 0x00010000, 0, 10, 0,
		0x00040047, 4, 30, 2, 0x00040047, 6, 33, 3};
	EXPECT_TRUE(CQmVulkanPipelineLibrary::HasInterfaceLocation(vCode, 2));
	EXPECT_FALSE(CQmVulkanPipelineLibrary::HasInterfaceLocation(vCode, 3));
	vCode.insert(vCode.end(), {0x00040047, 8, 30, 3});
	EXPECT_TRUE(CQmVulkanPipelineLibrary::HasInterfaceLocation(vCode, 3));
	vCode.resize(vCode.size() - 1);
	EXPECT_FALSE(CQmVulkanPipelineLibrary::HasInterfaceLocation(vCode, 3));
	vCode[5] = 0;
	EXPECT_FALSE(CQmVulkanPipelineLibrary::HasInterfaceLocation(vCode, 2));
	EXPECT_FALSE(CQmVulkanPipelineLibrary::HasInterfaceLocation({}, 0));
}

TEST(VulkanPipelineLibrary, FailedModulesCanBeRetriedAndSharedModulesAreReleasedOnce)
{
	CQmVulkanPipelineLibrary Library;
	int Calls = 0;
	VkShaderModule Module = VK_NULL_HANDLE;
	const auto Create = [&](VkShaderModule &Out) {
		if(++Calls == 1)
			return false;
		Out = FakeCache<VkShaderModule>();
		return true;
	};
	EXPECT_FALSE(Library.Shader("text.vert", Module, Create));
	EXPECT_TRUE(Library.Shader("text.vert", Module, Create));
	VkShaderModule Reused = VK_NULL_HANDLE;
	EXPECT_TRUE(Library.Shader("text.vert", Reused, Create));
	EXPECT_EQ(Module, Reused);
	EXPECT_EQ(Calls, 2);
	int Deleted = 0;
	auto Close = [&]() {
		Library.Clear([](VkPipelineLayout) { ADD_FAILURE(); }, [&](VkShaderModule Handle) {
			EXPECT_EQ(Handle, Module);
			++Deleted;
		});
	};
	Close();
	Close();
	EXPECT_EQ(Deleted, 1);
}

TEST(VulkanPipelineLibrary, LayoutKeyIncludesBindingOrderAndExactPushConstantRanges)
{
	CQmVulkanPipelineLibrary Library;
	unsigned Calls = 0;
	VkPipelineLayout Layout = VK_NULL_HANDLE;
	auto Create = [&](const VkPipelineLayoutCreateInfo &Info, VkPipelineLayout &Out) {
		EXPECT_EQ(Info.pushConstantRangeCount, 1u);
		if(++Calls == 1)
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		Out = FakeCache<VkPipelineLayout>();
		return VK_SUCCESS;
	};
	std::array<VkDescriptorSetLayout, 2> aSets{FakeCache<VkDescriptorSetLayout>(), FakeCache<VkDescriptorSetLayout>(2)};
	VkPushConstantRange aRanges[] = {{VK_SHADER_STAGE_VERTEX_BIT, 0, 16}};
	auto Get = [&]() { return Library.Layout(aSets, aRanges, Layout, Create); };
	EXPECT_EQ(Get(), VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_EQ(Get(), VK_SUCCESS);
	EXPECT_EQ(Get(), VK_SUCCESS);
	EXPECT_EQ(Calls, 2u);
	std::swap(aSets[0], aSets[1]);
	EXPECT_EQ(Get(), VK_SUCCESS);
	aRanges[0].offset = 16;
	EXPECT_EQ(Get(), VK_SUCCESS);
	aRanges[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	EXPECT_EQ(Get(), VK_SUCCESS);
	aRanges[0].size = 32;
	EXPECT_EQ(Get(), VK_SUCCESS);
	EXPECT_EQ(Calls, 6u);
	unsigned Deleted = 0;
	Library.Clear([&](VkPipelineLayout) { ++Deleted; }, [](VkShaderModule) { ADD_FAILURE(); });
	EXPECT_EQ(Deleted, 5u);
}

TEST(VulkanPipelineCache, RejectsWrongDeviceDriverAbiAndIncompletePayload)
{
	using T = CQmVulkanPipelineCache;
	SCacheFixture Fixture;
	const auto Header = T::Describe(Fixture.m_Properties, Fixture.m_vData);
	ASSERT_TRUE(Header);
	std::vector<uint8_t> vFile(sizeof(T::THeader));
	std::memcpy(vFile.data(), Header->data(), vFile.size());
	vFile.insert(vFile.end(), Fixture.m_vData.begin(), Fixture.m_vData.end());
	const auto &Properties = Fixture.m_Properties;
	ASSERT_EQ(T::Decode(Properties, vFile).size(), Fixture.m_vData.size());
	auto Other = Properties;
	++Other.driverVersion;
	EXPECT_TRUE(T::Decode(Other, vFile).empty());
	Other = Properties;
	++Other.deviceID;
	EXPECT_TRUE(T::Decode(Other, vFile).empty());
	Other = Properties;
	++Other.pipelineCacheUUID[0];
	EXPECT_TRUE(T::Decode(Other, vFile).empty());
	vFile[2 * sizeof(uint32_t)] ^= 1;
	EXPECT_TRUE(T::Decode(Properties, vFile).empty());
	vFile[2 * sizeof(uint32_t)] ^= 1;
	vFile.back() ^= 1;
	EXPECT_TRUE(T::Decode(Properties, vFile).empty());
	vFile.pop_back();
	EXPECT_TRUE(T::Decode(Properties, vFile).empty());
	EXPECT_TRUE(T::Decode(Properties, {}).empty());
}

TEST(VulkanPipelineCache, FailedExportRetainsLastCompleteFileAndRejectedDriverDataRetriesEmpty)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_TRUE(pStorage);
	SCacheFixture Fixture;
	const auto &Properties = Fixture.m_Properties;
	CQmVulkanPipelineCache Cache;
	std::vector<size_t> vSizes;
	const auto Create = [&](VkDevice, const VkPipelineCacheCreateInfo *pInfo, const VkAllocationCallbacks *, VkPipelineCache *pCache) {
		vSizes.push_back(pInfo->initialDataSize);
		if(pInfo->initialDataSize)
		{
			if(pInfo->initialDataSize == Fixture.m_vData.size())
				EXPECT_EQ(std::memcmp(pInfo->pInitialData, Fixture.m_vData.data(), Fixture.m_vData.size()), 0);
			return VK_ERROR_INITIALIZATION_FAILED;
		}
		EXPECT_EQ(pInfo->pInitialData, nullptr);
		*pCache = FakeCache<VkPipelineCache>();
		return VK_SUCCESS;
	};
	bool Complete = true;
	const auto Read = [&](VkDevice, VkPipelineCache, size_t *pSize, void *pOut) {
		*pSize = Fixture.m_vData.size();
		if(pOut)
		{
			std::memcpy(pOut, Fixture.m_vData.data(), *pSize);
			if(!Complete)
				return VK_INCOMPLETE;
		}
		return VK_SUCCESS;
	};
	unsigned Closed = 0;
	const auto Destroy = [&](VkDevice, VkPipelineCache, const VkAllocationCallbacks *) { ++Closed; };
	ASSERT_EQ(Cache.Open(*pStorage, VK_NULL_HANDLE, Properties, Create), VK_SUCCESS);
	Cache.Save(*pStorage, VK_NULL_HANDLE, Properties, Read);
	Complete = false;
	Fixture.m_vData.back() ^= 1;
	Cache.Save(*pStorage, VK_NULL_HANDLE, Properties, Read);
	Fixture.m_vData.back() ^= 1;
	Cache.Close(VK_NULL_HANDLE, Destroy);
	Cache.Close(VK_NULL_HANDLE, Destroy);
	EXPECT_EQ(Closed, 1u);
	ASSERT_EQ(Cache.Open(*pStorage, VK_NULL_HANDLE, Properties, Create), VK_SUCCESS);
	EXPECT_EQ(vSizes, (std::vector<size_t>{0, Fixture.m_vData.size(), 0}));
	Cache.Close(VK_NULL_HANDLE, Destroy);
}
