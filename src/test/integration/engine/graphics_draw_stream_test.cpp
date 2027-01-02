#include <engine/client/text_geometry.h>
#include <engine/gfx/material.h>

#include <generated/data_types.h>

#include <game/client/components/qmclient/tee_trail_render.h>
#include <game/editor/editor.h>

#include <test/support/graphics_frontend.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

using graphics_frontend_test::MakePixel;
using CGraphicsDrawStreamTest = graphics_frontend_test::CGraphicsFrontendTest;

TEST_F(CGraphicsDrawStreamTest, MissingTextBufferUploadsOnFirstUseAndReplacesOnlyFinalGeometry)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();
	CTextGeometry Mesh;
	STextCharQuad aScratch[8];
	SBufferContainerInfo Layout{sizeof(STextCharQuadVertex), -1, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	const auto Append = [&](float X, float Width) {
		auto &Quad = Mesh.AppendGlyph(Width, Width);
		for(int i = 0; i < 4; ++i)
		{
			auto &Corner = Quad.m_aVertices[i];
			Corner.m_X = Corner.m_U = i == 1 || i == 2 ? X + Width : X;
			Corner.m_Y = Corner.m_V = i >= 2 ? Width : 0.f;
		}
	};
	const auto Draw = [&] {
		Mesh.RenderBuffered(Graphics, true, 1, Fill, Outline, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 0), [&] {
			EXPECT_TRUE(Mesh.Upload(Graphics, Layout, aScratch, false));
		});
	};
	Graphics.MapScreen(0, 0, 320, 240);
	Draw();
	EXPECT_FALSE(Mesh.Upload(Graphics, Layout, aScratch, false));
	Append(1, 10);
	Append(20, 0);
	ASSERT_TRUE(Mesh.NeedsUpload());
	Draw();
	const int Buffer = Mesh.m_QuadBufferObjectIndex;
	const int Container = Mesh.m_QuadBufferContainerIndex;
	ASSERT_GE(Buffer, 0);
	ASSERT_GE(Container, 0);
	EXPECT_EQ(Mesh.ResidentQuads(), 1u);
	Mesh.Clear();
	Mesh.BeginAppend(true);
	Append(5, 2);
	Mesh.BeginAppend(true);
	Append(20, 6);
	Draw();
	Draw();
	EXPECT_EQ(Mesh.m_QuadBufferObjectIndex, Buffer);
	EXPECT_EQ(Mesh.m_QuadBufferContainerIndex, Container);
	EXPECT_EQ(Mesh.ResidentQuads(), 2u);
	Graphics.DeleteBufferContainer(Mesh.m_QuadBufferContainerIndex);
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vCreate = Submitted<CCommandBuffer::SCommand_CreateBufferObject>();
	const auto vReplace = Submitted<CCommandBuffer::SCommand_RecreateBufferObject>();
	const auto vDraw = Submitted<CCommandBuffer::SCommand_RenderText>();
	ASSERT_EQ(vCreate.size(), 1u);
	ASSERT_EQ(vReplace.size(), 1u);
	EXPECT_EQ(Submitted<CCommandBuffer::SCommand_CreateBufferContainer>().size(), 1u);
	EXPECT_EQ(vCreate[0]->m_BufferIndex, Buffer);
	EXPECT_EQ(vCreate[0]->m_DataSize, sizeof(STextCharQuad));
	EXPECT_EQ(vReplace[0]->m_BufferIndex, Buffer);
	EXPECT_EQ(vReplace[0]->m_DataSize, 2 * sizeof(STextCharQuad));
	ASSERT_EQ(vDraw.size(), 3u);
	EXPECT_EQ(vDraw[0]->m_DrawNum, 6u);
	EXPECT_EQ(vDraw[1]->m_DrawNum, 12u);
	EXPECT_EQ(vDraw[2]->m_DrawNum, 12u);
	for(const auto *pDraw : vDraw)
		EXPECT_EQ(pDraw->m_BufferContainerIndex, Container);
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsDrawStreamTest, ReusedQuadContainerUploadsItsVertexLayoutWithoutHeapAllocation)
{
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.SetColor(1, 1, 1, 1);
	Graphics.QuadsSetRotation(0);
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	int Container = Graphics.CreateQuadContainer(false);
	const IGraphics::CQuadItem Item(1, 2, 3, 4);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	Graphics.QuadContainerUpload(Container);
	Graphics.QuadContainerReset(Container);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Item, 1), 0);
	m_pGraphics->Swap();

	size_t Attempts;
	{
		CPredictionAllocationFailure Count(std::numeric_limits<size_t>::max());
		Graphics.QuadContainerUpload(Container);
		Attempts = Count.Attempts();
	}
	EXPECT_EQ(Attempts, 0u);
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	const auto *pCmd = m_Probe.m_pSubmitted->Head();
	ASSERT_NE(pCmd, nullptr);
	ASSERT_EQ(pCmd->m_Cmd, CCommandBuffer::CMD_CREATE_BUFFER_OBJECT);
	const auto *pObject = static_cast<const CCommandBuffer::SCommand_CreateBufferObject *>(pCmd);
	ASSERT_NE(pCmd->m_pNext, nullptr);
	ASSERT_EQ(pCmd->m_pNext->m_Cmd, CCommandBuffer::CMD_CREATE_BUFFER_CONTAINER);
	const auto *pLayout = static_cast<const CCommandBuffer::SCommand_CreateBufferContainer *>(pCmd->m_pNext);
	EXPECT_EQ(pLayout->m_VertBufferBindingIndex, pObject->m_BufferIndex);
	EXPECT_EQ(pLayout->m_Stride, static_cast<int>(sizeof(GL_SVertex)));
	ASSERT_EQ(pLayout->m_AttrCount, 3u);
	ASSERT_NE(pLayout->m_pAttributes, nullptr);
	for(int i = 0; i < 3; ++i)
	{
		const auto &Attr = pLayout->m_pAttributes[i];
		EXPECT_EQ(Attr.m_DataTypeCount, i == 2 ? 4 : 2);
		EXPECT_EQ(Attr.m_Type, i == 2 ? GRAPHICS_TYPE_UNSIGNED_BYTE : GRAPHICS_TYPE_FLOAT);
		EXPECT_EQ(Attr.m_Normalized, i == 2);
		EXPECT_EQ(Attr.m_FuncType, 0u);
		EXPECT_EQ(reinterpret_cast<uintptr_t>(Attr.m_pOffset), i * 2 * sizeof(float));
	}
	Graphics.DeleteQuadContainer(Container);
}

