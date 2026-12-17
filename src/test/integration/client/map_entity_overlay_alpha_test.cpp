#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map/map_renderer.h>
#include <game/map/qm_entity_procedural.h>
#include <game/map/render_layer.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace
{
	class CEntityPassGraphics : public CIconBenchmarkGraphics
	{
		std::unordered_map<int, size_t> m_AttributeCounts;

	public:
		struct SDraw
		{
			ColorRGBA m_Color;
			unsigned m_NumIndices;
		};
		std::vector<SDraw> m_vDraws;
		int m_ProceduralQuads = 0;
		float m_MaxProceduralQuadWidth = 0.0f;
		float m_EnamelBatchStyle = 0.0f;
		ColorRGBA m_BatchFreeze;
		bool m_ProceduralBatch = false;
		bool m_TileBuffering = true;
		float m_ViewScale = 1.0f;
		float m_ViewX = 0.0f;
		int m_LegacyTeleQuads = 0;
		int m_AtlasPasses = 0;
		int m_AtlasIndex = 0;
		std::vector<std::pair<int, float>> m_vAtlasTiles;
		int m_GeometryBatches = 0;
		int m_GeometryCircles = 0;
		uint32_t m_BufferedBorderTiles = 0;
		int m_SpawnPixels = 0;
		std::vector<CQuadItem> m_vFlatQuads;
		std::vector<SRoundedRectSdfParams> m_vTeleRects;
		std::vector<CFreeformItem> m_vTeleBorders;
		std::vector<ColorRGBA> m_vFreeformColors;
		std::multimap<float, ColorRGBA> m_GradientColorsByX;
		bool m_CaptureGradient = false;
		std::array<CColorVertex, 4> m_aVertexColors{};
		bool m_HasGradientVertexColors = false;
		std::vector<unsigned char> m_vProceduralEdges;
		std::vector<unsigned char> m_vProceduralCorners;
		ColorRGBA m_FreeformColor;
		bool m_InTriangles = false;
		std::vector<char> m_vSurfaceCommands;

		CTextureHandle MakeTexture() { return CreateTextureHandle(m_NextId++); }
		bool IsTileBufferingEnabled() override { return m_TileBuffering; }
		bool HasRoundedRectSdf() override { return true; }
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Rect) override { m_vTeleRects.push_back(Rect); }
		bool IsQuadBufferingEnabled() override { return true; }
		bool HasTextureArraysSupport() const override { return true; }
		bool HasProceduralEntityBatch() override { return m_ProceduralBatch; }
		void BlendNone() override {}
		void BlendNormal() override {}
		void WrapClamp() override {}
		void WrapNormal() override {}
		void TextureSet(CTextureHandle) override {}
		void ClipDisable() override {}
		void MapScreen(float, float, float, float) override {}
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_ViewX;
			*pY0 = 0.0f;
			*pX1 = m_ViewX + 192.0f * m_ViewScale;
			*pY1 = 32.0f * m_ViewScale;
		}

		int CreateBufferContainer(SBufferContainerInfo *pInfo) override
		{
			const int Container = CIconBenchmarkGraphics::CreateBufferContainer(pInfo);
			m_AttributeCounts.emplace(Container, pInfo->m_vAttributes.size());
			return Container;
		}
		void RenderTileLayer(int, const ColorRGBA &Color, char **, unsigned int *pDrawCounts, size_t NumOffsets) override
		{
			unsigned NumIndices = 0;
			for(size_t i = 0; i < NumOffsets; ++i)
				NumIndices += pDrawCounts[i];
			if(NumIndices > 0)
				m_vDraws.push_back({Color, NumIndices});
		}
		void RenderBorderTiles(int, const ColorRGBA &, char *, const vec2 &, const vec2 &, uint32_t DrawNum) override
		{
			m_BufferedBorderTiles += DrawNum;
		}
		void RenderProceduralEntityBatch(const SProceduralEntityBatchParams &Params, const GL_SVertex *pVertices, int NumQuads) override
		{
			m_vSurfaceCommands.push_back('F');
			m_EnamelBatchStyle = Params.m_Params0.w;
			const vec4 &Freeze = Params.m_aCategoryColors[CQmEntityOverlayBuildPlan::FREEZE];
			m_BatchFreeze = ColorRGBA(Freeze.x, Freeze.y, Freeze.z, Freeze.w);
			m_ProceduralQuads += NumQuads;
			for(int Quad = 0; Quad < NumQuads; ++Quad)
			{
				m_MaxProceduralQuadWidth = std::max(m_MaxProceduralQuadWidth, pVertices[Quad * 4 + 1].m_Pos.x - pVertices[Quad * 4].m_Pos.x);
				m_vProceduralEdges.push_back(pVertices[Quad * 4].m_Color.b);
				m_vProceduralCorners.push_back(pVertices[Quad * 4].m_Color.r & 15u);
			}
		}
		void QuadsBegin() override { ++m_GeometryBatches; }
		void QuadsEnd() override {}
		void DrawCircle(float, float, float, int) override { ++m_GeometryCircles; }
		void QuadsDrawTL(const CQuadItem *pItems, int Count) override
		{
			m_SpawnPixels += Count;
			m_vFlatQuads.insert(m_vFlatQuads.end(), pItems, pItems + Count);
		}
		void QuadsSetSubset(float, float, float, float) override {}
		void SetColor(ColorRGBA Color) override
		{
			m_FreeformColor = Color;
			m_HasGradientVertexColors = false;
		}
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Count) override
		{
			m_vSurfaceCommands.insert(m_vSurfaceCommands.end(), Count, m_InTriangles ? 'F' : 'B');
			m_vTeleBorders.insert(m_vTeleBorders.end(), pItems, pItems + Count);
			m_vFreeformColors.insert(m_vFreeformColors.end(), Count, m_FreeformColor);
			if(m_CaptureGradient && m_HasGradientVertexColors)
			{
				for(int i = 0; i < Count; ++i)
				{
					const float aX[] = {pItems[i].m_X0, pItems[i].m_X1, pItems[i].m_X2, pItems[i].m_X3};
					for(size_t Corner = 0; Corner < std::size(aX); ++Corner)
					{
						const auto &Vertex = m_aVertexColors[Corner];
						m_GradientColorsByX.emplace(aX[Corner], ColorRGBA(Vertex.m_R, Vertex.m_G, Vertex.m_B, Vertex.m_A));
					}
				}
			}
		}
		void QuadsTex3DBegin() override { ++m_AtlasPasses; }
		void QuadsTex3DEnd() override {}
		void QuadsTex3DDrawTL(const CQuadItem *, int Count) override
		{
			m_LegacyTeleQuads += Count;
			m_vAtlasTiles.insert(m_vAtlasTiles.end(), Count, {m_AtlasIndex, m_FreeformColor.a});
		}
		void TrianglesBegin() override { m_InTriangles = true; }
		void TrianglesEnd() override { m_InTriangles = false; }
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int Index) override
		{
			m_AtlasIndex = Index;
		}
		void SetColorVertex(const CColorVertex *pColors, size_t Num) override
		{
			m_HasGradientVertexColors = Num == m_aVertexColors.size();
			if(m_HasGradientVertexColors)
			{
				for(size_t i = 0; i < Num; ++i)
					m_aVertexColors[pColors[i].m_Index] = pColors[i];
			}
		}
	};

	class CEntityPassImages : public IMapImages
	{
	public:
		int m_EntityTextureRequests = 0;
		IGraphics::CTextureHandle Get(int) const override { return {}; }
		int Num() const override { return 0; }
		IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType) override
		{
			++m_EntityTextureRequests;
			return {};
		}
		IGraphics::CTextureHandle GetSpeedupArrow() override { return {}; }
		IGraphics::CTextureHandle GetTuneColors() override { return {}; }
		IGraphics::CTextureHandle GetOverlayBottom() override { return {}; }
		IGraphics::CTextureHandle GetOverlayTop() override { return {}; }
		IGraphics::CTextureHandle GetOverlayCenter() override { return {}; }
	};

	class CEntityPassEnvelopeEval : public IEnvelopeEval
	{
		void EnvelopeEval(int, int, ColorRGBA &, size_t) const override {}
	};

	class MapEntityOverlayAlphaIntegration : public ::testing::Test
	{
	protected:
		CEntityPassGraphics m_Graphics;
		CEntityPassImages m_Images;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CMap m_Map;
		CRenderMap m_RenderMap;
		CEntityPassEnvelopeEval m_EnvEval;
		std::shared_ptr<CEnvelopeManager> m_pEnvelopes;
		CMapItemLayerTilemap m_Item{};
		CMapItemLayerTilemap m_PeerItem{};
		std::unique_ptr<CRenderLayerEntityGame> m_pLayer;
		std::unique_ptr<CRenderLayerEntityTele> m_pTeleLayer;
		int m_OldTeleAlpha = g_Config.m_QmEntityOverlayTeleAlpha;
		int m_OldCheckpointAlpha = g_Config.m_QmEntityOverlayTeleCheckpointAlpha;
		int m_OldFreezeAlpha = 100;
		int m_OldDeathAlpha = 100;
		int m_OldUnfreezeAlpha = 100;
		int m_OldDeepFreezeAlpha = 100;
		int m_OldDeepUnfreezeAlpha = 100;
		int m_OldRenderStyle = 0;
		int m_OldWallAlpha = 100;
		int m_OldRoundedCorners = g_Config.m_QmEntityRoundedCorners;
		int m_OldSurfaceOutline = g_Config.m_QmEntitySurfaceOutline;
		int m_OldSurfaceOutlineWidth = g_Config.m_QmEntitySurfaceOutlineWidth;
		int m_OldCustomOutlineColors = g_Config.m_QmEntityCustomOutlineColors;
		int m_OldUnifiedOutlineColor = g_Config.m_QmEntityUnifiedOutlineColor;
		int m_OldCustomColors = g_Config.m_QmEntityCustomColors;
		int m_OldMapEdgeExtend = g_Config.m_QmEntityMapEdgeExtend;

		void SetUp() override
		{
			m_OldFreezeAlpha = g_Config.m_QmEntityOverlayFreezeAlpha;
			m_OldDeathAlpha = g_Config.m_QmEntityOverlayDeathAlpha;
			m_OldUnfreezeAlpha = g_Config.m_QmEntityOverlayUnfreezeAlpha;
			m_OldDeepFreezeAlpha = g_Config.m_QmEntityOverlayDeepFreezeAlpha;
			m_OldDeepUnfreezeAlpha = g_Config.m_QmEntityOverlayDeepUnfreezeAlpha;
			m_OldRenderStyle = g_Config.m_QmEntityRenderStyle;
			m_OldWallAlpha = g_Config.m_QmEntityWallAlpha;
			g_Config.m_QmEntityRenderStyle = 0;
			g_Config.m_QmEntitySurfaceOutlineWidth = CConfig::ms_QmEntitySurfaceOutlineWidth;

			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
		}

		void PrepareMap(bool Walls, bool Dense = false, bool Spawns = false, bool Joined = false, bool SeparateLayers = false, int RaceMarker = TILE_AIR)
		{
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "entity-overlay-alpha.map"));
			CTile aTiles[6] = {};
			if(RaceMarker != TILE_AIR)
			{
				aTiles[0].m_Index = RaceMarker;
				aTiles[1].m_Index = RaceMarker;
				aTiles[1].m_Flags = TILEFLAG_ROTATE;
			}
			else if(Joined)
			{
				aTiles[0].m_Index = TILE_SOLID;
				if(!SeparateLayers)
					aTiles[1].m_Index = TILE_FREEZE;
			}
			else if(Spawns)
			{
				aTiles[0].m_Index = ENTITY_OFFSET + ENTITY_SPAWN;
				aTiles[1].m_Index = ENTITY_OFFSET + ENTITY_SPAWN_BLUE;
			}
			else if(Dense)
			{
				for(int Index = 0; Index < 6; ++Index)
					aTiles[Index].m_Index = Index < 3 ? TILE_SOLID : TILE_NOHOOK;
			}
			else if(Walls)
			{
				aTiles[0].m_Index = TILE_THROUGH;
				aTiles[1].m_Index = TILE_SOLID;
				aTiles[2].m_Index = TILE_NOHOOK;
				aTiles[3].m_Index = TILE_STOP;
				aTiles[5].m_Index = TILE_SOLID;
			}
			else
			{
				aTiles[0].m_Index = TILE_FREEZE;
				aTiles[1].m_Index = TILE_DEATH;
			}
			const int Width = Walls || Dense ? 6 : 2;
			const int DataIndex = Writer.AddData(Width * sizeof(CTile), aTiles);
			ASSERT_GE(DataIndex, 0);
			if(SeparateLayers)
			{
				CTile aPeerTiles[2] = {};
				aPeerTiles[1].m_Index = TILE_FREEZE;
				m_PeerItem.m_Width = 2;
				m_PeerItem.m_Height = 1;
				m_PeerItem.m_Front = Writer.AddData(sizeof(aPeerTiles), aPeerTiles);
				ASSERT_GE(m_PeerItem.m_Front, 0);
			}
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "entity-overlay-alpha.map", IStorage::TYPE_SAVE));

			m_Item.m_Width = Width;
			m_Item.m_Height = 1;
			m_Item.m_Image = -1;
			m_Item.m_Color = CColor(255, 255, 255, 255);
			m_Item.m_ColorEnv = -1;
			m_Item.m_Flags = TILESLAYERFLAG_GAME;
			m_Item.m_Data = DataIndex;
			m_pEnvelopes = std::make_shared<CEnvelopeManager>(&m_EnvEval, &m_Map);
			m_RenderMap.Init(&m_Graphics, nullptr);
		}

		void TearDown() override
		{
			if(m_pLayer)
				m_pLayer->Unload();
			if(m_pTeleLayer)
				m_pTeleLayer->Unload();
			g_Config.m_QmEntityOverlayTeleAlpha = m_OldTeleAlpha;
			g_Config.m_QmEntityOverlayTeleCheckpointAlpha = m_OldCheckpointAlpha;
			g_Config.m_QmEntityOverlayFreezeAlpha = m_OldFreezeAlpha;
			g_Config.m_QmEntityOverlayDeathAlpha = m_OldDeathAlpha;
			g_Config.m_QmEntityOverlayUnfreezeAlpha = m_OldUnfreezeAlpha;
			g_Config.m_QmEntityOverlayDeepFreezeAlpha = m_OldDeepFreezeAlpha;
			g_Config.m_QmEntityOverlayDeepUnfreezeAlpha = m_OldDeepUnfreezeAlpha;
			g_Config.m_QmEntityRenderStyle = m_OldRenderStyle;
			g_Config.m_QmEntityWallAlpha = m_OldWallAlpha;
			g_Config.m_QmEntityRoundedCorners = m_OldRoundedCorners;
			g_Config.m_QmEntitySurfaceOutline = m_OldSurfaceOutline;
			g_Config.m_QmEntitySurfaceOutlineWidth = m_OldSurfaceOutlineWidth;
			g_Config.m_QmEntityCustomOutlineColors = m_OldCustomOutlineColors;
			g_Config.m_QmEntityUnifiedOutlineColor = m_OldUnifiedOutlineColor;
			g_Config.m_QmEntityCustomColors = m_OldCustomColors;
			g_Config.m_QmEntityMapEdgeExtend = m_OldMapEdgeExtend;
		}

		void Prepare(bool Walls = false, bool Dense = false, bool Spawns = false, bool Joined = false, bool SeparateLayers = false, int RaceMarker = TILE_AIR)
		{
			ASSERT_NO_FATAL_FAILURE(PrepareMap(Walls, Dense, Spawns, Joined, SeparateLayers, RaceMarker));
			m_pLayer = std::make_unique<CRenderLayerEntityGame>(0, 0, TILESLAYERFLAG_GAME, &m_Item);
			if(SeparateLayers)
				m_pLayer->SetProceduralSurfacePeer(&m_PeerItem);
			m_pLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, true);
			ASSERT_TRUE(m_pLayer->IsValid());
			m_pLayer->Prepare().Finish();
		}

		void PrepareTele(bool Buffering, bool Adjacent = false, bool Concave = false, bool WallPeer = false)
		{
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "tele-overlay.map"));
			CTeleTile aTiles[] = {{7, TILE_TELEIN}, {7, TILE_TELECHECK}, {0, TILE_TELECHECKIN}, {0, 0}, {0, 0}};
			if(Adjacent)
			{
				aTiles[1] = {7, TILE_TELEIN};
				aTiles[2] = {8, TILE_TELEIN};
				aTiles[3] = {8, TILE_TELEOUT};
				aTiles[4] = {8, TILE_TELEOUT};
			}
			if(Concave)
			{
				aTiles[1] = {7, TILE_TELEIN};
				aTiles[2] = {7, TILE_TELEIN};
				aTiles[3] = {};
				aTiles[4] = {};
			}
			const int DataIndex = Writer.AddData(sizeof(aTiles), aTiles);
			ASSERT_GE(DataIndex, 0);
			if(WallPeer)
			{
				CTile aWalls[std::size(aTiles)] = {};
				aWalls[3].m_Index = TILE_NOHOOK;
				m_PeerItem.m_Width = std::size(aWalls);
				m_PeerItem.m_Height = 1;
				m_PeerItem.m_Data = Writer.AddData(sizeof(aWalls), aWalls);
				m_PeerItem.m_Image = -1;
				m_PeerItem.m_Color = CColor(255, 255, 255, 255);
				m_PeerItem.m_ColorEnv = -1;
				m_PeerItem.m_Flags = TILESLAYERFLAG_GAME;
				ASSERT_GE(m_PeerItem.m_Data, 0);
			}
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "tele-overlay.map", IStorage::TYPE_SAVE));
			m_Item.m_Width = Concave ? 2 : std::size(aTiles);
			m_Item.m_Height = Concave ? 2 : 1;
			m_Item.m_Tele = DataIndex;
			m_Item.m_Flags = TILESLAYERFLAG_TELE;
			m_pEnvelopes = std::make_shared<CEnvelopeManager>(&m_EnvEval, &m_Map);
			m_RenderMap.Init(&m_Graphics, nullptr);
			m_Graphics.m_TileBuffering = Buffering;
			m_pTeleLayer = std::make_unique<CRenderLayerEntityTele>(0, 0, TILESLAYERFLAG_TELE, &m_Item);
			if(WallPeer)
			{
				m_pTeleLayer->SetProceduralSurfacePeers(&m_PeerItem, nullptr);
				m_pLayer = std::make_unique<CRenderLayerEntityGame>(0, 1, TILESLAYERFLAG_GAME, &m_PeerItem);
				m_pLayer->SetProceduralSurfaceTele(&m_Item);
				m_pLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, Buffering);
				ASSERT_TRUE(m_pLayer->IsValid());
				m_pLayer->Prepare().Finish();
			}
			m_pTeleLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, Buffering);
			ASSERT_TRUE(m_pTeleLayer->IsValid());
			m_pTeleLayer->Prepare().Finish();
			m_Images.m_EntityTextureRequests = 0;
		}

		void CheckProceduralTele(bool Buffering)
		{
			ASSERT_NO_FATAL_FAILURE(PrepareTele(Buffering));
			g_Config.m_QmEntityRenderStyle = 1;
			g_Config.m_QmEntityOverlayTeleAlpha = 50;
			g_Config.m_QmEntityOverlayTeleCheckpointAlpha = 100;
			g_Config.m_QmEntitySurfaceOutline = 0;
			g_Config.m_QmEntityRoundedCorners = 0;
			CRenderLayerParams Params{};
			Params.m_EntityOverlayVal = 80;
			m_pTeleLayer->Render(Params);
			EXPECT_TRUE(m_Graphics.m_vTeleRects.empty());
			ASSERT_EQ(m_Graphics.m_vFreeformColors.size(), 2u);
			EXPECT_EQ(m_Images.m_EntityTextureRequests, 1);
			if(Buffering)
			{
				ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
				EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 6u);
				EXPECT_FLOAT_EQ(m_Graphics.m_vDraws.front().m_Color.a, 0.8f);
			}
			else
				EXPECT_EQ(m_Graphics.m_LegacyTeleQuads, 1);
			EXPECT_FLOAT_EQ(m_Graphics.m_vFreeformColors[0].a * 2, m_Graphics.m_vFreeformColors[1].a);

			g_Config.m_QmEntityOverlayTeleCheckpointAlpha = 0;
			m_Graphics.m_vTeleBorders.clear();
			m_Graphics.m_vFreeformColors.clear();
			m_pTeleLayer->Render(Params);
			ASSERT_EQ(m_Graphics.m_vTeleBorders.size(), 1u);
			EXPECT_EQ(m_Graphics.m_vTeleBorders.front().m_X0, 0.0f);

			g_Config.m_QmEntityRenderStyle = 0;
			m_Graphics.m_vTeleRects.clear();
			m_pTeleLayer->Render(Params);
			EXPECT_TRUE(m_Graphics.m_vTeleRects.empty());
			EXPECT_EQ(m_Images.m_EntityTextureRequests, 2);
		}

		std::vector<ColorRGBA> Draw(int OverlayPercent, bool RenderBorder = false, const SQmGoresEntityPalette *pGoresPalette = nullptr)
		{
			m_Graphics.m_vDraws.clear();
			m_Graphics.m_ProceduralQuads = 0;
			CRenderLayerParams Params{};
			Params.m_RenderType = RENDERTYPE_FOREGROUND;
			Params.m_EntityOverlayVal = OverlayPercent;
			Params.m_pGoresPalette = pGoresPalette;
			Params.m_RenderText = false;
			Params.m_RenderTileBorder = RenderBorder;
			EXPECT_TRUE(m_pLayer->DoRender(Params));
			m_pLayer->Render(Params);

			std::vector<ColorRGBA> vColors;
			vColors.reserve(m_Graphics.m_vDraws.size());
			for(const auto &Draw : m_Graphics.m_vDraws)
				vColors.push_back(Draw.m_Color);
			return vColors;
		}
	};
} // namespace

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralKillBorderClipsToTheOutsideOfTheMap)
{
	Prepare();
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityOverlayDeathAlpha = 100;
	const float LeftBoundary = -BorderRenderDistance * 32.0f;
	m_Graphics.m_ViewX = LeftBoundary - 40.0f;

	for(const bool Buffering : {true, false})
	{
		SCOPED_TRACE(Buffering);
		m_Graphics.m_TileBuffering = Buffering;
		m_Graphics.m_vFlatQuads.clear();
		Draw(100, true);
		ASSERT_EQ(m_Graphics.m_vFlatQuads.size(), 1u);
		const auto &Quad = m_Graphics.m_vFlatQuads.front();
		EXPECT_FLOAT_EQ(Quad.m_X, LeftBoundary - 40.0f);
		EXPECT_FLOAT_EQ(Quad.m_Width, 40.0f);
		EXPECT_FLOAT_EQ(Quad.m_Height, 32.0f);
		EXPECT_EQ(m_Graphics.m_LegacyTeleQuads, 0);
		EXPECT_EQ(m_Graphics.m_BufferedBorderTiles, 0u);

		m_Graphics.m_vFlatQuads.clear();
		Draw(100, false);
		EXPECT_TRUE(m_Graphics.m_vFlatQuads.empty());
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleKeepsOnlyCheckpointInBufferedAtlasWithTextDisabled)
{
	CheckProceduralTele(true);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleKeepsOnlyCheckpointInImmediateAtlasWithTextDisabled)
{
	CheckProceduralTele(false);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleUsesCustomFillAndBorderWithoutLegacyOutline)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTele(true, true));
	const int OldCustomColors = g_Config.m_QmEntityCustomColors;
	const int OldCustomOutline = g_Config.m_QmEntityCustomOutlineColors;
	const int OldLegacyOutline = g_Config.m_QmOutline;
	const unsigned OldTeleColor = g_Config.m_QmEntityTeleColor;
	const unsigned OldTeleExitColor = g_Config.m_QmEntityTeleExitColor;
	const unsigned OldBorderColor = g_Config.m_QmOutlineColorTele;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityOverlayTeleAlpha = 100;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityCustomColors = 1;
	g_Config.m_QmEntityCustomOutlineColors = 1;
	g_Config.m_QmOutline = 0;
	g_Config.m_QmEntityTeleColor = 0;
	g_Config.m_QmEntityTeleExitColor = 0x8000FF;
	g_Config.m_QmOutlineColorTele = 0;

	CRenderLayerParams Params{};
	Params.m_EntityOverlayVal = 100;
	m_pTeleLayer->Render(Params);
	g_Config.m_QmEntityCustomColors = OldCustomColors;
	g_Config.m_QmEntityCustomOutlineColors = OldCustomOutline;
	g_Config.m_QmOutline = OldLegacyOutline;
	g_Config.m_QmEntityTeleColor = OldTeleColor;
	g_Config.m_QmEntityTeleExitColor = OldTeleExitColor;
	g_Config.m_QmOutlineColorTele = OldBorderColor;

	ASSERT_FALSE(m_Graphics.m_vTeleRects.empty());
	EXPECT_EQ(m_Graphics.m_vTeleRects.front().m_FillColor, vec4(1, 1, 1, 1));
	ASSERT_FALSE(m_Graphics.m_vFreeformColors.empty());
	EXPECT_EQ(m_Graphics.m_vFreeformColors.front(), ColorRGBA(0, 0, 0, 1.0f));
	EXPECT_EQ(m_Graphics.m_vTeleRects.front().m_BorderColor.x, 0.0f);
	EXPECT_GT(m_Graphics.m_vTeleRects.front().m_Params.x, 0.0f);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleKeepsConcaveBorderJoinedWhenZoomedOut)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTele(true, false, true));
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityOverlayTeleAlpha = 100;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityRoundedCorners = 1;
	CRenderLayerParams Params{};
	Params.m_EntityOverlayVal = 100;
	m_pTeleLayer->Render(Params);
	const auto NearGeometry = m_Graphics.m_vTeleBorders.size();
	bool SawBorder = false;
	for(const auto &Color : m_Graphics.m_vFreeformColors)
	{
		if(Color.a < 1.0f)
			SawBorder = true;
		else
			EXPECT_FALSE(SawBorder);
	}
	EXPECT_TRUE(SawBorder);

	m_Graphics.m_ViewScale = 1024.0f;
	m_Graphics.m_vTeleBorders.clear();
	m_Graphics.m_vFreeformColors.clear();
	m_pTeleLayer->Render(Params);
	EXPECT_LT(m_Graphics.m_vTeleBorders.size(), NearGeometry);
	EXPECT_TRUE(std::any_of(m_Graphics.m_vTeleBorders.begin(), m_Graphics.m_vTeleBorders.end(), [](const auto &Quad) {
		const auto [MinX, MaxX] = std::minmax({Quad.m_X0, Quad.m_X1, Quad.m_X2, Quad.m_X3});
		const auto [MinY, MaxY] = std::minmax({Quad.m_Y0, Quad.m_Y1, Quad.m_Y2, Quad.m_Y3});
		return MinX == 31.0f && MaxX == 32.0f && MinY == 31.0f && MaxY == 32.0f;
	}));
}

