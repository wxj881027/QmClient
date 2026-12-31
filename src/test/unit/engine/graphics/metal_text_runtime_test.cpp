#include <engine/client/text_gradient.h>

#include <test/support/metal_runtime_backend.h>

#if defined(CONF_PLATFORM_MACOS) && defined(CONF_BACKEND_METAL) && defined(CONF_BACKEND_METAL_READY)

using metal_runtime_test::BeginBlackRenderTarget;
using metal_runtime_test::CMetalRuntimeBackend;
using metal_runtime_test::CreateStandardQuad;
using metal_runtime_test::ExpectHalves;
using metal_runtime_test::ExpectRedAndGreenHalves;
using metal_runtime_test::RunCommand;

namespace
{
	void CreateTextMasks(CCommandProcessorFragment_GLBase *pBackend, uint8_t Fill, uint8_t Outline)
	{
		std::unique_ptr<uint8_t, decltype(&std::free)> pFill(static_cast<uint8_t *>(std::malloc(1)), std::free);
		std::unique_ptr<uint8_t, decltype(&std::free)> pOutline(static_cast<uint8_t *>(std::malloc(1)), std::free);
		ASSERT_NE(pFill, nullptr);
		ASSERT_NE(pOutline, nullptr);
		*pFill = Fill;
		*pOutline = Outline;
		CCommandBuffer::SCommand_TextTextures_Create Textures;
		Textures.m_Slot = 0;
		Textures.m_SlotOutline = 1;
		Textures.m_Width = Textures.m_Height = 1;
		Textures.m_pTextData = pFill.release();
		Textures.m_pTextOutlineData = pOutline.release();
		ASSERT_TRUE(RunCommand(pBackend, &Textures));
	}
} // namespace

