#include <engine/client/backend/material_indices.h>
#include <engine/gfx/material.h>

#include <gtest/gtest.h>

#include <iterator>
#include <limits>

namespace
{
	using namespace material;

	constexpr ColorRGBA RED(1.f, 0.f, 0.f, 1.f);
	constexpr ColorRGBA GREEN(0.f, 1.f, 0.f, 1.f);
	constexpr ColorRGBA BLUE(0.f, 0.f, 1.f, 1.f);

	TEST(MaterialColor, PaletteChangesInPlaceAndFlowKeepsItsOwnPhase)
	{
		CColorProgram Program;
		const SMapping Mapping{2, vec2(1.f, 1.f), 0.f, false};
		const SBrush Brush{EColorSource::PALETTE, 0, 0, false};
		ColorRGBA aPalette[] = {RED, GREEN};
		auto Colors = Program.Evaluate(Mapping, Brush, aPalette, 0.25f);
		ASSERT_EQ(Colors.m_Colors.size(), 3u);
		EXPECT_EQ(Colors.At(1, 1), RED);
		EXPECT_EQ(Colors.At(2, 1), GREEN);
		aPalette[0] = BLUE;
		Colors = Program.Evaluate(Mapping, Brush, aPalette, 0.25f);
		ASSERT_EQ(Colors.m_Colors.size(), 3u);
		EXPECT_EQ(Colors.At(1, 1), BLUE);
		Colors = Program.Evaluate(Mapping, Brush, aPalette, 0.75f);
		ASSERT_EQ(Colors.m_Colors.size(), 3u);
		EXPECT_EQ(Colors.At(1, 1), GREEN);
		EXPECT_EQ(Colors.At(2, 1), BLUE);
	}

	TEST(MaterialColor, HighlightModulatesTheSameColorsWithoutChangingGeometry)
	{
		CColorProgram Program;
		const SMapping Mapping{2, vec2(1.f, 1.f), 0.f, false};
		SBrush Brush{EColorSource::PALETTE, 0, 0, true};
		const ColorRGBA aPalette[] = {BLUE};
		auto Colors = Program.Evaluate(Mapping, Brush, aPalette, -0.25f);
		ASSERT_EQ(Colors.m_Colors.size(), 3u);
		EXPECT_FLOAT_EQ(Colors.At(1, 1).a, 1.f);
		EXPECT_GT(Colors.At(1, 1).r, 0.f);
		EXPECT_FLOAT_EQ(Colors.At(2, 1).a, 0.78f);
		Brush.m_Highlight = false;
		Colors = Program.Evaluate(Mapping, Brush, aPalette, -0.25f);
		ASSERT_EQ(Colors.m_Colors.size(), 3u);
		for(const auto &Color : Colors.m_Colors)
			EXPECT_EQ(Color, BLUE);
	}

	TEST(MaterialColor, OnlyIdenticalCoordinatesShareSamplesWhenFlowMoves)
	{
		using ELayout = TSamples::ELayout;
		CColorProgram Program;
		SMapping Mapping{16, vec2(1, 2), 0.f, false};
		const SBrush Brush{EColorSource::HUE, 0, 0, true};
		for(float Offset : {0.f, 0.17f})
		{
			const auto Colors = Program.Evaluate(Mapping, Brush, {}, Offset);
			ASSERT_EQ(Colors.m_Layout, ELayout::COLUMNS);
			ASSERT_EQ(Colors.m_Colors.size(), 17u);
			for(unsigned i = 0; i <= 16; ++i)
				EXPECT_EQ(Colors.At(i, 0), Colors.At(i, 16));
			EXPECT_NE(Colors.At(0, 0), Colors.At(5, 0));
		}
		Mapping.m_Angle = 0.00001f;
		const auto Angled = Program.Evaluate(Mapping, Brush, {}, 0.17f);
		ASSERT_EQ(Angled.m_Layout, ELayout::GRID);
		ASSERT_EQ(Angled.m_Colors.size(), 289u);
		EXPECT_NE(Angled.At(0, 0), Angled.At(0, 16));
		Mapping.m_Extent.x = 0;
		Mapping.m_Angle = 0.75f;
		const auto Rows = Program.Evaluate(Mapping, Brush, {}, 0.17f);
		ASSERT_EQ(Rows.m_Layout, ELayout::ROWS);
		ASSERT_EQ(Rows.m_Colors.size(), 17u);
		EXPECT_EQ(Rows.At(1, 4), Rows.At(16, 4));
		EXPECT_NE(Rows.At(1, 4), Rows.At(1, 9));
		const auto Solid = Program.Evaluate(Mapping, {EColorSource::SOLID, 0, 0, false}, {}, 0.f);
		ASSERT_EQ(Solid.m_Layout, ELayout::SOLID);
		ASSERT_EQ(Solid.m_Colors.size(), 1u);
		EXPECT_EQ(Solid.At(0, 0), Solid.At(16, 16));
	}

	TEST(MaterialColor, InvalidInputCannotExposeColorsFromAnEarlierDraw)
	{
		CColorProgram Program;
		SMapping Mapping{16, vec2(1.f, 1.f), 0.f, true};
		const SBrush Brush{EColorSource::PALETTE, 0, 0, false};
		const ColorRGBA aPalette[] = {RED};
		EXPECT_EQ(Program.Evaluate(Mapping, Brush, aPalette, 0.f).m_Colors.size(), 289u);
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, {}, 0.f).m_Colors.empty());
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, std::numeric_limits<float>::infinity()).m_Colors.empty());
		Mapping.m_Divisions = 17;
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, 0.f).m_Colors.empty());
		Mapping.m_Divisions = 0;
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, 0.f).m_Colors.empty());
		Mapping.m_Divisions = 1;
		EXPECT_EQ(Program.Evaluate(Mapping, Brush, aPalette, 0.f).m_Colors.size(), 4u);
	}
}

TEST(MaterialGridIndices, EverySizeSharesEdgesWithoutChangingCellOrderOrDiagonal)
{
	const SMaterialIndices Table;
	size_t End = 0;
	for(unsigned N = 1; N <= Table.MAX_N; ++N)
	{
		SCOPED_TRACE(N);
		ASSERT_EQ(Table.First(N), End);
		End += Table.Count(N);
		ASSERT_LE(End, std::size(Table.m_aIndices));
		const auto *pGrid = Table.m_aIndices + Table.First(N);
		for(unsigned i = 0; i < N * N; ++i)
		{
			const auto *pCell = pGrid + 6 * i;
			EXPECT_EQ(pCell[0], pCell[3]);
			EXPECT_EQ(pCell[2], pCell[4]);
			EXPECT_EQ(pCell[0] % (N + 1), i % N);
			EXPECT_EQ(pCell[0] / (N + 1), i / N);
			EXPECT_EQ(pCell[1], pCell[0] + 1);
			EXPECT_EQ(pCell[5], pCell[0] + N + 1);
			EXPECT_EQ(pCell[2], pCell[5] + 1);
			ASSERT_LT(pCell[2], (N + 1) * (N + 1));
			if(i % N)
			{
				EXPECT_EQ(pCell[0], pCell[-5]);
				EXPECT_EQ(pCell[5], pCell[-4]);
			}
			if(i >= N)
			{
				const auto *pAbove = pCell - 6 * N;
				EXPECT_EQ(pCell[0], pAbove[5]);
				EXPECT_EQ(pCell[1], pAbove[2]);
			}
		}
	}
	EXPECT_EQ(End, std::size(Table.m_aIndices));
}
