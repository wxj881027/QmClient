// qm_render_layer_batch_benchmark.cpp：tile 层绘制批次折算（Google Benchmark）
// 覆盖 QRenderLayer 的两条真实路径：
//  1. 整层左右边界都在可见区——所有可见行合并成一次提交
//  2. 只有中间一段可见——逐行合并相邻行
// 被测入口是生产实现 QmBuildTileLayerDrawRanges，基准只提供合成 tile 数据，
// 不复制合并算法。这里测的是 CPU 侧批次折算，不含 GPU 绘制调用成本。
#include <game/map/qm_entity_neighbors.h>
#include <game/map/qm_entity_procedural.h>
#include <game/map/render_layer.h>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <vector>

// main / IsInterrupted 桩统一在 qm_benchmark_main.cpp 提供

namespace
{
	constexpr int LAYER_WIDTH = 2000;
	constexpr int LAYER_HEIGHT = 2000;
	constexpr int VISIBLE_ROWS = 40;
	constexpr uintptr_t INDICES_PER_TILE = 6;
	constexpr uintptr_t BYTES_PER_INDEX = sizeof(uint32_t);

	struct STileLayerData
	{
		std::vector<offset_ptr> m_vOffsets;
		std::vector<uint8_t> m_vDrawn;
	};

	// 平铺层：每 1/DRAWN_EVERY 个 tile 未绘制，其余绘制，偏移按绘制顺序连续增长。
	STileLayerData BuildTileLayerData(int DrawnEvery)
	{
		STileLayerData Data;
		Data.m_vOffsets.resize((size_t)LAYER_WIDTH * LAYER_HEIGHT);
		Data.m_vDrawn.resize((size_t)LAYER_WIDTH * LAYER_HEIGHT);
		offset_ptr Offset = 0;
		for(size_t i = 0; i < Data.m_vOffsets.size(); ++i)
		{
			const bool Drawn = DrawnEvery <= 1 || (i % (size_t)DrawnEvery) != 0;
			Data.m_vOffsets[i] = Offset;
			Data.m_vDrawn[i] = Drawn ? 1 : 0;
			if(Drawn)
				Offset += INDICES_PER_TILE * BYTES_PER_INDEX;
		}
		return Data;
	}

	const STileLayerData &DenseLayer()
	{
		static const STileLayerData s_Layer = BuildTileLayerData(1);
		return s_Layer;
	}

	const STileLayerData &SparseLayer()
	{
		static const STileLayerData s_Layer = BuildTileLayerData(3);
		return s_Layer;
	}

	void RunCase(benchmark::State &State, const STileLayerData &Layer, int X0, int X1)
	{
		std::vector<STileLayerDrawRange> vRanges;
		vRanges.reserve((size_t)VISIBLE_ROWS + 1);
		auto OffsetAt = [&Layer](size_t Index) { return Layer.m_vOffsets[Index]; };
		auto DrawAt = [&Layer](size_t Index) { return Layer.m_vDrawn[Index] != 0; };

		for(auto _ : State)
		{
			QmBuildTileLayerDrawRanges(LAYER_WIDTH, X0, X1, 0, VISIBLE_ROWS, OffsetAt, DrawAt, vRanges);
			benchmark::DoNotOptimize(vRanges.data());
			benchmark::ClobberMemory();
		}
		State.SetItemsProcessed(State.iterations() * (int64_t)VISIBLE_ROWS);
		State.counters["rows"] = VISIBLE_ROWS;
		State.counters["ranges"] = (double)vRanges.size();
	}
} // namespace

static void BM_TileLayerBatch_FullWidthDense(benchmark::State &State)
{
	RunCase(State, DenseLayer(), 0, LAYER_WIDTH);
}
BENCHMARK(BM_TileLayerBatch_FullWidthDense)->Unit(benchmark::kNanosecond);

static void BM_TileLayerBatch_FullWidthSparse(benchmark::State &State)
{
	RunCase(State, SparseLayer(), 0, LAYER_WIDTH);
}
BENCHMARK(BM_TileLayerBatch_FullWidthSparse)->Unit(benchmark::kNanosecond);

static void BM_TileLayerBatch_PartialWidthDense(benchmark::State &State)
{
	RunCase(State, DenseLayer(), 100, LAYER_WIDTH - 100);
}
BENCHMARK(BM_TileLayerBatch_PartialWidthDense)->Unit(benchmark::kNanosecond);

