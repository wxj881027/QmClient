#include <game/client/QmUi/SettingsMenuPrewarmScope.h>
#include <game/client/QmUi/UiTokens.h>

#include <test/support/prediction_allocation_failure.h>
#include <test/support/qm_real_ui_fixture.h>

#include <array>

namespace
{
	// 该文件直接以基类作 TEST_F fixture；它断言字形上传字节数，依赖干净缓存。
	class QmSettingsTextRender : public qm_ui_test::CRealUiFixture
	{
	protected:
		bool NeedsFreshTextRender() const override { return true; }
	};
}

TEST_F(QmSettingsTextRender, FailedSharedHandleReturnsTheSlotAndLeavesOldCopiesInvalid)
{
	auto &Text = *m_Ui.TextRender();
	CTextCursor Cursor;
	Cursor.m_Flags = 0;
	Cursor.m_FontSize = 22.0f;
	STextContainerIndex Index;
	ASSERT_TRUE(Text.CreateTextContainer(Index, &Cursor, ""));
	const STextContainerIndex Old = Index;
	Text.DeleteTextContainer(Index);
	ASSERT_FALSE(Old.Valid());

	// 空闲槽位无需新分配。旧副本仍在，下一次分配只用于新句柄的共享状态。
	bool Created;
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		Created = Text.CreateTextContainer(Index, &Cursor, "");
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_FALSE(Created);
	EXPECT_FALSE(Index.Valid());
	EXPECT_EQ(Index.m_Index, -1);
	EXPECT_FALSE(Old.Valid());

	ASSERT_TRUE(Text.CreateTextContainer(Index, &Cursor, ""));
	EXPECT_TRUE(Index.Valid());
	EXPECT_EQ(Index.m_Index, Old.m_Index);
	EXPECT_FALSE(Old.Valid());
	Text.DeleteTextContainer(Index);
}

TEST_F(QmSettingsTextRender, DirectAndCachedTextReportWhetherThereIsDrawableContent)
{
	auto &Text = *m_Ui.TextRender();
	UiGraphics()->m_TextBuffering = true;
	m_Ui.MapScreen();
	CTextCursor Measure;
	Measure.m_Flags = 0;
	Measure.m_FontSize = 12.0f;
	ASSERT_TRUE(Text.TextEx(&Measure, "Measure"));
	EXPECT_GT(Measure.m_LongestLineWidth, 0.0f);
	for(bool Cached : {false, true})
	{
		SCOPED_TRACE(Cached);
		const ITextRender::CScopedDrawCache Cache(Text, Cached);
		const auto Before = UiGraphics()->m_vTextSubmissions.size();
		EXPECT_FALSE(Text.Text(10, 20, 12, ""));
		EXPECT_EQ(UiGraphics()->m_vTextSubmissions.size(), Before);
		ASSERT_TRUE(Text.Text(10, 20, 12, "Visible"));
		EXPECT_GT(UiGraphics()->m_vTextSubmissions.size(), Before);
	}
}

TEST_F(QmSettingsTextRender, LabelAndPreviewReuseDrawsInsideSettingsOnly)
{
	auto &Text = *m_Ui.TextRender();
	const CUIRect Rect{10, 20, 200, 18};
	UiGraphics()->m_TextBuffering = true;
	m_Ui.MapScreen();
	{
		const ITextRender::CScopedDrawCache Cache(Text);
		m_Ui.DoLabel(&Rect, "1920x1080", 11, TEXTALIGN_ML);
		CTextCursor Input;
		Input.SetPosition(Rect.TopLeft());
		Input.m_FontSize = 12;
		CTextCursor First = Input;
		ASSERT_TRUE(Text.TextEx(&First, "Track preview"));
		ASSERT_GT(First.m_GlyphCount, 0);
		const auto Built = UiGraphics()->m_BufferBytes;
		const auto Draws = UiGraphics()->m_vTextSubmissions.size();
		ASSERT_GT(Built, 0u);

		CTextCursor Again = Input;
		m_Ui.DoLabel(&Rect, "1920x1080", 11, TEXTALIGN_ML);
		ASSERT_TRUE(Text.TextEx(&Again, "Track preview"));
		EXPECT_EQ(Again, First);
		EXPECT_EQ(UiGraphics()->m_BufferBytes, Built);
		EXPECT_EQ(UiGraphics()->m_vTextSubmissions.size(), Draws + 2);

		m_Ui.DoLabel(&Rect, "2560x1440", 11, TEXTALIGN_ML);
		EXPECT_GT(UiGraphics()->m_BufferBytes, Built);
	}
	const auto Built = UiGraphics()->m_BufferBytes;
	m_Ui.DoLabel(&Rect, "2560x1440", 11, TEXTALIGN_ML);
	EXPECT_GT(UiGraphics()->m_BufferBytes, Built);
}

