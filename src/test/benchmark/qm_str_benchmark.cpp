// qm_str_benchmark.cpp：项目字符串格式化与查找热路径微基准（Google Benchmark）
// 运行方式：配置时加 -DDOWNLOAD_BENCHMARK=ON，然后构建 run_cxx_benchmarks 目标
// 注意：本文件不进 testrunner（不是单元测试），由 CMakeLists 的 qm-benchmarks 目标单独编译
#include <base/system.h>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <cstdio>
#include <string>

// main / IsInterrupted 桩统一在 qm_benchmark_main.cpp 提供

// 项目封装的 str_format（日志/控制台输出热路径）
static void BM_StrFormat(benchmark::State &State)
{
	char aBuf[256];
	for(auto _ : State)
	{
		str_format(aBuf, sizeof(aBuf), "player %s killed %s with weapon %d at (%d, %d)",
			"chen", "death", 42, -1024, 512);
		benchmark::DoNotOptimize(aBuf);
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_StrFormat);

// 标准 snprintf 对照组，量化 str_format 封装自身的开销
static void BM_Snprintf(benchmark::State &State)
{
	char aBuf[256];
	for(auto _ : State)
	{
		snprintf(aBuf, sizeof(aBuf), "player %s killed %s with weapon %d at (%d, %d)",
			"chen", "death", 42, -1024, 512);
		benchmark::DoNotOptimize(aBuf);
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_Snprintf);

// 模拟服务器与地图名称。每轮在同一个已准备好的混合文本中查找一次，分别测量末尾命中与未命中。
static void RunUtf8Search(benchmark::State &State, const char *pNeedle, bool Match)
{
	std::string Text;
	for(int i = 0; i < State.range(0); ++i)
		Text += "DDNet 北京 · Challenge #01 ";
	const size_t MatchOffset = Text.size();
	Text += "Kobra";
	const char *pEnd = nullptr;
	const char *pFound = str_utf8_find_nocase(Text.c_str(), pNeedle, &pEnd);
	if(pFound != (Match ? Text.c_str() + MatchOffset : nullptr) || pEnd != (Match ? Text.c_str() + Text.size() : nullptr))
	{
		State.SkipWithError("Unexpected UTF-8 search bounds");
		return;
	}
	for(auto _ : State)
	{
		pFound = str_utf8_find_nocase(Text.c_str(), pNeedle, &pEnd);
		benchmark::DoNotOptimize(pFound);
		benchmark::DoNotOptimize(pEnd);
	}
	State.SetItemsProcessed(State.iterations());
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Text.size()));
}

static void BM_StrUtf8FindNocaseTail(benchmark::State &State)
{
	RunUtf8Search(State, "KOBRA", true);
}
BENCHMARK(BM_StrUtf8FindNocaseTail)->Arg(1)->Arg(4);

static void BM_StrUtf8FindNocaseMissing(benchmark::State &State)
{
	RunUtf8Search(State, "challenges", false);
}
BENCHMARK(BM_StrUtf8FindNocaseMissing)->Arg(1)->Arg(4);