TEST_F(MapEntityOverlayAlphaIntegration, AdjacentMatchingTeleEntrancesShareEdgesAndExitsStayCircular)
{
	ASSERT_NO_FATAL_FAILURE(PrepareTele(true, true));
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityOverlayTeleAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 1;
	g_Config.m_QmEntitySurfaceOutline = 1;
	CRenderLayerParams Params{};
	Params.m_EntityOverlayVal = 100;
	m_pTeleLayer->Render(Params);

	ASSERT_EQ(m_Graphics.m_vTeleRects.size(), 2u);
	ASSERT_FALSE(m_Graphics.m_vTeleBorders.empty());
	bool LeftFillTouchesJoin = false;
	bool RightFillTouchesJoin = false;
	bool DifferentNumberHasBorder = false;
	for(size_t Index = 0; Index < m_Graphics.m_vTeleBorders.size(); ++Index)
	{
		const auto &Border = m_Graphics.m_vTeleBorders[Index];
		const auto [MinX, MaxX] = std::minmax({Border.m_X0, Border.m_X1, Border.m_X2, Border.m_X3});
		const auto [MinY, MaxY] = std::minmax({Border.m_Y0, Border.m_Y1, Border.m_Y2, Border.m_Y3});
		if(m_Graphics.m_vFreeformColors[Index].a == 1.0f)
		{
			LeftFillTouchesJoin |= MinX < 32.0f && MaxX == 32.0f;
			RightFillTouchesJoin |= MinX == 32.0f && MaxX > 32.0f;
		}
		else if(MinY < 16.0f && MaxY > 16.0f)
		{
			EXPECT_FALSE(MinX <= 32.0f && MaxX >= 32.0f);
			DifferentNumberHasBorder |= MinX <= 64.0f && MaxX >= 64.0f;
		}
	}
	EXPECT_TRUE(LeftFillTouchesJoin);
	EXPECT_TRUE(RightFillTouchesJoin);
	EXPECT_TRUE(DifferentNumberHasBorder);
	for(const auto &Exit : m_Graphics.m_vTeleRects)
	{
		EXPECT_EQ(Exit.m_Rect.z, 24.0f);
		EXPECT_EQ(Exit.m_Rect.w, 24.0f);
		EXPECT_EQ(Exit.m_CornerRadii, vec4(12.0f, 12.0f, 12.0f, 12.0f));
		EXPECT_EQ(Exit.m_Params.x, 1.0f);
	}

	g_Config.m_QmEntitySurfaceOutlineWidth = 4;
	m_Graphics.m_vTeleRects.clear();
	m_pTeleLayer->Render(Params);
	ASSERT_EQ(m_Graphics.m_vTeleRects.size(), 2u);
	for(const auto &Exit : m_Graphics.m_vTeleRects)
		EXPECT_EQ(Exit.m_Params.x, 4.0f);

	m_Graphics.m_ViewScale = 32.0f;
	m_Graphics.m_vTeleRects.clear();
	m_Graphics.m_GeometryBatches = 0;
	m_pTeleLayer->Render(Params);
	EXPECT_TRUE(m_Graphics.m_vTeleRects.empty());
	EXPECT_EQ(m_Graphics.m_GeometryCircles, 2);
	EXPECT_EQ(m_Graphics.m_GeometryBatches, 2);
}

