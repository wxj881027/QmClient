#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_SKIN_OUTLINE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_SKIN_OUTLINE_H

#include "qm_distance_transform.h"
#include "team_tee_glow.h"

#include <base/vmath.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/gfx/material.h>
#include <engine/graphics.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

inline bool QmShouldDrawSkinOutline(int ClientId, int MainId, int DummyId, bool LocalEnabled, bool OthersEnabled)
{
	return ClientId >= 0 && ((ClientId == MainId || ClientId == DummyId) ? LocalEnabled : OthersEnabled);
}

// 原始皮肤与渲染快照共享遮罩；纹理由皮肤卸载入口释放，调色不重新生成纹理。
class CQmSkinOutline
{
	CImageInfo m_Mask;
	vec2 m_RenderSize;
	material::CMaskCache<int> m_Outline;
	// 共用皮肤的不同玩家可在同一帧交替使用敌对列表固定半径和队伍自定义半径。
	// 按实际半径选槽，相等时只上传一次。调节队伍半径只替换可变槽，不按滑杆值累积纹理。
	material::CMaskCache<int> m_FixedGlow;
	material::CMaskCache<int> m_AdjustableGlow;
	static constexpr int MAX_OUTLINE_WIDTH = 6;
	static void *Allocate(size_t Size) noexcept { return malloc(Size); }
	void *(*m_pAllocate)(size_t) noexcept;

public:
	enum class EMask
	{
		OUTLINE,
		GLOW,
	};

private:
	const material::SSurface *PrepareMask(IGraphics *pGraphics, EMask Mask, int Spread)
	{
		if(!m_Mask.m_pData)
			return nullptr;
		const bool Glow = Mask == EMask::GLOW;
		Spread = std::min(Spread, Glow ? MAX_GLOW_RADIUS : MAX_OUTLINE_WIDTH);
		auto &GlowCache = Spread == QM_WAR_LIST_TEE_GLOW_RADIUS ? m_FixedGlow : m_AdjustableGlow;
		auto &Cache = Glow ? GlowCache : m_Outline;
		const bool Ready = Cache.Prepare(*pGraphics, Spread, [&]() -> material::SSurface {
			COwnedImage Owner(Glow ? BuildGlowImage(Spread) : BuildImage(Spread));
			CImageInfo &Image = Owner.Image();
			if(!Image.m_pData)
				return {};
			const vec2 Extent((float)Image.m_Width / m_Mask.m_Width, (float)Image.m_Height / m_Mask.m_Height);
			return {pGraphics->LoadTextureRawMove(Image, IGraphics::TEXLOAD_MASK, Glow ? "qm_skin_glow" : "qm_skin_outline"), Extent};
		});
		return Ready ? &Cache.Surface() : nullptr;
	}

public:
	static constexpr int MAX_GLOW_RADIUS = 24;

	// 一个批次只包含同一效果、同一半径的部件，后续部件不会替换前面已经选好的遮罩。
	// 只暂存本次提交的实例数据，不持有皮肤指针；装饰、身体和两只脚按调用顺序混合。
	class CBatch
	{
		IGraphics *m_pGraphics;
		EMask m_Effect;
		ColorRGBA m_Color;
		int m_Spread;
		std::array<IGraphics::SSpriteRect, 4> m_aRects;
		size_t m_Count = 0;

	public:
		CBatch(IGraphics *pGraphics, EMask Mask, ColorRGBA Color, int Spread) :
			m_pGraphics(pGraphics), m_Effect(Mask), m_Color(Color), m_Spread(Spread)
		{
		}

		void Add(CQmSkinOutline &Part, vec2 Position, vec2 Size, float Angle, bool Flip = false)
		{
			if(m_Spread <= 0 || m_Color.a <= 0.0f)
				return;
			if(m_Count == m_aRects.size())
				Submit();
			const auto *pSurface = Part.PrepareMask(m_pGraphics, m_Effect, m_Spread);
			if(!pSurface)
				return;
			m_aRects[m_Count++] = {pSurface->m_Texture, Position, Size * pSurface->m_Extent, m_Color, Angle,
				vec4(Flip ? 1.f : 0.f, 0.f, Flip ? 0.f : 1.f, 1.f)};
		}

