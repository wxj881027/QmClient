#include <engine/client/backend/graphics_stream_run.h>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <type_traits>

namespace
{
	using T = CCommandBuffer;
	using ELayout = CGraphicsStreamRun::ELayout;

	template<typename TCommand>
	bool Record(T &Buffer, TCommand &Command, unsigned Count)
	{
		using TVertex = std::remove_pointer_t<decltype(Command.m_pVertices)>;
		Command.m_pVertices = static_cast<TVertex *>(Buffer.m_DataBuffer.Alloc(Count * sizeof(TVertex), alignof(TVertex)));
		return Command.m_pVertices && Buffer.AddCommandUnsafe(Command);
	}

	using TSprite = T::SCommand_RenderQuadContainerEx;
	using TBatch = TSprite::SBatch;

	bool RecordLayers(T &Buffer, unsigned Count, int Texture, bool Cropped = false)
	{
		TSprite Command;
		Command.m_State.m_BlendMode = Texture == 1 ? EBlendMode::ALPHA : EBlendMode::NONE;
		Command.m_State.m_Texture = Texture;
		Command.m_State.m_ClipEnable = Texture == 2;
		Command.m_DrawNum = 6;
		void *pData = Buffer.m_DataBuffer.Alloc(sizeof(TBatch) + Count * (Cropped ? 4u : 3u) * sizeof(vec4), alignof(TBatch));
		if(!pData)
			return false;
		auto *pBatch = new(pData) TBatch{};
		Command.m_pBatch = pBatch;
		pBatch->m_ExplicitUv = Cropped;
		pBatch->m_pLayers = reinterpret_cast<vec4 *>(pBatch + 1);
		pBatch->m_aTextures[0] = Texture;
		pBatch->m_NumTextures = 1;
		pBatch->m_Count = Count;
		for(unsigned i = 0; i < Count; ++i)
		{
			pBatch->WriteLayer(i, {{1.f, 1.f, static_cast<float>(Texture), static_cast<float>(i)}, {0.5f, 0.5f, 0.f, 0.f},
						    {0.f, 0.f, Cropped ? 0.75f : 1.f, 1.f}, {0.2f, 0.3f, 0.4f, 0.5f}});
		}
		return Buffer.AddCommandUnsafe(Command);
	}

	bool RecordMaterial(T &Buffer, unsigned Count, unsigned TrailSteps)
	{
		TSprite Command;
		Command.m_State.m_Texture = 4;
		TBatch Layout{};
		Layout.m_NumTextures = 1;
		Layout.m_aTextures[0] = 4;
		Layout.m_GridDivisions = 1;
		Layout.m_Count = Count;
		Layout.m_UnitSprites = TrailSteps == 0;
		Layout.m_TrailSteps = TrailSteps;
		Layout.m_NumProjections = Layout.m_UnitSprites ? 0 : 1;
		void *pData = Buffer.m_DataBuffer.Alloc(sizeof(TBatch) + Layout.GridVectorCount() * sizeof(vec4), alignof(TBatch));
		if(!pData)
			return false;
		auto *pBatch = new(pData) TBatch(Layout);
		Command.m_pBatch = pBatch;
		auto *pVectors = pBatch->m_pGridData = reinterpret_cast<vec4 *>(pBatch + 1);
		pVectors[0] = vec4(1, static_cast<float>(TrailSteps), Layout.GridSampling(), Layout.GridHeader());
		for(unsigned i = 1; i < Layout.GridVectorCount(); ++i)
			pVectors[i] = vec4(2, 3, static_cast<float>(i), 0);
		return Buffer.AddCommandUnsafe(Command);
	}

	const TSprite &Sprite(const T::SCommand *p) { return *static_cast<const TSprite *>(p); }

	struct SLayerStorage
	{
		std::array<uint8_t, TSprite::MAX_LAYERS * 4 * sizeof(vec4)> m_aBytes{};
		size_t m_Used = 0;
		unsigned m_Requests = 0;
		uint8_t *Reserve(size_t Bytes)
		{
			++m_Requests;
			m_Used = Bytes;
			return Bytes <= m_aBytes.size() ? m_aBytes.data() : nullptr;
		}
	};

	using TText = T::SCommand_RenderText;
	bool RecordGlyphs(T &Buffer, unsigned Count, float Tint = 1.f)
	{
		TText Cmd;
		Cmd.m_DrawNum = static_cast<int>(Count * 6);
		Cmd.m_TextColor = ColorRGBA(Tint, 0.f, 0.f, 1.f);
		Cmd.m_State.m_ScreenBR = vec2(100.f * Tint, 100.f);
		Cmd.m_pGlyphs = static_cast<TText::SGlyph *>(Buffer.m_DataBuffer.Alloc(Count * sizeof(TText::SGlyph), alignof(TText::SGlyph)));
		return Cmd.m_pGlyphs && Buffer.AddCommandUnsafe(Cmd);
	}

	bool RecordOutlines(T &Buffer, unsigned Count, int Container, bool Body, bool Grouped = false)
	{
		TText Cmd;
		Cmd.m_DrawNum = 6;
		Cmd.m_BufferContainerIndex = Container;
		Cmd.m_State.m_BlendMode = EBlendMode::ALPHA;
		Cmd.m_BodyAfterOutlines = Body;
		Cmd.m_OutlineCount = Count;
		if(Grouped)
		{
			Cmd.m_pOutlineGroups = static_cast<TText::SOutlineGroup *>(Buffer.m_DataBuffer.Alloc(((Count + 3) / 4) * sizeof(TText::SOutlineGroup), alignof(TText::SOutlineGroup)));
			return Cmd.m_pOutlineGroups && Buffer.AddCommandUnsafe(Cmd);
		}
		Cmd.m_pOutlines = static_cast<TText::SOutline *>(Buffer.m_DataBuffer.Alloc(Count * sizeof(TText::SOutline), alignof(TText::SOutline)));
		return Cmd.m_pOutlines && Buffer.AddCommandUnsafe(Cmd);
	}

	const TText &Text(const T::SCommand *pCommand)
	{
		return *static_cast<const TText *>(pCommand);
	}

	using TRect = T::SCommand_RenderRoundedRectSdf;
	bool RecordRounded(T &Buffer, unsigned Count, int Texture = -1)
	{
		TRect Cmd;
		Cmd.m_Count = Count;
		Cmd.m_Textured = Texture >= 0;
		Cmd.m_State.m_Texture = Texture;
		Cmd.m_State.m_ClipEnable = Count > 1;
		Cmd.m_State.m_ScreenBR = vec2(100.f, 100.f * Count);
		return Buffer.TryRecord(Cmd, Count * sizeof(TRect::SInstance), [&](void *pData) {
			Cmd.m_pInstances = static_cast<TRect::SInstance *>(pData);
		});
	}

