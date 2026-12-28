#ifndef ENGINE_CLIENT_OPTIONAL_BACKDROP_H
#define ENGINE_CLIENT_OPTIONAL_BACKDROP_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cmath>

// 使用回贴时的纹理坐标，避免屏幕原点、奇数分辨率和降采样取整带来的偏移。
struct SBackdropRegion
{
	float m_U0, m_V0, m_U1, m_V1;

	struct SScissor
	{
		int m_X0, m_Y0, m_X1, m_Y1;
	};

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
			Rect = {std::min(Rect.m_U0, Other.m_U0), std::min(Rect.m_V0, Other.m_V0), std::max(Rect.m_U1, Other.m_U1), std::max(Rect.m_V1, Other.m_V1)};
			m_aRects[i] = m_aRects[--m_Count];
			i = 0;
		}
		if(m_Count == (int)m_aRects.size())
		{
			// 超过容量时并成包围盒仍保持局部裁剪，不能整帧退回全屏模糊。
			for(int i = 0; i < m_Count; ++i)
			{
				Rect.m_U0 = std::min(Rect.m_U0, m_aRects[i].m_U0);
				Rect.m_V0 = std::min(Rect.m_V0, m_aRects[i].m_V0);
				Rect.m_U1 = std::max(Rect.m_U1, m_aRects[i].m_U1);
				Rect.m_V1 = std::max(Rect.m_V1, m_aRects[i].m_V1);
			}
			m_aRects[0] = Rect;
			m_Count = 1;
			return true;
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
