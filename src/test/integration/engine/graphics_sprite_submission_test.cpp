#include <engine/gfx/material.h>

#include <generated/data_types.h>

#include <game/client/components/qmclient/tee_trail_render.h>

#include <test/support/graphics_frontend.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>

using graphics_frontend_test::MakePixel;
using CGraphicsSpriteTest = graphics_frontend_test::CGraphicsFrontendTest;

TEST_F(CGraphicsSpriteTest, SpriteBatchesExtendAcrossContainersWithoutReusingTheirIndexOffsets)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Large = Graphics.CreateQuadContainer();
	const int Small = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem aItems[] = {{-4, -4, 8, 8}, {-8, -8, 16, 16}, {-12, -12, 24, 24}};
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Large, aItems, 3), 0);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Small, aItems, 1), 0);
	Graphics.TextureSet(Texture);
	Graphics.RenderQuadContainerAsSprite(Large, 2, 10, 20);
	Graphics.RenderQuadContainerAsSprite(Large, 2, 30, 40);
	Graphics.RenderQuadContainerAsSprite(Small, 0, 50, 60);
	Graphics.ClipEnable(0, 0, 100, 200);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect Rect{Texture, {70, 80}, {14, 16}, {1, 0, 0, 1}, 0.5f, {0.25f, 0, 0.75f, 1}};
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.RenderQuadContainerAsSprite(Small, 0, 90, 100);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	ASSERT_NE(vDraws[0]->m_pBatch, nullptr);
	ASSERT_EQ(vDraws[0]->m_pBatch->m_Count, 3u);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pBatch->ReadLayer(1).m_Geometry.x, 12.0f);
	EXPECT_FLOAT_EQ(vDraws[0]->m_pBatch->ReadLayer(2).m_Geometry.x, 4.0f);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	EXPECT_EQ(vDraws[1]->m_BufferContainerIndex, -1);
	EXPECT_EQ(vDraws[1]->m_pOffset, nullptr);
	const auto *pBatch = vDraws[1]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 2u);
	EXPECT_EQ(pBatch->ReadLayer(0).m_Geometry, vec4(7, 8, 0.5f, 0));
	EXPECT_EQ(pBatch->ReadLayer(0).m_Uv, Rect.m_Uv);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Geometry, vec4(4, 4, 0.5f, 0));
	EXPECT_EQ(pBatch->ReadLayer(1).m_Color, Rect.m_Color);
}

TEST_F(CGraphicsSpriteTest, ClippingBeforeSlotSelectionPreservesVisibleOrderAndInheritedStyles)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 1;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto A = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(A.IsValid() && B.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.ClipEnable(100, 50, 100, 80);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Container = Graphics.CreateQuadContainer();
	const IGraphics::CQuadItem Quad(-8, -8, 16, 16);
	ASSERT_EQ(Graphics.QuadContainerAddQuads(Container, &Quad, 1), 0);
	const IGraphics::SSpriteLayer aLayers[] = {
		{A, 0, {120, 100}, {1, 1}, {0, 1, 0, 1}, 0},
		{B, 0, {700, 400}, {1, 1}, {1, 0, 0, 1}, 0.5f},
		{A, 0, {202, 110}, {-1, 1}, {0, 0, 1, 1}, 0, true}};
	Graphics.RenderSpriteLayers(Container, aLayers);
	Graphics.TextureSet(B);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 300, 400);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect aRects[] = {
		{B, {100, 90}, {30, 30}, {1, 1, 1, 0}, 0},
		{B, {450, 90}, {30, 30}, {1, 1, 1, 1}, 0, {0, 0, 0.5f, 1}, true},
		{A, {210, 100}, {-40, 20}, {1, 1, 1, 1}, 0, {0, 0, 1, 1}, true}};
	Graphics.RenderSpriteRects(aRects);
	Graphics.BlendNone();
	Graphics.RenderSpriteRects(std::span(aRects).first(1));
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pBatch = vDraws[0]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 3u);
	EXPECT_EQ(pBatch->m_aTextures[0], A.Id());
	EXPECT_FALSE(pBatch->m_ExplicitUv);
	EXPECT_EQ(pBatch->ReadLayer(0).m_Color.g, 1.f);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Color.r, 1.f);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Geometry.z, 0.5f);
	ASSERT_NE(vDraws[1]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_aTextures[0], B.Id());
	EXPECT_EQ(vDraws[1]->m_pBatch->ReadLayer(0).m_Color.a, 0.f);
}

TEST_F(CGraphicsSpriteTest, MagnifiedMaskKeepsUvAndRestoresUnclippedBatchWhenAnotherLayerJoins)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	m_Probe.m_MaskTextures = true;
	m_Probe.m_QuadContainers = true;
	g_Config.m_GfxGLTextureLODBIAS = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image, Solid(MakePixel());
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_R));
	std::fill_n(Image.Image().m_pData, 32 * 32, 0);
	Image.Image().m_pData[9 * 32 + 22] = 1;
	const auto Mask = Graphics.LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	const auto Other = Graphics.LoadTextureRaw(Solid.Image(), 0);
	ASSERT_TRUE(Mask.IsValid() && Other.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect A{Mask, {80, 20}, {320, 320}, {1, 1, 1, 1}, 0, {1, 0, 0, 1}, true};
	const IGraphics::SSpriteRect B{Other, {720, 400}, {16, 16}, {1, 1, 1, 1}, 0};
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.ClipEnable(0, 0, 800, 600);
	Graphics.RenderSpriteRects({&B, 1});
	Graphics.ClipDisable();
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.RenderSpriteRects({&B, 1});
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const auto &First = vDraws[0]->m_State;
	ASSERT_NE(vDraws[0]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[0]->m_pBatch->ReadLayer(0).m_Uv, A.m_Uv);
	ASSERT_TRUE(First.m_ClipEnable);
	// 翻转后低透明度纹素位于 [170,180]×[110,120]，检查四周至少还有两纹素的过滤带。
	EXPECT_LE(First.m_ClipX, 150);
	EXPECT_GE(First.m_ClipX + First.m_ClipW, 200);
	EXPECT_LE(First.m_ClipY, 460);
	EXPECT_GE(First.m_ClipY + First.m_ClipH, 510);
	EXPECT_LT(First.m_ClipW, 80);
	EXPECT_LT(First.m_ClipH, 80);
	EXPECT_TRUE(vDraws[1]->m_State.m_ClipEnable);
	EXPECT_EQ(vDraws[1]->m_State.m_ClipW, 800);
	ASSERT_NE(vDraws[2]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[2]->m_pBatch->m_Count, 2u);
	EXPECT_FALSE(vDraws[2]->m_State.m_ClipEnable);

	// 下一层从旧容器入口追加时，也必须撤销前一层的临时裁剪。
	const int Container = Graphics.CreateQuadContainer();
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	ASSERT_EQ(Graphics.QuadContainerAddSprite(Container, 16.f), 0);
	Graphics.WrapClamp();
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.TextureSet(Other);
	Graphics.RenderQuadContainerAsSprite(Container, 0, 720, 400);
	m_pGraphics->Swap();
	const auto vAppended = Submitted<TDraw>();
	ASSERT_EQ(vAppended.size(), 1u);
	ASSERT_NE(vAppended[0]->m_pBatch, nullptr);
	EXPECT_EQ(vAppended[0]->m_pBatch->m_Count, 2u);
	EXPECT_FALSE(vAppended[0]->m_State.m_ClipEnable);
}