		void Submit()
		{
			if(!m_Count)
				return;
			m_pGraphics->RenderSpriteRects({m_aRects.data(), m_Count});
			m_pGraphics->QuadsSetSubset(0, 0, 1, 1);
			m_Count = 0;
		}
	};

	// 分配边界须返回兼容free的缓冲；函数需存活到描边对象销毁。
	CQmSkinOutline(const CImageInfo &Source, ivec2 FillPos, ivec2 OutlinePos, ivec2 Size, vec2 RenderSize, void *(*pAllocate)(size_t) noexcept = Allocate) :
		m_RenderSize(RenderSize), m_pAllocate(pAllocate)
	{
		if(Source.m_Format != CImageInfo::FORMAT_RGBA || Source.m_pData == nullptr || Size.x <= 0 || Size.y <= 0 ||
			FillPos.x < 0 || FillPos.y < 0 || OutlinePos.x < 0 || OutlinePos.y < 0 ||
			(size_t)std::max(FillPos.x, OutlinePos.x) + (size_t)Size.x > Source.m_Width ||
			(size_t)std::max(FillPos.y, OutlinePos.y) + (size_t)Size.y > Source.m_Height || RenderSize.x <= 0 || RenderSize.y <= 0)
			return;
		size_t SourceBytes = 0;
		if(!Source.DataSize(SourceBytes))
			return;

		m_Mask.m_Width = Size.x;
		m_Mask.m_Height = Size.y;
		m_Mask.m_Format = CImageInfo::FORMAT_R;
		size_t MaskBytes = 0;
		if(!m_Mask.DataSize(MaskBytes) || !(m_Mask.m_pData = static_cast<uint8_t *>(m_pAllocate(MaskBytes))))
		{
			m_Mask.Free();
			return;
		}
		for(int y = 0; y < Size.y; ++y)
		{
			for(int x = 0; x < Size.x; ++x)
			{
				const size_t Dst = (size_t)y * Size.x + x;
				const size_t Fill = (((size_t)FillPos.y + y) * Source.m_Width + FillPos.x + x) * 4;
				const size_t Outline = (((size_t)OutlinePos.y + y) * Source.m_Width + OutlinePos.x + x) * 4;
				m_Mask.m_pData[Dst] = std::max(Source.m_pData[Fill + 3], Source.m_pData[Outline + 3]);
			}
		}
		// 小素材也要能表达一单位细边；常规 96 像素皮肤保留原采样，大素材限制到 128 像素。
		const float Scale = std::min(1.0f, 128.0f / std::max(Size.x, Size.y));
		const int MaskWidth = std::clamp((int)std::round(Size.x * Scale), std::clamp((int)std::ceil(RenderSize.x), 1, 128), 128);
		const int MaskHeight = std::clamp((int)std::round(Size.y * Scale), std::clamp((int)std::ceil(RenderSize.y), 1, 128), 128);
		if(MaskWidth != Size.x || MaskHeight != Size.y)
			ResizeImage(m_Mask, MaskWidth, MaskHeight);
		// 缩图失败会保留原图；大遮罩不能流入有界扩边队列。
		if(m_Mask.m_Width > 128 || m_Mask.m_Height > 128)
			m_Mask.Free();
	}

	~CQmSkinOutline() { m_Mask.Free(); }
	CQmSkinOutline(const CQmSkinOutline &) = delete;
	CQmSkinOutline &operator=(const CQmSkinOutline &) = delete;

