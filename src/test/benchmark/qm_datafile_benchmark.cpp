// DataFile cold-load micro benchmarks: call production CDataFileReader directly.
// Open once scanned the whole file for SHA-256+CRC32 (bundled scalar SHA ~210 MB/s),
// so a synchronous Open on the editor main thread froze for seconds on huge maps.
// Timed scopes are separate: Open only, Open+identity (Crc/Sha256), Open+inflate first block.
// Fixture writing and reader construction stay outside the timed loop.
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace
{
	std::unique_ptr<IStorage> CreateBenchStorage()
	{
		const char *apArgs[] = {DDNET_TEST_SOURCE_DIR "/qm-benchmarks"};
		return CreateTempStorage(DDNET_TEST_SOURCE_DIR "/data", 1, apArgs);
	}

	// Deterministic pseudo-random block: poorly compressible, like photo data.
	void WriteBenchMap(IStorage *pStorage, size_t BlockBytes)
	{
		std::vector<unsigned char> vData(BlockBytes);
		uint32_t State = 0x12345678u;
		for(size_t i = 0; i < BlockBytes; ++i)
		{
			State ^= State << 13;
			State ^= State >> 17;
			State ^= State << 5;
			vData[i] = static_cast<unsigned char>(State >> 24);
		}
		CDataFileWriter Writer;
		if(!Writer.Open(pStorage, "qm-datafile-bench.map"))
			return;
		Writer.AddData(vData.size(), vData.data());
		Writer.AddDataString("bench");
		Writer.Finish();
	}

	bool CheckBenchMap(IStorage *pStorage)
	{
		CDataFileReader Reader;
		return Reader.Open(pStorage, "qm-datafile-bench.map", IStorage::TYPE_SAVE) && Reader.NumData() == 2 && Reader.GetDataSize(0) > 0;
	}
} // namespace

static void BM_DatafileOpenOnly(benchmark::State &State)
{
	auto pStorage = CreateBenchStorage();
	WriteBenchMap(pStorage.get(), (size_t)State.range(0));
	if(!CheckBenchMap(pStorage.get()))
	{
		State.SkipWithError("bench map write/open failed");
		return;
	}
	for(auto _ : State)
	{
		CDataFileReader Reader;
		const bool Opened = Reader.Open(pStorage.get(), "qm-datafile-bench.map", IStorage::TYPE_SAVE);
		benchmark::DoNotOptimize(Opened);
		Reader.Close();
	}
	State.SetBytesProcessed(State.iterations() * (int64_t)State.range(0));
	pStorage->RemoveFile("qm-datafile-bench.map", IStorage::TYPE_SAVE);
}

static void BM_DatafileOpenIdentity(benchmark::State &State)
{
	auto pStorage = CreateBenchStorage();
	WriteBenchMap(pStorage.get(), (size_t)State.range(0));
	if(!CheckBenchMap(pStorage.get()))
	{
		State.SkipWithError("bench map write/open failed");
		return;
	}
	for(auto _ : State)
	{
		CDataFileReader Reader;
		const bool Opened = Reader.Open(pStorage.get(), "qm-datafile-bench.map", IStorage::TYPE_SAVE);
		unsigned Crc = 0;
		unsigned char ShaByte = 0;
		if(Opened)
		{
			Crc = Reader.Crc();
			const auto Sha = Reader.Sha256();
			ShaByte = Sha.data[0] ^ Sha.data[31];
		}
		benchmark::DoNotOptimize(Crc);
		benchmark::DoNotOptimize(ShaByte);
		Reader.Close();
	}
	State.SetBytesProcessed(State.iterations() * (int64_t)State.range(0));
	pStorage->RemoveFile("qm-datafile-bench.map", IStorage::TYPE_SAVE);
}

static void BM_DatafileOpenInflate(benchmark::State &State)
{
	auto pStorage = CreateBenchStorage();
	WriteBenchMap(pStorage.get(), (size_t)State.range(0));
	if(!CheckBenchMap(pStorage.get()))
	{
		State.SkipWithError("bench map write/open failed");
		return;
	}
	for(auto _ : State)
	{
		CDataFileReader Reader;
		const void *pData = nullptr;
		if(Reader.Open(pStorage.get(), "qm-datafile-bench.map", IStorage::TYPE_SAVE))
			pData = Reader.GetData(0);
		benchmark::DoNotOptimize(pData);
		Reader.Close();
	}
	State.SetBytesProcessed(State.iterations() * (int64_t)State.range(0));
	pStorage->RemoveFile("qm-datafile-bench.map", IStorage::TYPE_SAVE);
}

BENCHMARK(BM_DatafileOpenOnly)->Arg(1 << 20)->Arg(16 << 20);
BENCHMARK(BM_DatafileOpenIdentity)->Arg(1 << 20)->Arg(16 << 20);
BENCHMARK(BM_DatafileOpenInflate)->Arg(1 << 20)->Arg(16 << 20);