TEST_F(CGraphicsSpriteTest, ConsecutiveMasksShareTheUnionOfVisiblePixelsAndKeepSmallOverlays)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	m_Probe.m_MaskTextures = true;
	g_Config.m_GfxGLTextureLODBIAS = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image, Solid(MakePixel());
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_R));
	std::fill_n(Image.Image().m_pData, 32 * 32, 0);
	Image.Image().m_pData[16 * 32 + 15] = 1;
	const auto Mask = Graphics.LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	const auto Other = Graphics.LoadTextureRaw(Solid.Image(), 0);
	ASSERT_TRUE(Mask.IsValid() && Other.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect A{Mask, {80, 20}, {320, 320}, {1, 0, 0, 1}, 0, {0, 0, 1, 1}, true};
	const IGraphics::SSpriteRect B{Mask, {110, 50}, {320, 320}, {0, 1, 0, 1}, 0, {1, 1, 0, 0}, true};
	const IGraphics::SSpriteRect Icon{Other, {242, 185}, {12, 12}, {0, 0, 1, 1}, 0};
	Graphics.RenderSpriteRects({&A, 1});
	Graphics.RenderSpriteRects({&B, 1});
	Graphics.RenderSpriteRects({&Icon, 1});
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto &Clip = vDraws[0]->m_State;
	ASSERT_TRUE(Clip.m_ClipEnable);
	// 两层分别落在 [230,240]×[180,190] 和 [270,280]×[200,210]，两侧都保留过滤带。
	EXPECT_LE(Clip.m_ClipX, 210);
	EXPECT_GE(Clip.m_ClipX + Clip.m_ClipW, 300);
	EXPECT_LE(Clip.m_ClipY, 600 - 230);
	EXPECT_GE(Clip.m_ClipY + Clip.m_ClipH, 600 - 160);
	EXPECT_LT(Clip.m_ClipW, 110);
	EXPECT_LT(Clip.m_ClipH, 90);
	const auto *pBatch = vDraws[0]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 3u);
	EXPECT_EQ(pBatch->ReadLayer(0).m_Color.r, 1.f);
	EXPECT_EQ(pBatch->ReadLayer(1).m_Uv, B.m_Uv);
	EXPECT_EQ(pBatch->ReadLayer(2).m_Color.b, 1.f);

	// 同一次调用中排在开头的小图标不能阻止后续大遮罩裁剪。
	const IGraphics::SSpriteRect aLayers[]{Icon, A, B};
	Graphics.RenderSpriteRects(aLayers);
	m_pGraphics->Swap();
	const auto vMixed = Submitted<TDraw>();
	ASSERT_EQ(vMixed.size(), 1u);
	EXPECT_TRUE(vMixed[0]->m_State.m_ClipEnable);
	EXPECT_LT(vMixed[0]->m_State.m_ClipW, 110);
	ASSERT_NE(vMixed[0]->m_pBatch, nullptr);
	EXPECT_EQ(vMixed[0]->m_pBatch->ReadLayer(0).m_Color.b, 1.f);
}

TEST_F(CGraphicsSpriteTest, OnlyTransparentPaddingOnScreenDoesNotOccupyACommandOrTextureSlot)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	m_Probe.m_MaskTextures = true;
	g_Config.m_GfxGLTextureLODBIAS = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image;
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_R));
	std::fill_n(Image.Image().m_pData, 32 * 32, 0);
	Image.Image().m_pData[16 * 32 + 15] = 255;
	const auto A = Graphics.LoadTextureRaw(Image.Image(), IGraphics::TEXLOAD_MASK);
	const auto B = Graphics.LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	ASSERT_TRUE(A.IsValid() && B.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const IGraphics::SSpriteRect Hidden{B, {680, 50}, {320, 320}, {1, 1, 1, 1}, 0, {0, 0, 1, 1}, true};
	const IGraphics::SSpriteRect Edge{A, {645, 50}, {320, 320}, {1, 1, 1, 1}, 0, {0, 0, 1, 1}, true};
	Graphics.RenderSpriteRects({&Hidden, 1});
	m_pGraphics->Swap();
	EXPECT_TRUE(Submitted<TDraw>().empty());
	Graphics.RenderSpriteRects({&Edge, 1});
	Graphics.RenderSpriteRects({&Hidden, 1});
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 1u);
	ASSERT_NE(vDraws[0]->m_pBatch, nullptr);
	EXPECT_TRUE(vDraws[0]->m_State.m_ClipEnable);
	EXPECT_EQ(vDraws[0]->m_State.m_ClipX + vDraws[0]->m_State.m_ClipW, 800);
	EXPECT_EQ(vDraws[0]->m_pBatch->m_NumTextures, 1u);
	EXPECT_EQ(vDraws[0]->m_pBatch->m_Count, 1u);
	EXPECT_EQ(vDraws[0]->m_pBatch->m_aTextures[0], A.Id());
}

TEST_F(CGraphicsSpriteTest, SpriteCoverageNeverTrimsMipsRotationOrReplacementWrites)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 2;
	g_Config.m_GfxGLTextureLODBIAS = 8000;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Image;
	ASSERT_TRUE(Image.Allocate(32, 32, CImageInfo::FORMAT_RGBA));
	std::fill_n(Image.Image().m_pData, 4 * 32 * 32, 0);
	Image.Image().m_pData[(16 * 32 + 15) * 4 + 3] = 255;
	const auto Mipped = Graphics.LoadTextureRaw(Image.Image(), 0);
	const auto Flat = Graphics.LoadTextureRaw(Image.Image(), IGraphics::TEXLOAD_NO_MIPMAPS);
	ASSERT_TRUE(Mipped.IsValid() && Flat.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.WrapClamp();
	const auto Check = [&](const IGraphics::SSpriteRect &Rect, bool Cropped) {
		Graphics.RenderSpriteRects({&Rect, 1});
		m_pGraphics->Swap();
		const auto vDraws = Submitted<TDraw>();
		ASSERT_EQ(vDraws.size(), 1u);
		EXPECT_EQ(vDraws[0]->m_State.m_ClipEnable, Cropped);
	};
	IGraphics::SSpriteRect Rect{Mipped, {320, 240}, {320, 320}, {1, 1, 1, 1}, 0};
	Check(Rect, false);
	Rect.m_Texture = Flat;
	Check(Rect, true);
	Rect.m_Size = {24, 24};
	Check(Rect, false);
	Rect.m_Size = {320, 320};
	Rect.m_Rotation = 0.1f;
	Check(Rect, false);
	Rect.m_Rotation = 0.f;
	Rect.m_Uv = {0, 0, 0.9f, 1};
	Check(Rect, false);
	Rect.m_Uv = {0, 0, 1, 1};
	Graphics.BlendNone();
	Check(Rect, false);
}

TEST_F(CGraphicsSpriteTest, EmptyTextureSkipsOnlyAlphaDrawsAndAnyAcceptedUpdateInvalidatesCoverage)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 1;
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	const auto Solid = Graphics.LoadTextureRaw(Source.Image(), 0);
	Source.Image().m_pData[3] = 0;
	const auto Empty = Graphics.LoadTextureRaw(Source.Image(), 0);
	ASSERT_TRUE(Solid.IsValid() && Empty.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	const IGraphics::SSpriteRect Rect{Empty, {50, 50}, {100, 100}, {1, 1, 1, 1}, 0};
	Graphics.TextureSet(Empty);
	const IGraphics::CQuadItem Quad(7, 8, 10, 12);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTL(&Quad, 1);
	Graphics.QuadsEndKeepVertices();
	Graphics.TextureSet(Solid);
	Graphics.QuadsDrawCurrentVertices(false);

	Graphics.BlendNone();
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.BlendNormal();
	Graphics.RenderSpriteRects({&Rect, 1});
	static constexpr uint8_t s_aPixels[] = {255, 0, 0, 1};
	SGraphicsUploadRelease Release{nullptr, [](void *) noexcept {}};
	ASSERT_FALSE(Graphics.TryUpdateTextureBorrowed(Empty, 0, 0, 2, 1, s_aPixels, Release));
	Graphics.RenderSpriteRects({&Rect, 1});
	ASSERT_TRUE(Graphics.TryUpdateTextureBorrowed(Empty, 0, 0, 1, 1, s_aPixels, Release));
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	const auto vImmediate = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vImmediate.size(), 1u);
	EXPECT_EQ(vImmediate[0]->m_State.m_Texture, Solid.Id());
	ASSERT_NE(vImmediate[0]->m_pVertices, nullptr);
	EXPECT_EQ(vImmediate[0]->m_pVertices[0].m_Pos, vec2(7, 8));
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	EXPECT_EQ(vDraws[0]->m_State.m_BlendMode, EBlendMode::NONE);
	EXPECT_EQ(vDraws[1]->m_State.m_BlendMode, EBlendMode::ALPHA);
}

