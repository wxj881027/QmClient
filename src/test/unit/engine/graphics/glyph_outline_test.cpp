#include <engine/client/glyph_lookup_cache.h>
#include <engine/client/glyph_outline.h>
#include <engine/client/qm_glyph_geometry.h>
#include <engine/client/qm_glyph_mesh.h>

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <vector>

TEST(QmGlyphReadyQueue, SkippedRowsAndRecycledSlotsPreserveOrderAcrossBatches)
{
	using TQueue = CQmGlyphReadyQueue<int>;
	using EAction = TQueue::EAction;
	TQueue Queue;
	Queue.Push(5, 1);
	Queue.Push(15, 2);
	Queue.Push(15, 3);
	Queue.Push(10, 4);
	std::vector<int> vOrder;
	Queue.Consume([&](int Value) {
		vOrder.push_back(Value);
		return Value == 2 ? EAction::SKIP : Value == 4 ? EAction::STOP : EAction::TAKE;
	});
	EXPECT_EQ(vOrder, (std::vector<int>{2, 3, 4}));
	EXPECT_EQ(Queue.size(), 3u);
	Queue.Push(15, 5);
	Queue.Push(0, 6);
	vOrder.clear();
	Queue.Consume([&](int Value) {
		vOrder.push_back(Value);
		return EAction::TAKE;
	});
	EXPECT_EQ(vOrder, (std::vector<int>{2, 5, 4, 1, 6}));
	EXPECT_TRUE(Queue.empty());
	Queue.Push(14, 7);
	Queue.clear();
	Queue.Push(14, 8);
	Queue.Consume([](int Value) {
		EXPECT_EQ(Value, 8);
		return EAction::TAKE;
	});
	EXPECT_TRUE(Queue.empty());
}

TEST(QmGlyphMesh, WindingUsesOppositeChannelsWhileEvenOddKeepsNestedOrder)
{
	SQmGlyphGeometry Geometry;
	Geometry.m_vContours.resize(2);
	for(int i = 0; i < 2; ++i)
	{
		auto &Contour = Geometry.m_vContours[i];
		Contour.m_Depth = i;
		Contour.m_WindingSign = i == 0 ? -1 : 1;
		Contour.m_vTriangles.emplace_back().m_aPoints[0] = {0.5f, static_cast<float>(i)};
	}
	SQmGlyphMesh Mesh;
	ASSERT_TRUE(Mesh.Compile(Geometry));
	ASSERT_EQ(Mesh.m_vTriangles.size(), 2u);
	EXPECT_EQ(Mesh.m_vTriangles[0][0].m_Color, GL_SColor(16, 0, 0, 255));
	EXPECT_EQ(Mesh.m_vTriangles[0][0].m_Pos, vec2(1, 2));
	EXPECT_EQ(Mesh.m_vTriangles[1][0].m_Color, GL_SColor(0, 16, 0, 255));
	Geometry.m_FillRule = EQmGlyphFillRule::EVEN_ODD;
	ASSERT_TRUE(Mesh.Compile(Geometry));
	ASSERT_EQ(Mesh.m_vTriangles.size(), 2u);
	EXPECT_EQ(Mesh.m_vTriangles[0][0].m_Color, GL_SColor(0, 0, 0, 255));
	EXPECT_EQ(Mesh.m_vTriangles[0][0].m_Pos, vec2(1, 0));
	EXPECT_EQ(Mesh.m_vTriangles[1][0].m_Color, GL_SColor(255, 255, 255, 255));
}

TEST(QmGlyphRasterScratch, ReusesStorageWithoutAliasingFillOutlineOrNestedGlyphs)
{
	CQmGlyphRasterScratch Scratch;
	uint8_t *pFirst = nullptr;
	{
		const CQmGlyphRasterScratch::CLease First(Scratch, 17 * 19);
		ASSERT_TRUE(First);
		pFirst = First.Fill();
		EXPECT_GE(First.Outline() - First.Fill(), 17 * 19);
		First.Fill()[17 * 19 - 1] = 92;
		First.Outline()[0] = 153;
		{
			const CQmGlyphRasterScratch::CLease Nested(Scratch, 15);
			ASSERT_TRUE(Nested);
			EXPECT_NE(Nested.Fill(), First.Fill());
			Nested.Fill()[14] = 201;
			Nested.Outline()[0] = 31;
		}
		EXPECT_EQ(First.Fill()[17 * 19 - 1], 92);
		EXPECT_EQ(First.Outline()[0], 153);
	}
	const CQmGlyphRasterScratch::CLease Reused(Scratch, 64);
	ASSERT_TRUE(Reused);
	EXPECT_EQ(Reused.Fill(), pFirst);
}

