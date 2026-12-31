#ifndef ENGINE_CLIENT_QM_GLYPH_MESH_H
#define ENGINE_CLIENT_QM_GLYPH_MESH_H

#include "qm_glyph_geometry.h"

#include <engine/graphics.h>

#include <array>
#include <cstddef>
#include <utility>
#include <vector>

// 由轮廓工作线程生成紧凑的局部网格。提交后的读回和图集写入只保留度量。
struct SQmGlyphMesh : SQmGlyphMetrics
{
	static constexpr size_t MAX_TRIANGLES = 2048;
	std::vector<IGraphics::TSolidTriangle> m_vTriangles;

	bool Compile(const SQmGlyphGeometry &Geometry)
	{
		static_cast<SQmGlyphMetrics &>(*this) = static_cast<const SQmGlyphMetrics &>(Geometry);
		m_vTriangles.clear();
		size_t Count = 0;
		for(const auto &Contour : Geometry.m_vContours)
		{
			if(Contour.m_vTriangles.size() > MAX_TRIANGLES - Count)
				return false;
			Count += Contour.m_vTriangles.size();
		}
		m_vTriangles.reserve(Count);
		auto Append = [&](const SQmGlyphContour &Contour, GL_SColor Color) {
			for(const auto &Triangle : Contour.m_vTriangles)
			{
				auto &Vertices = m_vTriangles.emplace_back();
				for(size_t i = 0; i < Vertices.size(); ++i)
				{
					const auto &Point = Triangle.m_aPoints[i];
					Vertices[i] = {vec2(Point.m_X, Point.m_Y) * static_cast<float>(CQmGpuGlyphMasks::SCALE), Color};
				}
			}
		};
		if(m_FillRule == EQmGlyphFillRule::NON_ZERO)
		{
			// 红绿两通道分别累加正负方向，每次加 16/255。
			for(const auto &Contour : Geometry.m_vContours)
				if(Contour.m_WindingSign > 0)
					Append(Contour, {16, 0, 0, 255});
			for(const auto &Contour : Geometry.m_vContours)
				if(Contour.m_WindingSign < 0)
					Append(Contour, {0, 16, 0, 255});
		}
		else
		{
			// 轮廓按嵌套深度排好序，保持父轮廓先于孔洞写入。
			for(const auto &Contour : Geometry.m_vContours)
				Append(Contour, Contour.m_Depth % 2 == 0 ? GL_SColor(0, 0, 0, 255) : GL_SColor(255, 255, 255, 255));
		}
		return true;
	}
};

// 一次入队即确定高度顺序。同高项先进先出，暂时放不下的字形留在原处。
// 槽号从 1 开始，空闲槽在下次入队时复用，容量只随同时在途的字形数增长。
template<typename T>
class CQmGlyphReadyQueue
{
	struct SSlot
	{
		T m_Value;
		size_t m_Next = 0;
	};
	struct SRow
	{
		size_t m_First = 0;
		size_t m_Last = 0;
	};
	std::vector<SSlot> m_vSlots;
	std::array<SRow, CQmGpuGlyphMasks::DIM + 1> m_aRows{};
	size_t m_Free = 0;
	size_t m_Count = 0;
	int m_Highest = 0;

public:
	enum class EAction
	{
		TAKE,
		SKIP,
		STOP
	};
	size_t size() const { return m_Count; }
	bool empty() const { return !m_Count; }
	void clear()
	{
		m_vSlots.clear();
		m_aRows.fill({});
		m_Free = m_Count = 0;
		m_Highest = 0;
	}

	void Push(int Height, T Value)
	{
		const int Row = std::clamp(Height, 0, static_cast<int>(CQmGpuGlyphMasks::DIM));
		size_t Slot = m_Free;
		if(Slot)
		{
			auto &Entry = m_vSlots[Slot - 1];
			Entry.m_Value = std::move(Value);
			m_Free = std::exchange(Entry.m_Next, 0);
		}
		else
		{
			m_vSlots.push_back({std::move(Value)});
			Slot = m_vSlots.size();
		}
		auto &Bucket = m_aRows[Row];
		if(Bucket.m_Last)
			m_vSlots[Bucket.m_Last - 1].m_Next = Slot;
		else
			Bucket.m_First = Slot;
		Bucket.m_Last = Slot;
		m_Highest = std::max(m_Highest, Row);
		++m_Count;
	}

	template<typename F>
	void Consume(F &&Process)
	{
		for(int Row = m_Highest; Row >= 0 && m_Count; --Row)
		{
			auto &Bucket = m_aRows[Row];
			size_t Previous = 0;
			auto *pLink = &Bucket.m_First;
			while(*pLink)
			{
				const size_t Index = *pLink;
				auto &Entry = m_vSlots[Index - 1];
				const auto Action = Process(Entry.m_Value);
				if(Action == EAction::STOP)
					return;
				if(Action == EAction::SKIP)
				{
					Previous = Index;
					pLink = &Entry.m_Next;
					continue;
				}
				if(Bucket.m_Last == Index)
					Bucket.m_Last = Previous;
				*pLink = Entry.m_Next;
				Entry.m_Value = {};
				Entry.m_Next = m_Free;
				m_Free = Index;
				--m_Count;
			}
			if(Row == m_Highest && !Bucket.m_First && Row > 0)
				--m_Highest;
		}
		if(!m_Count)
			m_Highest = 0;
	}
};

#endif
