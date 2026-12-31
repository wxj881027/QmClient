#include <engine/gfx/image_loader.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <vector>

namespace
{
	using EKind = CPngReadAllocator::EKind;
	using EResult = CImageLoader::EPngLoadResult;

	struct SDecodedImage
	{
		CImageInfo m_Image;
		~SDecodedImage() { m_Image.Free(); }
	};

	// 只拒绝真实分配入口；PNG 读取、转换与 longjmp 清理仍执行生产实现。
	class CReadAllocator final : public CPngReadAllocator
	{
		struct SAllocation
		{
			void *m_pData = nullptr;
			EKind m_Kind = EKind::STATE;
		};
		std::array<SAllocation, 256> m_aLive{};
		std::array<size_t, 4> m_aCalls{};
		EKind m_RejectKind = EKind::STATE;
		size_t m_BeforeRejection = std::numeric_limits<size_t>::max();
		bool m_Reject = false;

	public:
		bool m_Rejected = false;
		bool m_TrackingFailed = false;
		size_t m_Live = 0;
		size_t m_RowBytes = 0;

		void Reject(EKind Kind, size_t BeforeRejection = 0) noexcept
		{
			m_RejectKind = Kind;
			m_BeforeRejection = BeforeRejection;
			m_Reject = true;
			m_Rejected = false;
		}
		void Accept() noexcept { m_Reject = false; }
		size_t Calls(EKind Kind) const noexcept { return m_aCalls[static_cast<size_t>(Kind)]; }
		void *Allocate(EKind Kind, size_t Size) noexcept override
		{
			++m_aCalls[static_cast<size_t>(Kind)];
			if(Kind == EKind::ROWS)
				m_RowBytes += Size;
			if(m_Reject && Kind == m_RejectKind)
			{
				if(m_BeforeRejection == 0)
				{
					m_Reject = false;
					m_Rejected = true;
					return nullptr;
				}
				--m_BeforeRejection;
			}
			void *pData = CPngReadAllocator::Allocate(Kind, Size);
			// 输出像素独立交给 CImageInfo::Free，不借用这个分配器跟踪其寿命。
			if(pData != nullptr && Kind != EKind::PIXELS)
			{
				for(auto &Allocation : m_aLive)
				{
					if(Allocation.m_pData == nullptr)
					{
						Allocation = {pData, Kind};
						++m_Live;
						return pData;
					}
				}
				m_TrackingFailed = true;
			}
			return pData;
		}
		void Deallocate(EKind Kind, void *pData) noexcept override
		{
			if(pData == nullptr)
				return;
			bool Found = false;
			for(auto &Allocation : m_aLive)
			{
				if(Allocation.m_pData == pData)
				{
					m_TrackingFailed |= Allocation.m_Kind != Kind;
					Allocation.m_pData = nullptr;
					--m_Live;
					Found = true;
					break;
				}
			}
			m_TrackingFailed |= !Found;
			CPngReadAllocator::Deallocate(Kind, pData);
		}
	};

	class ImageDecodeResult : public ::testing::Test
	{
	protected:
		std::array<uint8_t, 16> m_aPixels{12, 34, 56, 255, 78, 90, 12, 128, 34, 56, 78, 64, 90, 12, 34, 0};
		CByteBufferWriter m_Png;

		void SetUp() override
		{
			CImageInfo Image;
			Image.m_Width = Image.m_Height = 2;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.m_pData = m_aPixels.data();
			// 非关键文字使真实 libpng 的可选分配也进入分配拒绝矩阵。
			ASSERT_TRUE(CImageLoader::SavePng(m_Png, Image, "decode allocation classification"));
		}
		EResult Decode(CImageInfo &Image, CReadAllocator &Allocator, size_t Budget = std::numeric_limits<size_t>::max())
		{
			return CImageLoader::LoadPngChecked(m_Png.Data(), m_Png.Size(), "decode-result", Image, Budget, &Allocator);
		}
		void ExpectPixels(const CImageInfo &Image)
		{
			ASSERT_NE(Image.m_pData, nullptr);
			EXPECT_EQ(Image.m_Width, 2u);
			EXPECT_EQ(Image.m_Height, 2u);
			EXPECT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
			EXPECT_EQ(std::memcmp(Image.m_pData, m_aPixels.data(), m_aPixels.size()), 0);
		}
		void ExpectReleased(const CReadAllocator &Allocator)
		{
			EXPECT_EQ(Allocator.m_Live, 0u);
			EXPECT_FALSE(Allocator.m_TrackingFailed);
		}
	};
}

