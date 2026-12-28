#include "qm_glint.h"

#include <engine/image.h>

#include <algorithm>
#include <cmath>

namespace qm_glint
{
	SSource Capture(const CImageInfo &Image, size_t X, size_t Y, size_t Width, size_t Height)
	{
		SSource Result;
		if(!Image.m_pData || Image.m_Format == CImageInfo::FORMAT_UNDEFINED || !Width || !Height ||
			X > Image.m_Width || Y > Image.m_Height || Width > Image.m_Width - X || Height > Image.m_Height - Y)
			return Result;

		// 不保留整张材质包。缩小高清图时每格做有限次采样，避免漏掉细边。
		const float Scale = std::min(1.0f, 192.0f / std::max(Width, Height));
		const int W = Result.m_Width = std::max(1, round_to_int(Width * Scale));
		const int H = Result.m_Height = std::max(1, round_to_int(Height * Scale));
		Result.m_vAlpha.resize(W * H);
		struct SBucket
		{
			vec3 m_Sum = vec3(0, 0, 0);
			float m_Weight = 0;
		};
		std::array<SBucket, 512> aBuckets{};
		const int Samples = std::clamp((int)std::ceil(1.0f / Scale), 1, 4);
		for(int y = 0; y < H; ++y)
		{
			for(int x = 0; x < W; ++x)
			{
				float Alpha = 0;
				for(int j = 0; j < Samples; ++j)
					for(int i = 0; i < Samples; ++i)
					{
						const size_t Sx = (2 * (x * Samples + i) + 1) * Width / (2 * W * Samples);
						const size_t Sy = (2 * (y * Samples + j) + 1) * Height / (2 * H * Samples);
						const ColorRGBA C = Image.PixelColor(X + Sx, Y + Sy);
						if(C.a <= 0)
							continue;
						Alpha = std::max(Alpha, C.a);
						auto &Bucket = aBuckets[(int)(C.r * 7.99f) * 64 + (int)(C.g * 7.99f) * 8 + (int)(C.b * 7.99f)];
						Bucket.m_Sum += vec3(C.r, C.g, C.b) * C.a;
						Bucket.m_Weight += C.a;
					}
				Result.m_vAlpha[y * W + x] = (unsigned char)round_to_int(Alpha * 255);
			}
		}
		std::partial_sort(aBuckets.begin(), aBuckets.begin() + Result.m_aPalette.size(), aBuckets.end(),
			[](const SBucket &A, const SBucket &B) { return A.m_Weight > B.m_Weight; });
		for(size_t i = 0; i < Result.m_aPalette.size() && aBuckets[i].m_Weight > 0; ++i)
		{
			const vec3 C = aBuckets[i].m_Sum / aBuckets[i].m_Weight;
			Result.m_aPalette[Result.m_Colors++] = ColorRGBA(C.x, C.y, C.z, 1);
		}
		return Result;
	}