TEST_F(CGraphicsDrawStreamTest, TextLayersUseOneCommandAndKeepIndependentProjections)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	CCommandBuffer::SVertex aVertices[4]{};
	const int Buffer = Graphics.CreateBufferObject(sizeof(aVertices), aVertices, 0);
	SBufferContainerInfo Info{sizeof(CCommandBuffer::SVertex), Buffer, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	int Container = Graphics.CreateBufferContainer(&Info);
	ASSERT_GE(Container, 0);
	m_pGraphics->Swap();

	Graphics.MapScreen(1, 2, 301, 202);
	Graphics.BlendNormal();
	using TDraw = CCommandBuffer::SCommand_RenderText;
	IGraphics::STextOutlineLayer aLayers[] = {
		{{-1.2f, 3.5f}, ColorRGBA(1, 0, 0, 0.5f)},
		{{5.2f, 9.f}, ColorRGBA(0, 1, 0, 0.25f)}};
	IGraphics::STextBody Body{{2.85f, 3.2f}, ColorRGBA(1, 1, 1, 0.7f), ColorRGBA(0, 0, 1, 0.4f)};
	const auto Draw = [&] { return Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body); };
	ASSERT_TRUE(Draw());
	Body.m_TextColor.a = 0.f;
	ASSERT_TRUE(Draw());
	Body.m_OutlineColor.a = 0.f;
	ASSERT_TRUE(Draw());
	EXPECT_FALSE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, {}, Body));
	Graphics.BlendNone();
	EXPECT_FALSE(Draw());
	Graphics.BlendNormal();
	Graphics.DeleteBufferContainer(Container);
	EXPECT_FALSE(Draw());
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	EXPECT_EQ(m_Probe.m_pSubmitted->m_RenderCallCount, 5u);
	EXPECT_EQ(vDraws[0]->m_TextColor.a, 0.7f);
	EXPECT_TRUE(vDraws[0]->m_BodyAfterOutlines);
	EXPECT_EQ(vDraws[1]->m_TextColor.a, 0.f);
	EXPECT_EQ(vDraws[1]->m_TextOutlineColor.a, 0.4f);
	EXPECT_TRUE(vDraws[1]->m_BodyAfterOutlines);
	EXPECT_FALSE(vDraws[2]->m_BodyAfterOutlines);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_EQ(pDraw->m_OutlineCount, std::size(aLayers));
		ASSERT_NE(pDraw->m_pOutlines, nullptr);
		EXPECT_EQ(pDraw->m_State.m_ScreenTL, vec2(1, 2) - Body.m_Offset);
		EXPECT_EQ(pDraw->m_State.m_ScreenBR, vec2(301, 202) - Body.m_Offset);
		for(unsigned i = 0; i < pDraw->m_OutlineCount; ++i)
		{
			auto State = pDraw->m_State;
			State.m_ScreenTL = vec2(1, 2) - aLayers[i].m_Offset;
			State.m_ScreenBR = vec2(301, 202) - aLayers[i].m_Offset;
			EXPECT_EQ(pDraw->m_pOutlines[i].m_Transform, State.ScreenTransform());
			EXPECT_EQ(pDraw->m_pOutlines[i].m_Color, aLayers[i].m_Color);
		}
	}
}

TEST_F(CGraphicsDrawStreamTest, TextRingsShareOnlyBitIdenticalColorsAndKeepEveryProjection)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	CCommandBuffer::SVertex aVertices[4]{};
	const int Buffer = Graphics.CreateBufferObject(sizeof(aVertices), aVertices, 0);
	SBufferContainerInfo Info{sizeof(CCommandBuffer::SVertex), Buffer, {{2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0}}};
	int Container = Graphics.CreateBufferContainer(&Info);
	ASSERT_GE(Container, 0);
	m_pGraphics->Swap();

	Graphics.MapScreen(1, 2, 301, 202);
	Graphics.BlendNormal();
	using TDraw = CCommandBuffer::SCommand_RenderText;
	IGraphics::STextOutlineLayer aLayers[56];
	for(unsigned i = 0; i < std::size(aLayers); ++i)
		aLayers[i] = {{i * 0.37f - 4.f, 6.125f - i * 0.19f}, ColorRGBA(0.3f, 0.25f, 0.125f, (1 + i / 4) * 0.03f)};
	const IGraphics::STextBody Body{{2.85f, 3.2f}, ColorRGBA(1, 1, 1, 0.7f), ColorRGBA(0, 0, 1, 0.4f)};
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body));
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, std::span(aLayers).first(55), Body));
	auto &Last = aLayers[55].m_Color;
	Last.a = std::nextafter(Last.a, 1.f);
	ASSERT_TRUE(Graphics.RenderTextLayers(Container, 1, 1, Fill, Outline, aLayers, Body));
	Graphics.DeleteBufferContainer(Container);
	Graphics.UnloadTextTextures(Fill, Outline);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto *pGrouped = vDraws[0];
	ASSERT_TRUE(pGrouped->ValidOutlines());
	ASSERT_TRUE(pGrouped->m_BodyAfterOutlines);
	ASSERT_NE(pGrouped->m_pOutlineGroups, nullptr);
	ASSERT_EQ(pGrouped->m_OutlineCount, std::size(aLayers));
	for(unsigned i = 0; i < pGrouped->m_OutlineCount; ++i)
	{
		const auto &Group = pGrouped->m_pOutlineGroups[i / 4];
		auto State = pGrouped->m_State;
		State.m_ScreenTL = vec2(1, 2) - aLayers[i].m_Offset;
		State.m_ScreenBR = vec2(301, 202) - aLayers[i].m_Offset;
		EXPECT_EQ(Group.m_aTransforms[i % 4], State.ScreenTransform());
		EXPECT_EQ(Group.m_Color, aLayers[i / 4 * 4].m_Color);
	}
	ASSERT_NE(vDraws[1]->m_pOutlines, nullptr);
	EXPECT_EQ(vDraws[1]->m_OutlineCount, 55u);
	ASSERT_NE(vDraws[2]->m_pOutlines, nullptr);
	EXPECT_EQ(vDraws[2]->m_pOutlines[55].m_Color.a, Last.a);
	EXPECT_NE(vDraws[2]->m_pOutlines[54].m_Color.a, Last.a);
}

