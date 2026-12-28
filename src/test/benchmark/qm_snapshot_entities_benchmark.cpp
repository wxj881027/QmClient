#include <game/client/components/qmclient/snapshot_entities.h>

#include <benchmark/benchmark.h>

#include <vector>

// 对同样的实体输入，分别测量发布后两次独立收集、以及同次发布内复用的 CPU 成本。
// 只涉及已解码快照项的筛选、排序、扩展关联及死亡标记，不包括网络、解包和渲染。
static void BM_QmSnapshotEntities(benchmark::State &State)
{
	const int Count = (int)State.range(0);
	const bool Separate = State.range(1) != 0;
	std::vector<CNetObj_Projectile> vProjectiles(Count);
	std::vector<CNetObj_EntityEx> vExtensions(Count);
	std::vector<IClient::CSnapItem> vItems;
	for(int i = 0; i < Count; ++i)
	{
		const int Id = i * 137 % Count;
		vItems.push_back({NETOBJTYPE_PROJECTILE, Id, &vProjectiles[Id], sizeof(CNetObj_Projectile)});
		vItems.push_back({NETOBJTYPE_ENTITYEX, i, &vExtensions[i], sizeof(CNetObj_EntityEx)});
	}
	CNetEvent_Death Death{};
	Death.m_ClientId = 7;
	vItems.push_back({NETEVENTTYPE_DEATH, 0, &Death, sizeof(Death)});
	const CQmSnapshotEntities::SView View{0, IClient::STATE_ONLINE, (int)vItems.size(), vItems.front().m_pData};
	const auto ItemAt = [&](int Index) { return vItems[Index]; };
	CQmSnapshotEntities Cache;
	Cache.Collect(View, ItemAt);
	if(Cache.Entities().size() != vProjectiles.size() || Cache.Entities().back().m_pDataEx != &vExtensions.back() || !Cache.Deaths(View, ItemAt)[7])
	{
		State.SkipWithError("Snapshot entity association failed");
		return;
	}
	for(auto _ : State)
	{
		Cache.Reset();
		Cache.Collect(View, ItemAt);
		auto Deaths = Cache.Deaths(View, ItemAt);
		benchmark::DoNotOptimize(Deaths);
		if(Separate)
			Cache.Reset();
		Cache.Collect(View, ItemAt);
		benchmark::DoNotOptimize(Cache.Entities().data());
		benchmark::ClobberMemory();
	}
}
BENCHMARK(BM_QmSnapshotEntities)->ArgsProduct({{32, 256, 2048}, {0, 1}});
