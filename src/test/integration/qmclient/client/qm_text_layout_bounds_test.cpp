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

class QmTextGlyphRuns : public qm_ui_test::CRealUiFixture
{
protected:
	bool NeedsFreshTextRender() const override { return true; }
};

TEST_F(QmTextGlyphRuns, ChangingColumnWidthPreservesUtf8AndEllipsisPlacement)
{
	auto &Text = *m_Ui.TextRender();
	m_Ui.MapScreen();
	Text.SetCustomFace("DejaVu Sans");
	Text.SetRenderFlags(TEXT_RENDER_FLAG_KERNING);
	Graphics().m_TextBuffering = false;
	Graphics().m_RecordLegacyText = true;
	const char *pLabel = "ÄVation WWW öäTail";
	constexpr float Size = 17.0f;
	const auto Draw = [&](float Width, int Flags, bool WithCursor) {
		CTextCursor Cursor;
		Cursor.SetPosition({3.125f, 12.875f});
		Cursor.m_FontSize = Size;
		Cursor.m_Flags |= Flags;
		Cursor.m_LineWidth = Width;
		Cursor.m_CalculateVisualBoundingBox = true;
		if(WithCursor)
		{
			// 编辑路径逐字处理命中位置，不使用单行字形缓存。
			Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
			Cursor.m_CursorCharacter = 0;
			Cursor.m_RenderCursor = false;
		}
		Text.TextEx(&Cursor, pLabel);
		return Cursor;
	};
	const int Stop = TEXTFLAG_STOP_AT_END;
	const int Ellipsis = Stop | TEXTFLAG_ELLIPSIS_AT_END;
	const auto Narrow = Draw(52, Stop, false);
	ASSERT_TRUE(Narrow.m_Truncated);
	ASSERT_GT(Narrow.m_GlyphCount, 0);
	const auto Wide = Draw(800, Stop, false);
	ASSERT_FALSE(Wide.m_Truncated);
	ASSERT_EQ(Wide.m_CharCount, str_length(pLabel));
	ASSERT_FALSE(Graphics().m_vLegacyDraws.empty());
	for(const auto Width : {85.f, 25.f, 150.f, 800.f, 52.f})
	{
		for(int Flags : {Ellipsis, Stop})
		{
			SCOPED_TRACE(Width);
			SCOPED_TRACE(Flags);
			Graphics().m_vLegacyDraws.clear();
			const auto Actual = Draw(Width, Flags, false);
			const auto vDraws = Graphics().m_vLegacyDraws;
			Graphics().m_vLegacyDraws.clear();
			const auto Reference = Draw(Width, Flags, true);
			ASSERT_EQ(vDraws.size(), Graphics().m_vLegacyDraws.size());
			for(size_t i = 0; i < vDraws.size(); ++i)
				EXPECT_EQ(vDraws[i].m_Item, Graphics().m_vLegacyDraws[i].m_Item);
			EXPECT_EQ(Actual.m_Truncated, Reference.m_Truncated);
			EXPECT_EQ(Actual.m_GlyphCount, Reference.m_GlyphCount);
			EXPECT_EQ(Actual.m_CharCount, Reference.m_CharCount);
			EXPECT_EQ(Actual.m_X, Reference.m_X);
			EXPECT_EQ(Actual.m_Y, Reference.m_Y);
			EXPECT_EQ(Actual.m_MaxCharacterHeight, Reference.m_MaxCharacterHeight);
			EXPECT_EQ(Actual.m_VisualRight, Reference.m_VisualRight);
		}
	}
	Text.SetRenderFlags(0);
}

TEST_F(QmTextGlyphRuns, MetricsOnlyMatchesCursorLayoutAcrossHardAndSoftLineBreaks)
{
	auto &Text = *m_Ui.TextRender();
	m_Ui.MapScreen();
	const char *pLabel = "Part 1\n换行 abcd 你好 abcdefg hijk\nEnd";
	Text.Text(0, 0, 14, pLabel);
	CTextCursor Input;
	Input.m_FontSize = 14;
	Input.m_LineWidth = 80;
	Input.m_LineSpacing = 3.25f;
	Input.SetPosition({4.25f, 10.125f});
	Input.m_Flags = 0;
	auto Reference = Input;
	Reference.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
	Reference.m_CursorCharacter = 1;
	Text.TextEx(&Reference, pLabel);
	ASSERT_GT(Reference.m_LineCount, 3);
	for(int Repeat = 0; Repeat < 2; ++Repeat)
	{
		auto Measured = Input;
		Text.TextEx(&Measured, pLabel);
		EXPECT_EQ(Measured.m_LineCount, Reference.m_LineCount);
		EXPECT_EQ(Measured.m_MaxCharacterHeight, Reference.m_MaxCharacterHeight);
		EXPECT_EQ(Measured.m_LongestLineWidth, Reference.m_LongestLineWidth);
		EXPECT_EQ(Measured.m_X, Reference.m_X);
		EXPECT_EQ(Measured.m_Y, Reference.m_Y);
		EXPECT_EQ(Measured.m_GlyphCount, Reference.m_GlyphCount);
		EXPECT_EQ(Measured.m_CharCount, Reference.m_CharCount);
	}
}