TEST_F(QmSettingsTextRender, CachedLogLinePreservesWrappingAndRebuildsForHighlightChanges)
{
	auto &Text = *m_Ui.TextRender();
	UiGraphics()->m_TextBuffering = true;
	m_Ui.MapScreen();
	CTextCursor Input;
	Input.SetPosition({12.0f, 40.0f});
	Input.m_FontSize = 12.0f;
	Input.m_LineWidth = 80.0f;
	Input.m_vColorSplits.emplace_back(0, 6, ColorRGBA(0.9f, 0.7f, 0.1f, 1.0f));
	const auto Draw = [&] {
		CTextCursor Cursor = Input;
		const ITextRender::CScopedDrawCache Cache(Text);
		Text.TextEx(&Cursor, "client joined a server with a long map name");
		return Cursor;
	};
	const auto First = Draw();
	ASSERT_GT(First.m_LineCount, 1);
	const auto Bytes = UiGraphics()->m_BufferBytes;
	ASSERT_GT(Bytes, 0u);
	EXPECT_EQ(Draw(), First);
	EXPECT_EQ(UiGraphics()->m_BufferBytes, Bytes);
	Input.m_vColorSplits.front().m_ColorEnd = ColorRGBA(0.1f, 0.7f, 0.9f, 1.0f);
	const auto Highlighted = Draw();
	const auto Changed = UiGraphics()->m_BufferBytes;
	EXPECT_GT(Changed, Bytes);
	EXPECT_EQ(Highlighted.m_LineCount, First.m_LineCount);
	EXPECT_EQ(Draw(), Highlighted);
	EXPECT_EQ(UiGraphics()->m_BufferBytes, Changed);
}

TEST_F(QmSettingsTextRender, ChangedTextColorRebuildsAndFailedUploadCanRetry)
{
	auto &Text = *m_Ui.TextRender();
	const ITextRender::CScopedDrawCache Cache(Text);
	m_Ui.MapScreen();
	Text.Text(8, 8, 12, "Preview");
	const auto Built = UiGraphics()->m_BufferBytes;
	Text.TextColor(0.2f, 0.7f, 1.0f, 1.0f);
	UiGraphics()->m_FailBufferObjectCreate = true;
	EXPECT_THROW(Text.Text(8, 8, 12, "Preview"), std::bad_alloc);
	Text.Text(8, 8, 12, "Preview");
	EXPECT_GT(UiGraphics()->m_BufferBytes, Built);
	const auto Retried = UiGraphics()->m_BufferBytes;
	Text.Text(8, 8, 12, "Preview");
	EXPECT_EQ(UiGraphics()->m_BufferBytes, Retried);
}

