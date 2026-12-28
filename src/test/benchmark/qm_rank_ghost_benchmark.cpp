// Rank 1 回放清单、demo 校验和查看时间线的生产接口基准。
#include <base/io.h>
#include <base/system.h>

#include <engine/shared/qm_rank_ghost.h>

#include <game/client/components/qmclient/rank_demo_manifest.h>
#include <game/client/components/qmclient/rank_view_timeline.h>

#include <benchmark/benchmark.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
	struct SBenchDirectory
	{
		std::filesystem::path m_Path;
		SBenchDirectory()
		{
			const auto Unique = std::chrono::steady_clock::now().time_since_epoch().count();
			m_Path = std::filesystem::current_path() / "tmp" / "tests" /
				 ("qm_rank_ghost_benchmark_" + std::to_string(static_cast<long long>(Unique)));
			std::error_code Error;
			std::filesystem::create_directories(m_Path, Error);
		}
		~SBenchDirectory()
		{
			std::error_code Error;
			if(!m_Path.empty())
				std::filesystem::remove_all(m_Path, Error);
		}
	};

	const std::filesystem::path &BenchDirectory()
	{
		static SBenchDirectory s_Directory;
		return s_Directory.m_Path;
	}

	std::string TempPath(const char *pSuffix)
	{
		const auto Unique = std::chrono::steady_clock::now().time_since_epoch().count();
		return (BenchDirectory() / ("qm_rank_bench_" + std::to_string(static_cast<long long>(Unique)) + pSuffix)).string();
	}

	void RemoveFile(const std::string &Path)
	{
		std::error_code Error;
		std::filesystem::remove(Path, Error);
	}

	std::string BuildManifest()
	{
		// 10k 条左右、字段接近真实 watchable.jsonl 的负载，避免基准只测空行。
		std::string Manifest;
		Manifest.reserve(300 * 10286);
		for(int Index = 0; Index < 10286; ++Index)
		{
			Manifest += "{\"status\":\"ok\",\"kind\":\"team\",\"map\":\"Benchmark Map ";
			Manifest += std::to_string(Index % 128);
			Manifest += "\",\"names\":[\"PlayerOne\",\"PlayerTwo\",\"PlayerThree\"],\"time\":\"";
			Manifest += std::to_string(100 + Index % 200);
			Manifest += ".50\",\"ts\":";
			Manifest += std::to_string(1700000000LL + Index);
			Manifest += ",\"rank\":1,\"cid\":";
			Manifest += std::to_string(Index % 64);
			Manifest += ",\"team\":3,\"finishers\":[1,2],\"ghosts\":[1,2],\"uuid\":\"00000000-0000-0000-0000-000000000000\",\"rev\":\"benchmarkrev\",\"demo\":\"demo-";
			Manifest += std::to_string(Index);
			Manifest += ".demo.gz\"}\n";
		}
		return Manifest;
	}

	void PutBe32(std::vector<unsigned char> &Data, uint32_t Value)
	{
		Data.push_back(static_cast<unsigned char>(Value >> 24));
		Data.push_back(static_cast<unsigned char>(Value >> 16));
		Data.push_back(static_cast<unsigned char>(Value >> 8));
		Data.push_back(static_cast<unsigned char>(Value));
	}

	std::vector<unsigned char> BuildDemo()
	{
		// 版本 5、无地图数据的合法 demo：40,000 个 tick marker 和短 chunk。
		std::vector<unsigned char> Demo(176, 0);
		memcpy(Demo.data(), "TWDEMO\0", 7);
		Demo[7] = 5;
		memcpy(Demo.data() + 8, "0.6", 3);
		memcpy(Demo.data() + 72, "benchmark", 9);
		memcpy(Demo.data() + 144, "race", 4);
		memcpy(Demo.data() + 156, "2026", 4);
		Demo.insert(Demo.end(), 4 + 64 * 4, 0);
		constexpr int Ticks = 40000;
		Demo.reserve(Demo.size() + Ticks * 7 + 16);
		for(int Index = 0; Index < Ticks; ++Index)
		{
			const unsigned char TickFlags = static_cast<unsigned char>(0x80 | (Index == 0 ? 0x40 : 0));
			Demo.push_back(TickFlags);
			PutBe32(Demo, static_cast<uint32_t>(Index));
			Demo.push_back(static_cast<unsigned char>((2 << 5) | 1));
			Demo.push_back(0xAA);
		}
		return Demo;
	}
}

// 生产 ParseManifest 全路径：FFI 解析 JSONL + 结果拷贝到 C++ SEntry。
static void BM_QmRankManifestParse(benchmark::State &State)
{
	const std::string Manifest = BuildManifest();
	{
		std::vector<qmclient::rank_demo::SEntry> Entries;
		if(!qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries) || Entries.size() != 10286)
		{
			State.SkipWithError("manifest fixture did not parse");
			return;
		}
	}
	for(auto _ : State)
	{
		std::vector<qmclient::rank_demo::SEntry> Entries;
		const bool Parsed = qmclient::rank_demo::ParseManifest(
			reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries);
		benchmark::DoNotOptimize(Entries.size());
		if(!Parsed || Entries.size() != 10286)
		{
			State.SkipWithError("manifest parse failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations() * 10286);
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Manifest.size()));
}
BENCHMARK(BM_QmRankManifestParse)->Unit(benchmark::kMillisecond);