TEST(MetalBackendRuntime, TextOutlineInstancesUseOnlyOutlineMaskAndPreserveLayerOrder)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.0f, 32.0f));

	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 0, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	// 红层覆盖整块，绿层只覆盖右半。若顺序错误，右半会被红层遮住。
	CCommandBuffer::SCommand_RenderText Render;
	Render.m_State.m_BlendMode = EBlendMode::ALPHA;
	Render.m_State.m_Texture = -1;
	Render.m_State.m_WrapMode = EWrapMode::CLAMP;
	Render.m_State.m_ClipEnable = false;
	Render.m_State.m_ScreenTL = {0.0f, 0.0f};
	Render.m_State.m_ScreenBR = {32.0f, 32.0f};
	Render.m_TextureSize = 1;
	Render.m_TextTextureIndex = 0;
	Render.m_TextOutlineTextureIndex = 1;
	Render.m_BufferContainerIndex = 0;
	Render.m_DrawNum = 6;
	auto Shifted = Render.m_State;
	Shifted.m_ScreenTL.x -= 16.0f;
	Shifted.m_ScreenBR.x -= 16.0f;
	CCommandBuffer::SCommand_RenderText::SOutline aLayers[] = {
		{Render.m_State.ScreenTransform(), ColorRGBA(1.f, 0.f, 0.f, 1.f)},
		{Shifted.ScreenTransform(), ColorRGBA(0.f, 1.f, 0.f, 1.f)}};
	Render.m_pOutlines = aLayers;
	Render.m_OutlineCount = std::size(aLayers);
	ASSERT_TRUE(RunCommand(pBackend, &Render));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TextBodyDrawsLastWithItsOwnProjectionAfterOutlineInstances)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.f, 32.f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	using TDraw = CCommandBuffer::SCommand_RenderText;
	TDraw Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_WrapMode = EWrapMode::CLAMP;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	const auto Projection = Draw.m_State.ScreenTransform();
	TDraw::SOutline aLayers[] = {
		{Projection, ColorRGBA(0.f, 0.f, 1.f, 1.f)},
		{Projection, ColorRGBA(1.f, 0.f, 0.f, 1.f)}};
	Draw.m_pOutlines = aLayers;
	Draw.m_OutlineCount = std::size(aLayers);
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_DrawNum = 6;
	Draw.m_BodyAfterOutlines = true;
	Draw.m_TextColor = ColorRGBA(0.f, 1.f, 0.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Draw.m_State.m_ScreenTL.x -= 16.f;
	Draw.m_State.m_ScreenBR.x -= 16.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, ConsecutiveOutlinesRetainTheirInstanceOffsetAcrossABodyDraw)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextOutlines());
	auto *pBackend = Runtime.Backend();
	using TText = CCommandBuffer::SCommand_RenderText;
	for(unsigned Half = 0; Half < 2; ++Half)
	{
		TText Draw;
		Draw.m_State = {};
		Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
		Draw.m_State.m_WrapMode = EWrapMode::CLAMP;
		Draw.m_State.m_Texture = -1;
		Draw.m_State.m_ScreenBR = {32.f, 32.f};
		if(Half)
		{
			Draw.m_State.m_ScreenTL.x -= 16.f;
			Draw.m_State.m_ScreenBR.x -= 16.f;
		}
		Draw.m_TextureSize = 1;
		Draw.m_TextTextureIndex = 0;
		Draw.m_TextOutlineTextureIndex = 1;
		Draw.m_BufferContainerIndex = 0;
		Draw.m_DrawNum = 6;
		Draw.m_BodyAfterOutlines = Half == 0;
		Draw.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
		Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
		Draw.m_OutlineCount = 2;
		Draw.m_pOutlines = static_cast<TText::SOutline *>(Commands.m_DataBuffer.Alloc(2 * sizeof(TText::SOutline), alignof(TText::SOutline)));
		ASSERT_NE(Draw.m_pOutlines, nullptr);
		const auto Transform = Draw.m_State.ScreenTransform();
		Draw.m_pOutlines[0] = {Transform, ColorRGBA(0.f, 0.f, 1.f, 1.f)};
		Draw.m_pOutlines[1] = {Transform, Half ? ColorRGBA(0.f, 1.f, 0.f, 1.f) : ColorRGBA(0.f, 0.f, 1.f, 1.f)};
		ASSERT_TRUE(Commands.AddCommandUnsafe(Draw));
		Commands.AddRenderCalls(Draw.RenderCalls());
	}
	pBackend->StartCommands(Commands);
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.f, 32.f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TemporaryFreeformTextUsesFullVertexPositionsAndAllIndices)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	STextCharQuad aQuads[2];
	for(int Side = 0; Side < 2; ++Side)
	{
		for(int i = 0; i < 4; ++i)
		{
			auto &Vertex = aQuads[Side].m_aVertices[i];
			Vertex.m_X = Side * 16.f + (i == 1 || i == 2 ? 16.f : 0.f) + (i >= 2 ? 2.f : -2.f);
			Vertex.m_Y = i >= 2 ? 32.f : 0.f;
			Vertex.m_U = Vertex.m_V = 0.5f;
			Vertex.m_Color = Side == 0 ? GL_SColor(255, 0, 0, 255) : GL_SColor(0, 255, 0, 255);
		}
	}

	CCommandBuffer::SCommand_RenderText Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_BufferContainerIndex = -1;
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Draw.m_pFreeform = aQuads;
	Draw.m_DrawNum = 12;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, FreeformTextThenUnalignedGeometryKeepTheirOwnProjection)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();

	CCommandBuffer::SCommand_RenderText Label;
	Label.m_State = {};
	Label.m_State.m_BlendMode = EBlendMode::ALPHA;
	Label.m_State.m_Texture = -1;
	Label.m_State.m_ScreenBR = {32.f, 32.f};
	Label.m_TextureSize = 1;
	Label.m_TextTextureIndex = 0;
	Label.m_TextOutlineTextureIndex = 1;
	Label.m_BufferContainerIndex = -1;
	Label.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
	Label.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	Label.m_DrawNum = 6;
	Label.m_pFreeform = static_cast<STextCharQuad *>(Commands.m_DataBuffer.Alloc(sizeof(STextCharQuad), alignof(STextCharQuad)));
	ASSERT_NE(Label.m_pFreeform, nullptr);
	for(unsigned i = 0; i < 4; ++i)
	{
		auto &Vertex = Label.m_pFreeform->m_aVertices[i];
		Vertex.m_X = i == 1 || i == 2 ? 16.f : 0.f;
		Vertex.m_Y = i >= 2 ? 32.f : 0.f;
		Vertex.m_U = Vertex.m_V = 0.5f;
		Vertex.m_Color = GL_SColor(255, 255, 255, 255);
	}
	ASSERT_TRUE(Commands.AddCommandUnsafe(Label));

	// 三个重合点不覆盖像素，但把后面的绿色矩形推到第七个顶点。普通绘制的视口宽度是文字的两倍。
	using SVertex = CCommandBuffer::SVertex;
	CCommandBuffer::SCommand_Render Shape;
	Shape.m_State = Label.m_State;
	Shape.m_State.m_ScreenBR.x = 64.f;
	Shape.m_PrimType = EPrimitiveType::TRIANGLES;
	Shape.m_PrimCount = 1;
	Shape.m_pVertices = static_cast<SVertex *>(Commands.m_DataBuffer.Alloc(7 * sizeof(SVertex), alignof(SVertex)));
	ASSERT_NE(Shape.m_pVertices, nullptr);
	for(unsigned i = 0; i < 7; ++i)
		Shape.m_pVertices[i] = {};
	ASSERT_TRUE(Commands.AddCommandUnsafe(Shape));
	Shape.m_pVertices += 3;
	Shape.m_PrimType = EPrimitiveType::QUADS;
	for(unsigned i = 0; i < 4; ++i)
	{
		Shape.m_pVertices[i].m_Pos = {i == 1 || i == 2 ? 64.f : 32.f, i >= 2 ? 32.f : 0.f};
		Shape.m_pVertices[i].m_Color = GL_SColor(0, 255, 0, 255);
	}
	ASSERT_TRUE(Commands.AddCommandUnsafe(Shape));
	Commands.AddRenderCalls(3);

	pBackend->StartCommands(Commands);
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TextGridUsesEachGlyphsCoordinatesPaletteAndLift)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	using TText = CCommandBuffer::SCommand_RenderText;
	TText Draw;
	Draw.m_State = {};
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_Texture = -1;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_BufferContainerIndex = -1;
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
	unsigned Calls = 0;
	auto Batch = CTextGridBatch(2, 1, Runtime.TextGridVectors(), [&](STextGridView Grid) {
		ASSERT_EQ(Grid.Count(), 2u);
		Draw.m_Grid = Grid;
		Draw.m_DrawNum = static_cast<int>(Grid.IndexCount());
		ASSERT_TRUE(RunCommand(pBackend, &Draw));
		++Calls;
	});
	ASSERT_TRUE(Batch.Supported());
	for(int Side = 0; Side <= 1; ++Side)
	{
		STextCharQuad Glyph;
		Glyph.m_aVertices[3].m_X = Side * 16.f;
		Glyph.m_aVertices[1].m_X = Side * 16.f + 16.f;
		Glyph.m_aVertices[3].m_Y = 32.f;
		Glyph.m_aVertices[1].m_Y = 64.f;
		for(auto &Vertex : Glyph.m_aVertices)
			Vertex.m_U = Vertex.m_V = 0.5f;
		const auto White = [](vec2, const void *) { return ColorRGBA(1.f, 1.f, 1.f, 1.f); };
		Batch.Append(Glyph, White, nullptr, Side == 0 ? GL_SColor(255, 0, 0, 255) : GL_SColor(0, 255, 0, 255), 32.f, true);
	}
	Batch.Flush();
	ASSERT_EQ(Calls, 1u);
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, TemporaryTextUsesPackedGlyphsWithoutAContainer)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextStream());
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	// 两个独立字形的颜色按 RGBA 小端打包，轮廓颜色不能替代填充。
	using TText = CCommandBuffer::SCommand_RenderText;
	TText::SGlyph aGlyphs[2]{};
	aGlyphs[0].m_Bounds = {0.f, 0.f, 16.f, 32.f};
	aGlyphs[1].m_Bounds = {16.f, 0.f, 32.f, 32.f};
	for(int Corner = 0; Corner < 4; ++Corner)
	{
		aGlyphs[0].m_aColors[Corner] = 0xff0000ffu;
		aGlyphs[1].m_aColors[Corner] = 0xff00ff00u;
	}
	TText Draw;
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_ScreenBR = {32.f, 32.f};
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = -1;
	Draw.m_DrawNum = 12;
	Draw.m_TextColor = ColorRGBA(1.f, 1.f, 1.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 1.f, 1.f);
	Draw.m_pGlyphs = aGlyphs;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, ConsecutiveGlyphTintsUseTheirOwnInstanceOffsets)
{
	CCommandBuffer Commands(4096, 4096);
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	ASSERT_TRUE(Runtime.HasTextStream());
	auto *pBackend = Runtime.Backend();
	using TText = CCommandBuffer::SCommand_RenderText;
	for(unsigned Half = 0; Half < 2; ++Half)
	{
		TText Draw;
		Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
		Draw.m_State.m_ScreenBR = {32.f, 32.f};
		Draw.m_TextureSize = 1;
		Draw.m_TextTextureIndex = 0;
		Draw.m_TextOutlineTextureIndex = 1;
		Draw.m_BufferContainerIndex = -1;
		Draw.m_DrawNum = 24;
		Draw.m_TextColor = Half ? ColorRGBA(0.f, 1.f, 0.f, 1.f) : ColorRGBA(1.f, 0.f, 0.f, 1.f);
		Draw.m_TextOutlineColor = ColorRGBA(0.f, 0.f, 0.f, 0.f);
		Draw.m_pGlyphs = static_cast<TText::SGlyph *>(Commands.m_DataBuffer.Alloc(4 * sizeof(TText::SGlyph), alignof(TText::SGlyph)));
		ASSERT_NE(Draw.m_pGlyphs, nullptr);
		for(unsigned i = 0; i < 4; ++i)
		{
			const float X = static_cast<float>(16 * Half + 4 * i);
			auto &Glyph = Draw.m_pGlyphs[i];
			Glyph.m_Bounds = {X, 0.f, X + 4.f, 32.f};
			Glyph.m_Uv = {0.f, 0.f, 1.f, 1.f};
			for(auto &Color : Glyph.m_aColors)
				Color = 0xffffffffu;
		}
		ASSERT_TRUE(Commands.AddCommandUnsafe(Draw));
		Commands.AddRenderCalls(1);
	}

	pBackend->StartCommands(Commands);
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 0));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));
	for(const auto *pDraw = Commands.Head(); pDraw; pDraw = pDraw->m_pNext)
		ASSERT_TRUE(RunCommand(pBackend, pDraw));
	ExpectRedAndGreenHalves(pBackend);
}