TEST_F(CGraphicsDrawStreamTest, RotatedAndClippedTextKeepsAllCornersWithoutCreatingContainers)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();

	STextCharQuad Rect;
	for(int i = 0; i < 4; ++i)
	{
		auto &Corner = Rect.m_aVertices[i];
		Corner.m_X = Corner.m_U = i == 1 || i == 2 ? 16.f : 2.f;
		Corner.m_Y = Corner.m_V = i >= 2 ? 9.f : 1.f;
		Corner.m_Color.a = static_cast<unsigned char>(175 + i);
	}
	auto Rotated = Rect;
	Rotated.m_aVertices[2].m_X += 0.01f;
	auto Cropped = Rect;
	Cropped.m_aVertices[3].m_U += 0.125f;
	const auto Draw = [&](std::span<const STextCharQuad> Quads) {
		return Graphics.RenderTextStream(Quads, 16, Fill, Outline, ColorRGBA(1, 1, 1, 1), ColorRGBA(0, 0, 0, 0));
	};

	using TText = CCommandBuffer::SCommand_RenderText;
	Graphics.MapScreen(0.f, 0.f, 320.f, 240.f);
	ASSERT_TRUE(Draw({&Rect, 1}));
	ASSERT_TRUE(Draw({&Rotated, 1}));
	ASSERT_TRUE(Draw({&Cropped, 1}));
	ASSERT_TRUE(Draw({&Rect, 1}));
	const std::vector<STextCharQuad> vLong(TText::MAX_FREEFORM + 1, Rotated);
	ASSERT_TRUE(Draw(vLong));
	Graphics.UnloadTextTextures(Fill, Outline);
	EXPECT_FALSE(Draw({&Cropped, 1}));
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TText>();
	ASSERT_EQ(vDraws.size(), 5u);
	EXPECT_NE(vDraws[0]->m_pGlyphs, nullptr);
	ASSERT_NE(vDraws[1]->m_pFreeform, nullptr);
	EXPECT_EQ(vDraws[1]->m_DrawNum, 12);
	EXPECT_EQ(mem_comp(vDraws[1]->m_pFreeform, &Rotated, sizeof(Rotated)), 0);
	EXPECT_EQ(mem_comp(vDraws[1]->m_pFreeform + 1, &Cropped, sizeof(Cropped)), 0);
	EXPECT_NE(vDraws[2]->m_pGlyphs, nullptr);
	EXPECT_EQ(vDraws[3]->m_DrawNum, static_cast<int>(TText::MAX_FREEFORM * 6));
	EXPECT_EQ(vDraws[4]->m_DrawNum, 6);
	ASSERT_NE(vDraws[4]->m_pFreeform, nullptr);
	EXPECT_EQ(mem_comp(vDraws[4]->m_pFreeform, &Rotated, sizeof(Rotated)), 0);
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_CreateBufferObject>().empty());
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_CreateBufferContainer>().empty());
}

TEST_F(CGraphicsDrawStreamTest, TextGridCopiesOnlyValidDataAndRespectsSamplingAndBlendFallback)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextGridVectors = 8;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	IGraphics::CTextureHandle Fill, Outline;
	ASSERT_TRUE(Graphics.LoadTextTextures(1, 1, Fill, Outline, static_cast<uint8_t *>(std::calloc(1, 1)), static_cast<uint8_t *>(std::calloc(1, 1))));
	m_pGraphics->Swap();
	Graphics.MapScreen(1.f, 2.f, 301.f, 202.f);
	Graphics.BlendNormal();
	ASSERT_EQ(Graphics.TextGridVectors(), 8u);
	std::array<uint32_t, 4 + STextGridView::GlyphWords(2, 1)> aGrid{2, 1, STextGridView::GlyphWords(2, 1), 1};
	const auto Draw = [&] { Graphics.RenderTextGrid({aGrid}, 1, Fill, Outline, ColorRGBA(0.5f, 0.7f, 0.8f, 0.9f)); };
	aGrid[4] = 101u;
	Draw();
	aGrid[4] = 202u;
	aGrid[3] = 2;
	Draw();
	aGrid[3] = 1;
	Graphics.BlendNone();
	EXPECT_EQ(Graphics.TextGridVectors(), 0u);
	Draw();
	Graphics.BlendNormal();
	Graphics.UnloadTextTextures(Fill, Outline);
	Draw();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderText>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto Grid = vDraws.front()->m_Grid;
	ASSERT_TRUE(Grid.Valid(8));
	EXPECT_EQ(Grid.m_Words[4], 101u);
	EXPECT_EQ(vDraws.front()->m_DrawNum, 12);
	EXPECT_EQ(vDraws.front()->m_TextColor.a, 0.9f);

	uint32_t Actual = 0;
	m_Probe.m_TextGridVectors = 0;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(4, Actual));
	EXPECT_EQ(Graphics.TextGridVectors(), 0u);
	m_Probe.m_TextGridVectors = STextGridView::MAX_VECTORS + 1;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(0, Actual));
	EXPECT_EQ(Graphics.TextGridVectors(), STextGridView::MAX_VECTORS);
}

TEST_F(CGraphicsDrawStreamTest, SamplingRefreshesOnlyAvailableTextPipelinesAtTheExistingHandoff)
{
	m_Probe.m_QuadContainers = true;
	m_Probe.m_TextBuffering = true;
	m_Probe.m_TextStream = true;
	m_Probe.m_TextOutlines = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	ASSERT_TRUE(m_pGraphics->SupportsTextStream());
	ASSERT_TRUE(m_pGraphics->SupportsTextOutlines());

	const auto Submissions = m_Probe.m_Submissions;
	uint32_t Actual = 0;
	m_Probe.m_TextStream = false;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(4, Actual));
	EXPECT_EQ(Actual, 4u);
	EXPECT_FALSE(m_pGraphics->SupportsTextStream());
	EXPECT_TRUE(m_pGraphics->SupportsTextOutlines());

	m_Probe.m_TextStream = true;
	m_Probe.m_TextOutlines = false;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(2, Actual));
	EXPECT_EQ(Actual, 2u);
	EXPECT_TRUE(m_pGraphics->SupportsTextStream());
	EXPECT_FALSE(m_pGraphics->SupportsTextOutlines());

	m_Probe.m_TextOutlines = true;
	ASSERT_TRUE(m_pGraphics->SetMultiSampling(0, Actual));
	EXPECT_EQ(Actual, 0u);
	EXPECT_TRUE(m_pGraphics->SupportsTextStream());
	EXPECT_TRUE(m_pGraphics->SupportsTextOutlines());
	EXPECT_EQ(m_Probe.m_Submissions, Submissions + 3);
}

