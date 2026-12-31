#include <test/support/qm_real_ui_fixture.h>

#include <limits>
#include <string>

class QmTextMeasurement : public qm_ui_test::CRealUiFixture
{
};

TEST_F(QmTextMeasurement, WidthStopsAtANullBeforeTheByteLimit)
{
	const char aText[] = {'A', '\0', 'B', '\0'};
	auto *pText = m_Ui.TextRender();
	const int PrefixWidth = pText->CalculateTextWidth("A", 1, 0, 16);
	ASSERT_GT(PrefixWidth, 0);
	EXPECT_EQ(pText->CalculateTextWidth(aText, 3, 0, 16), PrefixWidth);
	EXPECT_EQ(pText->CalculateTextWidth("", 32, 0, 16), 0);
}

TEST_F(QmTextMeasurement, LongLabelsDistinguishEqualLengthEditsAndRespectUtf8ByteLimits)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	constexpr float FontSize = 18.f;
	std::string Label;
	for(int i = 0; i < 8; ++i)
		Label += "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	Label += "ääWWWW";
	const int PrefixBytes = static_cast<int>(Label.size()) - 4;
	const float Prefix = pText->TextWidth(FontSize, Label.c_str(), PrefixBytes);
	const float Wide = pText->TextWidth(FontSize, Label.c_str());
	ASSERT_GT(Wide, Prefix);
	EXPECT_EQ(pText->TextWidth(FontSize, Label.c_str()), Wide);
	Label.replace(PrefixBytes, 4, "iiii");
	const float Narrow = pText->TextWidth(FontSize, Label.c_str());
	EXPECT_GT(Narrow, Prefix);
	EXPECT_LT(Narrow, Wide);
	EXPECT_EQ(pText->TextWidth(FontSize, Label.c_str(), PrefixBytes), Prefix);
	Label[PrefixBytes] = '\0';
	EXPECT_EQ(pText->TextWidth(FontSize, Label.c_str(), static_cast<int>(Label.size())), Prefix);
}

TEST_F(QmTextMeasurement, LongEllipsisLayoutMatchesFreshMeasurementAfterRasterizingALateGlyph)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	constexpr float FontSize = 23.f;
	std::string Label;
	for(int i = 0; i < 8; ++i)
		Label += "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	const auto Measure = [&](bool Visual) {
		CTextCursor Cursor;
		Cursor.m_Flags = TEXTFLAG_ELLIPSIS_AT_END;
		Cursor.m_FontSize = FontSize;
		Cursor.m_LineWidth = 128.f;
		Cursor.m_CalculateVisualBoundingBox = Visual;
		pText->TextEx(&Cursor, Label.c_str());
		return Cursor;
	};
	const auto First = Measure(false);
	ASSERT_TRUE(First.m_Truncated);
	EXPECT_EQ(Measure(false).m_CharCount, First.m_CharCount);
	// 字形在省略的尾部，但全宽探测会读到它。可视边界模式使用另一条测量记录。
	pText->Text(0.f, 0.f, FontSize, "Z");
	const auto Reused = Measure(false);
	const auto Fresh = Measure(true);
	EXPECT_EQ(Reused.m_CharCount, Fresh.m_CharCount);
	EXPECT_EQ(Reused.m_GlyphCount, Fresh.m_GlyphCount);
	EXPECT_EQ(Reused.m_LongestLineWidth, Fresh.m_LongestLineWidth);
	EXPECT_EQ(Reused.m_Truncated, Fresh.m_Truncated);
}

TEST_F(QmTextMeasurement, WidthIgnoresATruncatedMultibyteSuffix)
{
	auto *pText = m_Ui.TextRender();
	const int PrefixWidth = pText->CalculateTextWidth("A", 1, 0, 16);
	ASSERT_GT(PrefixWidth, 0);
	EXPECT_EQ(pText->CalculateTextWidth("Aö", 2, 0, 16), PrefixWidth);
	EXPECT_GT(pText->CalculateTextWidth("Aö", 3, 0, 16), PrefixWidth);
}