TEST_F(QmSettingsTextRender, RepeatedLabelSizesFollowTextWrapAndFontChanges)
{
	auto &Text = *m_Ui.TextRender();
	m_Ui.MapScreen();
	char aText[] = "Server name and player count";
	const auto Measure = [&](int Bytes, float Wrap, int Flags) {
		std::array<float, 7> aResult{};
		int Lines = 0;
		const STextSizeProperties Props{&aResult[1], &aResult[2], &aResult[3], &aResult[4], &aResult[5], &Lines};
		aResult[0] = Text.TextWidth(12.0f, aText, Bytes, Wrap, Flags, Props);
		aResult[6] = static_cast<float>(Lines);
		return aResult;
	};
	const auto Compare = [&](int Bytes, float Wrap, int Flags) {
		Text.Text(0, 0, 12, aText);
		const auto Expected = Measure(Bytes, Wrap, Flags);
		const ITextRender::CScopedDrawCache Cache(Text);
		for(int i = 0; i < 3; ++i)
			EXPECT_EQ(Measure(Bytes, Wrap, Flags), Expected);
		EXPECT_EQ(Text.TextWidth(12.0f, aText, Bytes, Wrap, Flags), Expected[0]);
		return Expected;
	};

	const auto Full = Compare(-1, -1.0f, 0);
	EXPECT_GT(Full[0], 0.0f);
	EXPECT_GT(Compare(-1, 70.0f, 0)[6], Full[6]);
	EXPECT_LT(Compare(-1, 70.0f, TEXTFLAG_STOP_AT_END)[0], Full[0]);
	EXPECT_LT(Compare(6, -1.0f, 0)[0], Full[0]);
	aText[0] = 'W';
	Compare(-1, -1.0f, 0);
	UiGraphics()->MapScreen(0.25f, 1.5f, 800.25f, 601.5f);
	Compare(-1, -1.0f, 0);
	ASSERT_TRUE(Text.QmHasCustomFace("DejaVu Sans"));
	Text.SetFontPreviewFace("DejaVu Sans");
	Compare(-1, -1.0f, 0);
	Text.SetFontPreviewFace(nullptr);
	Compare(-1, -1.0f, 0);
}

TEST_F(QmSettingsTextRender, FontPreviewKeepsItsOwnCachedDraw)
{
	auto &Text = *m_Ui.TextRender();
	const ITextRender::CScopedDrawCache Cache(Text);
	m_Ui.MapScreen();
	ASSERT_TRUE(Text.QmHasCustomFace("DejaVu Sans"));
	Text.Text(8, 8, 12, "Sample");
	const auto DefaultBytes = UiGraphics()->m_BufferBytes;
	Text.SetFontPreviewFace("DejaVu Sans");
	Text.Text(8, 8, 12, "Sample");
	const auto PreviewBytes = UiGraphics()->m_BufferBytes;
	EXPECT_GT(PreviewBytes, DefaultBytes);
	Text.SetFontPreviewFace(nullptr);
	Text.Text(8, 8, 12, "Sample");
	EXPECT_EQ(UiGraphics()->m_BufferBytes, PreviewBytes);
}

TEST_F(QmSettingsTextRender, TextExSubmitsCurrentOutlineWithOrWithoutDrawCache)
{
	auto &Text = *m_Ui.TextRender();
	m_Ui.MapScreen();
	for(bool Cached : {false, true})
	{
		SCOPED_TRACE(Cached);
		const ITextRender::CScopedDrawCache Cache(Text, Cached);
		const auto Draw = [&] {
			CTextCursor Cursor;
			Cursor.m_FontSize = 13;
			Text.TextEx(&Cursor, "Outline");
		};
		const ColorRGBA Outline(0.2f, 0.5f, 0.8f, 0.4f);
		Text.TextOutlineColor(Outline);
		Draw();
		ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
		EXPECT_EQ(Graphics().m_vTextSubmissions.back().m_OutlineColor, Outline);
		const auto Bytes = Graphics().m_BufferBytes;
		Text.TextOutlineColor(Outline.WithAlpha(0.0f));
		Draw();
		EXPECT_EQ(Graphics().m_vTextSubmissions.back().m_OutlineColor, Outline.WithAlpha(0.0f));
		if(Cached)
			EXPECT_EQ(Graphics().m_BufferBytes, Bytes);
	}
}

TEST_F(QmSettingsTextRender, CachedTextUsesCurrentOutlineAndDrawAlpha)
{
	auto &Text = *m_Ui.TextRender();
	CCachedText Cached;
	Cached.Update(&Text, "1:23", 15);
	const ColorRGBA Outline(0.2f, 0.5f, 0.8f, 0.4f);
	Text.TextOutlineColor(Outline);
	Cached.Render(&Text, {10, 10}, {1, 1, 1, 0.5f});
	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	EXPECT_EQ(Graphics().m_vTextSubmissions.back().m_OutlineColor, Outline.WithAlpha(0.2f));
}