	const TRect &Rounded(const T::SCommand *pCommand)
	{
		return *static_cast<const TRect *>(pCommand);
	}

	T::SCommand_Render Quad(int Texture = -1)
	{
		T::SCommand_Render Cmd{};
		Cmd.m_PrimType = EPrimitiveType::QUADS;
		Cmd.m_PrimCount = 1;
		Cmd.m_State.m_Texture = Texture;
		return Cmd;
	}
}

TEST(GraphicsLayerRun, PacksOnlyPayloadAndKeepsTheFirstInstanceAfterSkippedLayers)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordLayers(Buffer, 2, 1));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2));
	ASSERT_TRUE(RecordLayers(Buffer, 4, 3));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	const auto *p = Buffer.Head();
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 9 * 3 * sizeof(vec4));
	size_t Start = 0;
	for(const auto *pLayer = p; pLayer; pLayer = pLayer->m_pNext)
	{
		const auto &Batch = *Sprite(pLayer).m_pBatch;
		EXPECT_EQ(std::memcmp(Storage.m_aBytes.data() + Start, Batch.m_pLayers, Batch.LayerBytes()), 0);
		Start += Batch.LayerBytes();
	}
	p = p->m_pNext->m_pNext;
	EXPECT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), (5u * 3) << CGraphicsStreamRun::INSTANCE_BITS);
	EXPECT_EQ(Storage.m_Requests, 1u);
	EXPECT_EQ(Sprite(p).m_pBatch->m_aTextures[0], 3);
}

TEST(GraphicsLayerRun, MixedSpritesKeepEachFormatMarkerAndMaterialHeaderInOneUpload)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordLayers(Buffer, 2, 1));
	ASSERT_TRUE(RecordMaterial(Buffer, 3, 0));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2, true));
	ASSERT_TRUE(RecordMaterial(Buffer, 2, 16));
	ASSERT_TRUE(RecordLayers(Buffer, 1, 4));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	unsigned Start = 0;
	for(auto *p = Buffer.Head(); p; p = p->m_pNext)
	{
		const auto &Batch = *Sprite(p).m_pBatch;
		const auto First = Run.UploadSprites(Sprite(p), nullptr, 7, Reserve);
		ASSERT_TRUE(First.has_value());
		EXPECT_EQ(*First, Start << CGraphicsStreamRun::INSTANCE_BITS);
		// 最后一个实际实例也必须落在同一批内，不能进位到下一个头部。
		EXPECT_EQ((*First + Batch.GridInstanceCount() - 1) >> CGraphicsStreamRun::INSTANCE_BITS, Start);
		const vec4 *pInput = Batch.m_GridDivisions ? Batch.m_pGridData : Batch.m_pLayers;
		const unsigned Vectors = Batch.m_GridDivisions ? Batch.GridVectorCount() : Batch.m_Count * Batch.LayerStride();
		ASSERT_LE((Start + Vectors) * sizeof(vec4), Storage.m_Used);
		EXPECT_EQ(std::memcmp(Storage.m_aBytes.data() + Start * sizeof(vec4), pInput, Vectors * sizeof(vec4)), 0);
		Start += Vectors;
	}
	EXPECT_EQ(Storage.m_Used, Start * sizeof(vec4));
	EXPECT_EQ(Storage.m_Requests, 1u);
}

TEST(GraphicsLayerRun, MixedRunEndsBeforeInvalidGridAndSkipsAnUnboundTexture)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordLayers(Buffer, 2, 1));
	ASSERT_TRUE(RecordMaterial(Buffer, 2, 16));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2, true));
	ASSERT_TRUE(RecordMaterial(Buffer, 1, 0));
	auto *p = Buffer.Head();
	auto *pCropped = p->m_pNext->m_pNext;
	auto *pInvalid = pCropped->m_pNext;
	Sprite(pInvalid).m_pBatch->m_pGridData[0].z = -1.f;
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	const unsigned Start = 6 + Sprite(p->m_pNext).m_pBatch->GridVectorCount();
	EXPECT_EQ(Storage.m_Used, (Start + 12) * sizeof(vec4));
	EXPECT_EQ(Run.UploadSprites(Sprite(pCropped), nullptr, 7, Reserve), Start << CGraphicsStreamRun::INSTANCE_BITS);
	EXPECT_FALSE(Run.UploadSprites(Sprite(pInvalid), nullptr, 7, Reserve));
	EXPECT_EQ(Storage.m_Requests, 1u);
}

TEST(GraphicsLayerRun, AFullPageOfUnitSpritesCannotAbsorbTheNextDraw)
{
	T Buffer(4096, 16384);
	ASSERT_TRUE(RecordMaterial(Buffer, TBatch::MAX_UNIT_SPRITES, 0));
	ASSERT_TRUE(RecordLayers(Buffer, 2, 2));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	auto *p = Buffer.Head();
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, CGraphicsStreamRun::SPRITE_VECTORS * sizeof(vec4));
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 6 * sizeof(vec4));
	EXPECT_EQ(Storage.m_Requests, 2u);
}

TEST(GraphicsLayerRun, RespectsShaderLimitAndRecordingLaneBoundary)
{
	T Buffer(4096, 16384);
	ASSERT_TRUE(RecordLayers(Buffer, 125, 1, true));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2, true));
	ASSERT_TRUE(RecordLayers(Buffer, 1, 3, true));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	auto *p = Buffer.Head();
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 128 * 4 * sizeof(vec4));
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), (125u * 4) << CGraphicsStreamRun::INSTANCE_BITS);
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 4 * sizeof(vec4));
	EXPECT_EQ(Storage.m_Requests, 2u);

	Run.Begin(Buffer);
	ASSERT_EQ(Run.UploadSprites(Sprite(p), p->m_pNext, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 125 * 4 * sizeof(vec4));
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 4 * 4 * sizeof(vec4));
	EXPECT_EQ(Storage.m_Requests, 4u);
}

TEST(GraphicsLayerRun, InsufficientSlotsAndExternalPayloadsEndTheUpload)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordLayers(Buffer, 2, 1));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2));
	ASSERT_TRUE(RecordLayers(Buffer, 1, 3));
	auto *p = Buffer.Head();
	auto *pSecond = Sprite(p->m_pNext).m_pBatch;
	pSecond->m_NumTextures = 2;
	pSecond->m_aTextures[1] = 4;
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 1, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 2 * 3 * sizeof(vec4));
	EXPECT_FALSE(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 1, Reserve));
	EXPECT_EQ(Storage.m_Requests, 1u);

	std::array<vec4, 9> aExternal;
	std::memcpy(aExternal.data(), pSecond->m_pLayers, pSecond->LayerBytes());
	pSecond->m_pLayers = aExternal.data();
	Run.Begin(Buffer);
	ASSERT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 2 * 3 * sizeof(vec4));
	ASSERT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 3 * 3 * sizeof(vec4));
	EXPECT_EQ(std::memcmp(Storage.m_aBytes.data(), aExternal.data(), pSecond->LayerBytes()), 0);
	EXPECT_EQ(Storage.m_Requests, 3u);
}

