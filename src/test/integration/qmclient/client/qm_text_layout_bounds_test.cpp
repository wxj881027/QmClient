#include <base/str.h>

#include <test/support/prediction_allocation_failure.h>
#include <test/support/qm_real_ui_fixture.h>

#include <cmath>
#include <limits>
#include <new>
#include <string>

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

class QmTextWordLayout : public qm_ui_test::CRealUiFixture
{
protected:
	class CProjectionGraphics : public qm_ui_test::CRealUiTestGraphics
	{
	public:
		mutable int m_ProjectionReads = 0;
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			++m_ProjectionReads;
			CRealUiTestGraphics::GetScreen(pX0, pY0, pX1, pY1);
		}
	};
	CProjectionGraphics m_Device;
	CProjectionGraphics *UiGraphics() override { return &m_Device; }
};

TEST_F(QmTextWordLayout, WrappingManyWordsReusesTheParagraphProjection)
{
	auto *pText = m_Ui.TextRender();
	CTextCursor Short;
	Short.m_Flags = 0;
	Short.m_FontSize = 16.0f;
	Short.m_LineWidth = 110.0f;
	CTextCursor Long = Short;
	std::string Paragraph;
	for(int i = 0; i < 32; ++i)
		Paragraph += "中日한 hello ";

	m_Device.m_ProjectionReads = 0;
	pText->TextEx(&Short, "中");
	const int ShortReads = m_Device.m_ProjectionReads;
	m_Device.m_ProjectionReads = 0;
	pText->TextEx(&Long, Paragraph.c_str());

	ASSERT_GT(Long.m_LineCount, 1);
	EXPECT_EQ(Long.m_CharCount, static_cast<int>(Paragraph.size()));
	EXPECT_EQ(m_Device.m_ProjectionReads, ShortReads);
}

TEST_F(QmTextWordLayout, OneUlpBelowTheMeasuredLimitWrapsTheEntireCjkPunctuationGroup)
{
	auto *pText = m_Ui.TextRender();
	m_Device.MapScreen(-50.25f, 20.125f, 909.75f, 560.125f);
	const unsigned aFlags[] = {0, TEXT_RENDER_FLAG_KERNING | TEXT_RENDER_FLAG_NO_OVERSIZE | TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE,
		TEXT_RENDER_FLAG_QM_NAMEPLATE | TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT};
	for(const unsigned Flags : aFlags)
	{
		SCOPED_TRACE(Flags);
		pText->SetRenderFlags(Flags);
		CTextCursor Start;
		Start.SetPosition({3.25f, 7.125f});
		Start.m_Flags = 0;
		Start.m_FontSize = 16.25f;
		Start.m_LineSpacing = 2.0f;
		Start.m_LineWidth = 1024.0f;

		// 无宽度限制的独立布局给出词尾墨迹边界，包含前一个词的字符进度。
		CTextCursor End = Start;
		pText->TextEx(&End, "A ");
		End.m_LineWidth = -1.0f;
		pText->TextEx(&End, "「中」");
		const float Limit = End.m_X - Start.m_StartX;
		ASSERT_GT(Limit, 0.0f);

		Start.m_UseByteOffsets = true;
		Start.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
		Start.m_CursorCharacter = str_length("A ");
		CTextCursor Fits = Start;
		Fits.m_LineWidth = Limit;
		CTextCursor Wraps = Start;
		Wraps.m_LineWidth = std::nextafter(Limit, 0.0f);
		pText->TextEx(&Fits, "A 「中」");
		pText->TextEx(&Wraps, "A 「中」");
		ASSERT_EQ(Fits.m_LineCount, 1);
		ASSERT_EQ(Wraps.m_LineCount, 2);
		EXPECT_EQ(Wraps.m_CharCount, str_length("A 「中」"));
		EXPECT_EQ(Wraps.m_GlyphCount, Fits.m_GlyphCount);
		ASSERT_TRUE(Wraps.m_HasCursorRenderedPosition);
		EXPECT_FLOAT_EQ(Wraps.m_CursorRenderedPosition.y, Wraps.m_Y);
		EXPECT_GT(Wraps.m_CursorRenderedPosition.y, Fits.m_CursorRenderedPosition.y);
	}
}

