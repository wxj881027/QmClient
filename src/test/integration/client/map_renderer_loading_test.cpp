#include <engine/shared/datafile.h>
#include <engine/shared/map.h>

#include <game/gamecore.h>
#include <game/map/map_renderer.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

#include <array>
#include <iterator>
#include <vector>

TEST(MapRendererLoadingIntegration, ExpiredDeadlineYieldsAfterSkippingEmptyGroup)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "empty-group.map"));

	CMapItemVersion Version{};
	Version.m_Version = 1;
	Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);

	constexpr int Size = 2;
	CTile aTiles[Size * Size]{};
	aTiles[0].m_Index = TILE_SOLID;
	CMapItemLayerTilemap Game{};
	Game.m_Layer.m_Type = LAYERTYPE_TILES;
	Game.m_Version = 3;
	Game.m_Width = Game.m_Height = Size;
	Game.m_Flags = TILESLAYERFLAG_GAME;
	Game.m_Color = CColor(255, 255, 255, 255);
	Game.m_Image = Game.m_ColorEnv = -1;
	Game.m_Tele = Game.m_Speedup = Game.m_Front = Game.m_Switch = Game.m_Tune = -1;
	Game.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
	StrToInts(Game.m_aName, std::size(Game.m_aName), "Game");
	Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Game), &Game);

	CMapItemGroup Group{};
	Group.m_Version = 3;
	StrToInts(Group.m_aName, std::size(Group.m_aName), "Empty");
	Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
	Group.m_NumLayers = 1;
	StrToInts(Group.m_aName, std::size(Group.m_aName), "Game");
	Writer.AddItem(MAPITEMTYPE_GROUP, 1, sizeof(Group), &Group);
	ASSERT_TRUE(Writer.Finish());

	CMap Map(pStorage.get());
	ASSERT_TRUE(Map.Load("empty-group.map", IStorage::TYPE_SAVE));
	CLayers Layers;
	Layers.Init(&Map, true);

	// 背景在游戏层前结束，此例无需图形或贴图资源。
	CMapRenderer Renderer;
	Renderer.BeginLoad(RENDERTYPE_BACKGROUND, &Layers, nullptr, nullptr);
	Renderer.LoadStep(1, CMapLoadTask::TClock::time_point::min());
	EXPECT_FALSE(Renderer.IsLoadFinished());

	Renderer.LoadStep(1);
	EXPECT_TRUE(Renderer.IsLoadFinished());
}

namespace
{
	class CMapPassGraphics : public CIconBenchmarkGraphics
	{
		std::array<float, 4> m_aScreen = {0, 0, 1920, 1080};
		int m_Index = -1;

	public:
		std::vector<int> m_vOrder;
		int m_Projections = 0;
		bool IsTileBufferingEnabled() override { return false; }
		bool HasTextureArraysSupport() const override { return true; }
		void BlendNone() override {}
		void BlendNormal() override {}
		void ClipDisable() override {}
		void MapScreen(float X0, float Y0, float X1, float Y1) override
		{
			++m_Projections;
			m_aScreen = {X0, Y0, X1, Y1};
		}
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_aScreen[0];
			*pY0 = m_aScreen[1];
			*pX1 = m_aScreen[2];
			*pY1 = m_aScreen[3];
		}
		void QuadsTex3DBegin() override {}
		void QuadsTex3DEnd() override {}
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int Index) override { m_Index = Index; }
		void QuadsTex3DDrawTL(const CQuadItem *, int Num) override
		{
			for(int i = 0; i < Num; ++i)
				m_vOrder.push_back(m_Index);
		}
	};

	// 视差组、游戏组和前景组。游戏组在游戏层的前后各有一个设计层。
	void WritePassLayers(CDataFileWriter &Writer)
	{
		CMapItemVersion Version{};
		Version.m_Version = 1;
		Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);
		const std::array<unsigned char, 5> aIndices = {17, 18, TILE_SOLID, 19, 20};
		for(int i = 0; i < static_cast<int>(aIndices.size()); ++i)
		{
			CTile aTiles[4]{};
			aTiles[0].m_Index = aIndices[i];
			CMapItemLayerTilemap Tilemap{};
			Tilemap.m_Layer.m_Type = LAYERTYPE_TILES;
			Tilemap.m_Version = 3;
			Tilemap.m_Width = Tilemap.m_Height = 2;
			Tilemap.m_Flags = i == 2 ? TILESLAYERFLAG_GAME : 0;
			Tilemap.m_Color = CColor(255, 255, 255, 255);
			Tilemap.m_Image = Tilemap.m_ColorEnv = -1;
			Tilemap.m_Tele = Tilemap.m_Speedup = Tilemap.m_Front = Tilemap.m_Switch = Tilemap.m_Tune = -1;
			Tilemap.m_Data = Writer.AddData(sizeof(aTiles), aTiles);
			StrToInts(Tilemap.m_aName, std::size(Tilemap.m_aName), i == 2 ? "Game" : "Design");
			Writer.AddItem(MAPITEMTYPE_LAYER, i, sizeof(Tilemap), &Tilemap);
		}
		CMapItemGroup Group{};
		Group.m_Version = 3;
		for(int i = 0; i < 3; ++i)
		{
			Group.m_ParallaxX = Group.m_ParallaxY = i == 0 ? 50 : 100;
			Group.m_NumLayers = i == 1 ? 3 : 1;
			StrToInts(Group.m_aName, std::size(Group.m_aName), i == 1 ? "Game" : "Design");
			Writer.AddItem(MAPITEMTYPE_GROUP, i, sizeof(Group), &Group);
			Group.m_StartLayer += Group.m_NumLayers;
		}
	}
}

