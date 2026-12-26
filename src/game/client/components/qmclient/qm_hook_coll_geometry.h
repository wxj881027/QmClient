#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_GEOMETRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_GEOMETRY_H

#include <base/color.h>
#include <engine/graphics.h>

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

// 只裁剪已确定的钩链精灵，保留钩头起算的原始编号与 1024 节上限。
struct SQmHookChain
{
	static constexpr int MAX_LINKS = 1024;
	static constexpr int SPACING = 24;

	vec2 m_Head;
	vec2 m_Direction;
	float m_Length;
	float m_Angle;

	int WriteVisible(CScreenRect Screen, std::span<IGraphics::SRenderSpriteInfo> Output) const
	{
		if(!(m_Length > SPACING) || Output.empty())
			return 0;
		// 严格小于钩长，整倍数时角色中心不能多出一节。
		int First = 1;
		int End = MAX_LINKS + 1;
		if(m_Length <= MAX_LINKS * SPACING)
		{
			const int Whole = (int)m_Length / SPACING;
			End = Whole + (Whole * SPACING < m_Length ? 1 : 0);
		}

		// 24×16 的链节旋转后半对角线不足 15。用实际精灵坐标二分，避免极短轴的除法误差。
		Screen.Expand(16.0f);
		auto Clip = [&](float Origin, float Step, float Min, float Max) {
			if(First == End)
				return;
			if(Step < 0.0f)
			{
				Origin = -Origin;
				Step = -Step;
				std::swap(Min, Max);
				Min = -Min;
				Max = -Max;
			}
			const auto At = [&](int Link) { return Origin + Step * (float)(Link * SPACING); };
			const auto Boundary = [&](auto Before) {
				int Left = First, Right = End;
				while(Left < Right)
				{
					const int Middle = (Left + Right) / 2;
					if(Before(At(Middle)))
						Left = Middle + 1;
					else
						Right = Middle;
				}
				return Left;
			};
			if(At(First) < Min)
				First = Boundary([&](float Value) { return Value < Min; });
			if(First < End && At(End - 1) > Max)
				End = Boundary([&](float Value) { return Value <= Max; });
		};
		Clip(m_Head.x, m_Direction.x, Screen.m_TopLeft.x, Screen.m_BottomRight.x);
		Clip(m_Head.y, m_Direction.y, Screen.m_TopLeft.y, Screen.m_BottomRight.y);
		const int Count = (int)std::min<size_t>(End - First, Output.size());
		for(int i = 0; i < Count; ++i)
			Output[i] = {m_Head + m_Direction * (float)((First + i) * SPACING), 1.0f, m_Angle};
		return Count;
	}
};

constexpr ColorRGBA QmInvertHookCollColor(const ColorRGBA &Color)
{
	// 钩线反色只改变 RGB，保留后续叠乘全局透明度所需的 alpha。
	return color_invert(Color).WithAlpha(Color.a);
}

// 每条提示线独占可见结果；跨玩家和视口只复用容量。
struct SQmHookCollLineScratch
{
	std::vector<IGraphics::CLineItem> m_vLineSegments;
	std::vector<IGraphics::CFreeformItem> m_vLineQuadSegments;
	std::optional<IGraphics::CLineItem> m_TipLine;
	std::optional<IGraphics::CFreeformItem> m_TipQuad;

	void Reset() noexcept
	{
		m_vLineSegments.clear();
		m_vLineQuadSegments.clear();
		m_TipLine.reset();
		m_TipQuad.reset();
	}

	template<typename F>
	[[nodiscard]] bool TryPrepare(F &&Prepare) noexcept
	{
		Reset();
		try
		{
			if(Prepare())
				return true;
		}
		catch(...)
		{
			// 可选提示线准备失败时不发布前缀，后续帧可重新准备。
		}
		Reset();
		return false;
	}

	static IGraphics::CFreeformItem MakeQuad(const IGraphics::CLineItem &LineSegment, const vec2 &PerpToAngle, float LineWidth)
	{
		const vec2 DrawInitPos(LineSegment.m_X0, LineSegment.m_Y0);
		const vec2 DrawFinishPos(LineSegment.m_X1, LineSegment.m_Y1);
		const vec2 Pos0 = DrawFinishPos + PerpToAngle * -LineWidth;
		const vec2 Pos1 = DrawFinishPos + PerpToAngle * LineWidth;
		const vec2 Pos2 = DrawInitPos + PerpToAngle * -LineWidth;
		const vec2 Pos3 = DrawInitPos + PerpToAngle * LineWidth;
		return {Pos0.x, Pos0.y, Pos1.x, Pos1.y, Pos2.x, Pos2.y, Pos3.x, Pos3.y};
	}

	void AppendQuad(const IGraphics::CLineItem &LineSegment, const vec2 &PerpToAngle, float LineWidth)
	{
		m_vLineQuadSegments.push_back(MakeQuad(LineSegment, PerpToAngle, LineWidth));
	}

	void PrepareQuads(const vec2 &PerpToAngle, float LineWidth, bool IncludeTip)
	{
		m_vLineQuadSegments.clear();
		m_TipQuad.reset();
		m_vLineQuadSegments.reserve(m_vLineSegments.size());
		for(const auto &Line : m_vLineSegments)
			AppendQuad(Line, PerpToAngle, LineWidth);
		if(IncludeTip && m_TipLine)
			m_TipQuad = MakeQuad(*m_TipLine, PerpToAngle, LineWidth);
		m_vLineSegments.clear();
	}
};

#endif
