#include <game/map/render_layer.h>
#include <game/map/render_map.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <cstring>
#include <limits>
#include <vector>

namespace
{
	class CScreenGraphics : public CIconBenchmarkGraphics
	{
	public:
		float m_X0 = 0, m_Y0 = 0, m_X1 = 64, m_Y1 = 64;
		int m_Begins = 0, m_Ends = 0, m_ImmediateDraws = 0, m_BufferVertices = 0, m_Borders = 0;
		offset_ptr m_LastBufferOffset = 0;
		bool HasTextureArraysSupport() const override { return false; }
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_X0;
			*pY0 = m_Y0;
			*pX1 = m_X1;
			*pY1 = m_Y1;
		}
		void MapScreen(float X0, float Y0, float X1, float Y1) override {}
		void QuadsBegin() override { ++m_Begins; }
		void QuadsEnd() override { ++m_Ends; }
		// 立即瓦片按自由 UV 提交贴图角点，计数只关心最终四边形数量。
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int) override {}
		void QuadsDrawTL(const CQuadItem *pArray, int Num) override { m_ImmediateDraws += Num; }
		void RenderTileLayer(int BufferContainerIndex, const ColorRGBA &Color, char **pOffsets, unsigned int *pCounts, size_t Count) override
		{
			for(size_t i = 0; i < Count; ++i)
			{
				m_LastBufferOffset = reinterpret_cast<offset_ptr>(pOffsets[i]);
				m_BufferVertices += pCounts[i];
			}
		}
		void RenderBorderTiles(int BufferContainerIndex, const ColorRGBA &Color, char *pOffset, const vec2 &Offset, const vec2 &Scale, uint32_t DrawNum) override { ++m_Borders; }
	};

	// 只准备四个瓦片的索引元数据；可见范围、合并和边框调用由真实图层执行。
	class CBufferedLayer : public CRenderLayerTile
	{
	public:
		explicit CBufferedLayer(CMapItemLayerTilemap &Item, IGraphics &Graphics, offset_ptr32 FirstQuad = 0) :
			CRenderLayerTile(0, 0, 0, &Item)
		{
			CRenderComponent::OnInit(&Graphics, nullptr, nullptr);
			m_VisualTiles.emplace();
			auto &Visuals = *m_VisualTiles;
			Visuals.m_Width = Visuals.m_Height = 2;
			Visuals.m_BufferContainerIndex = 1;
			Visuals.m_vBlockOffsets = {FirstQuad, FirstQuad + 4};
			Visuals.m_BorderKillTile.Draw(true);
			Visuals.m_BorderTopLeft.Draw(true);
			Visuals.m_vBorderLeft.resize(2);
			Visuals.m_vBorderTop.resize(2);
		}
		void Buffered(bool Border = false)
		{
			CRenderLayerParams Params{};
			Params.m_RenderTileBorder = Border;
			RenderTileLayer(ColorRGBA(1, 1, 1, 1), Params);
		}
		void KillBorder() { RenderKillTileBorder(ColorRGBA(1, 1, 1, 1)); }
		void EmptyClip() { m_LayerClip = CClipRegion(0, 0, 0, 32); }
		size_t PreparedRowCapacity() const
		{
			size_t Capacity = m_vRenderTileLayerRanges.capacity();
			for(const auto &Batch : m_VisualTiles->m_aDrawBatches)
				Capacity += Batch.m_vpOffsets.capacity() + Batch.m_vCounts.capacity();
			return Capacity;
		}
	};
}

TEST(MapRenderScreenIntegration, EveryImmediateTileEntryRejectsInvalidScreenBeforeDeviceOrTextUse)
{
	CScreenGraphics Graphics;
	Graphics.m_X1 = std::numeric_limits<float>::infinity();
	CRenderMap Map;
	Map.Init(&Graphics, nullptr);
	const ColorRGBA Color(1, 1, 1, 1);
	Map.RenderTileRectangle(0, 0, 1, 1, 1, 1, 32, Color, LAYERRENDERFLAG_TRANSPARENT);
	Map.RenderTilemap(nullptr, 1, 1, 32, Color, LAYERRENDERFLAG_OPAQUE);
	Map.RenderTelemap(nullptr, 1, 1, 32, Color, LAYERRENDERFLAG_OPAQUE);
	Map.RenderSwitchmap(nullptr, 1, 1, 32, Color, LAYERRENDERFLAG_OPAQUE);
	Map.RenderTunemap(nullptr, 1, 1, 32, Color, LAYERRENDERFLAG_OPAQUE, nullptr);
	Map.RenderTeleOverlay(nullptr, 1, 1, 32, OVERLAYRENDERFLAG_TEXT, 1);
	Map.RenderSpeedupOverlay(nullptr, 1, 1, 32, OVERLAYRENDERFLAG_TEXT, 1);
	Map.RenderSwitchOverlay(nullptr, 1, 1, 32, OVERLAYRENDERFLAG_TEXT, 1);
	Map.RenderTuneOverlay(nullptr, 1, 1, 32, OVERLAYRENDERFLAG_TEXT, 1);
	EXPECT_EQ(Graphics.m_Begins, 0);
	EXPECT_EQ(Graphics.m_Ends, 0);
	EXPECT_EQ(Graphics.m_ImmediateDraws, 0);
}

