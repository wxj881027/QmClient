#ifndef ENGINE_CLIENT_OPTIONAL_BACKDROP_H
#define ENGINE_CLIENT_OPTIONAL_BACKDROP_H

#include <base/dbg.h>
#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>

// 使用回贴时的纹理坐标，避免屏幕原点、奇数分辨率和降采样取整带来的偏移。
struct SBackdropRegion
{
	float m_U0, m_V0, m_U1, m_V1;

	struct SScissor
	{
		int m_X0, m_Y0, m_X1, m_Y1;
	};

	float Area() const { return (m_U1 - m_U0) * (m_V1 - m_V0); }

	SBackdropRegion Enclosing(const SBackdropRegion &Other) const
	{
		return {std::min(m_U0, Other.m_U0), std::min(m_V0, Other.m_V0), std::max(m_U1, Other.m_U1), std::max(m_V1, Other.m_V1)};
	}

	float UnionArea(const SBackdropRegion &Other) const
	{
		const float OverlapX = std::max(0.f, std::min(m_U1, Other.m_U1) - std::max(m_U0, Other.m_U0));
		const float OverlapY = std::max(0.f, std::min(m_V1, Other.m_V1) - std::max(m_V0, Other.m_V0));
		return Area() + Other.Area() - OverlapX * OverlapY;
	}

	bool CanMerge(const SBackdropRegion &Other) const
	{
		const float GapX = std::max(m_U0, Other.m_U0) - std::min(m_U1, Other.m_U1);
		const float GapY = std::max(m_V0, Other.m_V0) - std::min(m_V1, Other.m_V1);
		// 分离的面板仍然要求共享边线。相交的窄条也不能仅凭一个交点就模糊整个包围盒。
		if((GapX > 0 && m_V0 != Other.m_V0 && m_V1 != Other.m_V1) ||
			(GapY > 0 && m_U0 != Other.m_U0 && m_U1 != Other.m_U1))
			return false;

		// 延续原先等宽面板的空白预算，每次合并最多带入包围盒四分之一的空白。
		// 面积只决定是否分块，保留舍入边界；真实取样仍使用原始坐标并向外扩边。
		const float Box = Enclosing(Other).Area();
		return UnionArea(Other) >= (0.75f - std::numeric_limits<float>::epsilon()) * Box;
	}

	SScissor Scissor(int Width, int Height) const
	{
		// 最终纹理的双线性取样还会读到相邻纹素。
		return {std::max(0, (int)std::floor(m_U0 * Width) - 1), std::max(0, (int)std::floor(m_V0 * Height) - 1),
			std::min(Width, (int)std::ceil(m_U1 * Width) + 1), std::min(Height, (int)std::ceil(m_V1 * Height) + 1)};
	}
};

struct SBackdropRegions
{
	// 聊天区、右上状态、操作面板、计分板及其媒体/提示条可以同时存在。
	static constexpr int MAX_REGIONS = 8;
	std::array<SBackdropRegion, MAX_REGIONS> m_aRects{};
	int m_Count = 0;

	bool Add(SBackdropRegion Rect)
	{
		if(!(Rect.m_U0 >= 0 && Rect.m_V0 >= 0 && Rect.m_U1 <= 1 && Rect.m_V1 <= 1 && Rect.m_U0 < Rect.m_U1 && Rect.m_V0 < Rect.m_V1))
			return false;
		for(int i = 0; i < m_Count;)
		{
			const auto &Other = m_aRects[i];
			if(!Rect.CanMerge(Other))
			{
				++i;
				continue;
			}
			Rect = Rect.Enclosing(Other);
			m_aRects[i] = m_aRects[--m_Count];
			i = 0;
		}
		if(m_Count == (int)m_aRects.size())
		{
			// 满时只合并额外覆盖最小的一对，候选包括新面板。
			// 其余远处的小面板不必和中间的空白一起经过整条模糊链。
			int First = 0;
			int Second = m_Count;
			float Best = 2.f;
			for(int i = 0; i < m_Count; ++i)
			{
				const auto &A = m_aRects[i];
				for(int j = i + 1; j <= m_Count; ++j)
				{
					const auto &B = j == m_Count ? Rect : m_aRects[j];
					const float Extra = std::max(0.f, A.Enclosing(B).Area() - A.UnionArea(B));
					if(Extra < Best)
					{
						Best = Extra;
						First = i;
						Second = j;
					}
				}
			}
			const auto Merged = m_aRects[First].Enclosing(Second == m_Count ? Rect : m_aRects[Second]);
			if(Second != m_Count)
				m_aRects[Second] = Rect;
			m_aRects[First] = m_aRects[--m_Count];
			// 新包围盒可能接触第三块区域。已有空位，这次插入不再触发容量分支。
			return Add(Merged);
		}
		m_aRects[m_Count++] = Rect;
		return true;
	}