TEST(GraphicsLayerRun, AFailedAllocationOrNewSubmissionCannotReuseTheLastDeviceSlice)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordLayers(Buffer, 2, 1));
	ASSERT_TRUE(RecordLayers(Buffer, 3, 2));
	auto *p = Buffer.Head();
	CGraphicsStreamRun Run;
	Run.Begin(Buffer);
	SLayerStorage Storage;
	const auto Reserve = [&](size_t Bytes) { return Storage.Reserve(Bytes); };
	EXPECT_FALSE(Run.UploadSprites(Sprite(p), nullptr, 7, [](size_t) -> uint8_t * { return nullptr; }));
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 3 * 3 * sizeof(vec4));
	EXPECT_EQ(Run.UploadSprites(Sprite(p), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Used, 5 * 3 * sizeof(vec4));
	Run.Begin(Buffer);
	EXPECT_EQ(Run.UploadSprites(Sprite(p->m_pNext), nullptr, 7, Reserve), 0u);
	EXPECT_EQ(Storage.m_Requests, 3u);
}

TEST(GraphicsStreamRun, DifferentTexturesAndProgramsShareOnlyVertexUpload)
{
	T Buffer(8192, 4096);
	auto First = Quad(2);
	auto Last = Quad(7);
	T::SCommand_RenderMediaIslandSdf Island;
	T::SCommand_RenderTarget_Draw Target;
	Target.m_PrimCount = 2;
	ASSERT_TRUE(Record(Buffer, First, 4));
	ASSERT_TRUE(Record(Buffer, Island, 4));
	ASSERT_TRUE(Record(Buffer, Target, 8));
	ASSERT_TRUE(Record(Buffer, Last, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	const auto Start = Stream.Take(*p);
	EXPECT_EQ(Start.m_UploadBytes, 20 * sizeof(T::SVertex));
	EXPECT_EQ(Start.m_pVertices, First.m_pVertices);
	EXPECT_EQ(Start.m_First, 0u);
	// 中间的绘制不可用，后端直接跳过，下一次绘制仍使用正确的起始索引。
	p = p->m_pNext->m_pNext;
	const auto Next = Stream.Take(*p);
	EXPECT_EQ(Next.m_UploadBytes, 0u);
	EXPECT_EQ(Next.m_Count, 8u);
	EXPECT_EQ(Next.m_First, 8u);
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 16u);
}

TEST(GraphicsStreamRun, FreeformTextSharesOrdinaryVerticesAcrossTintsAndStopsAtPackedGlyphs)
{
	T Buffer(8192, 4096);
	const auto Add = [&](float Tint, unsigned Quads) {
		TText Cmd;
		Cmd.m_TextColor = ColorRGBA(Tint, 1.f, 0.f, 0.5f);
		Cmd.m_DrawNum = static_cast<int>(Quads * 6);
		Cmd.m_pFreeform = static_cast<STextCharQuad *>(Buffer.m_DataBuffer.Alloc(Quads * sizeof(STextCharQuad), alignof(STextCharQuad)));
		return Cmd.m_pFreeform && Buffer.AddCommandUnsafe(Cmd);
	};
	auto Primitive = Quad();
	ASSERT_TRUE(Record(Buffer, Primitive, 4));
	ASSERT_TRUE(Add(1.f, 2));
	ASSERT_TRUE(Add(0.5f, 3));
	TText Packed;
	TText::SGlyph Glyph{};
	Packed.m_DrawNum = 6;
	Packed.m_pGlyphs = &Glyph;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Packed));
	ASSERT_TRUE(Add(0.f, 1));

	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex) + 5 * sizeof(STextCharQuad));
	p = p->m_pNext;
	const auto First = Stream.Take(*p);
	EXPECT_EQ(First.m_Layout, ELayout::TEXT);
	EXPECT_EQ(First.m_First, 4u);
	EXPECT_EQ(First.m_Count, 8u);
	EXPECT_EQ(First.m_UploadBytes, 0u);
	p = p->m_pNext;
	const auto Second = Stream.Take(*p);
	EXPECT_EQ(Second.m_First, 12u);
	EXPECT_EQ(Second.m_Count, 12u);
	EXPECT_EQ(Second.m_UploadBytes, 0u);
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_Count, 0u);
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, sizeof(STextCharQuad));
}

TEST(GraphicsStreamRun, PackedGlyphsShareDataAcrossTintsAndKeepOffsetsAfterSkippedDraws)
{
	T Buffer(8192, 4096);
	ASSERT_TRUE(RecordGlyphs(Buffer, 2));
	ASSERT_TRUE(RecordGlyphs(Buffer, 3, 0.75f));
	ASSERT_TRUE(RecordGlyphs(Buffer, 4, 0.5f));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	const auto First = Stream.TakeText(Text(p));
	EXPECT_EQ(First.m_Layout, ELayout::GLYPH);
	EXPECT_TRUE(First.Instanced());
	EXPECT_EQ(First.Stride(), sizeof(TText::SGlyph));
	EXPECT_EQ(First.m_Count, 2u);
	EXPECT_EQ(First.m_UploadBytes, 9 * sizeof(TText::SGlyph));
	const auto Last = Stream.TakeText(Text(p->m_pNext->m_pNext));
	EXPECT_EQ(Last.m_UploadBytes, 0u);
	EXPECT_EQ(Last.m_First, 5u);
	EXPECT_EQ(Last.m_Count, 4u);
	EXPECT_EQ(Last.m_pVertices, static_cast<const TText::SGlyph *>(First.m_pVertices) + 5);
}

TEST(GraphicsStreamRun, PackedGlyphRunsStopAtTheShaderArrayBoundary)
{
	T Buffer(8192, 16384);
	ASSERT_TRUE(RecordGlyphs(Buffer, 120));
	ASSERT_TRUE(RecordGlyphs(Buffer, 8));
	ASSERT_TRUE(RecordGlyphs(Buffer, 1));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	EXPECT_EQ(Stream.TakeText(Text(p)).m_UploadBytes, TText::MAX_GLYPHS * sizeof(TText::SGlyph));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext)).m_First, 120u);
	const auto Next = Stream.TakeText(Text(p->m_pNext->m_pNext));
	EXPECT_EQ(Next.m_First, 0u);
	EXPECT_EQ(Next.m_UploadBytes, sizeof(TText::SGlyph));
}

