#ifndef GAME_EDITOR_TILE_STAMP_H
#define GAME_EDITOR_TILE_STAMP_H

#include <algorithm>
#include <cstdint>
#include <vector>

// 离散图形只保存相对中心的行段。面板、画布预览和落笔共用同一份几何。
class CEditorTileStamp
{
public:
	enum class EShape
	{
		CIRCLE,
		RECT,
		ELLIPSE,
		TRIANGLE,
		NGON,
	};

	static constexpr int MAX_RADIUS = 63;
	static constexpr int MAX_SIZE = MAX_RADIUS * 2 + 1;
	static constexpr int MAX_THICKNESS = 16;
	static constexpr int MAX_SIDES = 16;

	struct SSettings
	{
		EShape m_Shape = EShape::CIRCLE;
		int m_Radius = 6;
		int m_Width = 13;
		int m_Height = 9;
		int m_Sides = 6;
		bool m_Outline = true;
		int m_Thickness = 1;

		bool operator==(const SSettings &Other) const;
	};

	struct SSpan
	{
		int m_Y;
		int m_First;
		int m_Last;
	};

	void Update(SSettings Settings);
	int Width() const { return m_Width; }
	int Height() const { return m_Height; }
	int NumTiles() const { return m_NumTiles; }
	const std::vector<SSpan> &Spans() const { return m_vSpans; }

	// 偶数尺寸以偏右下的中心格对齐鼠标。先裁剪后转换，贴边时不会溢出或越界。
	template<typename F>
	void ForEachSpan(int CenterX, int CenterY, int LayerWidth, int LayerHeight, F &&Visit) const
	{
		for(const SSpan &Span : m_vSpans)
		{
			const int64_t Y = static_cast<int64_t>(CenterY) + Span.m_Y;
			if(Y < 0 || Y >= LayerHeight)
				continue;
			const int64_t First = std::max<int64_t>(0, static_cast<int64_t>(CenterX) + Span.m_First);
			const int64_t Last = std::min<int64_t>(static_cast<int64_t>(LayerWidth) - 1, static_cast<int64_t>(CenterX) + Span.m_Last);
			if(First <= Last)
				Visit(static_cast<int>(Y), static_cast<int>(First), static_cast<int>(Last));
		}
	}

private:
	SSettings m_LastSettings;
	int m_Width = 0;
	int m_Height = 0;
	int m_NumTiles = 0;
	std::vector<SSpan> m_vSpans;
};

#endif
