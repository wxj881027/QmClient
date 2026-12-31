#include <engine/client/text_layout_string.h>
#include <engine/client/text_word_cursor.h>

#include <gtest/gtest.h>

#include <string>

TEST(TextLayoutString, ByteLengthClampsToLimitAndTerminator)
{
	// 上限小于剩余长度：只扫描到上限，不遍历尾部。
	EXPECT_EQ(QmTextLayoutByteLength("abcdef", 3), 3);
	// 上限超过实际长度：在终止符处停止。
	EXPECT_EQ(QmTextLayoutByteLength("abc", 32), 3);
	// 负长度沿用整串长度语义。
	EXPECT_EQ(QmTextLayoutByteLength("hello", -1), 5);
	// 空串不得越界读取。
	EXPECT_EQ(QmTextLayoutByteLength("", 8), 0);
	EXPECT_EQ(QmTextLayoutByteLength("abc", 0), 0);
}

TEST(TextLayoutString, CjkBreaksBetweenCharactersAndKeepsPunctuationAttached)
{
	const auto Length = [](const char *pText) { return QmTextWordLength(pText, pText + str_length(pText)); };
	// 每个 CJK 字符结束一个排版单元，下一行可以从下一个汉字开始。
	EXPECT_EQ(Length("中文"), 3);
	EXPECT_EQ(Length("Hello中文"), 5);
	// 收尾标点跟随前一个字，开标点跟随下一个字。
	EXPECT_EQ(Length("文。"), 6);
	EXPECT_EQ(Length("「中"), 6);
	EXPECT_EQ(Length("文」"), 6);
	EXPECT_EQ(Length("Hello。world"), 8);
	// 空白起始必须至少推进一个字符，且拉丁词尾仍沿用旧语义吃掉一个分隔符。
	EXPECT_EQ(Length(" "), 1);
	EXPECT_EQ(Length("Hello "), 6);
	// 拉丁词内的小数点、括号和撇号不产生断点。
	EXPECT_EQ(Length("1.5"), 3);
	EXPECT_EQ(Length("don't"), 5);
}

TEST(TextWordBuffer, SoftWrapReusesOnlyTheCurrentWordAndKeepsOriginalNewline)
{
	const char *pText = "汉。\n字";
	const char *pEnd = pText + str_length(pText);
	const int Glyph = 1;
	CTextWordBuffer<int> Word;
	const int Length = Word.Begin(pText, pEnd);
	ASSERT_EQ(Length, 7);
	const char *pCurrent = pText;
	const auto First = Word.Next(0, pCurrent, pText + Length);
	EXPECT_EQ(First.m_Character, 0x6c49);
	EXPECT_EQ(First.m_Bytes, 3);
	EXPECT_EQ(First.m_pGlyph, nullptr);
	Word.RememberGlyph(0, &Glyph);
	EXPECT_EQ(Word.Next(1, pCurrent, pText + Length).m_Character, 0x3002);
	EXPECT_EQ(Word.Next(2, pCurrent, pText + Length).m_Character, '\n');
	EXPECT_EQ(pCurrent, pText + Length);

	ASSERT_EQ(Word.Begin(pText, pEnd), Length);
	pCurrent = pText;
	EXPECT_EQ(Word.Next(0, pCurrent, pText + Length).m_pGlyph, &Glyph);
	EXPECT_EQ(Word.Next(1, pCurrent, pText + Length).m_pGlyph, nullptr);
	EXPECT_EQ(Word.Next(2, pCurrent, pText + Length).m_Character, '\n');
	ASSERT_EQ(Word.Begin(pCurrent, pEnd), 3);
	const auto Next = Word.Next(0, pCurrent, pEnd);
	EXPECT_EQ(Next.m_Character, 0x5b57);
	EXPECT_EQ(Next.m_pGlyph, nullptr);
	EXPECT_EQ(pCurrent, pEnd);
}