TEST(GraphicsStreamRun, GlyphUploadStopsAtRecordingLaneAndRestartsAfterAllocationFailure)
{
	T Buffer(8192, 4096);
	ASSERT_TRUE(RecordGlyphs(Buffer, 2));
	ASSERT_TRUE(RecordGlyphs(Buffer, 3));
	ASSERT_TRUE(RecordGlyphs(Buffer, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	const auto *pOtherLane = p->m_pNext->m_pNext;
	EXPECT_EQ(Stream.TakeText(Text(p), pOtherLane).m_UploadBytes, 5 * sizeof(TText::SGlyph));
	Stream.Discard();
	const auto Retry = Stream.TakeText(Text(p->m_pNext), pOtherLane);
	EXPECT_EQ(Retry.m_First, 0u);
	EXPECT_EQ(Retry.m_UploadBytes, 3 * sizeof(TText::SGlyph));
	EXPECT_EQ(Stream.TakeText(Text(pOtherLane)).m_UploadBytes, 4 * sizeof(TText::SGlyph));
}

TEST(GraphicsStreamRun, MetalTextKeepsShortGlyphsInTheConstantPadding)
{
	T Buffer(8192, 4096);
	ASSERT_TRUE(RecordGlyphs(Buffer, 3));
	ASSERT_TRUE(RecordGlyphs(Buffer, 3));
	ASSERT_TRUE(RecordGlyphs(Buffer, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	// 每条命令的 112 字节常量和三个字形刚好填满 256 字节，合并前两条会多占一块。
	const auto First = Stream.TakeText<112, 256>(Text(p));
	const auto Second = Stream.TakeText<112, 256>(Text(p->m_pNext));
	const auto Third = Stream.TakeText<112, 256>(Text(p->m_pNext->m_pNext));
	EXPECT_EQ(First.m_UploadBytes, 3 * sizeof(TText::SGlyph));
	EXPECT_EQ(Second.m_UploadBytes, 7 * sizeof(TText::SGlyph));
	EXPECT_EQ(Third.m_UploadBytes, 0u);
	EXPECT_EQ(Third.m_First, 3u);
}

TEST(GraphicsStreamRun, GlyphUploadWithoutBaseInstanceKeepsEveryBatchAtZero)
{
	T Buffer(8192, 4096);
	ASSERT_TRUE(RecordGlyphs(Buffer, 2));
	ASSERT_TRUE(RecordGlyphs(Buffer, 3));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	for(auto *p = Buffer.Head(); p; p = p->m_pNext)
	{
		const auto Draw = Stream.TakeText(Text(p), p->m_pNext);
		EXPECT_EQ(Draw.m_First, 0u);
		EXPECT_EQ(Draw.m_UploadBytes, Draw.m_Count * sizeof(TText::SGlyph));
	}
}

TEST(GraphicsStreamRun, InvalidPackedGlyphDataNeverExtendsAValidUpload)
{
	T Buffer(8192, 16384);
	ASSERT_TRUE(RecordGlyphs(Buffer, 2));
	ASSERT_TRUE(RecordGlyphs(Buffer, TText::MAX_GLYPHS + 1));
	const auto *p = Buffer.Head();
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.TakeText(Text(p)).m_UploadBytes, 2 * sizeof(TText::SGlyph));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext)).m_Count, 0u);
	TText TextWithPartialQuad;
	TextWithPartialQuad.m_pGlyphs = Text(p).m_pGlyphs;
	TextWithPartialQuad.m_DrawNum = 7;
	EXPECT_EQ(Stream.TakeText(TextWithPartialQuad).m_Count, 0u);
}

TEST(GraphicsStreamRun, AdjacentOutlinesKeepSeparateTextContainersAndStopAtGlyphs)
{
	T Buffer(8192, 4096);
	ASSERT_TRUE(RecordOutlines(Buffer, 12, 5, true));
	ASSERT_TRUE(RecordOutlines(Buffer, 16, 7, false));
	ASSERT_TRUE(RecordGlyphs(Buffer, 4));
	ASSERT_TRUE(RecordOutlines(Buffer, 2, 5, true));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	const auto First = Stream.TakeText(Text(p));
	EXPECT_EQ(First.m_Layout, ELayout::OUTLINE);
	EXPECT_TRUE(First.Instanced());
	EXPECT_EQ(First.Stride(), sizeof(TText::SOutline));
	EXPECT_EQ(First.m_Count, 12u);
	EXPECT_EQ(First.m_UploadBytes, 28 * sizeof(TText::SOutline));
	p = p->m_pNext;
	const auto Second = Stream.TakeText(Text(p));
	EXPECT_EQ(Second.m_UploadBytes, 0u);
	EXPECT_EQ(Second.m_First, 12u);
	EXPECT_EQ(Second.m_Count, 16u);
	EXPECT_EQ(Second.m_pVertices, static_cast<const TText::SOutline *>(First.m_pVertices) + 12);
	p = p->m_pNext;
	EXPECT_EQ(Stream.TakeText(Text(p)).m_UploadBytes, 4 * sizeof(TText::SGlyph));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext)).m_UploadBytes, 2 * sizeof(TText::SOutline));
}

TEST(GraphicsStreamRun, SharedOutlineColorsKeepPhysicalLayerNumbersAndStopAtIndependentColors)
{
	T Buffer(8192, 8192);
	ASSERT_TRUE(RecordOutlines(Buffer, 56, 5, true, true));
	ASSERT_TRUE(RecordOutlines(Buffer, 8, 7, false, true));
	ASSERT_TRUE(RecordOutlines(Buffer, 4, 2, false));
	ASSERT_TRUE(RecordOutlines(Buffer, 6, 1, true, true));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	const auto First = Stream.TakeText(Text(p));
	ASSERT_EQ(First.m_Layout, ELayout::OUTLINE_GROUP);
	EXPECT_TRUE(First.Instanced());
	EXPECT_EQ(First.m_Count, 56u);
	EXPECT_EQ(First.m_UploadBytes, 16 * sizeof(TText::SOutlineGroup));
	EXPECT_EQ(Text(p).OutlineStart(First.m_First), 256u);
	p = p->m_pNext;
	const auto Second = Stream.TakeText(Text(p));
	EXPECT_EQ(Second.m_UploadBytes, 0u);
	EXPECT_EQ(Second.m_Count, 8u);
	EXPECT_EQ(Second.m_First, 56u);
	EXPECT_EQ(Text(p).OutlineStart(Second.m_First), 312u);
	EXPECT_EQ(Second.m_pVertices, static_cast<const TText::SOutlineGroup *>(First.m_pVertices) + 14);
	p = p->m_pNext;
	const auto Raw = Stream.TakeText(Text(p));
	EXPECT_EQ(Raw.m_UploadBytes, 4 * sizeof(TText::SOutline));
	EXPECT_EQ(Text(p).OutlineStart(Raw.m_First), 0u);
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext)).m_Count, 0u);
}

