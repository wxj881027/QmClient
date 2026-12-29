#include <base/str.h>

#include <engine/map.h>

#include <game/client/components/qmclient/practice_rescue.h>
#include <game/client/components/qmclient/water_hammer_indicator_logic.h>
#include <game/collision.h>
#include <game/gamecore.h>
#include <game/layers.h>
#include <game/mapitems.h>
#include <game/qm_axiom_quad_collision.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <vector>

namespace
{
	// 只替换地图存储边界，解析、动画和碰撞均由生产模块执行。
	class CQuadTestMap final : public IMap
	{
		struct SItem
		{
			int m_Type;
			int m_Id;
			std::vector<int> m_vWords;
		};
		std::vector<SItem> m_vItems;
		std::vector<std::vector<int>> m_vData;

	public:
		bool m_FailSwappedRead = false;

		template<typename T>
		void AddItem(int Type, int Id, const T &Item)
		{
			std::vector<int> vWords(sizeof(T) / sizeof(int));
			std::memcpy(vWords.data(), &Item, sizeof(T));
			m_vItems.push_back({Type, Id, std::move(vWords)});
		}
		template<typename T>
		int AddData(const std::vector<T> &vData)
		{
			std::vector<int> vWords(vData.size() * sizeof(T) / sizeof(int));
			if(!vData.empty())
				std::memcpy(vWords.data(), vData.data(), vData.size() * sizeof(T));
			m_vData.push_back(std::move(vWords));
			return static_cast<int>(m_vData.size()) - 1;
		}
		void AddGroupV2(const CMapItemGroup &Group)
		{
			AddItem(MAPITEMTYPE_GROUP, 1, Group);
			auto &vWords = m_vItems.back().m_vWords;
			vWords.resize(vWords.size() - std::size(Group.m_aName));
		}
		void AddPoints(const std::vector<CEnvPoint> &vPoints)
		{
			std::vector<int> vWords(vPoints.size() * sizeof(CEnvPoint) / sizeof(int));
			std::memcpy(vWords.data(), vPoints.data(), vPoints.size() * sizeof(CEnvPoint));
			m_vItems.push_back({MAPITEMTYPE_ENVPOINTS, 0, std::move(vWords)});
		}
		int GetDataSize(int Index) const override { return static_cast<int>(m_vData.at(Index).size() * sizeof(int)); }
		void *GetData(int Index) override { return m_vData.at(Index).data(); }
		void *GetDataSwapped(int Index) override
		{
			if(m_FailSwappedRead)
				throw std::bad_alloc();
			return GetData(Index);
		}
		const char *GetDataString(int) override { return ""; }
		void UnloadData(int) override {}
		int NumData() const override { return static_cast<int>(m_vData.size()); }
		int GetItemSize(int Index) override { return static_cast<int>(m_vItems.at(Index).m_vWords.size() * sizeof(int)); }
		void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override
		{
			auto &Item = m_vItems.at(Index);
			if(pType)
				*pType = Item.m_Type;
			if(pId)
				*pId = Item.m_Id;
			return Item.m_vWords.data();
		}
		void GetType(int Type, int *pStart, int *pNum) override
		{
			*pStart = *pNum = 0;
			for(size_t i = 0; i < m_vItems.size(); ++i)
				if(m_vItems[i].m_Type == Type)
				{
					if(*pNum == 0)
						*pStart = static_cast<int>(i);
					++*pNum;
				}
		}
		int FindItemIndex(int Type, int Id) override
		{
			for(size_t i = 0; i < m_vItems.size(); ++i)
				if(m_vItems[i].m_Type == Type && m_vItems[i].m_Id == Id)
					return static_cast<int>(i);
			return -1;
		}
		void *FindItem(int Type, int Id) override
		{
			const int Index = FindItemIndex(Type, Id);
			return Index >= 0 ? GetItem(Index) : nullptr;
		}
		int NumItems() const override { return static_cast<int>(m_vItems.size()); }
	};

	CQuad MakeQuad(vec2 Min = vec2(32, 32), vec2 Max = vec2(64, 64), int PositionEnvelope = -1, int ColorEnvelope = -1)
	{
		CQuad Quad{};
		const std::array<vec2, 5> aPoints = {Min, vec2(Max.x, Min.y), vec2(Min.x, Max.y), Max, (Min + Max) * 0.5f};
		for(size_t i = 0; i < aPoints.size(); ++i)
			Quad.m_aPoints[i] = ivec2(f2fx(aPoints[i].x), f2fx(aPoints[i].y));
		for(auto &Color : Quad.m_aColors)
			Color = CColor(255, 255, 255, 255);
		Quad.m_PosEnv = PositionEnvelope;
		Quad.m_ColorEnv = ColorEnvelope;
		return Quad;
	}

	CEnvPoint MakePoint(int Milliseconds, std::array<float, 4> aValues, int Curve = CURVETYPE_LINEAR)
	{
		CEnvPoint Point{};
		Point.m_Time = CFixedTime(Milliseconds);
		Point.m_Curvetype = Curve;
		for(size_t i = 0; i < aValues.size(); ++i)
			Point.m_aValues[i] = f2fx(aValues[i]);
		return Point;
	}

	std::vector<int> VisitedTiles(const CCollision &Collision, vec2 Pos)
	{
		std::vector<int> vTiles;
		Collision.VisitQmAxiomQuadTiles(Pos, [&](int Tile) { vTiles.push_back(Tile); });
		return vTiles;
	}

	struct SQuadFixture
	{
		struct SLayer
		{
			std::string m_Name;
			std::vector<CQuad> m_vQuads;
		};
		CQuadTestMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CMapItemGroup m_QuadGroup{};
		std::vector<SLayer> m_vLayers;
		std::vector<CTile> m_vFront;
		std::vector<CSwitchTile> m_vSwitch;
		std::vector<CMapItemEnvelope> m_vEnvelopes;
		std::vector<CEnvPoint> m_vPoints;

