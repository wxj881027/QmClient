#include <engine/client/text_geometry.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
	STextCharQuad Glyph(float Left, float Top, float Right, float Bottom)
	{
		STextCharQuad Result;
		for(auto &Vertex : Result.m_aVertices)
			Vertex.m_U = Vertex.m_V = 0.f;
		Result.m_aVertices[0].m_X = Result.m_aVertices[3].m_X = Left;
		Result.m_aVertices[1].m_X = Result.m_aVertices[2].m_X = Right;
		Result.m_aVertices[0].m_Y = Result.m_aVertices[1].m_Y = Bottom;
		Result.m_aVertices[2].m_Y = Result.m_aVertices[3].m_Y = Top;
		return Result;
	}
}

TEST(TextGeometry, AnOverhangingGlyphAndASecondViewKeepTheContainerVisible)
{
	const CScreenRect First(0, 0, 100, 80);
	const CScreenRect Second(100, 0, 100, 80);
	CTextGeometry Mesh;
	Mesh.m_vCharacterQuads.push_back(Glyph(110, 0, 120, 10));
	EXPECT_TRUE(Mesh.Outside(First));
	EXPECT_FALSE(Mesh.Outside(Second));
	Mesh.BeginAppend(true);
	Mesh.m_vCharacterQuads.push_back(Glyph(104, 20, 99, 30));
	EXPECT_FALSE(Mesh.Outside(First));
	Mesh.Clear();
	Mesh.BeginAppend(true);
	Mesh.m_vCharacterQuads.push_back(Glyph(-20, -30, -5, -1));
	EXPECT_TRUE(Mesh.Outside(First));
	Mesh.m_SelectionQuadContainerIndex = 0;
	EXPECT_FALSE(Mesh.Outside(First));
}

TEST(TextGeometry, VisibleOutlineCopiesSurviveWhenTheBodyLeavesTheScreen)
{
	const CScreenRect Screen(20.f, 10.f, 100.f, 90.f);
	CTextGeometry Mesh;
	Mesh.m_vCharacterQuads.push_back(Glyph(0.f, 0.f, 8.f, 10.f));
	ASSERT_TRUE(Mesh.Outside(Screen));
	const ColorRGBA Red(1.f, 0.f, 0.f, 0.25f);
	const ColorRGBA Blue(0.f, 0.f, 1.f, 0.5f);
	IGraphics::STextOutlineLayer aLayers[] = {
		{{11.f, 10.f}, Red},
		{{12.125f, 10.f}, Red},
		{{15.f, -1.f}, Red},
		{{12.125f, 10.f}, Blue},
		{{12.125f, 10.f}, Red},
		{{125.f, 10.f}, Blue}};
	const auto Visible = Mesh.KeepVisible(Screen, aLayers);
	ASSERT_EQ(Visible.size(), 3u);
	EXPECT_EQ(Visible[0].m_Color, Red);
	EXPECT_EQ(Visible[1].m_Color, Blue);
	EXPECT_EQ(Visible[2].m_Color, Red);
	for(const auto &Layer : Visible)
		EXPECT_EQ(Layer.m_Offset, vec2(12.125f, 10.f));
	EXPECT_TRUE(Mesh.KeepVisible(CScreenRect(500.f, 500.f, 100.f, 100.f), Visible).empty());
}

TEST(TextGeometry, DynamicLiftIsAppliedBeforeRejectingTheGradientGrid)
{
	const CTextViewport View(CScreenRect(10.f, 20.f, 90.f, 80.f));
	const auto Letter = Glyph(12.f, 105.f, 27.f, 109.f);
	EXPECT_TRUE(View.OutsideQuad(Letter));
	EXPECT_TRUE(View.SkipGrid(Letter, 0.f));
	EXPECT_FALSE(View.SkipGrid(Letter, 6.f));
	EXPECT_TRUE(View.SkipGrid(Letter, 95.f));
	EXPECT_FALSE(View.SkipGrid(Glyph(21, 34, 14, 23), 0.f));
	EXPECT_FALSE(View.SkipGrid(Glyph(100, 20, 107, 40), 0.f));
	EXPECT_FALSE(View.SkipGrid(Glyph(100.001f, 20, 107, 40), 0.f));
	EXPECT_TRUE(View.SkipGrid(Glyph(102, 20, 107, 40), 0.f));
	EXPECT_TRUE(View.SkipGrid(Glyph(40, 30, 40, 30), 0.f));
}

TEST(TextGeometry, CaptureInvalidProjectionAndNonfiniteGeometryDoNotCull)
{
	CTextGeometry Mesh;
	Mesh.m_vCharacterQuads.push_back(Glyph(-50.f, -60.f, -45.f, -30.f));
	const float Invalid = std::numeric_limits<float>::quiet_NaN();
	EXPECT_FALSE(Mesh.Outside(CScreenRect(0, 0, 0, 100)));
	EXPECT_FALSE(Mesh.Outside(CScreenRect(0, 0, -30, 100)));
	EXPECT_FALSE(Mesh.Outside(CScreenRect(0, Invalid, 100, 100)));
	const CScreenRect Screen(0, 0, 100, 100);
	const CTextViewport View(Screen);
	ASSERT_TRUE(Mesh.Outside(Screen));
	Mesh.BeginAppend(true);
	Mesh.m_vCharacterQuads.push_back(Glyph(Invalid, 35, 40, 45));
	EXPECT_FALSE(Mesh.Outside(Screen));
	EXPECT_FALSE(View.SkipGrid(Mesh.m_vCharacterQuads.back(), 0.f));
	EXPECT_FALSE(View.SkipGrid(Mesh.m_vCharacterQuads.front(), Invalid));
	EXPECT_FALSE(CTextViewport().SkipGrid(Glyph(0, 0, 0, 0), 0.f));
}

