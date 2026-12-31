#ifndef ENGINE_CLIENT_BACKEND_GRAPHICS_STREAM_RUN_H
#define ENGINE_CLIENT_BACKEND_GRAPHICS_STREAM_RUN_H

#include <engine/client/graphics_threaded.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>

// 绘制状态与上传范围分离。顶点沿用连续区，精灵按批拷贝各自的有效载荷，不跨越不相容的命令。
class CGraphicsStreamRun
{
	using T = CCommandBuffer;
	using TCommand = T::SCommand;
	using TSprite = T::SCommand_RenderQuadContainerEx;

public:
	// Vulkan 和 Metal 的实例号低 11 位覆盖 128 段各 16 个样本的拖影。
	// 高位是该次绘制在共享页中的向量偏移，布局与投影仍由各批次独立解释。
	static constexpr unsigned SPRITE_VECTORS = 512;
	static constexpr unsigned INSTANCE_BITS = 11;
	static_assert(TSprite::MAX_LAYERS * 16 <= (1u << INSTANCE_BITS));
	static_assert(TSprite::SBatch::MAX_UNIT_SPRITES <= (1u << INSTANCE_BITS));
	static_assert(TSprite::MAX_LAYERS * 4 <= SPRITE_VECTORS);

	enum class ELayout
	{
		STANDARD,
		TEXT,
		GLYPH,
		OUTLINE,
		OUTLINE_GROUP,
		SOLID,
		TEX3D,
		SURFACE,
		RING,
		ENTITY,
		ROUNDED,
	};

	struct SProjection
	{
		vec2 m_TopLeft;
		vec2 m_BottomRight;
		bool m_Dither;
		bool operator==(const SProjection &) const = default;
	};

	struct SDraw
	{
		const void *m_pVertices = nullptr;
		ELayout m_Layout = ELayout::STANDARD;
		EPrimitiveType m_Primitive = EPrimitiveType::QUADS;
		unsigned m_Count = 0;
		unsigned m_First = 0;
		size_t m_UploadBytes = 0;
		uint64_t m_CacheKey = 0;

		bool Instanced() const
		{
			return m_Layout == ELayout::RING || m_Layout == ELayout::ENTITY || m_Layout == ELayout::GLYPH ||
			       m_Layout == ELayout::OUTLINE || m_Layout == ELayout::OUTLINE_GROUP || m_Layout == ELayout::ROUNDED;
		}

		// 普通顶点、自由文字和面板网格都由位置、UV 和四个颜色字节组成。用途仅决定各条绘制的绑定。
		bool StandardVertices() const
		{
			return m_Layout == ELayout::STANDARD || m_Layout == ELayout::TEXT || m_Layout == ELayout::SURFACE;
		}

		size_t Stride() const
		{
			if(m_Layout == ELayout::OUTLINE)
				return sizeof(T::SCommand_RenderText::SOutline);
			// 扫描以层计数。组只能整组进入一页，所以起点和总数都能整除四。
			if(m_Layout == ELayout::OUTLINE_GROUP)
				return sizeof(T::SCommand_RenderText::SOutlineGroup) / 4;
			if(m_Layout == ELayout::GLYPH)
				return sizeof(T::SCommand_RenderText::SGlyph);
			if(m_Layout == ELayout::ENTITY)
				return sizeof(T::SCommand_RenderProceduralEntityBatch::SInstance);
			if(m_Layout == ELayout::RING)
				return sizeof(T::SCommand_RenderProceduralRing::SInstance);
			if(m_Layout == ELayout::ROUNDED)
				return sizeof(T::SCommand_RenderRoundedRectSdf::SInstance);
			if(m_Layout == ELayout::SOLID)
				return sizeof(GL_SSolidVertex);
			return m_Layout == ELayout::TEX3D ? sizeof(T::SVertexTex3DStream) : sizeof(T::SVertex);
		}
	};

private:
	uintptr_t m_Base = 0;
	size_t m_Used = 0;
	const TCommand *m_pNext = nullptr;
	const TCommand *m_pAfter = nullptr;
	uintptr_t m_Start = 0;
	bool m_BaseVertex = false;

	const TCommand *m_pNextSprite = nullptr;
	unsigned m_SpriteVector = 0;
	unsigned m_EndVector = 0;

