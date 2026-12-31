#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_GEOMETRY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_GEOMETRY_H

#include <base/color.h>
#include <engine/graphics.h>
#include <engine/shared/protocol.h>

#include <array>
#include <bit>
#include <bitset>
#include <cstdint>
#include <optional>
#include <vector>

constexpr ColorRGBA QmInvertHookCollColor(const ColorRGBA &Color)
{
	// 钩线反色只改变 RGB，保留后续叠乘全局透明度所需的 alpha。
	return color_invert(Color).WithAlpha(Color.a);
}

// 每次绘制只暂存本条提示线的结果，粗线展开后释放逻辑线段。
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

// 视口间只共享完整的世界坐标轨迹。线宽、颜色、按下状态与裁剪仍由各视口决定。
// 所有角色的线段连续存放，记录偏移而非指针，扩容不会使已发布的轨迹失效。
class CQmHookCollTraces
{
public:
	enum class EHit
	{
		NONE,
		HOOKABLE,
		PLAYER,
		UNCERTAIN,
	};

	struct SInput
	{
		uint64_t m_TeamRevision;
		vec2 m_Position;
		vec2 m_Direction;
		float m_Length;
		float m_FireSpeed;
		int m_MaxTicks;
		bool m_OldTeleport;
		bool operator==(const SInput &Other) const
		{
			const auto Same = [](float A, float B) { return std::bit_cast<uint32_t>(A) == std::bit_cast<uint32_t>(B); };
			return m_TeamRevision == Other.m_TeamRevision && m_OldTeleport == Other.m_OldTeleport &&
			       m_MaxTicks == Other.m_MaxTicks && Same(m_Length, Other.m_Length) && Same(m_FireSpeed, Other.m_FireSpeed) &&
			       Same(m_Position.x, Other.m_Position.x) && Same(m_Position.y, Other.m_Position.y) &&
			       Same(m_Direction.x, Other.m_Direction.x) && Same(m_Direction.y, Other.m_Direction.y);
		}
	};

private:
	struct SRecord
	{
		SInput m_Input{};
		size_t m_First = 0;
		size_t m_Count = 0;
		std::optional<IGraphics::CLineItem> m_Tip;
		EHit m_Hit = EHit::NONE;
	};
	std::array<SRecord, MAX_CLIENTS> m_aRecords;
	std::bitset<MAX_CLIENTS> m_Ready;
	uint64_t m_Frame = 0;
	std::vector<IGraphics::CLineItem> m_vSegments;

public:
	void Reset()
	{
		m_Frame = 0;
		m_Ready.reset();
		m_vSegments.clear();
	}

	// 由调用方的 TryPrepare 负责清空绘制缓冲，失败的推演不发布任何部分结果。
	template<typename TTrace>
	bool Resolve(uint64_t Frame, int ClientId, const SInput &Input, SQmHookCollLineScratch &Scratch, EHit &Hit, TTrace &&Trace)
	{
		Hit = EHit::NONE;
		if(m_Frame != Frame)
		{
			Reset();
			m_Frame = Frame;
		}
		if(!Frame || ClientId < 0 || ClientId >= MAX_CLIENTS)
			return Trace();
		auto &Record = m_aRecords[ClientId];
		if(m_Ready[ClientId] && Record.m_Input == Input)
		{
			const auto First = m_vSegments.begin() + Record.m_First;
			Scratch.m_vLineSegments.assign(First, First + Record.m_Count);
			Scratch.m_TipLine = Record.m_Tip;
			Hit = Record.m_Hit;
			return true;
		}
		m_Ready.reset(ClientId);
		if(!Trace())
			return false;
		const size_t First = m_vSegments.size();
		try
		{
			m_vSegments.insert(m_vSegments.end(), Scratch.m_vLineSegments.begin(), Scratch.m_vLineSegments.end());
		}
		catch(...)
		{
			// 共享存储分配失败，当前视口仍然能绘制已完成的模拟，下一视口重新推演。
			return true;
		}
		Record = {Input, First, Scratch.m_vLineSegments.size(), Scratch.m_TipLine, Hit};
		m_Ready.set(ClientId);
		return true;
	}
};

#endif
