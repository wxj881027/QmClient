#include <game/map/render_map.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <limits>
#include <vector>

namespace
{
	// 只记录设备收到的四边形和纹理坐标，边界延伸仍由生产渲染器执行。
	class CMapTileGraphics : public CIconBenchmarkGraphics
	{
		bool m_UseTextureArrays;
		vec2 m_ScreenTL = vec2(-64.0f, -64.0f);
		vec2 m_ScreenBR = vec2(160.0f, 160.0f);
		std::array<vec2, 4> m_aTextureCoords{};
		int m_TextureIndex = -1;
		ColorRGBA m_Color{};

	public:
		struct SDraw
		{
			CQuadItem m_Quad;
			std::array<vec2, 4> m_aTextureCoords;
			int m_TextureIndex;
			bool m_UsesTextureArray;
			ColorRGBA m_Color;
		};

		std::vector<SDraw> m_vDraws;
		int m_Batches = 0;
		int m_Subsets = 0;
		int m_ArrayBegins = 0;
		int m_ArrayEnds = 0;
		int m_AtlasBegins = 0;
		int m_AtlasEnds = 0;

		explicit CMapTileGraphics(bool UseTextureArrays) :
			m_UseTextureArrays(UseTextureArrays) {}

		bool HasTextureArraysSupport() const override { return m_UseTextureArrays; }
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_ScreenTL.x;
			*pY0 = m_ScreenTL.y;
			*pX1 = m_ScreenBR.x;
			*pY1 = m_ScreenBR.y;
		}
		void MapScreen(float X0, float Y0, float X1, float Y1) override
		{
			m_ScreenTL = vec2(X0, Y0);
			m_ScreenBR = vec2(X1, Y1);
		}
		using CIconBenchmarkGraphics::SetColor;
		void SetColor(ColorRGBA Color) override { m_Color = Color; }
		void QuadsBegin() override { ++m_AtlasBegins; }
		void QuadsEnd() override { ++m_AtlasEnds; }
		void QuadsTex3DBegin() override { ++m_ArrayBegins; }
		void QuadsTex3DEnd() override { ++m_ArrayEnds; }
		void QuadsSetSubsetFree(float X0, float Y0, float X1, float Y1, float X2, float Y2, float X3, float Y3, int Index = -1) override
		{
			++m_Subsets;
			m_aTextureCoords = {vec2(X0, Y0), vec2(X1, Y1), vec2(X2, Y2), vec2(X3, Y3)};
			m_TextureIndex = Index;
		}
		// 引擎接口新增的纹理目标标志：测试桩不加载真实纹理，统一返回 0（不启用数组/3D 目标）。
		int TextureLoadFlags() override { return 0; }
		void QuadsDrawTL(const CQuadItem *pArray, int Num) override { Record(pArray, Num, false); }
		void QuadsTex3DDrawTL(const CQuadItem *pArray, int Num) override { Record(pArray, Num, true); }

		const SDraw *FindDraw(float X, float Y) const
		{
			for(const SDraw &Draw : m_vDraws)
			{
				if(Draw.m_Quad.m_X == X && Draw.m_Quad.m_Y == Y)
					return &Draw;
			}
			return nullptr;
		}