TEST_F(CGraphicsDrawStreamTest, ZeroRadiusRectanglesSubmitOnlyTheirVisibleQuads)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const ColorRGBA Color(1.0f, 0.5f, 0.0f, 0.75f);
	Graphics.DrawRect(10.0f, 20.0f, 80.0f, 40.0f, Color, IGraphics::CORNER_NONE, 0.0f);
	Graphics.DrawRect(100.0f, 20.0f, 80.0f, 40.0f, Color, IGraphics::CORNER_ALL, 0.0f);
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Quads = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand);
		ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::QUADS);
		ASSERT_NE(pRender->m_pVertices, nullptr);
		for(unsigned i = 0; i < pRender->m_PrimCount; ++i)
		{
			ASSERT_LT(Quads, 2u);
			const auto *pQuad = pRender->m_pVertices + i * 4;
			const float Left = Quads == 0 ? 10.0f : 100.0f;
			EXPECT_EQ(pQuad[0].m_Pos, vec2(Left, 20.0f));
			EXPECT_EQ(pQuad[1].m_Pos, vec2(Left + 80.0f, 20.0f));
			EXPECT_EQ(pQuad[2].m_Pos, vec2(Left + 80.0f, 60.0f));
			EXPECT_EQ(pQuad[3].m_Pos, vec2(Left, 60.0f));
			for(int Vertex = 0; Vertex < 4; ++Vertex)
				EXPECT_EQ(pQuad[Vertex].m_Color, CCommandBuffer::SColor(255, 128, 0, 191));
			++Quads;
		}
	}
	EXPECT_EQ(Quads, 2u);
}

TEST_F(CGraphicsDrawStreamTest, EditorQuadDragSubmitsSnapLineBeforeTheNextHandleBatch)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	m_pGraphics->Swap();

	Graphics.TextureSet(Texture);
	const CEditor::SAlignmentInfo aAlignments[] = {
		{{i2fx(10), i2fx(20)}, i2fx(26), CEditor::EAxis::AXIS_X, 0, 0},
	};
	const CEditor::SQuadDragGuides Guides{CEditor::EAxis::AXIS_NONE, {i2fx(26), i2fx(20)}, {i2fx(30), i2fx(20)}, {i2fx(4), 0}, aAlignments};
	Guides.Draw(Graphics, 1.0f);

	Graphics.TextureClear();
	Graphics.QuadsBegin();
	IGraphics::CQuadItem Handle(30, 20, 5, 5);
	Graphics.QuadsDraw(&Handle, 1);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_FALSE(vDraws.empty());
	const auto *pFirst = vDraws.front();
	ASSERT_EQ(pFirst->m_PrimType, EPrimitiveType::QUADS);
	ASSERT_GT(pFirst->m_PrimCount, 0u);
	ASSERT_NE(pFirst->m_pVertices, nullptr);
	EXPECT_EQ(pFirst->m_State.m_Texture, -1);
	EXPECT_EQ(pFirst->m_pVertices[0].m_Pos, vec2(10, 20));
	EXPECT_EQ(pFirst->m_pVertices[2].m_Pos, vec2(30, 21));
	const auto *pLast = vDraws.back();
	ASSERT_EQ(pLast->m_PrimType, EPrimitiveType::QUADS);
	ASSERT_GT(pLast->m_PrimCount, 0u);
	ASSERT_NE(pLast->m_pVertices, nullptr);
	EXPECT_EQ(pLast->m_pVertices[4 * (pLast->m_PrimCount - 1)].m_Pos, vec2(27.5f, 17.5f));
}

TEST_F(CGraphicsDrawStreamTest, EditorQuadDragDrawsLockedAxisAndSelectionBoundsWithoutSnapLines)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	const CEditor::SAxisAlignedBoundingBox Bounds{{{0, 0}, {i2fx(20), 0}, {0, i2fx(10)}, {i2fx(20), i2fx(10)}, {i2fx(10), i2fx(5)}}};
	const CEditor::SQuadDragGuides Guides{CEditor::EAxis::AXIS_Y, {i2fx(10), i2fx(5)}, {i2fx(10), i2fx(15)}, {0, i2fx(10)}, {}, &Bounds};
	Guides.Draw(*m_pGraphics, 2.0f);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto *pDraw = vDraws.front();
	ASSERT_EQ(pDraw->m_PrimType, EPrimitiveType::QUADS);
	ASSERT_EQ(pDraw->m_PrimCount, 7u);
	ASSERT_NE(pDraw->m_pVertices, nullptr);
	EXPECT_EQ(pDraw->m_pVertices[0].m_Pos, vec2(9, 5));
	EXPECT_EQ(pDraw->m_pVertices[2].m_Pos, vec2(11, 15));
	EXPECT_EQ(pDraw->m_pVertices[8].m_Pos, vec2(0, 10));
	EXPECT_EQ(pDraw->m_pVertices[24].m_Pos, vec2(5, 10));
}