		SQuadFixture()
		{
			m_QuadGroup.m_Version = 3;
			m_QuadGroup.m_ParallaxX = m_QuadGroup.m_ParallaxY = 100;
		}
		int AddEnvelope(int Channels, std::initializer_list<CEnvPoint> Points)
		{
			CMapItemEnvelope Envelope{};
			Envelope.m_Version = 2;
			Envelope.m_Channels = Channels;
			Envelope.m_StartPoint = static_cast<int>(m_vPoints.size());
			Envelope.m_NumPoints = static_cast<int>(Points.size());
			m_vEnvelopes.push_back(Envelope);
			m_vPoints.insert(m_vPoints.end(), Points);
			return static_cast<int>(m_vEnvelopes.size()) - 1;
		}
		void Init(bool Enable = true)
		{
			CMapItemGroup GameGroup{};
			GameGroup.m_Version = 3;
			GameGroup.m_NumLayers = 1 + !m_vFront.empty() + !m_vSwitch.empty();
			m_Map.AddItem(MAPITEMTYPE_GROUP, 0, GameGroup);
			m_QuadGroup.m_StartLayer = GameGroup.m_NumLayers;
			m_QuadGroup.m_NumLayers = static_cast<int>(m_vLayers.size());
			if(m_QuadGroup.m_Version == 2)
				m_Map.AddGroupV2(m_QuadGroup);
			else
				m_Map.AddItem(MAPITEMTYPE_GROUP, 1, m_QuadGroup);
			CMapItemLayerTilemap Game{};
			Game.m_Version = 3;
			Game.m_Layer.m_Type = LAYERTYPE_TILES;
			Game.m_Width = Game.m_Height = 32;
			Game.m_Flags = TILESLAYERFLAG_GAME;
			Game.m_Data = m_Map.AddData(std::vector<CTile>(32 * 32));
			m_Map.AddItem(MAPITEMTYPE_LAYER, 0, Game);
			int LayerId = 1;
			if(!m_vFront.empty())
			{
				auto Front = Game;
				Front.m_Flags = TILESLAYERFLAG_FRONT;
				Front.m_Data = -1;
				Front.m_Front = m_Map.AddData(m_vFront);
				m_Map.AddItem(MAPITEMTYPE_LAYER, LayerId++, Front);
			}
			if(!m_vSwitch.empty())
			{
				auto Switch = Game;
				Switch.m_Flags = TILESLAYERFLAG_SWITCH;
				Switch.m_Data = -1;
				Switch.m_Switch = m_Map.AddData(m_vSwitch);
				m_Map.AddItem(MAPITEMTYPE_LAYER, LayerId++, Switch);
			}
			for(size_t i = 0; i < m_vLayers.size(); ++i)
			{
				const auto &Layer = m_vLayers[i];
				CMapItemLayerQuads Quads{};
				Quads.m_Version = 2;
				Quads.m_Layer.m_Type = LAYERTYPE_QUADS;
				Quads.m_NumQuads = static_cast<int>(Layer.m_vQuads.size());
				Quads.m_Data = m_Map.AddData(Layer.m_vQuads);
				StrToInts(Quads.m_aName, std::size(Quads.m_aName), Layer.m_Name.c_str());
				m_Map.AddItem(MAPITEMTYPE_LAYER, LayerId++, Quads);
			}
			for(size_t i = 0; i < m_vEnvelopes.size(); ++i)
				m_Map.AddItem(MAPITEMTYPE_ENVELOPE, static_cast<int>(i), m_vEnvelopes[i]);
			if(!m_vPoints.empty())
			{
				// 包络点是一个地图 item，保留真实连续布局。
				m_Map.AddPoints(m_vPoints);
			}
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Collision.SetQmAxiomQuadCollision(Enable);
		}
	};
}

TEST(QmAxiomQuadCollision, DisabledCollisionKeepsDecorativeQuadsNonSolid)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init(false);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
	F.m_Collision.SetQmAxiomQuadCollision(false);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
}

TEST(QmAxiomQuadCollision, SetupAllocationFailureKeepsTileCollisionUntilReenabled)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init(false);
	F.m_Collision.SetCollisionAt(80, 48, TILE_SOLID);
	F.m_Map.m_FailSwappedRead = true;

	F.m_Collision.SetQmAxiomQuadCollision(true);

	EXPECT_FALSE(F.m_Collision.QmAxiomQuadCollisionEnabled());
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_TRUE(F.m_Collision.CheckPoint(80, 48));

	F.m_Map.m_FailSwappedRead = false;
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_FALSE(F.m_Collision.QmAxiomQuadCollisionEnabled());

	F.m_Collision.SetQmAxiomQuadCollision(false);
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_TRUE(F.m_Collision.CheckPoint(80, 48));
}

TEST(QmAxiomQuadCollision, TickUsesRoundStartAndCanRewind)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(0, 32), vec2(20, 64), Env)}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadRoundStartTick(1000);
	F.m_Collision.SetQmAxiomQuadTick(1025, 50);
	EXPECT_TRUE(F.m_Collision.CheckPoint(110, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(10, 48));
	F.m_Collision.SetQmAxiomQuadTick(1000, 50);
	EXPECT_TRUE(F.m_Collision.CheckPoint(10, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(110, 48));
}

TEST(QmAxiomQuadCollision, NestedPredictionRestoresCollisionTime)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(0, 32), vec2(20, 64), Env)}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(0.25);
	{
		CQmAxiomQuadTimeScope Outer(F.m_Collision, 30, 50);
		EXPECT_TRUE(F.m_Collision.CheckPoint(130, 48));
		{
			CQmAxiomQuadTimeScope Inner(F.m_Collision, 0, 50);
			EXPECT_TRUE(F.m_Collision.CheckPoint(10, 48));
		}
		EXPECT_TRUE(F.m_Collision.CheckPoint(130, 48));
	}
	EXPECT_DOUBLE_EQ(F.m_Collision.QmAxiomQuadTime(), 0.25);
	EXPECT_TRUE(F.m_Collision.CheckPoint(60, 48));
}

TEST(QmAxiomQuadCollision, FreezeAndUnfreezeRetainMapOrder)
{
	SQuadFixture F;
	F.m_vLayers = {{"QFr", {MakeQuad()}}, {"QUnFr", {MakeQuad()}}};
	F.Init();
	const std::vector<int> Expected{TILE_FREEZE, TILE_UNFREEZE};
	EXPECT_EQ(VisitedTiles(F.m_Collision, vec2(48, 48)), Expected);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
}

TEST(QmAxiomQuadCollision, DenseMovingLayersDispatchInMapOrderDuringNestedPointQueries)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {600, 0, 0, 0})});
	for(int i = 0; i < 24; ++i)
	{
		F.m_vLayers.push_back({"QFr", {MakeQuad()}});
		F.m_vLayers.push_back({"QUnFr", {MakeQuad(vec2(32, 32), vec2(64, 64), Env)}});
	}
	F.Init();

	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		vec2 Pos(40, 44);
		std::vector<int> vTiles;
		F.m_Collision.VisitQmAxiomQuadTiles(Pos, [&](int Tile) {
			vTiles.push_back(Tile);
			// 传送会改变角色位置，但不应中断旧位置后续图层的处理。
			Pos = vec2(340, 44);
			EXPECT_EQ(F.m_Collision.HasQmAxiomQuadTile(Pos, TILE_UNFREEZE), Time == 0.5);
		});
		ASSERT_EQ(vTiles.size(), Time == 0.5 ? 24u : 48u);
		for(size_t i = 0; i < vTiles.size(); ++i)
			EXPECT_EQ(vTiles[i], Time == 0.5 || i % 2 == 0 ? TILE_FREEZE : TILE_UNFREEZE);
	}
}

TEST(QmAxiomQuadCollision, MovingAndStaticRaysBreakEqualDistancesByMapOrder)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {600, 0, 0, 0})});
	F.m_vLayers.push_back({"QStopa", {MakeQuad(vec2(32, 32), vec2(64, 64), Env)}});
	F.m_vLayers.push_back({"QHook", {MakeQuad(), MakeQuad()}});
	for(int i = 1; i <= 12; ++i)
	{
		const vec2 Min(100 * i, 200);
		F.m_vLayers[1].m_vQuads.push_back(MakeQuad(Min, Min + vec2(32, 32), i % 2 ? Env : -1));
	}
	F.Init();
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		vec2 Hit, Local;
		const int Tile = F.m_Collision.IntersectLine(vec2(0, 48), vec2(512, 48), &Hit, nullptr);
		EXPECT_EQ(Tile, Time == 0.5 ? TILE_SOLID : TILE_NOHOOK);
		EXPECT_EQ(Hit, vec2(32, 48));
		int Anchor = -1;
		ASSERT_TRUE(F.m_Collision.FindQmAxiomHookAnchor(vec2(40, 44), &Anchor, &Local));
		EXPECT_EQ(Anchor, 1);
	}
}