TEST_F(MapEntityOverlayAlphaIntegration, TeleEntranceAndWallMeetAtSquareCorners)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityOverlayTeleAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 1;
	g_Config.m_QmEntitySurfaceOutline = 0;
	ASSERT_NO_FATAL_FAILURE(PrepareTele(true, true, false, true));

	Draw(100);
	ASSERT_EQ(m_Graphics.m_vProceduralCorners.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vProceduralCorners.front(), QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT);

	CRenderLayerParams Params{};
	Params.m_EntityOverlayVal = 100;
	const auto TeleTouchesWallCorner = [&] {
		return std::ranges::any_of(m_Graphics.m_vTeleBorders, [](const auto &Quad) {
			return (Quad.m_X0 == 96.0f && Quad.m_Y0 == 0.0f) ||
			       (Quad.m_X1 == 96.0f && Quad.m_Y1 == 0.0f) ||
			       (Quad.m_X2 == 96.0f && Quad.m_Y2 == 0.0f) ||
			       (Quad.m_X3 == 96.0f && Quad.m_Y3 == 0.0f);
		});
	};
	m_pTeleLayer->Render(Params);
	EXPECT_TRUE(TeleTouchesWallCorner());

	g_Config.m_QmEntityWallAlpha = 0;
	m_Graphics.m_vTeleBorders.clear();
	m_pTeleLayer->Render(Params);
	EXPECT_FALSE(TeleTouchesWallCorner());

	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityOverlayTeleAlpha = 0;
	m_Graphics.m_vProceduralCorners.clear();
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vProceduralCorners.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vProceduralCorners.front(), 15u);
}

