#include <engine/client/text_sweep.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

namespace
{
	using TSweepQuad = std::array<STextSweepVertex, 4>;

	TSweepQuad Glyph(float X = 0.0f, float Y = 0.0f, float Alpha = 1.0f)
	{
		return {{{vec2(X, Y + 10.0f), vec2(100.0f, 230.0f), Alpha},
			{vec2(X + 10.0f, Y + 10.0f), vec2(120.0f, 230.0f), Alpha},
			{vec2(X + 10.0f, Y), vec2(120.0f, 200.0f), Alpha},
			{vec2(X, Y), vec2(100.0f, 200.0f), Alpha}}};
	}

	std::vector<TSweepQuad> Clip(const TSweepQuad &Quad, const STextSweepBand &Band)
	{
		std::vector<TSweepQuad> vResult;
		TextSweepClipQuad(Quad, Band, [&](const TSweepQuad &Fragment) { vResult.push_back(Fragment); });
		return vResult;
	}
}

TEST(TextSweep, NarrowBandCutsInsideASingleGlyph)
{
	const auto vFragments = Clip(Glyph(), {5.0f, 2.0f, 0.0f});
	ASSERT_FALSE(vFragments.empty());
	float Area = 0.0f;
	for(const auto &Fragment : vFragments)
	{
		for(const auto &Vertex : Fragment)
		{
			EXPECT_GE(Vertex.m_Position.x, 3.0f - 0.0001f);
			EXPECT_LE(Vertex.m_Position.x, 7.0f + 0.0001f);
			EXPECT_GE(Vertex.m_Position.y, 0.0f);
			EXPECT_LE(Vertex.m_Position.y, 10.0f);
		}
		for(size_t i = 1; i < 3; ++i)
		{
			const vec2 A = Fragment[i].m_Position - Fragment[0].m_Position;
			const vec2 B = Fragment[i + 1].m_Position - Fragment[0].m_Position;
			Area += std::abs(A.x * B.y - A.y * B.x) * 0.5f;
		}
	}
	EXPECT_NEAR(Area, 40.0f, 0.001f);
}

TEST(TextSweep, IndexedPairsKeepTheExactLegacyTriangleOrderAndVertexData)
{
	using TTriangle = std::array<STextSweepVertex, 3>;
	for(float Slant : {0.f, 0.25f, -0.35f})
	{
		const STextSweepBand Band{5.1f, 2.7f, Slant};
		const auto Quad = Glyph();
		const auto Triangles = [&](bool Indexed) {
			std::vector<TTriangle> vTriangles;
			TextSweepClipQuad(Quad, Band, [&](const TSweepQuad &Fragment) {
				vTriangles.push_back({Fragment[0], Fragment[1], Fragment[2]});
				if(Fragment[2].m_Position != Fragment[3].m_Position)
					vTriangles.push_back({Fragment[0], Fragment[2], Fragment[3]});
			}, Indexed);
			return vTriangles;
		};
		const auto vIndexed = Triangles(true);
		const auto vLegacy = Triangles(false);
		ASSERT_EQ(vIndexed.size(), vLegacy.size());
		EXPECT_LT(Clip(Quad, Band).size(), vLegacy.size());
		for(size_t i = 0; i < vLegacy.size(); ++i)
			for(size_t Corner = 0; Corner < 3; ++Corner)
			{
				EXPECT_EQ(vIndexed[i][Corner].m_Position, vLegacy[i][Corner].m_Position);
				EXPECT_EQ(vIndexed[i][Corner].m_TexCoord, vLegacy[i][Corner].m_TexCoord);
				EXPECT_EQ(vIndexed[i][Corner].m_Alpha, vLegacy[i][Corner].m_Alpha);
			}
	}
}

