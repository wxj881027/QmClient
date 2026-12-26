#include <game/map/render_layer.h>
#include <game/map/render_map.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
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
		void RenderTileLayer(int, const ColorRGBA &, std::span<const STileLayerDrawRange> Ranges, bool) override
		{
			for(const auto &Range : Ranges)
			{
				m_LastBufferOffset = Range.IndexBufferByteOffset();
				m_BufferVertices += Range.IndexCount();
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
		size_t PreparedRowCapacity() const { return m_VisualTiles->m_vDrawRanges.capacity(); }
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
		std::vector<CGraphicTile> m_vPlainTiles;
		bool m_Textured = true;
		unsigned m_RequiredIndices = 0;
		unsigned m_RepeatedQuads = 0;
		unsigned m_RepeatedBatches = 0;
		std::vector<uint32_t> m_vFirstQuads;
		bool IsTileBufferingEnabled() override { return true; }
		CTextureHandle Atlas() { return m_Textured ? CreateTextureHandle(1) : CTextureHandle{}; }
		void IndicesNumRequiredNotify(unsigned int Count) override { m_RequiredIndices = Count; }
		int CreateBufferObject(size_t Size, void *pData, int Flags, bool Moved) override
		{
			static_assert(sizeof(SVertex) == sizeof(vec2) + sizeof(ubvec4));
			if(m_Textured)
			{
				m_vVertices.resize(Size / sizeof(SVertex));
				std::memcpy(m_vVertices.data(), pData, m_vVertices.size() * sizeof(SVertex));
			}
			else
			{
				m_vPlainTiles.resize(Size / sizeof(CGraphicTile));
				std::memcpy(m_vPlainTiles.data(), pData, m_vPlainTiles.size() * sizeof(CGraphicTile));
			}
			return CScreenGraphics::CreateBufferObject(Size, pData, Flags, Moved);
		}
		void RenderTileLayer(int Container, const ColorRGBA &Color, std::span<const STileLayerDrawRange> Ranges, bool Repeated) override
		{
			CScreenGraphics::RenderTileLayer(Container, Color, Ranges, Repeated);
			if(!Repeated)
				return;
			++m_RepeatedBatches;
			m_vFirstQuads.clear();
			for(const auto &Range : Ranges)
			{
				m_vFirstQuads.push_back(Range.m_FirstQuad);
				m_RepeatedQuads += Range.m_QuadCount;
			}
		}
	};

	class CUploadedTileLayer : public CRenderLayerTile
	{
		IGraphics::CTextureHandle m_Atlas;
		std::optional<int> m_SpeedupAngle;
		IGraphics::CTextureHandle GetTexture() const override { return m_Atlas; }
		void GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngle, unsigned int X, unsigned int Y, int Overlay) const override
		{
			CRenderLayerTile::GetTileData(pIndex, pFlags, pAngle, X, Y, Overlay);
			if(m_SpeedupAngle)
				*pAngle = *m_SpeedupAngle;
		}

	public:
		CUploadedTileLayer(CTileUploadGraphics &Graphics, CMapItemLayerTilemap &Item, CTile *pTiles, bool GameLayer = false, std::optional<int> SpeedupAngle = std::nullopt) :
			CRenderLayerTile(0, 0, 0, &Item), m_Atlas(Graphics.Atlas()), m_SpeedupAngle(SpeedupAngle)
		{
			CRenderComponent::OnInit(&Graphics, nullptr, nullptr);
			m_pTiles = pTiles;
			m_LayerClip = CClipRegion(0, 0, Item.m_Width * 32.0f, Item.m_Height * 32.0f);
			UploadTileData(m_VisualTiles, 0, m_SpeedupAngle.has_value(), GameLayer).Finish();
		}
		~CUploadedTileLayer() override { Unload(); }
		std::span<const offset_ptr32> BlockOffsets() const { return m_VisualTiles.value().m_vBlockOffsets; }
		void Draw() { RenderTileLayer(ColorRGBA(1, 1, 1, 1), CRenderLayerParams{}); }
	};
}