TEST_F(CGraphicsSpriteTest, UnitSpriteSkipsConsumeTheOriginalRunsWithoutOccupyingSlots)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 2;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Source(MakePixel());
	ASSERT_NE(Source.Image().m_pData, nullptr);
	const auto A = Graphics.LoadTextureRaw(Source.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Source.Image(), 0);
	Source.Image().m_pData[3] = 0;
	IGraphics::CTextureHandle Empty;
	SGraphicsUploadRelease Release{};
	ASSERT_TRUE(Graphics.TryLoadTextureRawMoveOwned(Source.Image(), 0, "empty", Release, Empty));
	ASSERT_TRUE(A.IsValid() && B.IsValid() && Empty.IsValid());
	const IGraphics::SRenderSpriteInfo aSprites[] = {
		{{1, 2}, 3, 4}, {{5, 6}, 7, 8}, {{9, 10}, 11, 12}, {{13, 14}, 15, 16}, {{17, 18}, 19, 20}};
	const IGraphics::SUnitSpriteRun aRuns[] = {
		{A, {1, 2, 3, 255}, 1}, {Empty, {21, 22, 23, 255}, 2}, {A, {255, 255, 255, 0}, 1}, {B, {4, 5, 6, 7}, 1}};
	ASSERT_EQ(Graphics.TryRenderUnitSprites(aSprites, aRuns), 4u);
	ASSERT_EQ(Graphics.TryRenderUnitSprites(std::span(aSprites).subspan(1, 3), std::span(aRuns).subspan(1, 2)), 2u);
	Graphics.BlendNone();
	ASSERT_EQ(Graphics.TryRenderUnitSprites(std::span(aSprites).subspan(1, 3), std::span(aRuns).subspan(1, 2)), 2u);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pBatch = vDraws[0]->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_TRUE(pBatch->ValidGrid(512));
	ASSERT_EQ(pBatch->m_Count, 2u);
	ASSERT_EQ(pBatch->m_NumTextures, 2u);
	EXPECT_EQ(pBatch->m_aTextures[0], A.Id());
	EXPECT_EQ(pBatch->m_aTextures[1], B.Id());
	EXPECT_EQ(pBatch->m_pGridData[2], vec4(1, 2, 3, 4));
	EXPECT_EQ(pBatch->m_pGridData[3], vec4(17, 18, 19, 20));
	EXPECT_EQ(pBatch->m_pGridData[4], vec4(258, 1023, 66565, 1543));
	ASSERT_NE(vDraws[1]->m_pBatch, nullptr);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_Count, 3u);
}

TEST_F(CGraphicsSpriteTest, MaterialClipKeepsThePartOfATrailInsideTheReversedView)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(100, 100, 0, 0);
	Graphics.TextureSet(Texture);
	const std::array<ColorRGBA, 4> aColors{};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial({{120, 10}, {8, 0}, {0, 8}, 1, {1, aColors}});
	Graphics.QuadsDrawMaterial({{104, 10}, {-8, 0}, {0, 8}, 1, {1, aColors}});
	IGraphics::SMaterialTrail Trail{{120, 50}, {4, 4}, {60, 0}, 0, 0.5f, 1, 1, {1, 1, 1, 1}, 4};
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Center.x = 200;
	Graphics.QuadsDrawTrail(Trail);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		EXPECT_EQ(pDraw->m_pBatch->m_Count, 1u);
	}
	EXPECT_EQ(vDraws[0]->m_pBatch->GridInstanceCount(), 1u);
	EXPECT_EQ(vDraws[1]->m_pBatch->GridInstanceCount(), 4u);
}

TEST_F(CGraphicsSpriteTest, FullSpritesUseThreeVectorsUntilTheFirstArbitraryCrop)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	const auto A = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto B = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(A.IsValid());
	ASSERT_TRUE(B.IsValid());
	const IGraphics::SSpriteRect aRects[] = {
		{A, {90, 30}, {80, 60}, {1, 0, 1, 1}, 0.f, {0, 0, 1, 1}},
		{B, {24, 23}, {40, 20}, {1, 1, 0, 1}, 0.4f, {1, 0, 0, 1}},
		{A, {75, 13}, {24, 14}, {0, 1, 1, 1}, 0.7f, {0, 1, 1, 0}},
		{B, {10, 20}, {36, 12}, {0, 0, 0, 1}, -0.7f, {1, 1, 0, 0}},
	};
	Graphics.RenderSpriteRects(aRects);
	Graphics.ClipEnable(0, 0, 512, 256);
	Graphics.RenderSpriteRects(aRects);
	auto Crop = aRects[0];
	Crop.m_Uv = vec4(0.1234567f, 0.2345678f, 0.8765432f, 1.0f);
	Graphics.RenderSpriteRects({&Crop, 1});
	Graphics.RenderSpriteRects(aRects);
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	const auto *pCompact = vDraws[0]->m_pBatch;
	const auto *pExpanded = vDraws[1]->m_pBatch;
	ASSERT_NE(pCompact, nullptr);
	ASSERT_NE(pExpanded, nullptr);
	ASSERT_EQ(pCompact->m_Count, 4u);
	ASSERT_EQ(pExpanded->m_Count, 9u);
	EXPECT_EQ(pCompact->LayerBytes(), 4u * 48u);
	EXPECT_EQ(pExpanded->LayerBytes(), 9u * 64u);
	EXPECT_EQ(pExpanded->ReadLayer(4).m_Uv, Crop.m_Uv);
	for(unsigned i = 0; i < 4; ++i)
	{
		const auto Full = pCompact->ReadLayer(i);
		EXPECT_EQ(Full.m_Uv, aRects[i].m_Uv);
		EXPECT_EQ(Full.m_Color, aRects[i].m_Color);
		EXPECT_EQ(pCompact->LayerSlot(i), i % 2);
		for(unsigned j : {i, i + 5})
		{
			const auto Expanded = pExpanded->ReadLayer(j);
			EXPECT_EQ(Full.m_Uv, Expanded.m_Uv);
			EXPECT_EQ(Full.m_Projection, Expanded.m_Projection);
			EXPECT_EQ(Full.m_Geometry, Expanded.m_Geometry);
			EXPECT_EQ(Full.m_Color, Expanded.m_Color);
		}
	}
}

TEST_F(CGraphicsSpriteTest, SevenTexturesShareOneOrderedStreamBeforeTheEighthStartsAnother)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 7;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 8> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	std::vector<IGraphics::SSpriteRect> vRects;
	for(unsigned i : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 0u, 6u, 7u, 0u})
		vRects.push_back({aTextures[i], {50, 80}, {10, 10}, {1, 1, 1, 1}, 0, {1, 1, 0, 0}});
	Graphics.RenderSpriteRects(vRects);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	unsigned Index = 0;
	for(const auto *pDraw : vDraws)
	{
		const auto *pBatch = pDraw->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_EQ(pBatch->m_NumTextures, Index == 0 ? 7u : 2u);
		ASSERT_EQ(pBatch->m_Count, Index == 0 ? 9u : 2u);
		for(unsigned i = 0; i < pBatch->m_Count; ++i, ++Index)
		{
			const unsigned Slot = pBatch->LayerSlot(i);
			ASSERT_LT(Slot, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[Slot], vRects[Index].m_Texture.Id());
			EXPECT_EQ(pBatch->ReadLayer(i).m_Uv, vRects[Index].m_Uv);
		}
	}
	EXPECT_EQ(Index, vRects.size());
}

TEST_F(CGraphicsSpriteTest, SpriteStreamSplitsAtTextureAndInstanceLimitsWithoutChangingLayerOrder)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 4> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}

	std::vector<IGraphics::SSpriteRect> vRects;
	for(unsigned i = 0; i < TDraw::MAX_LAYERS + 7; ++i)
		vRects.push_back({aTextures[std::min(3u, i)], {100, 100}, {float(2 * i + 2), 8}, {1, 1, 1, 1}, 0});
	// 第二次调用先尝试延长已有批次，第四张纹理和第 129 个实例必须各自切段。
	Graphics.RenderSpriteRects({vRects.data(), 2});
	Graphics.RenderSpriteRects(std::span(vRects).subspan(2));
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	const unsigned aCounts[] = {3, TDraw::MAX_LAYERS, 4};
	size_t Next = 0;
	for(size_t i = 0; i < vDraws.size(); ++i)
	{
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_EQ(pBatch->m_Count, aCounts[i]);
		ASSERT_LE(pBatch->m_NumTextures, 3u);
		for(unsigned Layer = 0; Layer < pBatch->m_Count; ++Layer, ++Next)
		{
			const auto Geometry = pBatch->ReadLayer(Layer).m_Geometry;
			const auto Slot = static_cast<unsigned>(Geometry.w);
			ASSERT_LT(Slot, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[Slot], vRects[Next].m_Texture.Id());
			EXPECT_FLOAT_EQ(Geometry.x, float(Next + 1));
		}
	}
	EXPECT_EQ(Next, vRects.size());
}