TEST(TextWordBuffer, LongWordsAndPartialUtf8KeepByteOffsetsAfterLineCut)
{
	const std::string Text = std::string(90, 'w') + "\xc3\xa9\xf0\x9f";
	const char *pBegin = Text.data();
	const char *pEnd = pBegin + Text.size();
	CTextWordBuffer<int> Word;
	for(int Offset : {0, 66})
	{
		const char *pStart = pBegin + Offset;
		ASSERT_EQ(Word.Begin(pStart, pEnd), pEnd - pStart);
		for(int Pass = 0; Pass < 2; ++Pass)
		{
			const char *pCurrent = pStart;
			size_t Index = 0;
			while(pCurrent < pBegin + 90)
			{
				const auto Token = Word.Next(Index++, pCurrent, pEnd);
				ASSERT_EQ(Token.m_Character, 'w');
				ASSERT_EQ(Token.m_Bytes, 1);
			}
			const auto Accented = Word.Next(Index++, pCurrent, pEnd);
			EXPECT_EQ(Accented.m_Character, 0xe9);
			EXPECT_EQ(Accented.m_Bytes, 2);
			const auto Tail = Word.Next(Index, pCurrent, pEnd);
			EXPECT_EQ(Tail.m_Character, -1);
			EXPECT_EQ(Tail.m_Bytes, 2);
			EXPECT_EQ(pCurrent, pEnd);
		}
	}
}

TEST(TextWordBuffer, TruncatingTheSameSourceInvalidatesDecodedCharactersAndGlyphs)
{
	const char *pText = "文";
	const char *pCurrent = pText;
	const int Glyph = 1;
	CTextWordBuffer<int> Word;
	ASSERT_EQ(Word.Begin(pText, pText + 3), 3);
	EXPECT_EQ(Word.Next(0, pCurrent, pText + 3).m_Character, 0x6587);
	Word.RememberGlyph(0, &Glyph);
	pCurrent = pText;
	ASSERT_EQ(Word.Begin(pText, pText + 2), 2);
	const auto Partial = Word.Next(0, pCurrent, pText + 2);
	EXPECT_EQ(Partial.m_Character, -1);
	EXPECT_EQ(Partial.m_Bytes, 2);
	EXPECT_EQ(Partial.m_pGlyph, nullptr);
	EXPECT_EQ(pCurrent, pText + 2);
}

TEST(TextWordMeasureCursor, CopiesLayoutFieldsWithoutRenderState)
{
	CTextCursor Source;
	Source.m_Flags = TEXTFLAG_RENDER;
	Source.m_LineCount = 2;
	Source.m_GlyphCount = 7;
	Source.m_CharCount = 5;
	Source.m_MaxLines = 4;
	Source.m_StartX = 11.0f;
	Source.m_StartY = 12.0f;
	Source.m_LineWidth = 200.0f;
	Source.m_X = 1.0f;
	Source.m_Y = 2.0f;
	Source.m_FontSize = 14.0f;
	Source.m_LineSpacing = 16.0f;
	Source.m_vSelectionQuads.push_back(IGraphics::CQuadItem(0.0f, 0.0f, 1.0f, 1.0f));
	Source.m_vColorSplits.emplace_back(0, 2, ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));

	const CTextCursor Measured = QmTextWordMeasureCursor(Source, 30.0f, 40.0f);

	// 词宽探测位置来自参数，渲染标志必须清除。
	EXPECT_FLOAT_EQ(Measured.m_X, 30.0f);
	EXPECT_FLOAT_EQ(Measured.m_Y, 40.0f);
	EXPECT_EQ(Measured.m_Flags & TEXTFLAG_RENDER, 0);
	EXPECT_NE(Measured.m_Flags & TEXTFLAG_DISALLOW_NEWLINE, 0);
	// 排版参数与字符计数保持一致。
	EXPECT_EQ(Measured.m_GlyphCount, Source.m_GlyphCount);
	EXPECT_EQ(Measured.m_CharCount, Source.m_CharCount);
	EXPECT_EQ(Measured.m_LineCount, Source.m_LineCount);
	EXPECT_EQ(Measured.m_MaxLines, Source.m_MaxLines);
	EXPECT_FLOAT_EQ(Measured.m_LineWidth, Source.m_LineWidth);
	EXPECT_FLOAT_EQ(Measured.m_FontSize, Source.m_FontSize);
	EXPECT_FLOAT_EQ(Measured.m_LineSpacing, Source.m_LineSpacing);
	// 选区四边形与颜色分段不参与词宽，必须留在源游标上。
	EXPECT_TRUE(Measured.m_vSelectionQuads.empty());
	EXPECT_TRUE(Measured.m_vColorSplits.empty());
	EXPECT_EQ(Source.m_vSelectionQuads.size(), 1U);
	EXPECT_EQ(Source.m_vColorSplits.size(), 1U);
}

