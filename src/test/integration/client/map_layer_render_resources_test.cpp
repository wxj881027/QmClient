#include <engine/client/graphics_vertex_budget.h>
#include <engine/shared/config.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map/render_layer.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

#include <array>
#include <memory>
#include <unordered_map>
#include <vector>

namespace
{
	class CLayerTextureGraphics : public CIconBenchmarkGraphics
	{
		CTextureHandle m_BoundTexture;
		std::unordered_map<int, size_t> m_AttributeCounts;

		void RecordDraw(int Container)
		{
			m_vDraws.push_back({m_BoundTexture.Id(), m_AttributeCounts.at(Container)});
		}

	public:
		struct SDraw
		{
			int m_Texture;
			size_t m_Attributes;
		};
		std::vector<SDraw> m_vDraws;
		bool m_QuadBuffering = true;
		bool m_ProceduralBatches = false;
		vec4 m_Screen = vec4(0, 0, 64, 64);
		std::vector<GL_SVertex> m_vDigitVertices;
		std::vector<int> m_vDigitQuads;
		std::vector<int> m_vArrowPartsBeforeDigits;
		int m_ImmediateQuads = 0;
		std::vector<CFreeformItem> m_vUntexturedQuads;

		CTextureHandle MakeTexture() { return CreateTextureHandle(m_NextId++); }
		bool IsTileBufferingEnabled() override { return true; }
		bool IsQuadBufferingEnabled() override { return m_QuadBuffering; }
		void WrapClamp() override {}
		void WrapNormal() override {}
		void BlendNormal() override {}
		void TextureSet(CTextureHandle Texture) override { m_BoundTexture = Texture; }
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_Screen.x;
			*pY0 = m_Screen.y;
			*pX1 = m_Screen.z;
			*pY1 = m_Screen.w;
		}
		bool HasProceduralEntityBatch() override { return m_ProceduralBatches; }
		void RenderProceduralEntityBatch(const SProceduralEntityBatchParams &, const GL_SVertex *pVertices, int NumQuads) override
		{
			m_vArrowPartsBeforeDigits.push_back(m_ImmediateQuads);
			m_vDigitQuads.push_back(NumQuads);
			m_vDigitVertices.insert(m_vDigitVertices.end(), pVertices, pVertices + 4 * NumQuads);
		}