TEST_F(MapEntityOverlayAlphaIntegration, CategoryOpacityScalesWithGlobalOverlay)
{
	g_Config.m_QmEntityOverlayDeathAlpha = 100;
	g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	ASSERT_NO_FATAL_FAILURE(Prepare());

	const auto vColors = Draw(50);
	ASSERT_EQ(vColors.size(), 2u);
	EXPECT_FLOAT_EQ(vColors[0].a, 0.5f); // death
	EXPECT_FLOAT_EQ(vColors[1].a, 0.5f); // freeze
}

TEST_F(MapEntityOverlayAlphaIntegration, CategoryOpacityMultipliesOnTopOfGlobalOverlay)
{
	g_Config.m_QmEntityOverlayDeathAlpha = 100;
	g_Config.m_QmEntityOverlayFreezeAlpha = 60;
	ASSERT_NO_FATAL_FAILURE(Prepare());

	const auto vColors = Draw(50);
	ASSERT_EQ(vColors.size(), 2u);
	EXPECT_FLOAT_EQ(vColors[0].a, 0.5f); // death unchanged
	EXPECT_FLOAT_EQ(vColors[1].a, 0.3f); // 0.5 * 0.6
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralWallsReplaceBufferedTilesAndCanSwitchBack)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 0;
	ASSERT_NO_FATAL_FAILURE(Prepare(true));

	Draw(100);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 30u);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 0);

	g_Config.m_QmEntityRenderStyle = 1;
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 3u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 12u);
	EXPECT_EQ(m_Graphics.m_vDraws[1].m_NumIndices, 12u);
	EXPECT_EQ(m_Graphics.m_vDraws[2].m_NumIndices, 6u);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 0);

	g_Config.m_QmEntityRenderStyle = 0;
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 30u);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 0);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralWallRunsMergeWithoutCrossingMaterialBoundaries)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(true, true));

	Draw(100);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 4);
	EXPECT_FLOAT_EQ(m_Graphics.m_MaxProceduralQuadWidth, 64.0f);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralWallGradientStaysFixedWhenTheCameraMoves)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 0;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityCustomOutlineColors = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(true, true));

	m_Graphics.m_CaptureGradient = true;
	const int OldUnified = g_Config.m_QmEntityUnifiedOutlineColor;
	const int OldEffect = g_Config.m_QmEntityEffectWallSolid;
	const int OldExtend = g_Config.m_QmEntityMapEdgeExtend;
	const int OldAlpha = g_Config.m_QmOutlineAlpha;
	const int OldWallAlpha = g_Config.m_QmOutlineSolidAlpha;
	const int OldCount = g_Config.m_QmOutlineColorCountSolid;
	const unsigned OldFirst = g_Config.m_QmOutlineColorSolid;
	const unsigned OldSecond = g_Config.m_QmOutlineColorSolid2;
	g_Config.m_QmEntityUnifiedOutlineColor = 0;
	g_Config.m_QmEntityEffectWallSolid = 0;
	g_Config.m_QmEntityMapEdgeExtend = 0;
	g_Config.m_QmOutlineAlpha = 100;
	g_Config.m_QmOutlineSolidAlpha = 100;
	g_Config.m_QmOutlineColorCountSolid = 2;
	g_Config.m_QmOutlineColorSolid = 0x00ff80;
	g_Config.m_QmOutlineColorSolid2 = 0x80ff80;

	Draw(100);
	const auto FullView = std::move(m_Graphics.m_GradientColorsByX);
	m_Graphics.m_GradientColorsByX.clear();
	m_Graphics.m_ViewX = 68.0f;
	Draw(100);

	g_Config.m_QmEntityUnifiedOutlineColor = OldUnified;
	g_Config.m_QmEntityEffectWallSolid = OldEffect;
	g_Config.m_QmEntityMapEdgeExtend = OldExtend;
	g_Config.m_QmOutlineAlpha = OldAlpha;
	g_Config.m_QmOutlineSolidAlpha = OldWallAlpha;
	g_Config.m_QmOutlineColorCountSolid = OldCount;
	g_Config.m_QmOutlineColorSolid = OldFirst;
	g_Config.m_QmOutlineColorSolid2 = OldSecond;

	ASSERT_TRUE(FullView.contains(0.0f));
	ASSERT_TRUE(FullView.contains(72.0f));
	ASSERT_TRUE(m_Graphics.m_GradientColorsByX.contains(72.0f));
	const auto &Reference = FullView.find(72.0f)->second;
	EXPECT_NE(FullView.find(0.0f)->second, Reference);
	const auto [First, Last] = m_Graphics.m_GradientColorsByX.equal_range(72.0f);
	for(auto It = First; It != Last; ++It)
		EXPECT_EQ(It->second, Reference);
	const auto [SeamStart, SeamEnd] = FullView.equal_range(32.0f);
	ASSERT_NE(SeamStart, SeamEnd);
	for(auto It = SeamStart; It != SeamEnd; ++It)
		EXPECT_EQ(It->second, SeamStart->second);
}