TEST_F(CGraphicsDrawStreamTest, HudCaptureMeasuresTheClippedDrawAndOnlyTransformsItsSubmittedCommands)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	ASSERT_EQ(Graphics.ScreenWidth(), 800);
	ASSERT_EQ(Graphics.ScreenHeight(), 600);
	Graphics.MapScreen(10, 20, 410, 320);
	Graphics.TextureClear();
	const IGraphics::CQuadItem Item(50, 50, 280, 240);
	auto Draw = [&]() {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTL(&Item, 1);
		Graphics.QuadsEnd();
	};

	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 1.5f;
	Capture.m_Offset = vec2(-0.125f, 0.125f);
	Graphics.SetHudCapture(&Capture);
	Graphics.ClipEnable(200, 120, 320, 180);
	Draw();
	Graphics.SetHudCapture(nullptr);
	Graphics.ClipDisable();
	Draw();
	m_pGraphics->Swap();

	EXPECT_TRUE(Capture.Visible());
	EXPECT_EQ(Capture.m_Min, vec2(0.25f, 0.2f));
	EXPECT_EQ(Capture.m_Max, vec2(0.65f, 0.5f));
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	int Renders = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &State = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand)->m_State;
		if(Renders++ == 0)
		{
			EXPECT_NEAR(State.m_ScreenTL.x, 43.33333f, 0.0001f);
			EXPECT_FLOAT_EQ(State.m_ScreenTL.y, -5.0f);
			EXPECT_FLOAT_EQ(State.m_ScreenBR.x, 310.0f);
			EXPECT_FLOAT_EQ(State.m_ScreenBR.y, 195.0f);
			EXPECT_TRUE(State.m_ClipEnable);
			EXPECT_EQ(State.m_ClipX, 200);
			EXPECT_EQ(State.m_ClipY, 75);
			EXPECT_EQ(State.m_ClipW, 480);
			EXPECT_EQ(State.m_ClipH, 270);
		}
		else
		{
			EXPECT_EQ(State.m_ScreenTL, vec2(10, 20));
			EXPECT_EQ(State.m_ScreenBR, vec2(410, 320));
			EXPECT_FALSE(State.m_ClipEnable);
		}
	}
	EXPECT_EQ(Renders, 2);
}

TEST_F(CGraphicsDrawStreamTest, DisabledTracyKeepsMapAndHudVerticesInOneBatch)
{
	g_Config.m_QmTracy = 0;
	g_Config.m_QmTracyGpuZones = 1;
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	const IGraphics::CQuadItem Left(10.0f, 20.0f, 5.0f, 5.0f);
	const IGraphics::CQuadItem Right(30.0f, 20.0f, 5.0f, 5.0f);
	Graphics.TextureClear();
	Graphics.QuadsBegin();
	Graphics.TracyGpuMarker("GpuZoneFgQuad", true);
	Graphics.QuadsDrawTL(&Left, 1);
	Graphics.TracyGpuMarker("GpuZoneFgQuad", false);
	Graphics.TracyGpuMarker("GpuZoneHud", true);
	Graphics.QuadsDrawTL(&Right, 1);
	Graphics.TracyGpuMarker("GpuZoneHud", false);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	int RenderCommands = 0;
	for(const auto *pCommand = m_Probe.m_pSubmitted->Head(); pCommand; pCommand = pCommand->m_pNext)
	{
		EXPECT_NE(pCommand->m_Cmd, CCommandBuffer::CMD_TRACY_GPU_MARKER);
		if(pCommand->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		++RenderCommands;
		const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCommand);
		ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::QUADS);
		ASSERT_EQ(pRender->m_PrimCount, 2u);
		ASSERT_NE(pRender->m_pVertices, nullptr);
		EXPECT_FLOAT_EQ(pRender->m_pVertices[0].m_Pos.x, 10.0f);
		EXPECT_FLOAT_EQ(pRender->m_pVertices[4].m_Pos.x, 30.0f);
	}
	EXPECT_EQ(RenderCommands, 1);
}

