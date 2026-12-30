#include <engine/client/backend/material_indices.h>
#include <engine/client/text_gradient.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>

namespace
{
	ColorRGBA SamplePosition(vec2 Position, const void *pContext)
	{
		const float Alpha = *static_cast<const float *>(pContext);
		return ColorRGBA(Position.x / 16.0f, Position.y / 8.0f, 0.0f, Alpha);
	}
}

TEST(TextGradientGeometry, CellsCoverTheGlyphOnceAndKeepTheTextureCoordinates)
{
	const float Alpha = 0.4f;
	int Count = 0;
	float Area = 0.0f;
	ForEachTextGradientCell(vec2(0.0f, 0.0f), vec2(16.0f, 8.0f), vec2(100.0f, 200.0f), vec2(116.0f, 208.0f),
		SamplePosition, &Alpha, [&](const STextGradientCell &Cell) {
			++Count;
			Area += (Cell.m_aPositions[1].x - Cell.m_aPositions[0].x) * (Cell.m_aPositions[2].y - Cell.m_aPositions[0].y);
			for(int i = 0; i < 4; ++i)
			{
				EXPECT_GE(Cell.m_aPositions[i].x, 0.0f);
				EXPECT_LE(Cell.m_aPositions[i].x, 16.0f);
				EXPECT_GE(Cell.m_aPositions[i].y, 0.0f);
				EXPECT_LE(Cell.m_aPositions[i].y, 8.0f);
				EXPECT_FLOAT_EQ(Cell.m_aUvs[i].x, Cell.m_aPositions[i].x + 100.0f);
				EXPECT_FLOAT_EQ(Cell.m_aUvs[i].y, Cell.m_aPositions[i].y + 200.0f);
				EXPECT_FLOAT_EQ(Cell.m_aColors[i].a, Alpha);
			}
		});
	EXPECT_EQ(Count, 64);
	EXPECT_FLOAT_EQ(Area, 128.0f);
}

TEST(TextGradientGeometry, SamplingIncludesTheCenterAndBothVerticalEdges)
{
	const float Alpha = 1.0f;
	bool CenterSampled = false;
	float MinGreen = 1.0f, MaxGreen = 0.0f;
	ForEachTextGradientCell(vec2(0.0f, 0.0f), vec2(16.0f, 8.0f), vec2(0.0f, 0.0f), vec2(1.0f, 1.0f),
		SamplePosition, &Alpha, [&](const STextGradientCell &Cell) {
			for(int i = 0; i < 4; ++i)
			{
				CenterSampled |= Cell.m_aPositions[i] == vec2(8.0f, 4.0f);
				MinGreen = std::min(MinGreen, Cell.m_aColors[i].g);
				MaxGreen = std::max(MaxGreen, Cell.m_aColors[i].g);
			}
		});
	EXPECT_TRUE(CenterSampled);
	EXPECT_FLOAT_EQ(MinGreen, 0.0f);
	EXPECT_FLOAT_EQ(MaxGreen, 1.0f);
}

TEST(TextGradientGeometry, AdjacentCellsShareTheirGeometryAndColorEdges)
{
	const float Alpha = 1.0f;
	int Column = 0;
	STextGradientCell Previous;
	ForEachTextGradientCell(vec2(0.0f, 0.0f), vec2(16.0f, 8.0f), vec2(0.0f, 0.0f), vec2(1.0f, 1.0f),
		SamplePosition, &Alpha, [&](const STextGradientCell &Cell) {
			if(Column % 8 != 0)
			{
				EXPECT_EQ(Previous.m_aPositions[1], Cell.m_aPositions[0]);
				EXPECT_EQ(Previous.m_aPositions[3], Cell.m_aPositions[2]);
				EXPECT_FLOAT_EQ(Previous.m_aColors[1].r, Cell.m_aColors[0].r);
				EXPECT_FLOAT_EQ(Previous.m_aColors[3].g, Cell.m_aColors[2].g);
			}
			Previous = Cell;
			++Column;
		});
}

TEST(TextGradientGeometry, ReducedGridStillCoversTheWholeGlyphAndSamplesItsOuterEdges)
{
	const float Alpha = 1.0f;
	int Count = 0;
	float Area = 0;
	ForEachTextGradientCell(vec2(0, 0), vec2(16, 8), vec2(0, 0), vec2(1, 1),
		SamplePosition, &Alpha, 2, 1, [&](const STextGradientCell &Cell) {
			++Count;
			Area += (Cell.m_aPositions[1].x - Cell.m_aPositions[0].x) * (Cell.m_aPositions[2].y - Cell.m_aPositions[0].y);
			EXPECT_FLOAT_EQ(Cell.m_aUvs[0].y, 0);
			EXPECT_FLOAT_EQ(Cell.m_aUvs[2].y, 1);
			EXPECT_FLOAT_EQ(Cell.m_aColors[0].g, 0);
			EXPECT_FLOAT_EQ(Cell.m_aColors[2].g, 1);
		});
	EXPECT_EQ(Count, 2);
	EXPECT_FLOAT_EQ(Area, 128);
}