TEST_F(MapEntityOverlayAlphaIntegration, DistantProceduralWallsReuseBufferedPaletteAndRestoreNearGeometry)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 50;
	g_Config.m_QmEntityRoundedCorners = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(true, true));

	m_Graphics.m_ViewScale = 1024.0f;
	const auto vFarColors = Draw(80);
	ASSERT_EQ(vFarColors.size(), 2u);
	EXPECT_FLOAT_EQ(vFarColors[0].a, 0.4f);
	EXPECT_FLOAT_EQ(vFarColors[1].a, 0.4f);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 0);

	m_Graphics.m_ViewScale = 1.0f;
	Draw(80);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 4);
}

TEST_F(MapEntityOverlayAlphaIntegration, GoresFreezeKeepsItsColorAcrossZoomAndResetsWithoutReloading)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityCustomColors = 0;
	g_Config.m_QmEntityOverlayFreezeAlpha = 60;
	g_Config.m_QmEntitySurfaceOutline = 0;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, false, false, TILE_FREEZE));

	for(int Style : {QM_ENTITY_STYLE_SOLID, QM_ENTITY_STYLE_ENAMEL})
	{
		g_Config.m_QmEntityRenderStyle = Style;
		const auto *pPalette = QmGoresEntityPalette(Style);
		m_Graphics.m_ViewScale = 1.0f;
		Draw(80);
		ASSERT_GT(m_Graphics.m_ProceduralQuads, 0);
		const ColorRGBA Normal = m_Graphics.m_BatchFreeze;
		EXPECT_FLOAT_EQ(Normal.a, 0.22f * 0.8f * 0.6f);

		Draw(80, false, pPalette);
		const ColorRGBA Gores = m_Graphics.m_BatchFreeze;
		EXPECT_GT(Gores.a, 0.43f);
		EXPECT_LE(Gores.a, 0.48f + 0.0001f);
		EXPECT_LT(std::max({Gores.r, Gores.g, Gores.b}), 0.2f);
		m_Graphics.m_ViewScale = 1024.0f;
		const auto vFar = Draw(80, false, pPalette);
		ASSERT_EQ(vFar.size(), 1u);
		EXPECT_EQ(vFar.front(), Gores);
		EXPECT_EQ(m_Graphics.m_ProceduralQuads, 0);

		m_Graphics.m_ViewScale = 1.0f;
		Draw(80);
		EXPECT_EQ(m_Graphics.m_BatchFreeze, Normal);
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, GoresWallsOnlyStrokeTheOutsideOfConnectedRuns)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityCustomOutlineColors = 0;
	g_Config.m_QmEntityMapEdgeExtend = 0;
	g_Config.m_QmEntityRoundedCorners = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(true, true));
	m_Graphics.m_TileBuffering = false;

	for(int Style : {QM_ENTITY_STYLE_SOLID, QM_ENTITY_STYLE_ENAMEL})
	{
		g_Config.m_QmEntityRenderStyle = Style;
		m_Graphics.m_vProceduralCorners.clear();
		m_Graphics.m_vTeleBorders.clear();
		Draw(100, false, QmGoresEntityPalette(Style));
		ASSERT_FALSE(m_Graphics.m_vProceduralCorners.empty());
		const bool Rounded = std::any_of(m_Graphics.m_vProceduralCorners.begin(), m_Graphics.m_vProceduralCorners.end(), [](unsigned Corners) { return Corners != 0; });
		EXPECT_EQ(Rounded, Style == QM_ENTITY_STYLE_ENAMEL);
		// 左三格可钩，右三格禁钩。长竖边只能出现在整排的两端。
		int Sides = 0;
		for(const auto &Quad : m_Graphics.m_vTeleBorders)
		{
			const auto [Top, Bottom] = std::minmax({Quad.m_Y0, Quad.m_Y1, Quad.m_Y2, Quad.m_Y3});
			if(Bottom - Top < 16.0f)
				continue;
			++Sides;
			EXPECT_TRUE(Quad.m_X0 <= 1.0f || Quad.m_X0 >= 191.0f);
		}
		EXPECT_EQ(Sides, 2);
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, GoresRespectsCustomWallAndWaterFillsInImmediateMode)
{
	m_Graphics.m_TileBuffering = false;
	g_Config.m_QmEntityCustomColors = 1;
	g_Config.m_QmEntityRoundedCorners = 0;
	g_Config.m_QmEntitySurfaceOutline = 0;
	g_Config.m_QmEntityWallAlpha = 50;
	g_Config.m_QmEntityOverlayFreezeAlpha = 40;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, true));
	for(int Style : {QM_ENTITY_STYLE_SOLID, QM_ENTITY_STYLE_ENAMEL})
	{
		g_Config.m_QmEntityRenderStyle = Style;
		m_Graphics.m_vFreeformColors.clear();
		Draw(70);
		const auto vCustom = m_Graphics.m_vFreeformColors;
		ASSERT_EQ(vCustom.size(), 2u);
		EXPECT_FLOAT_EQ(vCustom[0].a, 0.35f);
		EXPECT_FLOAT_EQ(vCustom[1].a, 0.22f * 0.7f * 0.4f);
		m_Graphics.m_vFreeformColors.clear();
		Draw(70, false, QmGoresEntityPalette(Style));
		EXPECT_EQ(m_Graphics.m_vFreeformColors, vCustom);
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, GoresPreviewRestoresTheWallEdgeWhenWaterIsHidden)
{
	g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_SOLID;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityCustomOutlineColors = 0;
	g_Config.m_QmEntityWallAlpha = 100;
	CRenderLayerParams Params{};
	Params.m_pGoresPalette = QmGoresEntityPalette(QM_ENTITY_STYLE_SOLID);
	Params.m_EntityOverlayVal = 100;
	CQmEntitySurfacePreview Preview;
	const int aGrid[] = {QM_ENTITY_GRID_WALL_SOLID, CQmEntityOverlayBuildPlan::FREEZE + 1};
	const auto HasRightWallEdge = [&](int WaterAlpha) {
		g_Config.m_QmEntityOverlayFreezeAlpha = WaterAlpha;
		m_Graphics.m_vTeleBorders.clear();
		Preview.Draw(&m_Graphics, Params, vec2(0, 0), 32.0f, 2, aGrid);
		return std::any_of(m_Graphics.m_vTeleBorders.begin(), m_Graphics.m_vTeleBorders.end(), [](const auto &Quad) {
			return Quad.m_X0 == 31.0f && Quad.m_X1 == 32.0f && Quad.m_Y2 - Quad.m_Y0 > 16.0f;
		});
	};
	EXPECT_FALSE(HasRightWallEdge(100));
	EXPECT_TRUE(HasRightWallEdge(0));
	EXPECT_FALSE(HasRightWallEdge(50));
}