	static std::span<const vec4> Payload(const TSprite::SBatch &Batch)
	{
		if(Batch.m_GridDivisions)
			return {Batch.m_pGridData, Batch.GridVectorCount()};
		return {Batch.m_pLayers, Batch.m_Count * Batch.LayerStride()};
	}

	bool Owns(const vec4 *pData, size_t Bytes) const
	{
		const size_t Offset = reinterpret_cast<uintptr_t>(pData) - m_Base;
		return Offset <= m_Used && Bytes <= m_Used - Offset;
	}

	bool ValidSprite(const TSprite::SBatch *pBatch, unsigned Slots, bool LookAhead) const
	{
		if(!pBatch || !pBatch->m_NumTextures || pBatch->m_NumTextures > Slots || pBatch->m_NumTextures > TSprite::MAX_TEXTURES)
			return false;
		if(pBatch->m_GridDivisions)
		{
			// 预读前先检查头部归属。外部存储仅允许在轮到自身命令时读取。
			return !pBatch->m_pLayers && (!LookAhead || Owns(pBatch->m_pGridData, sizeof(vec4))) &&
			       pBatch->ValidGrid(SPRITE_VECTORS);
		}
		return pBatch->m_pLayers && !pBatch->m_pGridData && !pBatch->m_TrailSteps && !pBatch->m_UnitSprites &&
		       pBatch->m_Count && pBatch->m_Count <= TSprite::MAX_LAYERS;
	}

	static SDraw Vertices(const void *pData, ELayout Layout, EPrimitiveType Type, unsigned Prims)
	{
		const unsigned Width = Type == EPrimitiveType::QUADS ? 4 : Type == EPrimitiveType::TRIANGLES ? 3 : 2;
		if(!pData || !Prims || Prims > T::MAX_VERTICES / Width)
			return {};
		return {pData, Layout, Type, Prims * Width};
	}

	template<typename TDraw>
	static SDraw Standard(const TCommand &Command)
	{
		const auto &Draw = static_cast<const TDraw &>(Command);
		return Vertices(Draw.m_pVertices, ELayout::STANDARD, Draw.m_PrimType, Draw.m_PrimCount);
	}

	template<typename TDraw, ELayout Layout>
	static SDraw Instances(const TCommand &Command)
	{
		const auto &Draw = static_cast<const TDraw &>(Command);
		if(!Draw.m_pInstances || !Draw.m_Count || Draw.m_Count > TDraw::MAX_INSTANCES)
			return {};
		SDraw Result{Draw.m_pInstances, Layout, EPrimitiveType::QUADS, Draw.m_Count};
		if constexpr(std::is_same_v<TDraw, T::SCommand_RenderProceduralEntityBatch>)
			Result.m_CacheKey = Draw.m_CacheKey;
		return Result;
	}

	static SDraw Glyphs(const TCommand &Command)
	{
		if(Command.m_Cmd != T::CMD_RENDER_TEXT)
			return {};
		const auto &Text = static_cast<const T::SCommand_RenderText &>(Command);
		if(!Text.m_pGlyphs || Text.m_pFreeform || Text.HasOutlines() || Text.m_OutlineCount || !Text.m_Grid.m_Words.empty() ||
			Text.m_DrawNum <= 0 || Text.m_DrawNum % 6 || static_cast<unsigned>(Text.m_DrawNum / 6) > T::SCommand_RenderText::MAX_GLYPHS)
			return {};
		return {Text.m_pGlyphs, ELayout::GLYPH, EPrimitiveType::QUADS, static_cast<unsigned>(Text.m_DrawNum / 6)};
	}

	static SDraw Outlines(const TCommand &Command)
	{
		if(Command.m_Cmd != T::CMD_RENDER_TEXT)
			return {};
		const auto &Text = static_cast<const T::SCommand_RenderText &>(Command);
		if(!Text.ValidOutlines() || Text.m_DrawNum <= 0 || Text.m_DrawNum % 6)
			return {};
		if(Text.m_pOutlineGroups)
			return {Text.m_pOutlineGroups, ELayout::OUTLINE_GROUP, EPrimitiveType::QUADS, Text.m_OutlineCount};
		return {Text.m_pOutlines, ELayout::OUTLINE, EPrimitiveType::QUADS, Text.m_OutlineCount};
	}