TEST_F(CGraphicsSpriteTest, MaterialGridSharesProjectionsAndExactPalettesWithoutReordering)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 3;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto First = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	const auto Second = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(First.IsValid() && Second.IsValid());
	ASSERT_NE(First.Id(), Second.Id());
	const std::array<ColorRGBA, 4> aColors{ColorRGBA(1, 0, 0, 1), ColorRGBA(0, 1, 0, 1),
		ColorRGBA(0, 0, 1, 1), ColorRGBA(0.5f, -0.5f, 1.5f, 0.75f)};
	auto aCopy = aColors;
	IGraphics::SMaterialGrid Grid{{1, 2}, {4, -3}, {-2, 7}, 0.5f, {1, aColors}};
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(First);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.MapScreen(-64, -16, 64, 16);
	Grid.m_Samples.m_Colors = aCopy;
	Grid.m_Origin = vec2(11, 12);
	Grid.m_X = vec2(-5, 6);
	Grid.m_Alpha = 0.25f;
	Graphics.QuadsDrawMaterial(Grid);
	// 同一地址的颜色只改变不到一个字节的量，不能按量化后的结果复用色表。
	aCopy[3].r = 0.5001f;
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.QuadsEnd();
	Graphics.TextureSet(Second);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Grid.m_Samples.m_Colors = aColors;
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.QuadsDrawMaterial(Grid);
	Grid.m_Samples.m_Colors = aCopy;
	Graphics.QuadsEnd();
	// 一格网格和普通图层都有六个顶点，前后均须独立提交。
	const IGraphics::SSpriteRect Rect{Second, {7, 9}, {10, 12}, {1, 1, 1, 1}, 0};
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Grid);
	Graphics.QuadsEnd();
	aCopy[3].r = 0;
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 3u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		EXPECT_EQ(pDraw->m_DrawNum, 6u);
	}
	const auto &Batch = *vDraws[0]->m_pBatch;
	ASSERT_TRUE(Batch.ValidGrid(512));
	ASSERT_EQ(Batch.m_Count, 5u);
	ASSERT_EQ(Batch.m_NumTextures, 2u);
	EXPECT_EQ(Batch.m_aTextures[0], First.Id());
	EXPECT_EQ(Batch.m_aTextures[1], Second.Id());
	EXPECT_EQ(Batch.m_pLayers, nullptr);
	ASSERT_EQ(Batch.GridVectorCount(), 21u);
	const auto *pData = Batch.m_pGridData;
	EXPECT_EQ(pData[0], vec4(1, 0, 0, 11));
	EXPECT_EQ(pData[4], vec4(0.5f, -0.5f, 1.5f, 0.75f));
	EXPECT_EQ(pData[8], vec4(0.5001f, -0.5f, 1.5f, 0.75f));
	EXPECT_EQ(pData[9], vec4(1.0f / 64, 1.0f / 16, 0, 0));
	EXPECT_EQ(pData[10], vec4(1.0f / 64, 1.0f / 32, -1, -1));
	EXPECT_EQ(pData[11], vec4(4, -3, -2, 7));
	EXPECT_EQ(pData[12], vec4(1, 2, 0.5f, 0));
	EXPECT_EQ(pData[13], vec4(-5, 6, -2, 7));
	EXPECT_EQ(pData[14], vec4(11, 12, 0.25f, 8));
	EXPECT_EQ(pData[16], vec4(11, 12, 0.25f, 264));
	EXPECT_EQ(pData[18], vec4(11, 12, 0.25f, 265));
	EXPECT_EQ(pData[20], vec4(11, 12, 0.25f, 1));
	const auto &RectBatch = *vDraws[1]->m_pBatch;
	ASSERT_EQ(RectBatch.m_Count, 1u);
	EXPECT_EQ(RectBatch.m_aTextures[0], Second.Id());
	EXPECT_EQ(RectBatch.m_GridDivisions, 0u);
	EXPECT_EQ(RectBatch.m_pGridData, nullptr);
	ASSERT_NE(RectBatch.m_pLayers, nullptr);
	EXPECT_EQ(RectBatch.ReadLayer(0).m_Geometry, vec4(5, 6, 0, 0));
	const auto &Last = *vDraws.back()->m_pBatch;
	ASSERT_TRUE(Last.ValidGrid(512));
	ASSERT_EQ(Last.m_Count, 1u);
	EXPECT_EQ(Last.m_aTextures[0], Second.Id());
	EXPECT_EQ(Last.m_pGridData[4], vec4(0.5001f, -0.5f, 1.5f, 0.75f));
}

TEST_F(CGraphicsSpriteTest, PaletteAndProjectionGrowthIsAtomicAtUniformLimit)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 15;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	std::array<ColorRGBA, 4> aColors{};
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	for(int i = 0; i < 3; ++i)
	{
		Graphics.MapScreen(0, 0, 64.f * (i + 1), 64);
		aColors[3] = ColorRGBA(1, 0, 0, 0.5f + i * 0.0001f);
		Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
	}
	for(int i = 0; i < 5; ++i)
	{
		aColors.fill(ColorRGBA(0, 1, 0, 0.6f + i * 0.0001f));
		Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 0.75f, {1, std::span(aColors).first(1), IGraphics::SMaterialSamples::ELayout::SOLID}});
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	for(const auto *pDraw : vDraws)
	{
		ASSERT_NE(pDraw->m_pBatch, nullptr);
		ASSERT_TRUE(pDraw->m_pBatch->ValidGrid(15));
	}
	const auto &First = *vDraws[0]->m_pBatch;
	ASSERT_EQ(First.GridVectorCount(), 15u);
	EXPECT_FALSE(First.ValidGrid(14));
	EXPECT_EQ(First.m_pGridData[4].w, 0.5f);
	EXPECT_EQ(First.m_pGridData[8].w, 0.5f + 0.0001f);
	EXPECT_EQ(First.m_pGridData[14].w, 264.f);
	ASSERT_EQ(vDraws[1]->m_pBatch->GridVectorCount(), 8u);
	EXPECT_EQ(vDraws[1]->m_pBatch->m_pGridData[4].w, 0.5f + 2 * 0.0001f);
	int Next = 0;
	for(int i : {2, 3})
	{
		const auto &Batch = *vDraws[i]->m_pBatch;
		ASSERT_EQ(Batch.m_Count, i == 2 ? 4u : 1u);
		EXPECT_EQ(Batch.m_pGridData[0].w, -2.f);
		for(unsigned j = 0; j < Batch.m_Count; ++j, ++Next)
		{
			EXPECT_EQ(Batch.m_pGridData[3 + j * 3].z, 0.75f);
			EXPECT_EQ(Batch.m_pGridData[4 + j * 3], vec4(0, 1, 0, 0.6f + Next * 0.0001f));
		}
	}
}

TEST_F(CGraphicsSpriteTest, GridAndMotionReuseTextureSlotsInSubmissionOrderUntilFull)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 4> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	const std::array<ColorRGBA, 4> aColors{};
	for(const bool Motion : {false, true})
	{
		for(const int Id : {1, 2, 0, 1, 0, 3, 1})
		{
			Graphics.TextureSet(aTextures[Id]);
			Graphics.QuadsBegin();
			if(Motion)
				Graphics.QuadsDrawTrail({{20, 10}, {8, -2}, {8, 4}, 0, 0, 1, 1, {1, 0, 0, 1}, 4});
			else
				Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
			Graphics.QuadsEnd();
		}
	}
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	for(unsigned i = 0; i < vDraws.size(); ++i)
	{
		SCOPED_TRACE(i);
		const bool Motion = i >= 2;
		const bool Full = i % 2 == 0;
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_NE(pBatch->m_pGridData, nullptr);
		ASSERT_EQ(pBatch->m_NumTextures, Full ? 3u : 2u);
		ASSERT_EQ(pBatch->m_Count, Full ? 5u : 2u);
		EXPECT_EQ(pBatch->GridInstanceCount(), pBatch->m_Count * (Motion ? 4u : 1u));
		EXPECT_EQ(pBatch->m_aTextures[0], aTextures[Full ? 1 : 3].Id());
		EXPECT_EQ(pBatch->m_aTextures[1], aTextures[Full ? 2 : 1].Id());
		if(Full)
			EXPECT_EQ(pBatch->m_aTextures[2], aTextures[0].Id());
		constexpr float aSlots[] = {0, 1, 2, 0, 2};
		for(unsigned j = 0; j < pBatch->m_Count; ++j)
			EXPECT_EQ(pBatch->m_pGridData[Motion ? 5 + j * 4 : 7 + j * 2].w, aSlots[j]);
	}
}