TEST(GraphicsStreamRun, OutlineRunsRespectHardwareArrayAndRecordingBoundaries)
{
	T Buffer(8192, 8192);
	ASSERT_TRUE(RecordOutlines(Buffer, 24, 0, true));
	ASSERT_TRUE(RecordOutlines(Buffer, 40, 1, true));
	ASSERT_TRUE(RecordOutlines(Buffer, 56, 2, true));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	const auto *pLast = p->m_pNext->m_pNext;
	EXPECT_EQ(Stream.TakeText(Text(p)).m_UploadBytes, 64 * sizeof(TText::SOutline));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext)).m_First, 24u);
	const auto Last = Stream.TakeText(Text(pLast));
	EXPECT_EQ(Last.m_First, 0u);
	EXPECT_EQ(Last.m_UploadBytes, 56 * sizeof(TText::SOutline));

	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.TakeText(Text(p), nullptr, 256).m_UploadBytes, 120 * sizeof(TText::SOutline));
	EXPECT_EQ(Stream.TakeText(Text(pLast), nullptr, 256).m_First, 64u);
	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.TakeText(Text(p), p->m_pNext).m_UploadBytes, 24 * sizeof(TText::SOutline));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext), pLast).m_UploadBytes, 40 * sizeof(TText::SOutline));
}

TEST(GraphicsStreamRun, InvalidOutlineSourceCannotExtendAnEarlierUpload)
{
	T Buffer(8192, 8192);
	ASSERT_TRUE(RecordOutlines(Buffer, 8, 0, true));
	ASSERT_TRUE(RecordOutlines(Buffer, TText::MAX_OUTLINES + 1, 1, true));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *p = Buffer.Head();
	EXPECT_EQ(Stream.TakeText(Text(p), nullptr, 256).m_UploadBytes, 8 * sizeof(TText::SOutline));
	EXPECT_EQ(Stream.TakeText(Text(p->m_pNext), nullptr, 256).m_Count, 0u);
	EXPECT_EQ(Stream.TakeText(Text(p), nullptr, 4).m_Count, 0u);
}

TEST(GraphicsStreamRun, RingInstancesNeverAliasNeighbouringOrdinaryQuads)
{
	T Buffer(4096, 4096);
	auto First = Quad();
	auto Last = Quad();
	ASSERT_TRUE(Record(Buffer, First, 4));
	T::SCommand_RenderProceduralRing Ring;
	using SInstance = T::SCommand_RenderProceduralRing::SInstance;
	Ring.m_pInstances = static_cast<SInstance *>(Buffer.AllocData(sizeof(SInstance)));
	ASSERT_NE(Ring.m_pInstances, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Ring));
	ASSERT_NE(Buffer.AppendInstances(Ring), nullptr);
	ASSERT_TRUE(Record(Buffer, Last, 4));

	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *pFirst = Buffer.Head();
	EXPECT_EQ(Stream.Take(*pFirst).m_UploadBytes, 4 * sizeof(T::SVertex));
	const auto Draw = Stream.Take(*pFirst->m_pNext);
	EXPECT_EQ(Draw.m_Layout, ELayout::RING);
	EXPECT_EQ(Draw.m_Count, 2u);
	EXPECT_EQ(Draw.m_UploadBytes, 2 * sizeof(SInstance));
	EXPECT_EQ(Draw.m_pVertices, Ring.m_pInstances);
	EXPECT_EQ(Stream.Take(*pFirst->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, EntityUploadSharingRequiresFirstInstanceOffsetsAndKeepsPaletteBoundaries)
{
	T Buffer(8192, 4096);
	using TEntity = T::SCommand_RenderProceduralEntityBatch;
	using SInstance = TEntity::SInstance;
	for(unsigned Count : {1u, 3u, 2u})
	{
		TEntity Cmd;
		Cmd.m_Count = Count;
		Cmd.m_Params.m_Params0.x = static_cast<float>(Count);
		ASSERT_TRUE(Buffer.TryRecord(Cmd, Count * sizeof(SInstance), [&](void *pData) { Cmd.m_pInstances = static_cast<SInstance *>(pData); }));
	}
	// 普通四边形的单顶点恰好也是 20 字节，不能混进实例流。
	auto Last = Quad();
	ASSERT_TRUE(Record(Buffer, Last, 4));
	const auto *pFirst = Buffer.Head();
	const auto *pSecond = pFirst->m_pNext;
	const auto *pThird = pSecond->m_pNext;
	CGraphicsStreamRun Default;
	Default.Begin(Buffer);
	EXPECT_EQ(Default.Take(*pFirst).m_UploadBytes, sizeof(SInstance));
	EXPECT_EQ(Default.Take(*pSecond).m_UploadBytes, 3 * sizeof(SInstance));
	EXPECT_EQ(Default.Take(*pThird).m_First, 0u);

	CGraphicsStreamRun Offset;
	Offset.Begin(Buffer);
	const auto Start = Offset.Take<true>(*pFirst);
	EXPECT_EQ(Start.m_Layout, ELayout::ENTITY);
	EXPECT_EQ(Start.m_Count, 1u);
	EXPECT_EQ(Start.m_UploadBytes, 6 * sizeof(SInstance));
	const auto Next = Offset.Take<true>(*pSecond);
	EXPECT_EQ(Next.m_UploadBytes, 0u);
	EXPECT_EQ(Next.m_First, 1u);
	EXPECT_EQ(Next.m_Count, 3u);
	EXPECT_EQ(Offset.Take<true>(*pThird).m_First, 4u);
	EXPECT_EQ(Offset.Take<true>(*pThird->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));

	Offset.Begin(Buffer);
	const auto Limited = Offset.Take<true>(*pFirst, [&](const auto &Candidate) { return &Candidate != pThird; });
	EXPECT_EQ(Limited.m_UploadBytes, 4 * sizeof(SInstance));
	EXPECT_EQ(Offset.Take<true>(*pThird).m_UploadBytes, 2 * sizeof(SInstance));
}

TEST(GraphicsStreamRun, ImmutableViewNeverJoinsInlineInstancesWithTheSameStride)
{
	T Buffer(8192, 4096);
	using TEntity = T::SCommand_RenderProceduralEntityBatch;
	using SInstance = TEntity::SInstance;
	IGraphics::CProceduralEntitySurface Surface;
	std::vector<SInstance> vCells(4);
	Surface.Publish(vCells);
	TEntity Draw;
	Draw.m_Count = 3;
	const auto RecordInline = [&] {
		return Buffer.TryRecord(Draw, 3 * sizeof(SInstance), [&](void *pData) { Draw.m_pInstances = static_cast<SInstance *>(pData); });
	};
	ASSERT_TRUE(RecordInline());
	ASSERT_TRUE(Buffer.TryRecordSurface(Draw, Surface));
	ASSERT_TRUE(RecordInline());
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *pFirst = Buffer.Head();
	EXPECT_EQ(Stream.Take<true>(*pFirst).m_UploadBytes, 3 * sizeof(SInstance));
	const auto Shared = Stream.Take<true>(*pFirst->m_pNext);
	EXPECT_EQ(Shared.m_pVertices, Surface.Instances().data());
	EXPECT_EQ(Shared.m_CacheKey, Surface.Key());
	EXPECT_EQ(Shared.m_UploadBytes, Surface.Instances().size_bytes());
	const auto Last = Stream.Take<true>(*pFirst->m_pNext->m_pNext);
	EXPECT_EQ(Last.m_CacheKey, 0u);
	EXPECT_EQ(Last.m_UploadBytes, 3 * sizeof(SInstance));
}

TEST(GraphicsStreamRun, IndependentRecordingLanesCannotUploadEachOthersContiguousVertices)
{
	T Buffer(4096, 4096);
	for(int Texture : {2, 3, 5, 7, 11})
	{
		auto Cmd = Quad(Texture);
		ASSERT_TRUE(Record(Buffer, Cmd, 4));
	}
	CGraphicsStreamRun Source;
	Source.Begin(Buffer);
	auto FirstLane = Source;
	auto SecondLane = Source;
	const auto *pFirst = Buffer.Head();
	const auto *pBoundary = pFirst->m_pNext->m_pNext;
	const auto Prefix = FirstLane.Take(*pFirst, [&](const auto &Next) { return &Next != pBoundary; });
	const auto Suffix = SecondLane.Take(*pBoundary);
	EXPECT_EQ(Prefix.m_UploadBytes, 8 * sizeof(T::SVertex));
	EXPECT_EQ(Suffix.m_UploadBytes, 12 * sizeof(T::SVertex));
	EXPECT_EQ(Prefix.m_First, 0u);
	EXPECT_EQ(Suffix.m_First, 0u);
	EXPECT_EQ(FirstLane.Take(*pFirst->m_pNext).m_First, 4u);
	EXPECT_EQ(SecondLane.Take(*pBoundary->m_pNext).m_First, 4u);
	EXPECT_EQ(SecondLane.Take(*pBoundary->m_pNext->m_pNext).m_First, 8u);
}

TEST(GraphicsRoundedRun, TextureClipAndProjectionChangesKeepTheirOwnOrderedInstanceRanges)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordRounded(Buffer, 1));
	ASSERT_TRUE(RecordRounded(Buffer, 3, 7));
	ASSERT_TRUE(RecordRounded(Buffer, 2, 8));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	const auto *p = Buffer.Head();
	const auto First = Run.TakeRounded(Rounded(p), nullptr, true);
	EXPECT_EQ(First.m_Layout, ELayout::ROUNDED);
	EXPECT_EQ(First.m_pVertices, Rounded(p).m_pInstances);
	EXPECT_EQ(First.m_UploadBytes, 6 * sizeof(TRect::SInstance));
	EXPECT_EQ(First.m_First, 0u);
	EXPECT_EQ(First.m_Count, 1u);
	const auto Second = Run.TakeRounded(Rounded(p->m_pNext), nullptr, true);
	EXPECT_EQ(Second.m_UploadBytes, 0u);
	EXPECT_EQ(Second.m_First, 1u);
	EXPECT_EQ(Second.m_Count, 3u);
	const auto Last = Run.TakeRounded(Rounded(p->m_pNext->m_pNext), nullptr, true);
	EXPECT_EQ(Last.m_UploadBytes, 0u);
	EXPECT_EQ(Last.m_First, 4u);
	EXPECT_EQ(Last.m_Count, 2u);

	Run.Begin(Buffer, true);
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, true).m_UploadBytes, First.m_UploadBytes);
	EXPECT_EQ(Run.TakeRounded(Rounded(p->m_pNext->m_pNext), nullptr, true).m_First, 4u);
}

