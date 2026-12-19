#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_LAYOUT_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <vector>

// 隐私屏蔽只停止绘制，布局继续使用当前内容的尺寸。
class CQmNameplatePartLayout
{
protected:
	vec2 m_Size = vec2(0.0f, 0.0f);
	vec2 m_Padding;
	bool m_Visible = true;
	bool m_HiddenForPrivacy = false;
	bool m_ShiftOnInvis = false;
	bool m_ReserveLineHeight = false;
	bool m_ReserveBubbleTop = false;

public:
	explicit CQmNameplatePartLayout(vec2 Padding = vec2(0.0f, 0.0f)) :
		m_Padding(Padding) {}
	vec2 Size() const { return m_Size; }
	vec2 Padding() const { return m_Padding; }
	bool Visible() const { return m_Visible && !m_HiddenForPrivacy; }
	float VisibleTop(float LineBottomY, float LineHeight) const
	{
		// 与 RenderLine 的居中位置一致；隐藏的占位只参与排版，不抬高气泡。
		return Visible() ? LineBottomY - (std::max(LineHeight, m_Padding.y + m_Size.y) + m_Size.y) * 0.5f : std::numeric_limits<float>::infinity();
	}
	float BubbleTop(float LineBottomY, float LineHeight) const
	{
		if(m_ReserveBubbleTop && m_ShiftOnInvis && !m_HiddenForPrivacy)
			return LineBottomY - (std::max(LineHeight, m_Padding.y + m_Size.y) + m_Size.y) * 0.5f;
		return VisibleTop(LineBottomY, LineHeight);
	}
	bool ShiftOnInvis() const { return m_ShiftOnInvis || (m_Visible && m_HiddenForPrivacy); }
	bool HasLayout() const { return m_Visible || m_ShiftOnInvis || m_ReserveLineHeight; }
	vec2 LayoutSize() const
	{
		if(m_Visible || m_ShiftOnInvis)
			return m_Size + m_Padding;
		if(m_ReserveLineHeight)
			return vec2(0.0f, m_Size.y + m_Padding.y);
		return vec2(0.0f, 0.0f);
	}
};

// 高度按整组名称牌的设置决定，与该玩家是否拥有头衔无关。自由移动的行偏移也沿用这个基准。
inline bool QmReserveNameplateTitleRow(bool ShowName, bool ShowTitles, bool FreeMove)
{
	return ShowName && (ShowTitles || FreeMove);
}

enum class ENameplateCoreRow
{
	NAME,
	TITLE,
	CLAN,
	HOOK,
	COORDS,
	KEYS_LEFT,
	KEYS_UP,
	KEYS_RIGHT,
	WATER_HAMMER,
	WATER_HOOK,
	NUM_ROWS
};

// NAME..COORDS 逐行堆叠；方向键三向共用一条基线并排，卡锤、卡钩贴在整组两侧。
static constexpr size_t kNameplateStackedRowCount = static_cast<size_t>(ENameplateCoreRow::COORDS) + 1;
static constexpr size_t kNameplateCoreRowCount = static_cast<size_t>(ENameplateCoreRow::NUM_ROWS);

// 部件分行在名牌初始化时确定。只保存索引，每次更新重新测量一次，
// 绘制、编辑框与聊天气泡共享这次更新的结果。
class CQmNameplateLines
{
public:
	struct SLine
	{
		ENameplateCoreRow m_Row;
		size_t m_Start;
		size_t m_End;
		vec2 m_Size{};
		float m_OffsetY = 0.0f;
	};

	void AddLine(ENameplateCoreRow Row, size_t End)
	{
		const size_t Start = m_vLines.empty() ? 0 : m_vLines.back().m_End;
		m_vLines.push_back({Row, Start, End});
	}

	template<typename TUpdatePart>
	void Update(TUpdatePart &&UpdatePart)
	{
		m_aSizes.fill(vec2(0.0f, 0.0f));
		for(auto &Line : m_vLines)
		{
			Line.m_Size = vec2(0.0f, 0.0f);
			for(size_t i = Line.m_Start; i < Line.m_End; ++i)
			{
				const vec2 PartSize = UpdatePart(i);
				Line.m_Size.x += PartSize.x;
				Line.m_Size.y = std::max(Line.m_Size.y, PartSize.y);
			}
			auto &Size = m_aSizes[static_cast<size_t>(Line.m_Row)];
			Line.m_OffsetY = -Size.y;
			Size.x = std::max(Size.x, Line.m_Size.x);
			Size.y += Line.m_Size.y;
		}
	}

	const std::vector<SLine> &Lines() const { return m_vLines; }
	const std::array<vec2, kNameplateCoreRowCount> &Sizes() const { return m_aSizes; }

private:
	std::vector<SLine> m_vLines;
	std::array<vec2, kNameplateCoreRowCount> m_aSizes{};
};

