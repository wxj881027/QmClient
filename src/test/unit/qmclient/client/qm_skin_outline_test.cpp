#include <game/client/components/qmclient/qm_skin_outline.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

namespace
{
	struct SAllocationState
	{
		int m_Calls = 0;
		int m_FailAt = 0;
	};
	thread_local SAllocationState *s_pAllocation = nullptr;
	class CAllocationScope
	{
		SAllocationState *m_pPrevious;

	public:
		explicit CAllocationScope(SAllocationState &State) :
			m_pPrevious(s_pAllocation) { s_pAllocation = &State; }
		~CAllocationScope() { s_pAllocation = m_pPrevious; }
	};
	void *Allocate(size_t Size) noexcept
	{
		if(++s_pAllocation->m_Calls == s_pAllocation->m_FailAt)
			return nullptr;
		return std::malloc(Size);
	}
	struct SImageOwner
	{
		CImageInfo m_Image;
		explicit SImageOwner(CImageInfo Image) :
			m_Image(std::move(Image)) {}
		~SImageOwner() { m_Image.Free(); }
	};
}

class CQmSkinOutlineImageTest : public ::testing::Test
{
protected:
	std::array<uint8_t, 16> m_aPixels;
	CImageInfo m_Source;
	SAllocationState m_Allocation;
	CAllocationScope m_Scope{m_Allocation};
	void SetUp() override
	{
		m_aPixels.fill(255);
		m_Source.m_Width = m_Source.m_Height = 2;
		m_Source.m_Format = CImageInfo::FORMAT_RGBA;
		m_Source.m_pData = m_aPixels.data();
	}
};

TEST(QmSkinOutline, SelectsLocalAndOtherPlayers)
{
	EXPECT_TRUE(QmShouldDrawSkinOutline(0, 0, 1, true, false));
	EXPECT_TRUE(QmShouldDrawSkinOutline(2, 0, 1, false, true));
	EXPECT_FALSE(QmShouldDrawSkinOutline(2, 0, 1, true, false));
	EXPECT_FALSE(QmShouldDrawSkinOutline(-1, 0, 1, true, true));
}

TEST_F(CQmSkinOutlineImageTest, MaskAllocationFailureProducesEmptyImage)
{
	m_Allocation.m_FailAt = 1;
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	SImageOwner Result(Outline.BuildImage(1));
	EXPECT_EQ(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(Result.m_Image.m_Width, 0u);
	EXPECT_EQ(m_Allocation.m_Calls, 1);
}

TEST_F(CQmSkinOutlineImageTest, ExpansionAllocationFailurePreservesMaskForRetry)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	m_Allocation.m_FailAt = 2;
	SImageOwner Failed(Outline.BuildImage(1));
	EXPECT_EQ(Failed.m_Image.m_pData, nullptr);
	m_Allocation.m_FailAt = 0;
	SImageOwner Recovered(Outline.BuildImage(1));
	ASSERT_NE(Recovered.m_Image.m_pData, nullptr);
	EXPECT_EQ(Recovered.m_Image.m_Width, 6u);
	EXPECT_EQ(Recovered.m_Image.m_pData[2 * 6 + 1], 255);
	EXPECT_EQ(m_Allocation.m_Calls, 3);
}

TEST_F(CQmSkinOutlineImageTest, OpaqueSquareProducesOnlyTheOuterCircularRing)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2});
	SImageOwner Result(Outline.BuildImage(1));
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	ASSERT_EQ(Result.m_Image.m_Width, 6u);
	ASSERT_EQ(Result.m_Image.m_Height, 6u);
	const auto Alpha = [&](int X, int Y) { return Result.m_Image.m_pData[Y * 6 + X]; };
	EXPECT_EQ(Alpha(2, 2), 0);
	EXPECT_EQ(Alpha(1, 2), 255);
	EXPECT_EQ(Alpha(2, 1), 255);
	EXPECT_EQ(Alpha(1, 1), 0);
	EXPECT_EQ(Alpha(0, 2), 0);
}