TEST(QmAxiomQuadCollision, InitiallyHiddenMovingLayersReappearAndRewindAcrossTheTree)
{
	SQuadFixture F;
	const int Color = F.AddEnvelope(4, {MakePoint(0, {1, 1, 1, 0}), MakePoint(1000, {1, 1, 1, 1})});
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.m_vLayers.push_back({"QFr", {}});
	for(int i = 0; i < 17; ++i)
	{
		const vec2 Min(64 * i - 512, 32);
		F.m_vLayers.back().m_vQuads.push_back(MakeQuad(Min, Min + vec2(32, 32), -1, Color));
	}
	F.Init();
	for(double Time : {0.0, 0.5, 0.0, 0.5})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		EXPECT_TRUE(F.m_Collision.CheckPoint(40, 44));
		for(int i = 0; i < 17; ++i)
			EXPECT_EQ(F.m_Collision.HasQmAxiomQuadPenalty(vec2(64 * i - 504, 44)), Time == 0.5);
	}
}

TEST(QmAxiomQuadCollision, MovingFreezeRegionLeavesPreviousPosition)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers.push_back({"QFr", {MakeQuad(vec2(0, 32), vec2(20, 64), Env)}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(0.5);
	EXPECT_TRUE(F.m_Collision.HasQmAxiomQuadTile(vec2(110, 48), TILE_FREEZE));
	EXPECT_FALSE(F.m_Collision.HasQmAxiomQuadTile(vec2(10, 48), TILE_FREEZE));
	EXPECT_FALSE(F.m_Collision.CheckPoint(110, 48));
}

TEST(QmAxiomQuadCollision, ThinNoHookQuadStopsHookAndWeaponRays)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QStopa", {MakeQuad(vec2(32, 32), vec2(32.1f, 64))}});
	F.Init();
	vec2 Hit, Before;
	int TeleNr = 0;
	EXPECT_EQ(F.m_Collision.IntersectLineTeleHook(vec2(0, 48), vec2(96, 48), &Hit, &Before, &TeleNr), TILE_NOHOOK);
	EXPECT_NEAR(Hit.x, 32, 0.001f);
	EXPECT_LT(Before.x, Hit.x);
	EXPECT_EQ(TeleNr, 0);
	const vec2 HookHit = Hit, HookBefore = Before;
	EXPECT_EQ(F.m_Collision.IntersectLineTeleWeapon(vec2(0, 48), vec2(96, 48), &Hit, &Before, &TeleNr), TILE_NOHOOK);
	EXPECT_EQ(Hit, HookHit);
	EXPECT_EQ(Before, HookBefore);
	EXPECT_EQ(F.m_Collision.IntersectNoLaser(vec2(0, 48), vec2(96, 48), &Hit, &Before), TILE_NOHOOK);
	EXPECT_EQ(Hit, HookHit);
	EXPECT_EQ(Before, HookBefore);
}

TEST(QmAxiomQuadCollision, MovingQuadAndStaticWallKeepTheirRelativeOrderAcrossPredictionRewind)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers.push_back({"QStopa", {MakeQuad(vec2(16, 32), vec2(18, 64), Env)}});
	F.Init();
	F.m_Collision.SetCollisionAt(80, 48, TILE_SOLID);
	const vec2 From(0, 48), To(127, 48);
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		vec2 Hit, Before;
		const int Tile = F.m_Collision.IntersectLineTeleHook(From, To, &Hit, &Before);
		if(Time == 0.0)
		{
			EXPECT_EQ(Tile, TILE_NOHOOK);
			EXPECT_NEAR(Hit.x, 16.0f, 0.001f);
			EXPECT_LT(Before.x, Hit.x);
		}
		else
		{
			EXPECT_EQ(Tile, TILE_SOLID);
			EXPECT_EQ(Hit, vec2(63.5f, 48));
			EXPECT_EQ(Before, vec2(62.5078125f, 48));
		}
	}
}

TEST(QmAxiomQuadCollision, StaticAirInsideOneTileStillChecksEachStepAgainstAThinQuad)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(24, 32), vec2(25, 64))}});
	F.Init();
	vec2 Pos(8, 48), Vel(20, 0);
	F.m_Collision.MoveBox(&Pos, &Vel, vec2(2, 2), vec2(0, 0));
	EXPECT_GT(Pos.x, 8.0f);
	EXPECT_LT(Pos.x, 24.0f);
	EXPECT_EQ(Vel.x, 0.0f);
}

TEST(QmAxiomQuadCollision, SolidQuadIsFoundUnderOverlappingFreeze)
{
	SQuadFixture F;
	F.m_vLayers = {{"QFr", {MakeQuad()}}, {"QHook", {MakeQuad()}}};
	F.Init();
	vec2 Hit;
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_EQ(F.m_Collision.IntersectLineTeleHook(vec2(0, 48), vec2(96, 48), &Hit, nullptr), TILE_SOLID);
}

TEST(QmAxiomQuadCollision, FullyContainedCharacterIsPushedOutsideSolid)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(32, 32), vec2(160, 160))}});
	F.Init();
	vec2 Pos(96, 96), Vel(0, 0);
	F.m_Collision.MoveBox(&Pos, &Vel, vec2(28, 28), vec2(0, 0));
	EXPECT_FALSE(F.m_Collision.TestBox(Pos, vec2(28, 28)));
	EXPECT_TRUE(std::isfinite(Pos.x));
	EXPECT_TRUE(std::isfinite(Pos.y));
}

TEST(QmAxiomQuadCollision, ClippingKeepsOnlyVisibleCollisionArea)
{
	SQuadFixture F;
	F.m_QuadGroup.m_UseClipping = 1;
	F.m_QuadGroup.m_ClipX = 32;
	F.m_QuadGroup.m_ClipY = 32;
	F.m_QuadGroup.m_ClipW = 16;
	F.m_QuadGroup.m_ClipH = 32;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init();
	EXPECT_TRUE(F.m_Collision.CheckPoint(40, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(56, 48));
	EXPECT_TRUE(F.m_Collision.TestBox(vec2(49, 48), vec2(8, 8)));
	EXPECT_FALSE(F.m_Collision.TestBox(vec2(56, 48), vec2(8, 8)));
}

TEST(QmAxiomQuadCollision, ProjectionFollowsTheClippedEdgeAndRewinds)
{
	SQuadFixture F;
	F.m_QuadGroup.m_UseClipping = 1;
	F.m_QuadGroup.m_ClipX = 48;
	F.m_QuadGroup.m_ClipY = 32;
	F.m_QuadGroup.m_ClipW = 32;
	F.m_QuadGroup.m_ClipH = 32;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {48, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(32, 32), vec2(64, 64), Env)}});
	F.Init(false);
	CQmAxiomQuadCollision Quads;
	Quads.Init(&F.m_Layers);
	const vec2 Half(3, 3);
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		Quads.SetTime(Time);
		const float Sign = Time == 0.5 ? 1.0f : -1.0f;
		const vec2 Inside(Time == 0.5 ? 78.0f : 50.0f, 44);
		vec2 Push, Normal;
		EXPECT_TRUE(Quads.TestBox(Inside, Half));
		EXPECT_FALSE(Quads.TestBox(Inside + vec2(5 * Sign, 0), Half));
		ASSERT_TRUE(Quads.Pushout(Inside, Half, &Push, &Normal));
		EXPECT_EQ(Normal, vec2(Sign, 0));
		EXPECT_NEAR(Push.x, Sign * 5.001f, 0.0001f);
		EXPECT_FALSE(Quads.TestBox(Inside + Push, Half));
	}
}

