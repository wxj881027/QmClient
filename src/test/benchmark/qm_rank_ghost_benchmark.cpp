// Rank 1 回放清单、缓存、下载策略、ghost/时间线编解码与查看时间线的生产接口基准。
#include <base/hash.h>
#include <base/io.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/shared/qm_rank_ghost.h>

#include <game/client/components/qmclient/rank_demo_cache.h>
#include <game/client/components/qmclient/rank_demo_manifest.h>
#include <game/client/components/qmclient/rank_view_timeline.h>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
	uint64_t NextBenchSequence()
	{
		static std::atomic<uint64_t> s_Sequence{0};
		return s_Sequence.fetch_add(1, std::memory_order_relaxed);
	}

	std::string BenchUniqueId()
	{
		const auto Now = std::chrono::steady_clock::now().time_since_epoch().count();
		return std::to_string(static_cast<long long>(Now)) + "_" + std::to_string(pid()) + "_" + std::to_string(NextBenchSequence());
	}

	// 每进程隔离目录：时间戳 + PID + 原子序号，避免并发进程或同刻调用互相覆盖。
	// 正常退出（含 SkipWithError / 提前 return / 异常展开）由静态析构清理；
	// 进程被强杀或崩溃时无法执行析构，因此目录严格限定在 tmp/tests 下，不污染其他路径。
	struct SBenchDirectory
	{
		std::filesystem::path m_Path;
		bool m_Created = false;
		SBenchDirectory()
		{
			m_Path = std::filesystem::current_path() / "tmp" / "tests" / ("qm_rank_ghost_benchmark_" + BenchUniqueId());
			std::error_code Error;
			std::filesystem::create_directories(m_Path, Error);
			std::error_code CheckError;
			m_Created = !Error && std::filesystem::is_directory(m_Path, CheckError) && !CheckError;
		}
		~SBenchDirectory()
		{
			std::error_code Error;
			if(m_Created && !m_Path.empty())
				std::filesystem::remove_all(m_Path, Error);
		}
	};

	SBenchDirectory &BenchDirectoryState()
	{
		static SBenchDirectory s_Directory;
		return s_Directory;
	}

	const std::filesystem::path &BenchDirectory()
	{
		return BenchDirectoryState().m_Path;
	}

	bool BenchDirectoryReady()
	{
		return BenchDirectoryState().m_Created;
	}

	bool EnsureBenchDirectory(benchmark::State &State)
	{
		if(BenchDirectoryReady())
			return true;
		State.SkipWithError("isolated benchmark directory could not be created");
		return false;
	}

	std::string TempPath(const char *pSuffix)
	{
		return (BenchDirectory() / ("qm_rank_bench_" + BenchUniqueId() + pSuffix)).string();
	}

	void RemoveFile(const std::string &Path)
	{
		std::error_code Error;
		std::filesystem::remove(Path, Error);
	}

	// 临时文件守卫：提前返回或异常展开时也会删除文件，不依赖调用方手工收尾。
	struct STempFile
	{
		std::string m_Path;
		STempFile() = default;
		explicit STempFile(std::string Path) : m_Path(std::move(Path)) {}
		STempFile(const STempFile &) = delete;
		STempFile &operator=(const STempFile &) = delete;
		STempFile(STempFile &&Other) noexcept : m_Path(std::move(Other.m_Path)) { Other.m_Path.clear(); }
		STempFile &operator=(STempFile &&Other) noexcept
		{
			if(this != &Other)
			{
				Reset();
				m_Path = std::move(Other.m_Path);
				Other.m_Path.clear();
			}
			return *this;
		}
		~STempFile() { Reset(); }
		void Reset()
		{
			if(!m_Path.empty())
			{
				RemoveFile(m_Path);
				m_Path.clear();
			}
		}
	};

	bool WriteBinaryFile(const std::string &Path, const void *pData, size_t Size)
	{
		std::ofstream File(Path, std::ios::binary | std::ios::trunc);
		if(!File.is_open())
			return false;
		if(Size != 0)
			File.write(static_cast<const char *>(pData), static_cast<std::streamsize>(Size));
		File.close();
		return !File.fail();
	}

	std::string BuildManifest(int Entries)
	{
		// 字段接近真实 watchable.jsonl 的记录；10286 条约 3MB，50000 条约 14.5MB（接近 16MB 上限）。
		std::string Manifest;
		Manifest.reserve(static_cast<size_t>(Entries) * 300);
		for(int Index = 0; Index < Entries; ++Index)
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

	void PutBe32At(std::vector<unsigned char> &Data, size_t Offset, uint32_t Value)
	{
		Data[Offset] = static_cast<unsigned char>(Value >> 24);
		Data[Offset + 1] = static_cast<unsigned char>(Value >> 16);
		Data[Offset + 2] = static_cast<unsigned char>(Value >> 8);
		Data[Offset + 3] = static_cast<unsigned char>(Value);
	}

	void PutLe32(unsigned char *pData, int32_t Value)
	{
		pData[0] = static_cast<unsigned char>(Value);
		pData[1] = static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 8);
		pData[2] = static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 16);
		pData[3] = static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 24);
	}

	void AppendLe32(std::vector<unsigned char> &Data, int32_t Value)
	{
		Data.push_back(static_cast<unsigned char>(Value));
		Data.push_back(static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 8));
		Data.push_back(static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 16));
		Data.push_back(static_cast<unsigned char>(static_cast<uint32_t>(Value) >> 24));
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

	void BuildTimeline(qmclient::rank_ghost::SViewTimeline &Timeline, int EventCount)
	{
		Timeline = {};
		if(EventCount <= 0)
			return;
		Timeline.m_vEvents.reserve(static_cast<size_t>(EventCount));
		for(int Index = 0; Index < EventCount; ++Index)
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
	}

	// 旧版 QMGHEVT2：没有 switch 记录里的 team 字段，读回时 team 应按 -1 处理。
	std::vector<unsigned char> BuildLegacyViewTimeline()
	{
		constexpr int Events = 1024;
		constexpr int Switches = 4;
		constexpr int Messages = 8;
		std::vector<unsigned char> Data;
		Data.reserve(8 + 4 + Events * 20 + 4 + Switches * 44 + 4 + Messages * 28);
		const unsigned char aMagic[8] = {'Q', 'M', 'G', 'H', 'E', 'V', 'T', '2'};
		Data.insert(Data.end(), aMagic, aMagic + 8);

		AppendLe32(Data, Events);
		for(int Index = 0; Index < Events; ++Index)
		{
			AppendLe32(Data, Index);
			AppendLe32(Data, NETEVENTTYPE_SPAWN);
			AppendLe32(Data, 0);
			AppendLe32(Data, 0);
			AppendLe32(Data, 0);
		}
		AppendLe32(Data, Switches);
		for(int Index = 0; Index < Switches; ++Index)
		{
			AppendLe32(Data, Index * 100);
			AppendLe32(Data, 2);
			for(int Status = 0; Status < 8; ++Status)
				AppendLe32(Data, Status == 0 ? 1 : 0);
		}
		AppendLe32(Data, Messages);
		for(int Index = 0; Index < Messages; ++Index)
		{
			AppendLe32(Data, Index * 50);
			AppendLe32(Data, 1); // EViewMessageType::RACE_TIME
			AppendLe32(Data, 1000 + Index);
			for(int Word = 1; Word < 5; ++Word)
				AppendLe32(Data, 0);
		}
		return Data;
	}

	bool PrepareManifestCacheFiles(const std::string &ManifestPath, const std::string &MetaPath, int Entries, bool TrustedMeta, size_t &OutBytes)
	{
		const std::string Manifest = BuildManifest(Entries);
		if(!WriteBinaryFile(ManifestPath, Manifest.data(), Manifest.size()))
			return false;
		if(TrustedMeta)
		{
			const SHA256_DIGEST Digest = sha256(Manifest.data(), Manifest.size());
			char aMeta[256];
			if(!qmclient::rank_demo::FormatManifestMeta(1700000000LL, Digest, aMeta, sizeof(aMeta)))
				return false;
			if(!WriteBinaryFile(MetaPath, aMeta, strlen(aMeta)))
				return false;
		}
		else
		{
			// 旧缓存只有 watchable.jsonl，没有元数据文件。
			RemoveFile(MetaPath);
		}
		OutBytes = Manifest.size();
		return true;
	}

	void RunManifestCacheLoad(benchmark::State &State, bool TrustedMeta)
	{
		if(!EnsureBenchDirectory(State))
			return;
		constexpr int Entries = 10286;
		STempFile ManifestFile(TempPath(".jsonl"));
		STempFile MetaFile(TempPath(".meta"));
		size_t Bytes = 0;
		if(!PrepareManifestCacheFiles(ManifestFile.m_Path, MetaFile.m_Path, Entries, TrustedMeta, Bytes))
		{
			State.SkipWithError("manifest cache fixture could not be written");
			return;
		}
		{
			qmclient::rank_demo::SManifestCacheData Check;
			if(!qmclient::rank_demo::LoadManifestCache(ManifestFile.m_Path.c_str(), MetaFile.m_Path.c_str(), Check) ||
				Check.m_vEntries.size() != static_cast<size_t>(Entries) || Check.m_HasRemoteLastModified != TrustedMeta)
			{
				State.SkipWithError("manifest cache fixture did not load as expected");
				return;
			}
		}
		for(auto _ : State)
		{
			qmclient::rank_demo::SManifestCacheData Cache;
			const bool Loaded = qmclient::rank_demo::LoadManifestCache(
				ManifestFile.m_Path.c_str(), MetaFile.m_Path.c_str(), Cache);
			benchmark::DoNotOptimize(Cache.m_vEntries.size());
			benchmark::DoNotOptimize(static_cast<int>(Cache.m_HasRemoteLastModified));
			if(!Loaded || Cache.m_vEntries.size() != static_cast<size_t>(Entries))
			{
				State.SkipWithError("manifest cache load failed during benchmark");
				break;
			}
		}
		State.SetItemsProcessed(State.iterations() * Entries);
		State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Bytes));
	}

	std::vector<unsigned char> BuildGhostRawItems(int StartIndex, int ItemCount, int ItemSize)
	{
		std::vector<unsigned char> Items(static_cast<size_t>(ItemCount) * static_cast<size_t>(ItemSize), 0);
		for(int Index = 0; Index < ItemCount; ++Index)
		{
			unsigned char *pItem = Items.data() + static_cast<size_t>(Index) * static_cast<size_t>(ItemSize);
			const int Value = StartIndex + Index;
			PutLe32(pItem, Value);
			if(ItemSize >= 8)
				PutLe32(pItem + 4, 1000 + (Value % 256) * 3);
			if(ItemSize >= 12)
				PutLe32(pItem + 8, 2000 + (Value % 128));
		}
		return Items;
	}

	std::vector<unsigned char> BuildGhostHeader(unsigned char Version, int NumTicks, int TimeMs, const char *pMap)
	{
		std::vector<unsigned char> Header(Version >= 6 ? 133 : 101, 0);
		const unsigned char aMarker[8] = {'T', 'W', 'G', 'H', 'O', 'S', 'T', 0};
		memcpy(Header.data(), aMarker, sizeof(aMarker));
		Header[8] = Version;
		str_copy(reinterpret_cast<char *>(Header.data() + 9), "Bench", 16);
		str_copy(reinterpret_cast<char *>(Header.data() + 25), pMap, 64);
		PutBe32At(Header, 93, static_cast<uint32_t>(NumTicks));
		PutBe32At(Header, 97, static_cast<uint32_t>(TimeMs));
		return Header;
	}

	bool WriteGhostFixture(const std::string &Path, unsigned char Version, int NumTicks, std::vector<unsigned char> &OutBytes)
	{
		constexpr int ItemsPerChunk = 50;
		constexpr int ItemSize = 48;
		if(NumTicks <= 0)
			return false;
		OutBytes = BuildGhostHeader(Version, NumTicks, 123456, "race");
		int Remaining = NumTicks;
		int StartIndex = 0;
		while(Remaining > 0)
		{
			const int Count = std::min(ItemsPerChunk, Remaining);
			const std::vector<unsigned char> Raw = BuildGhostRawItems(StartIndex, Count, ItemSize);
			uint8_t *pData = nullptr;
			size_t DataSize = 0;
			char aError[256] = "";
			if(!qm_rank_ghost_encode_chunk(2, Raw.data(), Count, ItemSize, &pData, &DataSize, aError, sizeof(aError)) || pData == nullptr || DataSize == 0)
			{
				if(pData != nullptr)
					qm_rank_ghost_free_bytes(pData, DataSize);
				return false;
			}
			OutBytes.insert(OutBytes.end(), pData, pData + DataSize);
			qm_rank_ghost_free_bytes(pData, DataSize);
			StartIndex += Count;
			Remaining -= Count;
		}
		return WriteBinaryFile(Path, OutBytes.data(), OutBytes.size());
	}

	struct SGhostFileFixture
	{
		STempFile m_File;
		std::vector<unsigned char> m_Bytes;
		int m_Items = 0;
		bool Init(unsigned char Version, int NumTicks)
		{
			if(!BenchDirectoryReady())
				return false;
			m_File = STempFile(TempPath(".gho"));
			if(!WriteGhostFixture(m_File.m_Path, Version, NumTicks, m_Bytes))
				return false;
			m_Items = NumTicks;
			return true;
		}
	};

	void RunGhostFileOpen(benchmark::State &State, unsigned char Version)
	{
		if(!EnsureBenchDirectory(State))
			return;
		SGhostFileFixture Fixture;
		if(!Fixture.Init(Version, 10000))
		{
			State.SkipWithError("ghost fixture could not be written");
			return;
		}
		const uint8_t aMapSha[32] = {};
		char aError[256] = "";
		QmRankGhostFileInfo Info{};
		void *pProbe = qm_rank_ghost_file_open(Fixture.m_File.m_Path.c_str(), "race", aMapSha, 0, false, &Info, aError, sizeof(aError));
		const bool ProbeOk = pProbe != nullptr && qm_rank_ghost_file_item_count(pProbe) == static_cast<size_t>(Fixture.m_Items) && Info.m_NumTicks == Fixture.m_Items;
		if(pProbe != nullptr)
			qm_rank_ghost_file_free(pProbe);
		if(!ProbeOk)
		{
			State.SkipWithError("ghost fixture did not open with expected item count");
			return;
		}
		constexpr size_t GhostMaxItemSize = 128;
		unsigned char aItem[GhostMaxItemSize];
		for(auto _ : State)
		{
			void *pHandle = qm_rank_ghost_file_open(Fixture.m_File.m_Path.c_str(), "race", aMapSha, 0, false, &Info, aError, sizeof(aError));
			if(pHandle == nullptr)
			{
				State.SkipWithError("ghost file open failed during benchmark");
				break;
			}
			const size_t Count = qm_rank_ghost_file_item_count(pHandle);
			bool Ok = Count == static_cast<size_t>(Fixture.m_Items);
			// 按引擎加载器的消费方式逐项读取类型与数据，确保完整解码与拷贝都在计时内。
			for(size_t Index = 0; Ok && Index < Count; ++Index)
			{
				uint32_t Type = 0;
				uint32_t ItemType = 0;
				const uint8_t *pItemData = nullptr;
				size_t ItemDataSize = 0;
				if(!qm_rank_ghost_file_item_type(pHandle, Index, &Type) ||
					!qm_rank_ghost_file_item(pHandle, Index, &pItemData, &ItemDataSize, &ItemType) ||
					pItemData == nullptr || ItemType != Type || ItemDataSize > sizeof(aItem))
				{
					Ok = false;
					break;
				}
				memcpy(aItem, pItemData, ItemDataSize);
				benchmark::DoNotOptimize(aItem[0]);
			}
			qm_rank_ghost_file_free(pHandle);
			if(!Ok)
			{
				State.SkipWithError("ghost file decode failed during benchmark");
				break;
			}
		}
		State.SetItemsProcessed(State.iterations() * Fixture.m_Items);
		State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Fixture.m_Bytes.size()));
	}
} // namespace

