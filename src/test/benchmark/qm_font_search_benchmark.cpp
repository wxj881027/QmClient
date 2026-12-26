// 固定字体列表，分别计量输入变化时过滤和查询未变时的缓存路径；不读系统目录。
#include <engine/client/qm_font_face_registry.h>
#include <engine/client/qm_font_scan_job.h>

#include <game/client/QmUi/QmDropdown.h>

#include <benchmark/benchmark.h>

#include <string>
#include <vector>

// 每轮从空目录开始逐个发布字体面，包含目录构建和销毁。每四个面同族，文件枚举与解码不计时。
static void FontFamiliesIncrementalPublish(benchmark::State &State)
{
	const auto Count = static_cast<size_t>(State.range(0));
	std::vector<FT_FaceRec> vStorage(Count);
	std::vector<std::string> vFamilies(Count);
	std::vector<FT_Face> vFaces;
	vFaces.reserve(Count);
	for(size_t i = 0; i < Count; ++i)
		vFamilies[i] = "Benchmark-Family-" + std::to_string(i / 4);
	const auto Family = [&](FT_Face Face) { return vFamilies[Face - vStorage.data()].c_str(); };
	const auto Publish = [&](CQmFontFamilyList &List) {
		vFaces.clear();
		for(auto &Face : vStorage)
		{
			vFaces.push_back(&Face);
			List.Append(vFaces, Family);
		}
	};
	{
		CQmFontFamilyList List;
		Publish(List);
		if(List.Names().size() != Count / 4 || List.Names().front() != "Benchmark Family 0")
		{
			State.SkipWithError("Font family publication precheck failed");
			return;
		}
	}
	for(auto _ : State)
	{
		CQmFontFamilyList List;
		Publish(List);
		benchmark::DoNotOptimize(List.Names().data());
		benchmark::DoNotOptimize(List.Names().size());
	}
	State.SetItemsProcessed(State.iterations() * State.range(0));
}
BENCHMARK(FontFamiliesIncrementalPublish)->Arg(32)->Arg(512)->Arg(2048);

static void FontSearchFilter(benchmark::State &State)
{
	std::vector<std::string> vNames;
	for(int Index = 0; Index < State.range(0); ++Index)
		vNames.push_back("Font " + std::to_string(Index));
	CQmDropdownSearch Search;
	if(!Search.Update(vNames, "Font") || Search.Indices().size() != vNames.size())
	{
		State.SkipWithError("Font filter precheck failed");
		return;
	}
	bool Toggle = false;
	for(auto _ : State)
	{
		Toggle = !Toggle;
		benchmark::DoNotOptimize(Search.Update(vNames, Toggle ? "Font 1" : "Font 2"));
		benchmark::DoNotOptimize(Search.Indices().size());
	}
	State.SetItemsProcessed(State.iterations() * vNames.size());
}

static void FontSearchCached(benchmark::State &State)
{
	std::vector<std::string> vNames;
	for(int Index = 0; Index < State.range(0); ++Index)
		vNames.push_back("Font " + std::to_string(Index));
	CQmDropdownSearch Search;
	Search.Update(vNames, "Font 1");
	if(Search.Update(vNames, "Font 1"))
	{
		State.SkipWithError("Font search cache precheck failed");
		return;
	}
	for(auto _ : State)
		benchmark::DoNotOptimize(Search.Update(vNames, "Font 1"));
	State.SetItemsProcessed(State.iterations());
}

BENCHMARK(FontSearchFilter)->Arg(32)->Arg(512)->Arg(2048);
BENCHMARK(FontSearchCached)->Arg(32)->Arg(512)->Arg(2048);

// 在途扫描的逐帧查询成本；任务尚未运行，查询不得执行枚举或读取。
static void FontScanPendingPoll(benchmark::State &State)
{
	int Reads = 0;
	CQmFontScanJob Job([](const auto &) { return std::vector<std::string>{"font.ttf"}; }, [&](const char *, void **, unsigned *) {
		++Reads;
		return false; });
	CQmFontScanJob::SFile File;
	if(Job.TakeNext(File) || Job.Exhausted() || Reads != 0)
	{
		State.SkipWithError("Pending scan published or read a file");
		return;
	}
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(Job.TakeNext(File));
		benchmark::DoNotOptimize(Job.Exhausted());
	}
	State.SetItemsProcessed(State.iterations());
}

BENCHMARK(FontScanPendingPoll);
