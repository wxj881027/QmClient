#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_SKIN_OUTLINE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_SKIN_OUTLINE_H

#include <base/vmath.h>

#include <engine/gfx/image_manipulation.h>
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
	IGraphics::CTextureHandle m_Texture;
	vec2 m_QuadScale = vec2(1, 1);
	int m_CachedWidth = 0;
	IGraphics::CTextureHandle m_GlowTexture;
	vec2 m_GlowQuadScale = vec2(1, 1);
	int m_CachedGlowRadius = 0;
	static void *Allocate(size_t Size) noexcept { return malloc(Size); }
	void *(*m_pAllocate)(size_t) noexcept;

	// 1D 平方欧氏距离变换：Out[i] = min_q (In[q] + (i - q)^2 * StepSq)
	static void DistanceTransform1D(const float *pIn, float *pOut, int Length, float StepSq, int *pV, float *pZ)
	{
		constexpr float INF = 1e20f;
		int k = -1;
		for(int q = 0; q < Length; ++q)
		{
			if(pIn[q] >= INF * 0.5f)
				continue;
			if(k < 0)
			{
				k = 0;
				pV[0] = q;
				pZ[0] = -INF;
				pZ[1] = INF;
				continue;
			}
			while(true)
			{
				const int r = pV[k];
				const float s = ((pIn[q] - pIn[r]) / StepSq + static_cast<float>(q * q - r * r)) / static_cast<float>(2 * (q - r));
				if(s <= pZ[k])
				{
					--k;
					if(k < 0)
					{
						k = 0;
						pV[0] = q;
						pZ[0] = -INF;
						pZ[1] = INF;
						break;
					}
				}
				else
				{
					++k;
					pV[k] = q;
					pZ[k] = s;
					pZ[k + 1] = INF;
					break;
				}
			}
		}
		if(k < 0)
		{
			for(int i = 0; i < Length; ++i)
				pOut[i] = INF;
			return;
		}
		int Cur = 0;
		for(int i = 0; i < Length; ++i)
		{
			while(pZ[Cur + 1] < static_cast<float>(i))
				++Cur;
			const float Diff = static_cast<float>(i - pV[Cur]);
			pOut[i] = Diff * Diff * StepSq + pIn[pV[Cur]];
		}
	}

