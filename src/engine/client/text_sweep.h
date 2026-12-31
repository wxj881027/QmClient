#ifndef ENGINE_CLIENT_TEXT_SWEEP_H
#define ENGINE_CLIENT_TEXT_SWEEP_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <vector>

struct STextSweepLineRange
{
	size_t m_Begin = 0;
	size_t m_End = 0;
};

struct STextSweepBand
{
	float m_Center;
	float m_HalfWidth;
	float m_Slant;

	float Project(vec2 Position) const { return Position.x + Position.y * m_Slant; }
};

inline float TextSweepCenter(float MinProjection, float MaxProjection, float HalfWidth, float Progress)
{
	return MinProjection - HalfWidth + (MaxProjection - MinProjection + 2.0f * HalfWidth) * Progress;
}

struct STextSweepBounds
{
	float m_Min = std::numeric_limits<float>::max();
	float m_Max = std::numeric_limits<float>::lowest();

	void Include(float Projection)
	{
		m_Min = std::min(m_Min, Projection);
		m_Max = std::max(m_Max, Projection);
	}
};

class CTextSweepLayout
{
	std::vector<size_t> m_vLineStarts;
	int m_LastLayoutLine = -1;
	size_t m_QuadCount = 0;

	// 只给实际播放扫光的长行分配一份索引。即使不断追加聊天内容，每个容器也只保留当前行。
	static constexpr size_t MAX_BLOCKS = 64;
	struct SProjectionIndex
	{
		int m_Line = -1;
		float m_Slant = 0.f;
		std::array<STextSweepBounds, MAX_BLOCKS> m_aBlocks;
	};
	std::unique_ptr<SProjectionIndex> m_pProjection;

public:
	void Clear()
	{
		m_pProjection.reset();
		m_vLineStarts.clear();
		m_LastLayoutLine = -1;
		m_QuadCount = 0;
	}

	void AddQuad(int LayoutLine, size_t QuadIndex)
	{
		// 使用排版行号，字体高度、字形偏移和消息前缀都不会影响分行。
		if(m_vLineStarts.empty() || LayoutLine != m_LastLayoutLine)
			m_vLineStarts.push_back(QuadIndex);
		m_LastLayoutLine = LayoutLine;
		m_QuadCount = QuadIndex + 1;
		if(m_pProjection)
			m_pProjection->m_Line = -1;
	}

	int LineCount() const { return static_cast<int>(m_vLineStarts.size()); }

	STextSweepLineRange Line(int Index) const
	{
		if(Index < 0 || Index >= LineCount())
			return {};
		const size_t End = Index + 1 < LineCount() ? m_vLineStarts[Index + 1] : m_QuadCount;
		return {m_vLineStarts[Index], End};
	}

	// 固定中心用于按字播放的歌词，其余动画按整行的投影范围推进。屏幕位置和时间不影响索引。
	template<typename TProject>
	STextSweepLineRange Visible(int Index, STextSweepBand &Band, std::optional<float> Progress, TProject &&Project)
	{
		const auto Range = Line(Index);
		const size_t Length = Range.m_End - Range.m_Begin;
		if(!Length)
			return {};
		if(Length >= 16 && !m_pProjection)
			m_pProjection.reset(new(std::nothrow) SProjectionIndex);
		if(Length < 16 || !m_pProjection)
		{
			if(Progress)
			{
				STextSweepBounds Bounds;
				for(size_t i = Range.m_Begin; i < Range.m_End; ++i)
					Project(i, Bounds);
				Band.m_Center = TextSweepCenter(Bounds.m_Min, Bounds.m_Max, Band.m_HalfWidth, *Progress);
			}
			return Range;
		}

		auto &Cache = *m_pProjection;
		const size_t Stride = 1 + (Length - 1) / MAX_BLOCKS;
		const size_t Count = 1 + (Length - 1) / Stride;
		auto *pBlocks = Cache.m_aBlocks.data();
		if(Cache.m_Line != Index || Cache.m_Slant != Band.m_Slant)
		{
			Cache.m_Line = -1;
			std::fill_n(pBlocks, Count, STextSweepBounds{});
			for(size_t i = 0; i < Length; ++i)
				Project(Range.m_Begin + i, pBlocks[i / Stride]);
			// 顺序取最大值、逆序取最小值，使两个边界都单调。斜体、字符偏移和重叠不会导致漏字。
			for(size_t i = 1; i < Count; ++i)
				pBlocks[i].m_Max = std::max(pBlocks[i].m_Max, pBlocks[i - 1].m_Max);
			for(size_t i = Count - 1; i > 0; --i)
				pBlocks[i - 1].m_Min = std::min(pBlocks[i - 1].m_Min, pBlocks[i].m_Min);
			Cache.m_Slant = Band.m_Slant;
			Cache.m_Line = Index;
		}

		if(Progress)
			Band.m_Center = TextSweepCenter(pBlocks[0].m_Min, pBlocks[Count - 1].m_Max, Band.m_HalfWidth, *Progress);
		const auto *pFirst = std::upper_bound(pBlocks, pBlocks + Count, Band.m_Center - Band.m_HalfWidth,
			[](float Left, const STextSweepBounds &Block) { return Left < Block.m_Max; });
		const auto *pLast = std::lower_bound(pBlocks, pBlocks + Count, Band.m_Center + Band.m_HalfWidth,
			[](const STextSweepBounds &Block, float Right) { return Block.m_Min < Right; });
		if(pFirst >= pLast)
			return {};
		return {Range.m_Begin + static_cast<size_t>(pFirst - pBlocks) * Stride,
			Range.m_Begin + std::min(Length, static_cast<size_t>(pLast - pBlocks) * Stride)};
	}
};