TEST_F(QmSettingsTextRender, CachedTimeRefreshesLayoutAtTheNewPixelScale)
{
	auto &Text = *m_Ui.TextRender();
	CCachedText Cached;
	m_Ui.Graphics()->MapScreen(0, 0, 960, 540);
	Cached.Update(&Text, "1:23", 13.75f);
	EXPECT_FLOAT_EQ(Cached.AlignedFontSize(), 13.5f);
	const auto Bytes = Graphics().m_BufferBytes;

	Text.SetRenderFlags(TEXT_RENDER_FLAG_ONE_TIME_USE);
	Cached.Update(&Text, "1:23", 13.75f);
	EXPECT_EQ(Graphics().m_BufferBytes, Bytes);

	m_Ui.Graphics()->MapScreen(0, 0, 1920, 1080);
	Cached.Update(&Text, "1:23", 13.75f);
	EXPECT_FLOAT_EQ(Cached.AlignedFontSize(), 13.0f);
	EXPECT_GT(Graphics().m_BufferBytes, Bytes);
}

TEST_F(QmSettingsTextRender, StreamedLabelRebuildsForProjectionAndLayoutFlags)
{
	// 两种投影应把同一请求字号量化到不同的逻辑字号。
	m_Ui.Graphics()->MapScreen(0, 0, 960, 540);
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	const CUIRect Rect{10, 10, 120, 22};
	constexpr float FontSize = 10.75f;
	bool Recreated = false;
	auto Prepare = [&] {
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, "Refresh rate", FontSize, TEXTALIGN_ML, {}, -1, nullptr, false, &Recreated);
	};
	Prepare();
	ASSERT_TRUE(Recreated);
	Prepare();
	ASSERT_FALSE(Recreated);
	const float FirstAlignedSize = Element.Rect(0)->m_Cursor.m_AlignedFontSize;
	UiGraphics()->MapScreen(0, 0, 1920, 1080);
	Prepare();
	EXPECT_TRUE(Recreated);
	const float ProjectedFontSize = Element.Rect(0)->m_Cursor.m_AlignedFontSize;
	EXPECT_NE(ProjectedFontSize, FirstAlignedSize);
	m_Ui.TextRender()->SetRenderFlags(TEXT_RENDER_FLAG_ONE_TIME_USE);
	Prepare();
	EXPECT_FALSE(Recreated);
	m_Ui.TextRender()->SetRenderFlags(TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | TEXT_RENDER_FLAG_QM_FLOAT_FONT_SIZE);
	Prepare();
	EXPECT_TRUE(Recreated);
	EXPECT_FLOAT_EQ(Element.Rect(0)->m_Cursor.m_AlignedFontSize, FontSize);
	m_Ui.TextRender()->SetRenderFlags(0);
	Prepare();
	EXPECT_TRUE(Recreated);
	EXPECT_FLOAT_EQ(Element.Rect(0)->m_Cursor.m_AlignedFontSize, ProjectedFontSize);
	m_Ui.Graphics()->MapScreen(0, 0, 960, 540);
	Prepare();
	EXPECT_TRUE(Recreated);
	EXPECT_FLOAT_EQ(Element.Rect(0)->m_Cursor.m_AlignedFontSize, FirstAlignedSize);
}

TEST_F(QmSettingsTextRender, PrewarmUsesMenuPixelsAndRestoresPerformanceGraphProjection)
{
	IGraphics &Graphics = *m_Ui.Graphics();
	Graphics.MapScreen(0, 0, 1920, 1080);
	const auto Original = Graphics.GetScreen();
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	const float Size = ui_token::page_title::FONT_SIZE;
	const char *pTitle = "设置";
	RunSettingsTextPlanMeasurement(&m_Ui, [&] {
		EXPECT_FLOAT_EQ(Graphics.GetScreen().Height(), m_Ui.Screen()->h);
		const float Width = m_Ui.TextRender()->TextWidth(Size, pTitle);
		const auto Group = ui_token::page_title::ResolveTitleGroup({0, 0, Width, 32}, Width);
		SLabelProperties Props;
		Props.m_EnableWidthCheck = false;
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Group.m_Text, pTitle, Size, TEXTALIGN_MC, Props, -1, nullptr, false);
	});
	EXPECT_EQ(Graphics.GetScreen().Size(), Original.Size());
	EXPECT_EQ(Graphics.GetScreen().m_TopLeft, Original.m_TopLeft);
	const auto &Cached = *Element.Rect(0);
	ASSERT_TRUE(Cached.m_UITextContainer.Valid());
	EXPECT_EQ(Cached.m_Cursor.m_LineCount, 1);
	m_Ui.MapScreen();
	EXPECT_EQ(Cached.m_TextLayout.m_PixelScale, Graphics.ScreenPixelScale());
	EXPECT_FLOAT_EQ(Cached.m_Cursor.m_LongestLineWidth, m_Ui.TextRender()->TextWidth(Size, pTitle));
}