TEST_F(CGraphicsSpriteTest, SharedRowsAndColumnsUseOriginalGridEvenOnSmallUniformBuffers)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	using ELayout = IGraphics::SMaterialSamples::ELayout;
	m_Probe.m_MaterialGridVectors = 21;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	std::array<ColorRGBA, 17> aColors;
	for(unsigned i = 0; i < aColors.size(); ++i)
		aColors[i] = ColorRGBA(i / 16.f, 0, 1, 1);
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	for(auto Layout : {ELayout::COLUMNS, ELayout::ROWS})
	{
		IGraphics::SMaterialGrid Grid{{0, 0}, {16, 0}, {0, 16}, 1, {16, aColors, Layout}};
		Graphics.QuadsDrawMaterial(Grid);
		Grid.m_Samples.m_Colors = std::span(aColors).first(16);
		EXPECT_FALSE(Grid.Valid());
		Graphics.QuadsDrawMaterial(Grid);
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();
	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	for(unsigned i = 0; i < 2; ++i)
	{
		EXPECT_EQ(vDraws[i]->m_DrawNum, 6u * 16 * 16);
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_TRUE(pBatch->ValidGrid(21));
		EXPECT_FALSE(pBatch->ValidGrid(20));
		EXPECT_EQ(pBatch->m_pGridData[0], vec4(16, 0, i ? -2.f : -1.f, 19));
		for(unsigned j = 0; j < aColors.size(); ++j)
			EXPECT_EQ(pBatch->m_pGridData[j + 1], vec4(j / 16.f, 0, 1, 1));
	}
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsSpriteTest, MaterialGridSplitsAtUniformAndInstanceLimitsWithoutDroppingCells)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.TextureSet(Texture);
	std::array<ColorRGBA, 17 * 17> aColors;
	aColors.fill(ColorRGBA(1, 1, 1, 1));
	IGraphics::SMaterialGrid Grid{{0, 0}, {16, 0}, {0, 16}, 1, {16, aColors}};
	Graphics.QuadsBegin();
	// 16 × 16 格的色表占 289 个向量，加头、投影和 110 个实例共占 511 个向量。
	// 第 111 个仍用这张色表，确保触发容量拆批，之后再用纯色触发实例数拆批。
	for(unsigned i = 0; i < 111; ++i)
	{
		Grid.m_Origin.x = static_cast<float>(i);
		Graphics.QuadsDrawMaterial(Grid);
	}
	Grid.m_Samples = {1, std::span(aColors).first(1), IGraphics::SMaterialSamples::ELayout::SOLID};
	for(unsigned i = 0; i <= TDraw::MAX_LAYERS; ++i)
	{
		Grid.m_Origin.x = static_cast<float>(111 + i);
		Graphics.QuadsDrawMaterial(Grid);
	}
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 4u);
	const unsigned aCounts[] = {110, 1, TDraw::MAX_LAYERS, 1};
	unsigned Next = 0;
	for(size_t i = 0; i < vDraws.size(); ++i)
	{
		const auto *pBatch = vDraws[i]->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_NE(pBatch->m_pGridData, nullptr);
		ASSERT_EQ(pBatch->m_Count, aCounts[i]);
		EXPECT_EQ(pBatch->m_GridDivisions, i < 2 ? 16u : 1u);
		EXPECT_EQ(vDraws[i]->m_DrawNum, i < 2 ? 1536u : 6u);
		const unsigned Start = i < 2 ? 291u : 2u;
		const unsigned Stride = i < 2 ? 2u : 3u;
		ASSERT_TRUE(pBatch->ValidGrid(512));
		ASSERT_EQ(pBatch->GridVectorCount(), Start + Stride * aCounts[i]);
		for(unsigned j = 0; j < aCounts[i]; ++j, ++Next)
			EXPECT_EQ(pBatch->m_pGridData[Start + Stride * j + 1].x, static_cast<float>(Next));
	}
	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_Render>().empty());
}

TEST_F(CGraphicsSpriteTest, MaterialTrailsUploadOneMotionPerSpriteAndPreserveSampleOrder)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 11;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(Texture);
	IGraphics::SMaterialTrail Trail{{7, 9}, {8, -2}, {-2, 6}, 0.5f, 1.5f, 0.4f, 0.25f, {1, 0, 0, 0.9f}, 3};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Tint = ColorRGBA(0, 0, 1, 0.3f);
	Trail.m_Center.x = 12;
	Graphics.QuadsDrawTrail(Trail);
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Steps = 4;
	Graphics.QuadsDrawTrail(Trail);
	Trail.m_Steps = 0;
	Graphics.QuadsDrawTrail(Trail);
	const std::array<ColorRGBA, 4> aColors{};
	Graphics.QuadsDrawMaterial({{0, 0}, {1, 0}, {0, 1}, 1, {1, aColors}});
	Graphics.QuadsEnd();
	// 同一条低透明度拖影在覆盖、叠加和深度目标上都必须保留原样本。
	Trail.m_Steps = 13;
	Trail.m_Weight = 0.001f;
	const auto Draw = [&] {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTrail(Trail);
		Graphics.QuadsEnd();
	};
	Graphics.BlendNone();
	Draw();
	Graphics.BlendAdditive();
	Draw();
	Graphics.BlendNormal();
	auto Target = Graphics.CreateRenderTargetWithDepth(128, 64);
	ASSERT_TRUE(Graphics.BeginRenderTarget(Target, ColorRGBA(0, 0, 0, 0)));
	Draw();
	Graphics.EndRenderTarget();
	Draw();
	Graphics.DestroyRenderTarget(&Target);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 8u);
	for(const auto *pDraw : vDraws)
		ASSERT_NE(pDraw->m_pBatch, nullptr);
	const auto &First = *vDraws[0]->m_pBatch;
	EXPECT_EQ(First.m_Count, 2u);
	EXPECT_EQ(First.GridInstanceCount(), 6u);
	EXPECT_EQ(First.GridVectorCount(), 10u);
	ASSERT_NE(First.m_pGridData, nullptr);
	EXPECT_EQ(First.m_pGridData[0], vec4(1, 3, 0, 2));
	EXPECT_EQ(First.m_pGridData[2], vec4(7, 9, 8, -2));
	EXPECT_EQ(First.m_pGridData[3], vec4(-2, 6, 0.5f, 1.5f));
	EXPECT_EQ(First.m_pGridData[4], vec4(1, 0, 0, 0.9f));
	EXPECT_EQ(First.m_pGridData[5], vec4(0.4f, 0.25f, 1, 0));
	EXPECT_EQ(First.m_pGridData[6], vec4(12, 9, 8, -2));
	EXPECT_EQ(First.m_pGridData[8], vec4(0, 0, 1, 0.3f));
	EXPECT_EQ(vDraws[1]->m_pBatch->GridInstanceCount(), 3u);
	EXPECT_EQ(vDraws[2]->m_pBatch->GridInstanceCount(), 4u);
	EXPECT_EQ(vDraws[3]->m_pBatch->m_TrailSteps, 0u);
	for(size_t i = 4; i < vDraws.size(); ++i)
	{
		const auto &Batch = *vDraws[i]->m_pBatch;
		ASSERT_TRUE(Batch.ValidGrid(11));
		EXPECT_EQ(Batch.GridInstanceCount(), 13u);
		EXPECT_EQ(Batch.m_pGridData[5], vec4(0.4f, 0.001f, i == 7 ? 1.f : 0.f, 0));
	}
}