TEST(QmGlyphRasterScratch, OversizedOrInvalidRequestsLeaveReusableStorageIntact)
{
	CQmGlyphRasterScratch Scratch;
	uint8_t *pFirst = nullptr;
	{
		const CQmGlyphRasterScratch::CLease First(Scratch, 256);
		ASSERT_TRUE(First);
		pFirst = First.Fill();
	}
	{
		const CQmGlyphRasterScratch::CLease Large(Scratch, CQmGlyphRasterScratch::MAX_RETAINED_PIXELS + 1);
		ASSERT_TRUE(Large);
		Large.Outline()[CQmGlyphRasterScratch::MAX_RETAINED_PIXELS] = 42;
	}
	const CQmGlyphRasterScratch::CLease Overflow(Scratch, std::numeric_limits<size_t>::max());
	EXPECT_FALSE(Overflow);
	EXPECT_EQ(Overflow.Fill(), nullptr);
	EXPECT_EQ(Overflow.Outline(), nullptr);
	const CQmGlyphRasterScratch::CLease Empty(Scratch, 0);
	EXPECT_FALSE(Empty);
	const CQmGlyphRasterScratch::CLease Reused(Scratch, 256);
	ASSERT_TRUE(Reused);
	EXPECT_EQ(Reused.Fill(), pFirst);
}

TEST(QmGlyphOutline, IntegerRadiiRetainExistingCoverage)
{
	std::array<unsigned char, 121> Input{}, Legacy{}, Continuous{};
	Input[0] = 127;
	Input[60] = 255;
	Input[120] = 200;
	for(int Radius = 0; Radius <= 4; ++Radius)
	{
		QmGrowGlyphOutline(Input.data(), Legacy.data(), 11, 11, Radius);
		QmGrowGlyphOutlineContinuous(Input.data(), Continuous.data(), 11, 11, Radius);
		EXPECT_EQ(Continuous, Legacy) << Radius;
	}
}

TEST(QmGlyphOutline, KernelPreservesByteCoverageInAllQuadrants)
{
	std::array<unsigned char, 25> Input{}, Output{};
	Input[12] = 255;
	QmGrowGlyphOutline(Input.data(), Output.data(), 5, 5, 2);
	const std::array<unsigned char, 25> Integer = {
		43, 194, 255, 194, 43,
		194, 255, 255, 255, 194,
		255, 255, 255, 255, 255,
		194, 255, 255, 255, 194,
		43, 194, 255, 194, 43};
	EXPECT_EQ(Output, Integer);

	Input[12] = 200;
	QmGrowGlyphOutlineContinuous(Input.data(), Output.data(), 5, 5, 1.5f);
	const std::array<unsigned char, 25> Fractional = {
		0, 52, 100, 52, 0,
		52, 200, 200, 200, 52,
		100, 200, 200, 200, 100,
		52, 200, 200, 200, 52,
		0, 52, 100, 52, 0};
	EXPECT_EQ(Output, Fractional);
}

TEST(QmGlyphOutline, FractionalRadiusChangesCoverageGraduallyAndPreservesFill)
{
	std::array<unsigned char, 25> Input{}, Smaller{}, Larger{};
	Input[12] = 255;
	Input[0] = 120;
	QmGrowGlyphOutlineContinuous(Input.data(), Smaller.data(), 5, 5, 0.5f);
	QmGrowGlyphOutlineContinuous(Input.data(), Larger.data(), 5, 5, 0.75f);
	EXPECT_GT(Smaller[13], 0);
	EXPECT_LT(Smaller[13], Larger[13]);
	EXPECT_LT(Larger[13], 255);
	for(size_t i = 0; i < Input.size(); ++i)
	{
		EXPECT_GE(Smaller[i], Input[i]);
		EXPECT_GE(Larger[i], Smaller[i]);
	}
}

TEST(QmGlyphOutline, RadiusThresholdDoesNotDoubleWorldThickness)
{
	for(int Size : {17, 18, 48, 49, 128})
		EXPECT_NEAR(QmNameplateGlyphOutlineRadius(Size) / Size, 0.05f, 0.000001f);
	EXPECT_FLOAT_EQ(QmNameplateGlyphOutlineRadius(-100), 0.3f);
	EXPECT_FLOAT_EQ(QmNameplateGlyphOutlineRadius(1000), 6.4f);
}