	private:
		void Record(const CQuadItem *pArray, int Num, bool UsesTextureArray)
		{
			++m_Batches;
			for(int i = 0; i < Num; ++i)
				m_vDraws.push_back({pArray[i], m_aTextureCoords, m_TextureIndex, UsesTextureArray, m_Color});
		}
	};

	class CMapTileBorderTest : public ::testing::TestWithParam<bool>
	{
	protected:
		static std::array<CTile, 9> MakeTiles()
		{
			std::array<CTile, 9> aTiles{};
			const std::array<unsigned char, 9> aIndices = {17, 18, 19, 33, 34, 35, 49, 50, 51};
			for(size_t i = 0; i < aTiles.size(); ++i)
			{
				aTiles[i].m_Index = aIndices[i];
				aTiles[i].m_Flags = TILEFLAG_OPAQUE;
			}
			return aTiles;
		}

		void ExpectTexture(const CMapTileGraphics::SDraw &Draw, int Index, int AtlasColumn, int AtlasRow)
		{
			EXPECT_EQ(Draw.m_UsesTextureArray, GetParam());
			if(GetParam())
			{
				EXPECT_EQ(Draw.m_TextureIndex, Index);
			}
			else
			{
				EXPECT_EQ(Draw.m_TextureIndex, -1);
				// 图集坐标应落在预期格内，不依赖生产实现的像素修正公式。
				for(const vec2 Coord : Draw.m_aTextureCoords)
				{
					EXPECT_GT(Coord.x, AtlasColumn / 16.0f);
					EXPECT_LT(Coord.x, (AtlasColumn + 1) / 16.0f);
					EXPECT_GT(Coord.y, AtlasRow / 16.0f);
					EXPECT_LT(Coord.y, (AtlasRow + 1) / 16.0f);
				}
			}
		}

		void ExpectDrawingPath(const CMapTileGraphics &Graphics)
		{
			EXPECT_EQ(Graphics.m_ArrayBegins, GetParam() ? 1 : 0);
			EXPECT_EQ(Graphics.m_ArrayEnds, GetParam() ? 1 : 0);
			EXPECT_EQ(Graphics.m_AtlasBegins, GetParam() ? 0 : 1);
			EXPECT_EQ(Graphics.m_AtlasEnds, GetParam() ? 0 : 1);
		}
	};
}

TEST_P(CMapTileBorderTest, ExtendDrawsAllSidesAndCornersUsingNearestEdgeTile)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	auto aTiles = MakeTiles();

	RenderMap.RenderTilemap(aTiles.data(), 3, 3, 32.0f, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_OPAQUE | TILERENDERFLAG_EXTEND);

	struct SExpectedTile
	{
		float m_X;
		float m_Y;
		int m_Index;
		int m_AtlasColumn;
		int m_AtlasRow;
	};
	const std::array<SExpectedTile, 8> aExpected = {{
		{-64, -64, 17, 1, 1},
		{128, -64, 19, 3, 1},
		{-64, 128, 49, 1, 3},
		{128, 128, 51, 3, 3},
		{-64, 32, 33, 1, 2},
		{128, 32, 35, 3, 2},
		{32, -64, 18, 2, 1},
		{32, 128, 50, 2, 3},
	}};
	for(const SExpectedTile &Expected : aExpected)
	{
		SCOPED_TRACE(::testing::Message() << "quad at " << Expected.m_X << ", " << Expected.m_Y);
		const auto *pDraw = Graphics.FindDraw(Expected.m_X, Expected.m_Y);
		ASSERT_NE(pDraw, nullptr);
		EXPECT_FLOAT_EQ(pDraw->m_Quad.m_Width, 32.0f);
		EXPECT_FLOAT_EQ(pDraw->m_Quad.m_Height, 32.0f);
		ExpectTexture(*pDraw, Expected.m_Index, Expected.m_AtlasColumn, Expected.m_AtlasRow);
	}
	ExpectDrawingPath(Graphics);
}

TEST_P(CMapTileBorderTest, WithoutExtendDrawsOnlyTilesInsideMap)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	auto aTiles = MakeTiles();

	RenderMap.RenderTilemap(aTiles.data(), 3, 3, 32.0f, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_OPAQUE);

	ASSERT_EQ(Graphics.m_vDraws.size(), 9U);
	for(const auto &Draw : Graphics.m_vDraws)
	{
		EXPECT_GE(Draw.m_Quad.m_X, 0.0f);
		EXPECT_GE(Draw.m_Quad.m_Y, 0.0f);
		EXPECT_LE(Draw.m_Quad.m_X + Draw.m_Quad.m_Width, 96.0f);
		EXPECT_LE(Draw.m_Quad.m_Y + Draw.m_Quad.m_Height, 96.0f);
	}
	const auto *pCenter = Graphics.FindDraw(32.0f, 32.0f);
	ASSERT_NE(pCenter, nullptr);
	ExpectTexture(*pCenter, 34, 2, 2);
	ExpectDrawingPath(Graphics);
}