TEST(MapRenderScreenIntegration, NumberAndDelayUploadsSkipEmptyBlocksInRowOrder)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = 35;
	Item.m_Height = 18;
	std::vector<CTile> vTop(Item.m_Width * Item.m_Height);
	std::vector<CTile> vBottom(vTop.size());
	vTop[15 * Item.m_Width + 14].m_Index = 7;
	vTop[15 * Item.m_Width + 33].m_Index = 8;
	vBottom[15 * Item.m_Width + 33].m_Index = 9;
	vBottom[16 * Item.m_Width + 19].m_Index = 10;
	vBottom[17 * Item.m_Width + 34].m_Index = 11;
	CTileUploadGraphics TopGraphics, BottomGraphics;
	CUploadedTileLayer Top(TopGraphics, Item, vTop.data());
	CUploadedTileLayer Bottom(BottomGraphics, Item, vBottom.data());

	std::vector<int> vLabels;
	int Visits = 0;
	QmVisitTileNumberBlocks(Item.m_Width, 14, 35, 14, 18, Top.BlockOffsets(), Bottom.BlockOffsets(), [&](int Y, int Left, int Right) {
		for(int X = Left; X < Right; ++X)
		{
			++Visits;
			const int Index = Y * Item.m_Width + X;
			if(vTop.at(Index).m_Index)
				vLabels.push_back(vTop[Index].m_Index);
			if(vBottom.at(Index).m_Index)
				vLabels.push_back(vBottom[Index].m_Index);
		}
	});
	EXPECT_EQ(Visits, 48);
	EXPECT_EQ(vLabels, (std::vector<int>{7, 8, 9, 10, 11}));

	Visits = 0;
	QmVisitTileNumberBlocks(Item.m_Width, 14, 35, 16, 18, Top.BlockOffsets(), {}, [&](int, int Left, int Right) { Visits += Right - Left; });
	EXPECT_EQ(Visits, 0);
	QmVisitTileNumberBlocks(Item.m_Width, 14, 35, 16, 18, {}, Bottom.BlockOffsets(), [&](int, int Left, int Right) { Visits += Right - Left; });
	EXPECT_EQ(Visits, 38);
}

TEST(MapRenderScreenIntegration, IncompleteNumberIndexFallsBackToTheClippedRows)
{
	constexpr std::array<offset_ptr32, 2> aPartial{0, 0};
	constexpr std::array<offset_ptr32, 3> aEmpty{0, 0, 0};
	int Visits = 0;
	const auto Visit = [&](int Y, int Left, int Right) {
		EXPECT_EQ(Y, 2);
		EXPECT_EQ(Left, 8);
		EXPECT_EQ(Right, 23);
		Visits += Right - Left;
	};
	QmVisitTileNumberBlocks(32, 8, 23, 2, 3, aPartial, aEmpty, Visit);
	QmVisitTileNumberBlocks(32, 8, 23, 2, 3, {}, {}, Visit);
	EXPECT_EQ(Visits, 30);
}

TEST(MapRenderScreenIntegration, GameLayerUploadsKillCornersAndEdgesAfterInterior)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = Item.m_Height = 2;
	CTile aTiles[4]{};
	for(int i = 0; i < 4; ++i)
		aTiles[i].m_Index = i + 1;
	CTileUploadGraphics Graphics;
	CUploadedTileLayer Layer(Graphics, Item, aTiles, true);
	const auto &v = Graphics.m_vVertices;
	ASSERT_EQ(v.size(), 17u * 4);
	EXPECT_EQ(Graphics.m_RequiredIndices, 17u * 6);
	EXPECT_EQ(v[4 * 4].m_Uv.z, TILE_DEATH);
	EXPECT_EQ(v[5 * 4].m_Pos, vec2(-32, -32));
	EXPECT_EQ(v[6 * 4].m_Pos, vec2(0, -32));
	EXPECT_EQ(v[7 * 4].m_Pos, vec2(-32, 0));
	EXPECT_EQ(v[8 * 4].m_Pos, vec2(0, 0));
	EXPECT_EQ(v[10 * 4].m_Pos, vec2(32, -32));
	EXPECT_EQ(v[11 * 4].m_Uv.z, 3);
	EXPECT_EQ(v[14 * 4].m_Pos, vec2(-32, 32));
	EXPECT_EQ(v[15 * 4].m_Uv.z, 2);
	EXPECT_EQ(v[16 * 4].m_Pos, vec2(0, 32));
}