TEST_F(CGraphicsSpriteTest, MixedUnitSpritesShareProjectionKeepPackedColorsAndSplitWithoutReordering)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	m_Probe.m_MaterialGridVectors = 512;
	m_Probe.m_MaterialTextureSlots = 5;
	m_Probe.m_QuadContainers = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	std::array<IGraphics::CTextureHandle, 5> aTextures;
	for(auto &Texture : aTextures)
	{
		Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
		ASSERT_TRUE(Texture.IsValid());
	}
	Graphics.MapScreen(-64, -16, 64, 16);
	Graphics.SetColor(ColorRGBA(1, 1, 1, 1));
	Graphics.QuadsSetSubset(0, 0, 1, 1);
	const int Unit = Graphics.CreateQuadContainer();
	ASSERT_EQ(Graphics.QuadContainerAddSprite(Unit, 1.f), 0);
	material::CUnitSpriteStream Stream;
	for(unsigned i = 0; i < 343; ++i)
	{
		const auto Tint = i % 5 == 4 ? ColorRGBA(1, 1, 1, 1) : ColorRGBA(0, 1, 0.5f, 0.25f);
		Stream.Add(Graphics, Unit, aTextures[i % 5], {{static_cast<float>(i), 4}, 9, -0.25f}, Tint);
	}
	Stream.Flush(Graphics, Unit);
	// 空提交不改变前一个包。同色的完整长段仍应只上传几何。
	Stream.Flush(Graphics, Unit);
	for(unsigned i = 0; i < 512; ++i)
		Stream.Add(Graphics, Unit, aTextures[1], {{0, 1}, 3, 0}, {1, 0, 0, 0.75f});
	Stream.Flush(Graphics, Unit);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	ASSERT_EQ(vDraws.size(), 2u);
	unsigned Next = 0;
	for(const auto *pDraw : vDraws)
	{
		const auto *pBatch = pDraw->m_pBatch;
		ASSERT_NE(pBatch, nullptr);
		ASSERT_TRUE(pBatch->m_UnitSprites);
		ASSERT_TRUE(pBatch->ValidGrid(512));
		ASSERT_EQ(pBatch->m_Count, Next ? 3u : 340u);
		EXPECT_EQ(pBatch->GridVectorCount(), Next ? 7u : 512u);
		EXPECT_FALSE(pBatch->ValidGrid(pBatch->GridVectorCount() - 1));
		EXPECT_EQ(pDraw->m_State.m_WrapMode, EWrapMode::CLAMP);
		const auto *pData = pBatch->m_pGridData;
		ASSERT_NE(pData, nullptr);
		EXPECT_EQ(pData[1], vec4(1.0f / 64, 1.0f / 16, 0, 0));
		for(unsigned j = 0; j < pBatch->m_Count; ++j, ++Next)
		{
			EXPECT_EQ(pData[2 + j], vec4(static_cast<float>(Next), 4, 9, -0.25f));
			const auto &Pair = pData[2 + pBatch->m_Count + j / 2];
			const auto RG = static_cast<unsigned>(j % 2 ? Pair.z : Pair.x);
			const auto BA = static_cast<unsigned>(j % 2 ? Pair.w : Pair.y);
			ASSERT_LT(RG >> 16, pBatch->m_NumTextures);
			EXPECT_EQ(pBatch->m_aTextures[RG >> 16], aTextures[Next % 5].Id());
			EXPECT_EQ(RG & 65535u, Next % 5 == 4 ? 65535u : 255u);
			EXPECT_EQ(BA, Next % 5 == 4 ? 65535u : 32832u);
		}
	}
	const auto vSingle = Submitted<CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple>();
	ASSERT_EQ(vSingle.size(), 1u);
	EXPECT_EQ(vSingle[0]->m_DrawCount, 512u);
	EXPECT_NE(vSingle[0]->m_pRenderInfo, nullptr);
	EXPECT_EQ(vSingle[0]->m_pColoredSprites, nullptr);
	EXPECT_EQ(vSingle[0]->m_State.m_Texture, aTextures[1].Id());
}

TEST_F(CGraphicsSpriteTest, MaterialTrailFallbackBlendsFromFarthestToNearestWithFlippedHeight)
{
	g_Config.m_GfxQuadAsTriangle = 1;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 128, 64);
	Graphics.TextureSet(Texture);
	Graphics.QuadsBegin();
	Graphics.QuadsDrawTrail({{20, 10}, {8, -2}, {8, 4}, 0, 0, 0.5f, 1, {1, 0, 0.5f, 1}, 3});
	Graphics.QuadsEnd();
	// 原始三个样本的透明度分别为 0.25、0.5、0.75 个量化单位，半个单位仍然向上取整。
	const IGraphics::SMaterialTrail Trail{{20, 10}, {8, -2}, {8, 4}, 0, 0, 1, 1.f / 255.f, {1, 0, 0.5f, 1}, 3};
	const auto Draw = [&] {
		Graphics.QuadsBegin();
		Graphics.QuadsDrawTrail(Trail);
		Graphics.QuadsEnd();
	};
	Graphics.BlendNone();
	Draw();
	Graphics.BlendNormal();
	Draw();
	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 2.f;
	Graphics.SetHudCapture(&Capture);
	Draw();
	Graphics.SetHudCapture(nullptr);
	m_pGraphics->Swap();

	const auto vFallback = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vFallback.size(), 4u);
	const auto *pRender = vFallback[0];
	ASSERT_EQ(pRender->m_PrimCount, 6u);
	const auto *pVertices = pRender->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, vec2(10, 8));
	EXPECT_EQ(pVertices[2].m_Pos, vec2(18, 6));
	EXPECT_EQ(pVertices[12].m_Pos, vec2(14, 10));
	EXPECT_EQ(pVertices[0].m_Color, GL_SColor(255, 0, 128, 32));
	EXPECT_EQ(pVertices[6].m_Color, GL_SColor(255, 0, 128, 64));
	EXPECT_EQ(pVertices[12].m_Color, GL_SColor(255, 0, 128, 96));
	ASSERT_EQ(vFallback[1]->m_PrimCount, 6u);
	ASSERT_EQ(vFallback[2]->m_PrimCount, 4u);
	ASSERT_EQ(vFallback[3]->m_PrimCount, 6u);
	EXPECT_TRUE(Capture.Visible());
	const auto *pFull = vFallback[1]->m_pVertices;
	const auto *pVisible = vFallback[2]->m_pVertices;
	ASSERT_NE(pFull, nullptr);
	ASSERT_NE(pVisible, nullptr);
	EXPECT_EQ(pFull[0].m_Color.a, 0);
	for(int i = 0; i < 12; ++i)
	{
		EXPECT_EQ(pVisible[i].m_Color.a, 1);
		EXPECT_EQ(pVisible[i].m_Pos, pFull[i + 6].m_Pos);
		EXPECT_EQ(pVisible[i].m_Tex, pFull[i + 6].m_Tex);
		EXPECT_EQ(pVisible[i].m_Color, pFull[i + 6].m_Color);
	}
}

TEST_F(CGraphicsSpriteTest, MaterialGridOverDeviceCapacityFallsBackBetweenAdjacentInstances)
{
	using TDraw = CCommandBuffer::SCommand_RenderQuadContainerEx;
	g_Config.m_GfxQuadAsTriangle = 1;
	m_Probe.m_MaterialGridVectors = 12;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(0, 0, 800, 600);
	Graphics.TextureSet(Texture);
	std::array<ColorRGBA, 9> aColors;
	aColors.fill(ColorRGBA(1, 1, 1, 1));
	aColors[0] = ColorRGBA(1.25f, 0.5f, -0.5f, 0.5f);
	aColors[4] = ColorRGBA(0, 0.25f, 0.75f, 1);
	aColors[8] = ColorRGBA(1, 1, 0, 0);
	const IGraphics::SMaterialGrid Large{{7, 9}, {8, 2}, {-2, 6}, 0.5f, {2, aColors}};
	const IGraphics::SMaterialGrid Small{{0, 0}, {1, 0}, {0, 1}, 1, {1, std::span(aColors).first(4)}};
	Graphics.QuadsBegin();
	Graphics.QuadsDrawMaterial(Small);
	Graphics.QuadsDrawMaterial(Large);
	Graphics.QuadsDrawMaterial(Small);
	Graphics.QuadsEnd();
	m_pGraphics->Swap();

	const auto vDraws = Submitted<TDraw>();
	const auto vFallback = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 2u);
	ASSERT_EQ(vFallback.size(), 1u);
	const auto *pRender = vFallback[0];
	EXPECT_EQ(vDraws[0]->m_pNext, pRender);
	EXPECT_EQ(pRender->m_pNext, vDraws[1]);
	EXPECT_EQ(pRender->m_State.m_Texture, Texture.Id());
	ASSERT_EQ(pRender->m_PrimType, EPrimitiveType::TRIANGLES);
	ASSERT_EQ(pRender->m_PrimCount, 8u);
	const auto *pVertices = pRender->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, vec2(7, 9));
	EXPECT_EQ(pVertices[0].m_Color, GL_SColor(255, 128, 0, 64));
	EXPECT_EQ(pVertices[2].m_Pos, vec2(10, 13));
	EXPECT_EQ(pVertices[2].m_Tex, vec2(0.5f, 0.5f));
	EXPECT_EQ(pVertices[2].m_Color, GL_SColor(0, 64, 191, 128));
	EXPECT_EQ(pVertices[20].m_Pos, vec2(13, 17));
	EXPECT_EQ(pVertices[20].m_Tex, vec2(1, 1));
	EXPECT_EQ(pVertices[20].m_Color, GL_SColor(255, 255, 0, 0));
}