TEST_F(QmTextMeasurement, InvalidSequenceDoesNotHideFollowingText)
{
	const char aText[] = {static_cast<char>(0xc3), 'A'};
	auto *pText = m_Ui.TextRender();
	EXPECT_EQ(pText->CalculateTextWidth(aText, sizeof(aText), 0, 16), pText->CalculateTextWidth("A", 1, 0, 16));
}

TEST_F(QmTextMeasurement, InvalidInputAndSizesReturnZero)
{
	auto *pText = m_Ui.TextRender();
	EXPECT_EQ(pText->CalculateTextWidth(nullptr, 2, 0, 16), 0);
	EXPECT_EQ(pText->CalculateTextWidth("A", 0, 0, 16), 0);
	EXPECT_EQ(pText->CalculateTextWidth("A", -1, 0, 16), 0);
	EXPECT_EQ(pText->CalculateTextWidth("A", 1, -1, 16), 0);
	EXPECT_EQ(pText->CalculateTextWidth("A", 1, 0, 0), 0);
	EXPECT_EQ(pText->CalculateTextWidth("A", 1, 0, -1), 0);
}

TEST_F(QmTextMeasurement, EmptyTextOrUnavailableWidthProducesNoFittedSize)
{
	auto *pText = m_Ui.TextRender();
	EXPECT_EQ(pText->AdjustFontSize("", 16, 64, 64), 0);
	EXPECT_EQ(pText->AdjustFontSize(nullptr, 16, 64, 64), 0);
	EXPECT_EQ(pText->AdjustFontSize("ö", 1, 64, 64), 0);
	EXPECT_EQ(pText->AdjustFontSize("1", 1, 64, 0), 0);
	EXPECT_EQ(pText->AdjustFontSize("1", 1, 64, -1), 0);
}

TEST_F(QmTextMeasurement, OversizedFitClampsBeforeConvertingToInteger)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	const int Width = pText->CalculateTextWidth("A", 1, 0, 100);
	ASSERT_GT(Width, 0);
	ASSERT_LT(Width, 100);
	EXPECT_EQ(pText->AdjustFontSize("A", 1, 64, std::numeric_limits<int>::max()), 64);
	EXPECT_EQ(pText->AdjustFontSize("A", 1, 0, std::numeric_limits<int>::max()), std::numeric_limits<int>::max());
}

TEST_F(QmTextMeasurement, DigitOverlayMeasurementRemainsAdditiveAtTheFittedSize)
{
	auto *pText = m_Ui.TextRender();
	const int FontSize = pText->AdjustFontSize("100", 3, 64, 64);
	ASSERT_GT(FontSize, 0);
	ASSERT_LE(FontSize, 64);
	EXPECT_EQ(pText->CalculateTextWidth("100", 3, 0, FontSize),
		pText->CalculateTextWidth("1", 1, 0, FontSize) + 2 * pText->CalculateTextWidth("0", 1, 0, FontSize));
}

TEST_F(QmTextMeasurement, SingleByteGlyphOffsetRejectsMultibyteLeadsAndInvalidSizes)
{
	auto *pText = m_Ui.TextRender();
	EXPECT_EQ(pText->GetGlyphOffsetX(16, static_cast<char>(0xc3)), -1.0f);
	EXPECT_EQ(pText->GetGlyphOffsetX(16, static_cast<char>(0xff)), -1.0f);
	EXPECT_EQ(pText->GetGlyphOffsetX(0, 'A'), -1.0f);
	EXPECT_EQ(pText->GetGlyphOffsetX(-1, 'A'), -1.0f);
	EXPECT_EQ(pText->GetGlyphOffsetX(16, '\0'), 0.0f);
}

TEST_F(QmTextMeasurement, EllipsisKeepsOnlyTheVisibleUtf8PrefixInTheByteCount)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	constexpr float FontSize = 16.0f;
	constexpr float MeasureWidth = 1024.0f;
	const float PrefixWidth = pText->TextWidth(FontSize, "ää…", -1, MeasureWidth, TEXTFLAG_STOP_AT_END);
	const float WiderPrefix = pText->TextWidth(FontSize, "äää…", -1, MeasureWidth, TEXTFLAG_STOP_AT_END);
	ASSERT_GT(WiderPrefix, PrefixWidth);

	CTextCursor Cursor;
	Cursor.m_Flags = TEXTFLAG_ELLIPSIS_AT_END;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = (PrefixWidth + WiderPrefix) * 0.5f;
	pText->TextEx(&Cursor, "ääääääää");

	EXPECT_TRUE(Cursor.m_Truncated);
	EXPECT_EQ(Cursor.m_CharCount, 4);
	EXPECT_EQ(Cursor.m_GlyphCount, 3);
	EXPECT_FLOAT_EQ(Cursor.m_LongestLineWidth, PrefixWidth);
}