TEST_F(QmTextWordLayout, LongUtf8WordWrapsBeforeTheFirstOverflowingGlyphAndKeepsByteSelection)
{
	auto *pText = m_Ui.TextRender();
	pText->SetCustomFace("DejaVu Sans");
	constexpr float Size = 16.0f;
	const float Four = pText->TextWidth(Size, "ääää", -1, 1024.0f, TEXTFLAG_STOP_AT_END);
	const float Five = pText->TextWidth(Size, "äääää", -1, 1024.0f, TEXTFLAG_STOP_AT_END);
	ASSERT_GT(Five, Four);
	CTextCursor Cursor;
	Cursor.m_Flags = TEXTFLAG_RENDER;
	Cursor.m_FontSize = Size;
	Cursor.m_LineWidth = (Four + Five) * 0.5f;
	Cursor.m_UseByteOffsets = true;
	Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
	Cursor.m_CursorCharacter = str_length("ääää");
	Cursor.m_RenderCursor = false;
	Cursor.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
	Cursor.m_SelectionStart = str_length("äää");
	Cursor.m_SelectionEnd = str_length("äääää");
	Cursor.m_RenderSelection = false;
	pText->TextEx(&Cursor, "ääääää尾", str_length("ääääää"));

	ASSERT_EQ(Cursor.m_LineCount, 2);
	EXPECT_EQ(Cursor.m_CharCount, str_length("ääääää"));
	EXPECT_EQ(Cursor.m_GlyphCount, 6);
	ASSERT_TRUE(Cursor.m_HasCursorRenderedPosition);
	EXPECT_FLOAT_EQ(Cursor.m_CursorRenderedPosition.x, Cursor.m_StartX);
	EXPECT_FLOAT_EQ(Cursor.m_CursorRenderedPosition.y, Cursor.m_Y);
	ASSERT_EQ(Cursor.m_vSelectionQuads.size(), 2u);
	EXPECT_LT(Cursor.m_vSelectionQuads.front().m_Y, Cursor.m_vSelectionQuads.back().m_Y);
	EXPECT_EQ(Cursor.m_SelectionStart, str_length("äää"));
	EXPECT_EQ(Cursor.m_SelectionEnd, str_length("äääää"));
}

class QmImmediateTextLayout : public qm_ui_test::CRealUiFixture
{
protected:
	bool NeedsFreshTextRender() const override { return true; }

	static CTextCursor Label()
	{
		CTextCursor Cursor;
		Cursor.m_FontSize = 16.0f;
		return Cursor;
	}
};

TEST_F(QmImmediateTextLayout, SelectionPrepassKeepsTheCaretAndMetricsWithoutSubmittingText)
{
	auto *pText = m_Ui.TextRender();
	auto &Device = Graphics();
	constexpr char aText[] = "AöM";
	auto Input = Label();
	Input.SetPosition({16.0f, 24.0f});
	Input.m_LineWidth = 300.0f;
	Input.m_UseByteOffsets = true;
	Input.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
	Input.m_CursorCharacter = str_length("Aö");
	Input.m_RenderCursor = false;
	Input.m_RenderSelection = false;

	// 按输入框先排版选区、再绘制正文的顺序，覆盖首次绘制和下一帧复用即时句柄。
	for(int Frame = 0; Frame < 2; ++Frame)
	{
		SCOPED_TRACE(Frame);
		Device.ResetCounters();
		Device.m_vTextSubmissions.clear();
		const int NextId = Device.m_NextId;
		auto Selection = Input;
		Selection.m_Flags &= ~TEXTFLAG_RENDER;
		Selection.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
		Selection.m_SelectionStart = Input.m_CursorCharacter;
		Selection.m_SelectionEnd = str_length(aText);
		pText->TextEx(&Selection, aText);

		// 设备分配的编号单调递增，也能发现创建后立即删除的临时缓冲或选区容器。
		EXPECT_EQ(Device.m_NextId, NextId);
		EXPECT_EQ(Device.m_Uploads, 0u);
		EXPECT_EQ(Device.m_BufferBytes, 0u);
		EXPECT_EQ(Device.m_Draws, 0u);
		EXPECT_TRUE(Device.m_vTextSubmissions.empty());
		ASSERT_EQ(Selection.m_CharCount, str_length(aText));
		ASSERT_EQ(Selection.m_GlyphCount, 3);
		ASSERT_GT(Selection.m_LongestLineWidth, 0.0f);
		ASSERT_TRUE(Selection.m_HasCursorRenderedPosition);
		ASSERT_EQ(Selection.m_vSelectionQuads.size(), 1u);
		EXPECT_GT(Selection.m_vSelectionQuads.front().m_Width, 0.0f);
		EXPECT_GT(Selection.m_CursorRenderedPosition.x, Input.m_StartX);
		EXPECT_FLOAT_EQ(Selection.m_CursorRenderedPosition.x, Selection.m_vSelectionQuads.front().m_X);

		auto Drawn = Input;
		pText->TextEx(&Drawn, aText);
		EXPECT_EQ(Device.m_vTextSubmissions.size(), 1u);
		EXPECT_EQ(Device.m_Draws, 1u);
		EXPECT_EQ(Device.m_Quads, 3u);
		EXPECT_GT(Device.m_BufferBytes, 0u);
		EXPECT_EQ(Drawn.m_CharCount, Selection.m_CharCount);
		EXPECT_EQ(Drawn.m_GlyphCount, Selection.m_GlyphCount);
		EXPECT_FLOAT_EQ(Drawn.m_LongestLineWidth, Selection.m_LongestLineWidth);
		EXPECT_FLOAT_EQ(Drawn.Height(), Selection.Height());
		ASSERT_TRUE(Drawn.m_HasCursorRenderedPosition);
		EXPECT_EQ(Drawn.m_CursorRenderedPosition, Selection.m_CursorRenderedPosition);
		EXPECT_TRUE(Device.m_Buffers.empty());
		EXPECT_TRUE(Device.m_Containers.empty());
		pText->QmTextFrameEnd();
	}
}