TEST_F(ImageDecodeResult, CheckedReaderPreservesDecodedPixelsAndCompatibility)
{
	CReadAllocator Allocator;
	SDecodedImage Checked;
	CByteBufferReader Reader(m_Png.Data(), m_Png.Size());
	int CheckedIncompatible = -1;
	EXPECT_EQ(CImageLoader::LoadPngChecked(Reader, "checked-reader", Checked.m_Image, CheckedIncompatible, m_aPixels.size(), &Allocator), EResult::SUCCESS);
	ExpectPixels(Checked.m_Image);
	ExpectReleased(Allocator);

	SDecodedImage Legacy;
	CByteBufferReader LegacyReader(m_Png.Data(), m_Png.Size());
	int LegacyIncompatible = -2;
	ASSERT_TRUE(CImageLoader::LoadPng(LegacyReader, "legacy-reader", Legacy.m_Image, LegacyIncompatible, m_aPixels.size()));
	ExpectPixels(Legacy.m_Image);
	EXPECT_EQ(CheckedIncompatible, LegacyIncompatible);
}

TEST_F(ImageDecodeResult, CallerAllocationRefusalsAreResourceErrorsAndCanRecover)
{
	for(const auto Kind : {EKind::STATE, EKind::PIXELS, EKind::ROWS})
	{
		SCOPED_TRACE(static_cast<int>(Kind));
		CReadAllocator Allocator;
		SDecodedImage Image;
		Allocator.Reject(Kind);
		EXPECT_EQ(Decode(Image.m_Image, Allocator), EResult::RESOURCE_ERROR);
		EXPECT_TRUE(Allocator.m_Rejected);
		EXPECT_EQ(Image.m_Image.m_pData, nullptr);
		ExpectReleased(Allocator);
		Allocator.Accept();
		ASSERT_EQ(Decode(Image.m_Image, Allocator), EResult::SUCCESS);
		ExpectPixels(Image.m_Image);
		ExpectReleased(Allocator);
	}
}

TEST_F(ImageDecodeResult, EveryLibpngAllocationRefusalKeepsValidDataSeparateFromInvalidInput)
{
	size_t Allocations;
	{
		CReadAllocator Allocator;
		SDecodedImage Image;
		ASSERT_EQ(Decode(Image.m_Image, Allocator), EResult::SUCCESS);
		Allocations = Allocator.Calls(EKind::LIBPNG);
		ExpectReleased(Allocator);
	}
	ASSERT_GE(Allocations, 2u);
	ASSERT_LE(Allocations, 256u);
	for(size_t BeforeRejection = 0; BeforeRejection < Allocations; ++BeforeRejection)
	{
		SCOPED_TRACE(BeforeRejection);
		CReadAllocator Allocator;
		SDecodedImage Image;
		Allocator.Reject(EKind::LIBPNG, BeforeRejection);
		const auto Result = Decode(Image.m_Image, Allocator);
		EXPECT_TRUE(Allocator.m_Rejected);
		EXPECT_NE(Result, EResult::INVALID);
		if(Result == EResult::SUCCESS)
			ExpectPixels(Image.m_Image);
		else
			EXPECT_EQ(Image.m_Image.m_pData, nullptr);
		ExpectReleased(Allocator);
		Image.m_Image.Free();
		Allocator.Accept();
		ASSERT_EQ(Decode(Image.m_Image, Allocator), EResult::SUCCESS);
		ExpectPixels(Image.m_Image);
		ExpectReleased(Allocator);
	}
}

