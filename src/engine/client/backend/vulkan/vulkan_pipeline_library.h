#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_PIPELINE_LIBRARY_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_PIPELINE_LIBRARY_H

#include <engine/client/quad_container_render.h>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// 子分配的起点未必是顶点步长的整数倍。只把余数用于绑定，完整顶点位移留给绘制命令。
// 超出有符号顶点索引的地址仍绑定原始字节位置，不能截断大缓冲的高位。
struct SQmVulkanVertexAddress
{
	VkDeviceSize m_BindingOffset;
	int32_t m_First;

	template<uint32_t Stride, uint32_t Group = 1>
	static constexpr SQmVulkanVertexAddress Split(VkDeviceSize Offset, VkDeviceSize LastLocalIndex = 0)
	{
		static_assert(Stride && Group);
		constexpr VkDeviceSize BlockBytes = static_cast<VkDeviceSize>(Stride) * Group;
		constexpr VkDeviceSize MaxIndex = std::numeric_limits<int32_t>::max();
		const VkDeviceSize Blocks = Offset / BlockBytes;
		if(LastLocalIndex > MaxIndex || Blocks > (MaxIndex - LastLocalIndex) / Group)
			return {Offset, 0};
		return {Offset % BlockBytes, static_cast<int32_t>(Blocks * Group)};
	}

	static constexpr uint32_t TileStride(bool Textured)
	{
		return sizeof(float) * 2 + (Textured ? sizeof(uint8_t) * 4 : 0);
	}

	static constexpr SQmVulkanVertexAddress Tiles(VkDeviceSize Offset, bool Textured)
	{
		return Textured ? Split<TileStride(true)>(Offset) : Split<TileStride(false)>(Offset);
	}
};

// 地图着色器由 gl_VertexIndex / 4 得出参数索引。基顶点只按完整四边形平移，
// 参数起点随之移动，索引缓冲起点仍然只由地图内的序号决定。
struct SQmVulkanQuadRange
{
	SQmVulkanVertexAddress m_Vertices;
	uint32_t m_FirstIndex;
	int32_t m_FirstParameter;

	static constexpr uint32_t Stride(bool Textured)
	{
		return sizeof(float) * 4 + sizeof(uint8_t) * 4 + (Textured ? sizeof(float) * 2 : 0);
	}

	static constexpr std::optional<SQmVulkanQuadRange> Make(VkDeviceSize Offset, bool Textured, int First, size_t Count)
	{
		if(First < 0 || !Count || Count > GRAPHICS_MAX_CONTAINER_QUADS || static_cast<size_t>(First) > GRAPHICS_MAX_CONTAINER_QUADS - Count)
			return std::nullopt;
		const VkDeviceSize LastVertex = (static_cast<VkDeviceSize>(First) + Count) * 4 - 1;
		const auto Address = Textured ? SQmVulkanVertexAddress::Split<Stride(true), 4>(Offset, LastVertex) :
					       SQmVulkanVertexAddress::Split<Stride(false), 4>(Offset, LastVertex);
		return SQmVulkanQuadRange{Address, static_cast<uint32_t>(First) * 6u, First + Address.m_First / 4};
	}
};

// 每条命令缓冲独立记住已推送的字节。布局相同的混合与裁剪变体可沿用参数。
// 按 4 字节区分顶点和片元可见范围，重叠写入只使被覆盖的字失效。
class CQmVulkanPushState
{
	VkPipelineLayout m_Layout = VK_NULL_HANDLE;
	std::array<uint8_t, 128> m_aBytes{};
	uint32_t m_Vertex = 0;
	uint32_t m_Fragment = 0;

public:
	bool Update(VkPipelineLayout Layout, VkShaderStageFlags Stages, uint32_t Offset, uint32_t Size, const void *pData)
	{
		if(m_Layout != Layout)
		{
			m_Layout = Layout;
			m_Vertex = m_Fragment = 0;
		}
		if(!Size || (Offset | Size) % 4 || Offset > m_aBytes.size() || Size > m_aBytes.size() - Offset ||
			(Stages & ~(VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)))
		{
			m_Vertex = m_Fragment = 0;
			return true;
		}
		const uint32_t Mask = static_cast<uint32_t>(((uint64_t{1} << (Size / 4)) - 1) << (Offset / 4));
		const uint32_t Vertex = Stages & VK_SHADER_STAGE_VERTEX_BIT ? Mask : 0;
		const uint32_t Fragment = Stages & VK_SHADER_STAGE_FRAGMENT_BIT ? Mask : 0;
		auto *pCached = m_aBytes.data() + Offset;
		if((m_Vertex & Mask) == Vertex && (m_Fragment & Mask) == Fragment && std::memcmp(pCached, pData, Size) == 0)
			return false;
		std::memcpy(pCached, pData, Size);
		m_Vertex = (m_Vertex & ~Mask) | Vertex;
		m_Fragment = (m_Fragment & ~Mask) | Fragment;
		return true;
	}
};