	CImageInfo BuildImage(int Width) const
	{
		CImageInfo Image;
		if(Width <= 0 || m_Mask.m_pData == nullptr)
			return Image;
		Width = std::min(Width, MAX_OUTLINE_WIDTH);
		const float StepX = m_RenderSize.x / m_Mask.m_Width;
		const float StepY = m_RenderSize.y / m_Mask.m_Height;
		const int RadiusX = (int)std::ceil(Width / StepX);
		const int RadiusY = (int)std::ceil(Width / StepY);
		const int PadX = RadiusX + 1;
		const int PadY = RadiusY + 1;
		Image.m_Width = m_Mask.m_Width + 2 * PadX;
		Image.m_Height = m_Mask.m_Height + 2 * PadY;
		Image.m_Format = CImageInfo::FORMAT_R;
		size_t ImageBytes = 0;
		if(!Image.DataSize(ImageBytes))
			return {};
		std::unique_ptr<uint8_t, decltype(&free)> pPixels(static_cast<uint8_t *>(m_pAllocate(ImageBytes)), free);
		if(!pPixels)
			return {};
		Image.m_pData = pPixels.get();
		std::fill_n(Image.m_pData, ImageBytes, 0);
		// 每个圆盘截面用滑动最大值展开，避免高分辨率脚部逐像素扫描整个圆盘。
		std::array<int, 128> aQueue;
		for(int dy = 0; dy <= RadiusY; ++dy)
		{
			const float Remaining = Width * Width - dy * dy * StepY * StepY;
			if(Remaining < 0.0f)
				continue;
			const int SpanX = (int)std::floor(std::sqrt(Remaining) / StepX);
			for(int y = 0; y < (int)m_Mask.m_Height; ++y)
			{
				int Head = 0, Tail = 0, Next = 0;
				const auto RowAlpha = [this, y](int x) { return m_Mask.m_pData[y * m_Mask.m_Width + x]; };
				for(int x = 0; x < (int)Image.m_Width; ++x)
				{
					const int Right = std::min((int)m_Mask.m_Width - 1, x - PadX + SpanX);
					while(Next <= Right)
					{
						while(Tail > Head && RowAlpha(aQueue[Tail - 1]) <= RowAlpha(Next))
							--Tail;
						aQueue[Tail++] = Next++;
					}
					while(Head < Tail && aQueue[Head] < x - PadX - SpanX)
						++Head;
					if(Head == Tail)
						continue;
					const uint8_t Value = RowAlpha(aQueue[Head]);
					for(int TargetY : {y + PadY - dy, y + PadY + dy})
					{
						uint8_t &Alpha = Image.m_pData[TargetY * Image.m_Width + x];
						Alpha = std::max(Alpha, Value);
					}
				}
			}
		}
		// 只扣除原图覆盖的部分，扩展边界以外的像素无须重访。
		for(size_t y = 0; y < m_Mask.m_Height; ++y)
		{
			auto *pDst = Image.m_pData + (y + PadY) * Image.m_Width + PadX;
			const auto *pSrc = m_Mask.m_pData + y * m_Mask.m_Width;
			for(size_t x = 0; x < m_Mask.m_Width; ++x)
				pDst[x] -= pSrc[x];
		}
		Image.m_pData = pPixels.release();
		return Image;
	}

