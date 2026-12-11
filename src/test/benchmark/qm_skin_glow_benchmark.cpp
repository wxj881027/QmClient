#include <game/client/components/qmclient/qm_skin_outline.h>

#include <benchmark/benchmark.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>

namespace
{
	class CGlowGraphics : public CIconBenchmarkGraphics
	{
	public:
		void UnloadTexture(CTextureHandle *pTexture) override { pTexture->Invalidate(); }
		void QuadsDraw(CQuadItem *, int Num) override { m_Quads += Num; }
	};

	// 同一张 64×64 皮肤遮罩，每轮提交两个光晕。记录 CPU 耗时及提交到图形边界的上传次数。
	void RenderSkinGlow(benchmark::State &State, int SecondRadius)
	{
		constexpr int Size = 64;
		std::array<uint8_t, Size * Size * 4> aPixels{};
		for(int y = 8; y < Size - 8; ++y)
			for(int x = 8; x < Size - 8; ++x)
				aPixels[(y * Size + x) * 4 + 3] = 255;
		CImageInfo Source;
		Source.m_Width = Size;
		Source.m_Height = Size;
		Source.m_Format = CImageInfo::FORMAT_RGBA;
		Source.m_pData = aPixels.data();
		CQmSkinOutline Outline(Source, {0, 0}, {0, 0}, {Size, Size}, {Size, Size});
		CGlowGraphics Graphics;
		const auto Render = [&](int Radius) {
			Outline.RenderGlow(&Graphics, {0, 0}, {Size, Size}, 0, {1, 1, 1, 1}, Radius);
		};
		Render(8);
		Render(SecondRadius);
		if(Graphics.m_Quads != 2)
		{
			Outline.Unload(&Graphics);
			State.SkipWithError("Glow preflight did not draw both quads");
			return;
		}
		Graphics.ResetCounters();
		for(auto _ : State)
		{
			Render(8);
			Render(SecondRadius);
		}
		State.SetItemsProcessed(Graphics.m_Quads);
		State.counters["uploads_per_pair"] = benchmark::Counter(Graphics.m_Uploads, benchmark::Counter::kAvgIterations);
		Outline.Unload(&Graphics);
	}

	void BM_SkinGlowFixedRadius(benchmark::State &State) { RenderSkinGlow(State, 8); }
	void BM_SkinGlowAlternatingRadii(benchmark::State &State) { RenderSkinGlow(State, 14); }
	BENCHMARK(BM_SkinGlowFixedRadius);
	BENCHMARK(BM_SkinGlowAlternatingRadii);
}