		int CreateBufferContainer(SBufferContainerInfo *pInfo) override
		{
			const int Container = CIconBenchmarkGraphics::CreateBufferContainer(pInfo);
			m_AttributeCounts.emplace(Container, pInfo->m_vAttributes.size());
			return Container;
		}
		void RenderQuadLayer(int Container, SQuadRenderInfo *, size_t, int, bool) override { RecordDraw(Container); }
		void RenderTileLayer(int Container, const ColorRGBA &, char **, unsigned int *, size_t) override { RecordDraw(Container); }
		void TrianglesBegin() override {}
		void TrianglesEnd() override {}
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int) override {}
		// 地图四边形逐顶点上色；这里只统计立即提交的四边形数量。
		void SetColorVertex(const CColorVertex *, size_t) override {}
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Count) override
		{
			m_ImmediateQuads += Count;
			if(!m_BoundTexture.IsValid())
				m_vUntexturedQuads.insert(m_vUntexturedQuads.end(), pItems, pItems + Count);
		}
	};

	class CLayerTextureImages : public IMapImages
	{
	public:
		IGraphics::CTextureHandle m_Image;
		IGraphics::CTextureHandle m_Arrow;
		IGraphics::CTextureHandle m_Bottom;
		IGraphics::CTextureHandle m_Top;
		int m_TopRequests = 0;
		int m_BottomRequests = 0;

		IGraphics::CTextureHandle Get(int) const override { return m_Image; }
		int Num() const override { return 1; }
		IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType) override { return {}; }
		IGraphics::CTextureHandle GetSpeedupArrow() override { return m_Arrow; }
		IGraphics::CTextureHandle GetTuneColors() override { return {}; }
		IGraphics::CTextureHandle GetOverlayBottom() override
		{
			++m_BottomRequests;
			return m_Bottom;
		}
		IGraphics::CTextureHandle GetOverlayTop() override
		{
			++m_TopRequests;
			return m_Top;
		}
		IGraphics::CTextureHandle GetOverlayCenter() override { return {}; }
	};

	constexpr int HIDDEN_ENVELOPE = 1;

	class CLayerResourceEnvelopeEval : public IEnvelopeEval
	{
		void EnvelopeEval(int, int Envelope, ColorRGBA &Result, size_t Channels) const override
		{
			if(Envelope == HIDDEN_ENVELOPE && Channels == 4)
				Result.a = 0.0f;
		}
	};

	class CReplaceableQuadCache : public CMap
	{
		int m_ReplacedIndex = -1;
		std::array<CQuad, 2> m_aReplacement;

	public:
		void RetireQuadData(int Index)
		{
			auto *pPrevious = static_cast<CQuad *>(CMap::GetDataSwapped(Index));
			ASSERT_NE(pPrevious, nullptr);
			for(size_t i = 0; i < m_aReplacement.size(); ++i)
			{
				m_aReplacement[i] = pPrevious[i];
				// 旧缓冲继续存活。将已退役的内容设为不可见，便于安全观察绘制是否仍使用它。
				pPrevious[i].m_ColorEnv = HIDDEN_ENVELOPE;
			}
			m_ReplacedIndex = Index;
		}

		void *GetDataSwapped(int Index) override
		{
			return Index == m_ReplacedIndex ? m_aReplacement.data() : CMap::GetDataSwapped(Index);
		}
	};

	class MapLayerRenderResourcesIntegration : public ::testing::Test
	{
	protected:
		CLayerTextureGraphics m_Graphics;
		CLayerTextureImages m_Images;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CReplaceableQuadCache m_Map;
		CRenderMap m_RenderMap;
		CLayerResourceEnvelopeEval m_EnvEval;
		std::shared_ptr<CEnvelopeManager> m_pEnvelopes;
		CMapItemLayerQuads m_QuadItem{};
		CMapItemLayerQuads m_AnimatedQuadItem{};
		CMapItemLayerTilemap m_SpeedupItem{};
		CMapItemLayerTilemap m_DenseSpeedup{};
		CMapItemLayerTilemap m_SparseSwitch{};
		const int m_PreviousStyle = g_Config.m_QmEntityRenderStyle;
		const int m_PreviousSwitchAlpha = g_Config.m_QmEntityOverlaySwitchAlpha;
		std::unique_ptr<CRenderLayer> m_pLayer;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "layer-resources.map"));
			CMapItemVersion Version{};
			Version.m_Version = 1;
			Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);

			CQuad Quad{};
			Quad.m_PosEnv = Quad.m_ColorEnv = -1;
			Quad.m_aPoints[1] = {i2fx(32), 0};
			Quad.m_aPoints[2] = {0, i2fx(32)};
			Quad.m_aPoints[3] = {i2fx(32), i2fx(32)};
			Quad.m_aPoints[4] = {i2fx(16), i2fx(16)};
			for(auto &Color : Quad.m_aColors)
				Color = CColor(255, 255, 255, 255);
			m_QuadItem.m_Image = 0;
			m_QuadItem.m_NumQuads = 1;
			m_QuadItem.m_Data = Writer.AddDataSwapped(sizeof(Quad), &Quad);

			CQuad aAnimatedQuads[2] = {Quad, Quad};
			aAnimatedQuads[1].m_ColorEnv = 0;
			m_AnimatedQuadItem.m_Image = -1;
			m_AnimatedQuadItem.m_NumQuads = 2;
			m_AnimatedQuadItem.m_Data = Writer.AddDataSwapped(sizeof(aAnimatedQuads), aAnimatedQuads);

			CSpeedupTile aTiles[4]{};
			aTiles[0].m_Type = TILE_SPEED_BOOST;
			aTiles[0].m_Force = 3;
			aTiles[0].m_MaxSpeed = 6;
			aTiles[0].m_Angle = 90;
			m_SpeedupItem.m_Width = m_SpeedupItem.m_Height = 2;
			m_SpeedupItem.m_Image = -1;
			m_SpeedupItem.m_Color = CColor(255, 255, 255, 255);
			m_SpeedupItem.m_ColorEnv = -1;
			m_SpeedupItem.m_Speedup = Writer.AddData(sizeof(aTiles), aTiles);

			std::array<CSpeedupTile, 128 * 4> aDense{};
			for(auto &Tile : aDense)
			{
				Tile.m_Type = TILE_SPEED_BOOST;
				Tile.m_Force = 88;
				Tile.m_MaxSpeed = 8;
			}
			m_DenseSpeedup = m_SpeedupItem;
			m_DenseSpeedup.m_Width = 128;
			m_DenseSpeedup.m_Height = 4;
			m_DenseSpeedup.m_Speedup = Writer.AddData(sizeof(aDense), aDense.data());

			std::array<CSwitchTile, 64 * 18> aSwitch{};
			aSwitch[0] = {1, TILE_SWITCHOPEN, 0, 0};
			aSwitch[33] = {0, TILE_SWITCHOPEN, 0, 7};
			aSwitch[64 + 1] = {1, TILE_JUMP, 0, 1};
			aSwitch[64 + 32] = {1, TILE_DFREEZE, 0, 1};
			aSwitch.back() = {1, TILE_AIR, 0, 1};
			m_SparseSwitch = m_SpeedupItem;
			m_SparseSwitch.m_Width = 64;
			m_SparseSwitch.m_Height = 18;
			m_SparseSwitch.m_Switch = Writer.AddData(sizeof(aSwitch), aSwitch.data());

			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "layer-resources.map", IStorage::TYPE_SAVE));
			m_pEnvelopes = std::make_shared<CEnvelopeManager>(&m_EnvEval, &m_Map);
			m_RenderMap.Init(&m_Graphics, nullptr);
		}

		void TearDown() override
		{
			g_Config.m_QmEntityRenderStyle = m_PreviousStyle;
			g_Config.m_QmEntityOverlaySwitchAlpha = m_PreviousSwitchAlpha;
			if(m_pLayer)
				m_pLayer->Unload();
		}

		void Prepare()
		{
			m_pLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, true);
			ASSERT_TRUE(m_pLayer->IsValid());
			m_pLayer->Prepare().Finish();
		}

		void Draw()
		{
			m_Graphics.m_vDraws.clear();
			m_Graphics.m_ImmediateQuads = 0;
			m_Graphics.m_vUntexturedQuads.clear();
			m_Graphics.m_vDigitVertices.clear();
			m_Graphics.m_vDigitQuads.clear();
			m_Graphics.m_vArrowPartsBeforeDigits.clear();
			CRenderLayerParams Params{};
			Params.m_RenderType = RENDERTYPE_FOREGROUND;
			Params.m_EntityOverlayVal = 50;
			Params.m_RenderText = true;
			ASSERT_TRUE(m_pLayer->DoRender(Params));
			m_pLayer->Render(Params);
		}
	};
}