TEST_P(CMapTileBorderTest, LongRunKeepsIndividualCellsAndSplitsAtOrientationChanges)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	std::array<CTile, 300> aTiles{};
	for(auto &Tile : aTiles)
		Tile.m_Index = 17;
	aTiles[298].m_Flags = TILEFLAG_XFLIP | TILEFLAG_ROTATE;
	aTiles[299].m_Flags = TILEFLAG_YFLIP;
	Graphics.MapScreen(0, 0, 9600, 32);
	RenderMap.RenderTilemap(aTiles.data(), 300, 1, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_TRANSPARENT);

	ASSERT_EQ(Graphics.m_vDraws.size(), aTiles.size());
	EXPECT_LT(Graphics.m_Batches, 10);
	EXPECT_EQ(Graphics.m_Subsets, 3);
	for(size_t i = 0; i < aTiles.size(); ++i)
	{
		const auto &Draw = Graphics.m_vDraws[i];
		EXPECT_EQ(Draw.m_Quad, IGraphics::CQuadItem(i * 32, 0, 32, 32));
		ExpectTexture(Draw, 17, 1, 1);
	}
	const auto &aNormal = Graphics.m_vDraws.front().m_aTextureCoords;
	const std::array<vec2, 4> aRotated = {aNormal[2], aNormal[1], aNormal[0], aNormal[3]};
	const std::array<vec2, 4> aFlipped = {aNormal[3], aNormal[2], aNormal[1], aNormal[0]};
	EXPECT_EQ(Graphics.m_vDraws[298].m_aTextureCoords, aRotated);
	EXPECT_EQ(Graphics.m_vDraws[299].m_aTextureCoords, aFlipped);
	ExpectDrawingPath(Graphics);
}

TEST_P(CMapTileBorderTest, SwitchingViewsRecomputesAtlasInsetAndReadsEditedCells)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	CTile Tile{};
	Tile.m_Index = 17;
	auto Draw = [&](float Width) {
		Graphics.MapScreen(0, 0, Width, 128);
		RenderMap.RenderTilemap(&Tile, 1, 1, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_TRANSPARENT);
	};
	Draw(320);
	Draw(1280);
	Draw(320);
	Tile.m_Index = 18;
	Draw(320);
	ASSERT_EQ(Graphics.m_vDraws.size(), 4U);
	const auto &vDraws = Graphics.m_vDraws;
	EXPECT_EQ(vDraws[0].m_aTextureCoords, vDraws[2].m_aTextureCoords);
	if(GetParam())
		EXPECT_EQ(vDraws[0].m_aTextureCoords, vDraws[1].m_aTextureCoords);
	else
		EXPECT_LT(vDraws[0].m_aTextureCoords[0].x, vDraws[1].m_aTextureCoords[0].x);
	ExpectTexture(vDraws[3], 18, 2, 1);
}

TEST_P(CMapTileBorderTest, FilterRejectionDoesNotConsumeSkipAndFadedOpaqueTilesMoveToTransparentPass)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	std::array<CTile, 4> aTiles{};
	for(size_t i = 0; i < aTiles.size(); ++i)
	{
		aTiles[i].m_Index = static_cast<unsigned char>(17 + i);
		aTiles[i].m_Flags = TILEFLAG_OPAQUE;
	}
	aTiles[0].m_Skip = 2;
	aTiles[1].m_Skip = 1;
	std::vector<int> vSeen;
	auto Filter = [](unsigned char Index, void *pUser) {
		static_cast<std::vector<int> *>(pUser)->push_back(Index);
		return Index != 17;
	};
	const ColorRGBA Color(1, 1, 1, 254.0f / 255.0f);
	RenderMap.RenderTilemap(aTiles.data(), 4, 1, 32, Color, LAYERRENDERFLAG_OPAQUE, Filter, &vSeen);
	EXPECT_TRUE(Graphics.m_vDraws.empty());
	RenderMap.RenderTilemap(aTiles.data(), 4, 1, 32, Color, LAYERRENDERFLAG_TRANSPARENT, Filter, &vSeen);
	EXPECT_EQ(vSeen, (std::vector<int>{17, 18, 20, 17, 18, 20}));
	ASSERT_EQ(Graphics.m_vDraws.size(), 2U);
	EXPECT_FLOAT_EQ(Graphics.m_vDraws[0].m_Quad.m_X, 32.0f);
	EXPECT_FLOAT_EQ(Graphics.m_vDraws[1].m_Quad.m_X, 96.0f);
	EXPECT_EQ(Graphics.m_vDraws[1].m_Color, Color);
}