TEST(TextSweep, ClippingPreservesAtlasCoordinatesAndFadesAtBothEdges)
{
	const auto Quad = Glyph(20.0f, 30.0f, 0.4f);
	const auto Original = Quad;
	const auto vFragments = Clip(Quad, {34.0f, 2.0f, 0.25f});
	ASSERT_FALSE(vFragments.empty());
	float MinAlpha = 1.0f;
	float MaxAlpha = 0.0f;
	for(const auto &Fragment : vFragments)
	{
		for(const auto &Vertex : Fragment)
		{
			EXPECT_NEAR(Vertex.m_TexCoord.x, 100.0f + (Vertex.m_Position.x - 20.0f) * 2.0f, 0.0001f);
			EXPECT_NEAR(Vertex.m_TexCoord.y, 200.0f + (Vertex.m_Position.y - 30.0f) * 3.0f, 0.0001f);
			EXPECT_GE(Vertex.m_Alpha, 0.0f);
			EXPECT_LE(Vertex.m_Alpha, 0.4f);
			MinAlpha = std::min(MinAlpha, Vertex.m_Alpha);
			MaxAlpha = std::max(MaxAlpha, Vertex.m_Alpha);
		}
	}
	EXPECT_NEAR(MinAlpha, 0.0f, 0.0001f);
	EXPECT_NEAR(MaxAlpha, 0.4f, 0.0001f);
	for(size_t i = 0; i < Quad.size(); ++i)
	{
		EXPECT_EQ(Quad[i].m_Position, Original[i].m_Position);
		EXPECT_EQ(Quad[i].m_TexCoord, Original[i].m_TexCoord);
		EXPECT_EQ(Quad[i].m_Alpha, Original[i].m_Alpha);
	}
}

TEST(TextSweepLayout, LongAnimationReusesProjectionUntilLayoutOrSlantChanges)
{
	CTextSweepLayout Layout;
	for(size_t i = 0; i < 32; ++i)
		Layout.AddQuad(1, i);
	STextSweepBand Band{0.f, 2.f, 0.f};
	size_t Visited = 0;
	const auto Project = [&](size_t i, STextSweepBounds &Bounds) {
		++Visited;
		const float X = static_cast<float>(i) * 4.f;
		Bounds.Include(Band.Project({X, 2.f}));
		Bounds.Include(Band.Project({X + 2.f, 2.f}));
	};
	auto Visible = Layout.Visible(0, Band, 0.5f, Project);
	EXPECT_EQ(Band.m_Center, 63.f);
	EXPECT_EQ(Visited, 32u);
	EXPECT_LE(Visible.m_Begin, 15u);
	EXPECT_GE(Visible.m_End, 17u);
	EXPECT_LT(Visible.m_End - Visible.m_Begin, 32u);

	Band.m_HalfWidth = 1.f;
	Visible = Layout.Visible(0, Band, 0.25f, Project);
	EXPECT_EQ(Visited, 32u);
	EXPECT_EQ(Band.m_Center, 31.f);
	Band.m_Center = -100.f;
	Visible = Layout.Visible(0, Band, std::nullopt, Project);
	EXPECT_EQ(Visible.m_Begin, Visible.m_End);
	EXPECT_EQ(Visited, 32u);

	Band.m_Slant = -0.5f;
	Layout.Visible(0, Band, 0.5f, Project);
	EXPECT_EQ(Band.m_Center, 62.f);
	EXPECT_EQ(Visited, 64u);
	Layout.AddQuad(1, 32);
	Layout.Visible(0, Band, 0.5f, Project);
	EXPECT_EQ(Band.m_Center, 64.f);
	EXPECT_EQ(Visited, 97u);

	Layout.Clear();
	for(size_t i = 0; i < 32; ++i)
		Layout.AddQuad(1, i);
	Layout.Visible(0, Band, 0.5f, Project);
	EXPECT_EQ(Band.m_Center, 62.f);
	EXPECT_EQ(Visited, 129u);
}