TEST_F(QmSettingsTextRender, StreamedLabelRepositionsWithoutUploadingItsMeshAgain)
{
	m_Ui.MapScreen();
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	auto &Label = *Element.Rect(0);
	SLabelProperties Props;
	Props.m_EnableWidthCheck = false;
	const CUIRect First{5, 10, 160, 30};
	const CUIRect Second{10, 20, 260, 60};
	m_Ui.DoLabelStreamed(Label, &First, "Server", 12, TEXTALIGN_TL, Props);
	ASSERT_TRUE(Label.m_UITextContainer.Valid());
	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	const auto Original = Graphics().m_vTextSubmissions.back().m_Screen;
	const auto Bytes = Graphics().m_BufferBytes;
	const auto Handle = Label.m_UITextContainer;
	m_Ui.DoLabelStreamed(Label, &Second, "Server", 12, TEXTALIGN_BR, Props);
	EXPECT_TRUE(Handle.Valid());
	EXPECT_EQ(Graphics().m_BufferBytes, Bytes);
	const auto Moved = Graphics().m_vTextSubmissions.back().m_Screen;
	EXPECT_LT(Moved.x, Original.x);
	EXPECT_LT(Moved.y, Original.y);

	// 同一位置新建的标签应当提交相同的像素对齐结果。
	CUIElement Fresh;
	Fresh.Init(&m_Ui, 1);
	m_Ui.DoLabelStreamed(*Fresh.Rect(0), &Second, "Server", 12, TEXTALIGN_BR, Props);
	const auto &Expected = Graphics().m_vTextSubmissions.back().m_Screen;
	EXPECT_EQ(Moved.x, Expected.x);
	EXPECT_EQ(Moved.y, Expected.y);
}

TEST_F(QmSettingsTextRender, EqualLengthServerPrefixesMoveTheFollowingHighlight)
{
	m_Ui.MapScreen();
	m_Ui.TextRender()->SetCustomFace("DejaVu Sans");
	CUIElement Element;
	Element.Init(&m_Ui, 2);
	const CUIRect Rect{12, 24, 400, 25};
	SLabelProperties Props;
	Props.m_EnableWidthCheck = false;
	Props.m_StopAtEnd = true;
	Props.m_MaxWidth = Rect.w;
	const auto Draw = [&](const char *pName) {
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, pName, 16, TEXTALIGN_ML, Props, 2);
		m_Ui.DoLabelStreamed(*Element.Rect(1), &Rect, pName + 2, 16, TEXTALIGN_ML, Props, 5, &Element.Rect(0)->m_Cursor);
		return Element.Rect(1)->m_Cursor;
	};
	const auto Narrow = Draw("iiMatch");
	ASSERT_EQ(Narrow.m_CharCount, 7);
	const auto First = Element.Rect(1)->m_UITextContainer;
	const auto Wide = Draw("WWMatch");
	EXPECT_FALSE(First.Valid());
	EXPECT_EQ(Wide.m_GlyphCount, Narrow.m_GlyphCount);
	EXPECT_GT(Wide.m_X, Narrow.m_X);
	const auto Bytes = Graphics().m_BufferBytes;
	EXPECT_EQ(Draw("WWMatch"), Wide);
	EXPECT_EQ(Graphics().m_BufferBytes, Bytes);
	EXPECT_EQ(Draw("iiMatch"), Narrow);
}