// 生产 Read/WriteViewTimeline 全路径：包含临时文件创建、写出、读回和文件关闭。
static void BM_QmRankViewTimelineRoundTrip(benchmark::State &State)
{
	const std::string Path = TempPath(".qmevt");
	qmclient::rank_ghost::SViewTimeline Timeline;
	for(int Index = 0; Index < 1024; ++Index)
	{
		qmclient::rank_ghost::SViewEvent Event{};
		Event.m_RelTick = Index;
		Event.m_Type = NETEVENTTYPE_SPAWN;
		Timeline.m_vEvents.push_back(Event);
	}
	for(int Index = 0; Index < 4; ++Index)
	{
		qmclient::rank_ghost::SViewSwitchState Switch{};
		Switch.m_RelTick = Index * 100;
		Switch.m_HighestSwitchNumber = 2;
		Switch.m_Team = 7;
		Switch.m_aStatus[0] = 1;
		Timeline.m_vSwitchStates.push_back(Switch);
	}
	for(int Index = 0; Index < 8; ++Index)
	{
		qmclient::rank_ghost::SViewMessage Message{};
		Message.m_RelTick = Index * 50;
		Message.m_Type = qmclient::rank_ghost::EViewMessageType::RACE_TIME;
		Message.m_aData[0] = 1000 + Index;
		Timeline.m_vMessages.push_back(Message);
	}
	{
		qmclient::rank_ghost::SViewTimeline Check;
		IOHANDLE File = io_open(Path.c_str(), IOFLAG_WRITE);
		const bool Written = File != nullptr && qmclient::rank_ghost::WriteViewTimeline(File, Timeline);
		if(File != nullptr)
			io_close(File);
		File = io_open(Path.c_str(), IOFLAG_READ);
		const bool Read = Written && File != nullptr && qmclient::rank_ghost::ReadViewTimeline(File, Check);
		if(File != nullptr)
			io_close(File);
		if(!Read || Check.m_vEvents.size() != Timeline.m_vEvents.size() || Check.m_vSwitchStates.size() != Timeline.m_vSwitchStates.size() || Check.m_vMessages.size() != Timeline.m_vMessages.size())
		{
			RemoveFile(Path);
			State.SkipWithError("timeline fixture did not round-trip");
			return;
		}
	}
	for(auto _ : State)
	{
		IOHANDLE File = io_open(Path.c_str(), IOFLAG_WRITE);
		if(File == nullptr)
		{
			State.SkipWithError("timeline benchmark file could not be opened for writing");
			break;
		}
		const bool Written = qmclient::rank_ghost::WriteViewTimeline(File, Timeline);
		io_close(File);
		File = io_open(Path.c_str(), IOFLAG_READ);
		if(File == nullptr)
		{
			State.SkipWithError("timeline benchmark file could not be opened for reading");
			break;
		}
		qmclient::rank_ghost::SViewTimeline Out;
		const bool Read = Written && qmclient::rank_ghost::ReadViewTimeline(File, Out);
		io_close(File);
		benchmark::DoNotOptimize(Out.m_vEvents.size());
		if(!Read || Out.m_vEvents.size() != Timeline.m_vEvents.size())
		{
			State.SkipWithError("timeline round-trip failed during benchmark");
			break;
		}
	}
	RemoveFile(Path);
	State.SetItemsProcessed(State.iterations() * static_cast<int64_t>(Timeline.m_vEvents.size() + Timeline.m_vSwitchStates.size() + Timeline.m_vMessages.size()));
}
BENCHMARK(BM_QmRankViewTimelineRoundTrip)->Unit(benchmark::kMicrosecond);

// 生产 demo 校验 FFI：读取临时 raw demo 并扫描 header/timeline/chunks。
class QmRankDemoBenchmark : public benchmark::Fixture
{
protected:
	std::string m_Path;
	std::vector<unsigned char> m_Data;
	char m_aError[256] = "";

public:
	void SetUp(const benchmark::State &) override
	{
		m_Path = TempPath(".demo");
		m_Data = BuildDemo();
		std::ofstream File(m_Path, std::ios::binary | std::ios::trunc);
		File.write(reinterpret_cast<const char *>(m_Data.data()), static_cast<std::streamsize>(m_Data.size()));
		File.close();
	}
	void TearDown(const benchmark::State &) override
	{
		RemoveFile(m_Path);
	}
};

BENCHMARK_DEFINE_F(QmRankDemoBenchmark, BM_QmRankDemoValidateRaw)(benchmark::State &State)
{
	if(m_Path.empty() || m_Data.empty() || !qm_rank_demo_validate_or_unpack(m_Path.c_str(), m_aError, sizeof(m_aError)))
	{
		State.SkipWithError("demo fixture is not valid");
		return;
	}
	for(auto _ : State)
	{
		const bool Valid = qm_rank_demo_validate_or_unpack(m_Path.c_str(), m_aError, sizeof(m_aError));
		benchmark::DoNotOptimize(Valid);
		if(!Valid)
		{
			State.SkipWithError("demo validation failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations());
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(m_Data.size()));
}
BENCHMARK_REGISTER_F(QmRankDemoBenchmark, BM_QmRankDemoValidateRaw)->Unit(benchmark::kMicrosecond);