	static SDraw Describe(const TCommand &Command)
	{
		switch(Command.m_Cmd)
		{
		case T::CMD_RENDER:
		{
			const auto &Draw = static_cast<const T::SCommand_Render &>(Command);
			if(Draw.m_pSolid)
				return Vertices(Draw.m_pSolid, ELayout::SOLID, Draw.m_PrimType, Draw.m_PrimCount);
			return Standard<T::SCommand_Render>(Command);
		}
		case T::CMD_RENDER_TEXT:
		{
			// 对应属性的字节位置都必须匹配，文字才能直接使用普通顶点的上传区。
			static_assert(sizeof(STextCharQuad) == 4 * sizeof(T::SVertex));
			static_assert(offsetof(STextCharQuadVertex, m_X) == offsetof(T::SVertex, m_Pos));
			static_assert(offsetof(STextCharQuadVertex, m_U) == offsetof(T::SVertex, m_Tex));
			static_assert(offsetof(STextCharQuadVertex, m_Color) == offsetof(T::SVertex, m_Color));
			const auto &Draw = static_cast<const T::SCommand_RenderText &>(Command);
			if(Draw.m_pGlyphs || Draw.HasOutlines() || Draw.m_DrawNum <= 0 || Draw.m_DrawNum % 6)
				return {};
			return Vertices(Draw.m_pFreeform, ELayout::TEXT, EPrimitiveType::QUADS, static_cast<unsigned>(Draw.m_DrawNum / 6));
		}
		case T::CMD_RENDER_TEX3D:
		{
			const auto &Draw = static_cast<const T::SCommand_RenderTex3D &>(Command);
			return Vertices(Draw.m_pVertices, ELayout::TEX3D, Draw.m_PrimType, Draw.m_PrimCount);
		}
		case T::CMD_RENDER_TARGET_DRAW:
		{
			const auto &Draw = static_cast<const T::SCommand_RenderTarget_Draw &>(Command);
			if(!Draw.Indexed())
				return Standard<T::SCommand_RenderTarget_Draw>(Command);
			const auto &Layout = material::surface::Layout(Draw.m_Pattern);
			if(!Draw.m_pVertices || Draw.m_PrimCount % Layout.m_Quads || Draw.m_PrimCount > Layout.m_Quads * material::surface::MAX_BATCH)
				return {};
			return {Draw.m_pVertices, ELayout::SURFACE, EPrimitiveType::QUADS, Draw.VertexCount()};
		}
		case T::CMD_RENDER_MEDIA_ISLAND_SDF: return Standard<T::SCommand_RenderMediaIslandSdf>(Command);
		case T::CMD_RENDER_PROCEDURAL_RING: return Instances<T::SCommand_RenderProceduralRing, ELayout::RING>(Command);
		case T::CMD_RENDER_PROCEDURAL_ENTITY_BATCH: return Instances<T::SCommand_RenderProceduralEntityBatch, ELayout::ENTITY>(Command);
		default: return {};
		}
	}

public:
	// 支持基顶点时，索引可以从连续区的任意顶点开始。其他后端仍需按四边形定位索引。
	void Begin(const T &Buffer, bool BaseVertex = false)
	{
		m_BaseVertex = BaseVertex;
		m_Base = reinterpret_cast<uintptr_t>(Buffer.m_DataBuffer.DataPtr());
		m_Used = Buffer.m_DataBuffer.DataUsed();
		Discard();
	}

	void Discard() { m_pNext = m_pAfter = m_pNextSprite = nullptr; }