static void BM_TileLayerBatch_PartialWidthSparse(benchmark::State &State)
{
	RunCase(State, SparseLayer(), 100, LAYER_WIDTH - 100);
}
BENCHMARK(BM_TileLayerBatch_PartialWidthSparse)->Unit(benchmark::kNanosecond);

static void BM_ProceduralEntityInteriorRuns(benchmark::State &State)
{
	constexpr int Width = 4096;
	const int RunLength = static_cast<int>(State.range(0));
	std::vector<uint8_t> vRow(Width);
	std::vector<uint32_t> vSurface(Width, QM_ENTITY_INTERIOR_NEIGHBORS);
	for(int X = 0; X < Width; ++X)
		vRow[X] = (X / RunLength) % 2 == 0 ? QM_ENTITY_GRID_WALL_SOLID : QM_ENTITY_GRID_WALL_NOHOOK;
	const auto CountRuns = [&] {
		int Runs = 0;
		CQmEntityWallRuns::ScanRow(vRow, vSurface, 0, Width, [&](int, int, int, unsigned) {
			++Runs;
			return true;
		});
		return Runs;
	};
	if(CountRuns() != Width / RunLength)
	{
		State.SkipWithError("Unexpected number of interior wall runs");
		return;
	}
	for(auto _ : State)
		benchmark::DoNotOptimize(CountRuns());
	State.SetItemsProcessed(State.iterations() * Width);
}
BENCHMARK(BM_ProceduralEntityInteriorRuns)->Arg(1)->Arg(64)->Arg(4096)->Unit(benchmark::kMicrosecond);

static void BM_ProceduralEntitySurfaceEdgeTraversal(benchmark::State &State)
{
	constexpr int Size = 512;
	constexpr unsigned Boundary = QM_ENTITY_INTERIOR_NEIGHBORS & ~QM_ENTITY_NEIGHBOR_TOP;
	std::vector<SQmEntityCellTopology> vTopology(Size * Size, {QM_ENTITY_INTERIOR_NEIGHBORS});
	CQmEntitySurfaceEdges Edges;
	if(State.range(0) != 0)
		Edges.Begin(Size, Size);
	for(int Y = 0; Y < Size; ++Y)
	{
		for(int X = 0; X < Size; ++X)
		{
			if(Y % 64 == 0)
				vTopology[Y * Size + X] = {Boundary};
			if(State.range(0) != 0)
				Edges.Add(X, Y, vTopology[Y * Size + X]);
		}
	}
	if(State.range(0) != 0)
		Edges.Finish();

	const auto CountEdges = [&] {
		int Count = 0;
		Edges.ForEach(0, 0, Size, Size, [&](int X, int Y) {
			Count += vTopology[Y * Size + X].Neighbors() != QM_ENTITY_INTERIOR_NEIGHBORS;
		});
		return Count;
	};
	if(CountEdges() != Size * (Size / 64))
	{
		State.SkipWithError("Unexpected visible edge count");
		return;
	}
	for(auto _ : State)
	{
		benchmark::DoNotOptimize(vTopology.data());
		const int Count = CountEdges();
		benchmark::DoNotOptimize(Count);
	}
	State.SetItemsProcessed(State.iterations() * Size * (Size / 64));
}
BENCHMARK(BM_ProceduralEntitySurfaceEdgeTraversal)->ArgName("cached")->Arg(0)->Arg(1)->Unit(benchmark::kMicrosecond);