// 方向键三向各自成行、共用基线并排；卡锤、卡钩贴在整组两侧，不占用新的垂直行。
inline std::array<vec2, kNameplateCoreRowCount> QmNameplateCoreRowPositions(
	const std::array<vec2, kNameplateCoreRowCount> &aSizes,
	const std::array<vec2, kNameplateCoreRowCount> &aOffsets = {})
{
	std::array<vec2, kNameplateCoreRowCount> aPositions{};
	float Bottom = 0.0f;
	for(size_t Row = 0; Row < kNameplateStackedRowCount; ++Row)
	{
		aPositions[Row] = vec2(0.0f, Bottom);
		Bottom -= aSizes[Row].y;
	}
	const size_t KeysLeft = static_cast<size_t>(ENameplateCoreRow::KEYS_LEFT);
	const size_t KeysUp = static_cast<size_t>(ENameplateCoreRow::KEYS_UP);
	const size_t KeysRight = static_cast<size_t>(ENameplateCoreRow::KEYS_RIGHT);
	// 部件自带 5 像素横向内边距，因此按相邻宽度均分即可保持原来的并排间距。
	aPositions[KeysUp] = vec2(0.0f, Bottom);
	aPositions[KeysLeft] = vec2(-(aSizes[KeysUp].x + aSizes[KeysLeft].x) / 2.0f, Bottom);
	aPositions[KeysRight] = vec2((aSizes[KeysUp].x + aSizes[KeysRight].x) / 2.0f, Bottom);
	const float KeysHalfWidth = std::max(
		-aPositions[KeysLeft].x + aSizes[KeysLeft].x / 2.0f,
		aPositions[KeysRight].x + aSizes[KeysRight].x / 2.0f);
	for(const ENameplateCoreRow Row : {ENameplateCoreRow::WATER_HAMMER, ENameplateCoreRow::WATER_HOOK})
	{
		const size_t Index = static_cast<size_t>(Row);
		const float Side = Row == ENameplateCoreRow::WATER_HAMMER ? -1.0f : 1.0f;
		aPositions[Index] = vec2(Side * (KeysHalfWidth + aSizes[Index].x / 2.0f),
			Bottom + (aSizes[Index].y - aSizes[KeysUp].y) / 2.0f);
	}
	// 所有默认位置计算完成后才叠加各自偏移，拖动方向键不会带动两侧图标。
	for(size_t Row = 0; Row < aPositions.size(); ++Row)
		aPositions[Row] += aOffsets[Row];
	return aPositions;
}

inline std::array<float, kNameplateCoreRowCount> QmNameplateCoreRowBaselines(const std::array<float, kNameplateCoreRowCount> &aHeights)
{
	std::array<float, kNameplateCoreRowCount> aBaselines{};
	float Position = 0.0f;
	for(size_t RowIndex = 0; RowIndex < kNameplateStackedRowCount; ++RowIndex)
	{
		aBaselines[RowIndex] = Position;
		Position -= aHeights[RowIndex];
	}
	// 方向键只使用强弱钩默认大小的间距（24 + 5），不随其开关或大小变化；三向共用一条基线。
	const float KeysBaseline = aBaselines[static_cast<size_t>(ENameplateCoreRow::HOOK)] - 29.0f - aHeights[static_cast<size_t>(ENameplateCoreRow::COORDS)];
	for(const ENameplateCoreRow Row : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT, ENameplateCoreRow::WATER_HAMMER, ENameplateCoreRow::WATER_HOOK})
		aBaselines[static_cast<size_t>(Row)] = KeysBaseline;
	return aBaselines;
}

inline float QmNameplatePreviewContentSpan(std::array<float, kNameplateCoreRowCount> aHeights)
{
	// 为两项保留最大尺寸空间：强弱钩与方向键都是 38 + 5 的方块。
	// 开关和缩放只改变对应图标，不能带动预览框及另一项整体移动。
	aHeights[static_cast<size_t>(ENameplateCoreRow::HOOK)] = 43.0f;
	for(const ENameplateCoreRow Row : {ENameplateCoreRow::KEYS_LEFT, ENameplateCoreRow::KEYS_UP, ENameplateCoreRow::KEYS_RIGHT})
		aHeights[static_cast<size_t>(Row)] = 43.0f;
	const auto aBaselines = QmNameplateCoreRowBaselines(aHeights);
	float Span = 0.0f;
	for(size_t RowIndex = 0; RowIndex < aHeights.size(); ++RowIndex)
		Span = std::max(Span, -aBaselines[RowIndex] + aHeights[RowIndex]);
	return Span;
}

#endif