TEST_F(QmSettingsTextRender, StreamedLabelReactsToLineSpacingAndFitPolicy)
{
	m_Ui.MapScreen();
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	const CUIRect Rect{0, 0, 70, 80};
	SLabelProperties Props;
	Props.m_EnableWidthCheck = false;
	auto Draw = [&] {
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, "WWWWWWWWWW\nWord", 18, TEXTALIGN_ML, Props);
		return Element.Rect(0)->m_Cursor;
	};
	const auto Original = Draw();
	ASSERT_EQ(Original.m_LineCount, 2);
	Props.m_LineSpacing = 4;
	const auto Spaced = Draw();
	EXPECT_GT(Spaced.m_Y, Original.m_Y);
	EXPECT_GT(Spaced.Height(), Original.Height());
	Props.m_EnableWidthCheck = true;
	const auto Fitted = Draw();
	EXPECT_LT(Fitted.m_FontSize, Spaced.m_FontSize);
	Props.m_MinimumFontSize = 17;
	const auto Limited = Draw();
	EXPECT_GE(Limited.m_FontSize, 17.0f);
	EXPECT_GT(Limited.m_FontSize, Fitted.m_FontSize);
}

TEST_F(QmSettingsTextRender, StreamedLabelRebuildsWhenEnteringAndLeavingFontPreview)
{
	m_Ui.MapScreen();
	auto &Text = *m_Ui.TextRender();
	ASSERT_TRUE(Text.QmHasCustomFace("DejaVu Sans"));
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	const CUIRect Rect{0, 0, 200, 20};
	auto Draw = [&] {
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, "Sample", 14, TEXTALIGN_ML);
		return Element.Rect(0)->m_UITextContainer;
	};
	const auto Original = Draw();
	ASSERT_TRUE(Original.Valid());
	Text.SetFontPreviewFace("DejaVu Sans");
	const auto Preview = Draw();
	EXPECT_FALSE(Original.Valid());
	EXPECT_TRUE(Preview.Valid());
	Draw();
	EXPECT_TRUE(Preview.Valid());
	Text.SetFontPreviewFace(nullptr);
	EXPECT_TRUE(Draw().Valid());
	EXPECT_FALSE(Preview.Valid());
}

TEST_F(QmSettingsTextRender, PartialUploadCannotBecomeAStreamedLabelHit)
{
	m_Ui.MapScreen();
	CUIElement Element;
	Element.Init(&m_Ui, 1);
	const CUIRect Rect{0, 0, 120, 20};
	const auto Prepare = [&] {
		m_Ui.DoLabelStreamed(*Element.Rect(0), &Rect, "Retry", 14, TEXTALIGN_ML, {}, -1, nullptr, false);
	};
	const auto Buffers = Graphics().m_Buffers.size();
	Graphics().m_FailBufferContainerCreate = true;
	Graphics().m_BufferObjectDeleteFailure = qm_ui_test::CRealUiTestGraphics::EDeleteFailure::ALLOCATION;
	EXPECT_THROW(Prepare(), std::bad_alloc);
	EXPECT_FALSE(Element.Rect(0)->m_UITextContainer.Valid());
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
	m_Ui.TextRender()->QmTextFrameEnd();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	Prepare();
	ASSERT_TRUE(Element.Rect(0)->m_UITextContainer.Valid());
	EXPECT_EQ(Element.Rect(0)->m_Cursor.m_GlyphCount, 5);
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers + 1);
}

TEST_F(QmSettingsTextRender, FailedCachedTimeDeletionIsRetriedAfterItsOwnerLeavesScope)
{
	m_Ui.MapScreen();
	const auto Buffers = Graphics().m_Buffers.size();
	const auto Containers = Graphics().m_Containers.size();
	{
		CCachedText Time;
		Time.Update(m_Ui.TextRender(), "1:23", 15);
		ASSERT_GT(Time.Width(), 0.f);
		ASSERT_EQ(Graphics().m_Containers.size(), Containers + 1);
		Graphics().m_FailBufferContainerDelete = true;
	}
	EXPECT_FALSE(Graphics().m_FailBufferContainerDelete);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers + 1);
	m_Ui.TextRender()->QmTextFrameEnd();
	EXPECT_EQ(Graphics().m_Buffers.size(), Buffers);
	EXPECT_EQ(Graphics().m_Containers.size(), Containers);
}