TEST(MapRendererLoadingIntegration, ReusedDesignPreservesGameSplitWorldInsertionAndCameraChanges)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "render-passes.map"));
	WritePassLayers(Writer);
	ASSERT_TRUE(Writer.Finish());
	CMap Map(pStorage.get());
	ASSERT_TRUE(Map.Load("render-passes.map", IStorage::TYPE_SAVE));
	CLayers Layers;
	Layers.Init(&Map, false);
	CMapPassGraphics Graphics;
	CRenderMap RenderMap;
	RenderMap.Init(&Graphics, nullptr);
	CMapRenderer Renderer;
	Renderer.OnInit(&Graphics, nullptr, &RenderMap);
	Renderer.Load(RENDERTYPE_FULL_DESIGN, &Layers, nullptr, nullptr, std::nullopt, false);

	// -1 记录世界图块前的插入回调，在当前通道不包含首块时由渲染器收尾调用。
	CRenderLayerParams Params{};
	Params.m_Center = vec2(0, 0);
	Params.m_Zoom = 1.0f;
	auto Draw = [&](ERenderType Pass) {
		Graphics.m_vOrder.clear();
		Params.m_RenderType = Pass;
		Renderer.Render(Params, [&] { Graphics.m_vOrder.push_back(-1); });
		return Graphics.m_vOrder;
	};
	EXPECT_EQ(Draw(RENDERTYPE_FULL_DESIGN), (std::vector<int>{17, -1, 18, 19, 20}));
	EXPECT_EQ(Draw(RENDERTYPE_BACKGROUND), (std::vector<int>{17, -1, 18}));
	EXPECT_EQ(Draw(RENDERTYPE_FOREGROUND), (std::vector<int>{19, 20, -1}));
	Params.m_Center = vec2(100000, 100000);
	EXPECT_EQ(Draw(RENDERTYPE_FULL_DESIGN), (std::vector<int>{-1}));
	Params.m_Center = vec2(0, 0);
	Params.m_EntityOverlayVal = 100;
	EXPECT_EQ(Draw(RENDERTYPE_BACKGROUND), (std::vector<int>{-1}));
	// 实体全覆盖且没有插入回调时，纯设计背景只需恢复最终投影。
	Graphics.m_Projections = 0;
	Renderer.Render(Params);
	EXPECT_EQ(Graphics.m_Projections, 1);
	Params.m_EntityOverlayVal = 0;
	Params.m_DebugRenderGroupClips = true;
	EXPECT_EQ(Draw(RENDERTYPE_FOREGROUND), (std::vector<int>{19, 20, -1}));
	Params.m_DebugRenderGroupClips = false;
	EXPECT_EQ(Draw(RENDERTYPE_FULL_DESIGN), (std::vector<int>{17, -1, 18, 19, 20}));

	Renderer.Load(RENDERTYPE_FOREGROUND, &Layers, nullptr, nullptr, std::nullopt, false);
	EXPECT_EQ(Draw(RENDERTYPE_FOREGROUND), (std::vector<int>{-1, 19, 20}));
	Renderer.Clear();
	EXPECT_EQ(Draw(RENDERTYPE_FULL_DESIGN), (std::vector<int>{-1}));
}
