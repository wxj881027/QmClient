#ifndef ENGINE_CLIENT_OPTIONAL_BACKDROP_H
#define ENGINE_CLIENT_OPTIONAL_BACKDROP_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cmath>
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

	bool CanMerge(const SBackdropRegion &Other) const
	{
		const float GapX = std::max(m_U0, Other.m_U0) - std::min(m_U1, Other.m_U1);
		const float GapY = std::max(m_V0, Other.m_V0) - std::min(m_V1, Other.m_V1);
		if(GapX <= 0 && GapY <= 0)
			return true;

		// 共用一侧边线的 HUD 面板可以合批，间距最多占合并后该方向长度的四分之一。
		if(m_U0 == Other.m_U0 || m_U1 == Other.m_U1)
			return 3 * GapY <= (m_V1 - m_V0) + (Other.m_V1 - Other.m_V0);
		if(m_V0 == Other.m_V0 || m_V1 == Other.m_V1)
			return 3 * GapX <= (m_U1 - m_U0) + (Other.m_U1 - Other.m_U0);
		return false;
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
					const float Extra = A.Enclosing(B).Area() - A.Area() - B.Area();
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
			if(!Required.Add({std::max(0.0f, (float)Rect.m_X0 / Destination.x - PadX), std::max(0.0f, (float)Rect.m_Y0 / Destination.y - PadY),
				   std::min(1.0f, (float)Rect.m_X1 / Destination.x + PadX), std::min(1.0f, (float)Rect.m_Y1 / Destination.y + PadY)}))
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
	static constexpr int MAX_RECTS = 2 * SBackdropRegions::MAX_REGIONS;
	std::array<SRect, MAX_RECTS> m_aRects{};
	int m_Count = 0;

	SBackdropScissors(const SBackdropRegions &Regions, ivec2 Size) :
		SBackdropScissors(Regions, Size, ivec2(1, 1), false)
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

	// 只扣掉已经输出的交集。递归深度受当前区域数限制，且每一层都前进到下一块。
	bool Insert(const SRect &Rect, int First, int End)
	{
		if(Rect.m_X0 >= Rect.m_X1 || Rect.m_Y0 >= Rect.m_Y1)
			return true;
		for(int i = First; i < End; ++i)
		{
			const auto &Other = m_aRects[i];
			const int X0 = std::max(Rect.m_X0, Other.m_X0);
			const int X1 = std::min(Rect.m_X1, Other.m_X1);
			const int Y0 = std::max(Rect.m_Y0, Other.m_Y0);
			const int Y1 = std::min(Rect.m_Y1, Other.m_Y1);
			if(X0 >= X1 || Y0 >= Y1)
				continue;
			return Insert({Rect.m_X0, Rect.m_Y0, Rect.m_X1, Y0}, i + 1, End) &&
			       Insert({Rect.m_X0, Y1, Rect.m_X1, Rect.m_Y1}, i + 1, End) &&
			       Insert({Rect.m_X0, Y0, X0, Y1}, i + 1, End) &&
			       Insert({X1, Y0, Rect.m_X1, Y1}, i + 1, End);
		}
		if(m_Count == MAX_RECTS)
			return false;
		m_aRects[m_Count++] = Rect;
		return true;
	}

	SBackdropScissors(const SBackdropRegions &Regions, ivec2 Size, ivec2 Grid, bool Capture)
	{
		if(Size.x <= 0 || Size.y <= 0)
			return;
		if(Regions.m_Count == 0)
		{
			m_aRects[m_Count++] = {0, 0, Size.x, Size.y};
			return;
		}
		const auto Aligned = [&](int Index) {
			const auto Raw = Regions.m_aRects[Index].Scissor(Size.x, Size.y);
			return SRect{Raw.m_X0 / Grid.x * Grid.x, Raw.m_Y0 / Grid.y * Grid.y,
				((Raw.m_X1 - 1) / Grid.x + 1) * Grid.x, ((Raw.m_Y1 - 1) / Grid.y + 1) * Grid.y};
		};
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			auto Rect = Aligned(i);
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
					++j;
			}
			if(Insert(Rect, 0, m_Count))
				continue;

			// 极端碎片化时不再拆分。滤镜仍按原区域逐块覆盖，捕获只复制这些区域的外接矩形。
			m_Count = Regions.m_Count;
			for(int j = 0; j < m_Count; ++j)
				m_aRects[j] = Aligned(j);
			if(Capture)
			{
				m_aRects[0] = Bounds();
				m_Count = 1;
			}
			break;
		}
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
		m_Target(Regions, Source.x > 0 && Source.y > 0 ? Target : ivec2(0, 0), m_TargetStep, true)
	{
	}
};

// 在世界与 HUD 交界处记录背板命令，直到提交才确定本帧是否实际取样。
class IOptionalBackdrop
{
public:
	virtual ~IOptionalBackdrop() = default;
	virtual void BeginBackdropCommands() = 0;
	virtual void EndBackdropCommands() = 0;
	virtual void UseBackdropCommands() = 0;
	virtual void UseBackdropRegion(SBackdropRegion Region) = 0;
};

#endif