TEST_F(MapEntityOverlayAlphaIntegration, GoresEnamelShadesContinuousRimsButKeepsCustomOutlinesFlat)
{
	g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_ENAMEL;
	g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityRoundedCorners = 1;
	g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	g_Config.m_QmEntityUnifiedOutlineColor = 1;
	CRenderLayerParams Params{};
	Params.m_pGoresPalette = QmGoresEntityPalette(QM_ENTITY_STYLE_ENAMEL);
	Params.m_EntityOverlayVal = 100;
	CQmEntitySurfacePreview Preview;
	constexpr int Water = CQmEntityOverlayBuildPlan::FREEZE + 1;
	const int aGrid[] = {Water, Water, Water, Water};
	m_Graphics.m_CaptureGradient = true;
	for(int Custom : {0, 1})
	{
		g_Config.m_QmEntityCustomOutlineColors = Custom;
		m_Graphics.m_vTeleBorders.clear();
		m_Graphics.m_vFreeformColors.clear();
		m_Graphics.m_GradientColorsByX.clear();
		Preview.Draw(&m_Graphics, Params, vec2(0, 0), 32.0f, 4, aGrid);
		std::vector<ColorRGBA> vTop, vBottom;
		for(size_t Index = 0; Index < m_Graphics.m_vTeleBorders.size(); ++Index)
		{
			const auto &Quad = m_Graphics.m_vTeleBorders[Index];
			// 避开两端圆角，只取中间两块的水平描边。
			if(Quad.m_X0 < 32.0f || Quad.m_X1 > 96.0f || Quad.m_X1 - Quad.m_X0 != 32.0f || Quad.m_Y2 - Quad.m_Y0 != 1.0f)
				continue;
			(Quad.m_Y0 == 0.0f ? vTop : vBottom).push_back(m_Graphics.m_vFreeformColors[Index]);
		}
		ASSERT_EQ(vTop.size(), 2u);
		ASSERT_EQ(vBottom.size(), 2u);
		EXPECT_EQ(vTop[0], vTop[1]);
		EXPECT_EQ(vBottom[0], vBottom[1]);
		if(Custom)
		{
			EXPECT_EQ(vTop[0], vBottom[0]);
			EXPECT_EQ(vTop[0].WithAlpha(1.0f), color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityOutlineColor)));
			EXPECT_TRUE(m_Graphics.m_GradientColorsByX.empty());
		}
		else
		{
			EXPECT_GT(vTop[0].b, vBottom[0].b);
			// 圆弧与水平边连接处的顶点应当取到相同颜色。
			const auto &Arc = m_Graphics.m_GradientColorsByX;
			for(const ColorRGBA Edge : {vTop[0], vBottom[0]})
				EXPECT_TRUE(std::any_of(Arc.begin(), Arc.end(), [&](const auto &Vertex) { return Vertex.second == Edge; }));
		}
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, AdjacentFinishTilesUseOneContinuousProceduralQuad)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, false, false, TILE_FINISH));

	Draw(100);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 1);
	EXPECT_FLOAT_EQ(m_Graphics.m_MaxProceduralQuadWidth, 64.0f);
	EXPECT_FLOAT_EQ(m_Graphics.m_EnamelBatchStyle, 0.0f);

	g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_ENAMEL;
	Draw(100);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 1);
	EXPECT_FLOAT_EQ(m_Graphics.m_EnamelBatchStyle, 1.0f);

	g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_SOLID;
	Draw(100);
	EXPECT_EQ(m_Graphics.m_ProceduralQuads, 1);
	EXPECT_FLOAT_EQ(m_Graphics.m_EnamelBatchStyle, 0.0f);
}

