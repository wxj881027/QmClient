#include <engine/client/graphics_vertex_budget.h>
#include <engine/shared/config.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map/render_layer.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

#include <array>
#include <chrono>
#include <memory>
#include <optional>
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
			m_vDraws.push_back({m_BoundTexture.Id(), m_AttributeCounts.at(Container), m_BlendDisabled});
		}

	public:
		struct SDraw
		{
			int m_Texture;
			size_t m_Attributes;
			bool m_BlendDisabled;
		};
		struct SQuadBatch
		{
			int m_Offset;
			size_t m_Count;
			bool m_Grouped;
			std::vector<SQuadRenderInfo> m_vInfo;
		};
		std::vector<SQuadBatch> m_vQuadBatches;
		std::vector<SDraw> m_vDraws;
		ColorRGBA m_LastTileColor{};
		bool m_QuadBuffering = true;
		bool m_RejectContainer = false;
		bool m_BlendDisabled = false;
		int m_BlendNoneCalls = 0;
		bool m_ProceduralBatches = false;
		vec4 m_Screen = vec4(0, 0, 64, 64);
		std::vector<SProceduralEntityInstance> m_vEntityInstances;
		std::vector<int> m_vEntityQuads;
		std::vector<uint64_t> m_vSurfaceKeys;
		std::vector<SProceduralEntityBatchParams> m_vEntityParams;
		std::vector<int> m_vArrowPartsBeforeDigits;
		int m_ImmediateQuads = 0;
		std::vector<CFreeformItem> m_vUntexturedQuads;

		CTextureHandle MakeTexture() { return CreateTextureHandle(m_NextId++); }
		bool IsTileBufferingEnabled() override { return true; }
		bool IsQuadBufferingEnabled() override { return m_QuadBuffering; }
		void WrapClamp() override {}
		void WrapNormal() override {}
		void BlendNone() override
		{
			m_BlendDisabled = true;
			++m_BlendNoneCalls;
		}
		void BlendNormal() override { m_BlendDisabled = false; }
		void TextureSet(CTextureHandle Texture) override { m_BoundTexture = Texture; }
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_Screen.x;
			*pY0 = m_Screen.y;
			*pX1 = m_Screen.z;
			*pY1 = m_Screen.w;
		}
		bool HasProceduralEntityBatch() override { return m_ProceduralBatches; }
		void RenderProceduralEntitySurface(const SProceduralEntityBatchParams &Params, const CProceduralEntitySurface &Surface) override
		{
			m_vSurfaceKeys.push_back(Surface.Key());
			IGraphics::RenderProceduralEntitySurface(Params, Surface);
		}
		void RenderProceduralEntityBatch(const SProceduralEntityBatchParams &Params, std::span<const SProceduralEntityInstance> Instances) override
		{
			m_vEntityParams.push_back(Params);
			m_vArrowPartsBeforeDigits.push_back(m_ImmediateQuads);
			m_vEntityQuads.push_back(static_cast<int>(Instances.size()));
			m_vEntityInstances.insert(m_vEntityInstances.end(), Instances.begin(), Instances.end());
		}

		int CreateBufferContainer(SBufferContainerInfo *pInfo) override
		{
			if(m_RejectContainer)
				return -1;
			const int Container = CIconBenchmarkGraphics::CreateBufferContainer(pInfo);
			m_AttributeCounts.emplace(Container, pInfo->m_vAttributes.size());
			return Container;
		}
		void RenderQuadLayer(int Container, SQuadRenderInfo *pInfo, size_t Count, int Offset, bool Grouped) override
		{
			RecordDraw(Container);
			m_vQuadBatches.push_back({Offset, Count, Grouped, std::vector<SQuadRenderInfo>(pInfo, pInfo + (Grouped ? 1 : Count))});
		}
		void RenderTileLayer(int Container, const ColorRGBA &Color, char **, unsigned int *, size_t) override
		{
			m_LastTileColor = Color;
			RecordDraw(Container);
		}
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
	public:
		mutable int m_ColorCalls = 0;
		mutable int m_PositionCalls = 0;
		float m_Translation = 0.0f;
		float m_Angle = 0.0f;
		void EnvelopeEval(int Offset, int Envelope, ColorRGBA &Result, size_t Channels) const override
		{
			if(Channels == 4)
			{
				++m_ColorCalls;
				if(Envelope == HIDDEN_ENVELOPE)
					Result.a = 0.0f;
				else
					Result.r = 1.0f - Offset * 0.01f;
			}
			else if(Channels == 3)
			{
				++m_PositionCalls;
				if(Envelope >= 0)
				{
					Result.r = m_Translation + Offset;
					Result.b = m_Angle;
				}
			}
		}
	};

	class CReplaceableQuadCache : public CMap
	{
		int m_ReplacedIndex = -1;
		std::array<CQuad, 2> m_aReplacement;

	public:
		int m_DataReads = 0;
		int m_UnreadableIndex = -1;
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
			++m_DataReads;
			if(Index == m_UnreadableIndex)
				return nullptr;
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
		CMapItemLayerQuads m_MixedQuads{};
		CMapItemLayerQuads m_MovingQuads{};
		CMapItemLayerTilemap m_AnimatedTiles{};
		CMapItemLayerTilemap m_SurfaceTiles{};
		CMapItemLayerTilemap m_SpeedupItem{};
		CMapItemLayerTilemap m_DenseSpeedup{};
		CMapItemLayerTilemap m_SparseSwitch{};
		const int m_PreviousStyle = g_Config.m_QmEntityRenderStyle;
		const int m_PreviousSwitchAlpha = g_Config.m_QmEntityOverlaySwitchAlpha;
		const int m_PreviousDeathAlpha = g_Config.m_QmEntityOverlayDeathAlpha;
		const int m_PreviousWallAlpha = g_Config.m_QmEntityWallAlpha;
		const int m_PreviousRounded = g_Config.m_QmEntityRoundedCorners;
		const int m_PreviousBlendOff = g_Config.m_QmQuadBlendOff;
		std::unique_ptr<CRenderLayer> m_pLayer;

		void SetUp() override
		{
			g_Config.m_QmQuadBlendOff = 1;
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

			CMapItemEnvelope Envelope{};
			Envelope.m_Version = 2;
			Envelope.m_Channels = 3;
			Envelope.m_NumPoints = 2;
			Writer.AddItem(MAPITEMTYPE_ENVELOPE, 0, sizeof(Envelope), &Envelope);
			CEnvPoint aPoints[2]{};
			aPoints[1].m_Time = CFixedTime(1000);
			aPoints[1].m_aValues[0] = i2fx(1024);
			Writer.AddItem(MAPITEMTYPE_ENVPOINTS, 0, sizeof(aPoints), aPoints);

			std::array<CQuad, 6> aMixed;
			aMixed.fill(Quad);
			for(size_t i = 1; i < aMixed.size(); ++i)
			{
				aMixed[i].m_PosEnv = 0;
				aMixed[i].m_ColorEnv = i == 5 ? HIDDEN_ENVELOPE : 0;
				aMixed[i].m_ColorEnvOffset = i % 2 ? 0 : 20;
				aMixed[i].m_PosEnvOffset = i == 5 ? 50 : aMixed[i].m_ColorEnvOffset;
			}
			m_MixedQuads.m_Image = -1;
			m_MixedQuads.m_NumQuads = (int)aMixed.size();
			m_MixedQuads.m_Data = Writer.AddDataSwapped(sizeof(aMixed), aMixed.data());

			Quad.m_PosEnv = 0;
			std::vector<CQuad> vMoving(4 * gs_GraphicsMaxQuadsRenderCount + 3, Quad);
			for(size_t i = 0; i < vMoving.size(); ++i)
			{
				const size_t Block = i / gs_GraphicsMaxQuadsRenderCount;
				if(Block == 1 || Block == 4)
					for(auto &Point : vMoving[i].m_aPoints)
						Point.x += i2fx(512);
			}
			m_MovingQuads.m_Image = -1;
			m_MovingQuads.m_NumQuads = (int)vMoving.size();
			m_MovingQuads.m_Data = Writer.AddDataSwapped((int)(vMoving.size() * sizeof(CQuad)), vMoving.data());

			CTile aDesign[16]{};
			aDesign[5].m_Index = 1;
			m_AnimatedTiles.m_Image = -1;
			m_AnimatedTiles.m_Width = m_AnimatedTiles.m_Height = 4;
			m_AnimatedTiles.m_Color = CColor(255, 255, 255, 255);
			m_AnimatedTiles.m_ColorEnv = 0;
			m_AnimatedTiles.m_ColorEnvOffset = 20;
			m_AnimatedTiles.m_Data = Writer.AddData(sizeof(aDesign), aDesign);

			// 上方两个视图分别含墙和独立实体，下方 65 行起点需要跨批次提交。
			std::array<CTile, 64 * 70> aSurfaces{};
			aSurfaces[64 + 1].m_Index = TILE_SOLID;
			aSurfaces[64 + 3].m_Index = TILE_DEATH;
			aSurfaces[64 + 6].m_Index = TILE_NOHOOK;
			aSurfaces[64 + 8].m_Index = TILE_START;
			aSurfaces[64 + 8].m_Flags = TILEFLAG_ROTATE | TILEFLAG_XFLIP;
			for(size_t i = 64 * 5; i < aSurfaces.size(); ++i)
				aSurfaces[i].m_Index = TILE_START;
			m_SurfaceTiles.m_Image = -1;
			m_SurfaceTiles.m_Width = 64;
			m_SurfaceTiles.m_Height = 70;
			m_SurfaceTiles.m_Data = Writer.AddData(sizeof(aSurfaces), aSurfaces.data());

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
			g_Config.m_QmEntityOverlayDeathAlpha = m_PreviousDeathAlpha;
			g_Config.m_QmEntityWallAlpha = m_PreviousWallAlpha;
			g_Config.m_QmEntityRoundedCorners = m_PreviousRounded;
			g_Config.m_QmQuadBlendOff = m_PreviousBlendOff;
			if(m_pLayer)
				m_pLayer->Unload();
		}

		void Prepare()
		{
			m_pLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, true);
			ASSERT_TRUE(m_pLayer->IsValid());
			m_pLayer->Prepare().Finish();
		}

		void PrepareSurfaces()
		{
			g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_SOLID;
			g_Config.m_QmEntityOverlayDeathAlpha = 100;
			g_Config.m_QmEntityWallAlpha = 100;
			g_Config.m_QmEntityRoundedCorners = 1;
			m_Graphics.m_ProceduralBatches = true;
			m_pLayer = std::make_unique<CRenderLayerEntityGame>(0, 0, 0, &m_SurfaceTiles);
			Prepare();
		}

		void Draw(std::optional<std::chrono::nanoseconds> Time = std::nullopt, int Overlay = 50, CRenderLayerParams Params = {})
		{
			m_Graphics.m_vQuadBatches.clear();
			m_Graphics.m_vDraws.clear();
			m_Graphics.m_ImmediateQuads = 0;
			m_Graphics.m_vUntexturedQuads.clear();
			m_Graphics.m_vEntityInstances.clear();
			m_Graphics.m_vEntityQuads.clear();
			m_Graphics.m_vSurfaceKeys.clear();
			m_Graphics.m_vEntityParams.clear();
			m_Graphics.m_vArrowPartsBeforeDigits.clear();
			Params.m_RenderType = RENDERTYPE_FOREGROUND;
			Params.m_EntityOverlayVal = Overlay;
			Params.m_EnvelopeTime = Time;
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
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 1u);
	EXPECT_EQ(vDraws[0].m_Texture, -1);
	EXPECT_FALSE(vDraws[0].m_BlendDisabled);
	EXPECT_EQ(vDraws[0].m_Attributes, 2u);
	EXPECT_EQ(m_Graphics.m_BufferBytes, 4u * (4 * sizeof(float) + 4 * sizeof(uint8_t)));
}