TEST_F(CGraphicsDrawStreamTest, ProjectedPanelsShareIndicesButRetainPerPanelOpacityAndOrder)
{
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_W = 128.f;
	Panel.m_H = 64.f;
	Panel.m_Rounding = 16.f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Panel.m_TiltX = 0.25f;
	Panel.m_EdgeFeather = 1.f;
	constexpr unsigned Capacity = material::surface::MAX_BATCH;
	for(unsigned i = 0; i <= Capacity; ++i)
	{
		Panel.m_Alpha = i % 2 ? 0.25f : 0.5f;
		Panel.m_X = 10.f * i;
		Graphics.DrawRenderTarget(Target, Panel);
	}
	Panel.m_Corners = IGraphics::CORNER_TL;
	Graphics.DrawRenderTarget(Target, Panel);
	m_pGraphics->Swap();
	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderTarget_Draw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto &Shape = material::surface::Layout(material::ESurfacePattern::FEATHER_GRID);
	ASSERT_EQ(vDraws[0]->m_Pattern, material::ESurfacePattern::FEATHER_GRID);
	ASSERT_EQ(vDraws[0]->VertexCount(), Shape.m_Vertices * Capacity);
	ASSERT_EQ(vDraws[1]->VertexCount(), Shape.m_Vertices);
	EXPECT_EQ(vDraws[2]->m_Pattern, material::ESurfacePattern::PARTIAL_GRID_1);
	EXPECT_EQ(vDraws[2]->m_pVertices[0].m_Color.a, 0);
	EXPECT_EQ(vDraws[2]->m_pVertices[1].m_Color.a, 128);
	for(unsigned i = 0; i <= Capacity; ++i)
	{
		const auto *pPoints = vDraws[i / Capacity]->m_pVertices + i % Capacity * Shape.m_Vertices;
		EXPECT_EQ(pPoints[0].m_Color.a, 0);
		const auto *pInner = std::find_if(pPoints, pPoints + Shape.m_Vertices, [](const auto &V) { return V.m_Color.a != 0; });
		ASSERT_NE(pInner, pPoints + Shape.m_Vertices);
		EXPECT_EQ(pInner->m_Color.a, i % 2 ? 64 : 128);
		EXPECT_NEAR(pPoints[0].m_Pos.x, vDraws[0]->m_pVertices[0].m_Pos.x + 10.f * i, 0.0001f);
	}
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsDrawStreamTest, RoundedPanelReusesOnlyGeometryAndKeepsEachDrawIndependent)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	auto Target = Graphics.CreateRenderTarget(320, 240);
	auto Other = Graphics.CreateRenderTarget(320, 240);
	ASSERT_TRUE(Target.IsValid());
	ASSERT_TRUE(Other.IsValid());
	m_pGraphics->Swap();

	IGraphics::SRenderTargetDrawParams Panel;
	Panel.m_X = 8.0f;
	Panel.m_Y = 16.0f;
	Panel.m_W = 128.0f;
	Panel.m_H = 64.0f;
	Panel.m_Rounding = 16.0f;
	Panel.m_Corners = IGraphics::CORNER_ALL;
	Graphics.MapScreen(0, 0, 320, 240);
	Graphics.DrawRenderTarget(Target, Panel);
	Graphics.MapScreen(40, 20, 360, 260);
	Panel.m_Opaque = true;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_Alpha = 0.5f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_U0 = 0.5f;
	Panel.m_V0 = 0.0f;
	Panel.m_V1 = 1.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_Rounding = 8.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	Panel.m_TopShade = 1.0f;
	Graphics.DrawRenderTarget(Other, Panel);
	// 同一批次绘制更多面板，之前的指令仍须拥有各自的顶点数据。
	Panel.m_TopShade = 0.0f;
	for(int i = 0; i < 24; ++i)
	{
		Panel.m_X += 1.0f;
		Graphics.DrawRenderTarget(Target, Panel);
	}
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	std::vector<const CCommandBuffer::SCommand_RenderTarget_Draw *> vpDraws;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_DRAW)
		{
			const auto *pDraw = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pCmd);
			ASSERT_NE(pDraw->m_pVertices, nullptr);
			ASSERT_GT(pDraw->m_PrimCount, 1u);
			vpDraws.push_back(pDraw);
		}
	}
	ASSERT_EQ(vpDraws.size(), 3u);
	EXPECT_EQ(vpDraws[0]->m_TargetId, Target.Id());
	EXPECT_EQ(vpDraws[1]->m_TargetId, Other.Id());
	EXPECT_EQ(vpDraws[2]->m_TargetId, Target.Id());
	EXPECT_NE(vpDraws[0]->m_State.m_BlendMode, vpDraws[1]->m_State.m_BlendMode);
	EXPECT_EQ(vpDraws[0]->m_State.m_ScreenTL, vec2(0, 0));
	EXPECT_EQ(vpDraws[1]->m_State.m_ScreenTL, vec2(40, 20));
	const unsigned Quads = vpDraws[0]->m_PrimCount;
	ASSERT_EQ(vpDraws[1]->m_PrimCount, Quads * 5);
	ASSERT_EQ(vpDraws[2]->m_PrimCount, Quads * 24);
	const unsigned Stride = Quads * 4;
	for(unsigned i = 0; i < Stride; ++i)
	{
		const auto &First = vpDraws[0]->m_pVertices[i];
		const auto &Second = vpDraws[1]->m_pVertices[i];
		ASSERT_EQ(First.m_Pos, Second.m_Pos);
		ASSERT_EQ(First.m_Tex, Second.m_Tex);
		ASSERT_EQ(First.m_Color, Second.m_Color);
	}
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Pos, vec2(24, 32));
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Tex, vec2(0.125f, 0.75f));
	EXPECT_EQ(vpDraws[0]->m_pVertices[0].m_Color.a, 255);
	EXPECT_EQ(vpDraws[1]->m_pVertices[Stride].m_Color.a, 128);
	EXPECT_EQ(vpDraws[1]->m_pVertices[2 * Stride].m_Tex, vec2(0.5625f, 0.25f));
	EXPECT_EQ(vpDraws[1]->m_pVertices[3 * Stride].m_Pos, vec2(16, 24));
	EXPECT_LT(vpDraws[1]->m_pVertices[4 * Stride].m_Color.r, 255);
	for(unsigned i = 0; i < 24; ++i)
		EXPECT_EQ(vpDraws[2]->m_pVertices[i * Stride].m_Pos, vec2(17.f + i, 24.f));
	Graphics.DestroyRenderTarget(&Other);
	Graphics.DestroyRenderTarget(&Target);
}

TEST_F(CGraphicsDrawStreamTest, WireMeshAndOrdinaryLinesPreserveEndpointColorsAndMarkerOrder)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	m_pGraphics->TextureClear();
	m_pGraphics->LinesBegin();
	m_pGraphics->SetColor2(ColorRGBA(1, 0, 0, 1), ColorRGBA(0, 1, 0, 1));
	const vec2 aPoints[] = {{1, 2}, {3, 4}};
	const std::array<int, 2> aEdges[] = {{1, 0}};
	m_pGraphics->LinesDrawSolid(aPoints, aEdges, 0.5f);
	const IGraphics::CLineItem Extra(7, 8, 9, 10);
	m_pGraphics->LinesDraw(&Extra, 1);
	m_pGraphics->LinesEnd();
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Count = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::LINES);
		ASSERT_NE(Draw.m_pSolid, nullptr);
		ASSERT_EQ(Draw.m_PrimCount, 6u);
		EXPECT_EQ(Draw.m_pSolid[0].m_Color, GL_SColor(255, 0, 0, 255));
		EXPECT_EQ(Draw.m_pSolid[1].m_Color, GL_SColor(0, 255, 0, 255));
		EXPECT_EQ(Draw.m_pSolid[0].m_Pos, aPoints[1]);
		EXPECT_EQ(Draw.m_pSolid[1].m_Pos, aPoints[0]);
		EXPECT_EQ(Draw.m_pSolid[2].m_Pos, vec2(0.5f, 2));
		EXPECT_EQ(Draw.m_pSolid[5].m_Pos, vec2(1, 2.5f));
		EXPECT_EQ(Draw.m_pSolid[9].m_Pos, vec2(3, 4.5f));
		EXPECT_EQ(Draw.m_pSolid[11].m_Pos, vec2(9, 10));
		++Count;
	}
	EXPECT_EQ(Count, 1u);
}

TEST_F(CGraphicsDrawStreamTest, SolidTrianglesKeepThreeVerticesAcrossStreamBoundaryAndEmptyLists)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	const size_t Limit = CCommandBuffer::MAX_VERTICES / 3;
	std::vector<IGraphics::TSolidTriangle> vMesh(Limit + 1);
	vMesh.front()[0] = {{1, 2}, {1, 2, 3, 4}};
	vMesh.back()[2] = {{5, 6}, {7, 8, 9, 10}};
	const IGraphics::SSolidTriangleList aLists[] = {{{}, {0, 0}}, {vMesh, {3, 4}}, {{vMesh.data(), 1}, {8, 9}}};
	m_pGraphics->TextureClear();
	m_pGraphics->TrianglesBegin();
	m_pGraphics->TrianglesDrawSolid(aLists);
	m_pGraphics->TrianglesEnd();
	m_pGraphics->Swap();
	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Index = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::TRIANGLES);
		ASSERT_NE(Draw.m_pSolid, nullptr);
		if(Index++ == 0)
		{
			ASSERT_EQ(Draw.m_PrimCount, Limit);
			EXPECT_EQ(Draw.m_pSolid[0].m_Pos, vec2(4, 6));
			EXPECT_EQ(Draw.m_pSolid[0].m_Color, GL_SColor(1, 2, 3, 4));
		}
		else
		{
			ASSERT_EQ(Draw.m_PrimCount, 2u);
			EXPECT_EQ(Draw.m_pSolid[2].m_Pos, vec2(8, 10));
			EXPECT_EQ(Draw.m_pSolid[2].m_Color, GL_SColor(7, 8, 9, 10));
			EXPECT_EQ(Draw.m_pSolid[3].m_Pos, vec2(9, 11));
		}
	}
	EXPECT_EQ(Index, 2u);
}