	// 只存储外发光透明度。采样时还原白色，避免黑描边贴图乘色变黑。
	CImageInfo BuildGlowImage(int Radius) const
	{
		CImageInfo Image;
		if(Radius <= 0 || m_Mask.m_pData == nullptr)
			return Image;
		Radius = std::min(Radius, MAX_GLOW_RADIUS);
		const float StepX = m_RenderSize.x / m_Mask.m_Width;
		const float StepY = m_RenderSize.y / m_Mask.m_Height;
		if(!(StepX > 0.0f) || !(StepY > 0.0f))
			return Image;
		const int PadX = (int)std::ceil(Radius / StepX) + 1;
		const int PadY = (int)std::ceil(Radius / StepY) + 1;
		const int W = (int)m_Mask.m_Width + 2 * PadX;
		const int H = (int)m_Mask.m_Height + 2 * PadY;
		Image.m_Width = W;
		Image.m_Height = H;
		Image.m_Format = CImageInfo::FORMAT_R;
		size_t ImageBytes = 0;
		if(!Image.DataSize(ImageBytes))
			return {};
		std::unique_ptr<uint8_t, decltype(&free)> pPixels(static_cast<uint8_t *>(m_pAllocate(ImageBytes)), free);
		if(!pPixels)
			return {};
		Image.m_pData = pPixels.get();

		try
		{
			constexpr float INF = 1e20f;
			const size_t TotalPixels = (size_t)W * (size_t)H;
			std::vector<float> vGrid(TotalPixels, INF);
			// 忽略极低透明度噪点（压缩残留），保留抗锯齿边缘的亚像素距离。
			const float AvgStep = 0.5f * (StepX + StepY);
			for(int my = 0; my < (int)m_Mask.m_Height; ++my)
			{
				for(int mx = 0; mx < (int)m_Mask.m_Width; ++mx)
				{
					const uint8_t Alpha = m_Mask.m_pData[(size_t)my * m_Mask.m_Width + mx];
					if(Alpha >= 24)
					{
						const float Frac = (255.0f - static_cast<float>(Alpha)) / 255.0f;
						const float Sub = Frac * AvgStep;
						vGrid[((size_t)my + PadY) * W + (mx + PadX)] = Sub * Sub;
					}
				}
			}

			qm_distance_transform::Transform2D(vGrid, W, H, StepX * StepX, StepY * StepY, PadY, [](float Value) { return Value; });

			const auto AlphaAt = [this](int x, int y) -> uint8_t {
				return x >= 0 && y >= 0 && x < (int)m_Mask.m_Width && y < (int)m_Mask.m_Height ? m_Mask.m_pData[(size_t)y * m_Mask.m_Width + x] : 0;
			};
			const float InvRadius = 1.0f / static_cast<float>(Radius);
			for(int y = 0; y < H; ++y)
			{
				const int my = y - PadY;
				for(int x = 0; x < W; ++x)
				{
					const int mx = x - PadX;
					const float DistSq = vGrid[(size_t)y * W + x];
					const float t = DistSq >= INF * 0.5f ? 1.0f : std::clamp(std::sqrt(std::max(0.0f, DistSq)) * InvRadius, 0.0f, 1.0f);
					const float OneMinusT = 1.0f - t;
					const float Falloff = OneMinusT * OneMinusT;
					// 严格内部像素衰减到 0（避免半透明 Tee 内部被光晕染色），外缘 1px 保留全强度避免双线性采样暗缝。
					const uint8_t MinNeighbor = std::min({
						AlphaAt(mx, my),
						AlphaAt(mx - 1, my),
						AlphaAt(mx + 1, my),
						AlphaAt(mx, my - 1),
						AlphaAt(mx, my + 1),
					});
					const float InteriorFade = MinNeighbor >= 240 ? (255.0f - static_cast<float>(MinNeighbor)) / 15.0f : 1.0f;
					Image.m_pData[(size_t)y * W + x] = static_cast<uint8_t>(std::clamp((int)std::lround(Falloff * InteriorFade * 255.0f), 0, 255));
				}
			}
		}
		catch(const std::bad_alloc &)
		{
			return {};
		}

		Image.m_pData = pPixels.release();
		return Image;
	}

	void Unload(IGraphics *pGraphics)
	{
		m_Outline.Clear(*pGraphics);
		m_FixedGlow.Clear(*pGraphics);
		m_AdjustableGlow.Clear(*pGraphics);
		m_Mask.Free();
	}

	void RenderGlow(IGraphics *pGraphics, vec2 Position, vec2 Size, float Angle, ColorRGBA Color, int Radius, bool Flip = false)
	{
		CBatch Batch(pGraphics, EMask::GLOW, Color, Radius);
		Batch.Add(*this, Position, Size, Angle, Flip);
		Batch.Submit();
	}

	void Render(IGraphics *pGraphics, vec2 Position, vec2 Size, float Angle, ColorRGBA Color, int Width, bool Flip = false)
	{
		CBatch Batch(pGraphics, EMask::OUTLINE, Color, Width);
		Batch.Add(*this, Position, Size, Angle, Flip);
		Batch.Submit();
	}
};

template<typename TSprite>
inline std::shared_ptr<CQmSkinOutline> QmCreateSkinOutline(const CImageInfo &Image, const TSprite &Fill, const TSprite &Outline, vec2 RenderSize)
{
	const int UnitX = Image.m_Width / Fill.m_pSet->m_Gridx;
	const int UnitY = Image.m_Height / Fill.m_pSet->m_Gridy;
	return std::make_shared<CQmSkinOutline>(Image, ivec2(Fill.m_X * UnitX, Fill.m_Y * UnitY), ivec2(Outline.m_X * UnitX, Outline.m_Y * UnitY), ivec2(Fill.m_W * UnitX, Fill.m_H * UnitY), RenderSize);
}

#endif