TEST_F(QmImmediateTextLayout, FadingLabelsAllocateNoMoreThanAnExplicitlyReusedHandle)
{
	auto *pText = m_Ui.TextRender();
	pText->SetRenderFlags(TEXT_RENDER_FLAG_ONE_TIME_USE);
	constexpr int LabelCount = 64;
	Graphics().m_vTextSubmissions.reserve(Graphics().m_vTextSubmissions.size() + 2 * LabelCount + 1);
	auto Warm = Label();
	pText->TextEx(&Warm, "88");
	const auto Draws = Graphics().m_Draws;

	// 显式句柄和即时绘制执行同样的创建、提交与释放。对比两条路径可排除设备替身和调试库的分配。
	STextContainerIndex Explicit;
	const auto CountAllocations = [&](bool Immediate) {
		CPredictionAllocationFailure Count(std::numeric_limits<size_t>::max());
		for(int i = 0; i < LabelCount; ++i)
		{
			auto Cursor = Label();
			Cursor.SetPosition({2.0f, 16.0f * i});
			pText->TextColor(1.0f, 1.0f, 1.0f, (i + 1.0f) / LabelCount);
			if(Immediate)
				pText->TextEx(&Cursor, "88");
			else
			{
				pText->CreateTextContainer(Explicit, &Cursor, "88");
				pText->RenderTextContainer(Explicit, pText->DefaultTextColor(), pText->GetTextOutlineColor());
				pText->DeleteTextContainer(Explicit);
			}
		}
		return Count.Attempts();
	};
	const size_t Reused = CountAllocations(false);
	const size_t Immediate = CountAllocations(true);
	EXPECT_EQ(Graphics().m_Draws, Draws + 2 * LabelCount);
	EXPECT_LE(Immediate, Reused);
	EXPECT_TRUE(Graphics().m_Buffers.empty());
	EXPECT_TRUE(Graphics().m_Containers.empty());
}

TEST_F(QmImmediateTextLayout, ReentrantGlyphSamplingPreservesTheOuterDrawAndBorrowedCacheEntry)
{
	auto *pText = m_Ui.TextRender();
	auto Warm = Label();
	pText->TextEx(&Warm, "A");
	STextContainerIndex Borrowed;
	{
		const ITextRender::CScopedDrawCache Cache(*pText);
		auto Cached = Label();
		const auto *pCached = pText->CachedDrawContainer(&Cached, "kept");
		ASSERT_NE(pCached, nullptr);
		Borrowed = *pCached;
	}
	ASSERT_TRUE(Borrowed.Valid());
	const auto Draws = Graphics().m_Draws;
	const size_t Buffers = Graphics().m_Buffers.size();
	const auto Quads = Graphics().m_Quads;
	auto Inner = Label();
	struct SSampleContext
	{
		ITextRender *m_pText;
		CTextCursor *m_pInner;
	};
	const SSampleContext Context{pText, &Inner};
	auto Outer = Label();
	Outer.m_ColorSamplerRows = Outer.m_ColorSamplerColumns = 1;
	Outer.m_pColorSamplerContext = &Context;
	Outer.m_pfnColorSampler = [](vec2, const void *pData) {
		const auto &Sample = *static_cast<const SSampleContext *>(pData);
		if(Sample.m_pInner->m_GlyphCount == 0)
			Sample.m_pText->TextEx(Sample.m_pInner, "BC");
		return ColorRGBA(1, 1, 1, 1);
	};
	pText->TextEx(&Outer, "A");

	EXPECT_EQ(Inner.m_GlyphCount, 2);
	EXPECT_EQ(Outer.m_GlyphCount, 1);
	EXPECT_EQ(Graphics().m_Draws, Draws + 2);
	EXPECT_EQ(Graphics().m_Quads, Quads + 3);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	ASSERT_TRUE(Borrowed.Valid());
	pText->RenderTextContainer(Borrowed, pText->DefaultTextColor(), pText->GetTextOutlineColor());
	EXPECT_EQ(Graphics().m_Quads, Quads + 7);

	Graphics().ResetDeviceBuffers();
	ASSERT_TRUE(static_cast<IEngineTextRender *>(pText)->OnGraphicsResourcesReset());
	auto AfterReset = Label();
	pText->TextEx(&AfterReset, "D");
	EXPECT_FALSE(Borrowed.Valid());
	EXPECT_EQ(Graphics().m_Draws, Draws + 4);
	EXPECT_TRUE(Graphics().m_Buffers.empty());
}