// 模块和布局属于逻辑设备。混合、裁剪、采样数及交换链变化不改变这些对象。
// 仅在主录制线程创建管线时写入，工作线程只接触已发布的句柄。
class CQmVulkanPipelineLibrary
{
	struct SLayout
	{
		std::vector<VkDescriptorSetLayout> m_vSets;
		std::vector<VkPushConstantRange> m_vConstants;
		VkPipelineLayout m_Handle = VK_NULL_HANDLE;

		bool Matches(std::span<const VkDescriptorSetLayout> Sets, std::span<const VkPushConstantRange> Constants) const
		{
			return std::equal(m_vSets.begin(), m_vSets.end(), Sets.begin(), Sets.end()) &&
			       std::equal(m_vConstants.begin(), m_vConstants.end(), Constants.begin(), Constants.end(), [](const auto &A, const auto &B) {
				       return A.stageFlags == B.stageFlags && A.offset == B.offset && A.size == B.size;
			       });
		}
	};
	std::map<std::string, VkShaderModule, std::less<>> m_Shaders;
	std::vector<SLayout> m_vLayouts;

public:
	CQmVulkanPipelineLibrary() = default;
	CQmVulkanPipelineLibrary(const CQmVulkanPipelineLibrary &) = delete;
	CQmVulkanPipelineLibrary &operator=(const CQmVulkanPipelineLibrary &) = delete;

	// 可选管线沿用旧资源名时，仅在创建模块前识别新增的接口位置。
	// SPIR-V 的 OpDecorate %id Location n 固定占四个字，不能误读其他指令的载荷。
	static bool HasInterfaceLocation(std::span<const uint32_t> Code, uint32_t Location)
	{
		constexpr uint32_t MAGIC = 0x07230203;
		constexpr uint32_t OP_DECORATE = 71;
		constexpr uint32_t DECORATION_LOCATION = 30;
		constexpr size_t HEADER_WORDS = 5;
		if(Code.size() < HEADER_WORDS || Code.front() != MAGIC)
			return false;
		bool Found = false;
		for(size_t Index = HEADER_WORDS; Index < Code.size();)
		{
			const uint32_t Instruction = Code[Index];
			const uint32_t Words = Instruction >> 16;
			if(!Words || Words > Code.size() - Index)
				return false;
			if(Words == 4 && (Instruction & 0xffff) == OP_DECORATE &&
				Code[Index + 2] == DECORATION_LOCATION && Code[Index + 3] == Location)
				Found = true;
			Index += Words;
		}
		return Found;
	}

	template<typename F>
	bool Shader(const char *pName, VkShaderModule &Handle, F &&Create)
	{
		auto It = m_Shaders.find(pName);
		if(It == m_Shaders.end())
		{
			// 先准备所有权槽，再向驱动申请资源。未成功的模块下次仍能重试。
			It = m_Shaders.try_emplace(pName, VK_NULL_HANDLE).first;
		}
		if(!It->second)
		{
			VkShaderModule Module = VK_NULL_HANDLE;
			if(!Create(Module))
				return false;
			It->second = Module;
		}
		Handle = It->second;
		return true;
	}

	template<typename F>
	VkResult Layout(std::span<const VkDescriptorSetLayout> Sets, std::span<const VkPushConstantRange> Constants, VkPipelineLayout &Handle, F &&Create)
	{
		for(const auto &Entry : m_vLayouts)
			if(Entry.Matches(Sets, Constants))
			{
				Handle = Entry.m_Handle;
				return VK_SUCCESS;
			}

		SLayout Entry;
		if(!Sets.empty())
			Entry.m_vSets.assign(Sets.begin(), Sets.end());
		if(!Constants.empty())
			Entry.m_vConstants.assign(Constants.begin(), Constants.end());
		m_vLayouts.push_back(std::move(Entry));
		VkPipelineLayoutCreateInfo Info{};
		Info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		Info.setLayoutCount = static_cast<uint32_t>(Sets.size());
		Info.pSetLayouts = Sets.data();
		Info.pushConstantRangeCount = static_cast<uint32_t>(Constants.size());
		Info.pPushConstantRanges = Constants.data();
		VkPipelineLayout NewLayout = VK_NULL_HANDLE;
		const auto Result = Create(Info, NewLayout);
		if(Result == VK_SUCCESS)
			Handle = m_vLayouts.back().m_Handle = NewLayout;
		else
			m_vLayouts.pop_back();
		return Result;
	}

	template<typename FLayout, typename FShader>
	void Clear(FLayout &&DestroyLayout, FShader &&DestroyShader)
	{
		for(const auto &Entry : m_vLayouts)
			DestroyLayout(Entry.m_Handle);
		m_vLayouts.clear();
		for(const auto &Entry : m_Shaders)
			if(Entry.second)
				DestroyShader(Entry.second);
		m_Shaders.clear();
	}
};

#endif