TEST(GraphicsRoundedRun, FullShaderArrayStartsANewUploadAndDoesNotSplitADraw)
{
	T Buffer(4096, 8192);
	ASSERT_TRUE(RecordRounded(Buffer, 10));
	ASSERT_TRUE(RecordRounded(Buffer, 2));
	ASSERT_TRUE(RecordRounded(Buffer, 11));
	ASSERT_TRUE(RecordRounded(Buffer, 2));
	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	const auto *p = Buffer.Head();
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, true).m_UploadBytes, TRect::MAX_INSTANCES * sizeof(TRect::SInstance));
	p = p->m_pNext;
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, true).m_First, 10u);
	p = p->m_pNext;
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, true).m_UploadBytes, 11 * sizeof(TRect::SInstance));
	const auto Last = Run.TakeRounded(Rounded(p->m_pNext), nullptr, true);
	EXPECT_EQ(Last.m_UploadBytes, 2 * sizeof(TRect::SInstance));
	EXPECT_EQ(Last.m_First, 0u);
}

TEST(GraphicsRoundedRun, IndependentLanesStartAtTheirOwnFirstInstance)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordRounded(Buffer, 2));
	ASSERT_TRUE(RecordRounded(Buffer, 1, 7));
	ASSERT_TRUE(RecordRounded(Buffer, 3));
	const auto *p = Buffer.Head();
	const auto *pNext = p->m_pNext;
	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	auto SecondLane = Run;
	EXPECT_EQ(Run.TakeRounded(Rounded(p), pNext, true).m_UploadBytes, 2 * sizeof(TRect::SInstance));
	const auto Second = SecondLane.TakeRounded(Rounded(pNext), nullptr, true);
	EXPECT_EQ(Second.m_UploadBytes, 4 * sizeof(TRect::SInstance));
	EXPECT_EQ(Second.m_First, 0u);
}

TEST(GraphicsRoundedRun, MissingTexturePipelineDoesNotUploadUnusedInstances)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordRounded(Buffer, 2));
	ASSERT_TRUE(RecordRounded(Buffer, 1, 7));
	ASSERT_TRUE(RecordRounded(Buffer, 3));
	const auto *p = Buffer.Head();
	const auto *pNext = p->m_pNext;
	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, false).m_UploadBytes, 2 * sizeof(TRect::SInstance));
	EXPECT_EQ(Run.TakeRounded(Rounded(pNext), nullptr, false).m_Count, 0u);
	EXPECT_EQ(Run.TakeRounded(Rounded(pNext->m_pNext), nullptr, false).m_UploadBytes, 3 * sizeof(TRect::SInstance));
}