	SBackdropRegions DualKawaseSource(ivec2 Source, ivec2 Destination, bool Upsample) const
	{
		if(Source.x <= 0 || Source.y <= 0 || Destination.x <= 0 || Destination.y <= 0)
			return {};
		// 从实际绘制的像素反推上一层的取样范围。上采样预留 1.5 个纹素，
		// 覆盖两倍插值的 1.125 及噪点模式的 1 + 0.35。各层另留双线性边缘。
		const float Radius = Upsample ? 1.5f : 0.5f;
		return SampledSource(Source, Destination, vec2(Radius, Radius));
	}

	SBackdropRegions SampledSource(ivec2 Source, ivec2 Destination, vec2 TexelRadius) const
	{
		if(Source.x <= 0 || Source.y <= 0 || Destination.x <= 0 || Destination.y <= 0)
			return {};
		const float PadX = TexelRadius.x / Source.x;
		const float PadY = TexelRadius.y / Source.y;
		SBackdropRegions Required;
		for(int i = 0; i < m_Count; ++i)
		{
			const auto Rect = m_aRects[i].Scissor(Destination.x, Destination.y);
			// 滤镜在目标片元中心取样。用首末中心反推，避免每次降采样都把半个目标像素
			// 扩大到上一层。贴边时保留纹理端点（含单像素轴），双线性邻域由 Scissor 补齐。
			const auto First = [](int Start, int Size, float Pad) {
				return Start == 0 ? 0.0f : std::max(0.0f, (Start + 0.5f) / Size - Pad);
			};
			const auto Last = [](int End, int Size, float Pad) {
				return End == Size ? 1.0f : std::min(1.0f, (End - 0.5f) / Size + Pad);
			};
			if(!Required.Add({First(Rect.m_X0, Destination.x, PadX), First(Rect.m_Y0, Destination.y, PadY),
				   Last(Rect.m_X1, Destination.x, PadX), Last(Rect.m_Y1, Destination.y, PadY)}))
				return {};
		}
		return Required;
	}
};

// 目标像素中的半开矩形。双线性采样扩边后，相邻面板可能只在一行或一列相交。
// 先按实际像素去重，再交给各后端，避免重复计算同一片元或向重叠的 blit 目标写入。
struct SBackdropScissors
{
	using SRect = SBackdropRegion::SScissor;
	// 按纵向边界扫描。每个矩形开始时最多新增一段，第 k 个矩形结束时最多露出 N-k 段。
	// 上下两带中未改变的段会直接延长，所以总上界为 N + (N-1) + ... + 1。
	static constexpr int MAX_RECTS = SBackdropRegions::MAX_REGIONS * (SBackdropRegions::MAX_REGIONS + 1) / 2;
	std::array<SRect, MAX_RECTS> m_aRects{};
	int m_Count = 0;

	SBackdropScissors(const SBackdropRegions &Regions, ivec2 Size) :
		SBackdropScissors(Regions, Size, ivec2(1, 1))
	{
	}

	SRect Bounds() const
	{
		SRect Bound = m_aRects[0];
		for(int i = 1; i < m_Count; ++i)
			Bound = Enclose(Bound, m_aRects[i]);
		return Bound;
	}

private:
	friend struct SBackdropCapture;