	SMask BuildMask(const SSource &Source, const SGeometry &Geometry)
	{
		SMask Mask;
		if(!Source.m_Colors || Source.m_Width <= 0 || Source.m_Height <= 0 || Source.m_vAlpha.size() != (size_t)Source.m_Width * Source.m_Height)
			return Mask;

		// 距离场按精灵长边归一化，指针很小时给固定像素的高光留足边距。
		const float RadiusRatio = std::clamp(Geometry.m_Bloom, 0, 3200) * 0.01f;
		const float WidthRatio = std::clamp(Geometry.m_Width, 1, 1000) * 0.001f;
		const int Quality = std::clamp(Geometry.m_Quality, 0, 2);
		const float Resolution = std::min(64.0f * (1 + Quality), 376.0f / (1 + 2 * (RadiusRatio + WidthRatio)));
		const float Scale = Resolution / std::max(Source.m_Width, Source.m_Height);
		const int W = std::max(1, round_to_int(Source.m_Width * Scale));
		const int H = std::max(1, round_to_int(Source.m_Height * Scale));
		const float Width = std::max(0.65f, WidthRatio * Resolution);
		const float Glow = RadiusRatio * Resolution;
		const float Feather = 0.5f + Geometry.m_Softness * 0.01f * Width;
		const int Pad = (int)std::ceil(Width + std::max(Glow, Feather)) + 3;
		// 用相对透明度识别轮廓，避免把缩放留下的近透明残边放大成实心弧线。
		const int Peak = *std::max_element(Source.m_vAlpha.begin(), Source.m_vAlpha.end());
		if(Peak == 0)
			return Mask;
		const int Cutoff = (Peak + 2) / 3;
		const int Stride = Mask.m_Width = W + 2 * Pad;
		const int Rows = Mask.m_Height = H + 2 * Pad;
		Mask.m_Extent = vec2((float)Stride / W, (float)Rows / H);
		std::vector<float> vDistance(Stride * Rows, 10000.0f);
		for(int y = 0; y < H; ++y)
		{
			for(int x = 0; x < W; ++x)
			{
				unsigned char Alpha = 0;
				for(int Sy = y * Source.m_Height / H; Sy < std::max(y * Source.m_Height / H + 1, (y + 1) * Source.m_Height / H); ++Sy)
					for(int Sx = x * Source.m_Width / W; Sx < std::max(x * Source.m_Width / W + 1, (x + 1) * Source.m_Width / W); ++Sx)
						Alpha = std::max(Alpha, Source.m_vAlpha[Sy * Source.m_Width + Sx]);
				if(Alpha >= Cutoff)
					vDistance[(y + Pad) * Stride + x + Pad] = 1.0f - (float)Alpha / Peak;
			}
		}

		// 两次扫描传播最近轮廓距离。对角代价为 1 得到方角，平方根 2 得到近圆角。
		const float Diagonal = Geometry.m_Shape == 0 ? std::sqrt(2.0f) : 1.0f;
		for(int Step : {1, -1})
		{
			const int Dy = Step * Stride;
			for(int y = Step > 0 ? 1 : Rows - 2; y >= 1 && y < Rows - 1; y += Step)
				for(int x = Step > 0 ? 1 : Stride - 2; x >= 1 && x < Stride - 1; x += Step)
				{
					const int I = y * Stride + x;
					vDistance[I] = std::min({vDistance[I], std::min(vDistance[I - Step], vDistance[I - Dy]) + 1.0f,
						std::min(vDistance[I - Dy - 1], vDistance[I - Dy + 1]) + Diagonal});
				}
		}

		Mask.m_vRgba.resize(Stride * Rows * 4, 255);
		for(int i = 0; i < Stride * Rows; ++i)
		{
			const float D = vDistance[i];
			auto *p = &Mask.m_vRgba[4 * i];
			// 同时裁掉原图覆盖区的描边和泛光，镂空时内部不会再被模糊填满。
			if(D < 1.0f || D > Width + Glow + Feather)
			{
				p[3] = 0;
				continue;
			}
			const float Edge = std::clamp(0.5f + (Width + 0.5f - D) / (2 * Feather), 0.0f, 1.0f);
			const float Falloff = Glow > 0 ? std::clamp(1 - (D - Width) / Glow, 0.0f, 1.0f) : 0;
			const float Halo = std::min(1.0f, Geometry.m_Intensity * 0.005f * Falloff * Falloff);
			p[3] = (unsigned char)round_to_int(255 * (Edge + (1 - Edge) * Halo));
			if(Geometry.m_Shape == 2 && Edge > 0 && i > Stride && i + Stride < Stride * Rows)
			{
				const float Light = std::clamp((vDistance[i - 1] - vDistance[i + 1]) * 0.06f + (vDistance[i - Stride] - vDistance[i + Stride]) * 0.11f, -0.32f, 0.18f);
				p[0] = p[1] = p[2] = (unsigned char)round_to_int(255 * (0.82f + Light));
			}
		}
		return Mask;
	}
}
