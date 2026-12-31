#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_NAMEPLATE_LAYOUT_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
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

	void BeginLines(size_t Capacity)
	{
		m_vLines.reserve(Capacity);
		m_vLines.clear();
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

// 枚举顺序就是名牌的透明绘制顺序。按键从右往左绘制，卡钩最后绘制。
enum class ENameplatePart : size_t
{
	COUNTRY,
	PING,
	IGNORE_MARK,
	FRIEND_MARK,
	INLINE_ID,
	NAME,
	DEVELOPER_BADGE,
	TITLE,
	TITLE_SPACE,
	CLAN,
	REASON,
	SKIN,
	SEPARATE_ID,
	HOOK_SPACE,
	HOOK,
	HOOK_ID,
	COORD_X,
	COORD_Y,
	GO,
	KEY_RIGHT,
	KEY_UP,
	KEY_LEFT,
	WATER_HAMMER,
	WATER_HOOK,
	COUNT
};

class CQmNameplateSelection
{
	std::bitset<static_cast<size_t>(ENameplatePart::COUNT)> m_Bits;

public:
	void Set(ENameplatePart Part, bool Enabled) { m_Bits[static_cast<size_t>(Part)] = Enabled; }
	bool Contains(ENameplatePart Part) const { return m_Bits[static_cast<size_t>(Part)]; }
	bool operator==(const CQmNameplateSelection &) const = default;
	bool Includes(const CQmNameplateSelection &Other) const { return (m_Bits & Other.m_Bits) == Other.m_Bits; }

	void SetTitle(bool ShowName, bool ShowTitles, bool FreeMove, bool HasText, bool DeveloperBadge)
	{
		const bool Title = ShowTitles && HasText && !DeveloperBadge;
		Set(ENameplatePart::DEVELOPER_BADGE, ShowTitles && DeveloperBadge);
		Set(ENameplatePart::TITLE, Title);
		Set(ENameplatePart::TITLE_SPACE, !Title && QmReserveNameplateTitleRow(ShowName, ShowTitles, FreeMove));
	}
	void SetClientId(bool Show, bool SeparateLine)
	{
		Set(ENameplatePart::INLINE_ID, Show && !SeparateLine);
		Set(ENameplatePart::SEPARATE_ID, Show && SeparateLine);
	}
	void SetDirection(bool Show)
	{
		Set(ENameplatePart::KEY_RIGHT, Show);
		Set(ENameplatePart::KEY_UP, Show);
		Set(ENameplatePart::KEY_LEFT, Show);
	}
};

// 固定槽持有文字容器等资源，活跃表只借用其中本次参与排版的部件。
// 切换显示范围或按键后可恢复原槽，隐私遮挡和松开的方向键仍参与排版。
template<typename TPart>
class CQmNameplateParts
{
	static constexpr size_t COUNT = static_cast<size_t>(ENameplatePart::COUNT);
	std::array<std::unique_ptr<TPart>, COUNT> m_apSlots;
	std::array<TPart *, COUNT> m_apActive{};
	size_t m_Count = 0;
	CQmNameplateSelection m_Selected;
	const CQmNameplateParts *m_pSource = nullptr;
	bool m_SharedLayout = false;
	CQmNameplateLines m_Layout;
	uint64_t m_AtlasRevision = 0;

	const CQmNameplateParts &LayoutOwner() const
	{
		return m_pSource && m_SharedLayout ? *m_pSource : *this;
	}

public:
	std::span<TPart *const> Active() const
	{
		const auto &Owner = LayoutOwner();
		return {Owner.m_apActive.data(), Owner.m_Count};
	}
	const CQmNameplateLines &Layout() const { return LayoutOwner().m_Layout; }
	const CQmNameplateSelection &Selection() const { return m_Selected; }

	template<typename TAction>
	void ForEachAllocated(TAction &&Action)
	{
		for(const auto &pPart : m_apSlots)
			if(pPart)
				Action(*pPart);
	}

	template<typename TCleanup>
	void Cleanup(uint64_t AtlasRevision, bool Retry, TCleanup &&CleanupPart)
	{
		if(!Retry && m_AtlasRevision == AtlasRevision)
			return;
		// 即使本次已经隐藏，上次中断留下的待释放容器仍要回收。全部处理完再发布代际。
		ForEachAllocated(CleanupPart);
		m_AtlasRevision = AtlasRevision;
	}

	template<typename TCreate>
	void Select(const CQmNameplateSelection &Selected, TCreate &&Create)
	{
		if(!m_pSource && Selected == m_Selected)
			return;

		// 先完成所有可能分配的操作。失败时旧表仍完整，下次只补尚未创建的部件。
		for(size_t i = 0; i < COUNT; ++i)
		{
			const auto Part = static_cast<ENameplatePart>(i);
			if(Selected.Contains(Part) && !m_apSlots[i])
				m_apSlots[i] = Create(Part);
		}
		Bind(Selected, nullptr);
	}

	// 自由移动的完整名牌先更新。实际名牌只从同一玩家的固定槽取子集，
	// 重新排可见行，不重复创建、更新或释放文字。源槽由外层名牌持有，整个使用期地址稳定。
	bool Project(const CQmNameplateSelection &Selected, const CQmNameplateParts &Source)
	{
		if(this == &Source || Source.m_pSource || !Source.m_Selected.Includes(Selected))
			return false;
		if(Selected == Source.m_Selected)
		{
			// 实际显示全部行时直接使用同一份排版，连活跃表也无需再建。
			m_pSource = &Source;
			m_Selected = Selected;
			m_SharedLayout = true;
			return true;
		}
		if(m_SharedLayout || m_pSource != &Source || m_Selected != Selected)
			Bind(Selected, &Source);
		m_Layout.Update([&](size_t Index) { return m_apActive[Index]->LayoutSize(); });
		return true;
	}
	bool Projected() const { return m_pSource != nullptr; }

	template<typename TMeasure>
	void Update(TMeasure &&Measure)
	{
		m_Layout.Update([&](size_t Index) { return Measure(*m_apActive[Index]); });
	}

private:
	void Bind(const CQmNameplateSelection &Selected, const CQmNameplateParts *pSource)
	{
		const auto &apSlots = pSource ? pSource->m_apSlots : m_apSlots;
		m_Layout.BeginLines(kNameplateCoreRowCount + 3);
		m_Count = 0;
		size_t Next = 0;
		const auto Line = [&](ENameplateCoreRow Row, ENameplatePart Last) {
			const size_t Start = m_Count;
			for(; Next <= static_cast<size_t>(Last); ++Next)
				if(Selected.Contains(static_cast<ENameplatePart>(Next)))
					m_apActive[m_Count++] = apSlots[Next].get();
			if(Start != m_Count)
				m_Layout.AddLine(Row, m_Count);
		};
		Line(ENameplateCoreRow::NAME, ENameplatePart::NAME);
		Line(ENameplateCoreRow::TITLE, ENameplatePart::TITLE_SPACE);
		Line(ENameplateCoreRow::CLAN, ENameplatePart::CLAN);
		Line(ENameplateCoreRow::CLAN, ENameplatePart::REASON);
		Line(ENameplateCoreRow::CLAN, ENameplatePart::SKIN);
		Line(ENameplateCoreRow::CLAN, ENameplatePart::SEPARATE_ID);
		Line(ENameplateCoreRow::HOOK, ENameplatePart::HOOK_ID);
		Line(ENameplateCoreRow::COORDS, ENameplatePart::GO);
		Line(ENameplateCoreRow::KEYS_RIGHT, ENameplatePart::KEY_RIGHT);
		Line(ENameplateCoreRow::KEYS_UP, ENameplatePart::KEY_UP);
		Line(ENameplateCoreRow::KEYS_LEFT, ENameplatePart::KEY_LEFT);
		Line(ENameplateCoreRow::WATER_HAMMER, ENameplatePart::WATER_HAMMER);
		Line(ENameplateCoreRow::WATER_HOOK, ENameplatePart::WATER_HOOK);
		m_Selected = Selected;
		m_pSource = pSource;
		m_SharedLayout = false;
	}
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