TEST(TextDrawCursorResult, RestoresSelectionLayoutAndConsumedColorSplitsWithoutReplacingOffsets)
{
	CTextCursor Input;
	Input.SetPosition(vec2(1.0f, 2.0f));
	Input.m_FontSize = 14.0f;
	Input.m_LineWidth = 32.0f;
	Input.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
	Input.m_vColorSplits.emplace_back(0, 1, ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
	Input.m_vColorSplits.emplace_back(1, 4, ColorRGBA(0.0f, 1.0f, 0.0f, 1.0f));
	Input.m_vColorSplits.emplace_back(5, -1, ColorRGBA(0.0f, 0.0f, 1.0f, 1.0f));
	Input.m_vCharOffsets.emplace_back(0, 2.0f, 3.0f, 1.2f);
	const auto *pOffsets = Input.m_vCharOffsets.data();

	CTextCursor Output = Input;
	Output.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_STOP_AT_END;
	Output.m_X = 15.0f;
	Output.m_Y = 19.0f;
	Output.m_AlignedFontSize = 13.5f;
	Output.m_AlignedLineSpacing = 3.5f;
	Output.m_LineCount = 2;
	Output.m_LongestLineWidth = 21.5f;
	Output.m_MaxCharacterHeight = 11.5f;
	Output.m_Truncated = true;
	Output.m_CharCount = 4;
	Output.m_GlyphCount = 2;
	Output.m_HasVisualBoundingBox = true;
	Output.m_VisualLeft = -1.0f;
	Output.m_VisualRight = 15.0f;
	Output.m_VisualTop = 2.0f;
	Output.m_VisualBottom = 26.0f;
	Output.m_CursorCharacter = 1;
	Output.m_CursorRenderedPosition = vec2(7.0f, 6.0f);
	Output.m_HasCursorRenderedPosition = true;
	Output.m_SelectionStart = 3;
	Output.m_SelectionEnd = 1;
	Output.m_vSelectionQuads.emplace_back(2.0f, 3.0f, 4.0f, 5.0f);
	Output.m_vColorSplits[0] = Input.m_vColorSplits[1];
	STextDrawCursorResult Result{};
	Result.Store(Output, 1);
	Result.Apply(Input);
	EXPECT_EQ(Input, Output);
	EXPECT_EQ(Input.m_vCharOffsets.data(), pOffsets);
}

TEST(TextDrawCursorResult, LastSplitDoesNotShiftPastTheEndAndLaterPlainTextClearsSelection)
{
	CTextCursor Input;
	Input.m_vColorSplits.emplace_back(0, 1, ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
	Input.m_vColorSplits.emplace_back(1, 1, ColorRGBA(0.0f, 1.0f, 0.0f, 1.0f));
	CTextCursor Output = Input;
	Output.m_vColorSplits.front() = Output.m_vColorSplits.back();
	Output.m_vSelectionQuads.emplace_back(3.0f, 4.0f, 5.0f, 6.0f);
	STextDrawCursorResult Result{};
	Result.Store(Output, 2);
	Result.Apply(Input);
	EXPECT_EQ(Input, Output);

	CTextCursor Plain;
	Plain.m_SelectionStart = Plain.m_SelectionEnd = -1;
	Result.Store(Plain, 0);
	Input.m_vColorSplits.clear();
	Result.Apply(Input);
	EXPECT_EQ(Input, Plain);
}

TEST(QmTextLayout, ExplicitByteLengthKeepsPrefixAndNullTerminationSemantics)
{
	for(const char *pText : {"", "hello world", "多行文字\n测试", "emoji: \xF0\x9F\x98\x80 suffix"})
	{
		const int FullLength = str_length(pText);
		for(int Limit = -2; Limit <= FullLength + 2; ++Limit)
			EXPECT_EQ(QmTextLayoutByteLength(pText, Limit), Limit < 0 ? FullLength : std::min(Limit, FullLength));
	}
	const char aEmbeddedNull[] = {'a', '\0', 'b', '\0'};
	EXPECT_EQ(QmTextLayoutByteLength(aEmbeddedNull, 3), 1);
	// 显式字节上限可以落在 UTF-8 编码中间，不能偷偷改成码点计数。
	EXPECT_EQ(QmTextLayoutByteLength("中文", 2), 2);
}

TEST(QmTextWordCursor, DecoratedParagraphDoesNotCopyPerCharacterStorage)
{
	CTextCursor Source;
	Source.m_Flags = TEXTFLAG_RENDER;
	Source.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_CALCULATE;
	Source.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_CALCULATE;
	for(int Index = 0; Index < 4096; ++Index)
	{
		Source.m_vColorSplits.emplace_back(Index, 1, ColorRGBA(1.0f, 0.5f, 0.0f, 1.0f));
		Source.m_vCharOffsets.emplace_back(Index, 2.0f, -3.0f);
	}
	Source.m_vSelectionQuads.emplace_back(1.0f, 2.0f, 3.0f, 4.0f);

	const CTextCursor Measure = QmTextWordMeasureCursor(Source, 12.0f, 20.0f);
	EXPECT_EQ(Measure.m_vColorSplits.capacity(), 0u);
	EXPECT_EQ(Measure.m_vCharOffsets.capacity(), 0u);
	EXPECT_EQ(Measure.m_vSelectionQuads.capacity(), 0u);
	EXPECT_EQ(Measure.m_CalculateSelectionMode, TEXT_CURSOR_SELECTION_MODE_NONE);
	EXPECT_EQ(Measure.m_CursorMode, TEXT_CURSOR_CURSOR_MODE_NONE);
	EXPECT_EQ(Measure.m_Flags, TEXTFLAG_DISALLOW_NEWLINE);
	// 临时测量不转移或修改真正绘制所需的整段装饰数据。
	EXPECT_EQ(Source.m_vColorSplits.size(), 4096u);
	EXPECT_EQ(Source.m_vCharOffsets.size(), 4096u);
	EXPECT_EQ(Source.m_vSelectionQuads.size(), 1u);
	EXPECT_EQ(Source.m_Flags, TEXTFLAG_RENDER);
	EXPECT_EQ(Source.m_CalculateSelectionMode, TEXT_CURSOR_SELECTION_MODE_CALCULATE);
}

TEST(QmTextWordCursor, AppendedWordKeepsLineOriginAndCharacterProgress)
{
	CTextCursor Source;
	Source.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_STOP_AT_END;
	Source.m_StartX = 10.0f;
	Source.m_StartY = 15.0f;
	Source.m_X = 10.0f;
	Source.m_Y = 15.0f;
	Source.m_LineWidth = 90.0f;
	Source.m_FontSize = 13.5f;
	Source.m_LineSpacing = 2.5f;
	Source.m_LineCount = 3;
	Source.m_MaxLines = 4;
	Source.m_GlyphCount = 5;
	Source.m_CharCount = 9;

	const CTextCursor Measure = QmTextWordMeasureCursor(Source, 42.0f, 47.0f);
	// 测量从当前绘制位置开始，但截断仍相对于原行起点；保留首字形判定。
	EXPECT_FLOAT_EQ(Measure.m_X, 42.0f);
	EXPECT_FLOAT_EQ(Measure.m_Y, 47.0f);
	EXPECT_FLOAT_EQ(Measure.m_StartX, 10.0f);
	EXPECT_FLOAT_EQ(Measure.m_StartY, 15.0f);
	EXPECT_FLOAT_EQ(Measure.m_LineWidth, 90.0f);
	EXPECT_FLOAT_EQ(Measure.m_FontSize, 13.5f);
	EXPECT_FLOAT_EQ(Measure.m_LineSpacing, 2.5f);
	EXPECT_EQ(Measure.m_LineCount, 3);
	EXPECT_EQ(Measure.m_MaxLines, 4);
	EXPECT_EQ(Measure.m_GlyphCount, 5);
	EXPECT_EQ(Measure.m_CharCount, 9);
	EXPECT_EQ(Measure.m_Flags, TEXTFLAG_STOP_AT_END | TEXTFLAG_DISALLOW_NEWLINE);
	EXPECT_FLOAT_EQ(Source.m_X, 10.0f);
}