TEST(MapRenderScreenIntegration, PlainTileUploadKeepsLastBlockAndRightBorderAcrossChunks)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = Item.m_Height = 66;
	std::vector<CTile> vTiles(Item.m_Width * Item.m_Height);
	for(int Y = 1; Y <= 64; ++Y)
		for(int X = 1; X <= 64; ++X)
		{
			auto &Tile = vTiles[Y * Item.m_Width + X];
			Tile.m_Index = 3;
			Tile.m_Flags = TILEFLAG_XFLIP;
		}
	vTiles[64 * Item.m_Width + 65].m_Index = 7;
	CTileUploadGraphics Graphics;
	Graphics.m_Textured = false;
	CUploadedTileLayer Layer(Graphics, Item, vTiles.data());
	const auto &v = Graphics.m_vPlainTiles;
	ASSERT_EQ(v.size(), 4098u);
	EXPECT_EQ(Graphics.m_RequiredIndices, 4098u * 6);
	EXPECT_EQ(v[4095].m_TopLeft, vec2(2048, 2048));
	EXPECT_EQ(v[4096].m_BottomRight, vec2(2112, 2080));
	EXPECT_EQ(v.back().m_TopLeft, vec2(0, 2048));
}

TEST(MapRenderScreenIntegration, SpeedupTilesKeepIndependentVerticesAndQuarterTurnAtlasCoordinates)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = 4;
	Item.m_Height = 3;
	CTile aTiles[12]{};
	aTiles[5].m_Index = aTiles[6].m_Index = TILE_SPEED_BOOST;
	CTileUploadGraphics Graphics;
	CUploadedTileLayer Layer(Graphics, Item, aTiles, false, 90);
	const auto &v = Graphics.m_vVertices;
	ASSERT_EQ(v.size(), 8u);
	EXPECT_EQ(v[0].m_Uv, ubvec4(0, 1, 0, 1));
	EXPECT_EQ(v[1].m_Uv, ubvec4(0, 0, 0, 1));
	EXPECT_EQ(v[4].m_Pos, vec2(64, 32));
	EXPECT_EQ(v[4].m_Uv, v[0].m_Uv);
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

TEST(MapRenderScreenIntegration, RepeatedTileRangesStayInOneSubmissionAndFollowTheBlockWindow)
{
	CMapItemLayerTilemap Item{};
	Item.m_Width = 64;
	Item.m_Height = 40;
	std::vector<CTile> vTiles(Item.m_Width * Item.m_Height);
	for(int Y : {1, 17, 33})
		for(int X : {1, 2, 34, 35})
			vTiles[Y * Item.m_Width + X].m_Index = 3;
	CTileUploadGraphics Graphics;
	Graphics.m_X1 = 8 * 32.0f;
	Graphics.m_Y1 = Item.m_Height * 32.0f;
	CUploadedTileLayer Layer(Graphics, Item, vTiles.data());
	Layer.Draw();
	EXPECT_EQ(Graphics.m_RepeatedBatches, 1u);
	EXPECT_EQ(Graphics.m_RepeatedQuads, 3u);
	EXPECT_EQ(Graphics.m_vFirstQuads, (std::vector<uint32_t>{0, 2, 4}));

	Graphics.m_X0 = 1.5f * 32.0f;
	Layer.Draw();
	EXPECT_EQ(Graphics.m_RepeatedBatches, 2u);
	EXPECT_EQ(Graphics.m_vFirstQuads, (std::vector<uint32_t>{0, 2, 4}));

	Graphics.m_X0 = 33 * 32.0f;
	Graphics.m_X1 = 40 * 32.0f;
	Layer.Draw();
	EXPECT_EQ(Graphics.m_RepeatedBatches, 3u);
	EXPECT_EQ(Graphics.m_vFirstQuads, (std::vector<uint32_t>{1, 3, 5}));

	Graphics.m_X0 = 0;
	Layer.Draw();
	EXPECT_EQ(Graphics.m_RepeatedBatches, 4u);
	EXPECT_EQ(Graphics.m_vFirstQuads, (std::vector<uint32_t>{0}));
	EXPECT_EQ(Graphics.m_RepeatedQuads, 15u);
	EXPECT_EQ(Graphics.m_Borders, 0);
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