TEST(QmAxiomQuadCollision, SweepRechecksOutsideMovementAndAfterTimeChanges)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {-600, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(332, 32), vec2(364, 64), Env)}});
	F.Init(false);
	CQmAxiomQuadCollision Quads;
	Quads.Init(&F.m_Layers);
	const vec2 Start(40, 44), Far(340, 44), Half(3, 3);
	const CQmAxiomSolidSweep Points(Quads, Start, Start + vec2(5, 0));
	EXPECT_TRUE(Points.Empty());
	EXPECT_FALSE(Points.CheckPoint(Start));
	EXPECT_TRUE(Points.CheckPoint(Far));
	const CQmAxiomSolidSweep Sweep(Quads, Start, vec2(5, 0), Half);
	EXPECT_FALSE(Sweep.TestBox(Start));
	EXPECT_TRUE(Sweep.TestBox(Far));
	vec2 Push, Normal;
	EXPECT_FALSE(Sweep.Pushout(Start, &Push, &Normal));
	EXPECT_TRUE(Sweep.Pushout(Far, &Push, &Normal));
	Quads.SetTime(0.5);
	EXPECT_FALSE(Points.Empty());
	EXPECT_TRUE(Points.CheckPoint(Start));
	EXPECT_FALSE(Points.CheckPoint(Far));
	EXPECT_TRUE(Sweep.TestBox(Start));
	EXPECT_FALSE(Sweep.TestBox(Far));
	EXPECT_TRUE(Sweep.Pushout(Start, &Push, &Normal));
	EXPECT_FALSE(Sweep.Pushout(Far, &Push, &Normal));
	Quads.SetTime(0);
	EXPECT_FALSE(Points.CheckPoint(Start));
	EXPECT_TRUE(Points.CheckPoint(Far));
	EXPECT_FALSE(Sweep.TestBox(Start));
	EXPECT_TRUE(Sweep.TestBox(Far));
}

TEST(QmAxiomQuadCollision, EqualDepthPushUsesMapOrderAndRechecksAfterLeavingTheSweep)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(0, 0), vec2(33, 64)), MakeQuad(vec2(0, 0), vec2(64, 33))}});
	F.m_vLayers.push_back({"QHook", std::vector<CQuad>(8, MakeQuad(vec2(400, 400), vec2(432, 432)))});
	F.Init();
	CQmAxiomQuadCollision Quads;
	Quads.Init(&F.m_Layers);
	vec2 Pos(32, 32), Vel(0, 0);
	const CQmAxiomSolidSweep Sweep(Quads, Pos, Vel, vec2(2, 2));
	vec2 Push, Normal;
	ASSERT_TRUE(Sweep.Pushout(Pos, &Push, &Normal));
	EXPECT_EQ(Normal, vec2(1, 0));
	EXPECT_NEAR(Push.x, 3.001f, 0.0001f);
	const vec2 Next = Pos + Push;
	ASSERT_TRUE(Sweep.Pushout(Next, &Push, &Normal));
	EXPECT_EQ(Normal, vec2(0, 1));

	F.m_Collision.MoveBox(&Pos, &Vel, vec2(4, 4), vec2(0, 0));
	EXPECT_NEAR(Pos.x, 35.001f, 0.0001f);
	EXPECT_NEAR(Pos.y, 35.001f, 0.0001f);
}

TEST(QmAxiomQuadCollision, GroundUsesOnlyTheTwoFeetAsASmallPlatformMovesBetweenThem)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {56, 0, 0, 0})});
	F.m_vLayers.push_back({"QFr", {MakeQuad()}});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(47, 47), vec2(49, 49))}});
	F.m_vLayers.push_back({"QStopa", {MakeQuad(vec2(33, 47), vec2(35, 49), Env)}});
	F.Init();
	const vec2 Center(48, 29);
	for(double Time : {0.0, 0.25, 0.5, 0.75, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		EXPECT_EQ(F.m_Collision.IsOnGround(Center, 28), Time == 0.0 || Time == 0.5);
	}
}

TEST(QmAxiomQuadCollision, DoorKeepsOnlyCellsReachedBeforeTheMovingWall)
{
	SQuadFixture F;
	F.m_vSwitch.resize(32 * 32);
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {32, 0, 0, 0})});
	F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(12, 44), vec2(20, 52))}});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(31.9f, 47), vec2(32.1f, 49), Env)}});
	F.Init();
	const auto DoorNumber = [&](int Column) {
		CDoorTile Door{};
		F.m_Collision.GetDoorTile(32 + Column, &Door);
		return Door.m_Number;
	};
	const auto Draw = [&](int Type, int Number) {
		F.m_Collision.SetDoorCollisionLine(vec2(16, 48), vec2(1, 0), 160, Type, Number);
	};
	Draw(TILE_STOPA, 2);
	EXPECT_EQ(DoorNumber(0), 2);
	EXPECT_EQ(DoorNumber(1), 0);
	F.m_Collision.SetQmAxiomQuadTime(0.5);
	Draw(TILE_STOPA, 3);
	EXPECT_EQ(DoorNumber(0), 3);
	EXPECT_EQ(DoorNumber(1), 3);
	EXPECT_EQ(DoorNumber(2), 0);
	F.m_Collision.SetQmAxiomQuadTime(0);
	Draw(TILE_AIR, 0);
	EXPECT_EQ(DoorNumber(0), 0);
	EXPECT_EQ(DoorNumber(1), 3);
}

TEST(QmAxiomQuadCollision, DenseDoorWallBetweenSamplesDoesNotBlockButLateCandidateOnASampleDoes)
{
	SQuadFixture F;
	F.m_vSwitch.resize(32 * 32);
	std::vector<CQuad> vWalls(40, MakeQuad(vec2(46.2f, 47), vec2(46.8f, 49)));
	vWalls.insert(vWalls.end(), 40, MakeQuad(vec2(78.2f, 47), vec2(78.8f, 49)));
	vWalls.push_back(MakeQuad(vec2(79.8f, 47), vec2(80.2f, 49)));
	F.m_vLayers.push_back({"QHook", std::move(vWalls)});
	F.Init();
	F.m_Collision.SetDoorCollisionLine(vec2(16, 48), vec2(1, 0), 160, TILE_STOPA, 1);
	for(int Column = 0; Column < 5; ++Column)
	{
		CDoorTile Door{};
		F.m_Collision.GetDoorTile(32 + Column, &Door);
		EXPECT_EQ(Door.m_Index, Column < 3 ? TILE_STOPA : TILE_AIR);
	}
}

TEST(QmAxiomQuadCollision, LongDoorOutsideTheMapStopsInTheClampedBorderCell)
{
	SQuadFixture F;
	F.m_vSwitch.resize(32 * 32);
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(-9, 47), vec2(-7, 49))}});
	F.Init();
	F.m_Collision.SetDoorCollisionLine(vec2(-2048, 48), vec2(1, 0), 2200, TILE_STOPA, 3);
	CDoorTile Door{};
	F.m_Collision.GetDoorTile(32, &Door);
	EXPECT_EQ(Door.m_Number, 3);
	F.m_Collision.GetDoorTile(33, &Door);
	EXPECT_EQ(Door.m_Number, 0);
}

TEST(QmAxiomQuadCollision, PointBounceUsesQuadNormalUnlessTerrainWasHitFirst)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(48, 32), vec2(50, 64))}});
	F.Init();
	for(bool Wall : {false, true})
	{
		if(Wall)
			F.m_Collision.SetCollisionAt(40, 40, TILE_SOLID);
		vec2 Pos(8, 40), Vel(47, 0);
		int Bounces = -1;
		bool Incomplete = true;
		F.m_Collision.MovePoint(&Pos, &Vel, 0.5f, &Bounces, &Incomplete);
		EXPECT_FALSE(Incomplete);
		EXPECT_EQ(Bounces, 1);
		EXPECT_NEAR(Pos.x, Wall ? 8.0f : 47.99f, 0.0001f);
		EXPECT_EQ(Vel, vec2(-23.5f, 0));
	}
}