TEST_F(MapLayerRenderResourcesIntegration, LoadedQuadImageKeepsItsTextureCoordinates)
{
	m_Images.m_Image = m_Graphics.MakeTexture();
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));

	const auto &vDraws = m_Graphics.m_vDraws;
	ASSERT_EQ(vDraws.size(), 1u);
	EXPECT_EQ(vDraws[0].m_Texture, m_Images.m_Image.Id());
	EXPECT_FALSE(vDraws[0].m_BlendDisabled);
	EXPECT_EQ(vDraws[0].m_Attributes, 3u);
	EXPECT_EQ(m_Graphics.m_BufferBytes, 4u * (6 * sizeof(float) + 4 * sizeof(uint8_t)));
}

TEST_F(MapLayerRenderResourcesIntegration, OpaqueBufferedLayerDoesNotReopenMapDataWhenBlendingIsFirstDisabled)
{
	m_QuadItem.m_Image = -1;
	g_Config.m_QmQuadBlendOff = 0;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	m_Map.UnloadData(m_QuadItem.m_Data);
	const int Reads = m_Map.m_DataReads;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FALSE(m_Graphics.m_vDraws.front().m_BlendDisabled);

	g_Config.m_QmQuadBlendOff = 1;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_TRUE(m_Graphics.m_vDraws.front().m_BlendDisabled);
	EXPECT_FALSE(m_Graphics.m_BlendDisabled);
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FALSE(m_Graphics.m_vDraws.front().m_BlendDisabled);
	EXPECT_EQ(m_Map.m_DataReads, Reads);
}

