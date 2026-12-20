#include <base/str.h>

#include <test/support/qm_real_ui_fixture.h>

class QmTextLayoutBounds : public qm_ui_test::CRealUiFixture
{
};

TEST_F(QmTextLayoutBounds, ByteLimitKeepsTheFollowingUtf8BytesOutOfLayout)
{
	auto *pText = m_Ui.TextRender();
	const char aText[] = "Aö tail";
	const char aPrefix[] = {'A', aText[1], '\0'};
	for(const float LineWidth : {-1.0f, 100.0f})
	{
		SCOPED_TRACE(LineWidth);
		CTextCursor Prefix;
		Prefix.m_Flags = 0;
		Prefix.m_FontSize = 16.0f;
		Prefix.m_LineWidth = LineWidth;
		CTextCursor Bounded = Prefix;

		pText->TextEx(&Prefix, aPrefix);
		pText->TextEx(&Bounded, aText, sizeof(aPrefix) - 1);

		EXPECT_EQ(Bounded.m_CharCount, Prefix.m_CharCount);
		EXPECT_EQ(Bounded.m_GlyphCount, Prefix.m_GlyphCount);
		EXPECT_FLOAT_EQ(Bounded.m_LongestLineWidth, Prefix.m_LongestLineWidth);
	}
}

TEST_F(QmTextLayoutBounds, SelectingFullwidthOpeningParenthesisStopsBeforeClosingGlyph)
{
	auto *pText = m_Ui.TextRender();
	CTextCursor Cursor;
	Cursor.m_FontSize = 40.0f;
	Cursor.m_LineWidth = 300.0f;
	Cursor.m_Flags = 0;
	Cursor.m_CalculateVisualBoundingBox = true;
	CTextCursor Closing = Cursor;
	pText->TextEx(&Closing, "）");
	ASSERT_TRUE(Closing.m_HasVisualBoundingBox);

	Cursor.m_UseByteOffsets = true;
	Cursor.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
	Cursor.m_RenderSelection = false;
	Cursor.m_SelectionStart = 0;
	Cursor.m_SelectionEnd = str_length("（");
	pText->TextEx(&Cursor, "（）");
	ASSERT_TRUE(Cursor.m_HasVisualBoundingBox);
	ASSERT_EQ(Cursor.m_vSelectionQuads.size(), 1u);
	const auto &Selection = Cursor.m_vSelectionQuads.front();
	EXPECT_GT(Selection.m_Width, 0.0f);
	const float ClosingLeft = Cursor.m_VisualRight - (Closing.m_VisualRight - Closing.m_VisualLeft);
	EXPECT_LE(Selection.m_X + Selection.m_Width, ClosingLeft + 0.001f);
}

TEST_F(QmTextLayoutBounds, BoundedPrefixStillWrapsBetweenWords)
{
	auto *pText = m_Ui.TextRender();
	constexpr float FontSize = 16.0f;
	const float WordWidth = pText->TextWidth(FontSize, "word ", -1, 200.0f, TEXTFLAG_STOP_AT_END);
	const float BothWidth = pText->TextWidth(FontSize, "word word", -1, 200.0f, TEXTFLAG_STOP_AT_END);
	ASSERT_GT(BothWidth, WordWidth);
	const float LineWidth = (WordWidth + BothWidth) * 0.5f;

	const char aPrefix[] = "word word";
	const auto Expected = pText->TextBoundingBox(FontSize, aPrefix, -1, LineWidth);
	const auto Bounded = pText->TextBoundingBox(FontSize, "word word tail", sizeof(aPrefix) - 1, LineWidth);

	ASSERT_EQ(Expected.m_LineCount, 2);
	EXPECT_EQ(Bounded.m_LineCount, Expected.m_LineCount);
	EXPECT_FLOAT_EQ(Bounded.m_W, Expected.m_W);
}