TEST_F(MapEntityOverlayAlphaIntegration, StartMosaicCoversAllSubcellsInBothOrientations)
{
	g_Config.m_QmEntityRenderStyle = 1;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, false, false, TILE_START));

	Draw(100);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	ASSERT_EQ(m_Graphics.m_vTeleBorders.size(), 8u);
	for(const auto &Cell : m_Graphics.m_vTeleBorders)
	{
		const auto [MinX, MaxX] = std::minmax({Cell.m_X0, Cell.m_X1, Cell.m_X2, Cell.m_X3});
		const auto [MinY, MaxY] = std::minmax({Cell.m_Y0, Cell.m_Y1, Cell.m_Y2, Cell.m_Y3});
		EXPECT_FLOAT_EQ(MaxX - MinX, 16.0f);
		EXPECT_FLOAT_EQ(MaxY - MinY, 16.0f);
	}

	for(const float TileLeft : {0.0f, 32.0f})
	{
		std::array<bool, 4> aCells{};
		for(const auto &Cell : m_Graphics.m_vTeleBorders)
		{
			const auto [MinX, MaxX] = std::minmax({Cell.m_X0, Cell.m_X1, Cell.m_X2, Cell.m_X3});
			const auto [MinY, MaxY] = std::minmax({Cell.m_Y0, Cell.m_Y1, Cell.m_Y2, Cell.m_Y3});
			if(MinX < TileLeft || MaxX > TileLeft + 32.0f)
				continue;
			ASSERT_GE(MinY, 0.0f);
			ASSERT_LE(MaxY, 32.0f);
			const size_t CellX = static_cast<size_t>((MinX - TileLeft) / 16.0f);
			const size_t CellY = static_cast<size_t>(MinY / 16.0f);
			ASSERT_LT(CellX, 2u);
			ASSERT_LT(CellY, 2u);
			aCells[CellX + 2 * CellY] = true;
		}
		EXPECT_TRUE(std::all_of(aCells.begin(), aCells.end(), [](bool Present) { return Present; }));
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, SpawnMarkersReplaceAtlasAndSwitchBackToSkin)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, true));
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 12u);
	EXPECT_EQ(m_Graphics.m_SpawnPixels, 0);

	g_Config.m_QmEntityRenderStyle = 1;
	Draw(100);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_vTeleBorders.size(), 10u);

	g_Config.m_QmEntityRenderStyle = QM_ENTITY_STYLE_ENAMEL;
	Draw(100);
	EXPECT_TRUE(m_Graphics.m_vDraws.empty());
	EXPECT_EQ(m_Graphics.m_GeometryCircles, 4);

	g_Config.m_QmEntityRenderStyle = 0;
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vDraws.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vDraws.front().m_NumIndices, 12u);
	EXPECT_EQ(m_Graphics.m_GeometryCircles, 4);
}