TEST(TextSweepLayout, OverlappingAndReorderedGlyphsKeepEveryVisibleFragment)
{
	CTextSweepLayout Layout;
	std::vector<TSweepQuad> vQuads;
	for(size_t i = 0; i < 181; ++i)
	{
		Layout.AddQuad(i < 12 ? 1 : 3, i);
		const float Offset = i == 24 ? 69.f : (i == 172 ? -81.f : 0.f);
		vQuads.push_back(Glyph(static_cast<float>(i) + Offset, static_cast<float>(i % 19) - 7.f));
	}

	const auto Full = Layout.Line(1);
	for(float Center : {18.f, 39.f, 90.f, 128.f, 178.f})
	{
		STextSweepBand Band{Center, 1.5f, 0.28f};
		const auto Visible = Layout.Visible(1, Band, std::nullopt, [&](size_t i, STextSweepBounds &Bounds) {
			for(const auto &Vertex : vQuads.at(i))
				Bounds.Include(Band.Project(Vertex.m_Position));
		});
		ASSERT_LE(Visible.m_Begin, Visible.m_End);
		ASSERT_LE(Visible.m_End, Full.m_End);
		ASSERT_GE(Visible.m_Begin, Full.m_Begin);
		for(size_t i = Full.m_Begin; i < Full.m_End; ++i)
			if(!Clip(vQuads[i], Band).empty())
				EXPECT_TRUE(Visible.m_Begin <= i && i < Visible.m_End) << Center << " " << i;
	}
}

TEST(TextSweepLayout, ShortLyricsUseTheCharacterFrontierWithoutBuildingAnIndex)
{
	CTextSweepLayout Layout;
	Layout.AddQuad(1, 0);
	Layout.AddQuad(1, 1);
	STextSweepBand Band{42.f, 1.f, 0.28f};
	const auto Visible = Layout.Visible(0, Band, std::nullopt, [](size_t, STextSweepBounds &) { ADD_FAILURE(); });
	EXPECT_EQ(Band.m_Center, 42.f);
	EXPECT_EQ(Visible.m_Begin, 0u);
	EXPECT_EQ(Visible.m_End, 2u);
}

TEST(TextSweepLayout, EachSelectedLineContainsOnlyItsOwnGlyphs)
{
	CTextSweepLayout Layout;
	Layout.AddQuad(1, 0);
	Layout.AddQuad(1, 1);
	Layout.AddQuad(2, 2);
	Layout.AddQuad(2, 3);
	Layout.AddQuad(2, 4);
	Layout.AddQuad(3, 5);
	ASSERT_EQ(Layout.LineCount(), 3);
	EXPECT_EQ(Layout.Line(0).m_Begin, 0u);
	EXPECT_EQ(Layout.Line(0).m_End, 2u);
	EXPECT_EQ(Layout.Line(1).m_Begin, 2u);
	EXPECT_EQ(Layout.Line(1).m_End, 5u);
	EXPECT_EQ(Layout.Line(2).m_Begin, 5u);
	EXPECT_EQ(Layout.Line(2).m_End, 6u);
}

TEST(TextSweepLayout, PrefixAndBlankLinesDoNotAddEmptySweepSteps)
{
	CTextSweepLayout Layout;
	Layout.AddQuad(6, 0);
	Layout.AddQuad(6, 1);
	Layout.AddQuad(9, 2);
	ASSERT_EQ(Layout.LineCount(), 2);
	EXPECT_EQ(Layout.Line(0).m_Begin, 0u);
	EXPECT_EQ(Layout.Line(0).m_End, 2u);
	EXPECT_EQ(Layout.Line(1).m_Begin, 2u);
	EXPECT_EQ(Layout.Line(1).m_End, 3u);
}

TEST(TextSweepLayout, ContinuingAnAppendExtendsTheExistingLine)
{
	CTextSweepLayout Layout;
	Layout.AddQuad(1, 0);
	EXPECT_EQ(Layout.Line(0).m_End, 1u);
	Layout.AddQuad(1, 1);
	EXPECT_EQ(Layout.LineCount(), 1);
	EXPECT_EQ(Layout.Line(0).m_Begin, 0u);
	EXPECT_EQ(Layout.Line(0).m_End, 2u);
}