TEST(QmAxiomQuadCollision, CrossCellMotionRayBoxAndLayerQueriesNeedNoAllocationAfterLoad)
{
	SQuadFixture F;
	F.m_QuadGroup.m_UseClipping = 1;
	F.m_QuadGroup.m_ClipW = F.m_QuadGroup.m_ClipH = 2048;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {600, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {}});
	for(int i = 0; i < 10; ++i)
	{
		const vec2 Min(32 + 128 * i, 32);
		F.m_vLayers.front().m_vQuads.push_back(MakeQuad(Min, Min + vec2(32, 32), Env));
	}
	F.m_vLayers.push_back({"QFr", {MakeQuad(vec2(-20000, -20000), vec2(20000, 20000))}});
	F.Init();
	ASSERT_TRUE(F.m_Collision.QmAxiomQuadCollisionEnabled());
	bool Box, Anchor, Rewound, Incomplete = true;
	size_t Attempts;
	int LayerCount = 0, Tile, Quad = -1;
	vec2 Hit, Local, Pos(340, 44), Vel(0, 0);
	{
		CPredictionAllocationFailure Failure;
		F.m_Collision.SetQmAxiomQuadTime(0.5);
		Box = F.m_Collision.TestBox(Pos, vec2(12, 12));
		Anchor = F.m_Collision.FindQmAxiomHookAnchor(Pos, &Quad, &Local);
		Tile = F.m_Collision.IntersectLine(vec2(0, 44), vec2(1000, 44), &Hit, nullptr, &Incomplete);
		F.m_Collision.VisitQmAxiomQuadTiles(Pos, [&](int) { ++LayerCount; });
		F.m_Collision.MoveBox(&Pos, &Vel, vec2(12, 12), vec2(0, 0));
		F.m_Collision.SetQmAxiomQuadTime(0);
		Rewound = F.m_Collision.CheckPoint(40, 44);
		Attempts = Failure.Attempts();
	}
	EXPECT_EQ(Attempts, 0u);
	EXPECT_TRUE(Box);
	EXPECT_TRUE(Anchor);
	EXPECT_EQ(Quad, 0);
	EXPECT_FALSE(Incomplete);
	EXPECT_EQ(Tile, TILE_SOLID);
	EXPECT_NEAR(Hit.x, 332, 0.001f);
	EXPECT_EQ(LayerCount, 2);
	EXPECT_LT(Pos.x, 332);
	EXPECT_TRUE(Rewound);
}

TEST(QmAxiomQuadCollision, GroupOffsetsAndParallaxMatchAxiomServerCoordinates)
{
	SQuadFixture F;
	F.m_QuadGroup.m_OffsetX = 300;
	F.m_QuadGroup.m_OffsetY = -200;
	F.m_QuadGroup.m_ParallaxX = 50;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init();
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(348, 48));
}

TEST(QmAxiomQuadCollision, SmallQuadFarFromOriginKeepsCollision)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(1000000, 1000000), vec2(1000032, 1000032))}});
	F.Init();
	EXPECT_TRUE(F.m_Collision.CheckPoint(1000016, 1000016));
	EXPECT_TRUE(F.m_Collision.TestBox(vec2(1000016, 1000016), vec2(8, 8)));
}

TEST(QmAxiomQuadCollision, HookAnchorFollowsRotationAndRewind)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {100, 0, 180, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(32, 32), vec2(64, 64), Env)}});
	F.Init();
	int Quad = -1;
	vec2 Local, World;
	ASSERT_TRUE(F.m_Collision.FindQmAxiomHookAnchor(vec2(64, 48), &Quad, &Local));
	F.m_Collision.SetQmAxiomQuadTime(0.5);
	ASSERT_TRUE(F.m_Collision.GetQmAxiomHookAnchor(Quad, Local, &World));
	EXPECT_NEAR(World.x, 98, 0.001f);
	EXPECT_NEAR(World.y, 64, 0.001f);
	F.m_Collision.SetQmAxiomQuadTime(0);
	ASSERT_TRUE(F.m_Collision.GetQmAxiomHookAnchor(Quad, Local, &World));
	EXPECT_NEAR(World.x, 64, 0.001f);
	EXPECT_NEAR(World.y, 48, 0.001f);
}

TEST(QmAxiomQuadCollision, InvisibleQuadReleasesHookAnchor)
{
	SQuadFixture F;
	const int Color = F.AddEnvelope(4, {MakePoint(0, {1, 1, 1, 1}, CURVETYPE_STEP), MakePoint(500, {1, 1, 1, 0}, CURVETYPE_STEP), MakePoint(1000, {1, 1, 1, 1})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(32, 32), vec2(64, 64), -1, Color)}});
	F.Init();
	int Quad = -1;
	vec2 Local, World;
	ASSERT_TRUE(F.m_Collision.FindQmAxiomHookAnchor(vec2(48, 48), &Quad, &Local));
	F.m_Collision.SetQmAxiomQuadTime(0.75);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_FALSE(F.m_Collision.GetQmAxiomHookAnchor(Quad, Local, &World));
}

TEST(QmAxiomQuadCollision, MapReloadClearsEnabledQuadsAndTime)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(4);
	F.m_Collision.Init(&F.m_Layers);
	EXPECT_FALSE(F.m_Collision.QmAxiomQuadCollisionEnabled());
	EXPECT_DOUBLE_EQ(F.m_Collision.QmAxiomQuadTime(), 0);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
}

TEST(QmAxiomQuadCollision, InvalidTimeAndDegenerateQuadDoNotCorruptQueries)
{
	SQuadFixture F;
	F.m_vLayers = {{"QHook", {MakeQuad(), MakeQuad(vec2(80, 80), vec2(80, 80))}}};
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(std::numeric_limits<double>::quiet_NaN());
	EXPECT_DOUBLE_EQ(F.m_Collision.QmAxiomQuadTime(), 0);
	EXPECT_TRUE(F.m_Collision.CheckPoint(48, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(80, 80));
}

TEST(QmAxiomQuadCollision, UnrepresentableQueryCoordinatesLeaveCollisionUsable)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init(false);
	CQmAxiomQuadCollision Quads;
	Quads.Init(&F.m_Layers);

	const float Huge = std::numeric_limits<float>::max();
	const float Nan = std::numeric_limits<float>::quiet_NaN();
	EXPECT_EQ(Quads.TileAt(vec2(Huge, 48)), 0);
	EXPECT_FALSE(Quads.TestBox(vec2(Huge, 48), vec2(1, 1)));
	float Fraction = -1;
	EXPECT_EQ(Quads.IntersectLine(vec2(48, 48), vec2(Nan, 48), &Fraction), 0);
	EXPECT_FLOAT_EQ(Fraction, -1);
	EXPECT_EQ(Quads.TileAt(vec2(48, 48)), TILE_SOLID);
}

TEST(QmAxiomQuadCollision, TuneZoneIsReadFromQuadAndRangeChecked)
{
	SQuadFixture F;
	CQuad Quad = MakeQuad();
	Quad.m_ColorEnvOffset = 7;
	F.m_vLayers.push_back({"QTune", {Quad}});
	F.Init();
	EXPECT_EQ(F.m_Collision.GetQmAxiomQuadTuneZone(vec2(48, 48)), 7);
	EXPECT_EQ(F.m_Collision.GetQmAxiomQuadTuneZone(vec2(80, 80)), 0);
}