TEST(MapRenderScreenIntegration, NormalImmediateTileStillDrawsAndBalancesItsBatch)
{
	CScreenGraphics Graphics;
	CRenderMap Map;
	Map.Init(&Graphics, nullptr);
	CTile Tile{};
	Tile.m_Index = 1;
	Tile.m_Flags = TILEFLAG_OPAQUE;
	Map.RenderTilemap(&Tile, 1, 1, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_OPAQUE);
	EXPECT_EQ(Graphics.m_ImmediateDraws, 1);
	EXPECT_EQ(Graphics.m_Begins, 1);
	EXPECT_EQ(Graphics.m_Ends, 1);
}

TEST(MapRenderScreenIntegration, FiniteOutOfRangeViewportNeverStartsAnImmediateBatch)
{
	CScreenGraphics Graphics;
	Graphics.m_X1 = 1.0e30f;
	CRenderMap Map;
	Map.Init(&Graphics, nullptr);
	Map.RenderTilemap(nullptr, 1, 1, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_OPAQUE);
	EXPECT_EQ(Graphics.m_Begins, 0);
}

TEST(MapRenderScreenIntegration, ImmediateFailureDoesNotLatchOutTheNextValidFrame)
{
	CScreenGraphics Graphics;
	CRenderMap Map;
	Map.Init(&Graphics, nullptr);
	Graphics.m_X1 = std::numeric_limits<float>::quiet_NaN();
	Map.RenderTileRectangle(0, 0, 1, 1, 1, 0, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_TRANSPARENT);
	Graphics.m_X1 = 64;
	Map.RenderTileRectangle(0, 0, 1, 1, 1, 0, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_TRANSPARENT);
	EXPECT_EQ(Graphics.m_ImmediateDraws, 1);
	EXPECT_EQ(Graphics.m_Begins, Graphics.m_Ends);
}

TEST(MapRenderScreenIntegration, BufferedLayerRejectsNonFiniteScreenWithoutSubmittingRows)
{
	CScreenGraphics Graphics;
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics);
	Graphics.m_X1 = std::numeric_limits<float>::infinity();
	Layer.Buffered(true);
	EXPECT_EQ(Graphics.m_BufferVertices, 0);
	EXPECT_EQ(Graphics.m_Borders, 0);
	EXPECT_EQ(Layer.PreparedRowCapacity(), 0U);
}

TEST(MapRenderScreenIntegration, NormalBufferedLayerSubmitsAllFourTileIndices)
{
	CScreenGraphics Graphics;
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics);
	Layer.Buffered();
	EXPECT_EQ(Graphics.m_BufferVertices, 24);
}

TEST(MapRenderScreenIntegration, BufferedLayerPreservesLargeQuadOffsets)
{
	constexpr offset_ptr32 FirstQuad = 300'000'000u;
	constexpr uint64_t ExpectedOffset = static_cast<uint64_t>(FirstQuad) * 6 * sizeof(uint32_t);
	if(ExpectedOffset > std::numeric_limits<offset_ptr>::max())
		GTEST_SKIP() << "The tile index offset exceeds the platform address width.";

	CScreenGraphics Graphics;
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics, FirstQuad);
	Layer.Buffered();
	EXPECT_EQ(Graphics.m_BufferVertices, 24);
	EXPECT_EQ(Graphics.m_LastBufferOffset, ExpectedOffset);
}