TEST_F(ImageDecodeResult, InvalidSignatureReturnsInvalidWithoutPixels)
{
	CReadAllocator Allocator;
	SDecodedImage Image;
	const std::array<uint8_t, 8> aInvalid{};
	EXPECT_EQ(CImageLoader::LoadPngChecked(aInvalid.data(), aInvalid.size(), "invalid-signature", Image.m_Image, 16, &Allocator), EResult::INVALID);
	EXPECT_FALSE(Allocator.m_Rejected);
	EXPECT_EQ(Allocator.Calls(EKind::PIXELS), 0u);
	EXPECT_EQ(Image.m_Image.m_pData, nullptr);
	ExpectReleased(Allocator);
}

TEST_F(ImageDecodeResult, TruncatedStreamReturnsInvalidAndReleasesReaderState)
{
	CReadAllocator Allocator;
	SDecodedImage Image;
	// 保留签名与部分内容，由真实读取回调触发 libpng 错误回跳。
	ASSERT_GT(m_Png.Size(), 16u);
	EXPECT_EQ(CImageLoader::LoadPngChecked(m_Png.Data(), m_Png.Size() / 2, "truncated-result", Image.m_Image, 16, &Allocator), EResult::INVALID);
	EXPECT_EQ(Image.m_Image.m_pData, nullptr);
	ExpectReleased(Allocator);
	ASSERT_EQ(Decode(Image.m_Image, Allocator), EResult::SUCCESS);
	ExpectPixels(Image.m_Image);
	ExpectReleased(Allocator);
}

TEST_F(ImageDecodeResult, DecodeBudgetRejectionIsInvalidBeforePixelAllocation)
{
	CReadAllocator Allocator;
	SDecodedImage Image;
	EXPECT_EQ(Decode(Image.m_Image, Allocator, m_aPixels.size() - 1), EResult::INVALID);
	EXPECT_EQ(Allocator.Calls(EKind::PIXELS), 0u);
	EXPECT_EQ(Allocator.Calls(EKind::ROWS), 0u);
	EXPECT_EQ(Image.m_Image.m_pData, nullptr);
	ExpectReleased(Allocator);
	ASSERT_EQ(Decode(Image.m_Image, Allocator, m_aPixels.size()), EResult::SUCCESS);
	ExpectPixels(Image.m_Image);
	ExpectReleased(Allocator);
}

TEST_F(ImageDecodeResult, SuccessfulPixelsOutliveTheBorrowedAllocator)
{
	SDecodedImage Image;
	{
		CReadAllocator Allocator;
		ASSERT_EQ(Decode(Image.m_Image, Allocator), EResult::SUCCESS);
		ExpectReleased(Allocator);
	}
	ExpectPixels(Image.m_Image);
	Image.m_Image.Free();
	EXPECT_EQ(Image.m_Image.m_pData, nullptr);
}

TEST_F(ImageDecodeResult, TallImageUsesBoundedRowScratchAndKeepsEveryPixel)
{
	CImageInfo Source;
	Source.m_Width = 3;
	Source.m_Height = 8193;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	std::vector<uint8_t> vPixels(Source.DataSize());
	for(size_t i = 0; i < vPixels.size(); ++i)
		vPixels[i] = static_cast<uint8_t>(i ^ (i >> 8));
	Source.m_pData = vPixels.data();
	CByteBufferWriter Png;
	ASSERT_TRUE(CImageLoader::SavePng(Png, Source));

	CReadAllocator Allocator;
	SDecodedImage Result;
	ASSERT_EQ(CImageLoader::LoadPngChecked(Png.Data(), Png.Size(), "tall-image", Result.m_Image, vPixels.size(), &Allocator), EResult::SUCCESS);
	EXPECT_TRUE(Result.m_Image.DataEquals(Source));
	EXPECT_LE(Allocator.m_RowBytes, 1024u);
	ExpectReleased(Allocator);
}