TEST_F(CGraphicsSpriteTest, TopLeftSpriteSlicesKeepSharedEndpointsAcrossWorldProjections)
{
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	const IGraphics::SSpriteRect aSlices[] = {
		{Texture, {131136, 65568}, {32.375f, 16}, {1, 1, 1, 1}, 0, {0, 0, 0.75f, 1}, true},
		{Texture, {131168.375f, 65568}, {31.625f, 16}, {1, 1, 1, 1}, 0, {0.25f, 0, 0, 1}, true}};
	Graphics.MapScreen(131072, 65536, 131328, 65664);
	Graphics.RenderSpriteRects(aSlices);
	Graphics.MapScreen(131072, 65536, 131584, 65792);
	Graphics.RenderSpriteRects(aSlices);
	m_pGraphics->Swap();

	const auto vDraws = Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto *pBatch = vDraws.front()->m_pBatch;
	ASSERT_NE(pBatch, nullptr);
	ASSERT_EQ(pBatch->m_Count, 4u);
	for(int i : {0, 2})
	{
		const auto &Left = pBatch->ReadLayer(i);
		const auto &Right = pBatch->ReadLayer(i + 1);
		EXPECT_EQ(Left.m_Projection, i == 0 ? vec4(0, 0, -0.5f, -0.5f) : vec4(0, 0, -0.75f, -0.75f));
		EXPECT_EQ(Left.m_Geometry.x, Right.m_Projection.z);
		EXPECT_EQ(Left.m_Geometry.y, Right.m_Geometry.y);
		EXPECT_EQ(Right.m_Geometry, i == 0 ? vec4(0, -0.25f, 0, 0) : vec4(-0.5f, -0.625f, 0, 0));
		EXPECT_EQ(Left.m_Uv, aSlices[0].m_Uv);
		EXPECT_EQ(Right.m_Uv, aSlices[1].m_Uv);
	}
}

TEST_F(CGraphicsSpriteTest, TopLeftSpriteOnLegacyBackendUsesOriginalWorldVerticesAndMirroredUv)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	Graphics.MapScreen(131072, 65536, 131328, 65664);
	const IGraphics::SSpriteRect Rect{Texture, {131168.375f, 65568}, {31.625f, 16}, {1, 1, 1, 1}, 0, {0.25f, 0, 0, 1}, true};
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	EXPECT_TRUE(Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>().empty());
	const auto vDraws = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vDraws.size(), 1u);
	const auto *pVertices = vDraws[0]->m_pVertices;
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(pVertices[0].m_Pos, Rect.m_Position);
	EXPECT_EQ(pVertices[2].m_Pos, vec2(131200, 65584));
	EXPECT_EQ(pVertices[0].m_Tex, vec2(0.25f, 0));
	EXPECT_EQ(pVertices[2].m_Tex, vec2(0, 1));
}

TEST_F(CGraphicsSpriteTest, HudSpriteRectUsesClippedCaptureAndDoesNotChangeFollowingWorldProjection)
{
	g_Config.m_GfxQuadAsTriangle = 0;
	m_Probe.m_SpriteTextureSlots = 3;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	auto &Graphics = static_cast<IGraphics &>(*m_pGraphics);
	Graphics.MapScreen(0, 0, 800, 600);
	COwnedImage Atlas(MakePixel());
	const auto Texture = Graphics.LoadTextureRaw(Atlas.Image(), 0);
	ASSERT_TRUE(Texture.IsValid());
	const IGraphics::SSpriteRect Rect{Texture, {250, 150}, {300, 200}, {1, 0.5f, 0, 1}, 0, {0.5f, 0, 1, 0.25f}};
	SGraphicsHudCapture Capture;
	Capture.m_Measure = true;
	Capture.m_Scale = 2.0f;
	Graphics.SetHudCapture(&Capture);
	Graphics.ClipEnable(200, 120, 120, 60);
	Graphics.RenderSpriteRects({&Rect, 1});
	Graphics.SetHudCapture(nullptr);
	Graphics.ClipDisable();
	Graphics.RenderSpriteRects({&Rect, 1});
	m_pGraphics->Swap();

	ASSERT_TRUE(Capture.Visible());
	EXPECT_EQ(Capture.m_Min, vec2(0.25f, 0.2f));
	EXPECT_EQ(Capture.m_Max, vec2(0.4f, 0.3f));
	const auto vHud = Submitted<CCommandBuffer::SCommand_Render>();
	ASSERT_EQ(vHud.size(), 1u);
	EXPECT_TRUE(vHud[0]->m_State.m_ClipEnable);
	EXPECT_EQ(vHud[0]->m_State.m_ClipW, 240);
	EXPECT_EQ(vHud[0]->m_pVertices[0].m_Tex, vec2(0.5f, 0));
	const auto vWorld = Submitted<CCommandBuffer::SCommand_RenderQuadContainerEx>();
	ASSERT_EQ(vWorld.size(), 1u);
	EXPECT_FALSE(vWorld[0]->m_State.m_ClipEnable);
	EXPECT_EQ(vWorld[0]->m_State.m_ScreenBR, vec2(800, 600));
	ASSERT_NE(vWorld[0]->m_pBatch, nullptr);
	EXPECT_EQ(vWorld[0]->m_pBatch->ReadLayer(0).m_Uv, Rect.m_Uv);
}

TEST_F(CGraphicsSpriteTest, PackedQuadsMatchFreeformCornersAndLeaveFollowingDrawStateIntact)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	const IGraphics::CFreeformItem Item({1, 2}, {12, 3}, {4, 13}, {15, 16});
	const IGraphics::CColorVertex aColors[] = {
		{0, 1.2f, -0.5f, 0.5f, 1.0f},
		{1, 1.0f, 0.0f, 1.0f, 0.0f},
		{2, 0.0f, 0.5f, 1.0f, 0.75f},
		{3, 0.5f, 1.0f, 0.0f, 0.25f}};
	const IGraphics::TQuadVertices Quad = {{
		{{1, 2}, {0, 0}, {255, 0, 128, 255}},
		{{12, 3}, {1, 0}, {255, 0, 255, 0}},
		{{15, 16}, {0, 1}, {128, 255, 0, 64}},
		{{4, 13}, {1, 1}, {0, 128, 255, 191}},
	}};
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		m_pGraphics->QuadsBegin();
		m_pGraphics->SetColorVertex(aColors, std::size(aColors));
		m_pGraphics->QuadsDrawFreeform(&Item, 1);
		m_pGraphics->SetColor(ColorRGBA(0.0f, 1.0f, 0.0f, 0.5f));
		m_pGraphics->QuadsSetSubset(0.1f, 0.2f, 0.3f, 0.4f);
		m_pGraphics->QuadsDrawVertices({});
		m_pGraphics->QuadsDrawVertices({&Quad, 1});
		m_pGraphics->QuadsDrawFreeform(&Item, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		int Renders = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			++Renders;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_EQ(pRender->m_PrimCount, Triangles ? 6u : 3u);
			const int Count = Triangles ? 6 : 4;
			const auto *pVertices = pRender->m_pVertices;
			ASSERT_NE(pVertices, nullptr);
			for(int i = 0; i < Count; ++i)
			{
				EXPECT_EQ(pVertices[i].m_Pos, pVertices[Count + i].m_Pos);
				EXPECT_EQ(pVertices[i].m_Tex, pVertices[Count + i].m_Tex);
				EXPECT_EQ(pVertices[i].m_Color, pVertices[Count + i].m_Color);
				EXPECT_EQ(pVertices[2 * Count + i].m_Color, GL_SColor(0, 255, 0, 128));
			}
			EXPECT_EQ(pVertices[2 * Count].m_Tex, vec2(0.1f, 0.2f));
		}
		EXPECT_EQ(Renders, 1);
	}
}