TEST_F(CQmSkinOutlineImageTest, PreparedMaskOwnsPixelsIndependentOfSourceAndEarlierResults)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2});
	m_aPixels.fill(0);
	SImageOwner First(Outline.BuildImage(1));
	ASSERT_NE(First.m_Image.m_pData, nullptr);
	First.m_Image.m_pData[2 * 6 + 1] = 0;
	SImageOwner Second(Outline.BuildImage(1));
	ASSERT_NE(Second.m_Image.m_pData, nullptr);
	EXPECT_EQ(Second.m_Image.m_pData[2 * 6 + 1], 255);
}

TEST_F(CQmSkinOutlineImageTest, InvalidSourceRegionsDoNotAllocate)
{
	for(const ivec2 Position : {ivec2(-1, 0), ivec2(1, 1)})
	{
		CQmSkinOutline Outline(m_Source, Position, {0, 0}, {2, 2}, {2, 2}, Allocate);
		SImageOwner Result(Outline.BuildImage(1));
		EXPECT_EQ(Result.m_Image.m_pData, nullptr);
	}
	m_Source.m_Width = std::numeric_limits<size_t>::max();
	CQmSkinOutline Overflow(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	SImageOwner Result(Overflow.BuildImage(1));
	EXPECT_EQ(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Allocation.m_Calls, 0);
}

TEST_F(CQmSkinOutlineImageTest, DisabledWidthDoesNotAllocateExpandedImage)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	SImageOwner Zero(Outline.BuildImage(0));
	SImageOwner Negative(Outline.BuildImage(-1));
	EXPECT_EQ(Zero.m_Image.m_pData, nullptr);
	EXPECT_EQ(Negative.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Allocation.m_Calls, 1);
}

TEST_F(CQmSkinOutlineImageTest, WidthAboveExistingLimitProducesTheSameImage)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2});
	SImageOwner Limit(Outline.BuildImage(6));
	SImageOwner Above(Outline.BuildImage(100));
	ASSERT_NE(Limit.m_Image.m_pData, nullptr);
	ASSERT_NE(Above.m_Image.m_pData, nullptr);
	EXPECT_TRUE(Limit.m_Image.DataEquals(Above.m_Image));
}

TEST_F(CQmSkinOutlineImageTest, LargeMaskIsResizedBeforeUsingBoundedExpansionQueue)
{
	std::vector<uint8_t> vPixels(256 * 256 * 4, 255);
	m_Source.m_Width = m_Source.m_Height = 256;
	m_Source.m_pData = vPixels.data();
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {256, 256}, {64, 64});
	SImageOwner Result(Outline.BuildImage(1));
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(Result.m_Image.m_Width, 134u);
	EXPECT_EQ(Result.m_Image.m_Height, 134u);
}

TEST_F(CQmSkinOutlineImageTest, FillAndOutlineUseMaximumAlphaWithoutFillingTheInterior)
{
	m_aPixels[3] = 64;
	m_aPixels[7] = 128;
	CQmSkinOutline Outline(m_Source, {0, 0}, {1, 0}, {1, 1}, {1, 1});
	SImageOwner Result(Outline.BuildImage(1));
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	ASSERT_EQ(Result.m_Image.m_Width, 5u);
	EXPECT_EQ(Result.m_Image.m_pData[2 * 5 + 1], 128);
	EXPECT_EQ(Result.m_Image.m_pData[2 * 5 + 2], 0);
}

