// 地图加载与物理碰撞微基准：直接调用生产实现（CMap::Load / CLayers / CCollision / CCharacterCore）。
// 计时范围在每个 case 头注释与 State 循环旁注明；冷路径（每次重建整套）与稳态路径（已加载后查询/tick）
// 分别注册，参数只用于同一职责的规模组合。
#include <engine/server/server.h>
#include <engine/shared/config.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/layers.h>
#include <game/mapitems.h>
#include <game/teamscore.h>

#include <benchmark/benchmark.h>

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

// 地图加载冷路径：每次从 DataFile 重新 Load + CLayers 初始化 + CCollision 初始化，
// 计入释放成本（Unload），不含纹理上传与渲染。dm1 为小图、Tutorial 为大图两档。
static void BM_MapLoadLayersCollision(benchmark::State &State)
{
	const char *pMapName = State.range(0) ? "maps/Tutorial.map" : "maps/dm1.map";
	const char *apArgs[] = {DDNET_TEST_SOURCE_DIR "/qm-benchmarks"};
	auto pStorage = CreateTempStorage(DDNET_TEST_SOURCE_DIR "/data", 1, apArgs);
	CMap CheckMap(pStorage.get());
	if(!CheckMap.Load(pMapName, IStorage::TYPE_ALL))
	{
		State.SkipWithError("map load failed");
		return;
	}
	CLayers CheckLayers;
	CheckLayers.Init(&CheckMap, false);
	CCollision CheckCollision;
	CheckCollision.Init(&CheckLayers);
	if(CheckCollision.GetWidth() <= 0)
	{
		State.SkipWithError("collision init failed");
		return;
	}
	for(auto _ : State)
	{
		State.PauseTiming();
		CMap Map(pStorage.get());
		CLayers Layers;
		CCollision Collision;
		State.ResumeTiming();
		benchmark::DoNotOptimize(Map.Load(pMapName, IStorage::TYPE_ALL));
		Layers.Init(&Map, false);
		Collision.Init(&Layers);
		benchmark::DoNotOptimize(Collision.GetWidth());
		benchmark::DoNotOptimize(Collision.GetHeight());
		State.PauseTiming();
		Layers.Unload();
		Map.Unload();
		State.ResumeTiming();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_MapLoadLayersCollision)->Arg(0)->Arg(1);

// 稳态物理 tick：对已加载碰撞跑 CCharacterCore::Tick（走生产物理步进，含碰撞求解）。
// 每轮迭代把角色位置/速度复位到通道起点，避免长时间漂移后撞墙空转。
static void BM_CharacterCoreTick(benchmark::State &State)
{
	const char *apArgs[] = {DDNET_TEST_SOURCE_DIR "/qm-benchmarks"};
	auto pStorage = CreateTempStorage(DDNET_TEST_SOURCE_DIR "/data", 1, apArgs);
	CMap Map(pStorage.get());
	if(!Map.Load("maps/dm1.map", IStorage::TYPE_ALL))
	{
		State.SkipWithError("map load failed");
		return;
	}
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CWorldCore World;
	CTuningParams Tuning;
	CCharacterCore Core;
	Core.Init(&World, &Collision, nullptr);
	Core.Reset();
	const vec2 StartPos = vec2(32.0f * 8.0f, 32.0f * 8.0f);
	Core.m_Pos = StartPos;
	Core.m_Vel = vec2(6.0f, 0.0f);
	Core.m_Input.m_Direction = 1;
	Core.m_Input.m_Jump = 0;
	Core.m_Input.m_Hook = 0;
	Core.m_Input.m_TargetX = 1;
	Core.m_Input.m_TargetY = 0;
	for(auto _ : State)
	{
		State.PauseTiming();
		Core.m_Pos = StartPos;
		Core.m_Vel = vec2(6.0f, 0.0f);
		State.ResumeTiming();
		Core.Tick(true);
		benchmark::DoNotOptimize(Core.m_Pos.x);
		benchmark::DoNotOptimize(Core.m_Vel.y);
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_CharacterCoreTick);

// 稳态碰撞查询：对已加载地图批量做 IntersectLine 查询（钩索/射线热路径）。坐标按 32 单位一格写死（地图格尺寸），见 collision.cpp。
// 端点按 iteration 索引轮换，避免缓存命中单条结果。
static void BM_CollisionIntersectLine(benchmark::State &State)
{
	const char *apArgs[] = {DDNET_TEST_SOURCE_DIR "/qm-benchmarks"};
	auto pStorage = CreateTempStorage(DDNET_TEST_SOURCE_DIR "/data", 1, apArgs);
	CMap Map(pStorage.get());
	if(!Map.Load("maps/dm1.map", IStorage::TYPE_ALL))
	{
		State.SkipWithError("map load failed");
		return;
	}
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	const int Count = static_cast<int>(State.range(0));
	vec2 aFrom[64], aTo[64];
	for(int i = 0; i < Count; i++)
	{
		aFrom[i] = vec2(32.0f * (2.0f + i * 0.5f), 32.0f * 4.0f);
		aTo[i] = vec2(32.0f * (20.0f - i * 0.25f), 32.0f * 12.0f);
	}
	for(auto _ : State)
	{
		for(int i = 0; i < Count; i++)
		{
			vec2 Intersection;
			vec2 BeforeCollision;
			benchmark::DoNotOptimize(Collision.IntersectLine(aFrom[i], aTo[i], &Intersection, &BeforeCollision));
			benchmark::DoNotOptimize(Intersection.x);
		}
	}
	State.SetItemsProcessed(State.iterations() * Count);
}
BENCHMARK(BM_CollisionIntersectLine)->Arg(1)->Arg(16)->Arg(64);

namespace
{
	// 空场地隔离玩家间碰撞。按编号排成每行八人的队列，间距决定是否会接触。
	struct SCharacterCrowd
	{
		CWorldCore m_World;
		CCollision m_Collision;
		CTeamsCore m_Teams;
		std::array<CCharacterCore, MAX_CLIENTS> m_aPlayers{};
		std::array<vec2, MAX_CLIENTS> m_aStarts{};
		int m_Count;

		SCharacterCrowd(int Count, int Spacing) :
			m_Count(Count)
		{
			for(int i = 0; i < Count; ++i)
			{
				CCharacterCore &Core = m_aPlayers[i];
				Core.Init(&m_World, &m_Collision, &m_Teams);
				Core.Reset();
				Core.m_Id = i;
				m_Teams.Team(i, TEAM_FLOCK);
				m_World.m_apCharacters[i] = &Core;
				m_aStarts[i] = vec2((i % 8) * Spacing, (i / 8) * Spacing);
			}
		}

		void ResetKinematics(float Speed)
		{
			for(int i = 0; i < m_Count; ++i)
			{
				m_aPlayers[i].m_Pos = m_aStarts[i];
				m_aPlayers[i].m_Vel = vec2(0, Speed);
			}
		}
	};
}

// 每轮计入所有角色的位置和速度复位、一次延后物理步进，不含建场。间距 32 时有推力，96 时彼此分离。
static void BM_CharacterCoreTickDeferredCrowd(benchmark::State &State)
{
	const int Count = static_cast<int>(State.range(0));
	const int Spacing = static_cast<int>(State.range(1));
	auto pCrowd = std::make_unique<SCharacterCrowd>(Count, Spacing);
	pCrowd->ResetKinematics(6.0f);
	pCrowd->m_aPlayers[0].TickDeferred();
	if((pCrowd->m_aPlayers[0].m_Vel.x < 0.0f) != (Spacing == 32))
	{
		State.SkipWithError("unexpected contact in deferred tick");
		return;
	}
	for(auto _ : State)
	{
		pCrowd->ResetKinematics(6.0f);
		for(int i = 0; i < Count; ++i)
			pCrowd->m_aPlayers[i].TickDeferred();
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations() * Count);
}
BENCHMARK(BM_CharacterCoreTickDeferredCrowd)
	->Args({1, 96})
	->Args({16, 96})
	->Args({64, 96})
	->Args({128, 96})
	->Args({64, 32})
	->Args({128, 32})
	->ArgNames({"players", "spacing"});

// 每轮计入所有角色的位置和速度复位、一次移动。下落速度 6 或 63，覆盖短距离、快速穿越和无接触路径。
static void BM_CharacterCoreMoveCrowd(benchmark::State &State)
{
	const int Count = static_cast<int>(State.range(0));
	const int Spacing = static_cast<int>(State.range(1));
	const float Speed = static_cast<float>(State.range(2));
	auto pCrowd = std::make_unique<SCharacterCrowd>(Count, Spacing);
	pCrowd->ResetKinematics(Speed);
	pCrowd->m_aPlayers[0].Move();
	const float Travel = pCrowd->m_aPlayers[0].m_Pos.y;
	if(!(Travel > 0.0f) || ((Travel < Speed - 0.5f) != (Spacing == 32)))
	{
		State.SkipWithError("unexpected travel in player movement");
		return;
	}
	for(auto _ : State)
	{
		pCrowd->ResetKinematics(Speed);
		for(int i = 0; i < Count; ++i)
			pCrowd->m_aPlayers[i].Move();
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations() * Count);
}
BENCHMARK(BM_CharacterCoreMoveCrowd)
	->Args({1, 96, 6})
	->Args({16, 96, 6})
	->Args({64, 96, 6})
	->Args({128, 96, 6})
	->Args({64, 32, 6})
	->Args({128, 32, 6})
	->Args({64, 96, 63})
	->Args({64, 32, 63})
	->ArgNames({"players", "spacing", "speed"});