TEST_F(QmImmediateTextLayout, FailedUploadAndDeletionStayPendingAcrossLaterDraws)
{
	auto *pText = m_Ui.TextRender();
	const auto Draw = [&]() {
		auto Cursor = Label();
		pText->TextEx(&Cursor, "88");
	};
	Draw();
	Graphics().m_FailBufferContainerCreate = true;
	EXPECT_THROW(Draw(), std::bad_alloc);
	Draw();
	Graphics().m_FailBufferContainerDelete = true;
	EXPECT_THROW(Draw(), std::bad_alloc);
	const auto Draws = Graphics().m_Draws;
	Draw();
	EXPECT_EQ(Graphics().m_Draws, Draws + 1);
	EXPECT_EQ(Graphics().m_Buffers.size(), 2u);
	EXPECT_EQ(Graphics().m_Containers.size(), 1u);
	pText->QmTextFrameEnd();
	EXPECT_TRUE(Graphics().m_Buffers.empty());
	EXPECT_TRUE(Graphics().m_Containers.empty());
	Draw();
	EXPECT_EQ(Graphics().m_Draws, Draws + 2);
}

class QmTextDrawCache : public qm_ui_test::CRealUiFixture
{
protected:
	class CUploadGraphics : public qm_ui_test::CRealUiTestGraphics
	{
	public:
		int m_BufferUploads = 0;
		int CreateBufferObject(size_t Size, void *pData, int Flags, bool Moved = false) override
		{
			const int Index = CRealUiTestGraphics::CreateBufferObject(Size, pData, Flags, Moved);
			++m_BufferUploads;
			return Index;
		}
		void RecreateBufferObject(int Index, size_t Size, void *pData, int Flags, bool Moved = false) override
		{
			CRealUiTestGraphics::RecreateBufferObject(Index, Size, pData, Flags, Moved);
			++m_BufferUploads;
		}
	};
	CUploadGraphics m_Device;
	CUploadGraphics *UiGraphics() override { return &m_Device; }

	int DrawList(int Rows, int Columns)
	{
		auto *pText = m_Ui.TextRender();
		const int Before = m_Device.m_BufferUploads;
		const auto Draws = m_Device.m_Draws;
		const ITextRender::CScopedDrawCache Cache(*pText);
		for(int Row = 0; Row < Rows; ++Row)
		{
			// 同列既有重复标签也有唯一名称。用相同的行距、字号和颜色重复整轮绘制。
			char aName[32], aScore[32], aPing[16];
			str_format(aName, sizeof(aName), "玩家 %03d", Row);
			str_format(aScore, sizeof(aScore), "%02d:%02d", Row / 60, Row % 60);
			str_format(aPing, sizeof(aPing), "%d", Row % 25);
			const char *apLabels[] = {aScore, aName, "Clan", aPing, "Ready", "Team"};
			for(int Column = 0; Column < Columns; ++Column)
			{
				CTextCursor Cursor;
				Cursor.m_FontSize = 10.0f;
				Cursor.SetPosition({8.0f + 130.0f * Column, 9.25f * Row});
				pText->TextEx(&Cursor, apLabels[Column]);
			}
		}
		pText->QmTextFrameEnd();
		EXPECT_EQ(m_Device.m_Draws - Draws, static_cast<uint64_t>(Rows * Columns));
		EXPECT_LE(m_Device.m_Containers.size(), 512u);
		EXPECT_LE(m_Device.m_Buffers.size(), 512u);
		return m_Device.m_BufferUploads - Before;
	}
};

