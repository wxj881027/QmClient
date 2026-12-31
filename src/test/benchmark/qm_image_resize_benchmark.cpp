#include <base/fs.h>
#include <base/system.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/map_image_decode_job.h>

#include <benchmark/benchmark.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace
{
	std::vector<uint8_t> MakePixels(int Width, int Height)
	{
		std::vector<uint8_t> vPixels(static_cast<size_t>(Width) * Height * 4);
		for(int y = 0; y < Height; ++y)
		{
			for(int x = 0; x < Width; ++x)
			{
				auto *p = &vPixels[(static_cast<size_t>(y) * Width + x) * 4];
				p[0] = static_cast<uint8_t>(x);
				p[1] = static_cast<uint8_t>(y);
				p[2] = static_cast<uint8_t>((x ^ y) / 4);
				p[3] = 255;
			}
		}
		return vPixels;
	}

	// 每轮从常驻 RGBA 像素重新缩放一次，计入输出分配与释放，按输出像素计量。
	void BM_ImageResizeRgba(benchmark::State &State)
	{
		const int Width = static_cast<int>(State.range(0));
		const int Height = static_cast<int>(State.range(1));
		const int NewWidth = static_cast<int>(State.range(2));
		const int NewHeight = static_cast<int>(State.range(3));
		const auto vPixels = MakePixels(Width, Height);
		const auto Resize = [&] {
			return std::unique_ptr<uint8_t, decltype(&std::free)>(ResizeImage(vPixels.data(), Width, Height, NewWidth, NewHeight, 4), &std::free);
		};
		{
			const auto pCheck = Resize();
			if(!pCheck || pCheck.get()[3] != 255 || pCheck.get()[NewWidth * NewHeight * 4 - 1] != 255)
			{
				State.SkipWithError("Unexpected alpha after RGBA resize");
				return;
			}
		}
		for(auto _ : State)
		{
			auto pOutput = Resize();
			if(!pOutput)
			{
				State.SkipWithError("Resize allocation failed");
				break;
			}
			benchmark::DoNotOptimize(pOutput.get());
			benchmark::ClobberMemory();
		}
		State.SetItemsProcessed(State.iterations() * NewWidth * NewHeight);
	}
	BENCHMARK(BM_ImageResizeRgba)->Args({64, 64, 32, 32})->Args({256, 128, 512, 256})->Args({1920, 1080, 853, 480})->Args({4096, 2048, 512, 256});

	// 文件预建和打开不计时。每轮复用读取器，计入热文件读取、解压、缩放与任务释放。
	void BM_MapEmbeddedImageDecode(benchmark::State &State)
	{
		const int Width = static_cast<int>(State.range(0));
		const int Height = Width / 2;
		const int Limit = static_cast<int>(State.range(1));
		const std::string Folder = DDNET_TEST_SOURCE_DIR "/tmp/qm-image-bench-" + std::to_string(pid());
		const char *apArgs[] = {DDNET_TEST_SOURCE_DIR "/qm-benchmarks"};
		constexpr const char *pFile = "texture.map";
		if(fs_makedir_rec_for(Folder.c_str()) != 0 || fs_makedir(Folder.c_str()) != 0)
		{
			State.SkipWithError("Could not create benchmark directory");
			return;
		}
		auto pStorage = CreateTempStorage(Folder.c_str(), 1, apArgs);
		const auto pReader = std::make_shared<CDataFileReader>();
		{
			CDataFileWriter Writer;
			const auto vPixels = MakePixels(Width, Height);
			if(!pStorage || !Writer.Open(pStorage.get(), pFile) || Writer.AddData(vPixels.size(), vPixels.data()) != 0 ||
				!Writer.Finish() || !pReader->Open(pStorage.get(), pFile, IStorage::TYPE_SAVE))
			{
				State.SkipWithError("Could not prepare embedded image");
				return;
			}
		}
		const auto Decode = [&] {
			CMapImageDecodeJob Job(pStorage.get(), "embedded image", false);
			Job.m_pEmbeddedMap = pReader;
			Job.m_MapDataIndex = 0;
			Job.m_Image.m_Width = Width;
			Job.m_Image.m_Height = Height;
			Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			Job.m_MaxDimension = Limit;
			Job.Run();
			const size_t Expected = Limit > 0 ? Limit : Width;
			return Job.m_Image.m_pData && Job.m_Image.m_Width == Expected && Job.m_Image.m_Height == Expected / 2 &&
			       Job.m_Image.m_pData[Job.m_Image.DataSize() - 1] == 255;
		};
		if(!Decode())
			State.SkipWithError("Embedded image preflight failed");
		else
		{
			for(auto _ : State)
			{
				if(!Decode())
				{
					State.SkipWithError("Embedded image decode failed");
					break;
				}
			}
			State.SetBytesProcessed(State.iterations() * Width * Height * 4);
		}
		pReader->Close();
		pStorage->RemoveFile(pFile, IStorage::TYPE_SAVE);
		(void)fs_removedir(Folder.c_str());
	}
	BENCHMARK(BM_MapEmbeddedImageDecode)->Args({512, 0})->Args({4096, 1024})->Args({8192, 1024});
}
