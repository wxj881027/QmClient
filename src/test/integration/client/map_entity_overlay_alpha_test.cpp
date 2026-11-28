#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map/render_layer.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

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
		};
		std::vector<SDraw> m_vDraws;
		bool m_TileBuffering = true;
		int m_LegacyTeleQuads = 0;
		std::vector<SRoundedRectSdfParams> m_vTeleRects;

		CTextureHandle MakeTexture() { return CreateTextureHandle(m_NextId++); }
		bool IsTileBufferingEnabled() override { return m_TileBuffering; }
		bool HasRoundedRectSdf() override { return true; }
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Rect) override { m_vTeleRects.push_back(Rect); }
		bool IsQuadBufferingEnabled() override { return true; }
		bool HasTextureArraysSupport() const override { return true; }
		void BlendNormal() override {}
		void WrapClamp() override {}
		void WrapNormal() override {}
		void TextureSet(CTextureHandle) override {}
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = *pY0 = 0.0f;
			*pX1 = 192.0f;
			*pY1 = 32.0f;
		}

		int CreateBufferContainer(SBufferContainerInfo *pInfo) override
		{
			const int Container = CIconBenchmarkGraphics::CreateBufferContainer(pInfo);
			m_AttributeCounts.emplace(Container, pInfo->m_vAttributes.size());
			return Container;
		}
		void RenderTileLayer(int, const ColorRGBA &Color, char **, unsigned int *pDrawCounts, size_t NumOffsets) override
		{
			for(size_t i = 0; i < NumOffsets; ++i)
			{
				if(pDrawCounts[i] > 0)
				{
					m_vDraws.push_back({Color});
					return;
				}
			}
		}
		void QuadsBegin() override {}
		void QuadsEnd() override {}
		void QuadsTex3DBegin() override {}
		void QuadsTex3DEnd() override {}
		void QuadsTex3DDrawTL(const CQuadItem *, int Count) override { m_LegacyTeleQuads += Count; }
		void TrianglesBegin() override {}
		void TrianglesEnd() override {}
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int) override {}
		void SetColorVertex(const CColorVertex *, size_t) override {}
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
		ColorRGBA GetEntityDominantColor(CQmEntityOverlayBuildPlan::ECategory) const override { return ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f); }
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

		void SetUp() override
		{
			m_OldFreezeAlpha = g_Config.m_QmEntityOverlayFreezeAlpha;
			m_OldDeathAlpha = g_Config.m_QmEntityOverlayDeathAlpha;
			m_OldUnfreezeAlpha = g_Config.m_QmEntityOverlayUnfreezeAlpha;
			m_OldDeepFreezeAlpha = g_Config.m_QmEntityOverlayDeepFreezeAlpha;
			m_OldDeepUnfreezeAlpha = g_Config.m_QmEntityOverlayDeepUnfreezeAlpha;
			m_OldRenderStyle = g_Config.m_QmEntityRenderStyle;
			g_Config.m_QmEntityRenderStyle = 0;

			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "entity-overlay-alpha.map"));
			CTile aTiles[2] = {};
			aTiles[0].m_Index = TILE_FREEZE;
			aTiles[1].m_Index = TILE_DEATH;
			const int DataIndex = Writer.AddData(sizeof(aTiles), aTiles);
			ASSERT_GE(DataIndex, 0);
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "entity-overlay-alpha.map", IStorage::TYPE_SAVE));

			m_Item.m_Width = 2;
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
		}

		void Prepare()
		{
			m_pLayer = std::make_unique<CRenderLayerEntityGame>(0, 0, TILESLAYERFLAG_GAME, &m_Item);
			m_pLayer->OnInit(&m_Graphics, nullptr, &m_RenderMap, m_pEnvelopes, &m_Map, &m_Images, true);
			ASSERT_TRUE(m_pLayer->IsValid());
			m_pLayer->Prepare().Finish();
		}

		void PrepareTele(bool Buffering)
		{
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "tele-overlay.map"));
			const CTeleTile aTiles[] = {{7, TILE_TELEIN}, {7, TILE_TELECHECK}, {0, TILE_TELECHECKIN}, {0, 0}};
			const int DataIndex = Writer.AddData(sizeof(aTiles), aTiles);
			ASSERT_GE(DataIndex, 0);
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_Map.GetReader()->Open(m_pStorage.get(), "tele-overlay.map", IStorage::TYPE_SAVE));
			m_Item.m_Width = std::size(aTiles);
			m_Item.m_Height = 1;
			m_Item.m_Tele = DataIndex;
			m_Item.m_Flags = TILESLAYERFLAG_TELE;
			m_pEnvelopes = std::make_shared<CEnvelopeManager>(&m_EnvEval, &m_Map);
			m_RenderMap.Init(&m_Graphics, nullptr);
			m_Graphics.m_TileBuffering = Buffering;
			m_pTeleLayer = std::make_unique<CRenderLayerEntityTele>(0, 0, TILESLAYERFLAG_TELE, &m_Item);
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
			CRenderLayerParams Params{};
			Params.m_EntityOverlayVal = 80;
			m_pTeleLayer->Render(Params);
			ASSERT_EQ(m_Graphics.m_vTeleRects.size(), 3u);
			EXPECT_EQ(m_Images.m_EntityTextureRequests, 0);
			EXPECT_TRUE(m_Graphics.m_vDraws.empty());
			EXPECT_EQ(m_Graphics.m_LegacyTeleQuads, 0);
			EXPECT_FLOAT_EQ(m_Graphics.m_vTeleRects[0].m_FillColor.a * 2, m_Graphics.m_vTeleRects[1].m_FillColor.a);
			EXPECT_FLOAT_EQ(m_Graphics.m_vTeleRects[1].m_FillColor.a, m_Graphics.m_vTeleRects[2].m_FillColor.a);

			g_Config.m_QmEntityOverlayTeleCheckpointAlpha = 0;
			m_Graphics.m_vTeleRects.clear();
			m_pTeleLayer->Render(Params);
			ASSERT_EQ(m_Graphics.m_vTeleRects.size(), 1u);
			EXPECT_EQ(m_Graphics.m_vTeleRects.front().m_Rect.x, 0.0f);

			g_Config.m_QmEntityRenderStyle = 0;
			m_Graphics.m_vTeleRects.clear();
			m_pTeleLayer->Render(Params);
			EXPECT_TRUE(m_Graphics.m_vTeleRects.empty());
			EXPECT_EQ(m_Images.m_EntityTextureRequests, 1);
		}

		std::vector<ColorRGBA> Draw(int OverlayPercent)
		{
			m_Graphics.m_vDraws.clear();
			CRenderLayerParams Params{};
			Params.m_RenderType = RENDERTYPE_FOREGROUND;
			Params.m_EntityOverlayVal = OverlayPercent;
			Params.m_RenderText = false;
			Params.m_RenderTileBorder = false;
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

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleBypassesBufferedEntityAtlasWithTextDisabled)
{
	CheckProceduralTele(true);
}

TEST_F(MapEntityOverlayAlphaIntegration, ProceduralTeleBypassesImmediateEntityAtlasWithTextDisabled)
{
	CheckProceduralTele(false);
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