	static SRect Enclose(const SRect &A, const SRect &B)
	{
		return {std::min(A.m_X0, B.m_X0), std::min(A.m_Y0, B.m_Y0), std::max(A.m_X1, B.m_X1), std::max(A.m_Y1, B.m_Y1)};
	}

	static bool Contains(const SRect &A, const SRect &B)
	{
		return A.m_X0 <= B.m_X0 && A.m_Y0 <= B.m_Y0 && A.m_X1 >= B.m_X1 && A.m_Y1 >= B.m_Y1;
	}

	void ExtendBand(const SRect &Span)
	{
		for(int i = m_Count - 1; i >= 0; --i)
		{
			auto &Previous = m_aRects[i];
			if(Previous.m_Y1 == Span.m_Y0 && Previous.m_X0 == Span.m_X0 && Previous.m_X1 == Span.m_X1)
			{
				Previous.m_Y1 = Span.m_Y1;
				return;
			}
		}
		dbg_assert(m_Count < MAX_RECTS, "Backdrop span count exceeds the sweep bound");
		m_aRects[m_Count++] = Span;
	}

	// 输入已经在最终采样网格上取整。扫描只使用这些端点，不改变像素中心或双线性邻域。
	void SplitOverlaps()
	{
		const int Count = m_Count;
		std::array<SRect, SBackdropRegions::MAX_REGIONS> aInput;
		std::array<int, SBackdropRegions::MAX_REGIONS * 2> aEdges;
		for(int i = 0; i < Count; ++i)
		{
			aInput[i] = m_aRects[i];
			aEdges[2 * i] = aInput[i].m_Y0;
			aEdges[2 * i + 1] = aInput[i].m_Y1;
		}
		std::sort(aInput.begin(), aInput.begin() + Count, [](const SRect &A, const SRect &B) { return A.m_X0 < B.m_X0; });
		std::sort(aEdges.begin(), aEdges.begin() + 2 * Count);

		m_Count = 0;
		for(int i = 1; i < 2 * Count; ++i)
		{
			const int Top = aEdges[i - 1];
			const int Bottom = aEdges[i];
			if(Top == Bottom)
				continue;

			SRect Span{0, Top, 0, Bottom};
			for(int j = 0; j < Count; ++j)
			{
				const auto &Rect = aInput[j];
				if(Rect.m_Y0 > Top || Rect.m_Y1 <= Top)
					continue;
				if(Span.m_X0 == Span.m_X1 || Rect.m_X0 > Span.m_X1)
				{
					if(Span.m_X0 != Span.m_X1)
						ExtendBand(Span);
					Span.m_X0 = Rect.m_X0;
					Span.m_X1 = Rect.m_X1;
				}
				else
					Span.m_X1 = std::max(Span.m_X1, Rect.m_X1);
			}
			if(Span.m_X0 != Span.m_X1)
				ExtendBand(Span);
		}
	}

	SBackdropScissors(const SBackdropRegions &Regions, ivec2 Size, ivec2 Grid)
	{
		if(Size.x <= 0 || Size.y <= 0)
			return;
		if(Regions.m_Count <= 0 || Regions.m_Count > SBackdropRegions::MAX_REGIONS)
		{
			m_aRects[m_Count++] = {0, 0, Size.x, Size.y};
			return;
		}
		const auto Aligned = [&](int Index) {
			const auto Raw = Regions.m_aRects[Index].Scissor(Size.x, Size.y);
			return SRect{Raw.m_X0 / Grid.x * Grid.x, Raw.m_Y0 / Grid.y * Grid.y,
				((Raw.m_X1 - 1) / Grid.x + 1) * Grid.x, ((Raw.m_Y1 - 1) / Grid.y + 1) * Grid.y};
		};
		bool Overlaps = false;
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			auto Rect = Aligned(i);
			if(Rect.m_X0 >= Rect.m_X1 || Rect.m_Y0 >= Rect.m_Y1)
				continue;
			for(int j = 0; j < m_Count;)
			{
				const auto &Other = m_aRects[j];
				const bool SameRow = Other.m_Y0 == Rect.m_Y0 && Other.m_Y1 == Rect.m_Y1;
				const bool SameColumn = Other.m_X0 == Rect.m_X0 && Other.m_X1 == Rect.m_X1;
				if((SameRow && Rect.m_X0 <= Other.m_X1 && Rect.m_X1 >= Other.m_X0) ||
					(SameColumn && Rect.m_Y0 <= Other.m_Y1 && Rect.m_Y1 >= Other.m_Y0) ||
					Contains(Other, Rect) || Contains(Rect, Other))
				{
					Rect = Enclose(Rect, Other);
					m_aRects[j] = m_aRects[--m_Count];
					j = 0;
				}
				else
				{
					Overlaps |= Rect.m_X0 < Other.m_X1 && Rect.m_X1 > Other.m_X0 && Rect.m_Y0 < Other.m_Y1 && Rect.m_Y1 > Other.m_Y0;
					++j;
				}
			}
			m_aRects[m_Count++] = Rect;
		}
		// 常见的单面板、分离角落和对齐连续区域不必排序。
		if(Overlaps && m_Count > 1)
			SplitOverlaps();
	}
};