TEST_F(CGraphicsDrawStreamTest, SolidStreamKeepsIntersectingGeometryAndSplitsFormatsAndBlendModes)
{
	m_Probe.m_SolidStream = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	g_Config.m_GfxQuadAsTriangle = 0;
	m_pGraphics->Swap();

	const qm_tee_trail::SQuad Across = {
		{{-10, 1}, {20, 2}, {20, 6}, {-10, 5}},
		{{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 0.25f}, {1, 1, 0, 0.75f}},
		false};
	auto Outside = Across;
	for(auto &Point : Outside.m_aPos)
		Point.y += 30;
	auto Glow = Across;
	Glow.m_Additive = true;
	const qm_tee_trail::SQuad aQuads[] = {Outside, Across, Glow, Outside, Glow, Across};
	material::CSolidMesh Mesh;
	qm_tee_trail::AppendVisible(Mesh, aQuads, {0, 0}, {10, 10});
	ASSERT_EQ(Mesh.Size(), 4u);
	Mesh.Draw(*m_pGraphics);
	Mesh.clear();

	// 相同混合模式的相邻压缩提交能合并，普通顶点不能拼进压缩数据。
	m_pGraphics->QuadsBegin();
	const IGraphics::TSolidQuad Solid = {{{{2, 3}, {1, 2, 3, 4}}, {}, {}, {}}};
	m_pGraphics->QuadsDrawSolid({&Solid, 1});
	const IGraphics::CQuadItem Next(0, 0, 2, 2);
	m_pGraphics->QuadsDrawTL(&Next, 1);
	m_pGraphics->QuadsEnd();
	m_pGraphics->Swap();

	ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
	unsigned Index = 0;
	for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
	{
		if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
			continue;
		const auto &Draw = *static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
		ASSERT_EQ(Draw.m_PrimType, EPrimitiveType::QUADS);
		EXPECT_EQ(Draw.m_State.m_BlendMode, Index == 1 ? EBlendMode::ADDITIVE : EBlendMode::ALPHA);
		if(Index < 3)
		{
			ASSERT_NE(Draw.m_pSolid, nullptr);
			EXPECT_EQ(Draw.m_pVertices, nullptr);
			ASSERT_EQ(Draw.m_PrimCount, Index == 0 ? 1u : 2u);
			EXPECT_EQ(Draw.m_pSolid[2].m_Pos, Across.m_aPos[2]);
			EXPECT_EQ(Draw.m_pSolid[2].m_Color, GL_SColor(255, 255, 0, 191));
			EXPECT_EQ(Draw.m_pSolid[3].m_Color, GL_SColor(0, 0, 255, 64));
			if(Index == 2)
				EXPECT_EQ(Draw.m_pSolid[4].m_Color, GL_SColor(1, 2, 3, 4));
		}
		else
		{
			EXPECT_EQ(Draw.m_pSolid, nullptr);
			EXPECT_NE(Draw.m_pVertices, nullptr);
		}
		++Index;
	}
	EXPECT_EQ(Index, 4u);
}

TEST_F(CGraphicsDrawStreamTest, PackedQuadsSurviveVertexBufferRolloverAfterAnImmediateDraw)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		const size_t VerticesPerQuad = Triangles ? 6 : 4;
		std::vector<IGraphics::TQuadVertices> vQuads(CCommandBuffer::MAX_VERTICES / VerticesPerQuad + 11);
		for(size_t i = 0; i < vQuads.size(); ++i)
		{
			for(auto &Vertex : vQuads[i])
				Vertex.m_Pos.x = static_cast<float>(i);
		}
		const IGraphics::CQuadItem Prefix(-1, 2, 4, 3);
		m_pGraphics->QuadsBegin();
		m_pGraphics->QuadsDrawTL(&Prefix, 1);
		m_pGraphics->QuadsDrawVertices(vQuads);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		size_t Seen = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_NE(pRender->m_pVertices, nullptr);
			const size_t Count = pRender->m_PrimCount * (Triangles ? 3 : 4);
			ASSERT_EQ(Count % VerticesPerQuad, 0u);
			for(size_t i = 0; i < Count; ++i, ++Seen)
			{
				if(Seen == 0)
					EXPECT_EQ(pRender->m_pVertices[i].m_Pos, vec2(-1, 2));
				if(Seen >= VerticesPerQuad)
					ASSERT_FLOAT_EQ(pRender->m_pVertices[i].m_Pos.x, static_cast<float>(Seen / VerticesPerQuad - 1));
			}
		}
		EXPECT_EQ(Seen, (vQuads.size() + 1) * VerticesPerQuad);
	}
}