TEST_F(QmTextMeasurement, CjkRunUsesRemainingLineWidthBeforeWrapping)
{
	auto *pText = m_Ui.TextRender();
	constexpr float FontSize = 16.0f;
	constexpr const char *pPrefix = "ABCDEFGHIJ";
	constexpr const char *pCjkRun = "从你的好友列表中删除？";

	const float PrefixWidth = pText->TextWidth(FontSize, pPrefix);
	const float CjkWidth = pText->TextWidth(FontSize, pCjkRun);
	ASSERT_GT(PrefixWidth, 0.0f);
	ASSERT_GT(CjkWidth, 0.0f);
	ASSERT_GE(PrefixWidth, CjkWidth * 0.4f);

	const float LineWidth = PrefixWidth + CjkWidth * 0.6f;
	ASSERT_GE(LineWidth, CjkWidth);
	CTextCursor Cursor;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = LineWidth;
	pText->TextEx(&Cursor, "ABCDEFGHIJ从你的好友列表中删除？");

	ASSERT_EQ(Cursor.m_LineCount, 2);
	// CJK 必须在当前行还能放字时逐字填满，不能把整段推到下一行。
	EXPECT_GT(Cursor.m_LongestLineWidth, PrefixWidth + CjkWidth * 0.25f);
}

TEST_F(QmTextMeasurement, EllipsisFitUsesOnlyTheRequestedByteRange)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	constexpr float FontSize = 16.0f;
	constexpr float MeasureWidth = 1024.0f;
	const float PrefixWidth = pText->TextWidth(FontSize, "iii", -1, MeasureWidth, TEXTFLAG_STOP_AT_END);
	const float EllipsisWidth = pText->TextWidth(FontSize, "i…", -1, MeasureWidth, TEXTFLAG_STOP_AT_END);
	ASSERT_GT(EllipsisWidth, PrefixWidth);

	CTextCursor Cursor;
	Cursor.m_Flags = TEXTFLAG_ELLIPSIS_AT_END;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = (PrefixWidth + EllipsisWidth) * 0.5f;
	ASSERT_LT(pText->TextWidth(FontSize, "iii"), Cursor.m_LineWidth);
	pText->TextEx(&Cursor, "iiiWWWWWW", 3);

	EXPECT_FALSE(Cursor.m_Truncated);
	EXPECT_EQ(Cursor.m_CharCount, 3);
	EXPECT_EQ(Cursor.m_GlyphCount, 3);
	EXPECT_FLOAT_EQ(Cursor.m_LongestLineWidth, PrefixWidth);
}

TEST_F(QmTextMeasurement, WorldHeadingKeepsTheFirstLetterWhenItFitsWithTheEllipsis)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	pText->SetRenderFlags(TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT |
			      TEXT_RENDER_FLAG_NO_FIRST_CHARACTER_X_BEARING | TEXT_RENDER_FLAG_NO_LAST_CHARACTER_ADVANCE);
	constexpr float FontSize = 12.0f;
	const float PrefixWidth = pText->TextWidth(FontSize, "A…");
	CTextCursor Cursor;
	Cursor.m_Flags = TEXTFLAG_ELLIPSIS_AT_END | TEXTFLAG_DISALLOW_NEWLINE;
	Cursor.m_FontSize = FontSize;
	Cursor.m_LineWidth = PrefixWidth + 0.001f;
	pText->TextEx(&Cursor, "ABBBBBB");
	EXPECT_TRUE(Cursor.m_Truncated);
	EXPECT_EQ(Cursor.m_CharCount, 1);
	EXPECT_EQ(Cursor.m_GlyphCount, 2);
	EXPECT_FLOAT_EQ(Cursor.m_LongestLineWidth, PrefixWidth);
}
