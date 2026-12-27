// 幽灵轨迹分块容器基准：.gho 加载/录制逐帧追加的生产实现。
#include <game/client/components/qmclient/ghost_extra_data.h>
#include <game/client/components/qmclient/ghost_path.h>
#include <game/client/components/qmclient/rank_replay_seek.h>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace
{
	struct SGhostSample
	{
		int m_X;
		int m_Y;
		int m_VelX;
		int m_VelY;
		int m_Angle;
		int m_Tick;
	};
} // namespace

// 每轮重建容器，计时包含真实的分块扩容与逐项追加，不包含文件 I/O。
static void BM_GhostPathAppend(benchmark::State &State)
{
	const int Samples = State.range(0);
	for(auto _ : State)
	{
		qm_ghost_path::CChunkedPath<SGhostSample> Path;
		for(int i = 0; i < Samples; ++i)
		{
			if(!Path.Add({i, i * 2, 128, -256, 42, i}))
			{
				State.SkipWithError("ghost path allocation failed");
				break;
			}
		}
		benchmark::DoNotOptimize(Path.Size());
		benchmark::DoNotOptimize(Path.Get(Samples - 1));
	}
	State.SetItemsProcessed(State.iterations() * Samples);
}
BENCHMARK(BM_GhostPathAppend)->Arg(1000)->Arg(100000);

// 查看模式每帧都要从 .gho 的 m_Direction 拆出方向与强弱钩字段；
// 固定一次编码，循环内只测生产解码函数，避免把打包成本混进每帧读取。
static void BM_GhostExtraDataDecode(benchmark::State &State)
{
	const int Packed = QmEncodeGhostDirection(1, 37);
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(QmDecodeGhostDirection(Packed));
		benchmark::DoNotOptimize(QmDecodeGhostStrongWeak(Packed));
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_GhostExtraDataDecode);

namespace
{
	using namespace qmclient::rank_ghost;
	using TPath = qm_ghost_path::CChunkedPath<SGhostSample>;

	enum class ELayout
	{
		DISTANT,
		DENSE,
		FROZEN,
		REVERSALS,
		SPARSE,
		TEAM,
	};

	struct SSeekInput
	{
		static constexpr int START = 57000;
		static constexpr vec2 ORIGIN{528, 528};
		struct SMember
		{
			TPath m_Path;
			CTrackIndex m_Index;
		};
		std::vector<SMember> m_vMembers;
		int m_OldTick = 100;
		int m_LastTick = 150000;
		int m_Duration = 160000;
		SSeekContext m_Source;
		CSeekRegion m_Region{ORIGIN, 256, 256, [](int, int) { return true; }};

		static bool Pass(TPath &Path, int Tick, int Direction, bool Sparse)
		{
			const int Step = Sparse ? 16 : 8;
			for(int d = -128; d <= 128; d += Step)
			{
				if(!Path.Add({528 + d * Direction, 528, 0, 0, 0, Tick + d / Step * (Sparse ? 3 : 1)}))
					return false;
			}
			return true;
		}

		static CTrackIndex BuildIndex(const TPath &Path)
		{
			CTrackIndex Index;
			for(int i = 0; i < Path.Size(); ++i)
			{
				const auto *pFrame = Path.Get(i);
				Index.Append(i, pFrame->m_X, pFrame->m_Y, 2);
			}
			return Index;
		}