	// 整图、裁切图、粒子和材质网格能顺序写入同一设备区间。只共享数据上传，
	// 保留各命令的纹理槽、拓扑、裁剪与混合顺序，且不跨录制线程的终点。
	template<typename TReserve>
	std::optional<unsigned> UploadSprites(const TSprite &Command, const TCommand *pEnd, unsigned Slots, TReserve Reserve)
	{
		const auto *pBatch = Command.m_pBatch;
		if(!ValidSprite(pBatch, Slots, false))
			return std::nullopt;

		// 纹理在执行前失效时，未绘制命令的实例数据也占有原定的位置。
		while(m_pNextSprite)
		{
			const auto *pCurrent = static_cast<const TSprite *>(m_pNextSprite);
			const unsigned First = m_SpriteVector << INSTANCE_BITS;
			m_SpriteVector += static_cast<unsigned>(Payload(*pCurrent->m_pBatch).size());
			m_pNextSprite = m_SpriteVector < m_EndVector ? pCurrent->m_pNext : nullptr;
			if(pCurrent == &Command)
				return First;
		}

		const auto First = Payload(*pBatch);
		const TCommand *pAfter = Command.m_pNext;
		size_t Vectors = First.size();
		if(pAfter && pAfter != pEnd && Owns(First.data(), First.size_bytes()))
		{
			while(pAfter && pAfter != pEnd && pAfter->m_Cmd == T::CMD_RENDER_QUAD_CONTAINER_EX && Vectors < SPRITE_VECTORS)
			{
				const auto *pNext = static_cast<const TSprite *>(pAfter)->m_pBatch;
				if(!ValidSprite(pNext, Slots, true))
					break;
				const auto Data = Payload(*pNext);
				if(Data.size() > SPRITE_VECTORS - Vectors || !Owns(Data.data(), Data.size_bytes()))
					break;
				Vectors += Data.size();
				pAfter = pAfter->m_pNext;
			}
		}
		uint8_t *pDestination = Reserve(Vectors * sizeof(vec4));
		if(!pDestination)
			return std::nullopt;
		for(const TCommand *p = &Command; p != pAfter; p = p->m_pNext)
		{
			const auto Data = Payload(*static_cast<const TSprite *>(p)->m_pBatch);
			std::memcpy(pDestination, Data.data(), Data.size_bytes());
			pDestination += Data.size_bytes();
		}
		m_SpriteVector = static_cast<unsigned>(First.size());
		m_EndVector = static_cast<unsigned>(Vectors);
		m_pNextSprite = pAfter == Command.m_pNext ? nullptr : Command.m_pNext;
		return 0u;
	}

	// 不支持首实例偏移的后端只能合并顶点上传。独立实例批次必须从各自的零地址开始。
	template<bool InstanceOffsets = false, size_t TextHeaderBytes = 0, size_t Alignment = 1>
	SDraw Take(const TCommand &Command)
	{
		return Scan<InstanceOffsets, Describe, TextHeaderBytes, Alignment>(Command, [](const TCommand &) { return true; });
	}

	// 多线程录制时，连续地址不代表同一个线程拥有后续命令。
	template<bool InstanceOffsets = false, typename TInclude>
	SDraw Take(const TCommand &Command, TInclude &&Include)
	{
		return Scan<InstanceOffsets, Describe>(Command, Include);
	}

	// 圆角的两种着色器使用相同的实例数组。仅支持首实例偏移的后端主动选择此路径，
	// 纹理、裁剪和投影仍随各自的绘制命令提交。
	SDraw TakeRounded(const T::SCommand_RenderRoundedRectSdf &Command, const TCommand *pEnd, bool TexturedPipeline)
	{
		using TRect = T::SCommand_RenderRoundedRectSdf;
		const auto Include = [pEnd, TexturedPipeline](const TCommand &Next) {
			if(&Next == pEnd || Next.m_Cmd != TRect::COMMAND)
				return false;
			const auto &Rect = static_cast<const TRect &>(Next);
			return !Rect.m_Textured || (TexturedPipeline && Rect.m_State.m_Texture >= 0);
		};
		if(!Include(Command))
			return {};
		return Scan<true, Instances<TRect, ELayout::ROUNDED>>(Command, Include, TRect::MAX_INSTANCES);
	}

