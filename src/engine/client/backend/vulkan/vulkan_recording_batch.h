#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RECORDING_BATCH_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RECORDING_BATCH_H

#include <engine/graphics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

// 仅用于不读取 gl_VertexIndex 的 prim、prim3d 和 text，且绘制从第一个顶点或索引开始。
// 绑定保留步长内的字节余量，整顶点偏移交给 firstVertex 或 vertexOffset。
struct SVulkanVertexBinding
{
	uint64_t m_ByteOffset;
	int32_t m_FirstVertex;

	template<typename TVertex>
	[[nodiscard]] static constexpr SVulkanVertexBinding ForVertices(uint64_t Offset, uint64_t VertexCount)
	{
		static_assert(std::is_same_v<TVertex, GL_SVertex> || std::is_same_v<TVertex, GL_SVertexTex3DStream>);
		constexpr size_t STRIDE = sizeof(TVertex);
		static_assert(STRIDE == (std::is_same_v<TVertex, GL_SVertex> ? 20 : 24));
		constexpr uint64_t MAX_VERTEX = std::numeric_limits<int32_t>::max();
		const uint64_t First = Offset / STRIDE;
		if(Offset % sizeof(float) != 0 || VertexCount == 0 || First > MAX_VERTEX || VertexCount - 1 > MAX_VERTEX - First)
			return {Offset, 0};
		return {Offset % STRIDE, static_cast<int32_t>(First)};
	}

	[[nodiscard]] static constexpr SVulkanVertexBinding ForText(uint64_t Offset, int IndexCount)
	{
		// 每个字形的六个索引只引用四个顶点。
		if(IndexCount <= 0 || IndexCount % 6 != 0)
			return {Offset, 0};
		return ForVertices<GL_SVertex>(Offset, static_cast<uint64_t>(IndexCount / 6) * 4);
	}
};

// spritemulti 的顶点参数占前 112 字节，最后 16 字节留给片段颜色。
struct SVulkanSpritePush
{
	std::array<float, 8> m_aPos;
	vec2 m_Center;
	vec2 m_Padding;
	std::array<IGraphics::SRenderSpriteInfo, 4> m_aSprites;

	[[nodiscard]] bool TryPack(const std::array<float, 8> &Projection, vec2 Center, std::span<const IGraphics::SRenderSpriteInfo> Sprites)
	{
		if(Sprites.empty() || Sprites.size() > m_aSprites.size())
			return false;
		m_aPos = Projection;
		m_Center = Center;
		m_Padding = vec2(0, 0);
		const auto End = std::copy(Sprites.begin(), Sprites.end(), m_aSprites.begin());
		std::fill(End, m_aSprites.end(), IGraphics::SRenderSpriteInfo{vec2(0, 0), 0.0f, 0.0f});
		return true;
	}
};

static_assert(std::is_trivially_copyable_v<SVulkanSpritePush>);
static_assert(offsetof(SVulkanSpritePush, m_Center) == 32);
static_assert(offsetof(SVulkanSpritePush, m_aSprites) == 48);
static_assert(offsetof(IGraphics::SRenderSpriteInfo, m_Scale) == 8);
static_assert(offsetof(IGraphics::SRenderSpriteInfo, m_Rotation) == 12);
static_assert(sizeof(IGraphics::SRenderSpriteInfo) == 16);
static_assert(sizeof(SVulkanSpritePush) == 112);
static_assert(sizeof(SVulkanSpritePush) + sizeof(ColorRGBA) == 128);

// 每个录制线程在当前命令缓冲内保留两段常量，分别对应投影和非零偏移的颜色。
// 只保存实际写入的字节，局部覆盖和布局变化都不能沿用原值。
template<typename TCommandBuffer, typename TLayout>
class CVulkanDrawConstants
{
	struct SRange
	{
		uint32_t m_Stages = 0;
		uint32_t m_Offset = 0;
		uint32_t m_Size = 0;
		std::array<uint8_t, 48> m_aData{};
	};

	TCommandBuffer m_Buffer{};
	TLayout m_Layout{};
	SRange m_Base;
	SRange m_Extra;

public:
	[[nodiscard]] bool NeedsPush(TCommandBuffer Buffer, TLayout Layout, uint32_t Stages, uint32_t Offset, uint32_t Size, const void *pValues) noexcept
	{
		if(m_Buffer != Buffer || m_Layout != Layout)
		{
			m_Buffer = Buffer;
			m_Layout = Layout;
			m_Base.m_Size = m_Extra.m_Size = 0;
		}
		// 较大的实例数组直接交给驱动，不在热路径额外复制。
		if(Size == 0 || Size > m_Base.m_aData.size())
		{
			if(Offset == 0 || Offset < m_Base.m_Size)
				m_Base.m_Size = 0;
			if(Offset != 0 || Size > m_Extra.m_Offset)
				m_Extra.m_Size = 0;
			return true;
		}
		SRange &Range = Offset == 0 ? m_Base : m_Extra;
		if(Range.m_Size == Size && Range.m_Offset == Offset && Range.m_Stages == Stages &&
			std::memcmp(Range.m_aData.data(), pValues, Size) == 0)
			return false;

		if(Offset == 0 && Size > m_Extra.m_Offset)
			m_Extra.m_Size = 0;
		else if(Offset != 0 && Offset < m_Base.m_Size)
			m_Base.m_Size = 0;
		Range.m_Stages = Stages;
		Range.m_Offset = Offset;
		Range.m_Size = Size;
		std::memcpy(Range.m_aData.data(), pValues, Size);
		return true;
	}
};

// 调用方在整个批次内持有工作线程锁；队列只借用绘制命令，不拥有上传数据。
template<typename TCommand, typename TRecord, typename TFinish, typename TAbort>
void RunVulkanRecordingBatch(std::vector<TCommand> &vCommands, const std::atomic<bool> &HasError, bool &IsRendering, std::condition_variable &Completion, TRecord &&Record, TFinish &&Finish, TAbort &&Abort) noexcept
{
	static_assert(std::is_nothrow_invocable_v<TAbort, bool>);
	static_assert(std::is_nothrow_destructible_v<TCommand>);
	bool Completed = false;
	bool Exception = false;
	try
	{
		bool Recorded = true;
		for(auto &Command : vCommands)
		{
			if(HasError || !Record(Command))
			{
				Recorded = false;
				break;
			}
		}
		if(Recorded && !HasError)
			Completed = Finish();
	}
	catch(...)
	{
		Exception = true;
	}
	if(!Completed)
		Abort(Exception);
	// 完成通知前释放借用；出错的命令和尾部命令都不能再次执行。
	vCommands.clear();
	IsRendering = false;
	Completion.notify_all();
}

#endif