TEST_P(CMapTileBorderTest, SwitchUsesOriginalTypeForFilteringAndRemappedTextureForDrawing)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	CSwitchTile Tile{};
	Tile.m_Type = TILE_SWITCHTIMEDOPEN;
	Tile.m_Flags = TILEFLAG_OPAQUE;
	const ColorRGBA Color(1, 1, 1, 0.5f);
	RenderMap.RenderSwitchmap(&Tile, 1, 1, 32, Color, LAYERRENDERFLAG_OPAQUE, [](unsigned char Index, void *) {
		return Index == TILE_SWITCHTIMEDOPEN;
	});
	ASSERT_EQ(Graphics.m_vDraws.size(), 1U);
	ExpectTexture(Graphics.m_vDraws.front(), 8, 8, 0);
	EXPECT_EQ(Graphics.m_vDraws.front().m_Color, Color);
}

TEST_P(CMapTileBorderTest, TuneRunsKeepFirstSeenColorsAndRestoreUntintedCells)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	std::array<CTuneTile, 5> aTiles{};
	const std::array<uint8_t, 5> aNumbers = {99, 99, 0, 2, 99};
	for(size_t i = 0; i < aTiles.size(); ++i)
	{
		aTiles[i].m_Type = TILE_TUNE;
		aTiles[i].m_Number = aNumbers[i];
	}
	CTuneColorMapper Mapper;
	const ColorRGBA Tint(0.8f, 0.7f, 0.6f, 0.43f);
	RenderMap.RenderTunemap(aTiles.data(), 5, 1, 32, Tint, LAYERRENDERFLAG_TRANSPARENT, &Mapper);

	ASSERT_EQ(Graphics.m_vDraws.size(), 5U);
	EXPECT_EQ(Graphics.m_Batches, 4);
	EXPECT_EQ(Graphics.m_Subsets, 1);
	const ColorRGBA First = Mapper.TuneColorIndexToColor(1).Multiply(Tint);
	const ColorRGBA Second = Mapper.TuneColorIndexToColor(2).Multiply(Tint);
	const std::array<ColorRGBA, 5> aExpected = {First, First, Tint, Second, First};
	for(size_t i = 0; i < aTiles.size(); ++i)
	{
		EXPECT_EQ(Graphics.m_vDraws[i].m_Color, aExpected[i]);
		ExpectTexture(Graphics.m_vDraws[i], TILE_TUNE, 4, 4);
	}
}

TEST_P(CMapTileBorderTest, EmptyInteriorSkipsWholeSpansEvenWhenRectangleEndExceedsIntRange)
{
	CMapTileGraphics Graphics(GetParam());
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	Graphics.MapScreen(0, 0, 96, 64);
	constexpr int Max = std::numeric_limits<int>::max();
	RenderMap.RenderTileRectangle(1, 1, Max, Max, 0, TILE_DEATH, 32, ColorRGBA(1, 1, 1, 1), LAYERRENDERFLAG_TRANSPARENT);
	// 即时路径在四边各多取一格，总共 5 x 4 格，去掉右下的 3 x 2 空白。
	ASSERT_EQ(Graphics.m_vDraws.size(), 14U);
	EXPECT_EQ(Graphics.m_Batches, 1);
	EXPECT_NE(Graphics.FindDraw(0, 64), nullptr);
	EXPECT_NE(Graphics.FindDraw(96, 0), nullptr);
	EXPECT_EQ(Graphics.FindDraw(32, 32), nullptr);
	EXPECT_EQ(Graphics.FindDraw(96, 64), nullptr);
	ExpectDrawingPath(Graphics);
}

INSTANTIATE_TEST_SUITE_P(TextureFormats, CMapTileBorderTest, ::testing::Bool(), [](const auto &Info) {
	return Info.param ? "TextureArrays" : "LegacyAtlas";
});