	// 字形、描边分别按实例计偏移，四角文字按顶点计。只共享源数据，各次绘制的颜色、裁剪、投影仍然独立。
	template<size_t HeaderBytes = 0, size_t Alignment = 1>
	SDraw TakeText(const T::SCommand_RenderText &Command, const TCommand *pEnd = nullptr, unsigned OutlineLimit = T::SCommand_RenderText::MAX_OUTLINES)
	{
		const auto Include = [pEnd](const TCommand &Next) { return &Next != pEnd; };
		if(Command.HasOutlines() || Command.m_OutlineCount)
		{
			if(Command.m_OutlineCount > OutlineLimit)
				return {};
			return Scan<true, Outlines>(Command, Include, OutlineLimit);
		}
		if(Command.m_pGlyphs)
			return Scan<true, Glyphs, HeaderBytes, Alignment>(Command, Include, T::SCommand_RenderText::MAX_GLYPHS);
		return Scan<true, Describe, HeaderBytes, Alignment>(Command, Include);
	}

private:
	template<bool InstanceOffsets, auto Read, size_t HeaderBytes = 0, size_t Alignment = 1, typename TInclude>
	SDraw Scan(const TCommand &Command, TInclude &&Include, unsigned InstanceLimit = T::MAX_VERTICES / 4)
	{
		static_assert(Alignment > 0 && (Alignment & (Alignment - 1)) == 0);
		SDraw Draw = Read(Command);
		if(!Draw.m_Count)
			return Draw;
		const uintptr_t Address = reinterpret_cast<uintptr_t>(Draw.m_pVertices);
		const size_t Stride = Draw.Stride();
		// 缺失贴图或着色器会跳过部分绘制。沿同一段向前定位，避免反复扫描整段。
		while(m_pNext != m_pAfter)
		{
			const auto *pCurrent = m_pNext;
			m_pNext = pCurrent->m_pNext;
			if(pCurrent == &Command)
			{
				Draw.m_First = static_cast<unsigned>((Address - m_Start) / Stride);
				return Draw;
			}
		}

		Draw.m_UploadBytes = Draw.m_Count * Stride;
		const size_t Offset = Address - m_Base;
		if(Draw.m_CacheKey || (!m_BaseVertex && Draw.m_Layout == ELayout::SURFACE) || (!InstanceOffsets && Draw.Instanced()) || !Command.m_pNext || Offset > m_Used || Draw.m_UploadBytes > m_Used - Offset)
			return Draw;
		// 各管线的实例数组有独立上限，连续的数据也不能越过它。
		const unsigned Limit = Draw.Instanced() ? InstanceLimit : T::MAX_VERTICES;
		unsigned Total = Draw.m_Count;
		auto *pNext = Command.m_pNext;
		while(pNext && Total < Limit && Include(*pNext))
		{
			const SDraw Next = Read(*pNext);
			if(reinterpret_cast<uintptr_t>(Next.m_pVertices) != Address + Draw.m_UploadBytes)
			{
				// 分离的背景裁剪区重复引用同一份帧内网格。各次绘制从原点取数，
				// 不推进上传尾地址，后面紧邻的独立顶点仍可接在这段之后。
				if(Command.m_Cmd != T::CMD_RENDER_TARGET_DRAW || pNext->m_Cmd != Command.m_Cmd ||
					Next.m_pVertices != Draw.m_pVertices || Next.m_Layout != Draw.m_Layout || Next.m_Count != Draw.m_Count)
					break;
				pNext = pNext->m_pNext;
				continue;
			}
			if(!Next.m_Count || Next.m_CacheKey || Next.m_Count > Limit - Total ||
				(Next.m_Layout != Draw.m_Layout && !(Draw.StandardVertices() && Next.StandardVertices())) ||
				(!m_BaseVertex && (Next.m_Layout == ELayout::SURFACE || (!Draw.Instanced() && Next.m_Primitive == EPrimitiveType::QUADS && Total % 4 != 0))) ||
				Next.m_Count * Stride > m_Used - Offset - Draw.m_UploadBytes)
				break;
			const size_t Bytes = Next.m_Count * Stride;
			if constexpr(Alignment > 1)
			{
				// Metal 文字常量在顶点之前，普通常量单独对齐。若合并会比各自上传多占一块，则在这里断开。
				if(Next.m_Layout == ELayout::TEXT || Next.m_Layout == ELayout::GLYPH)
				{
					const auto Align = [](size_t Size) { return (Size + Alignment - 1) & ~(Alignment - 1); };
					const size_t Current = Draw.m_UploadBytes + (Draw.m_Layout == ELayout::TEXT || Draw.m_Layout == ELayout::GLYPH ? HeaderBytes : 0);
					if(Align(Current + Bytes) + Align(HeaderBytes) > Align(Current) + Align(HeaderBytes + Bytes))
						break;
				}
			}
			Total += Next.m_Count;
			Draw.m_UploadBytes += Bytes;
			pNext = pNext->m_pNext;
		}
		m_Start = Address;
		m_pNext = Command.m_pNext;
		m_pAfter = pNext;
		return Draw;
	}
};

#endif