TEST_F(MapLayerRenderResourcesIntegration, MissingQuadImageUsesTheUntexturedVertexLayout)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 1u);
	EXPECT_EQ(vDraws[0].m_Texture, -1);
	EXPECT_EQ(vDraws[0].m_Attributes, 2u);
	EXPECT_EQ(m_Graphics.m_BufferBytes, 4u * (4 * sizeof(float) + 4 * sizeof(uint8_t)));
}

TEST_F(MapLayerRenderResourcesIntegration, LoadedQuadImageKeepsItsTextureCoordinates)
{
	m_Images.m_Image = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 1u);
	EXPECT_EQ(vDraws[0].m_Texture, m_Images.m_Image.Id());
	EXPECT_EQ(vDraws[0].m_Attributes, 3u);
	EXPECT_EQ(m_Graphics.m_BufferBytes, 4u * (6 * sizeof(float) + 4 * sizeof(uint8_t)));
}

TEST_F(MapLayerRenderResourcesIntegration, UngroupedBufferedQuadsUseTheCurrentMapData)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_AnimatedQuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);

	ASSERT_NO_FATAL_FAILURE(m_Map.RetireQuadData(m_AnimatedQuadItem.m_Data));
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_EQ(m_Graphics.m_vDraws.size(), 1u);
}

TEST_F(MapLayerRenderResourcesIntegration, ImmediateQuadsUseTheCurrentMapData)
{
	m_Graphics.m_QuadBuffering = false;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_AnimatedQuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_ImmediateQuads, 2);

	ASSERT_NO_FATAL_FAILURE(m_Map.RetireQuadData(m_AnimatedQuadItem.m_Data));
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_EQ(m_Graphics.m_ImmediateQuads, 2);
}