TEST_F(MapEntityOverlayAlphaIntegration, WallAndFreezeKeepOnlyTheOutsideEdges)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 0;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, true));
	m_Graphics.m_TileBuffering = false;

	Draw(100);
	ASSERT_EQ(m_Graphics.m_vProceduralEdges.size(), 2u);
	EXPECT_EQ(m_Graphics.m_vProceduralEdges[0], QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM);
	EXPECT_EQ(m_Graphics.m_vProceduralEdges[1], QM_ENTITY_NEIGHBOR_RIGHT | QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM);
}

TEST_F(MapEntityOverlayAlphaIntegration, CrossLayerWaterFilletMeetsWallAtTheConfiguredWidth)
{
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "water-wall.map"));
	CMapItemVersion Version{1};
	Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);
	CMapItemGroup Group{};
	Group.m_Version = 3;
	Group.m_NumLayers = 2;
	Group.m_ParallaxX = Group.m_ParallaxY = 100;
	Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
	const CTile aGame[] = {{}, {}, {TILE_SOLID}, {TILE_SOLID}};
	const CTile aFront[] = {{}, {TILE_FREEZE}, {}, {}};
	CMapItemLayerTilemap Layer{};
	Layer.m_Layer.m_Type = LAYERTYPE_TILES;
	Layer.m_Version = 3;
	Layer.m_Width = Layer.m_Height = 2;
	Layer.m_Image = Layer.m_ColorEnv = -1;
	Layer.m_Color = CColor(255, 255, 255, 255);
	Layer.m_Flags = TILESLAYERFLAG_GAME;
	Layer.m_Data = Writer.AddData(sizeof(aGame), aGame);
	Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Layer), &Layer);
	Layer.m_Flags = TILESLAYERFLAG_FRONT;
	Layer.m_Front = Writer.AddData(sizeof(aFront), aFront);
	Writer.AddItem(MAPITEMTYPE_LAYER, 1, sizeof(Layer), &Layer);
	ASSERT_TRUE(Writer.Finish());
	ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "water-wall.map", IStorage::TYPE_SAVE));
	CLayers Layers;
	Layers.Init(&m_Map, false, false);
	m_RenderMap.Init(&m_Graphics, nullptr);
	CMapRenderer Renderer;
	Renderer.OnInit(&m_Graphics, nullptr, &m_RenderMap);
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = g_Config.m_QmEntitySurfaceOutline = 1;
	g_Config.m_QmEntityCustomOutlineColors = 0;
	Renderer.Load(ERenderType::RENDERTYPE_FOREGROUND, &Layers, &m_Images, &m_EnvEval, std::nullopt);
	CRenderLayerParams Params{};
	Params.m_RenderType = ERenderType::RENDERTYPE_FOREGROUND;
	Params.m_EntityOverlayVal = 100;
	Params.m_Zoom = 1.0f;

	for(bool Gpu : {false, true})
	{
		m_Graphics.m_ProceduralBatch = Gpu;
		for(int Width : {1, 4})
		{
			SCOPED_TRACE(::testing::Message() << "Gpu=" << Gpu << " width=" << Width);
			g_Config.m_QmEntitySurfaceOutlineWidth = Width;
			m_Graphics.m_vSurfaceCommands.clear();
			m_Graphics.m_vTeleBorders.clear();
			Renderer.Render(Params);
			const auto FirstOutline = std::ranges::find(m_Graphics.m_vSurfaceCommands, 'B');
			EXPECT_NE(FirstOutline, m_Graphics.m_vSurfaceCommands.end());
			EXPECT_EQ(std::find(FirstOutline, m_Graphics.m_vSurfaceCommands.end(), 'F'), m_Graphics.m_vSurfaceCommands.end());
			const auto HasEdge = [&](vec2 From, vec2 To) {
				return std::count_if(m_Graphics.m_vTeleBorders.begin(), m_Graphics.m_vTeleBorders.end(), [&](const auto &Quad) {
					const vec2 aPoints[] = {{Quad.m_X0, Quad.m_Y0}, {Quad.m_X1, Quad.m_Y1}, {Quad.m_X2, Quad.m_Y2}, {Quad.m_X3, Quad.m_Y3}};
					return std::ranges::find(aPoints, From) != std::end(aPoints) && std::ranges::find(aPoints, To) != std::end(aPoints);
				});
			};
			EXPECT_EQ(HasEdge({26.0f, 32.0f}, {26.0f, 32.0f + Width}), 2);
			EXPECT_EQ(HasEdge({32.0f, 26.0f}, {32.0f + Width, 26.0f}), 2);
		}
	}
}

TEST_F(MapEntityOverlayAlphaIntegration, HidingFrontFreezeRestoresTheAdjacentGameWallEdge)
{
	m_Graphics.m_ProceduralBatch = true;
	g_Config.m_QmEntityRenderStyle = 1;
	g_Config.m_QmEntityWallAlpha = 100;
	g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	g_Config.m_QmEntityRoundedCorners = 0;
	ASSERT_NO_FATAL_FAILURE(Prepare(false, false, false, true, true));
	m_Graphics.m_TileBuffering = false;

	Draw(100);
	ASSERT_EQ(m_Graphics.m_vProceduralEdges.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vProceduralEdges.front(), QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM);

	m_Graphics.m_vProceduralEdges.clear();
	g_Config.m_QmEntityOverlayFreezeAlpha = 0;
	Draw(100);
	ASSERT_EQ(m_Graphics.m_vProceduralEdges.size(), 1u);
	EXPECT_EQ(m_Graphics.m_vProceduralEdges.front(), QM_ENTITY_INTERIOR_NEIGHBORS);
}

TEST_F(MapEntityOverlayAlphaIntegration, ImmediateAtlasCombinesMatchingCategoriesAndHonorsLiveOpacityChanges)
{
	m_Graphics.m_TileBuffering = false;
	ASSERT_NO_FATAL_FAILURE(Prepare());
	g_Config.m_QmEntityOverlayDeathAlpha = 100;
	g_Config.m_QmEntityOverlayFreezeAlpha = 100;
	g_Config.m_QmEntityOverlayUnfreezeAlpha = 100;
	g_Config.m_QmEntityOverlayDeepFreezeAlpha = 100;
	g_Config.m_QmEntityOverlayDeepUnfreezeAlpha = 100;
	Draw(50);
	EXPECT_EQ(m_Graphics.m_AtlasPasses, 4);
	EXPECT_EQ(m_Graphics.m_vAtlasTiles, (std::vector<std::pair<int, float>>{{TILE_FREEZE, 0.5f}, {TILE_DEATH, 0.5f}}));

	g_Config.m_QmEntityOverlayFreezeAlpha = 25;
	m_Graphics.m_vAtlasTiles.clear();
	Draw(50);
	EXPECT_EQ(m_Graphics.m_vAtlasTiles, (std::vector<std::pair<int, float>>{{TILE_DEATH, 0.5f}, {TILE_FREEZE, 0.125f}}));
}