TEST(QmAxiomQuadCollision, InvalidQuadCountIsIgnored)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad()}});
	F.Init(false);
	auto *pLayer = static_cast<CMapItemLayerQuads *>(F.m_Map.FindItem(MAPITEMTYPE_LAYER, 1));
	ASSERT_NE(pLayer, nullptr);
	pLayer->m_NumQuads = std::numeric_limits<int>::max();
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_FALSE(F.m_Collision.CheckPoint(48, 48));
}

TEST(QmAxiomQuadCollision, StaticTerrainBeforeQuadRetainsRayPriority)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(64, 32), vec2(96, 64))}});
	F.Init();
	F.m_Collision.SetCollisionAt(0, 48, TILE_NOHOOK);
	vec2 Hit;
	int TeleNr = 77;
	EXPECT_EQ(F.m_Collision.IntersectLineTeleHook(vec2(0, 48), vec2(128, 48), &Hit, nullptr, &TeleNr), TILE_NOHOOK);
	EXPECT_EQ(Hit, vec2(0, 48));
	EXPECT_EQ(TeleNr, 0);
}

TEST(QmAxiomQuadCollision, OutOfRangeQuadTuneZoneFallsBackToGlobalTuning)
{
	SQuadFixture F;
	CQuad Quad = MakeQuad();
	Quad.m_ColorEnvOffset = TuneZone::NUM;
	F.m_vLayers.push_back({"QTune", {Quad}});
	F.Init();
	EXPECT_EQ(F.m_Collision.GetQmAxiomQuadTuneZone(vec2(48, 48)), 0);
}

TEST(QmAxiomQuadCollision, NegativeTimeOutsideAnySegmentUsesLastKey)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(0, 32), vec2(20, 64), Env)}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(-0.25);
	EXPECT_TRUE(F.m_Collision.CheckPoint(210, 48));
	EXPECT_FALSE(F.m_Collision.CheckPoint(160, 48));
	F.m_Collision.SetQmAxiomQuadTime(0.75);
	EXPECT_TRUE(F.m_Collision.CheckPoint(160, 48));
}

TEST(QmAxiomQuadCollision, EnvelopeCurvesPositionCollisionAtQuarterCycle)
{
	struct SCurve
	{
		int m_Type;
		float m_Offset;
	};
	const SCurve aCurves[] = {{CURVETYPE_LINEAR, 50}, {CURVETYPE_STEP, 0}, {CURVETYPE_SLOW, 3.125f}, {CURVETYPE_FAST, 115.625f}, {CURVETYPE_SMOOTH, 31.25f}};
	for(const auto &Curve : aCurves)
	{
		SCOPED_TRACE(Curve.m_Type);
		SQuadFixture F;
		const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}, Curve.m_Type), MakePoint(1000, {200, 0, 0, 0})});
		F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(0, 32), vec2(2, 64), Env)}});
		F.Init();
		F.m_Collision.SetQmAxiomQuadTime(0.25);
		EXPECT_TRUE(F.m_Collision.CheckPoint(Curve.m_Offset + 1, 48));
		EXPECT_FALSE(F.m_Collision.CheckPoint(Curve.m_Offset + 5, 48));
	}
}

TEST(QmAxiomQuadCollision, ExplicitLayersShareNamesAndLegacyAliasesAreDisplayOnly)
{
	SQuadFixture F;
	F.m_vLayers = {{"QDeath", {MakeQuad()}}, {"QUnHook", {MakeQuad()}}, {"DarkWater", {MakeQuad()}}, {"qLiVeFr", {MakeQuad()}}};
	F.Init();
	EXPECT_EQ(VisitedTiles(F.m_Collision, vec2(48, 48)), std::vector<int>{TILE_LFREEZE});
	EXPECT_EQ(qm_axiom::DisplayTile("qLiVeFr"), TILE_LFREEZE);
	EXPECT_EQ(qm_axiom::DisplayTile("QUnLiveFr"), TILE_LUNFREEZE);
	EXPECT_EQ(qm_axiom::DisplayTile("QDeep"), TILE_DFREEZE);
	EXPECT_EQ(qm_axiom::DisplayTile("QUnDeep"), TILE_DUNFREEZE);
	EXPECT_EQ(qm_axiom::DisplayTile("QKill"), TILE_DEATH);
	EXPECT_EQ(qm_axiom::DisplayTile("QDeath"), TILE_DEATH);
	EXPECT_EQ(qm_axiom::DisplayTile("QUnHook"), TILE_NOHOOK);
	EXPECT_EQ(qm_axiom::DisplayTile("DarkWater"), 0);
	EXPECT_EQ(qm_axiom::DisplayTile("QFr_water"), 0);
}

TEST(QmAxiomQuadCollision, FreezeUsesAxiomTriangleEdgesBeforeGroupClipping)
{
	SQuadFixture F;
	F.m_QuadGroup.m_Version = 2;
	F.m_QuadGroup.m_UseClipping = 1;
	F.m_QuadGroup.m_ClipX = 40;
	F.m_QuadGroup.m_ClipY = 32;
	F.m_QuadGroup.m_ClipW = 24;
	F.m_QuadGroup.m_ClipH = 32;
	F.m_vLayers = {{"QFr", {MakeQuad()}}, {"QUnDeep", {MakeQuad()}}, {"QLiveFr", {MakeQuad()}}};
	F.Init();
	EXPECT_FALSE(F.m_Collision.HasQmAxiomQuadTile(vec2(39, 48), TILE_FREEZE));
	EXPECT_TRUE(F.m_Collision.HasQmAxiomQuadTile(vec2(40, 48), TILE_FREEZE));
	EXPECT_EQ(VisitedTiles(F.m_Collision, vec2(48, 48)).size(), 3u);
	EXPECT_EQ(F.m_Collision.GetQmAxiomQuadTile(vec2(64, 48)), TILE_FREEZE);
	EXPECT_TRUE(VisitedTiles(F.m_Collision, vec2(48, 64)).empty());
	EXPECT_FALSE(F.m_Collision.HasQmAxiomQuadTile(vec2(48, 64), TILE_LFREEZE));
	EXPECT_EQ(F.m_Collision.GetQmAxiomQuadTile(vec2(48, 64)), 0);
}

TEST(QmAxiomQuadCollision, StepAlphaIncludesEndKeyAndRewindsWithDisplay)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(4, {MakePoint(0, {1, 1, 1, 1}, CURVETYPE_STEP), MakePoint(500, {1, 1, 1, 0}, CURVETYPE_STEP), MakePoint(1000, {1, 1, 1, 0})});
	CQuad Quad = MakeQuad();
	Quad.m_ColorEnv = Env;
	Quad.m_ColorEnvOffset = -100;
	EXPECT_FALSE(qm_axiom::UseEntityColor(Quad));
	for(auto &Color : Quad.m_aColors)
		Color.a = 0;
	EXPECT_TRUE(qm_axiom::UseEntityColor(Quad));
	F.m_vLayers.push_back({"QFr", {Quad}});
	F.Init();
	qm_axiom::CQuadAnimation Display;
	Display.Init(&F.m_Layers);
	qm_axiom::CQuadAnimation::TSampleIndex Index;
	const auto Tracks = Display.Register(Quad, Index);
	const auto Check = [&](double Time, bool Active) {
		F.m_Collision.SetQmAxiomQuadTime(Time);
		Display.SetTime(Time);
		EXPECT_EQ(F.m_Collision.HasQmAxiomQuadTile(vec2(48, 48), TILE_FREEZE), Active);
		EXPECT_EQ(Display.Frame(Tracks).Visible(), Active);
	};
	Check(0.0, false);
	Check(0.1, true);
	Check(0.6, true);
	Check(0.601, false);
	Check(0.6, true);
}