struct STextSweepVertex
{
	vec2 m_Position;
	vec2 m_TexCoord;
	float m_Alpha;
};

// 在缓存字形上裁出连续光带，插值图集坐标；不重新排版，也不改变文字尺寸。
template<typename TEmit>
void TextSweepClipQuad(const std::array<STextSweepVertex, 4> &aQuad, const STextSweepBand &Band, TEmit &&Emit, bool IndexedQuads = true)
{
	if(!std::isfinite(Band.m_Center) || !std::isfinite(Band.m_HalfWidth) || !std::isfinite(Band.m_Slant) || Band.m_HalfWidth <= 0.0f)
		return;
	float MinProjection = Band.Project(aQuad[0].m_Position);
	float MaxProjection = MinProjection;
	for(const auto &Vertex : aQuad)
	{
		const float Projection = Band.Project(Vertex.m_Position);
		MinProjection = std::min(MinProjection, Projection);
		MaxProjection = std::max(MaxProjection, Projection);
	}
	if(MaxProjection <= Band.m_Center - Band.m_HalfWidth || MinProjection >= Band.m_Center + Band.m_HalfWidth)
		return;

	const auto Clip = [&](const auto &aInput, int Count, auto &aOutput, float Edge, bool KeepGreater) {
		int OutputCount = 0;
		if(Count == 0)
			return OutputCount;
		STextSweepVertex Previous = aInput[Count - 1];
		float PreviousDistance = Band.Project(Previous.m_Position) - Edge;
		bool PreviousInside = KeepGreater ? PreviousDistance >= 0.0f : PreviousDistance <= 0.0f;
		for(int i = 0; i < Count; ++i)
		{
			const STextSweepVertex &Current = aInput[i];
			const float Distance = Band.Project(Current.m_Position) - Edge;
			const bool Inside = KeepGreater ? Distance >= 0.0f : Distance <= 0.0f;
			if(Inside != PreviousInside)
			{
				const float Amount = PreviousDistance / (PreviousDistance - Distance);
				aOutput[OutputCount++] = {
					Previous.m_Position + (Current.m_Position - Previous.m_Position) * Amount,
					Previous.m_TexCoord + (Current.m_TexCoord - Previous.m_TexCoord) * Amount,
					Previous.m_Alpha + (Current.m_Alpha - Previous.m_Alpha) * Amount};
			}
			if(Inside)
				aOutput[OutputCount++] = Current;
			Previous = Current;
			PreviousDistance = Distance;
			PreviousInside = Inside;
		}
		return OutputCount;
	};

	static constexpr std::array<float, 6> s_aStops = {-1.0f, -0.65f, -0.15f, 0.15f, 0.65f, 1.0f};
	static constexpr std::array<float, 6> s_aOpacities = {0.0f, 0.25f, 1.0f, 1.0f, 0.25f, 0.0f};
	for(size_t Segment = 0; Segment + 1 < s_aStops.size(); ++Segment)
	{
		const float Left = Band.m_Center + s_aStops[Segment] * Band.m_HalfWidth;
		const float Right = Band.m_Center + s_aStops[Segment + 1] * Band.m_HalfWidth;
		if(MaxProjection <= Left || MinProjection >= Right)
			continue;
		// 矩形经过两个平行半平面裁剪后最多有六个顶点。
		std::array<STextSweepVertex, 8> aPolygon;
		std::array<STextSweepVertex, 8> aClipped;
		std::copy(aQuad.begin(), aQuad.end(), aPolygon.begin());
		int Count = Clip(aPolygon, 4, aClipped, Left, true);
		Count = Clip(aClipped, Count, aPolygon, Right, false);
		for(int i = 0; i < Count; ++i)
		{
			const float Amount = std::clamp((Band.Project(aPolygon[i].m_Position) - Left) / (Right - Left), 0.0f, 1.0f);
			aPolygon[i].m_Alpha *= s_aOpacities[Segment] + (s_aOpacities[Segment + 1] - s_aOpacities[Segment]) * Amount;
		}
		// 索引表固定为 012、023。相邻扇形三角形可共享两个顶点，原序、对角线和插值保持不变。
		// 旧设备的自由四边形不保证对角线，仍然单独提交每个三角形。
		for(int i = 1; i + 1 < Count; i += IndexedQuads ? 2 : 1)
		{
			const int Last = IndexedQuads && i + 2 < Count ? i + 2 : i + 1;
			Emit(std::array<STextSweepVertex, 4>{aPolygon[0], aPolygon[i], aPolygon[i + 1], aPolygon[Last]});
		}
	}
}

#endif