TEST(MapRenderScreenIntegration, EmptyVerticalMapIntersectionDoesNotReserveOffscreenRows)
{
	CScreenGraphics Graphics;
	Graphics.m_Y0 = -6.0e10f;
	Graphics.m_Y1 = -5.99999e10f;
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics);
	Layer.Buffered();
	EXPECT_EQ(Graphics.m_BufferVertices, 0);
	EXPECT_EQ(Layer.PreparedRowCapacity(), 0U);
}

TEST(MapRenderScreenIntegration, KillBorderRejectsNonFiniteScreenBeforeSubmittingGeometry)
{
	CScreenGraphics Graphics;
	Graphics.m_X0 = -std::numeric_limits<float>::infinity();
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics);
	Layer.KillBorder();
	EXPECT_EQ(Graphics.m_Borders, 0);
}

TEST(MapRenderScreenIntegration, EmptyLayerClipDoesNotSuppressTheIndependentMapBorder)
{
	CScreenGraphics Graphics;
	Graphics.m_X0 = Graphics.m_Y0 = -32;
	CMapItemLayerTilemap Item{};
	CBufferedLayer Layer(Item, Graphics);
	Layer.EmptyClip();
	Layer.Buffered(true);
	EXPECT_EQ(Graphics.m_BufferVertices, 0);
	EXPECT_GT(Graphics.m_Borders, 0);
}

namespace
{
	class CTileUploadGraphics : public CScreenGraphics
	{
	public:
		struct SVertex
		{
			vec2 m_Pos;
			ubvec4 m_Uv;
		};
		std::vector<SVertex> m_vVertices;
		unsigned m_RepeatedQuads = 0;
		bool IsTileBufferingEnabled() override { return true; }
		CTextureHandle Atlas() { return CreateTextureHandle(1); }
		int CreateBufferObject(size_t Size, void *pData, int Flags, bool Moved) override
		{
			static_assert(sizeof(SVertex) == sizeof(vec2) + sizeof(ubvec4));
			m_vVertices.resize(Size / sizeof(SVertex));
			std::memcpy(m_vVertices.data(), pData, m_vVertices.size() * sizeof(SVertex));
			return CScreenGraphics::CreateBufferObject(Size, pData, Flags, Moved);
		}
		void RenderBorderTiles(int Container, const ColorRGBA &Color, char *pOffset, const vec2 &Offset, const vec2 &Scale, uint32_t Quads) override
		{
			EXPECT_EQ(Offset, vec2(0.0f, 0.0f));
			EXPECT_EQ(Scale, vec2(1.0f, 1.0f));
			m_LastBufferOffset = reinterpret_cast<offset_ptr>(pOffset);
			m_RepeatedQuads += Quads;
		}
	};

	class CUploadedTileLayer : public CRenderLayerTile
	{
		IGraphics::CTextureHandle m_Atlas;
		IGraphics::CTextureHandle GetTexture() const override { return m_Atlas; }

	public:
		CUploadedTileLayer(CTileUploadGraphics &Graphics, CMapItemLayerTilemap &Item, CTile *pTiles) :
			CRenderLayerTile(0, 0, 0, &Item), m_Atlas(Graphics.Atlas())
		{
			CRenderComponent::OnInit(&Graphics, nullptr, nullptr);
			m_pTiles = pTiles;
			m_LayerClip = CClipRegion(0, 0, Item.m_Width * 32.0f, Item.m_Height * 32.0f);
			UploadTileData(m_VisualTiles, 0, false).Finish();
		}
		~CUploadedTileLayer() override { Unload(); }
		void Draw() { RenderTileLayer(ColorRGBA(1, 1, 1, 1), CRenderLayerParams{}); }
	};
}

TEST(MapRenderScreenIntegration, TileRunsRepeatAtlasCoordinatesAndBreakAtGapsAndFlips)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = 12;
	Item.m_Height = 3;
	std::vector<CTile> vTiles(Item.m_Width * Item.m_Height);
	for(int X : {1, 2, 3, 5, 6, 7, 8, 9})
		vTiles[Item.m_Width + X].m_Index = 3;
	vTiles[Item.m_Width + 6].m_Flags = TILEFLAG_XFLIP;
	vTiles[Item.m_Width + 9].m_Index = 7;
	CTileUploadGraphics Graphics;
	Graphics.m_X1 = Item.m_Width * 32.0f;
	Graphics.m_Y1 = Item.m_Height * 32.0f;
	CUploadedTileLayer Layer(Graphics, Item, vTiles.data());
	Layer.Draw();
	ASSERT_EQ(Graphics.m_RepeatedQuads, 5u);
	const auto &v = Graphics.m_vVertices;
	ASSERT_EQ(v.size(), 20u);
	EXPECT_EQ(v[0].m_Pos, vec2(32, 32));
	EXPECT_EQ(v[1].m_Pos, vec2(128, 32));
	EXPECT_EQ(v[1].m_Uv.x, 3);
	EXPECT_EQ(v[4].m_Pos, vec2(160, 32));
	EXPECT_EQ(v[8].m_Uv.x, 1);
	EXPECT_EQ(v[9].m_Uv.x, 0);
	EXPECT_EQ(v[13].m_Uv.x, 2);
	EXPECT_EQ(v[16].m_Uv.z, 7);
}

