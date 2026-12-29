#include <game/client/QmUi/QmEntryListEditor.h>

#include <gtest/gtest.h>

namespace
{
	qm_entry_list_editor::SMetrics TestMetrics()
	{
		qm_entry_list_editor::SMetrics Metrics;
		Metrics.m_UiScale = 1.0f;
		Metrics.m_HeaderHeight = 24.0f;
		Metrics.m_RowHeight = 40.0f;
		Metrics.m_BodySize = 15.0f;
		Metrics.m_SmallSize = 12.0f;
		Metrics.m_HeaderGap = 6.0f;
		return Metrics;
	}
} // namespace

TEST(QmEntryListEditor, EmptyListStillReservesOneRow)
{
	const auto Metrics = TestMetrics();
	const qm_entry_list_editor::SOptions Options;
	EXPECT_FLOAT_EQ(qm_entry_list_editor::ResolveHeight(Metrics, 0, Options), qm_entry_list_editor::ResolveHeight(Metrics, 1, Options));
}

TEST(QmEntryListEditor, HeightGrowsUntilVisibleRowCap)
{
	const auto Metrics = TestMetrics();
	qm_entry_list_editor::SOptions Options;
	Options.m_MaxVisibleRows = 4;
	const float OneRow = qm_entry_list_editor::ResolveHeight(Metrics, 1, Options);
	const float TwoRows = qm_entry_list_editor::ResolveHeight(Metrics, 2, Options);
	const float FourRows = qm_entry_list_editor::ResolveHeight(Metrics, 4, Options);
	EXPECT_LT(OneRow, TwoRows);
	EXPECT_FLOAT_EQ(FourRows, qm_entry_list_editor::ResolveHeight(Metrics, 20, Options));
}

TEST(QmEntryListEditor, LayoutKeepsHeaderGapAndNonNegativeList)
{
	const auto Metrics = TestMetrics();
	const qm_entry_list_editor::SOptions Options;
	const CUIRect Rect{100.0f, 50.0f, 240.0f, 120.0f};
	const auto Layout = qm_entry_list_editor::ResolveLayout(Rect, Metrics, 2, Options);
	EXPECT_FLOAT_EQ(Layout.m_Header.x, Rect.x);
	EXPECT_FLOAT_EQ(Layout.m_Header.w, Rect.w);
	EXPECT_FLOAT_EQ(Layout.m_Header.h, Metrics.m_HeaderHeight);
	EXPECT_FLOAT_EQ(Layout.m_List.y, Rect.y + Metrics.m_HeaderHeight + Metrics.m_HeaderGap);
	EXPECT_FLOAT_EQ(Layout.m_List.h, Rect.h - Metrics.m_HeaderHeight - Metrics.m_HeaderGap);
	EXPECT_EQ(Layout.m_VisibleRows, 2);

	const CUIRect Tiny{0.0f, 0.0f, 80.0f, 10.0f};
	const auto TinyLayout = qm_entry_list_editor::ResolveLayout(Tiny, Metrics, 2, Options);
	EXPECT_GE(TinyLayout.m_List.h, 0.0f);
}

TEST(QmEntryListEditor, SingleLineRowTextIsVerticallyCentered)
{
	const auto Metrics = TestMetrics();
	const CUIRect Content{0.0f, 0.0f, 200.0f, 40.0f};
	CUIRect Title, Subtitle;
	qm_entry_list_editor::ResolveRowTextRects(Content, Metrics, false, &Title, &Subtitle);
	const float Center = Title.y + Title.h * 0.5f;
	EXPECT_NEAR(Center, Content.y + Content.h * 0.5f, 0.01f);
	EXPECT_FLOAT_EQ(Subtitle.h, 0.0f);

	qm_entry_list_editor::ResolveRowTextRects(Content, Metrics, true, &Title, &Subtitle);
	EXPECT_GT(Subtitle.h, 0.0f);
	EXPECT_NEAR(Title.y, Content.y + (Content.h - Title.h - Subtitle.h) * 0.5f, 0.01f);
	EXPECT_FLOAT_EQ(Subtitle.y, Title.y + Title.h);
}

TEST(QmEntryListEditor, VisibleRowsClampToMaximum)
{
	const auto Metrics = TestMetrics();
	qm_entry_list_editor::SOptions Options;
	Options.m_MaxVisibleRows = 3;
	const CUIRect Rect{0.0f, 0.0f, 200.0f, 200.0f};
	EXPECT_EQ(qm_entry_list_editor::ResolveLayout(Rect, Metrics, 0, Options).m_VisibleRows, 1);
	EXPECT_EQ(qm_entry_list_editor::ResolveLayout(Rect, Metrics, 2, Options).m_VisibleRows, 2);
	EXPECT_EQ(qm_entry_list_editor::ResolveLayout(Rect, Metrics, 9, Options).m_VisibleRows, 3);
}