TEST(TextGeometry, InvisibleReplacementsRemainPendingUntilTheNextUpload)
{
	const CScreenRect First(0, 0, 100, 80);
	const CScreenRect Second(100, 0, 100, 80);
	CTextGeometry Mesh;
	EXPECT_TRUE(Mesh.NeedsUpload());
	Mesh.m_QuadBufferContainerIndex = 0;
	Mesh.m_QuadBufferObjectIndex = 7;
	Mesh.Uploaded(1);
	EXPECT_FALSE(Mesh.NeedsUpload());
	Mesh.Clear();
	Mesh.BeginAppend(true);
	Mesh.m_vCharacterQuads.push_back(Glyph(112, 10, 118, 20));
	Mesh.BeginAppend(true);
	Mesh.m_vCharacterQuads.push_back(Glyph(119, 10, 125, 20));
	EXPECT_TRUE(Mesh.Outside(First));
	EXPECT_TRUE(Mesh.NeedsUpload());
	EXPECT_FALSE(Mesh.Outside(Second));
	EXPECT_TRUE(Mesh.NeedsUpload());
	Mesh.Uploaded(2);
	EXPECT_FALSE(Mesh.NeedsUpload());
	Mesh.BeginAppend(false);
	Mesh.m_vCharacterQuads.push_back(Glyph(90, 10, 98, 20));
	EXPECT_FALSE(Mesh.NeedsUpload());
	EXPECT_FALSE(Mesh.Outside(First));
}

TEST(TextGeometry, ManualRebuildNeverCullsTheOldBufferAgainstUnpublishedCoordinates)
{
	CTextGeometry Mesh;
	Mesh.m_QuadBufferObjectIndex = 4;
	Mesh.m_QuadBufferContainerIndex = 9;
	Mesh.Uploaded(2);
	Mesh.Clear();
	Mesh.BeginAppend(false);
	Mesh.AppendGlyph(9, 8) = Glyph(400, 300, 409, 308);
	const CScreenRect View(0, 0, 100, 80);
	EXPECT_FALSE(Mesh.Outside(View));
	EXPECT_FALSE(Mesh.NeedsUpload());
	EXPECT_EQ(Mesh.ResidentQuads(), 2u);
	Mesh.Uploaded(1);
	EXPECT_TRUE(Mesh.Outside(View));
	EXPECT_EQ(Mesh.ResidentQuads(), 1u);
}

TEST(TextGeometry, UploadOmitsPointPrimitivesWithoutChangingCursorAndSweepRecords)
{
	CTextGeometry Mesh;
	Mesh.AppendGlyph(8, 10) = Glyph(10, 5, 18, 15);
	Mesh.AppendGlyph(0, 0) = Glyph(19, 15, 19, 15);
	auto &Last = Mesh.AppendGlyph(11, 9);
	Last = Glyph(22, 5, 33, 14);
	Last.m_aVertices[0].m_Color = GL_SColor(50, 100, 150, 200);
	Last.m_aVertices[1].m_U = 120.25f;
	STextCharQuad aStorage[3];
	const auto Upload = Mesh.UploadData(aStorage);
	ASSERT_EQ(Upload.size(), 2u);
	EXPECT_FLOAT_EQ(Upload[0].m_aVertices[0].m_X, 10.f);
	EXPECT_FLOAT_EQ(Upload[1].m_aVertices[0].m_X, 22.f);
	EXPECT_EQ(Upload[1].m_aVertices[0].m_Color, Last.m_aVertices[0].m_Color);
	EXPECT_FLOAT_EQ(Upload[1].m_aVertices[1].m_U, 120.25f);
	Mesh.Uploaded(Upload.size());
	EXPECT_EQ(Mesh.ResidentQuads(), 2u);
	ASSERT_EQ(Mesh.m_vCharacterQuads.size(), 3u);
	EXPECT_FLOAT_EQ(Mesh.m_vCharacterQuads[1].m_aVertices[0].m_X, 19.f);
	const auto Full = Mesh.UploadData(std::span(aStorage).first(1));
	EXPECT_EQ(Full.data(), Mesh.m_vCharacterQuads.data());
	EXPECT_EQ(Full.size(), 3u);
	EXPECT_EQ(Mesh.ResidentQuads(), 2u);
}

TEST(TextGeometry, SpaceOnlyContainersKeepARecordAndReconstructionResumesDirectUpload)
{
	CTextGeometry Mesh;
	Mesh.AppendGlyph(0, 0) = Glyph(0, 0, 0, 0);
	Mesh.AppendGlyph(0, 0) = Glyph(8, 0, 8, 0);
	STextCharQuad aStorage[2];
	EXPECT_EQ(Mesh.UploadData(aStorage).size(), 1u);
	Mesh.Clear();
	Mesh.BeginAppend(true);
	Mesh.AppendGlyph(1, 1) = Glyph(5, 5, 6, 6);
	Mesh.AppendGlyph(1, 1) = Glyph(6, 5, 7, 6);
	const auto Upload = Mesh.UploadData(aStorage);
	EXPECT_EQ(Upload.size(), 2u);
	EXPECT_EQ(Upload.data(), Mesh.m_vCharacterQuads.data());
}