TEST(MetalBackendRuntime, OpaqueFillWinsAndTransparentWritesRespectBlendMode)
{
	CMetalRuntimeBackend Runtime;
	ASSERT_TRUE(Runtime.Init()) << Runtime.Error();
	auto *pBackend = Runtime.Backend();
	Runtime.StartCommands();
	ASSERT_TRUE(CreateStandardQuad(pBackend, 32.0f, 32.0f));
	ASSERT_NO_FATAL_FAILURE(CreateTextMasks(pBackend, 255, 255));
	ASSERT_TRUE(BeginBlackRenderTarget(pBackend));

	CCommandBuffer::SCommand_RenderText Draw;
	Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	Draw.m_State.m_ScreenBR = {32.0f, 32.0f};
	Draw.m_TextureSize = 1;
	Draw.m_TextTextureIndex = 0;
	Draw.m_TextOutlineTextureIndex = 1;
	Draw.m_BufferContainerIndex = 0;
	Draw.m_DrawNum = 6;
	Draw.m_TextColor = ColorRGBA(1.f, 0.f, 0.f, 1.f);
	Draw.m_TextOutlineColor = ColorRGBA(0.f, 1.f, 0.f, 1.f);
	ASSERT_TRUE(RunCommand(pBackend, &Draw));

	// 透明混合保持整块红色。关闭混合后右半必须写入透明黑。
	Draw.m_TextColor.a = 0.f;
	Draw.m_TextOutlineColor.a = 0.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	Draw.m_State.m_BlendMode = EBlendMode::NONE;
	Draw.m_State.m_ScreenTL.x = -16.f;
	Draw.m_State.m_ScreenBR.x = 16.f;
	ASSERT_TRUE(RunCommand(pBackend, &Draw));
	ExpectHalves(pBackend, {1.f, 0.f, 0.f}, {0.f, 0.f, 0.f});
}
#endif