TEST(TextSweepLayout, RebuildingDiscardsPreviousWrapRanges)
{
	CTextSweepLayout Layout;
	Layout.AddQuad(1, 0);
	Layout.AddQuad(2, 1);
	Layout.Clear();
	EXPECT_EQ(Layout.LineCount(), 0);
	Layout.AddQuad(1, 0);
	Layout.AddQuad(1, 1);
	ASSERT_EQ(Layout.LineCount(), 1);
	EXPECT_EQ(Layout.Line(0).m_Begin, 0u);
	EXPECT_EQ(Layout.Line(0).m_End, 2u);
	EXPECT_EQ(Layout.Line(1).m_Begin, Layout.Line(1).m_End);
}

TEST(TextSweepLayout, MissingLinesHaveAnEmptyRange)
{
	CTextSweepLayout Layout;
	EXPECT_EQ(Layout.Line(0).m_Begin, Layout.Line(0).m_End);
	Layout.AddQuad(1, 0);
	for(int Index : {-1, 1, 2})
		EXPECT_EQ(Layout.Line(Index).m_Begin, Layout.Line(Index).m_End);
}

TEST(TextSweep, TravelStartsAndEndsOutsideTheSelectedLine)
{
	const float Start = TextSweepCenter(0.0f, 40.0f, 2.0f, 0.0f);
	const float End = TextSweepCenter(0.0f, 40.0f, 2.0f, 1.0f);
	EXPECT_TRUE(Clip(Glyph(), {Start, 2.0f, 0.0f}).empty());
	EXPECT_TRUE(Clip(Glyph(30.0f), {End, 2.0f, 0.0f}).empty());
	const float Middle = TextSweepCenter(0.0f, 40.0f, 2.0f, 0.5f);
	EXPECT_FALSE(Clip(Glyph(15.0f), {Middle, 2.0f, 0.0f}).empty());
}

TEST(TextSweep, MovingTheBandMovesFragmentsWithinOneCharacter)
{
	for(float Center : {3.0f, 3.25f, 3.5f})
	{
		const auto vFragments = Clip(Glyph(), {Center, 1.0f, 0.0f});
		ASSERT_FALSE(vFragments.empty());
		float MinX = 10.0f;
		float MaxX = 0.0f;
		for(const auto &Fragment : vFragments)
		{
			for(const auto &Vertex : Fragment)
			{
				MinX = std::min(MinX, Vertex.m_Position.x);
				MaxX = std::max(MaxX, Vertex.m_Position.x);
			}
		}
		EXPECT_NEAR(MinX, Center - 1.0f, 0.0001f);
		EXPECT_NEAR(MaxX, Center + 1.0f, 0.0001f);
	}
}

TEST(TextSweep, InvisibleGlyphsDoNotBecomeVisible)
{
	const auto vFragments = Clip(Glyph(0.0f, 0.0f, 0.0f), {5.0f, 2.0f, 0.0f});
	ASSERT_FALSE(vFragments.empty());
	for(const auto &Fragment : vFragments)
		for(const auto &Vertex : Fragment)
			EXPECT_FLOAT_EQ(Vertex.m_Alpha, 0.0f);
}

TEST(TextSweep, InvalidOrDistantBandsProduceNoFragments)
{
	const float NaN = std::numeric_limits<float>::quiet_NaN();
	const float Infinity = std::numeric_limits<float>::infinity();
	for(const auto &Band : std::array<STextSweepBand, 7>{
		    STextSweepBand{-10.0f, 1.0f, 0.0f}, {20.0f, 1.0f, 0.0f}, {5.0f, 0.0f, 0.0f},
		    {5.0f, -1.0f, 0.0f}, {NaN, 1.0f, 0.0f}, {5.0f, Infinity, 0.0f}, {5.0f, 1.0f, NaN}})
		EXPECT_TRUE(Clip(Glyph(), Band).empty());
}
