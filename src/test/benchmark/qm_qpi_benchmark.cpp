#include <game/client/prediction/qpi_clock.h>
#include <game/gamecore.h>

#include <benchmark/benchmark.h>

#include <optional>

// 每轮推进一拍，计入关联历史写入、同拍快照确认和提前量发布。首轮在计时前验证样本可用。
static void BM_QpiConfirm(benchmark::State &State)
{
	const int Peers = static_cast<int>(State.range(0));
	CQpiClock Clock;
	Clock.Bind(0, 0, 100);
	SQpiOutcome Local{}, Peer{};
	Local.m_HookedPlayer = Peers ? 1 : -1;
	Local.m_HookState = Peers ? HOOK_GRABBED : HOOK_IDLE;
	Peer.m_HookedPlayer = -1;
	int Tick = 100;
	const auto Step = [&] {
		++Tick;
		Local.m_X = Tick;
		Peer.m_VelX = (Tick % 2 ? 1 : -1) * 256;
		if(!Clock.Record(Tick, [&] { return Local; }))
			return false;
		for(int Id = 1; Id <= Peers; ++Id)
			Clock.RecordPeer(Tick, Id, Peer);
		Clock.ObserveArrival(0, Tick, 10);
		const bool Compared = Clock.Confirm(Tick, [&](int Id) { return std::optional{Id ? Peer : Local}; });
		Clock.Publish(Tick, 0.0f);
		return Compared;
	};
	if(!Step() || Clock.Lead(1.0f) != 1.0f)
	{
		State.SkipWithError("QPI did not confirm an exact tick");
		return;
	}
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(Clock);
		bool Compared = Step();
		benchmark::DoNotOptimize(Compared);
		auto Lead = Clock.Lead(0.5f);
		benchmark::DoNotOptimize(Lead);
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_QpiConfirm)->Arg(0)->Arg(1)->Arg(8)->Arg(MAX_CLIENTS - 1);