TEST(QmAxiomQuadCollision, PenaltySamplingFindsMovingWaterUnderOtherQuadsOnlyWhileEnabled)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {200, 0, 0, 0})});
	F.m_vLayers = {{"QFinish", {MakeQuad()}}, {"QDeep", {MakeQuad(vec2(32, 32), vec2(64, 64), Env)}}};
	F.Init(false);
	EXPECT_FALSE(QmIsWaterHammerPenaltyArea(F.m_Collision, vec2(48, 48)));
	F.m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_TRUE(QmIsWaterHammerPenaltyArea(F.m_Collision, vec2(48, 48)));
	F.m_Collision.SetQmAxiomQuadTime(0.5);
	EXPECT_FALSE(QmIsWaterHammerPenaltyArea(F.m_Collision, vec2(48, 48)));
	EXPECT_TRUE(F.m_Collision.HasPenaltyAt(vec2(148, 48)));
	F.m_Collision.SetQmAxiomQuadCollision(false);
	EXPECT_FALSE(F.m_Collision.HasPenaltyAt(vec2(148, 48)));
}

TEST(QmAxiomQuadCollision, DeathCornersPreserveLayerPriorityAndMovingEdgesWithinOneCell)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {128, 0, 0, 0})});
	F.m_vLayers.push_back({"QFinish", {MakeQuad(vec2(36, 36), vec2(42, 42))}});
	F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(36, 36), vec2(42, 42)), MakeQuad(vec2(56, 56), vec2(58, 58), Env)}});
	F.Init();
	const vec2 Center(48, 48);
	EXPECT_FALSE(F.m_Collision.HasPenaltyAt(Center));
	for(vec2 Offset : {vec2(9, -9), vec2(-9, -9)})
	{
		F.m_Collision.SetQmAxiomQuadTime(0);
		EXPECT_TRUE(F.m_Collision.HasDeathAtCorners(Center, Offset));
		F.m_Collision.SetQmAxiomQuadTime(0.5);
		EXPECT_FALSE(F.m_Collision.HasDeathAtCorners(Center, Offset));
	}
	F.m_Collision.SetQmAxiomQuadTime(0);
	for(int Tile : {TILE_SOLID, TILE_NOHOOK, TILE_NOLASER, TILE_FREEZE, TILE_AIR})
	{
		F.m_Collision.SetCollisionAt(48, 48, Tile);
		EXPECT_EQ(F.m_Collision.HasDeathAtCorners(Center, vec2(9, -9)), Tile == TILE_FREEZE || Tile == TILE_AIR);
	}
}

TEST(QmAxiomQuadCollision, CharacterCheckPointsFollowEveryVisibleCornerWithSparseAndDenseOverlaps)
{
	for(size_t Count : {1u, 40u})
	{
		SCOPED_TRACE(Count);
		SQuadFixture F;
		const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {-36, 0, 0, 0})});
		F.m_vLayers.push_back({"QFr", {MakeQuad(vec2(46, 46), vec2(50, 50))}});
		F.m_vLayers.push_back({"QFinish", std::vector<CQuad>(Count, MakeQuad(vec2(38, 38), vec2(40, 40)))});
		F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(38, 38), vec2(40, 40)), MakeQuad(vec2(56, 56), vec2(58, 58), Env)}});
		F.Init();
		const vec2 Center(48, 48);
		for(double Time : {0.0, 0.5, 0.0})
		{
			SCOPED_TRACE(Time);
			F.m_Collision.SetQmAxiomQuadTime(Time);
			const auto Samples = F.m_Collision.CharacterCheckPoints(Center, 9.0f);
			// 动态冻结区不点亮只表示静态冻结格的中心标记，左上角的终点遮挡死亡区。
			EXPECT_FALSE(Samples.m_Freeze);
			EXPECT_EQ(Samples.m_DeathMask, Time == 0.0 ? 0b0001 : 0b0100);
		}
		F.m_Collision.SetCollisionAt(48, 48, TILE_DFREEZE);
		const auto StaticFreeze = F.m_Collision.CharacterCheckPoints(Center, 9.0f);
		EXPECT_TRUE(StaticFreeze.m_Freeze);
		EXPECT_EQ(StaticFreeze.m_DeathMask, 0b0001);
		F.m_Collision.SetCollisionAt(48, 48, TILE_NOLASER);
		EXPECT_EQ(F.m_Collision.CharacterCheckPoints(Center, 9.0f).m_DeathMask, 0);
	}
}

TEST(QmAxiomQuadCollision, RoundedPracticeCornerAndExactCharacterCornerRemainDistinctAcrossRewinds)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {128, 0, 0, 0})});
	F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(56.9f, 56.9f), vec2(60, 60), Env)}});
	F.Init();
	const vec2 Before(47.4f, 47.4f);
	const vec2 After(47.6f, 47.6f);
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		EXPECT_FALSE(F.m_Collision.HasDeathAtCorners(After, vec2(9, -9)));
		EXPECT_EQ(F.m_Collision.CharacterCheckPoints(After, 9.0f).m_DeathMask, 0);
		EXPECT_EQ(F.m_Collision.EnteredDeathAtRoundedBox(Before, After, 9.0f), Time == 0.0);
		EXPECT_FALSE(F.m_Collision.EnteredDeathAtRoundedBox(After, vec2(48, 48), 9.0f));
	}
}

TEST(QmAxiomQuadCollision, RoundedPracticeCenterKeepsFirstVisibleLayerAndIgnoresStationaryContacts)
{
	SQuadFixture F;
	F.m_vLayers.push_back({"QFinish", {MakeQuad(vec2(46, 46), vec2(47.25f, 50))}});
	F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(46, 46), vec2(50, 50))}});
	F.Init();
	const vec2 Before(47.49f, 48);
	const vec2 After(47.51f, 48);
	EXPECT_EQ(F.m_Collision.GetCollisionAt(47, 48), TILE_FINISH);
	EXPECT_EQ(F.m_Collision.GetCollisionAt(48, 48), TILE_DEATH);
	EXPECT_FALSE(F.m_Collision.HasDeathAtCorners(After, vec2(9, -9)));
	EXPECT_TRUE(F.m_Collision.EnteredDeathAtRoundedBox(Before, After, 9.0f));
	EXPECT_FALSE(F.m_Collision.EnteredDeathAtRoundedBox(After, After, 9.0f));
	F.m_Collision.SetCollisionAt(48, 48, TILE_NOLASER);
	EXPECT_FALSE(F.m_Collision.EnteredDeathAtRoundedBox(Before, After, 9.0f));
}