TEST_F(MapLayerRenderResourcesIntegration, ReloadRechecksAlphaOnTheLastQuadVertex)
{
	auto *pQuads = static_cast<CQuad *>(m_Map.GetDataSwapped(m_AnimatedQuadItem.m_Data));
	ASSERT_NE(pQuads, nullptr);
	pQuads[1].m_ColorEnv = -1;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_AnimatedQuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_TRUE(m_Graphics.m_vDraws.front().m_BlendDisabled);
	m_pLayer->Unload();

	pQuads = static_cast<CQuad *>(m_Map.GetDataSwapped(m_AnimatedQuadItem.m_Data));
	ASSERT_NE(pQuads, nullptr);
	pQuads[1].m_aColors[3].a = 254;
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FALSE(m_Graphics.m_vDraws.front().m_BlendDisabled);
}

TEST_F(MapLayerRenderResourcesIntegration, MixedColorEnvelopeKeepsBlendingWithoutReopeningUploadedQuadData)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_AnimatedQuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const int Reads = m_Map.m_DataReads;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FALSE(m_Graphics.m_vDraws.front().m_BlendDisabled);
	EXPECT_EQ(m_Map.m_DataReads, Reads);
}

TEST_F(MapLayerRenderResourcesIntegration, RejectedQuadUploadSkipsBlendingAndMapReads)
{
	m_QuadItem.m_Image = -1;
	m_Graphics.m_RejectContainer = true;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const int Reads = m_Map.m_DataReads;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_BlendNoneCalls, 0);
	EXPECT_EQ(m_Map.m_DataReads, Reads);
}