TEST(GraphicsRoundedRun, DiscardRequiresFreshUploadOfTheRemainingInstances)
{
	T Buffer(4096, 4096);
	ASSERT_TRUE(RecordRounded(Buffer, 2));
	ASSERT_TRUE(RecordRounded(Buffer, 1, 7));
	ASSERT_TRUE(RecordRounded(Buffer, 3));
	const auto *p = Buffer.Head();
	const auto *pNext = p->m_pNext;
	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	EXPECT_EQ(Run.TakeRounded(Rounded(p), nullptr, true).m_UploadBytes, 6 * sizeof(TRect::SInstance));
	Run.Discard();
	const auto Retry = Run.TakeRounded(Rounded(pNext), nullptr, true);
	EXPECT_EQ(Retry.m_UploadBytes, 4 * sizeof(TRect::SInstance));
	EXPECT_EQ(Retry.m_First, 0u);
}

TEST(GraphicsStreamRun, PipelineWithoutVertexUploadDoesNotConsumeItsNeighbours)
{
	T Buffer(4096, 4096);
	auto First = Quad();
	T::SCommand_RenderRoundedRectSdf Rounded;
	auto Last = Quad();
	ASSERT_TRUE(Record(Buffer, First, 4));
	Rounded.m_pInstances = static_cast<T::SCommand_RenderRoundedRectSdf::SInstance *>(Buffer.AllocData(sizeof(*Rounded.m_pInstances)));
	ASSERT_NE(Rounded.m_pInstances, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Rounded));
	ASSERT_TRUE(Record(Buffer, Last, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	const auto *pFirst = Buffer.Head();
	const auto Prefix = Stream.Take(*pFirst);
	EXPECT_EQ(Prefix.m_UploadBytes, 4 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*pFirst->m_pNext).m_UploadBytes, 0u);
	const auto Suffix = Stream.Take(*pFirst->m_pNext->m_pNext);
	EXPECT_EQ(Suffix.m_UploadBytes, 4 * sizeof(T::SVertex));
	EXPECT_EQ(Suffix.m_First, 0u);
}

TEST(GraphicsStreamRun, RepeatedBackdropClipsShareVerticesAndKeepTheFollowingOffset)
{
	T Buffer(4096, 4096);
	T::SCommand_RenderTarget_Draw Copy;
	Copy.m_TargetId = 3;
	Copy.m_PrimCount = 1;
	Copy.m_State.m_ClipEnable = true;
	Copy.m_State.m_ClipW = Copy.m_State.m_ClipH = 16;
	ASSERT_TRUE(Record(Buffer, Copy, 4));
	for(int X : {32, 64})
	{
		Copy.m_State.m_ClipX = X;
		ASSERT_TRUE(Buffer.AddCommandUnsafe(Copy));
	}
	auto Tail = Quad(7);
	ASSERT_TRUE(Record(Buffer, Tail, 4));

	CGraphicsStreamRun Run;
	for(bool BaseVertex : {false, true})
	{
		Run.Begin(Buffer, BaseVertex);
		const auto *p = Buffer.Head();
		EXPECT_EQ(Run.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
		for(int i = 0; i < 2; ++i)
		{
			p = p->m_pNext;
			const auto Region = Run.Take(*p);
			EXPECT_EQ(Region.m_First, 0u);
			EXPECT_EQ(Region.m_UploadBytes, 0u);
			EXPECT_EQ(Region.m_Count, 4u);
		}
		const auto Last = Run.Take(*p->m_pNext);
		EXPECT_EQ(Last.m_First, 4u);
		EXPECT_EQ(Last.m_UploadBytes, 0u);
	}
}

TEST(GraphicsStreamRun, RepeatedBackdropAddressDoesNotShareDifferentLengthsOrBorrowedData)
{
	T Buffer(4096, 4096);
	T::SCommand_RenderTarget_Draw Copy;
	Copy.m_PrimCount = 1;
	ASSERT_TRUE(Record(Buffer, Copy, 8));
	Copy.m_PrimCount = 2;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Copy));
	T::SVertex aExternal[8]{};
	Copy.m_pVertices = aExternal;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Copy));
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Copy));

	CGraphicsStreamRun Run;
	Run.Begin(Buffer, true);
	const auto *p = Buffer.Head();
	EXPECT_EQ(Run.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	for(p = p->m_pNext; p; p = p->m_pNext)
		EXPECT_EQ(Run.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, IndexedPanelsUploadOnlyUniquePointsBetweenRegularQuads)
{
	T Buffer(4096, 32768);
	auto First = Quad();
	auto Last = Quad();
	T::SCommand_RenderTarget_Draw Panel;
	Panel.m_Pattern = material::ESurfacePattern::FEATHER_GRID;
	const auto &Layout = material::surface::Layout(Panel.m_Pattern);
	Panel.m_PrimCount = Layout.m_Quads * 2;
	ASSERT_TRUE(Record(Buffer, First, 4));
	ASSERT_TRUE(Record(Buffer, Panel, Layout.m_Vertices * 2));
	ASSERT_TRUE(Record(Buffer, Last, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	const auto Surface = Stream.Take(*p->m_pNext);
	EXPECT_EQ(Surface.m_Layout, ELayout::SURFACE);
	EXPECT_EQ(Surface.m_First, 0u);
	EXPECT_EQ(Surface.m_UploadBytes, 2 * Layout.m_Vertices * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));

	// 支持基顶点后，面板可以引用同一块数据，但保留自己的索引图案。
	Stream.Begin(Buffer, true);
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, (8 + 2 * Layout.m_Vertices) * sizeof(T::SVertex));
	const auto Shared = Stream.Take(*p->m_pNext);
	EXPECT_EQ(Shared.m_Layout, ELayout::SURFACE);
	EXPECT_EQ(Shared.m_First, 4u);
	EXPECT_EQ(Shared.m_UploadBytes, 0u);
	const auto Tail = Stream.Take(*p->m_pNext->m_pNext);
	EXPECT_EQ(Tail.m_First, 4 + 2 * Layout.m_Vertices);
	EXPECT_EQ(Tail.m_UploadBytes, 0u);
}

TEST(GraphicsStreamRun, SeparateLayoutsNeverShareADeviceBinding)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	auto B = Quad();
	T::SCommand_RenderTex3D Tiles{};
	Tiles.m_PrimType = EPrimitiveType::QUADS;
	Tiles.m_PrimCount = 1;
	ASSERT_TRUE(Record(Buffer, A, 4));
	B.m_pSolid = static_cast<GL_SSolidVertex *>(Buffer.AllocData(4 * sizeof(GL_SSolidVertex)));
	ASSERT_NE(B.m_pSolid, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(B));
	ASSERT_TRUE(Record(Buffer, Tiles, 4));
	ASSERT_TRUE(Record(Buffer, Tiles, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	const auto Solid = Stream.Take(*p);
	EXPECT_EQ(Solid.m_Layout, ELayout::SOLID);
	EXPECT_EQ(Solid.m_UploadBytes, 4 * sizeof(GL_SSolidVertex));
	p = p->m_pNext;
	const auto TileDraw = Stream.Take(*p);
	EXPECT_EQ(TileDraw.m_Layout, ELayout::TEX3D);
	EXPECT_EQ(TileDraw.m_UploadBytes, 8 * sizeof(T::SVertexTex3DStream));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 4u);
}

TEST(GraphicsStreamRun, QuadsRequireAnAlignedStartButArraysMayFollowQuads)
{
	T Buffer(4096, 4096);
	auto Line = Quad();
	Line.m_PrimType = EPrimitiveType::LINES;
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, Line, 2));
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, Line, 2));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 2 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 6 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_First, 4u);
}

