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
		ASSERT_EQ(Colors.size(), 9u);
		EXPECT_EQ(Colors[4], RED);
		EXPECT_EQ(Colors[5], GREEN);
		aPalette[0] = BLUE;
		Colors = Program.Evaluate(Mapping, Brush, aPalette, 0.25f);
		ASSERT_EQ(Colors.size(), 9u);
		EXPECT_EQ(Colors[4], BLUE);
		Colors = Program.Evaluate(Mapping, Brush, aPalette, 0.75f);
		ASSERT_EQ(Colors.size(), 9u);
		EXPECT_EQ(Colors[4], GREEN);
		EXPECT_EQ(Colors[5], BLUE);
	}

	TEST(MaterialColor, HighlightModulatesTheSameColorsWithoutChangingGeometry)
	{
		CColorProgram Program;
		const SMapping Mapping{2, vec2(1.f, 1.f), 0.f, false};
		SBrush Brush{EColorSource::PALETTE, 0, 0, true};
		const ColorRGBA aPalette[] = {BLUE};
		auto Colors = Program.Evaluate(Mapping, Brush, aPalette, -0.25f);
		ASSERT_EQ(Colors.size(), 9u);
		EXPECT_FLOAT_EQ(Colors[4].a, 1.f);
		EXPECT_GT(Colors[4].r, 0.f);
		EXPECT_FLOAT_EQ(Colors[5].a, 0.78f);
		Brush.m_Highlight = false;
		Colors = Program.Evaluate(Mapping, Brush, aPalette, -0.25f);
		ASSERT_EQ(Colors.size(), 9u);
		for(const auto &Color : Colors)
			EXPECT_EQ(Color, BLUE);
	}

	TEST(MaterialColor, InvalidInputCannotExposeColorsFromAnEarlierDraw)
	{
		CColorProgram Program;
		SMapping Mapping{16, vec2(1.f, 1.f), 0.f, true};
		const SBrush Brush{EColorSource::PALETTE, 0, 0, false};
		const ColorRGBA aPalette[] = {RED};
		EXPECT_EQ(Program.Evaluate(Mapping, Brush, aPalette, 0.f).size(), 289u);
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, {}, 0.f).empty());
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, std::numeric_limits<float>::infinity()).empty());
		Mapping.m_Divisions = 17;
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, 0.f).empty());
		Mapping.m_Divisions = 0;
		EXPECT_TRUE(Program.Evaluate(Mapping, Brush, aPalette, 0.f).empty());
		Mapping.m_Divisions = 1;
		EXPECT_EQ(Program.Evaluate(Mapping, Brush, aPalette, 0.f).size(), 4u);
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