TEST(QmTeeTrailColors, MatchesGraphicsAtEveryByteRoundingBoundary)
{
	qm_tee_trail::SQuad Quad{};
	for(int i = 0; i < 255; ++i)
	{
		const float Mid = (static_cast<float>(i) + 0.5f) / 255.0f;
		const float Below = std::nextafter(Mid, 0.0f);
		const float Above = std::nextafter(Mid, 1.0f);
		Quad.m_aColor[0] = ColorRGBA(Below, Mid, Above, 1.0f);
		Quad.m_aColor[1] = ColorRGBA(Mid, Above, -1.0f, Below);
		Quad.m_aColor[2] = ColorRGBA(Above, 0.0f, Below, Mid);
		Quad.m_aColor[3] = ColorRGBA(2.0f, Below, Mid, Above);
		const auto aColors = qm_tee_trail::NormalizeQuadColors(Quad);
		for(size_t j = 0; j < aColors.size(); ++j)
			EXPECT_EQ(aColors[j], IGraphics::NormalizeColor(Quad.m_aColor[j])) << i << " / " << j;
	}
}

TEST_F(CGraphicsSpriteTest, TeeTrailsPreserveCornersAndBlendOrderAcrossPackedBatches)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	std::vector<qm_tee_trail::SQuad> vFrame(103);
	for(size_t i = 0; i < vFrame.size(); ++i)
	{
		const float X = static_cast<float>(i) * 10;
		vFrame[i] = {
			{{X, 1}, {X + 7, 2}, {X + 8, 6}, {X + 1, 5}},
			{{1, 0, 0, 1}, {0, 1, 0, 0.5f}, {0, 0, 1, 0.25f}, {1, 1, 0, 0.75f}},
			(i >= 49 && i < 101) || i == 102};
	}
	const GL_SColor aColors[] = {{255, 0, 0, 255}, {0, 255, 0, 128}, {255, 255, 0, 191}, {0, 0, 255, 64}};
	const vec2 aTex[] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
	const int aTriangles[] = {0, 1, 2, 0, 2, 3};
	for(const int Triangles : {0, 1})
	{
		g_Config.m_GfxQuadAsTriangle = Triangles;
		material::CSolidMesh Mesh;
		qm_tee_trail::AppendVisible(Mesh, vFrame, {-1, -1}, {1200, 20});
		Mesh.Draw(*m_pGraphics);
		// 最后一层使用加法混合，后续普通绘制必须恢复默认状态。
		m_pGraphics->QuadsBegin();
		const IGraphics::CQuadItem Next(0, 0, 2, 2);
		m_pGraphics->QuadsDrawTL(&Next, 1);
		m_pGraphics->QuadsEnd();
		m_pGraphics->Swap();

		ASSERT_NE(m_Probe.m_pSubmitted, nullptr);
		size_t QuadIndex = 0;
		for(const auto *pCmd = m_Probe.m_pSubmitted->Head(); pCmd; pCmd = pCmd->m_pNext)
		{
			if(pCmd->m_Cmd != CCommandBuffer::CMD_RENDER)
				continue;
			const auto *pRender = static_cast<const CCommandBuffer::SCommand_Render *>(pCmd);
			ASSERT_EQ(pRender->m_PrimType, Triangles ? EPrimitiveType::TRIANGLES : EPrimitiveType::QUADS);
			ASSERT_NE(pRender->m_pVertices, nullptr);
			const auto *pVertex = pRender->m_pVertices;
			const unsigned PrimPerQuad = Triangles ? 2 : 1;
			ASSERT_EQ(pRender->m_PrimCount % PrimPerQuad, 0u);
			for(unsigned i = 0; i < pRender->m_PrimCount; i += PrimPerQuad, ++QuadIndex)
			{
				ASSERT_LE(QuadIndex, vFrame.size());
				if(QuadIndex == vFrame.size())
				{
					EXPECT_EQ(pRender->m_State.m_BlendMode, EBlendMode::ALPHA);
					EXPECT_EQ(pVertex->m_Color, GL_SColor(255, 255, 255, 255));
					continue;
				}
				const auto &Quad = vFrame[QuadIndex];
				EXPECT_EQ(pRender->m_State.m_BlendMode, Quad.m_Additive ? EBlendMode::ADDITIVE : EBlendMode::ALPHA);
				for(int j = 0; j < (Triangles ? 6 : 4); ++j, ++pVertex)
				{
					const int Corner = Triangles ? aTriangles[j] : j;
					EXPECT_EQ(pVertex->m_Pos, Quad.m_aPos[Corner]);
					EXPECT_EQ(pVertex->m_Tex, aTex[Corner]);
					EXPECT_EQ(pVertex->m_Color, aColors[Corner]);
				}
			}
		}
		EXPECT_EQ(QuadIndex, vFrame.size() + 1);
	}
}

TEST_F(CGraphicsSpriteTest, ImmutableMasksKeepCoverageAndShadingWhileOrdinaryTexturesStayRgba)
{
	m_Probe.m_MaskTextures = true;
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();

	COwnedImage White, Gray;
	ASSERT_TRUE(White.Allocate(3, 1, CImageInfo::FORMAT_R));
	ASSERT_TRUE(Gray.Allocate(3, 1, CImageInfo::FORMAT_RA));
	const uint8_t aAlpha[] = {0, 135, 255};
	const uint8_t aShade[] = {0, 255, 121, 135, 255, 0};
	mem_copy(White.Image().m_pData, aAlpha, sizeof(aAlpha));
	mem_copy(Gray.Image().m_pData, aShade, sizeof(aShade));
	auto *pAlpha = White.Image().m_pData;
	auto *pShade = Gray.Image().m_pData;
	auto Color = m_pGraphics->LoadTextureRaw(Gray.Image(), 0);
	auto Mask = m_pGraphics->LoadTextureRawMove(White.Image(), IGraphics::TEXLOAD_MASK);
	SGraphicsUploadRelease Release{};
	IGraphics::CTextureHandle Shaded;
	ASSERT_TRUE(m_pGraphics->TryLoadTextureRawMoveOwned(Gray.Image(), IGraphics::TEXLOAD_MASK, "gray", Release, Shaded));
	EXPECT_EQ(White.Image().m_pData, nullptr);
	EXPECT_EQ(Gray.Image().m_pData, nullptr);
	m_pGraphics->Swap();

	const auto vCommands = Submitted<CCommandBuffer::SCommand_Texture_Create>();
	ASSERT_EQ(vCommands.size(), 3u);
	EXPECT_EQ(vCommands[0]->m_Flags, 0);
	const uint8_t aExpanded[] = {0, 0, 0, 255, 121, 121, 121, 135, 255, 255, 255, 0};
	EXPECT_EQ(mem_comp(vCommands[0]->m_pData, aExpanded, sizeof(aExpanded)), 0);
	EXPECT_EQ(vCommands[1]->m_Flags, TextureFlag::ALPHA_MASK);
	EXPECT_EQ(vCommands[1]->m_pData, pAlpha);
	EXPECT_EQ(vCommands[2]->m_Flags, TextureFlag::GRAY_ALPHA_MASK);
	EXPECT_EQ(vCommands[2]->m_pData, pShade);
	m_pGraphics->UnloadTexture(&Color);
	m_pGraphics->UnloadTexture(&Mask);
	m_pGraphics->UnloadTexture(&Shaded);
}

TEST_F(CGraphicsSpriteTest, LegacyMaskUploadExpandsWhitePixelsWithoutChangingAlpha)
{
	ASSERT_EQ(m_pGraphics->Init(), 0);
	m_pGraphics->Swap();
	COwnedImage Image;
	ASSERT_TRUE(Image.Allocate(1, 1, CImageInfo::FORMAT_R));
	Image.Image().m_pData[0] = 23;
	auto Mask = m_pGraphics->LoadTextureRawMove(Image.Image(), IGraphics::TEXLOAD_MASK);
	m_pGraphics->Swap();
	const auto vCommands = Submitted<CCommandBuffer::SCommand_Texture_Create>();
	ASSERT_EQ(vCommands.size(), 1u);
	EXPECT_EQ(vCommands[0]->m_Flags, 0);
	const uint8_t aWhite[] = {255, 255, 255, 23};
	EXPECT_EQ(mem_comp(vCommands[0]->m_pData, aWhite, sizeof(aWhite)), 0);
	m_pGraphics->UnloadTexture(&Mask);
}