TEST(MapRenderScreenIntegration, PartialBlockAtMapEdgeDrawsWithoutResubmittingEarlierBlocks)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = 38;
	Item.m_Height = 19;
	std::vector<CTile> vTiles(Item.m_Width * Item.m_Height);
	for(int X = 1; X < 37; ++X)
		vTiles[Item.m_Width + X].m_Index = 1;
	vTiles[17 * Item.m_Width + 35].m_Index = 7;
	CTileUploadGraphics Graphics;
	Graphics.m_X1 = Item.m_Width * 32.0f;
	Graphics.m_Y1 = Item.m_Height * 32.0f;
	CUploadedTileLayer Layer(Graphics, Item, vTiles.data());
	Layer.Draw();
	ASSERT_EQ(Graphics.m_RepeatedQuads, 4u);
	ASSERT_EQ(Graphics.m_vVertices.size(), 16u);
	EXPECT_EQ(Graphics.m_vVertices[1].m_Pos, Graphics.m_vVertices[4].m_Pos);
	EXPECT_EQ(Graphics.m_vVertices[5].m_Pos, Graphics.m_vVertices[8].m_Pos);
	Graphics.m_RepeatedQuads = 0;
	Graphics.m_X0 = 34 * 32.0f;
	Graphics.m_Y0 = 17 * 32.0f;
	Layer.Draw();
	EXPECT_EQ(Graphics.m_RepeatedQuads, 1u);
	EXPECT_EQ(Graphics.m_LastBufferOffset, 3u * 6 * sizeof(uint32_t));
}

TEST(MapRenderScreenIntegration, RepeatedTextureLayerSubmitsOnlyVisibleRangesTogether)
{
	class CRanges final : public CTileUploadGraphics
	{
	public:
		unsigned m_Batches = 0;
		std::vector<offset_ptr> m_vOffsets;
		std::vector<unsigned> m_vCounts;
		void RenderRepeatedTileLayer(int, const ColorRGBA &, char *const *ppOffsets, const unsigned *pCounts, size_t Count) override
		{
			++m_Batches;
			m_vOffsets.clear();
			for(size_t i = 0; i < Count; ++i)
				m_vOffsets.push_back(reinterpret_cast<offset_ptr>(ppOffsets[i]));
			m_vCounts.assign(pCounts, pCounts + Count);
		}
	};
	CMapItemLayerTilemap Item{};
	Item.m_Width = 40;
	Item.m_Height = 48;
	std::vector<CTile> vTiles(Item.m_Width * Item.m_Height);
	for(int Y : {1, 17, 33})
	{
		// 每行左侧三个地砖折成一个重复四边形，右侧留一个不可见的独立四边形。
		for(int X : {1, 2, 3, 34})
			vTiles[Y * Item.m_Width + X].m_Index = 5;
	}
	CRanges Graphics;
	Graphics.m_X1 = 10 * 32.f;
	Graphics.m_Y1 = Item.m_Height * 32.f;
	CUploadedTileLayer Layer(Graphics, Item, vTiles.data());
	Layer.Draw();
	EXPECT_EQ(Graphics.m_Batches, 1u);
	EXPECT_EQ(Graphics.m_RepeatedQuads, 0u);
	EXPECT_EQ(Graphics.m_BufferVertices, 0);
	EXPECT_EQ(Graphics.m_vOffsets, (std::vector<offset_ptr>{0, 48, 96}));
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<unsigned>{6, 6, 6}));

	Graphics.m_X0 = 33 * 32.f;
	Graphics.m_X1 = 38 * 32.f;
	Layer.Draw();
	EXPECT_EQ(Graphics.m_Batches, 2u);
	EXPECT_EQ(Graphics.m_vOffsets, (std::vector<offset_ptr>{24, 72, 120}));
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<unsigned>{6, 6, 6}));
}