TEST_F(MapLayerRenderResourcesIntegration, ImmediateOpaqueLayerSharesOneMapReadWithItsFirstDraw)
{
	m_QuadItem.m_Image = -1;
	m_Graphics.m_QuadBuffering = false;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const int Reads = m_Map.m_DataReads;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	EXPECT_EQ(m_Graphics.m_ImmediateQuads, 1);
	EXPECT_EQ(m_Graphics.m_BlendNoneCalls, 1);
	EXPECT_FALSE(m_Graphics.m_BlendDisabled);
	EXPECT_EQ(m_Map.m_DataReads, Reads + 1);
}

TEST_F(MapLayerRenderResourcesIntegration, EmptyImmediateQuadDataDoesNotQualifyAsOpaque)
{
	m_QuadItem.m_Image = -1;
	m_Graphics.m_QuadBuffering = false;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_QuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	m_Map.m_UnreadableIndex = m_QuadItem.m_Data;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	EXPECT_EQ(m_Graphics.m_ImmediateQuads, 0);
	EXPECT_EQ(m_Graphics.m_BlendNoneCalls, 0);

	m_Map.m_UnreadableIndex = -1;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 0));
	EXPECT_EQ(m_Graphics.m_ImmediateQuads, 1);
	EXPECT_FALSE(m_Graphics.m_BlendDisabled);
}