public:
	static constexpr int MAX_GLOW_RADIUS = 24;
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
		m_Mask.m_Format = CImageInfo::FORMAT_RGBA;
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
				const size_t Dst = ((size_t)y * Size.x + x) * 4;
				const size_t Fill = (((size_t)FillPos.y + y) * Source.m_Width + FillPos.x + x) * 4;
				const size_t Outline = (((size_t)OutlinePos.y + y) * Source.m_Width + OutlinePos.x + x) * 4;
				m_Mask.m_pData[Dst] = m_Mask.m_pData[Dst + 1] = m_Mask.m_pData[Dst + 2] = 255;
				m_Mask.m_pData[Dst + 3] = std::max(Source.m_pData[Fill + 3], Source.m_pData[Outline + 3]);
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
		Width = std::min(Width, 6);
		const float StepX = m_RenderSize.x / m_Mask.m_Width;
		const float StepY = m_RenderSize.y / m_Mask.m_Height;
		const int RadiusX = (int)std::ceil(Width / StepX);
		const int RadiusY = (int)std::ceil(Width / StepY);
		const int PadX = RadiusX + 1;
		const int PadY = RadiusY + 1;
		Image.m_Width = m_Mask.m_Width + 2 * PadX;
		Image.m_Height = m_Mask.m_Height + 2 * PadY;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		size_t ImageBytes = 0;
		if(!Image.DataSize(ImageBytes))
			return {};
		std::unique_ptr<uint8_t, decltype(&free)> pPixels(static_cast<uint8_t *>(m_pAllocate(ImageBytes)), free);
		if(!pPixels)
			return {};
		Image.m_pData = pPixels.get();
		for(size_t Offset = 0; Offset < ImageBytes; Offset += 4)
		{
			Image.m_pData[Offset] = Image.m_pData[Offset + 1] = Image.m_pData[Offset + 2] = 255;
			Image.m_pData[Offset + 3] = 0;
		}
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
				const auto RowAlpha = [this, y](int x) { return m_Mask.m_pData[(y * m_Mask.m_Width + x) * 4 + 3]; };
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
						uint8_t &Alpha = Image.m_pData[(TargetY * Image.m_Width + x) * 4 + 3];
						Alpha = std::max(Alpha, Value);
					}
				}
			}
		}
		const auto AlphaAt = [this](int x, int y) -> uint8_t {
			return x >= 0 && y >= 0 && x < (int)m_Mask.m_Width && y < (int)m_Mask.m_Height ? m_Mask.m_pData[(y * m_Mask.m_Width + x) * 4 + 3] : 0;
		};
		for(int y = 0; y < (int)Image.m_Height; ++y)
		{
			for(int x = 0; x < (int)Image.m_Width; ++x)
			{
				const uint8_t Original = AlphaAt(x - PadX, y - PadY);
				const size_t Offset = (y * Image.m_Width + x) * 4;
				// 只留下外侧环带，半透明角色内部不会叠上一层纯色剪影。
				Image.m_pData[Offset + 3] -= Original;
			}
		}
		Image.m_pData = pPixels.release();
		return Image;
	}

	// 生成纯白平滑径向衰减的外发光遮罩：RGB 固定为 255，由着色器乘以发光色，避免黑描边贴图乘色变黑。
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
		Image.m_Format = CImageInfo::FORMAT_RGBA;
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
			std::vector<float> vPassX(TotalPixels, INF);
			const int MaxDim = std::max(W, H);
			std::vector<int> vV(MaxDim);
			std::vector<float> vZ(MaxDim + 1);
			std::vector<float> vColIn(H);
			std::vector<float> vColOut(H);

			// 忽略极低透明度噪点（压缩残留），保留抗锯齿边缘的亚像素距离。
			const float AvgStep = 0.5f * (StepX + StepY);
			for(int my = 0; my < (int)m_Mask.m_Height; ++my)
			{
				for(int mx = 0; mx < (int)m_Mask.m_Width; ++mx)
				{
					const uint8_t Alpha = m_Mask.m_pData[((size_t)my * m_Mask.m_Width + mx) * 4 + 3];
					if(Alpha >= 24)
					{
						const float Frac = (255.0f - static_cast<float>(Alpha)) / 255.0f;
						const float Sub = Frac * AvgStep;
						vGrid[((size_t)my + PadY) * W + (mx + PadX)] = Sub * Sub;
					}
				}
			}

			const float StepXSq = StepX * StepX;
			for(int y = PadY; y < PadY + (int)m_Mask.m_Height; ++y)
			{
				const size_t RowOffset = (size_t)y * W;
				DistanceTransform1D(&vGrid[RowOffset], &vPassX[RowOffset], W, StepXSq, vV.data(), vZ.data());
			}

			const float StepYSq = StepY * StepY;
			for(int x = 0; x < W; ++x)
			{
				for(int y = 0; y < H; ++y)
					vColIn[y] = vPassX[(size_t)y * W + x];
				DistanceTransform1D(vColIn.data(), vColOut.data(), H, StepYSq, vV.data(), vZ.data());
				for(int y = 0; y < H; ++y)
					vGrid[(size_t)y * W + x] = vColOut[y];
			}

			const auto AlphaAt = [this](int x, int y) -> uint8_t {
				return x >= 0 && y >= 0 && x < (int)m_Mask.m_Width && y < (int)m_Mask.m_Height ? m_Mask.m_pData[((size_t)y * m_Mask.m_Width + x) * 4 + 3] : 0;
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
					const size_t Offset = ((size_t)y * W + x) * 4;
					Image.m_pData[Offset] = 255;
					Image.m_pData[Offset + 1] = 255;
					Image.m_pData[Offset + 2] = 255;
					Image.m_pData[Offset + 3] = static_cast<uint8_t>(std::clamp((int)std::lround(Falloff * InteriorFade * 255.0f), 0, 255));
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
		pGraphics->UnloadTexture(&m_Texture);
		pGraphics->UnloadTexture(&m_GlowTexture);
		m_Mask.Free();
		m_CachedWidth = 0;
		m_CachedGlowRadius = 0;
	}

	void RenderGlow(IGraphics *pGraphics, vec2 Position, vec2 Size, float Angle, ColorRGBA Color, int Radius, bool Flip = false)
	{
		if(Radius <= 0 || Color.a <= 0.0f || m_Mask.m_pData == nullptr)
			return;
		Radius = std::min(Radius, MAX_GLOW_RADIUS);
		if(m_CachedGlowRadius != Radius || !m_GlowTexture.IsValid() || !pGraphics->IsTextureHandleAllocated(m_GlowTexture))
		{
			struct SImageOwner
			{
				CImageInfo m_Image;
				~SImageOwner() { m_Image.Free(); }
			} ImageOwner{BuildGlowImage(Radius)};
			CImageInfo &Image = ImageOwner.m_Image;
			if(Image.m_pData == nullptr)
				return;
			m_GlowQuadScale = vec2((float)Image.m_Width / m_Mask.m_Width, (float)Image.m_Height / m_Mask.m_Height);
			pGraphics->UnloadTexture(&m_GlowTexture);
			m_GlowTexture = pGraphics->LoadTextureRawMove(Image, 0, "qm_skin_glow");
			m_CachedGlowRadius = Radius;
		}
		if(!m_GlowTexture.IsValid() || m_GlowTexture.IsNullTexture() || !pGraphics->IsTextureHandleAllocated(m_GlowTexture))
			return;
		pGraphics->TextureSet(m_GlowTexture);
		pGraphics->QuadsBegin();
		pGraphics->QuadsSetSubset(Flip ? 1.0f : 0.0f, 0, Flip ? 0.0f : 1.0f, 1);
		pGraphics->QuadsSetRotation(Angle);
		pGraphics->SetColor(Color);
		IGraphics::CQuadItem Quad(Position.x, Position.y, Size.x * m_GlowQuadScale.x, Size.y * m_GlowQuadScale.y);
		pGraphics->QuadsDraw(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->QuadsSetSubset(0, 0, 1, 1);
	}

	void Render(IGraphics *pGraphics, vec2 Position, vec2 Size, float Angle, ColorRGBA Color, int Width, bool Flip = false)
	{
		if(Width <= 0 || Color.a <= 0.0f || m_Mask.m_pData == nullptr)
			return;
		if(m_CachedWidth != Width || !m_Texture.IsValid() || !pGraphics->IsTextureHandleAllocated(m_Texture))
		{
			// 上传前的任何异常都要释放扩边像素；移动上传成功后源图已被清空。
			struct SImageOwner
			{
				CImageInfo m_Image;
				~SImageOwner() { m_Image.Free(); }
			} ImageOwner{BuildImage(Width)};
			CImageInfo &Image = ImageOwner.m_Image;
			if(Image.m_pData == nullptr)
				return;
			m_QuadScale = vec2((float)Image.m_Width / m_Mask.m_Width, (float)Image.m_Height / m_Mask.m_Height);
			pGraphics->UnloadTexture(&m_Texture);
			m_Texture = pGraphics->LoadTextureRawMove(Image, 0, "qm_skin_outline");
			m_CachedWidth = Width;
		}
		// 句柄失效（设备重建、槽位复用）时画出来是实心块，当作不可绘制处理。
		if(!m_Texture.IsValid() || m_Texture.IsNullTexture() || !pGraphics->IsTextureHandleAllocated(m_Texture))
			return;
		pGraphics->TextureSet(m_Texture);
		pGraphics->QuadsBegin();
		pGraphics->QuadsSetSubset(Flip ? 1.0f : 0.0f, 0, Flip ? 0.0f : 1.0f, 1);
		pGraphics->QuadsSetRotation(Angle);
		pGraphics->SetColor(Color);
		IGraphics::CQuadItem Quad(Position.x, Position.y, Size.x * m_QuadScale.x, Size.y * m_QuadScale.y);
		pGraphics->QuadsDraw(&Quad, 1);
		pGraphics->QuadsEnd();
		pGraphics->QuadsSetSubset(0, 0, 1, 1);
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