TEST(TextGradientGeometry, InvalidGridDimensionsAreClampedToTheMinimumAndMaximumBudget)
{
	const float Alpha = 1.0f;
	int Count = 0;
	ForEachTextGradientCell(vec2(0, 0), vec2(16, 8), vec2(0, 0), vec2(1, 1), SamplePosition, &Alpha, -1, 100, [&](const STextGradientCell &) { ++Count; });
	EXPECT_EQ(Count, 8);
}

TEST(TextGradientGeometry, AnimatedFillSamplesEachSharedGridPointOnlyOnce)
{
	int Calls = 0;
	const auto Sample = [](vec2 Position, const void *pContext) {
		++*static_cast<int *>(const_cast<void *>(pContext));
		return ColorRGBA(Position.x, Position.y, 0, 1);
	};
	int Cells = 0;
	ForEachTextGradientCell(vec2(0, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), Sample, &Calls, 4, 4,
		[&](const STextGradientCell &) { ++Cells; });
	EXPECT_EQ(Cells, 16);
	EXPECT_EQ(Calls, 25);
}

TEST(TextGradientGeometry, LiftAndBaseColorDoNotAffectSamplingOrAtlasCoordinates)
{
	STextCharQuad Glyph;
	Glyph.m_aVertices[3].m_X = 0.0f;
	Glyph.m_aVertices[3].m_Y = 0.0f;
	Glyph.m_aVertices[3].m_U = 51.25f;
	Glyph.m_aVertices[3].m_V = 89.75f;
	Glyph.m_aVertices[1].m_X = 16.0f;
	Glyph.m_aVertices[1].m_Y = 8.0f;
	Glyph.m_aVertices[1].m_U = 59.25f;
	Glyph.m_aVertices[1].m_V = 97.75f;

	const float Alpha = 0.5f;
	std::vector<STextCharQuad> vQuads;
	AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, 2, 2, GL_SColor(131, 237, 255, 119), 1.25f, true,
		[&]() -> STextCharQuad & { return vQuads.emplace_back(); });
	ASSERT_EQ(vQuads.size(), 4u);
	const auto &BottomRight = vQuads[0].m_aVertices[1];
	EXPECT_FLOAT_EQ(BottomRight.m_X, 8.0f);
	EXPECT_FLOAT_EQ(BottomRight.m_Y, 2.75f);
	EXPECT_FLOAT_EQ(BottomRight.m_U, 55.25f);
	EXPECT_FLOAT_EQ(BottomRight.m_V, 93.75f);
	EXPECT_EQ(BottomRight.m_Color.r, 65);
	EXPECT_EQ(BottomRight.m_Color.g, 118);
	EXPECT_EQ(BottomRight.m_Color.a, 59);
	EXPECT_EQ(vQuads[0].m_aVertices[0].m_Color.r, 0);
	EXPECT_EQ(vQuads[0].m_aVertices[2].m_Color.g, 0);
	EXPECT_EQ(vQuads[1].m_aVertices[1].m_Color.r, 131);
	EXPECT_EQ(vQuads[2].m_aVertices[0].m_Color.g, 237);
	EXPECT_EQ(vQuads[3].m_aVertices[3].m_Color, BottomRight.m_Color);
}

TEST(TextGradientGeometry, OnlyExplicitMaskingDropsFullyTransparentCellsBeforeQuantization)
{
	STextCharQuad Glyph{};
	for(auto &Vertex : Glyph.m_aVertices)
		Vertex.m_X = Vertex.m_Y = Vertex.m_U = Vertex.m_V = 0.0f;
	int Count = 0;
	STextCharQuad Quad;
	const auto Append = [&]() -> STextCharQuad & {
		++Count;
		return Quad;
	};
	const GL_SColor White(255, 255, 255, 255);
	float Alpha = 0.0f;
	AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, 1, 1, White, 0.0f, true, Append);
	EXPECT_EQ(Count, 0);
	AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, 1, 1, White, 0.0f, false, Append);
	EXPECT_EQ(Count, 1);
	Alpha = 0.0001f;
	AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, 1, 1, White, 0.0f, true, Append);
	EXPECT_EQ(Count, 2);
	EXPECT_EQ(Quad.m_aVertices[0].m_Color.a, 0);
}