TEST_F(MapLayerRenderResourcesIntegration, BufferedQuadsKeepUploadedAnimationAfterMapBufferRetirement)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_AnimatedQuadItem);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);

	ASSERT_NO_FATAL_FAILURE(m_Map.RetireQuadData(m_AnimatedQuadItem.m_Data));
	const int Reads = m_Map.m_DataReads;
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Map.m_DataReads, Reads);
	ASSERT_EQ(m_Graphics.m_vQuadBatches[0].m_vInfo.size(), 2u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vQuadBatches[0].m_vInfo[1].m_Color.a, 0.5f);
}

TEST_F(MapLayerRenderResourcesIntegration, MixedQuadsReuseSampledChannelsAndRetainNoMapDataDependency)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_MixedQuads);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const int Reads = m_Map.m_DataReads;
	const auto Time = std::chrono::nanoseconds(513);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	const auto &vBatches = m_Graphics.m_vQuadBatches;
	ASSERT_EQ(vBatches.size(), 1u);
	ASSERT_FALSE(vBatches[0].m_Grouped);
	ASSERT_EQ(vBatches[0].m_vInfo.size(), 6u);
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 3);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 2);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[0].m_Color.a, 0.5f);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[2].m_Color.r, 0.8f);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[4].m_Offsets.x, 20.f);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[5].m_Color.a, 0.f);

	ASSERT_NO_FATAL_FAILURE(Draw(Time, 25));
	ASSERT_EQ(vBatches.size(), 1u);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[2].m_Color.a, 0.75f);
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 3);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 2);
	m_EnvEval.m_Translation = 4.f;
	ASSERT_NO_FATAL_FAILURE(Draw(Time + std::chrono::nanoseconds(1)));
	ASSERT_EQ(vBatches.size(), 1u);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[1].m_Offsets.x, 4.f);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[2].m_Offsets.x, 24.f);
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 6);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 4);
	EXPECT_EQ(m_Map.m_DataReads, Reads);
}

TEST_F(MapLayerRenderResourcesIntegration, OfflineQuadsAndReboundEvaluatorDoNotUsePreviousSamples)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_MixedQuads);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 5);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 4);
	ASSERT_NO_FATAL_FAILURE(Draw());
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 10);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 8);

	const auto Time = std::chrono::nanoseconds(0);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	CLayerResourceEnvelopeEval Replacement;
	Replacement.m_Translation = 18.0f;
	m_pEnvelopes->SetEnvelopeEval(&Replacement);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	ASSERT_EQ(m_Graphics.m_vQuadBatches.size(), 1u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vQuadBatches[0].m_vInfo[1].m_Offsets.x, 18.f);
	EXPECT_EQ(Replacement.m_PositionCalls, 2);
	m_pEnvelopes->SetEnvelopeEval(&m_EnvEval);
}

TEST_F(MapLayerRenderResourcesIntegration, MovingGroupsRetainOrderAndClipIndependentlyForEachCamera)
{
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_MovingQuads);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const auto &vBatches = m_Graphics.m_vQuadBatches;
	constexpr int Block = (int)gs_GraphicsMaxQuadsRenderCount;
	const auto Time = std::chrono::nanoseconds(1);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	ASSERT_EQ(vBatches.size(), 2u);
	EXPECT_TRUE(vBatches[0].m_Grouped);
	EXPECT_EQ(vBatches[0].m_Offset, 0);
	EXPECT_EQ(vBatches[0].m_Count, (size_t)Block);
	EXPECT_EQ(vBatches[1].m_Offset, 2 * Block);
	EXPECT_EQ(vBatches[1].m_Count, (size_t)2 * Block);

	m_Graphics.m_Screen = vec4(512, 0, 576, 64);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	ASSERT_EQ(vBatches.size(), 2u);
	EXPECT_EQ(vBatches[0].m_Offset, Block);
	EXPECT_EQ(vBatches[1].m_Offset, 4 * Block);
	EXPECT_EQ(vBatches[1].m_Count, 3u);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 1);

	m_EnvEval.m_Translation = 1024.f;
	const auto Later = Time + std::chrono::nanoseconds(1);
	ASSERT_NO_FATAL_FAILURE(Draw(Later));
	EXPECT_TRUE(vBatches.empty());
	m_Graphics.m_Screen = vec4(1024, 0, 1600, 64);
	ASSERT_NO_FATAL_FAILURE(Draw(Later));
	ASSERT_EQ(vBatches.size(), 1u);
	EXPECT_EQ(vBatches[0].m_Count, (size_t)m_MovingQuads.m_NumQuads);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 2);

	// 若替换求值器的旋转值与地图极值表不同，平移裁剪不可用。
	m_EnvEval.m_Angle = 90.0f;
	m_Graphics.m_Screen = vec4(512, 0, 576, 64);
	ASSERT_NO_FATAL_FAILURE(Draw(Later + std::chrono::nanoseconds(1)));
	ASSERT_EQ(vBatches.size(), 1u);
	EXPECT_EQ(vBatches[0].m_Count, (size_t)m_MovingQuads.m_NumQuads);
	EXPECT_FLOAT_EQ(vBatches[0].m_vInfo[0].m_Rotation, pi / 2.f);
}