// 生产 ParseManifest 全路径：FFI 解析 JSONL + 结果拷贝到 C++ SEntry。
// 规模覆盖真实 watchable.jsonl（约 1 万条）和接近 16MB 上限的大清单（5 万条，约 14.5MB）。
static void BM_QmRankManifestParse(benchmark::State &State)
{
	const int Entries = static_cast<int>(State.range(0));
	const std::string Manifest = BuildManifest(Entries);
	{
		std::vector<qmclient::rank_demo::SEntry> Check;
		if(!qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Check) || Check.size() != static_cast<size_t>(Entries))
		{
			State.SkipWithError("manifest fixture did not parse");
			return;
		}
	}
	for(auto _ : State)
	{
		std::vector<qmclient::rank_demo::SEntry> Parsed;
		const bool Ok = qmclient::rank_demo::ParseManifest(
			reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Parsed);
		benchmark::DoNotOptimize(Parsed.size());
		if(!Ok || Parsed.size() != static_cast<size_t>(Entries))
		{
			State.SkipWithError("manifest parse failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations() * Entries);
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Manifest.size()));
}
BENCHMARK(BM_QmRankManifestParse)->Arg(10286)->Arg(50000)->Unit(benchmark::kMillisecond);

// 生产 LoadManifestCache 全路径：读取磁盘缓存正文 + Rust 解析/sha256 + 校验元数据 + 拷贝到 C++。
// 计时包含两个小文件的读取与元数据解析，不包含网络下载和后续 Last-Modified 条件请求。
static void BM_QmRankManifestCacheLoad(benchmark::State &State)
{
	RunManifestCacheLoad(State, true);
}
BENCHMARK(BM_QmRankManifestCacheLoad)->Unit(benchmark::kMillisecond);