TEST_F(CGraphicsDrawStreamTest, RingInstancesKeepIndependentRotationTintAndSweepInSubmissionOrder)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->MapScreen(0, 0, 100, 100);
	IGraphics::SProceduralRingParams Ring{};
	Ring.m_Rect = {10.f, 20.f, 8.f, 4.f};
	Ring.m_Color = ColorRGBA(0.f, 0.5f, 1.f, 0.25f);
	Ring.m_RingEndAngle = 6.2831853f;
	m_pGraphics->RenderProceduralRing(Ring);
	Ring.m_Color = ColorRGBA(1.f, 0.f, 0.f, 0.5f);
	Ring.m_RingInnerRadius = 0.25f;
	Ring.m_RingStartAngle = -1.25f;
	Ring.m_RingEndAngle = 1.25f;
	Ring.m_Rotation = 1.5707963f;
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->ClipEnable(1, 2, 20, 30);
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->Clear(0.f, 0.f, 0.f, true);
	m_pGraphics->RenderProceduralRing(Ring);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralRing>();
	ASSERT_EQ(vDraws.size(), 3u);
	ASSERT_EQ(vDraws[0]->m_Count, 2u);
	EXPECT_EQ(vDraws[1]->m_Count, 1u);
	EXPECT_EQ(vDraws[2]->m_Count, 1u);
	EXPECT_FALSE(vDraws[0]->m_State.m_ClipEnable);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	const auto &First = vDraws[0]->m_pInstances[0];
	const auto &Second = vDraws[0]->m_pInstances[1];
	EXPECT_EQ(First.m_Pos01, vec4(10.f, 20.f, 18.f, 20.f));
	EXPECT_EQ(First.m_Pos23, vec4(18.f, 24.f, 10.f, 24.f));
	EXPECT_EQ(First.m_Color, GL_SColor(0, 128, 255, 64));
	EXPECT_EQ(First.m_Ring, vec4(0.f, 0.5f, 0.f, 6.2831853f));
	EXPECT_NEAR(Second.m_Pos01.x, 16.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos01.y, 18.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos23.x, 12.f, 0.0001f);
	EXPECT_NEAR(Second.m_Pos23.y, 26.f, 0.0001f);
	EXPECT_EQ(Second.m_Color, GL_SColor(255, 0, 0, 128));
	EXPECT_EQ(Second.m_Ring, vec4(0.25f, 0.5f, -1.25f, 1.25f));
}

TEST_F(CGraphicsDrawStreamTest, ProceduralInstancesOnlyMergeAcrossUnchangedPaletteAndTime)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	IGraphics::SProceduralEntityBatchParams Params{};
	IGraphics::SProceduralEntityInstance aCells[] = {
		{{-0.25f, 3.75f}, {31.75f, 35.75f}, {15, 201, 42, 255}},
		{{31.75f, 3.75f}, {63.75f, 35.75f}, {128, 101, 15, 255}},
	};
	m_pGraphics->RenderProceduralEntityBatch(Params, {});
	m_pGraphics->RenderProceduralEntityBatch(Params, std::span(aCells).first(1));
	m_pGraphics->RenderProceduralEntityBatch(Params, aCells);
	Params.m_aWallColors[1].w = 0.25f;
	m_pGraphics->RenderProceduralEntityBatch(Params, aCells);
	Params.m_Params0.x = 1.0f;
	m_pGraphics->RenderProceduralEntityBatch(Params, std::span(aCells).last(1));
	IGraphics::CProceduralEntitySurface Surface;
	std::vector<IGraphics::SProceduralEntityInstance> vCells{aCells[1]};
	Surface.Publish(vCells);
	const auto *pGeometry = Surface.Instances().data();
	const uint64_t Key = Surface.Key();
	m_pGraphics->RenderProceduralEntitySurface(Params, Surface);
	Surface.Recycle(vCells);
	aCells[1].m_Min = {};
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralEntityBatch>();
	ASSERT_EQ(vDraws.size(), 4u);
	ASSERT_EQ(vDraws[3]->m_Count, 1u);
	EXPECT_EQ(vDraws[3]->m_pInstances, pGeometry);
	EXPECT_EQ(vDraws[3]->m_CacheKey, Key);
	EXPECT_NE(Key, 0u);
	ASSERT_EQ(vDraws[0]->m_Count, 3u);
	ASSERT_EQ(vDraws[1]->m_Count, 2u);
	ASSERT_EQ(vDraws[2]->m_Count, 1u);
	EXPECT_EQ(vDraws[0]->m_pInstances[0].m_Material, GL_SColor(15, 201, 42, 255));
	EXPECT_EQ(vDraws[0]->m_pInstances[1].m_Min, vec2(-0.25f, 3.75f));
	EXPECT_EQ(vDraws[0]->m_pInstances[2].m_Max, vec2(63.75f, 35.75f));
	EXPECT_EQ(vDraws[2]->m_pInstances[0].m_Min, vec2(31.75f, 3.75f));
	EXPECT_FLOAT_EQ(vDraws[0]->m_Params.m_aWallColors[1].w, 0.0f);
	EXPECT_FLOAT_EQ(vDraws[1]->m_Params.m_aWallColors[1].w, 0.25f);
	EXPECT_FLOAT_EQ(vDraws[1]->m_Params.m_Params0.x, 0.0f);
	EXPECT_FLOAT_EQ(vDraws[2]->m_Params.m_Params0.x, 1.0f);
}

TEST_F(CGraphicsDrawStreamTest, OversizedProceduralEntityBatchPreservesQuadOrderAcrossCommands)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	constexpr int MaxQuads = CCommandBuffer::MAX_VERTICES / 4;
	constexpr int TotalQuads = MaxQuads + 17;
	std::vector<IGraphics::SProceduralEntityInstance> vCells(TotalQuads);
	for(size_t Index = 0; Index < vCells.size(); ++Index)
	{
		const float X = static_cast<float>(Index);
		vCells[Index] = {{X, -1.75f}, {X + 0.25f, 2.0f}, {15, 200, static_cast<unsigned char>(Index), 255}};
	}
	IGraphics::SProceduralEntityBatchParams Params{};
	Params.m_Params0.x = 42.0f;
	m_pGraphics->RenderProceduralEntityBatch(Params, vCells);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderProceduralEntityBatch>();
	ASSERT_EQ(vDraws.size(), 2u);
	size_t Seen = 0;
	for(const auto *pBatch : vDraws)
	{
		ASSERT_GT(pBatch->m_Count, 0u);
		ASSERT_LE(pBatch->m_Count, static_cast<unsigned>(MaxQuads));
		ASSERT_LE(Seen + pBatch->m_Count, vCells.size());
		EXPECT_FLOAT_EQ(pBatch->m_Params.m_Params0.x, Params.m_Params0.x);
		for(size_t Index = 0; Index < pBatch->m_Count; ++Index)
		{
			const auto &Expected = vCells[Seen++];
			const auto &Actual = pBatch->m_pInstances[Index];
			ASSERT_EQ(Actual.m_Min, Expected.m_Min);
			ASSERT_EQ(Actual.m_Max, Expected.m_Max);
			ASSERT_EQ(Actual.m_Material, Expected.m_Material);
		}
	}
	EXPECT_EQ(Seen, vCells.size());
}