TEST_F(MapLayerRenderResourcesIntegration, ImmediateQuadsAndTilesShareOnlineSamplesWithoutSharingOverlay)
{
	m_Graphics.m_QuadBuffering = false;
	m_pLayer = std::make_unique<CRenderLayerQuads>(0, 0, 0, &m_MixedQuads);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	const auto Time = std::chrono::nanoseconds(900);
	ASSERT_NO_FATAL_FAILURE(Draw(Time));
	ASSERT_EQ(m_Graphics.m_ImmediateQuads, 5);
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 3);
	EXPECT_EQ(m_EnvEval.m_PositionCalls, 2);
	ASSERT_EQ(m_Graphics.m_vUntexturedQuads.size(), 5u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vUntexturedQuads[2].m_X0, 20.f);

	m_pLayer->Unload();
	m_pLayer = std::make_unique<CRenderLayerTile>(0, 1, 0, &m_AnimatedTiles);
	ASSERT_NO_FATAL_FAILURE(Prepare());
	ASSERT_NO_FATAL_FAILURE(Draw(Time, 25));
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastTileColor.r, 0.8f);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastTileColor.a, 0.75f);
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 3);
	ASSERT_NO_FATAL_FAILURE(Draw(Time - std::chrono::nanoseconds(1)));
	EXPECT_EQ(m_EnvEval.m_ColorCalls, 4);
	EXPECT_FLOAT_EQ(m_Graphics.m_LastTileColor.a, 0.5f);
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

TEST_F(MapLayerRenderResourcesIntegration, SurfaceViewsKeepWallOrderAndRefreshAnimationAndPalette)
{
	ASSERT_NO_FATAL_FAILURE(PrepareSurfaces());
	CRenderLayerParams Params{};
	Params.m_DeferEntitySurfaceOutlines = true;
	m_Graphics.m_Screen = vec4(0, 0, 96, 64);
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	const auto &vInstances = m_Graphics.m_vEntityInstances;
	const auto &vBatches = m_Graphics.m_vEntityParams;
	ASSERT_EQ(m_Graphics.m_vEntityQuads, (std::vector<int>{1, 1}));
	ASSERT_EQ(vInstances.size(), 2u);
	EXPECT_EQ(vInstances[0].m_Min.x, 32);
	EXPECT_EQ(vInstances[1].m_Min.x, 96);
	EXPECT_EQ(vInstances[1].m_Material.r & 15, 15);
	const auto vFirst = vInstances;
	const float WallAlpha = vBatches[0].m_aWallColors[0].w;
	const float DeathAlpha = vBatches[1].m_aCategoryColors[CQmEntityOverlayBuildPlan::DEATH].w;
	EXPECT_GT(WallAlpha, 0);
	EXPECT_GT(DeathAlpha, 0);

	m_Graphics.m_Screen = vec4(192, 0, 256, 64);
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vInstances.size(), 2u);
	EXPECT_EQ(vInstances[0].m_Min.x, 192);
	EXPECT_EQ(vInstances[1].m_Min.x, 256);
	EXPECT_NE(vInstances[1].m_Material.r & 128, 0);
	EXPECT_NE(vInstances[1].m_Material.g & 1, 0);

	// 回到第一组格子，镜头在格内移动，投影及着色参数仍来自本次调用。
	m_Graphics.m_Screen = vec4(1, 2, 97, 66);
	Params.m_EntityTime = 4.25f;
	Params.m_EntityLocalPos = vec2(21, -18);
	Params.m_Zoom = 1.25f;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 25, Params));
	ASSERT_EQ(vInstances.size(), vFirst.size());
	for(size_t i = 0; i < vFirst.size(); ++i)
	{
		EXPECT_EQ(vInstances[i].m_Min, vFirst[i].m_Min);
		EXPECT_EQ(vInstances[i].m_Max, vFirst[i].m_Max);
		EXPECT_EQ(vInstances[i].m_Material, vFirst[i].m_Material);
	}
	ASSERT_EQ(vBatches.size(), 2u);
	for(const auto &Batch : vBatches)
	{
		EXPECT_FLOAT_EQ(Batch.m_Params0.x, Params.m_EntityTime);
		EXPECT_FLOAT_EQ(Batch.m_Params0.y, Params.m_Zoom);
		EXPECT_FLOAT_EQ(Batch.m_Params1.y, Params.m_EntityLocalPos.x);
		EXPECT_FLOAT_EQ(Batch.m_Params1.z, Params.m_EntityLocalPos.y);
	}
	EXPECT_FLOAT_EQ(vBatches[0].m_aWallColors[0].w, WallAlpha * 0.5f);
	EXPECT_FLOAT_EQ(vBatches[1].m_aCategoryColors[CQmEntityOverlayBuildPlan::DEATH].w, DeathAlpha * 0.5f);
}