TEST(QmAxiomQuadCollision, HiddenGroundAndDeathReturnWhenAnimatingAndRewinding)
{
	for(bool ExtraLayers : {false, true})
	{
		SCOPED_TRACE(ExtraLayers);
		SQuadFixture F;
		const int Color = F.AddEnvelope(4, {MakePoint(0, {1, 1, 1, 0}), MakePoint(1000, {1, 1, 1, 1})});
		F.m_vLayers.push_back({"QHook", {MakeQuad(vec2(60, 47), vec2(64, 49), -1, Color)}});
		F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(55, 55), vec2(59, 59), -1, Color)}});
		if(ExtraLayers)
			F.m_vLayers.push_back({"QFinish", std::vector<CQuad>(10, MakeQuad(vec2(120, 120), vec2(150, 150)))});
		F.Init();
		auto Area = F.m_Collision.PrepareQuadPenaltyArea(vec2(57, 57), 4);
		for(double Time : {0.0, 0.5, 0.0, 0.5})
		{
			SCOPED_TRACE(Time);
			F.m_Collision.SetQmAxiomQuadTime(Time);
			EXPECT_EQ(F.m_Collision.IsOnGround(vec2(48, 29), 28), Time > 0);
			EXPECT_EQ(F.m_Collision.HasDeathAtCorners(vec2(48, 48), vec2(9, -9)), Time > 0);
			EXPECT_EQ(Area.HasPenalty(vec2(57, 57)), Time > 0);
			EXPECT_EQ(F.m_Collision.HasPenaltyAt(vec2(57, 57)), Time > 0);
			EXPECT_EQ(F.m_Collision.TestBox(vec2(62, 48), vec2(2, 2)), Time > 0);
		}
	}
}

TEST(QmAxiomQuadCollision, DeathWithFrontLayerKeepsGameOnlyOcclusionAndIndependentFrontDeath)
{
	for(int Front : {TILE_NOLASER, TILE_DEATH})
	{
		SCOPED_TRACE(Front);
		SQuadFixture F;
		F.m_vFront.resize(32 * 32);
		F.m_vFront[33].m_Index = Front;
		F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(56, 56), vec2(58, 58))}});
		F.Init();
		EXPECT_EQ(F.m_Collision.GetFrontCollisionAt(57, 57), Front);
		EXPECT_EQ(F.m_Collision.GetCollisionAt(57, 57), TILE_DEATH);
		EXPECT_TRUE(F.m_Collision.HasDeathAtCorners(vec2(48, 48), vec2(9, -9)));
		for(int Wall : {TILE_SOLID, TILE_NOHOOK, TILE_NOLASER})
		{
			SCOPED_TRACE(Wall);
			F.m_Collision.SetCollisionAt(48, 48, Wall);
			EXPECT_EQ(F.m_Collision.GetCollisionAt(57, 57), Wall);
			EXPECT_EQ(F.m_Collision.HasDeathAtCorners(vec2(48, 48), vec2(-9, -9)), Front == TILE_DEATH);
			EXPECT_EQ(F.m_Collision.EnteredDeathAtRoundedBox(vec2(16, 16), vec2(48, 48), 9.0f), Front == TILE_DEATH);
		}
	}
}

TEST(QmAxiomQuadCollision, PracticeChecksTheFullBoxWhileTheHammerUsesItsOriginalFivePoints)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {120, 0, 0, 0})});
	// 水只擦到角色右边中点。中心、四角、缩小的水锤采样区都不接触水体。
	F.m_vLayers.push_back({"QFr", {MakeQuad(vec2(61, 46), vec2(64, 50), Env)}});
	F.Init();
	const vec2 Center(48, 48), Edge(62, 48);
	const float Size = CCharacterCore::PhysicalSize();
	const int Index = F.m_Collision.GetPureMapIndex(Center);
	ASSERT_EQ(Index, F.m_Collision.GetPureMapIndex(Edge));
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		EXPECT_FALSE(F.m_Collision.HasPenaltyAt(Index, Center));
		EXPECT_EQ(F.m_Collision.HasPenaltyAt(Index, Edge), Time == 0.0);
		EXPECT_FALSE(QmIsWaterHammerPenaltyArea(F.m_Collision, Center));
		QmCollision::CPenaltyArea Area(F.m_Collision, Center, Size * 0.5f);
		EXPECT_EQ(QmPracticeBoxTouchesPenaltyVolume(Center, Size, Area), Time == 0.0);
	}
}

TEST(QmAxiomQuadCollision, PenaltyAreaKeepsPointPrecisionAndRefreshesAfterAnimationRewind)
{
	SQuadFixture F;
	const int Env = F.AddEnvelope(3, {MakePoint(0, {0, 0, 0, 0}), MakePoint(1000, {600, 0, 0, 0})});
	F.m_vLayers.push_back({"QKill", {MakeQuad(vec2(56, 56), vec2(60, 60), Env)}});
	F.Init();
	const vec2 Center(48, 48), Corner(57, 57), Far(357, 57);
	auto Area = F.m_Collision.PrepareQuadPenaltyArea(Center, QmWaterHammer::RADIUS);
	for(double Time : {0.0, 0.5, 0.0})
	{
		SCOPED_TRACE(Time);
		F.m_Collision.SetQmAxiomQuadTime(Time);
		EXPECT_FALSE(Area.HasPenalty(Center));
		EXPECT_EQ(Area.HasPenalty(Corner), Time == 0.0);
		EXPECT_EQ(Area.HasPenalty(Far), Time == 0.5);
		EXPECT_EQ(QmIsWaterHammerPenaltyArea(F.m_Collision, Center), Time == 0.0);
	}
}

TEST(QmAxiomQuadCollision, ConcaveWaterKeepsTheSameDiagonalForDrawingAndPrediction)
{
	SQuadFixture F;
	auto Quad = MakeQuad();
	Quad.m_aPoints[3] = ivec2(f2fx(40), f2fx(40));
	F.m_vLayers.push_back({"QFr", {Quad}});
	F.Init();
	const auto aOrder = qm_axiom::DrawOrder(TILE_FREEZE);
	// 图形接口的两个三角形共用提交的第一个和第四个点。
	EXPECT_EQ(aOrder[0], 1);
	EXPECT_EQ(aOrder[3], 2);
	EXPECT_TRUE(F.m_Collision.HasQmAxiomQuadTile(vec2(46, 46), TILE_FREEZE));
	EXPECT_FALSE(F.m_Collision.HasQmAxiomQuadTile(vec2(50, 50), TILE_FREEZE));
}

TEST(QmAxiomQuadCollision, InterleavedBezierAlphaReachesZeroAtTheKey)
{
	SQuadFixture F;
	CMapItemEnvelope Envelope{};
	Envelope.m_Version = CMapItemEnvelope::VERSION_TEEWORLDS_BEZIER;
	Envelope.m_Channels = 4;
	Envelope.m_NumPoints = 3;
	F.m_vEnvelopes.push_back(Envelope);
	std::array<CEnvPointBezier_upstream, 3> aPoints{};
	static_cast<CEnvPoint &>(aPoints[0]) = MakePoint(0, {1, 1, 1, 1}, CURVETYPE_BEZIER);
	static_cast<CEnvPoint &>(aPoints[1]) = MakePoint(500, {1, 1, 1, 0}, CURVETYPE_STEP);
	static_cast<CEnvPoint &>(aPoints[2]) = MakePoint(1000, {1, 1, 1, 1});
	aPoints[1].m_Bezier.m_aInTangentDeltaY[3] = f2fx(0.5f);
	F.m_Map.AddItem(MAPITEMTYPE_ENVPOINTS, 0, aPoints);
	F.m_vLayers.push_back({"QFr", {MakeQuad(vec2(32, 32), vec2(64, 64), -1, 0)}});
	F.Init();
	F.m_Collision.SetQmAxiomQuadTime(0.49);
	EXPECT_TRUE(F.m_Collision.HasQmAxiomQuadTile(vec2(48, 48), TILE_FREEZE));
	F.m_Collision.SetQmAxiomQuadTime(0.5);
	EXPECT_FALSE(F.m_Collision.HasQmAxiomQuadTile(vec2(48, 48), TILE_FREEZE));
	F.m_Collision.SetQmAxiomQuadTime(1.0);
	EXPECT_TRUE(F.m_Collision.HasQmAxiomQuadTile(vec2(48, 48), TILE_FREEZE));
}