TEST(QmGlyphOutline, ClippedSinglePixelAndEmptyBuffersAreSafe)
{
	unsigned char Input = 177, Output = 0;
	QmGrowGlyphOutlineContinuous(&Input, &Output, 1, 1, 6.4f);
	EXPECT_EQ(Output, Input);
	QmGrowGlyphOutlineContinuous(nullptr, nullptr, 0, 0, 0.0f);
	QmGrowGlyphOutlineContinuous(&Input, &Output, 1, 1, 0.0f);
	EXPECT_EQ(Output, Input);
}

TEST(QmGlyphGeometry, NestedContourBecomesHoleAndTriangulatesIndependently)
{
	FT_Vector aPoints[] = {
		{0, 0},
		{256, 0},
		{256, 256},
		{0, 256},
		{64, 64},
		{64, 192},
		{192, 192},
		{192, 64},
	};
	// FT_Outline 的 tags/contours 在 FreeType 2.11 之前的头文件里是 char*/short*，
	// 之后改成 unsigned char*/unsigned short*。本地与 CI 用的版本不一致，
	// 直接赋值总有一侧是非法隐式转换，按目标字段类型显式转换。
	unsigned char aTags[] = {
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
		FT_CURVE_TAG_ON,
	};
	unsigned short aContours[] = {3, 7};
	FT_Outline Outline{};
	Outline.n_contours = 2;
	Outline.n_points = 8;
	Outline.points = aPoints;
	Outline.tags = reinterpret_cast<decltype(Outline.tags)>(aTags);
	Outline.contours = reinterpret_cast<decltype(Outline.contours)>(aContours);
	Outline.flags = FT_OUTLINE_NONE;
	FT_Glyph_Metrics Metrics{};
	Metrics.width = 256;
	Metrics.height = 256;
	Metrics.horiBearingX = 0;
	Metrics.horiBearingY = 256;
	Metrics.horiAdvance = 320;

	SQmGlyphGeometry Geometry;
	ASSERT_TRUE(QmBuildGlyphGeometry(Outline, Metrics, 16, false, false, Geometry));
	ASSERT_EQ(Geometry.m_vContours.size(), 2u);
	EXPECT_EQ(Geometry.m_FillRule, EQmGlyphFillRule::NON_ZERO);
	EXPECT_EQ(Geometry.m_vContours[0].m_Depth, 0);
	EXPECT_EQ(Geometry.m_vContours[1].m_Depth, 1);
	EXPECT_NE(Geometry.m_vContours[0].m_WindingSign, Geometry.m_vContours[1].m_WindingSign);
	EXPECT_GT(Geometry.m_vContours[0].m_vTriangles.size(), 0u);
	EXPECT_GT(Geometry.m_vContours[1].m_vTriangles.size(), 0u);
}

TEST(QmGlyphGeometry, GpuCoverageDownsampleUsesWhiteBackground)
{
	std::array<uint8_t, 16> aRgba{};
	aRgba.fill(255);
	std::array<uint8_t, 4> aFill{};
	ASSERT_TRUE(QmDownsampleGpuGlyphCoverage(aRgba.data(), 2, 2, 0, 0, 1, 1, 2, EQmGlyphFillRule::EVEN_ODD, aFill.data()));
	EXPECT_EQ(aFill[0], 0);

	for(int y = 0; y < 2; ++y)
		for(int x = 0; x < 2; ++x)
			for(int Channel = 0; Channel < 3; ++Channel)
				aRgba[(y * 2 + x) * 4 + Channel] = 0;
	ASSERT_TRUE(QmDownsampleGpuGlyphCoverage(aRgba.data(), 2, 2, 0, 0, 1, 1, 2, EQmGlyphFillRule::EVEN_ODD, aFill.data()));
	EXPECT_EQ(aFill[0], 255);
}

