#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_CHAIN_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_CHAIN_H

#include <engine/graphics.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

// 只依赖钩头和角色的最终绘制位置。小窗与主画面可以共享同一组世界坐标，
// 练习分支、插值和回放只要改变了任一端点，立即按新位置重建。
class CQmHookChain
{
	using TLink = IGraphics::SRenderSpriteInfo;
	static constexpr int SPACING = 24;
	static constexpr int MAX_LINKS = 1024;
	// 默认钩长 380，普通钩链可以直接保留。超长钩链共用角色组件的一块工作区。
	static constexpr int CACHED_LINKS = 16;
	std::array<TLink, CACHED_LINKS> m_aLinks;
	vec2 m_Player{};
	vec2 m_Head{};
	vec2 m_Direction{};
	vec2 m_HandDirection{};
	float m_Angle = 0.f;
	int m_Count = -1;

	struct SRange
	{
		int m_First;
		int m_End;
	};

	static bool SamePoint(vec2 A, vec2 B)
	{
		return std::bit_cast<uint32_t>(A.x) == std::bit_cast<uint32_t>(B.x) &&
		       std::bit_cast<uint32_t>(A.y) == std::bit_cast<uint32_t>(B.y);
	}

	vec2 Center(int Index) const
	{
		return m_Head + m_Direction * static_cast<float>((Index + 1) * SPACING);
	}

	void Write(TLink *pLinks, SRange Range) const
	{
		for(int i = Range.m_First; i < Range.m_End; ++i)
			pLinks[i] = {Center(i), 1.f, m_Angle};
	}

	void Prepare(vec2 Player, vec2 Head)
	{
		if(m_Count >= 0 && SamePoint(Player, m_Player) && SamePoint(Head, m_Head))
			return;
		m_Player = Player;
		m_Head = Head;
		const vec2 Delta = Player - Head;
		const float Distance = length(Delta);
		// 与 normalize 一样先求倒数再相乘。手的方向仍用反向减法，保留零分量的符号。
		const float Scale = Distance == 0.f ? 0.f : 1.f / Distance;
		m_Direction = Distance == 0.f ? vec2(0.f, 0.f) : Delta * Scale;
		m_HandDirection = Distance == 0.f ? vec2(0.f, 0.f) : (Head - Player) * Scale;
		m_Angle = angle(m_Direction) + pi;

		// 第 n 节必须严格满足 n * 24 < Distance，整除时不能多画最末一节。
		m_Count = 0;
		if(Distance > MAX_LINKS * SPACING)
			m_Count = MAX_LINKS;
		else if(Distance > SPACING)
		{
			m_Count = static_cast<int>(Distance / SPACING);
			if(m_Count * SPACING >= Distance)
				--m_Count;
		}
		if(m_Count <= CACHED_LINKS)
			Write(m_aLinks.data(), {0, m_Count});
	}

	// 直线在每个坐标轴上单调。用原始中心计算做二分，不在交点处重新起链，
	// 以免改变首节的间距、混合次序和拖影位移。
	SRange Visible(CScreenRect Screen) const
	{
		SRange Range{0, m_Count};
		if(!m_Count || (Screen.Inside(m_Player) && Screen.Inside(m_Head)))
			return Range;
		// 沿用发光和拖影之前的边界。24 × 16 的链节在任意角度都落在此范围内。
		Screen.Expand(64.f);
		if(m_Count <= CACHED_LINKS)
		{
			while(Range.m_First < Range.m_End && !Screen.Inside(m_aLinks[Range.m_First].m_Pos))
				++Range.m_First;
			while(Range.m_First < Range.m_End && !Screen.Inside(m_aLinks[Range.m_End - 1].m_Pos))
				--Range.m_End;
			return Range;
		}

		const auto LowerBound = [&](const auto &Before) {
			int Left = Range.m_First;
			int Right = Range.m_End;
			while(Left < Right)
			{
				const int Mid = (Left + Right) / 2;
				if(Before(Center(Mid)))
					Left = Mid + 1;
				else
					Right = Mid;
			}
			return Left;
		};
		for(int Axis = 0; Axis < 2 && Range.m_First < Range.m_End; ++Axis)
		{
			const float Min = Screen.m_TopLeft[Axis];
			const float Max = Screen.m_BottomRight[Axis];
			if(m_Direction[Axis] >= 0.f)
			{
				Range.m_First = LowerBound([&](vec2 Point) { return Point[Axis] < Min; });
				Range.m_End = LowerBound([&](vec2 Point) { return Point[Axis] <= Max; });
			}
			else
			{
				Range.m_First = LowerBound([&](vec2 Point) { return Point[Axis] > Max; });
				Range.m_End = LowerBound([&](vec2 Point) { return Point[Axis] >= Min; });
			}
		}
		return Range;
	}

public:
	using TScratch = std::array<TLink, MAX_LINKS>;
	struct SDraw
	{
		float m_Angle;
		vec2 m_HandDirection;
		std::span<TLink> m_Links;
		std::span<const TLink> m_EffectLinks;
	};

	// 返回的范围借用到本次绘制结束。HUD 捕获可能另有投影，主体仍提供所有链节。
	SDraw Sample(vec2 Player, vec2 Head, const CScreenRect &Screen, bool Capture, TScratch &Scratch)
	{
		Prepare(Player, Head);
		const SRange Range = Visible(Screen);
		const bool Cached = m_Count <= CACHED_LINKS;
		const bool KeepAll = Capture || !(Screen.Width() > 0.f && Screen.Height() > 0.f);
		if(!Cached)
			Write(Scratch.data(), KeepAll ? SRange{0, m_Count} : Range);
		std::span<TLink> All(Cached ? m_aLinks.data() : Scratch.data(), static_cast<std::size_t>(m_Count));
		const auto Links = All.subspan(static_cast<std::size_t>(Range.m_First), static_cast<std::size_t>(Range.m_End - Range.m_First));
		return {m_Angle, m_HandDirection, KeepAll ? All : Links, Links};
	}
};

#endif