TEST_F(MapLayerRenderResourcesIntegration, SurfaceVisibilityAndCornerChangesInvalidateCachedGeometry)
{
	ASSERT_NO_FATAL_FAILURE(PrepareSurfaces());
	CRenderLayerParams Params{};
	Params.m_DeferEntitySurfaceOutlines = true;
	m_Graphics.m_Screen = vec4(0, 0, 96, 64);
	const auto &vInstances = m_Graphics.m_vEntityInstances;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vInstances.size(), 2u);
	EXPECT_EQ(vInstances[1].m_Material.r & 15, 15);
	g_Config.m_QmEntityOverlayDeathAlpha = 0;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vInstances.size(), 1u);
	EXPECT_EQ(vInstances[0].m_Min.x, 32);
	g_Config.m_QmEntityOverlayDeathAlpha = 100;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vInstances.size(), 2u);
	EXPECT_EQ(vInstances[1].m_Min.x, 96);

	g_Config.m_QmEntityRoundedCorners = 0;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_GE(vInstances.size(), 1u);
	EXPECT_EQ(vInstances.back().m_Min.x, 96);
	EXPECT_EQ(vInstances.back().m_Material.r & 15, 0);
}

TEST_F(MapLayerRenderResourcesIntegration, StableViewsRetainIndependentGeometryAndLivePalette)
{
	ASSERT_NO_FATAL_FAILURE(PrepareSurfaces());
	CRenderLayerParams Params{};
	Params.m_DeferEntitySurfaceOutlines = true;
	const auto FirstView = vec4(0, 6 * 32, 64 * 32, 12 * 32);
	const auto OtherView = vec4(0, 32 * 32, 64 * 32, 37 * 32);
	const auto &vKeys = m_Graphics.m_vSurfaceKeys;
	m_Graphics.m_Screen = FirstView;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	EXPECT_TRUE(vKeys.empty());
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vKeys.size(), 1u);
	const auto FirstKey = vKeys[0];
	const auto FirstCount = m_Graphics.m_vEntityInstances.size();

	m_Graphics.m_Screen = OtherView;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 50, Params));
	ASSERT_EQ(vKeys.size(), 1u);
	EXPECT_NE(vKeys[0], FirstKey);
	EXPECT_NE(m_Graphics.m_vEntityInstances.size(), FirstCount);

	m_Graphics.m_Screen = FirstView;
	Params.m_EntityTime = 7.25f;
	Params.m_EntityLocalPos = {9.5f, -7.5f};
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 25, Params));
	ASSERT_EQ(vKeys.size(), 1u);
	EXPECT_EQ(vKeys[0], FirstKey);
	EXPECT_EQ(m_Graphics.m_vEntityInstances.size(), FirstCount);
	ASSERT_EQ(m_Graphics.m_vEntityParams.size(), 1u);
	EXPECT_FLOAT_EQ(m_Graphics.m_vEntityParams[0].m_Params0.x, Params.m_EntityTime);
	EXPECT_FLOAT_EQ(m_Graphics.m_vEntityParams[0].m_Params1.y, Params.m_EntityLocalPos.x);

	g_Config.m_QmEntityRoundedCorners = 0;
	ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 25, Params));
	EXPECT_TRUE(vKeys.empty());
}