// 只有源和目标的像素边界同时对齐时才切分 blit。两轴独立取最大公约数，
// 例如 1920 到 1280 每两个目标像素对应三个源像素，奇数高度仍可只裁横向。
// 放大时边缘会读取相邻源纹素，该轴保留完整范围。
struct SBackdropCapture
{
	using SRect = SBackdropScissors::SRect;
	ivec2 m_SourceStep;
	ivec2 m_TargetStep;
	SBackdropScissors m_Target;

	SBackdropCapture(const SBackdropRegions &Regions, ivec2 Source, ivec2 Target) :
		SBackdropCapture(Regions, Source, Target, ivec2(Units(Source.x, Target.x), Units(Source.y, Target.y)))
	{
	}

	SRect SourceRect(int Index) const
	{
		const auto &Rect = m_Target.m_aRects[Index];
		return {Rect.m_X0 / m_TargetStep.x * m_SourceStep.x, Rect.m_Y0 / m_TargetStep.y * m_SourceStep.y,
			Rect.m_X1 / m_TargetStep.x * m_SourceStep.x, Rect.m_Y1 / m_TargetStep.y * m_SourceStep.y};
	}

private:
	static int Units(int Source, int Target)
	{
		return Source >= Target && Target > 0 ? std::gcd(Source, Target) : 1;
	}

	SBackdropCapture(const SBackdropRegions &Regions, ivec2 Source, ivec2 Target, ivec2 Counts) :
		m_SourceStep(Source.x / Counts.x, Source.y / Counts.y),
		m_TargetStep(Target.x / Counts.x, Target.y / Counts.y),
		m_Target(Regions, Source.x > 0 && Source.y > 0 ? Target : ivec2(0, 0), m_TargetStep)
	{
	}
};

// 在世界与 HUD 交界处记录背板命令，直到提交才确定本帧是否实际取样。
class IOptionalBackdrop
{
	// 只在主线程记录。加载过程中可能多次交换画面，世界和 HUD 分开提交则仍是同一张画面。
	uint64_t m_BackdropSwapCount = 0;

protected:
	void AdvanceBackdropSwap() { ++m_BackdropSwapCount; }

public:
	virtual ~IOptionalBackdrop() = default;
	uint64_t BackdropSwapCount() const { return m_BackdropSwapCount; }
	// 0 表示交换链。同一张纹理再次开始绘制时也有独立通道，不能复用上次的菜单边界。
	virtual uint64_t BackdropTargetPass() const = 0;
	// 传入尺寸表示紧接着会录制一份仅供背板使用的临时副本。外部已打开的通道不归背板所有。
	virtual void BeginBackdropCommands(ivec2 TemporaryCopy = ivec2(0, 0)) = 0;
	virtual void EndBackdropCommands() = 0;
	virtual void UseBackdropCommands() = 0;
	virtual void UseBackdropRegion(SBackdropRegion Region) = 0;
};

#endif