TEST_F(MapLayerRenderResourcesIntegration, SpeedupNumberBatchesKeepUvsWhenArrowTextureIsMissing)
{
	m_Images.m_Bottom = m_Graphics.MakeTexture();
	m_Images.m_Top = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerEntitySpeedup>(0, 0, 0, &m_SpeedupItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 3u);
	EXPECT_EQ(vDraws[0].m_Texture, -1);
	EXPECT_EQ(vDraws[0].m_Attributes, 1u);
	EXPECT_EQ(vDraws[1].m_Texture, m_Images.m_Bottom.Id());
	EXPECT_EQ(vDraws[1].m_Attributes, 2u);
	EXPECT_EQ(vDraws[2].m_Texture, m_Images.m_Top.Id());
	EXPECT_EQ(vDraws[2].m_Attributes, 2u);
}

TEST_F(MapLayerRenderResourcesIntegration, SpeedupNumberBatchCanDrawAgainWhenItsAtlasReturns)
{
	m_Images.m_Arrow = m_Graphics.MakeTexture();
	m_Images.m_Top = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerEntitySpeedup>(0, 0, 0, &m_SpeedupItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 2u);
	EXPECT_EQ(vDraws[0].m_Texture, m_Images.m_Arrow.Id());
	EXPECT_EQ(vDraws[1].m_Texture, m_Images.m_Top.Id());

	m_Images.m_Bottom = m_Graphics.MakeTexture();
	ASSERT_NO_FATAL_FAILURE(Draw());

	ASSERT_EQ(vDraws.size(), 3u);
	EXPECT_EQ(vDraws[1].m_Texture, m_Images.m_Bottom.Id());
	EXPECT_EQ(vDraws[1].m_Attributes, 2u);
	EXPECT_EQ(vDraws[2].m_Texture, m_Images.m_Top.Id());
}

TEST_F(MapLayerRenderResourcesIntegration, ProceduralSpeedupDrawsInMapDirectionAndKeepsNumberFallback)
{
	g_Config.m_QmEntityRenderStyle = 1;
	m_Images.m_Arrow = m_Graphics.MakeTexture();
	m_Images.m_Bottom = m_Graphics.MakeTexture();
	m_Images.m_Top = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerEntitySpeedup>(0, 0, 0, &m_SpeedupItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	ASSERT_EQ(m_Graphics.m_vUntexturedQuads.size(), 2u);
	const auto &Head = m_Graphics.m_vUntexturedQuads.back();
	EXPECT_NEAR(Head.m_X1, 16.0f, 0.001f);
	EXPECT_GT(Head.m_Y1, Head.m_Y0);
	EXPECT_GT(Head.m_Y1, Head.m_Y2);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 2u);
	EXPECT_EQ(m_Graphics.m_vDraws[0].m_Texture, m_Images.m_Bottom.Id());
	EXPECT_EQ(m_Graphics.m_vDraws[1].m_Texture, m_Images.m_Top.Id());

	g_Config.m_QmEntityRenderStyle = 0;
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_TRUE(m_Graphics.m_vUntexturedQuads.empty());
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 3u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_Texture, m_Images.m_Arrow.Id());
}

TEST_F(MapLayerRenderResourcesIntegration, SpeedupWithoutMaxSpeedOnlyRequestsTheForceAtlas)
{
	g_Config.m_QmEntityRenderStyle = 0;
	auto *pTiles = static_cast<CSpeedupTile *>(m_Map.GetData(m_SpeedupItem.m_Speedup));
	ASSERT_NE(pTiles, nullptr);
	pTiles[0].m_MaxSpeed = 0;
	m_Images.m_Arrow = m_Graphics.MakeTexture();
	m_Images.m_Top = m_Graphics.MakeTexture();
	m_Images.m_Bottom = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerEntitySpeedup>(0, 0, 0, &m_SpeedupItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_EQ(m_Images.m_TopRequests, 0);
	EXPECT_EQ(m_Images.m_BottomRequests, 1);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 2u);
	EXPECT_EQ(m_Graphics.m_vDraws[0].m_Texture, m_Images.m_Arrow.Id());
	EXPECT_EQ(m_Graphics.m_vDraws[1].m_Texture, m_Images.m_Bottom.Id());
}