// 旧缓存兼容：升级前落盘的 watchable.jsonl 没有元数据文件；仍应解析正文，但不信任 Last-Modified。
static void BM_QmRankManifestCacheLoadLegacyNoMeta(benchmark::State &State)
{
	RunManifestCacheLoad(State, false);
}
BENCHMARK(BM_QmRankManifestCacheLoadLegacyNoMeta)->Unit(benchmark::kMillisecond);

// 生产 Read/WriteViewTimeline 全路径：包含临时文件创建、写出、读回和文件关闭。
// 规模覆盖空时间线（仅 20 字节头）、常规回放（1024 事件）和大回放（65536 事件）。
static void BM_QmRankViewTimelineRoundTrip(benchmark::State &State)
{
	if(!EnsureBenchDirectory(State))
		return;
	const int EventCount = static_cast<int>(State.range(0));
	qmclient::rank_ghost::SViewTimeline Timeline;
	BuildTimeline(Timeline, EventCount);
	const int64_t Records = static_cast<int64_t>(Timeline.m_vEvents.size() + Timeline.m_vSwitchStates.size() + Timeline.m_vMessages.size());
	STempFile FileGuard(TempPath(".qmevt"));
	const std::string &Path = FileGuard.m_Path;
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
		if(!Read || Out.m_vEvents.size() != Timeline.m_vEvents.size() || Out.m_vSwitchStates.size() != Timeline.m_vSwitchStates.size() || Out.m_vMessages.size() != Timeline.m_vMessages.size())
		{
			State.SkipWithError("timeline round-trip failed during benchmark");
			break;
		}
	}
	if(Records > 0)
		State.SetItemsProcessed(State.iterations() * Records);
	else
		State.SetLabel("empty-timeline");
}
BENCHMARK(BM_QmRankViewTimelineRoundTrip)->Arg(0)->Arg(1024)->Arg(65536)->Unit(benchmark::kMicrosecond);