TEST(GraphicsStreamRun, BaseVertexKeepsUnalignedOffsetsAcrossTextAndIndexedQuads)
{
	T Buffer(4096, 4096);
	TText Label;
	Label.m_pFreeform = static_cast<STextCharQuad *>(Buffer.AllocData(sizeof(STextCharQuad)));
	Label.m_DrawNum = 6;
	ASSERT_NE(Label.m_pFreeform, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Label));
	auto Triangle = Quad();
	Triangle.m_PrimType = EPrimitiveType::TRIANGLES;
	auto Tail = Quad(7);
	ASSERT_TRUE(Record(Buffer, Triangle, 3));
	ASSERT_TRUE(Record(Buffer, Tail, 4));

	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer, true);
	const auto *p = Buffer.Head();
	const auto TextDraw = Stream.TakeText<112, 256>(Text(p));
	EXPECT_EQ(TextDraw.m_UploadBytes, 11 * sizeof(T::SVertex));
	const auto Middle = Stream.Take<true, 112, 256>(*p->m_pNext);
	EXPECT_EQ(Middle.m_First, 4u);
	EXPECT_EQ(Middle.m_Count, 3u);
	EXPECT_EQ(Middle.m_UploadBytes, 0u);
	const auto Last = Stream.Take<true, 112, 256>(*p->m_pNext->m_pNext);
	EXPECT_EQ(Last.m_First, 7u);
	EXPECT_EQ(Last.m_Count, 4u);
	EXPECT_EQ(Last.m_UploadBytes, 0u);

	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.TakeText(Text(p)).m_UploadBytes, 7 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, SharedUploadCannotWasteAnExtraTextConstantBlock)
{
	T Buffer(4096, 4096);
	auto First = Quad();
	First.m_PrimCount = 3;
	ASSERT_TRUE(Record(Buffer, First, 12));
	TText Label;
	Label.m_DrawNum = 6;
	Label.m_pFreeform = static_cast<STextCharQuad *>(Buffer.m_DataBuffer.Alloc(sizeof(STextCharQuad), alignof(STextCharQuad)));
	ASSERT_NE(Label.m_pFreeform, nullptr);
	ASSERT_TRUE(Buffer.AddCommandUnsafe(Label));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer, true);
	const auto *p = Buffer.Head();
	// 240 字节普通顶点和 192 字节文字包各自占一块。若把文字顶点搬到第一块，会使两块变三块。
	const auto Draw = Stream.Take<true, 112, 256>(*p);
	EXPECT_EQ(Draw.m_UploadBytes, 12 * sizeof(T::SVertex));
	const auto Separate = Stream.TakeText<112, 256>(Text(p->m_pNext));
	EXPECT_EQ(Separate.m_First, 0u);
	EXPECT_EQ(Separate.m_UploadBytes, sizeof(STextCharQuad));

	Stream.Begin(Buffer, true);
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 16 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, DataGapsAndNonDrawCommandsSplitRuns)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_NE(Buffer.AllocData(16), nullptr);
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Buffer.AddCommandUnsafe(T::SCommand_RenderTarget_End{}));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, OnlyBorrowFromCurrentSubmission)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	T::SVertex aExternal[8]{};
	A.m_pVertices = aExternal;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(A));
	A.m_pVertices = aExternal + 4;
	ASSERT_TRUE(Buffer.AddCommandUnsafe(A));
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 4 * sizeof(T::SVertex));
	p = p->m_pNext;
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
	Stream.Begin(Buffer);
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, SplitAtEndOfSharedQuadIndexBuffer)
{
	T Buffer(4096, (T::MAX_VERTICES + 4) * sizeof(T::SVertex));
	auto A = Quad();
	auto B = Quad();
	A.m_PrimCount = T::MAX_VERTICES / 4;
	ASSERT_TRUE(Record(Buffer, A, T::MAX_VERTICES));
	ASSERT_TRUE(Record(Buffer, B, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, T::MAX_VERTICES * sizeof(T::SVertex));
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, RejectInvalidPrimitiveCountsBeforeByteArithmetic)
{
	CGraphicsStreamRun Stream;
	auto Cmd = Quad();
	Cmd.m_PrimCount = 3;
	T::SVertex aVertices[12]{};
	Cmd.m_pVertices = aVertices;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 12u);
	Cmd.m_PrimType = EPrimitiveType::LINES;
	Cmd.m_PrimCount = 4;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 8u);
	Cmd.m_PrimType = EPrimitiveType::TRIANGLES;
	Cmd.m_PrimCount = std::numeric_limits<unsigned>::max();
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 0u);
	Cmd.m_PrimCount = 0;
	EXPECT_EQ(Stream.Take(Cmd).m_Count, 0u);
}

TEST(GraphicsStreamRun, FailedReservationForcesAnotherUpload)
{
	T Buffer(4096, 4096);
	auto A = Quad();
	ASSERT_TRUE(Record(Buffer, A, 4));
	ASSERT_TRUE(Record(Buffer, A, 4));
	CGraphicsStreamRun Stream;
	Stream.Begin(Buffer);
	auto *p = Buffer.Head();
	EXPECT_EQ(Stream.Take(*p).m_UploadBytes, 8 * sizeof(T::SVertex));
	Stream.Discard();
	EXPECT_EQ(Stream.Take(*p->m_pNext).m_UploadBytes, 4 * sizeof(T::SVertex));
}

TEST(GraphicsStreamRun, UniformReuseDependsOnViewAndDither)
{
	const CGraphicsStreamRun::SProjection View{{10, -2}, {20, 50}, false};
	auto Other = View;
	EXPECT_EQ(View, Other);
	Other.m_Dither = true;
	EXPECT_NE(View, Other);
	Other = View;
	Other.m_TopLeft.x += 1;
	EXPECT_NE(View, Other);
	Other = View;
	Other.m_BottomRight.y += 1;
	EXPECT_NE(View, Other);
}