static void BM_ProceduralWallVisibleRuns(benchmark::State &State)
{
	constexpr int Size = 1024;
	std::vector<uint8_t> vGrid(Size * Size);
	std::vector<uint32_t> vTopology(Size * Size, QM_ENTITY_INTERIOR_NEIGHBORS);
	for(int Y = 0; Y < Size; ++Y)
	{
		std::fill_n(vGrid.begin() + Y * Size + 64, 256, QM_ENTITY_GRID_WALL_SOLID);
		std::fill_n(vGrid.begin() + Y * Size + 512, 128, QM_ENTITY_GRID_WALL_NOHOOK);
	}
	CQmEntityWallRuns Runs;
	Runs.Build(Size, Size, vGrid, vTopology);
	const auto Traverse = [&] {
		int Tiles = 0;
		const auto Count = [&](int Start, int End, int Category, unsigned Neighbors) {
			Tiles += End - Start;
			benchmark::DoNotOptimize(Category);
			benchmark::DoNotOptimize(Neighbors);
			return true;
		};
		if(State.range(0))
			Runs.ForEach(96, 0, 608, Size, [&](int Start, int Row, int End, int Category, unsigned Neighbors) {
				Count(Start, End, Category, Neighbors);
			});
		else
			for(int Y = 0; Y < Size; ++Y)
				CQmEntityWallRuns::ScanRow(std::span(vGrid).subspan(Y * Size, Size), std::span(vTopology).subspan(Y * Size, Size), 96, 608, Count);
		return Tiles;
	};
	if(Traverse() != Size * (224 + 96))
	{
		State.SkipWithError("Unexpected visible wall coverage");
		return;
	}
	for(auto _ : State)
		benchmark::DoNotOptimize(Traverse());
	State.SetItemsProcessed(State.iterations() * Size * 2);
}
BENCHMARK(BM_ProceduralWallVisibleRuns)->ArgName("cached")->Arg(0)->Arg(1)->Unit(benchmark::kMicrosecond);

static void BM_ProceduralSurfaceTopologyBuild(benchmark::State &State)
{
	const int Width = static_cast<int>(State.range(0));
	const bool ExtendMapBoundary = State.range(1) != 0;
	const auto NumCells = static_cast<size_t>(Width) * Width;
	std::vector<int> vMaterials(NumCells);
	std::vector<unsigned> vTopology(NumCells);
	for(int Y = 0; Y < Width; ++Y)
		for(int X = 0; X < Width; ++X)
		{
			const bool Occupied = (X / 8 + Y / 8) % 3 != 0;
			const int Material = (X + Y) % 7 == 0 ? CQmEntityOverlayBuildPlan::UNFREEZE + 1 : QM_ENTITY_GRID_WALL_NOHOOK;
			vMaterials[static_cast<size_t>(Y) * Width + X] = Occupied ? Material : 0;
		}

	for(auto _ : State)
	{
		QmBuildEntitySurfaceTopology(Width, Width, vTopology, [&](int X, int Y) { return vMaterials[static_cast<size_t>(Y) * Width + X]; }, ExtendMapBoundary);
		benchmark::DoNotOptimize(vTopology.data());
		benchmark::ClobberMemory();
	}
	State.SetItemsProcessed(State.iterations() * NumCells);
}
BENCHMARK(BM_ProceduralSurfaceTopologyBuild)->Args({128, 0})->Args({128, 1})->Args({512, 0})->Args({512, 1})->Unit(benchmark::kMicrosecond);

// 贴图模式的单色墙体。视口横跨地图左边界或完全在图内，测稳态遍历，不含 GPU 提交。
static void BM_TexturedOutlineViewport(benchmark::State &State)
{
	constexpr int Width = 256;
	constexpr int Height = 96;
	const int Columns = static_cast<int>(State.range(0));
	const int Rows = Columns * 9 / 16;
	const int Start = State.range(1) ? -Columns / 2 : 16;
	std::vector<int> vTiles(Width * Height);
	for(int Y = 8; Y < Height; Y += 16)
		std::fill_n(vTiles.begin() + Y * Width, Width, 8);

	const auto Visit = [&] {
		int Count = 0;
		for(int Y = 0; Y < Rows; ++Y)
		{
			QmVisitOutlineRow(vTiles, Width, Height, Y, Start, Start + Columns, [](int Type, int, int) { return Type == 8; }, [&](int X, int, int Neighbors) {
				benchmark::DoNotOptimize(X);
				benchmark::DoNotOptimize(Neighbors);
				++Count;
			});
		}
		return Count;
	};
	const int Expected = Columns * ((Rows + 7) / 16);
	if(Visit() != Expected)
	{
		State.SkipWithError("Unexpected visible wall coverage");
		return;
	}
	for(auto _ : State)
		benchmark::DoNotOptimize(Visit());
	State.SetItemsProcessed(State.iterations() * Rows * Columns);
	State.counters["visible_edges"] = Expected;
}
BENCHMARK(BM_TexturedOutlineViewport)->Args({48, 0})->Args({48, 1})->Args({160, 0})->Args({160, 1})->ArgNames({"columns", "map_edge"})->Unit(benchmark::kMicrosecond);