TEST_F(CQmSkinOutlineImageTest, GlowImageProducesPureWhiteSmoothRadialFalloffAndHollowInterior)
{
	std::array<uint8_t, 4 * 4 * 4> aSquare{};
	aSquare.fill(255);
	// 源图像 RGB 置黑，模拟标准皮肤黑描边贴图，验证输出光晕遮罩仍是纯白 RGB=255。
	for(size_t i = 0; i < aSquare.size(); i += 4)
		aSquare[i] = aSquare[i + 1] = aSquare[i + 2] = 0;
	CImageInfo Square;
	Square.m_Width = Square.m_Height = 4;
	Square.m_Format = CImageInfo::FORMAT_RGBA;
	Square.m_pData = aSquare.data();

	CQmSkinOutline Outline(Square, {0, 0}, {0, 0}, {4, 4}, {4, 4});
	SImageOwner Glow(Outline.BuildGlowImage(3));
	ASSERT_NE(Glow.m_Image.m_pData, nullptr);
	ASSERT_EQ(Glow.m_Image.m_Width, 12u);
	ASSERT_EQ(Glow.m_Image.m_Height, 12u);
	ASSERT_EQ(Glow.m_Image.m_Format, CImageInfo::FORMAT_R);
	ASSERT_EQ(Glow.m_Image.DataSize(), 12u * 12u);
	const auto Alpha = [&](int X, int Y) { return Glow.m_Image.m_pData[Y * 12 + X]; };
	COwnedImage Expanded(Glow.m_Image.DeepCopy());
	(void)ConvertToRgba(Expanded.Image());
	ASSERT_EQ(Expanded.Image().m_Format, CImageInfo::FORMAT_RGBA);
	ASSERT_NE(Expanded.Image().m_pData, nullptr);
	for(size_t Offset = 0; Offset < 12 * 12 * 4; Offset += 4)
	{
		EXPECT_EQ(Expanded.Image().m_pData[Offset], 255);
		EXPECT_EQ(Expanded.Image().m_pData[Offset + 1], 255);
		EXPECT_EQ(Expanded.Image().m_pData[Offset + 2], 255);
		EXPECT_EQ(Expanded.Image().m_pData[Offset + 3], Glow.m_Image.m_pData[Offset / 4]);
	}
	// 严格内部像素（4×4 的内 2×2，坐标 5..6）不填底色。
	EXPECT_EQ(Alpha(5, 5), 0);
	EXPECT_EQ(Alpha(6, 6), 0);
	// 外缘按欧氏距离单调衰减，且在半径外边界干净归零无硬框缝。
	EXPECT_GT(Alpha(3, 5), Alpha(2, 5));
	EXPECT_GT(Alpha(2, 5), 0);
	EXPECT_EQ(Alpha(1, 5), 0);
	EXPECT_EQ(Alpha(0, 5), 0);
	// 对角像素（距离 sqrt(2)）介于 1px 与 2px 之间。
	EXPECT_LT(Alpha(3, 3), Alpha(3, 4));
	EXPECT_GT(Alpha(3, 3), Alpha(2, 4));
}

TEST_F(CQmSkinOutlineImageTest, GlowImageIgnoresLowAlphaCompressionNoise)
{
	m_aPixels.fill(0);
	m_aPixels[3] = 10;
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2});
	SImageOwner Glow(Outline.BuildGlowImage(3));
	ASSERT_NE(Glow.m_Image.m_pData, nullptr);
	for(size_t Offset = 0; Offset < Glow.m_Image.DataSize(); ++Offset)
		EXPECT_EQ(Glow.m_Image.m_pData[Offset], 0);
}

TEST_F(CQmSkinOutlineImageTest, GlowImageDisabledRadiusClampingAndAllocationRetry)
{
	CQmSkinOutline Outline(m_Source, {0, 0}, {0, 0}, {2, 2}, {2, 2}, Allocate);
	SImageOwner Zero(Outline.BuildGlowImage(0));
	SImageOwner Negative(Outline.BuildGlowImage(-2));
	EXPECT_EQ(Zero.m_Image.m_pData, nullptr);
	EXPECT_EQ(Negative.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Allocation.m_Calls, 1);

	m_Allocation.m_FailAt = 2;
	SImageOwner Failed(Outline.BuildGlowImage(3));
	EXPECT_EQ(Failed.m_Image.m_pData, nullptr);

	m_Allocation.m_FailAt = 0;
	SImageOwner Limit(Outline.BuildGlowImage(CQmSkinOutline::MAX_GLOW_RADIUS));
	SImageOwner Above(Outline.BuildGlowImage(100));
	ASSERT_NE(Limit.m_Image.m_pData, nullptr);
	ASSERT_NE(Above.m_Image.m_pData, nullptr);
	EXPECT_TRUE(Limit.m_Image.DataEquals(Above.m_Image));
}