TEST(TextGradientGeometry, IndexedGridRetainsTheCornerDataAndDrawOrderOfEveryCell)
{
	STextCharQuad Glyph;
	Glyph.m_aVertices[3].m_X = -1.375f;
	Glyph.m_aVertices[3].m_Y = 0.125f;
	Glyph.m_aVertices[3].m_U = 198.75f;
	Glyph.m_aVertices[3].m_V = 90.f;
	Glyph.m_aVertices[1].m_X = 17.f;
	Glyph.m_aVertices[1].m_Y = 7.125f;
	Glyph.m_aVertices[1].m_U = 219.25f;
	Glyph.m_aVertices[1].m_V = 79.f;
	const GL_SColor Base(113, 197, 213, 153);
	const float Alpha = 0.6f;
	const auto &Tables = SDeviceMaterialIndices::Shared();

	for(int Width = 1; Width <= 8; ++Width)
		for(int Height = 1; Height <= 8; ++Height)
		{
			std::vector<STextCharQuad> vExpanded;
			AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, Width, Height, Base, 1.25f, true,
				[&]() -> STextCharQuad & { return vExpanded.emplace_back(); });
			unsigned Batches = 0;
			auto Batch = CTextGridBatch(Width, Height, STextGridView::MAX_VECTORS, [&](STextGridView Grid) {
				++Batches;
				ASSERT_TRUE(Grid.Valid(STextGridView::MAX_VECTORS));
				ASSERT_EQ(Grid.Count(), 1u);
				ASSERT_EQ(Grid.IndexCount(), vExpanded.size() * 6);
				const size_t First = STextGridIndices::First(Grid.Columns(), Grid.Rows());
				ASSERT_LE(First + Grid.IndexCount(), std::size(Tables.m_Text.m_aIndices));
				const auto *pIndices = Tables.m_Text.m_aIndices + First;
				const auto Words = Grid.m_Words.subspan(4);
				constexpr unsigned aCorners[6]{0, 1, 2, 0, 2, 3};
				for(size_t i = 0; i < Grid.IndexCount(); ++i)
				{
					const auto &Vertex = vExpanded[i / 6].m_aVertices[aCorners[i % 6]];
					const unsigned Point = pIndices[i];
					ASSERT_LT(Point, (Grid.Columns() + 1) * (Grid.Rows() + 1));
					const unsigned X = 2 * (Point % (Grid.Columns() + 1));
					const unsigned Y = 2 * (Grid.Columns() + 1 + Point / (Grid.Columns() + 1));
					EXPECT_EQ(Words[X], std::bit_cast<uint32_t>(Vertex.m_X));
					EXPECT_EQ(Words[X + 1], std::bit_cast<uint32_t>(Vertex.m_U));
					EXPECT_EQ(Words[Y], std::bit_cast<uint32_t>(Vertex.m_Y));
					EXPECT_EQ(Words[Y + 1], std::bit_cast<uint32_t>(Vertex.m_V));
					const uint32_t Color = Words[2 * (Grid.Columns() + Grid.Rows() + 2) + Point];
					EXPECT_EQ(static_cast<uint8_t>(Color), Vertex.m_Color.r);
					EXPECT_EQ(static_cast<uint8_t>(Color >> 8), Vertex.m_Color.g);
					EXPECT_EQ(static_cast<uint8_t>(Color >> 16), Vertex.m_Color.b);
					EXPECT_EQ(static_cast<uint8_t>(Color >> 24), Vertex.m_Color.a);
				}
			});
			Batch.Append(Glyph, SamplePosition, &Alpha, Base, 1.25f, true);
			Batch.Flush();
			EXPECT_EQ(Batches, 1u);
		}
}

