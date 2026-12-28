#ifndef ENGINE_CLIENT_GLYPH_OUTLINE_H
#define ENGINE_CLIENT_GLYPH_OUTLINE_H

#include <base/dbg.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <utility>

// 同步光栅化和 GPU 预热回读都在图集所属线程完成，提交时已复制填充和描边。
// 工作区只保留一份常用尺寸。借出期间重入会领取独立存储，不覆盖正在上传的像素。
class CQmGlyphRasterScratch
{
	std::unique_ptr<uint8_t[]> m_pIdle;
	size_t m_IdleCapacity = 0;

public:
	static constexpr size_t MAX_RETAINED_PIXELS = 512 * 512;

	CQmGlyphRasterScratch() = default;
	CQmGlyphRasterScratch(const CQmGlyphRasterScratch &) = delete;
	CQmGlyphRasterScratch &operator=(const CQmGlyphRasterScratch &) = delete;

	class CLease
	{
		CQmGlyphRasterScratch &m_Owner;
		std::unique_ptr<uint8_t[]> m_pPixels;
		size_t m_Capacity = 0;

	public:
		CLease(CQmGlyphRasterScratch &Owner, size_t Pixels) :
			m_Owner(Owner)
		{
			if(Pixels == 0 || Pixels > static_cast<size_t>(std::numeric_limits<std::ptrdiff_t>::max()) / 2)
				return;
			if(Pixels <= Owner.m_IdleCapacity)
			{
				m_pPixels = std::move(Owner.m_pIdle);
				m_Capacity = std::exchange(Owner.m_IdleCapacity, 0);
				return;
			}
			m_Capacity = Pixels <= MAX_RETAINED_PIXELS ? std::bit_ceil(Pixels) : Pixels;
			m_pPixels.reset(new(std::nothrow) uint8_t[m_Capacity * 2]);
			if(!m_pPixels && m_Capacity != Pixels)
			{
				m_Capacity = Pixels;
				m_pPixels.reset(new(std::nothrow) uint8_t[m_Capacity * 2]);
			}
		}

		~CLease()
		{
			if(m_pPixels && m_Capacity <= MAX_RETAINED_PIXELS && m_Capacity > m_Owner.m_IdleCapacity)
			{
				m_Owner.m_pIdle = std::move(m_pPixels);
				m_Owner.m_IdleCapacity = m_Capacity;
			}
		}

		explicit operator bool() const { return m_pPixels != nullptr; }
		uint8_t *Fill() const { return m_pPixels.get(); }
		uint8_t *Outline() const { return m_pPixels ? m_pPixels.get() + m_Capacity : nullptr; }
	};
};

// 各象限的采样距离相同。整数描边复用固定权重表，小数描边只计算一次每个对称位置。
template<int MaxRadius>
struct SQmGlyphOutlineKernel
{
	std::array<std::array<float, MaxRadius * 2 + 1>, MaxRadius * 2 + 1> m_aMask{};

	explicit SQmGlyphOutlineKernel(float Radius)
	{
		const int Extent = static_cast<int>(std::ceil(Radius));
		for(int dy = 0; dy <= Extent; ++dy)
			for(int dx = 0; dx <= Extent; ++dx)
			{
				const float Weight = 1.0f - std::clamp(std::sqrt(float(dx * dx + dy * dy)) - Radius, 0.0f, 1.0f);
				m_aMask[Extent + dy][Extent + dx] = m_aMask[Extent + dy][Extent - dx] = Weight;
				m_aMask[Extent - dy][Extent + dx] = m_aMask[Extent - dy][Extent - dx] = Weight;
			}
	}
};

// 输入输出缓冲不重叠；字形描边当前最大半径为 4。
inline void QmGrowGlyphOutline(const unsigned char *pIn, unsigned char *pOut, int Width, int Height, int Radius)
{
	dbg_assert(Radius >= 0 && Radius <= 4, "unsupported glyph outline radius");
	using TKernel = SQmGlyphOutlineKernel<4>;
	static const std::array<TKernel, 5> s_aKernels{TKernel(0), TKernel(1), TKernel(2), TKernel(3), TKernel(4)};
	const auto &aMask = s_aKernels[Radius].m_aMask;

	for(int y = 0; y < Height; ++y)
	{
		for(int x = 0; x < Width; ++x)
		{
			int Value = pIn[y * Width + x];
			for(int dy = std::max(-Radius, -y); dy <= std::min(Radius, Height - 1 - y) && Value < 255; ++dy)
			{
				for(int dx = std::max(-Radius, -x); dx <= std::min(Radius, Width - 1 - x) && Value < 255; ++dx)
					Value = std::max(Value, int(pIn[(y + dy) * Width + x + dx] * aMask[dy + Radius][dx + Radius]));
			}
			pOut[y * Width + x] = Value;
		}
	}
}

// 世界名牌保持固定字形比例；最大栅格字号 128 对应半径 6.4。
inline constexpr int QM_NAMEPLATE_MAX_GLYPH_SIZE = 128;

inline float QmNameplateGlyphOutlineRadius(int FontSize)
{
	return std::clamp(FontSize, 6, QM_NAMEPLATE_MAX_GLYPH_SIZE) / 20.0f;
}

// 小数半径以覆盖度扩张，保留原填充。输入输出不重叠；超出边界不读邻居。
inline void QmGrowGlyphOutlineContinuous(const unsigned char *pIn, unsigned char *pOut, int Width, int Height, float Radius)
{
	dbg_assert(std::isfinite(Radius) && Radius >= 0.0f && Radius <= 8.0f, "unsupported continuous glyph outline radius");
	const int Extent = static_cast<int>(std::ceil(Radius));
	if(Width <= 0 || Height <= 0)
		return;
	const SQmGlyphOutlineKernel<8> Kernel(Radius);
	const auto &aMask = Kernel.m_aMask;
	std::copy_n(pIn, static_cast<size_t>(Width) * Height, pOut);
	// 从非透明填充向外扩张。权重不超过 1，目标已达到源覆盖度时跳过乘法。
	for(int y = 0; y < Height; ++y)
		for(int x = 0; x < Width; ++x)
		{
			const int Source = pIn[y * Width + x];
			if(Source == 0)
				continue;
			for(int dy = std::max(-Extent, -y); dy <= std::min(Extent, Height - 1 - y); ++dy)
				for(int dx = std::max(-Extent, -x); dx <= std::min(Extent, Width - 1 - x); ++dx)
				{
					unsigned char &Target = pOut[(y + dy) * Width + x + dx];
					if(Target < Source)
						Target = static_cast<unsigned char>(std::max(int(Target), int(Source * aMask[dy + Extent][dx + Extent])));
				}
		}
}

#endif