// 旧版 QMGHEVT2 时间线读取：兼容旧缓存文件，switch 记录不含录制队伍（读回 -1）。
static void BM_QmRankViewTimelineReadLegacyV2(benchmark::State &State)
{
	if(!EnsureBenchDirectory(State))
		return;
	const std::vector<unsigned char> Data = BuildLegacyViewTimeline();
	STempFile FileGuard(TempPath(".qmevt"));
	if(!WriteBinaryFile(FileGuard.m_Path, Data.data(), Data.size()))
	{
		State.SkipWithError("legacy timeline fixture could not be written");
		return;
	}
	{
		IOHANDLE File = io_open(FileGuard.m_Path.c_str(), IOFLAG_READ);
		qmclient::rank_ghost::SViewTimeline Check;
		const bool Read = File != nullptr && qmclient::rank_ghost::ReadViewTimeline(File, Check);
		if(File != nullptr)
			io_close(File);
		if(!Read || Check.m_vEvents.size() != 1024 || Check.m_vSwitchStates.size() != 4 || Check.m_vMessages.size() != 8 || Check.m_vSwitchStates[0].m_Team != -1)
		{
			State.SkipWithError("legacy timeline fixture did not parse");
			return;
		}
	}
	for(auto _ : State)
	{
		IOHANDLE File = io_open(FileGuard.m_Path.c_str(), IOFLAG_READ);
		if(File == nullptr)
		{
			State.SkipWithError("legacy timeline file could not be opened for reading");
			break;
		}
		qmclient::rank_ghost::SViewTimeline Out;
		const bool Read = qmclient::rank_ghost::ReadViewTimeline(File, Out);
		io_close(File);
		benchmark::DoNotOptimize(Out.m_vEvents.size());
		if(!Read || Out.m_vEvents.size() != 1024)
		{
			State.SkipWithError("legacy timeline read failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations() * (1024 + 4 + 8));
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Data.size()));
}
BENCHMARK(BM_QmRankViewTimelineReadLegacyV2)->Unit(benchmark::kMicrosecond);

// 生产 demo 校验 FFI：读取临时 raw demo 并扫描 header/timeline/chunks。
class QmRankDemoBenchmark : public benchmark::Fixture
{
protected:
	STempFile m_File;
	std::vector<unsigned char> m_Data;
	char m_aError[256] = "";
	bool m_Ready = false;

public:
	void SetUp(const benchmark::State &) override
	{
		if(!BenchDirectoryReady())
			return;
		m_File = STempFile(TempPath(".demo"));
		m_Data = BuildDemo();
		m_Ready = WriteBinaryFile(m_File.m_Path, m_Data.data(), m_Data.size());
	}
	void TearDown(const benchmark::State &) override
	{
		m_File.Reset();
	}
};

BENCHMARK_DEFINE_F(QmRankDemoBenchmark, BM_QmRankDemoValidateRaw)(benchmark::State &State)
{
	if(!m_Ready || m_Data.empty() || !qm_rank_demo_validate_or_unpack(m_File.m_Path.c_str(), m_aError, sizeof(m_aError)))
	{
		State.SkipWithError("demo fixture is not valid");
		return;
	}
	for(auto _ : State)
	{
		const bool Valid = qm_rank_demo_validate_or_unpack(m_File.m_Path.c_str(), m_aError, sizeof(m_aError));
		benchmark::DoNotOptimize(static_cast<int>(Valid));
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

// .gho 分块编码 FFI：覆盖单样本最小块、满 50 项角色块和 128 字节最大项/满块边界。
// 计时包含 Rust 压缩输出分配，调用方在计时内同样释放输出缓冲。
static void BM_QmRankGhostEncodeChunk(benchmark::State &State)
{
	const int ItemCount = static_cast<int>(State.range(0));
	const int ItemSize = static_cast<int>(State.range(1));
	const std::vector<unsigned char> Raw = BuildGhostRawItems(0, ItemCount, ItemSize);
	char aError[256] = "";
	{
		uint8_t *pProbe = nullptr;
		size_t ProbeSize = 0;
		const bool Ok = qm_rank_ghost_encode_chunk(2, Raw.data(), ItemCount, ItemSize, &pProbe, &ProbeSize, aError, sizeof(aError));
		const bool ProbeOk = Ok && pProbe != nullptr && ProbeSize > 4;
		if(pProbe != nullptr)
			qm_rank_ghost_free_bytes(pProbe, ProbeSize);
		if(!ProbeOk)
		{
			State.SkipWithError("ghost chunk fixture did not encode");
			return;
		}
	}
	for(auto _ : State)
	{
		uint8_t *pData = nullptr;
		size_t DataSize = 0;
		const bool Ok = qm_rank_ghost_encode_chunk(2, Raw.data(), ItemCount, ItemSize, &pData, &DataSize, aError, sizeof(aError));
		if(!Ok || pData == nullptr || DataSize <= 4)
		{
			if(pData != nullptr)
				qm_rank_ghost_free_bytes(pData, DataSize);
			State.SkipWithError("ghost chunk encode failed during benchmark");
			break;
		}
		benchmark::DoNotOptimize(DataSize);
		benchmark::DoNotOptimize(pData[0]);
		qm_rank_ghost_free_bytes(pData, DataSize);
	}
	State.SetItemsProcessed(State.iterations() * ItemCount);
	State.SetBytesProcessed(State.iterations() * static_cast<int64_t>(Raw.size()));
}
BENCHMARK(BM_QmRankGhostEncodeChunk)->Args({1, 48})->Args({50, 48})->Args({50, 128})->Unit(benchmark::kMicrosecond);

// .gho 全文件解码 FFI：读取临时文件、解码全部 chunk，并按引擎加载器方式逐项取类型和数据。
// 覆盖当前 v6 头（含 sha256 后缀）与旧缓存 v5 头（101 字节头 + legacy CRC 字段）。
static void BM_QmRankGhostFileOpenV6(benchmark::State &State)
{
	RunGhostFileOpen(State, 6);
}
BENCHMARK(BM_QmRankGhostFileOpenV6)->Unit(benchmark::kMicrosecond);

static void BM_QmRankGhostFileOpenLegacyV5(benchmark::State &State)
{
	RunGhostFileOpen(State, 5);
}
BENCHMARK(BM_QmRankGhostFileOpenLegacyV5)->Unit(benchmark::kMicrosecond);

// 菜单列目录使用的 .gho 头部快路径：只读取并校验 header，不完整解码全部 chunk。
static void BM_QmRankGhostReadInfo(benchmark::State &State)
{
	if(!EnsureBenchDirectory(State))
		return;
	SGhostFileFixture Fixture;
	if(!Fixture.Init(6, 10000))
	{
		State.SkipWithError("ghost fixture could not be written");
		return;
	}
	const uint8_t aMapSha[32] = {};
	char aError[256] = "";
	QmRankGhostFileInfo Info{};
	if(!qm_rank_ghost_read_info(Fixture.m_File.m_Path.c_str(), "race", aMapSha, 0, false, &Info, aError, sizeof(aError)) || Info.m_NumTicks != Fixture.m_Items)
	{
		State.SkipWithError("ghost info fixture did not parse");
		return;
	}
	for(auto _ : State)
	{
		QmRankGhostFileInfo Current{};
		const bool Read = qm_rank_ghost_read_info(Fixture.m_File.m_Path.c_str(), "race", aMapSha, 0, false, &Current, aError, sizeof(aError));
		benchmark::DoNotOptimize(Current.m_NumTicks);
		if(!Read)
		{
			State.SkipWithError("ghost info read failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_QmRankGhostReadInfo)->Unit(benchmark::kMicrosecond);

// 并行回放下载候选路径策略 FFI：每次迭代生成一个唯一临时文件名。
// ThreadRange(1,4) 覆盖生产并发上限内的单线程与多线程原子计数竞争。
static void BM_QmRankDownloadNextCandidate(benchmark::State &State)
{
	if(qm_rank_download_max_concurrent() != 4)
	{
		State.SkipWithError("download concurrency policy changed; update benchmark coverage");
		return;
	}
	char aPath[512];
	if(!qm_rank_download_next_candidate("qmclient/cache/rank1/demos", aPath, sizeof(aPath)) || aPath[0] == '\0')
	{
		State.SkipWithError("download candidate fixture failed");
		return;
	}
	for(auto _ : State)
	{
		const bool Ok = qm_rank_download_next_candidate("qmclient/cache/rank1/demos", aPath, sizeof(aPath));
		benchmark::DoNotOptimize(aPath[0]);
		if(!Ok)
		{
			State.SkipWithError("download candidate generation failed during benchmark");
			break;
		}
	}
	State.SetItemsProcessed(State.iterations());
}
BENCHMARK(BM_QmRankDownloadNextCandidate)->ThreadRange(1, 4);
