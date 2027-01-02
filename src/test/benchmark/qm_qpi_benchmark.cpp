#include <game/client/prediction/qpi_clock.h>
#include <game/client/prediction/qpi_frame.h>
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

// 每轮发布一拍，计入候选判断、时间推进和端点提取。两组使用同一批角色、同样的相向移动。
// 初始化与状态预检不计时。全部角色都在一钩以内，大规模用例测量密集场景的开销。
template<bool Align>
static void BM_QpiApproach(benchmark::State &State)
{
	const int Count = static_cast<int>(State.range(0));
	CQpiFrame Frame;
	CCharacterCore Local{};
	CCharacterCore Peer{};
	Local.Reset();
	Peer.Reset();
	int Tick = 100;
	const auto Publish = [&] {
		++Tick;
		Frame.Begin(Tick, 0);
		Frame.Track(0, -1, -1, -1, -1, -1);
		for(int Id = 1; Id <= Count; ++Id)
		{
			Frame.Track(Id, -1, -1, -1, -1, -1);
			if constexpr(Align)
			{
				Peer.m_Pos = vec2(180.f, static_cast<float>(Id % 100));
				Frame.Approach(Id, Local, vec2(-4, 0), Peer, Peer.m_Pos + vec2(4, 0));
			}
		}
		Frame.Publish(Tick, 0, false, [&](int Id, auto &Out) {
			(Id == 0 ? Local : Peer).Write(&Out.m_Core);
		});
	};
	for(int i = 0; i < 10; ++i)
		Publish();
	const auto View = Frame.Select(Count, false);
	if((View.m_pCharacter != nullptr) != (Align || !Count) || (Count && View.Linked()))
	{
		State.SkipWithError("QPI approach selected an unexpected contact");
		return;
	}
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(Frame);
		Publish();
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK_TEMPLATE(BM_QpiApproach, false)->Arg(0)->Arg(1)->Arg(8)->Arg(MAX_CLIENTS - 1);
BENCHMARK_TEMPLATE(BM_QpiApproach, true)->Arg(0)->Arg(1)->Arg(8)->Arg(MAX_CLIENTS - 1);

// 六拍的网络窗口内，多次收到新输入时复用已经模拟的结果。两组只切换重演证据的采集与确认。
template<bool Verify>
static void BM_QpiReplayPull(benchmark::State &State)
{
	const int Replays = static_cast<int>(State.range(0));
	CQpiClock Clock;
	Clock.Bind(0, 0, 100);
	SQpiOutcome Local{}, Peer{};
	Local.m_HookedPlayer = 1;
	Local.m_HookState = HOOK_GRABBED;
	Peer.m_HookedPlayer = -1;
	const CClientIdSet Attached;
	int Tick = 100;
	const auto Step = [&] {
		++Tick;
		Local.m_X = Tick;
		Clock.Record(Tick, [&] { return Local; });
		Clock.RecordPeer(Tick, 1, Peer);
		for(int i = 0; i < Replays; ++i)
		{
			Local.m_X += 2;
			if constexpr(Verify)
				Clock.ReplayPull(Tick, 1, Attached, [&] { return Local; });
			benchmark::DoNotOptimize(Local);
			benchmark::ClobberMemory();
		}
		Clock.ObserveArrival(0, Tick, 10);
		Clock.Publish(Tick + 6, 0.f);
		return Clock.Confirm(Tick, [&](int Id) { return std::optional{Id ? Peer : Local}; });
	};
	if(!Step() || !Step() || Clock.Lead(1.f) >= 1.f)
	{
		State.SkipWithError("QPI failed to retain initial prediction risk");
		return;
	}
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(Clock);
		bool Compared = Step();
		benchmark::DoNotOptimize(Compared);
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK_TEMPLATE(BM_QpiReplayPull, false)->Arg(1)->Arg(6);
BENCHMARK_TEMPLATE(BM_QpiReplayPull, true)->Arg(1)->Arg(6);