		bool Prepare(ELayout Layout)
		{
			TPath Source;
			if(!Pass(Source, 10300, 1, false))
				return false;
			m_Source = CaptureSource(Source, BuildIndex(Source), 10000, 300, 400, ORIGIN, [](int, int, int Cp) { return Cp; }).m_Context;
			m_vMembers.resize(Layout == ELayout::TEAM ? 4 : 1);
			for(auto &Member : m_vMembers)
			{
				auto &Path = Member.m_Path;
				if(Layout == ELayout::DISTANT || Layout == ELayout::DENSE || Layout == ELayout::FROZEN)
				{
					// 等长前缀分别为远块、近处小幅移动和中心连续冻结。
					for(int t = 1; t <= 128000; ++t)
					{
						const int X = Layout == ELayout::DISTANT ? 5000 : 528 + (Layout == ELayout::DENSE ? t % 12 : 0);
						const int Y = Layout == ELayout::DISTANT ? 5000 : Layout == ELayout::DENSE ? 552 :
															     528;
						if(!Path.Add({X, Y, 0, 0, 0, START + t}))
							return false;
					}
					m_OldTick = Layout == ELayout::FROZEN ? 1 : 129000;
					if(Layout != ELayout::FROZEN && !Pass(Path, START + m_OldTick, -1, false))
						return false;
					if(!Pass(Path, START + m_LastTick, 1, false))
						return false;
				}
				else
				{
					// 每 100 tick 经过一次，只有最后一次向东。团队共四条独立轨迹。
					const int Count = Layout == ELayout::TEAM ? 512 : 2048;
					m_LastTick = Count * 100;
					m_Duration = m_LastTick + 100;
					for(int t = 100; t <= m_LastTick; t += 100)
						if(!Pass(Path, START + t, t == m_LastTick ? 1 : -1, Layout == ELayout::SPARSE))
							return false;
				}
				Member.m_Index = BuildIndex(Path);
			}
			return m_Source.m_Valid;
		}

		std::pair<int, int> Locate(const SSeekContext &Hint) const
		{
			CSeekSearch Search(m_Region, 2, m_Duration, Hint);
			for(int i = 0; i < static_cast<int>(m_vMembers.size()); ++i)
			{
				const auto &Member = m_vMembers[i];
				Search.ScanTrack(Member.m_Path, Member.m_Index, START, i, i + 1 == static_cast<int>(m_vMembers.size()), [](int, int, int Cp) { return Cp; });
			}
			const int Winner = Search.Best().m_Member;
			return {Winner, Search.ResolveTick(m_vMembers[Winner].m_Path)};
		}

		bool Check() const
		{
			const int Last = static_cast<int>(m_vMembers.size()) - 1;
			return Locate({}) == std::pair{Last, m_OldTick} && Locate(m_Source) == std::pair{Last, m_LastTick};
		}
	};
}

// 单条 128066 帧路径。每轮新建并销毁 AABB 和入块 CP 索引，按帧计数。
static void BM_RankReplaySeekBuildIndex(benchmark::State &State)
{
	SSeekInput Input;
	if(!Input.Prepare(ELayout::DISTANT) || !Input.Check() || Input.m_vMembers[0].m_Index.Blocks().size() != 1001)
	{
		State.SkipWithError("invalid seek index input");
		return;
	}
	const auto &Path = Input.m_vMembers[0].m_Path;
	for(auto _ : State)
	{
		auto Index = SSeekInput::BuildIndex(Path);
		benchmark::DoNotOptimize(Index.Blocks().data());
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations() * Path.Size());
}
BENCHMARK(BM_RankReplaySeekBuildIndex);

// 每轮从空结果定位一次。路径、CP 地图替身、索引、固定连通域和点击快照均在计时外准备。
static void BM_RankReplaySeek(benchmark::State &State, ELayout Layout)
{
	SSeekInput Input;
	if(!Input.Prepare(Layout) || !Input.Check())
	{
		State.SkipWithError("unexpected replay member or tick");
		return;
	}
	const auto Hint = State.range(0) ? Input.m_Source : SSeekContext{};
	for(auto _ : State)
	{
		auto Result = Input.Locate(Hint);
		benchmark::DoNotOptimize(Result);
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK_CAPTURE(BM_RankReplaySeek, Distant, ELayout::DISTANT)->ArgName("hint")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(BM_RankReplaySeek, Dense, ELayout::DENSE)->ArgName("hint")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(BM_RankReplaySeek, Frozen, ELayout::FROZEN)->ArgName("hint")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(BM_RankReplaySeek, Reversals, ELayout::REVERSALS)->ArgName("hint")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(BM_RankReplaySeek, Sparse, ELayout::SPARSE)->ArgName("hint")->Arg(0)->Arg(1);
BENCHMARK_CAPTURE(BM_RankReplaySeek, Team, ELayout::TEAM)->ArgName("hint")->Arg(0)->Arg(1);