TEST_F(MapLayerRenderResourcesIntegration, OversizedSurfaceViewsNeverReplayJustTheFinalBatch)
{
	ASSERT_NO_FATAL_FAILURE(PrepareSurfaces());
	CRenderLayerParams Params{};
	Params.m_DeferEntitySurfaceOutlines = true;
	m_Graphics.m_Screen = vec4(0, 6 * 32, 64 * 32, 70 * 32);
	for(int Frame = 0; Frame < 2; ++Frame)
	{
		ASSERT_NO_FATAL_FAILURE(Draw(std::nullopt, 100, Params));
		ASSERT_EQ(m_Graphics.m_vEntityQuads, (std::vector<int>{4096, 64}));
		EXPECT_TRUE(m_Graphics.m_vSurfaceKeys.empty());
		const auto &vInstances = m_Graphics.m_vEntityInstances;
		ASSERT_EQ(vInstances.size(), 65u * 64);
		EXPECT_EQ(vInstances.front().m_Min, vec2(0, 5 * 32));
		EXPECT_EQ(vInstances.front().m_Max, vec2(32, 6 * 32));
		EXPECT_EQ(vInstances[4096].m_Min, vec2(0, 69 * 32));
		EXPECT_EQ(vInstances.back().m_Max, vec2(64 * 32, 70 * 32));
	}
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
	ASSERT_EQ(m_Graphics.m_vEntityInstances.size(), 512u * 21);
	ASSERT_GT(m_Graphics.m_vEntityQuads.size(), 1u);
	for(int Count : m_Graphics.m_vEntityQuads)
	{
		EXPECT_GT(Count, 0);
		EXPECT_LE(Count, GRAPHICS_VERTEX_CAPACITY / 4);
	}
	for(int Parts : m_Graphics.m_vArrowPartsBeforeDigits)
		EXPECT_EQ(Parts, 1024);
	EXPECT_GT(m_Graphics.m_vEntityInstances[0].m_Min.y, 16);
	EXPECT_LT(m_Graphics.m_vEntityInstances[14].m_Min.y, 16);
	EXPECT_GT(m_Graphics.m_vEntityInstances.back().m_Min.x, 127 * 32);

	// 即时路径每边额外保留一格，移动镜头后只剩第 60..63 列、第 0..2 行。
	m_Graphics.m_Screen = vec4(61 * 32, 32, 63 * 32, 64);
	ASSERT_NO_FATAL_FAILURE(Draw());
	ASSERT_EQ(m_Graphics.m_vUntexturedQuads.size(), 24u);
	ASSERT_EQ(m_Graphics.m_vEntityInstances.size(), 12u * 21);
	for(int i = 0; i < 12; ++i)
	{
		const auto &Head = m_Graphics.m_vUntexturedQuads[2 * i + 1];
		const int Left = (60 + i % 4) * 32;
		const int Top = (i / 4) * 32;
		EXPECT_EQ(Head.m_X1, Left + 28);
		EXPECT_EQ(Head.m_Y1, Top + 16);
		const auto Pos = m_Graphics.m_vEntityInstances[i * 21].m_Min;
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
	ASSERT_EQ(m_Graphics.m_vEntityInstances.size(), 13u);
	const auto Check = [&](int Segment, int X, int Y, bool Bottom) {
		const auto Pos = m_Graphics.m_vEntityInstances[Segment].m_Min;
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
	ASSERT_EQ(m_Graphics.m_vEntityInstances.size(), 5u);
	Check(0, 33, 0, true);
	Check(3, 32, 1, false);
}