TEST(TextGradientGeometry, GridCapacitySplitsAtGlyphBoundariesAndSkipsMaskedGlyphs)
{
	STextCharQuad Glyph;
	for(auto &Vertex : Glyph.m_aVertices)
		Vertex.m_X = Vertex.m_Y = Vertex.m_U = Vertex.m_V = 0.f;
	const unsigned Capacity = 1 + STextGridView::GlyphWords(2, 1) / 2;
	std::vector<float> vPositions;
	std::vector<unsigned> vCounts;
	const auto Draw = [&](STextGridView Grid) {
		ASSERT_TRUE(Grid.Valid(Capacity));
		vCounts.push_back(Grid.Count());
		for(unsigned i = 0; i < Grid.Count(); ++i)
			vPositions.push_back(std::bit_cast<float>(Grid.m_Words[4 + Grid.m_Words[2] * i]));
	};
	auto Unsupported = CTextGridBatch(8, 8, Capacity, Draw);
	EXPECT_FALSE(Unsupported.Supported());
	auto Batch = CTextGridBatch(2, 1, Capacity, Draw);
	ASSERT_TRUE(Batch.Supported());
	for(unsigned i = 0; i < 7; ++i)
	{
		Glyph.m_aVertices[3].m_X = static_cast<float>(i);
		const float Alpha = i == 1 || i == 4 ? 0.f : 1.f;
		Batch.Append(Glyph, SamplePosition, &Alpha, GL_SColor(255, 255, 255, 255), 0.f, true);
	}
	Batch.Flush();
	Batch.Flush();
	EXPECT_EQ(vCounts, (std::vector<unsigned>{2, 2, 1}));
	EXPECT_EQ(vPositions, (std::vector<float>{0, 2, 3, 5, 6}));
}

TEST(TextGradientGeometry, EffectBatchesKeepDrawOrderAcrossBoundariesAndReuseWorkingStorage)
{
	std::vector<STextCharQuad> vScratch;
	size_t Count = 0;
	std::vector<size_t> vSizes;
	auto Batch = CTextEffectBatch(vScratch, [&](std::span<STextCharQuad> Quads) {
		vSizes.push_back(Quads.size());
		for(const auto &Quad : Quads)
		{
			EXPECT_EQ(Quad.m_aVertices[0].m_X, static_cast<float>(Count));
			++Count;
		}
	});
	constexpr size_t Limit = decltype(Batch)::MAX_QUADS;
	Batch.Flush();
	EXPECT_TRUE(vSizes.empty());
	for(size_t i = 0; i < 2 * Limit + 3; ++i)
		Batch.Append().m_aVertices[0].m_X = static_cast<float>(i);
	Batch.Flush();
	Batch.Flush();
	EXPECT_EQ(vSizes, (std::vector<size_t>{Limit, Limit, 3}));
	EXPECT_EQ(Count, 2 * Limit + 3);
	EXPECT_TRUE(vScratch.empty());
	const size_t Capacity = vScratch.capacity();
	Batch.Append().m_aVertices[0].m_X = static_cast<float>(Count);
	Batch.Flush();
	EXPECT_EQ(Count, 2 * Limit + 4);
	EXPECT_EQ(vScratch.capacity(), Capacity);
}

TEST(TextGradientGeometry, EmptyAtlasPointKeepsOneRecordAndDoesNotCollapseRealGlyphs)
{
	STextCharQuad Glyph;
	for(auto &Vertex : Glyph.m_aVertices)
	{
		Vertex.m_X = 12.f;
		Vertex.m_Y = 4.f;
		Vertex.m_U = Vertex.m_V = 0.f;
	}
	const float Alpha = 0.5f;
	std::vector<STextCharQuad> vOutput;
	const auto Draw = [&]() {
		AppendTextGradientQuads(Glyph, SamplePosition, &Alpha, 8, 8, GL_SColor(255, 255, 255, 255), 0.f, false,
			[&]() -> STextCharQuad & { return vOutput.emplace_back(); });
	};
	Draw();
	ASSERT_EQ(vOutput.size(), 1u);
	for(const auto &Vertex : vOutput.front().m_aVertices)
	{
		EXPECT_FLOAT_EQ(Vertex.m_X, 12.f);
		EXPECT_FLOAT_EQ(Vertex.m_Y, 4.f);
		EXPECT_EQ(Vertex.m_Color, GL_SColor(191, 127, 0, 127));
	}
	Glyph.m_aVertices[1].m_X = 15.f;
	Glyph.m_aVertices[1].m_Y = 7.f;
	Draw();
	EXPECT_EQ(vOutput.size(), 65u);
}

TEST(TextGradientGeometry, RevealAllocatesOnFirstVisibleCellAndCapsItsReservationAtOneBatch)
{
	std::vector<STextCharQuad> vScratch;
	auto Batch = CTextEffectBatch(vScratch, [](std::span<STextCharQuad>) {}, 1000000u);
	EXPECT_EQ(vScratch.capacity(), 0u);
	Batch.Append();
	const auto *pFirst = vScratch.data();
	EXPECT_EQ(vScratch.capacity(), decltype(Batch)::MAX_QUADS);
	Batch.Flush();
	for(size_t i = 0; i < decltype(Batch)::MAX_QUADS; ++i)
		Batch.Append();
	EXPECT_EQ(vScratch.data(), pFirst);
	Batch.Flush();
}