TEST(QmGlyphGeometry, GpuCoverageNonZeroUsesSignedWindingChannels)
{
	std::array<uint8_t, 16> aRgba{};
	std::array<uint8_t, 4> aFill{};
	// 4x 超采样中只有一个样本有正环绕，其余无环绕。
	aRgba[0] = 16;
	ASSERT_TRUE(QmDownsampleGpuGlyphCoverage(aRgba.data(), 2, 2, 0, 0, 1, 1, 2, EQmGlyphFillRule::NON_ZERO, aFill.data()));
	EXPECT_EQ(aFill[0], 64);

	// 正负环绕相等（外轮廓 + 孔洞）应回到透明：同一采样点红绿通道相同。
	aRgba.fill(0);
	aRgba[0] = 16;
	aRgba[1] = 16;
	ASSERT_TRUE(QmDownsampleGpuGlyphCoverage(aRgba.data(), 2, 2, 0, 0, 1, 1, 2, EQmGlyphFillRule::NON_ZERO, aFill.data()));
	EXPECT_EQ(aFill[0], 0);
}

TEST(QmGlyphLookupCache, NameplateAndNormalProfilesNeverCrossHit)
{
	CQmGlyphLookupCache<int> Cache;
	int Face = 0, Normal = 1, Nameplate = 2;
	Cache.Store(&Face, 65, 18, &Normal);
	EXPECT_EQ(Cache.Find(&Face, 65, 18), &Normal);
	EXPECT_EQ(Cache.Find(&Face, 65, 18, 1), nullptr);
	Cache.Store(&Face, 65, 18, &Nameplate, 1);
	EXPECT_EQ(Cache.Find(&Face, 65, 18, 1), &Nameplate);
	EXPECT_EQ(Cache.Find(&Face, 65, 18), &Normal);
	Cache.Reset();
	EXPECT_EQ(Cache.Find(&Face, 65, 18, 1), nullptr);
	EXPECT_EQ(Cache.Find(&Face, 65, 18), nullptr);
}

TEST(QmGpuGlyphMasks, PreparesIndependentFillAndOutlinePairsFromTightlyCroppedRows)
{
	CQmGpuGlyphMasks Masks;
	ASSERT_TRUE(Masks.Add(0, 0, 1, 1, 12, EQmGlyphFillRule::EVEN_ODD));
	ASSERT_TRUE(Masks.Add(2, 0, 2, 1, 18, EQmGlyphFillRule::NON_ZERO));
	std::array<uint8_t, 6 * 2 * 4> aPixels{};
	aPixels[0] = 255;
	for(int y = 0; y < 2; ++y)
		for(int x = 2; x < 4; ++x)
			aPixels[(y * 6 + x) * 4] = 16;
	ASSERT_TRUE(Masks.Prepare(aPixels.data(), 6, 2, [] { return false; }));
	ASSERT_NE(Masks.Fill(0), nullptr);
	ASSERT_NE(Masks.Outline(1), nullptr);
	EXPECT_EQ(Masks.Fill(0)[0], 191);
	EXPECT_EQ(Masks.Outline(0)[0], 191);
	EXPECT_EQ(Masks.Fill(1)[0], 255);
	EXPECT_EQ(Masks.Fill(1)[1], 0);
	EXPECT_GT(Masks.Outline(1)[1], 0);
	EXPECT_EQ(Masks.Fill(2), nullptr);
	EXPECT_FALSE(Masks.Add(0, 0, 1, 1, 12, EQmGlyphFillRule::EVEN_ODD));
}

TEST(QmGpuGlyphMasks, BadExtentOrCancellationNeverPublishesAPartialBatch)
{
	CQmGpuGlyphMasks Masks;
	EXPECT_FALSE(Masks.Add(-1, 0, 1, 1, 20, EQmGlyphFillRule::NON_ZERO));
	EXPECT_FALSE(Masks.Add(1, 0, CQmGpuGlyphMasks::DIM, 1, 20, EQmGlyphFillRule::NON_ZERO));
	ASSERT_TRUE(Masks.Add(0, 0, 1, 1, 20, EQmGlyphFillRule::NON_ZERO));
	ASSERT_TRUE(Masks.Add(2, 0, 1, 1, 20, EQmGlyphFillRule::NON_ZERO));
	std::array<uint8_t, 4 * 2 * 4> aPixels{};
	EXPECT_FALSE(Masks.Prepare(aPixels.data(), 3, 2, [] { return false; }));
	EXPECT_EQ(Masks.Fill(0), nullptr);
	int Remaining = 2;
	EXPECT_FALSE(Masks.Prepare(aPixels.data(), 4, 2, [&] { return Remaining-- == 0; }));
	EXPECT_EQ(Masks.Outline(0), nullptr);
	EXPECT_TRUE(Masks.Prepare(aPixels.data(), 4, 2, [] { return false; }));
	EXPECT_NE(Masks.Fill(1), nullptr);
}