TEST_F(QmTextDrawCache, RepeatedMultiColumnListReusesAtLeastNinetyFivePercentOfLabels)
{
	constexpr int Rows = 112, Columns = 4;
	constexpr int Labels = Rows * Columns;
	ASSERT_EQ(DrawList(Rows, Columns), Labels);
	const int Reused = Labels - DrawList(Rows, Columns);
	RecordProperty("Labels", Labels);
	RecordProperty("ReusedLabels", Reused);
	EXPECT_GE(Reused * 100, Labels * 95);
}

TEST_F(QmTextDrawCache, ScanningPastCapacityKeepsRepeatedLabelsAcrossFrames)
{
	constexpr int Rows = 112, Columns = 6;
	constexpr int Labels = Rows * Columns;
	ASSERT_EQ(DrawList(Rows, Columns), Labels);
	const int Reused = Labels - DrawList(Rows, Columns);
	RecordProperty("Labels", Labels);
	RecordProperty("ReusedLabels", Reused);
	EXPECT_GE(Reused * 100, Labels * 60);
	EXPECT_GE((Labels - DrawList(Rows, Columns)) * 100, Labels * 60);
}

TEST_F(QmTextDrawCache, FillProjectionAndContentChangesTakeEffectOnTheSameDraw)
{
	auto *pText = m_Ui.TextRender();
	const ITextRender::CScopedDrawCache Cache(*pText);
	const auto Draw = [&](const char *pLabel) {
		CTextCursor Cursor;
		Cursor.SetPosition({12, 10});
		Cursor.m_FontSize = 12.0f;
		pText->TextEx(&Cursor, pLabel);
		return Cursor;
	};
	const auto First = Draw("Phase");
	const int Built = m_Device.m_BufferUploads;
	EXPECT_EQ(Draw("Phase"), First);
	EXPECT_EQ(m_Device.m_BufferUploads, Built);
	pText->TextColor(0.1f, 0.8f, 0.9f, 0.5f);
	const auto Tinted = Draw("Phase");
	EXPECT_EQ(m_Device.m_BufferUploads, Built + 1);
	m_Device.MapScreen(0.25f, 0, 1920.25f, 1080);
	const auto Shifted = Draw("Phase");
	EXPECT_NE(Shifted.m_X, Tinted.m_X);
	EXPECT_EQ(m_Device.m_BufferUploads, Built + 2);
	const auto Updated = Draw("Phase!");
	EXPECT_EQ(Updated.m_GlyphCount, First.m_GlyphCount + 1);
	EXPECT_EQ(m_Device.m_BufferUploads, Built + 3);
	EXPECT_EQ(Draw("Phase!"), Updated);
	EXPECT_EQ(m_Device.m_BufferUploads, Built + 3);
}

TEST_F(QmTextDrawCache, ReentrantSamplerRebuildsOnlyTheDynamicDrawAtTheSameCoordinates)
{
	auto *pText = m_Ui.TextRender();
	const ITextRender::CScopedDrawCache Cache(*pText);
	struct SSample
	{
		ITextRender *m_pText;
		CTextCursor *m_pInner;
		ColorRGBA m_Color;
	};
	CTextCursor Inner;
	Inner.m_FontSize = 14.0f;
	const CTextCursor Initial = Inner;
	SSample Sample{pText, &Inner, ColorRGBA(1, 0, 0, 1)};
	const auto Draw = [&]() {
		Inner = Initial;
		CTextCursor Outer = Initial;
		Outer.m_ColorSamplerColumns = 2;
		Outer.m_ColorSamplerRows = 1;
		Outer.m_pColorSamplerContext = &Sample;
		Outer.m_pfnColorSampler = [](vec2, const void *pData) {
			const auto &Context = *static_cast<const SSample *>(pData);
			if(Context.m_pInner->m_GlyphCount == 0)
				Context.m_pText->TextEx(Context.m_pInner, "A");
			return Context.m_Color;
		};
		pText->TextEx(&Outer, "A");
		EXPECT_EQ(Inner.m_GlyphCount, 1);
		EXPECT_EQ(Outer.m_GlyphCount, 1);
	};
	const int Uploads = m_Device.m_BufferUploads;
	const auto Quads = m_Device.m_Quads;
	Draw();
	EXPECT_EQ(m_Device.m_BufferUploads, Uploads + 2);
	Sample.m_Color = ColorRGBA(0, 1, 0, 1);
	Draw();
	EXPECT_EQ(m_Device.m_BufferUploads, Uploads + 3);
	EXPECT_EQ(m_Device.m_Quads, Quads + 6);
}
