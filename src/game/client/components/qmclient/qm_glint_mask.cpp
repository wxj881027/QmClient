#include "qm_distance_transform.h"
#include "qm_glint.h"

#include <base/dbg.h>

#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace qm_glint
{
	namespace
	{
		constexpr int MAX_SOURCE_SIZE = 512;

		// 缩小时对整个像素覆盖区积分，放大时按像素中心双线性插值。
		struct SFootprint
		{
			double m_From, m_To;

			SFootprint() = default;
			SFootprint(int Index, int In, int Out)
			{
				const double Ratio = (double)In / Out;
				const double Span = std::max(1.0, Ratio);
				m_From = std::clamp((Index + 0.5) * Ratio - Span * 0.5, 0.0, In - Span);
				m_To = std::min((double)In, m_From + Span);
			}

			float Weight(int I) const
			{
				return (float)(std::min(m_To, (double)(I + 1)) - std::max(m_From, (double)I));
			}
		};

		template<typename F>
		float Sample(const SFootprint &X, const SFootprint &Y, F Read)
		{
			float Sum = 0;
			for(int y = (int)Y.m_From; y < Y.m_To; ++y)
			{
				const float Wy = Y.Weight(y);
				for(int x = (int)X.m_From; x < X.m_To; ++x)
				{
					const float Weight = Wy * X.Weight(x);
					Sum += Weight * Read(x, y, Weight);
				}
			}
			return Sum / (float)((X.m_To - X.m_From) * (Y.m_To - Y.m_From));
		}

		// 按行复用横向采样区间。原尺寸精灵只读一次像素，缩放仍按原来的 y、x 顺序累加。
		template<typename TRead, typename TStore>
		bool Resample(int InW, int InH, int OutW, int OutH, TRead Read, TStore Store, const IJob *pJob = nullptr)
		{
			const bool Original = InW == OutW && InH == OutH;
			std::array<SFootprint, MAX_SOURCE_SIZE> aColumns;
			dbg_assert(OutW <= MAX_SOURCE_SIZE, "Glint sample width exceeds column storage");
			if(!Original)
				for(int x = 0; x < OutW; ++x)
					aColumns[x] = SFootprint(x, InW, OutW);

			for(int y = 0; y < OutH; ++y)
			{
				if(pJob && y % 16 == 0 && pJob->State() == IJob::STATE_ABORTED)
					return false;
				const SFootprint Row(y, InH, OutH);
				for(int x = 0; x < OutW; ++x)
					Store(x, y, Original ? Read(x, y, 1.0f) : Sample(aColumns[x], Row, Read));
			}
			return true;
		}

		float Smooth(float T)
		{
			T = std::clamp(T, 0.0f, 1.0f);
			return T * T * (3 - 2 * T);
		}

		bool Valid(const SSource &Source)
		{
			return Source.m_Colors > 0 && Source.m_Width > 0 && Source.m_Height > 0 &&
			       std::max(Source.m_Width, Source.m_Height) <= MAX_SOURCE_SIZE &&
			       Source.m_vAlpha.size() == (size_t)Source.m_Width * Source.m_Height;
		}

		// 按八连通区域判断孤立杂点，单像素宽的斜线也能连起来。
		// 有明显主体才去噪，中心瞄点和独立的小型图案须保留。
		void RemoveSpecks(SSource &Source)
		{
			auto &vAlpha = Source.m_vAlpha;
			const int W = Source.m_Width, H = Source.m_Height;
			const int Limit = std::clamp(W * H / 8192, 1, 16);
			std::vector<unsigned char> vVisited(vAlpha.size());
			std::vector<int> vQueue, vSpecks;
			int Largest = 0;
			for(int First = 0; First < W * H; ++First)
			{
				if(!vAlpha[First] || vVisited[First])
					continue;
				vQueue.clear();
				vQueue.push_back(First);
				vVisited[First] = 1;
				bool Center = false;
				bool HasCore = false;
				for(size_t Head = 0; Head < vQueue.size(); ++Head)
				{
					if(vAlpha[vQueue[Head]] >= 128)
						HasCore = true;
					const int X = vQueue[Head] % W, Y = vQueue[Head] / W;
					if(std::abs(2 * X + 1 - W) <= 2 && std::abs(2 * Y + 1 - H) <= 2)
						Center = true;
					for(int y = std::max(Y - 1, 0); y <= std::min(Y + 1, H - 1); ++y)
						for(int x = std::max(X - 1, 0); x <= std::min(X + 1, W - 1); ++x)
						{
							const int Next = y * W + x;
							if(vAlpha[Next] && !vVisited[Next])
							{
								vVisited[Next] = 1;
								vQueue.push_back(Next);
							}
						}
				}
				if(HasCore)
					Largest = std::max(Largest, (int)vQueue.size());
				// 没有实心部分的独立残影，即使是一整圈也不单独发光。
				if(!Center && (!HasCore || (int)vQueue.size() <= Limit))
					vSpecks.insert(vSpecks.end(), vQueue.begin(), vQueue.end());
			}
			if(Largest >= 8 * Limit)
				for(int Index : vSpecks)
					vAlpha[Index] = 0;
		}

		struct SMaskGrid
		{
			int m_Width, m_Height, m_Samples, m_Pad;
			float m_EdgeWidth, m_Glow, m_Feather;

			vec2 Extent() const
			{
				return vec2((float)(m_Width + 2 * m_Pad) / m_Width, (float)(m_Height + 2 * m_Pad) / m_Height);
			}
		};

		// 裁剪和真正建图共用取整后的几何尺寸，细长精灵也保留整个外扩范围。
		SMaskGrid MaskGrid(const SSource &Source, const SGeometry &Geometry)
		{
			const float RadiusRatio = std::clamp(Geometry.m_Bloom, 0, 3200) * 0.01f;
			const float WidthRatio = std::clamp(Geometry.m_Width, 1, 1000) * 0.001f;
			const int Quality = std::clamp(Geometry.m_Quality, 0, 2);
			// 高档以两倍分辨率计算边缘，再把四个子像素合成一个纹素。大范围指针光晕也限制工作区大小。
			const int Samples = Quality == 2 ? 2 : 1;
			constexpr float aResolution[] = {64, 160, 256};
			const float Resolution = std::min(aResolution[Quality], 504.0f / (1 + 2 * (RadiusRatio + WidthRatio)));
			const float Scale = Resolution / std::max(Source.m_Width, Source.m_Height);
			const int W = std::max(1, round_to_int(Source.m_Width * Scale));
			const int H = std::max(1, round_to_int(Source.m_Height * Scale));
			const float Width = std::max(0.65f, WidthRatio * Resolution);
			const float Glow = RadiusRatio * Resolution;
			const float Feather = 0.5f + std::clamp(Geometry.m_Softness, 0, 100) * 0.01f * Width;
			const int Pad = (int)std::ceil(Width + std::max(Glow, Feather)) + 3;
			return {W, H, Samples, Pad, Width, Glow, Feather};
		}

		void SquareDistance(std::vector<float> &vDistance, int W, int H, const IJob *pJob)
		{
			for(int Step : {1, -1})
			{
				const int Dy = Step * W;
				for(int y = Step > 0 ? 1 : H - 2; y >= 1 && y < H - 1; y += Step)
				{
					if(pJob && y % 16 == 0 && pJob->State() == IJob::STATE_ABORTED)
						return;
					for(int x = Step > 0 ? 1 : W - 2; x >= 1 && x < W - 1; x += Step)
					{
						const int I = y * W + x;
						const float Neighbor = std::min({vDistance[I - Step], vDistance[I - Dy], vDistance[I - Dy - 1], vDistance[I - Dy + 1]});
						vDistance[I] = std::min(vDistance[I], Neighbor + 1.0f);
					}
				}
			}
		}
	}

	SSource Capture(const CImageInfo &Image, size_t X, size_t Y, size_t Width, size_t Height)
	{
		SSource Result;
		size_t Bytes;
		if(!Image.m_pData || Image.m_Format == CImageInfo::FORMAT_UNDEFINED || !Width || !Height ||
			X > Image.m_Width || Y > Image.m_Height || Width > Image.m_Width - X || Height > Image.m_Height - Y ||
			std::max(Width, Height) > (size_t)std::numeric_limits<int>::max() || !Image.DataSize(Bytes))
			return Result;

		// 仅保留单个精灵的覆盖率，高清图也有固定的常驻内存上限。
		const float Scale = std::min(1.0f, (float)MAX_SOURCE_SIZE / std::max(Width, Height));
		const int W = Result.m_Width = std::max(1, round_to_int(Width * Scale));
		const int H = Result.m_Height = std::max(1, round_to_int(Height * Scale));
		Result.m_vAlpha.resize(static_cast<size_t>(W) * H);
		struct SBucket
		{
			vec3 m_Sum = vec3(0, 0, 0);
			float m_Weight = 0;
		};
		std::array<SBucket, 512> aBuckets{};
		const auto Read = [&](int Sx, int Sy, float Weight) {
			const ColorRGBA C = Image.PixelColor(X + Sx, Y + Sy);
			if(C.a == 0)
				return 0.0f;
			auto &Bucket = aBuckets[(int)(C.r * 7.99f) * 64 + (int)(C.g * 7.99f) * 8 + (int)(C.b * 7.99f)];
			Bucket.m_Sum += vec3(C.r, C.g, C.b) * (C.a * Weight);
			Bucket.m_Weight += C.a * Weight;
			return C.a * C.a;
		};
		// 均方根保留亚像素亮线，均匀的半透明投影仍保持原本的透明度。
		Resample((int)Width, (int)Height, W, H, Read, [&](int x, int y, float Energy) {
			Result.m_vAlpha[y * W + x] = (unsigned char)round_to_int(255 * std::sqrt(std::clamp(Energy, 0.0f, 1.0f)));
		});
		std::partial_sort(aBuckets.begin(), aBuckets.begin() + Result.m_aPalette.size(), aBuckets.end(),
			[](const SBucket &A, const SBucket &B) { return A.m_Weight > B.m_Weight; });
		for(size_t i = 0; i < Result.m_aPalette.size() && aBuckets[i].m_Weight > 0; ++i)
		{
			const vec3 C = aBuckets[i].m_Sum / aBuckets[i].m_Weight;
			Result.m_aPalette[Result.m_Colors++] = ColorRGBA(C.x, C.y, C.z, 1);
		}
		return Result;
	}

	void PrepareCoverage(SSource &Source, ETarget Target)
	{
		if(!Valid(Source))
		{
			Source = {};
			return;
		}
		auto &vAlpha = Source.m_vAlpha;
		const int Peak = *std::max_element(vAlpha.begin(), vAlpha.end());
		if(Peak <= 6)
		{
			Source = {};
			return;
		}

		const bool Soft = Target == PARTICLES || Target == EXTRAS || Target == SLASH;
		if(Soft)
		{
			// 烟雾、刀光等保留整段渐变，不按实体贴图的阈值抠图。
			for(auto &Alpha : vAlpha)
				Alpha = (unsigned char)round_to_int(255 * Smooth((Alpha / (float)Peak - 0.03f) / 0.97f));
			return;
		}

		// 用相邻像素共同达到的峰值估计主体不透明度，避免孤立亮点压低整张浅色准星的覆盖率。
		int StablePeak = 0;
		const int W = Source.m_Width;
		for(int i = 0; i < (int)vAlpha.size() && StablePeak < Peak; ++i)
		{
			if(vAlpha[i] <= StablePeak)
				continue;
			if(i % W != 0)
				StablePeak = std::max<int>(StablePeak, std::min(vAlpha[i], vAlpha[i - 1]));
			if(i >= W)
				StablePeak = std::max<int>(StablePeak, std::min(vAlpha[i], vAlpha[i - W]));
		}
		const float Reference = (float)(StablePeak * 2 > Peak ? StablePeak : Peak);
		// 低覆盖率的投影不产生轮廓，过渡区使用连续覆盖率，避免放大抗锯齿残边。
		for(auto &Alpha : vAlpha)
			Alpha = (unsigned char)round_to_int(255 * Smooth((Alpha / Reference - 0.52f) / 0.26f));
		RemoveSpecks(Source);
	}

	vec2 CSystem::MaskExtent(const SSource &Source, const SGeometry &Geometry)
	{
		return Valid(Source) ? MaskGrid(Source, Geometry).Extent() : vec2(1, 1);
	}

	SMask BuildMask(const SSource &Source, const SGeometry &Geometry, const IJob *pJob)
	{
		SMask Mask;
		if(!Valid(Source) || (pJob && pJob->State() == IJob::STATE_ABORTED))
			return Mask;
		const int Peak = *std::max_element(Source.m_vAlpha.begin(), Source.m_vAlpha.end());
		if(!Peak)
			return Mask;

		const auto Grid = MaskGrid(Source, Geometry);
		const auto &[W, H, Samples, Pad, Width, Glow, Feather] = Grid;
		const int WidthPx = W + 2 * Pad;
		const int HeightPx = H + 2 * Pad;
		Mask.m_Extent = Grid.Extent();
		const int Stride = WidthPx * Samples;
		const int Rows = HeightPx * Samples;
		const int Border = Pad * Samples;
		const size_t SampleCount = static_cast<size_t>(Stride) * Rows;
		std::vector<unsigned char> vCoverage(SampleCount, 0);
		int MaxCoverage = 0;
		int Left = W * Samples, Right = -1, Top = H * Samples, Bottom = -1;
		const auto Read = [&](int Sx, int Sy, float) {
			const int A = Source.m_vAlpha[Sy * Source.m_Width + Sx];
			return A * 32 <= Peak ? 0.0f : (float)A;
		};
		const auto Store = [&](int x, int y, float Alpha) {
			const int Coverage = std::clamp(round_to_int(Alpha), 0, 255);
			if(!Coverage)
				return;
			vCoverage[(y + Border) * Stride + x + Border] = (unsigned char)Coverage;
			MaxCoverage = std::max(MaxCoverage, Coverage);
			Left = std::min(Left, x);
			Right = std::max(Right, x);
			Top = std::min(Top, y);
			Bottom = std::max(Bottom, y);
		};
		if(!Resample(Source.m_Width, Source.m_Height, W * Samples, H * Samples, Read, Store, pJob) || !MaxCoverage)
			return {};

		// 遮罩覆盖率只有 256 级，按原浮点公式分别计算初始距离和外部权重。
		const bool Round = Geometry.m_Shape == 0;
		const float Reach = Width + std::max(Glow, Feather);
		std::array<float, 256> aInitial, aOutside;
		for(int i = 0; i <= MaxCoverage; ++i)
		{
			const float Opacity = (float)i / MaxCoverage;
			const float Offset = std::max(0.0f, 1 - 2 * Opacity) * (Reach + 0.5f) * Samples;
			aInitial[i] = Round ? Offset * Offset : Offset;
			aOutside[i] = 1 - Smooth(Opacity);
		}
		std::vector<float> vDistance(SampleCount, 1e20f);
		for(int y = Top + Border; y <= Bottom + Border; ++y)
		{
			for(int x = Left + Border; x <= Right + Border; ++x)
			{
				const int I = y * Stride + x;
				if(vCoverage[I])
					vDistance[I] = aInitial[vCoverage[I]];
			}
		}
		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return {};
		if(Round)
		{
			const int EmptyRows = Border + std::min(Top, H * Samples - Bottom - 1);
			qm_distance_transform::Transform2D(vDistance, Stride, Rows, 1.f, 1.f, EmptyRows, [](float Value) { return std::sqrt(Value); });
		}
		else
			SquareDistance(vDistance, Stride, Rows, pJob);

		if(pJob && pJob->State() == IJob::STATE_ABORTED)
			return {};
		const bool Shaded = Geometry.m_Shape == 2;
		if(!Mask.m_Pixels.Allocate(WidthPx, HeightPx, Shaded ? CImageInfo::FORMAT_RA : CImageInfo::FORMAT_R))
			return {};
		auto *pPixel = Mask.m_Pixels.Image().m_pData;
		const float Intensity = std::clamp(Geometry.m_Intensity, 0, 200) * 0.005f;
		// 只对有覆盖的子像素包围盒及其完整留边求光晕。整张纹理仍保留原尺寸和透明区颜色。
		const int StartX = Left / Samples;
		const int EndX = Right / Samples + 1 + 2 * Pad;
		const int StartY = Top / Samples;
		const int EndY = Bottom / Samples + 1 + 2 * Pad;
		const auto Clear = [&](int Count) {
			if(!Shaded)
				pPixel = std::fill_n(pPixel, Count, (unsigned char)0);
			else
				for(int i = 0; i < Count; ++i)
				{
					*pPixel++ = 255;
					*pPixel++ = 0;
				}
		};
		Clear(StartY * WidthPx);
		for(int y = StartY; y < EndY; ++y)
		{
			if(pJob && y % 16 == 0 && pJob->State() == IJob::STATE_ABORTED)
				return {};
			Clear(StartX);
			for(int x = StartX; x < EndX; ++x)
			{
				float Alpha = 0, Shade = 0;
				for(int Sy = 0; Sy < Samples; ++Sy)
					for(int Sx = 0; Sx < Samples; ++Sx)
					{
						const int I = (y * Samples + Sy) * Stride + x * Samples + Sx;
						const float D = std::max(0.0f, (vDistance[I] - 0.5f) / Samples);
						if(vCoverage[I] == MaxCoverage || D >= Reach)
							continue;
						// 深浅不同的实心区域都应镂空，只在临近边界时保留部分像素的覆盖率。
						if(2 * vCoverage[I] >= MaxCoverage &&
							2 * std::min({vCoverage[I - 1], vCoverage[I + 1], vCoverage[I - Stride], vCoverage[I + Stride]}) >= MaxCoverage)
							continue;
						const float Edge = Smooth(0.5f + (Width - D) / (2 * Feather));
						// 近处有紧贴轮廓的亮边，远处柔和衰减到零，两层共用同一张遮罩。
						float Halo = 0;
						if(Glow > 0 && Intensity > 0 && D < Width + Glow)
						{
							const float T = std::max(0.0f, (D - Width) / Glow);
							const float Near = 1 - Smooth(T * 2.5f);
							const float Far = 1 - Smooth(T);
							Halo = Intensity * (0.4f * Near + 0.6f * Far * Far);
						}
						const float A = aOutside[vCoverage[I]] * (Edge + (1 - Edge) * Halo);
						Alpha += A;
						if(Geometry.m_Shape == 2 && Edge > 0)
						{
							const float Light = std::clamp((vDistance[I - 1] - vDistance[I + 1]) * 0.06f + (vDistance[I - Stride] - vDistance[I + Stride]) * 0.11f, -0.32f, 0.18f);
							Shade += A * (0.18f - Light);
						}
					}
				if(Shaded)
					*pPixel++ = Shade > 0 && Alpha > 0 ? (unsigned char)round_to_int(255 * (1 - Shade / Alpha)) : 255;
				*pPixel++ = (unsigned char)round_to_int(255 * Alpha / (Samples * Samples));
			}
			Clear(WidthPx - EndX);
		}
		Clear((HeightPx - EndY) * WidthPx);
		return Mask;
	}
}