TEST_F(MapLayerRenderResourcesIntegration, DenseSpeedupKeepsEveryDigitBehindArrowsAcrossBatchAndViewportBoundaries)
{
	g_Config.m_QmEntityRenderStyle = 1;
	m_Graphics.m_ProceduralBatches = true;
	m_Graphics.m_Screen = vec4(0, 0, 4096, 128);
	m_pLayer = std::make_unique<CRenderLayerEntitySpeedup>(0, 0, 0, &m_DenseSpeedup);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	// 每格先画加速值 88，再画上限 8，共 21 个亮段；数字必须全部排在箭头之后。
	ASSERT_EQ(m_Graphics.m_vUntexturedQuads.size(), 1024u);
	ASSERT_EQ(m_Graphics.m_vDigitVertices.size(), 512u * 21 * 4);
	ASSERT_GT(m_Graphics.m_vDigitQuads.size(), 1u);
	for(int Count : m_Graphics.m_vDigitQuads)
	{
		EXPECT_GT(Count, 0);
		EXPECT_LE(Count, GRAPHICS_VERTEX_CAPACITY / 4);
	}
	for(int Parts : m_Graphics.m_vArrowPartsBeforeDigits)
		EXPECT_EQ(Parts, 1024);
	EXPECT_GT(m_Graphics.m_vDigitVertices[0].m_Pos.y, 16);
	EXPECT_LT(m_Graphics.m_vDigitVertices[14 * 4].m_Pos.y, 16);
	EXPECT_GT(m_Graphics.m_vDigitVertices.back().m_Pos.x, 127 * 32);

	// 即时路径每边额外保留一格，移动镜头后只剩第 60..63 列、第 0..2 行。
	m_Graphics.m_Screen = vec4(61 * 32, 32, 63 * 32, 64);
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vUntexturedQuads.size(), 24u);
	ASSERT_EQ(m_Graphics.m_vDigitVertices.size(), 12u * 21 * 4);
	for(int i = 0; i < 12; ++i)
	{
		const auto &Head = m_Graphics.m_vUntexturedQuads[2 * i + 1];
		const int Left = (60 + i % 4) * 32;
		const int Top = (i / 4) * 32;
		EXPECT_EQ(Head.m_X1, Left + 28);
		EXPECT_EQ(Head.m_Y1, Top + 16);
		const auto Pos = m_Graphics.m_vDigitVertices[i * 21 * 4].m_Pos;
		EXPECT_GT(Pos.x, Left);
		EXPECT_LT(Pos.x, Left + 32);
		EXPECT_GT(Pos.y, Top + 16);
		EXPECT_LT(Pos.y, Top + 32);
	}
}

TEST_F(MapLayerRenderResourcesIntegration, SwitchDigitsKeepRowOrderAndIndependentDelayAcrossEmptyBlocks)
{
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityOverlaySwitchAlpha = 100;
	m_Graphics.m_ProceduralBatches = true;
	m_Graphics.m_Screen = vec4(0, 0, 64 * 32, 18 * 32);
	m_pLayer = std::make_unique<CRenderLayerEntitySwitch>(0, 0, 0, &m_SparseSwitch);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());

	// 1 占两段，7 占三段。跳跃格忽略编号，深冻格忽略延时，空格仍可带旧地图的独立数字。
	ASSERT_EQ(m_Graphics.m_vDigitVertices.size(), 13u * 4);
	const auto Check = [&](int Segment, int X, int Y, bool Bottom) {
		const auto Pos = m_Graphics.m_vDigitVertices[Segment * 4].m_Pos;
		EXPECT_GT(Pos.x, X * 32);
		EXPECT_LT(Pos.x, X * 32 + 32);
		EXPECT_GT(Pos.y, Y * 32 + (Bottom ? 16 : 0));
		EXPECT_LT(Pos.y, Y * 32 + (Bottom ? 32 : 16));
	};
	Check(0, 0, 0, false);
	Check(2, 33, 0, true);
	Check(5, 1, 1, true);
	Check(7, 32, 1, false);
	Check(9, 63, 17, false);
	Check(11, 63, 17, true);

	m_Graphics.m_Screen = vec4(32 * 32, 0, 34 * 32, 32);
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vDigitVertices.size(), 5u * 4);
	Check(0, 33, 0, true);
	Check(3, 32, 1, false);
}