TEST_F(ImageDecodeResult, Adam7DecodingPreservesEarlierPassesAcrossRowBatches)
{
	// 9 × 257 灰度图，像素值为 16 * x + y % 9。七遍交错行都跨越多批行指针。
	static constexpr uint8_t s_aPng[] = {
		137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82,
		0, 0, 0, 9, 0, 0, 1, 1, 8, 0, 0, 0, 1, 248, 217, 224,
		131, 0, 0, 1, 33, 73, 68, 65, 84, 120, 218, 237, 141, 57, 179, 193,
		96, 24, 70, 31, 36, 164, 180, 83, 146, 196, 82, 218, 41, 179, 39, 165,
		157, 82, 136, 165, 180, 83, 74, 8, 126, 246, 253, 254, 194, 157, 97, 230,
		222, 153, 175, 125, 223, 243, 156, 3, 220, 192, 189, 17, 121, 33, 252, 4,
		235, 131, 121, 32, 116, 71, 208, 67, 192, 197, 167, 94, 18, 44, 152, 48,
		160, 67, 131, 10, 5, 242, 175, 47, 140, 70, 2, 42, 41, 40, 36, 33,
		147, 134, 68, 34, 22, 169, 152, 36, 99, 144, 142, 238, 127, 149, 201, 205,
		32, 58, 40, 111, 32, 44, 80, 90, 131, 159, 163, 184, 66, 222, 70, 97,
		249, 111, 94, 65, 94, 153, 123, 8, 23, 141, 213, 19, 129, 188, 108, 187,
		96, 11, 250, 210, 7, 114, 210, 236, 6, 70, 212, 156, 7, 184, 178, 181,
		121, 35, 36, 168, 139, 59, 34, 37, 115, 253, 162, 171, 143, 173, 162, 149,
		238, 22, 241, 90, 127, 143, 100, 99, 120, 68, 186, 53, 62, 35, 219, 153,
		94, 17, 171, 246, 118, 72, 212, 7, 7, 164, 154, 163, 19, 50, 237, 201,
		133, 194, 20, 254, 10, 28, 136, 229, 171, 114, 207, 222, 185, 8, 37, 132,
		186, 58, 88, 28, 238, 96, 83, 133, 166, 62, 90, 158, 124, 68, 50, 165,
		182, 57, 89, 95, 94, 64, 52, 87, 145, 186, 179, 237, 13, 193, 56, 95,
		83, 250, 243, 189, 7, 38, 41, 54, 180, 161, 115, 124, 32, 156, 46, 182,
		140, 241, 234, 252, 4, 151, 45, 119, 172, 233, 230, 250, 166, 102, 106, 166,
		102, 106, 254, 219, 230, 31, 147, 218, 102, 41, 227, 26, 105, 241, 0, 0,
		0, 0, 73, 69, 78, 68, 174, 66, 96, 130};
	CReadAllocator Allocator;
	SDecodedImage Result;
	CByteBufferReader Reader(s_aPng, sizeof(s_aPng));
	int Incompatible = 0;
	ASSERT_EQ(CImageLoader::LoadPngChecked(Reader, "adam7", Result.m_Image, Incompatible, 9 * 257 * 4, &Allocator), EResult::SUCCESS);
	EXPECT_EQ(Incompatible, CImageLoader::PNGLITE_INTERLACE_TYPE);
	ASSERT_EQ(Result.m_Image.m_Format, CImageInfo::FORMAT_R);
	ASSERT_EQ(Result.m_Image.m_Width, 9u);
	ASSERT_EQ(Result.m_Image.m_Height, 257u);
	for(size_t y = 0; y < 257; ++y)
		for(size_t x = 0; x < 9; ++x)
			ASSERT_EQ(Result.m_Image.m_pData[9 * y + x], 16 * x + y % 9) << x << ", " << y;
	ExpectReleased(Allocator);
}
