// 公共内容声明、不可变行布局与输入回放；不复制页面行数或测量算法。
#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPersonalization.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/UiTokens.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
	std::vector<SSettingsContentRowDeclaration> ControlRows()
	{
		return {{"toggle", {}, 20.0f, 0.0f, 0.0f, 4.0f}, {"value", {}, 20.0f}};
	}
}

TEST(SettingsContentLayout, DeclarationDoesNotExecuteControlInputOrDrawing)
{
	std::vector<SSettingsContentRowDeclaration> vRows;
	int Executions = 0;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		if(Flow.Control("toggle", 20, Row))
			++Executions;
		Flow.Space(4);
		Flow.Text("help", "A description", 40, 10, [&](const char *, float, float) { ++Executions; return 10.0f; }, [&](const CUIRect &, const char *) { ++Executions; }, 0.0f, 4.0f);
	}
	ASSERT_EQ(vRows.size(), 2u);
	EXPECT_EQ(Executions, 0);
	EXPECT_EQ(vRows[0].m_Id, "toggle");
	EXPECT_FLOAT_EQ(vRows[0].m_Spacing, 4);
	EXPECT_EQ(vRows[1].m_Text, "A description");
}

TEST(SettingsContentLayout, RowGapSeparatesFastPracticeToggleAndValueRows)
{
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(1200.0f);
	EXPECT_FLOAT_EQ(Metrics.m_LineHeight, 20.0f);
	EXPECT_FLOAT_EQ(Metrics.m_LineSpacing, 5.0f);

	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 1200, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("fast-practice-show-main-world", Metrics.m_LineHeight, Row);
		Flow.Control("fast-practice-main-world-alpha", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing));
		Flow.Control("fast-practice-timer", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing));
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 1200.0f, 1, {});
	const auto *pToggle = pLayout->Find("fast-practice-show-main-world");
	const auto *pValue = pLayout->Find("fast-practice-main-world-alpha");
	const auto *pTimer = pLayout->Find("fast-practice-timer");
	ASSERT_NE(pToggle, nullptr);
	ASSERT_NE(pValue, nullptr);
	ASSERT_NE(pTimer, nullptr);
	EXPECT_FLOAT_EQ(pValue->m_Rect.y - (pToggle->m_Rect.y + pToggle->m_Rect.h), Metrics.m_LineSpacing);
	EXPECT_FLOAT_EQ(pTimer->m_Rect.y - (pValue->m_Rect.y + pValue->m_Rect.h), Metrics.m_LineSpacing);
}

TEST(SettingsContentLayout, DefaultRowSpacingSeparatesOmittedRowSpacing)
{
	constexpr float DefaultGap = 6.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("first", 20, Row);
		Flow.Control("second", 20, Row);
		Flow.MeasuredControl("third", "multiline", 20, 10, 0, 0, 0, Row, {});
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFirst = pLayout->Find("first");
	const auto *pSecond = pLayout->Find("second");
	const auto *pThird = pLayout->Find("third");
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	ASSERT_NE(pThird, nullptr);
	EXPECT_FLOAT_EQ(pFirst->m_Rect.y, 0);
	EXPECT_FLOAT_EQ(pSecond->m_Rect.y, 20 + DefaultGap);
	EXPECT_FLOAT_EQ(pThird->m_Rect.y, pSecond->m_Rect.y + pSecond->m_Rect.h + DefaultGap);
}

TEST(SettingsContentLayout, TextRowsUseDefaultLeadingSpacing)
{
	constexpr float DefaultGap = 6.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("first", 20, Row);
		Flow.Text("help", "A description", 0, 10, {}, [](const CUIRect &, const char *) {});
		Flow.TextColumns("columns", "label", "value", 10, 20, 0.5f, 4, {}, [](const CUIRect &, const char *) {});
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFirst = pLayout->Find("first");
	const auto *pHelp = pLayout->Find("help");
	const auto *pColumns = pLayout->Find("columns");
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pHelp, nullptr);
	ASSERT_NE(pColumns, nullptr);
	EXPECT_FLOAT_EQ(pFirst->m_Declaration.m_Spacing, DefaultGap);
	EXPECT_FLOAT_EQ(pHelp->m_Rect.y, pFirst->m_Rect.y + pFirst->m_Rect.h + DefaultGap);
	EXPECT_FLOAT_EQ(pColumns->m_Rect.y, pHelp->m_Rect.y + pHelp->m_Rect.h + DefaultGap);
}

TEST(SettingsContentLayout, ExplicitSpacingDoesNotStackWithExistingTrailingGap)
{
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("first", 20, Row);
		Flow.Space(4);
		Flow.Control("second", 20, Row, 6);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFirst = pLayout->Find("first");
	const auto *pSecond = pLayout->Find("second");
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	EXPECT_FLOAT_EQ(pSecond->m_Rect.y - (pFirst->m_Rect.y + pFirst->m_Rect.h), 6);
}

TEST(SettingsContentLayout, RevealFirstRowAutoSpacingDoesNotStackWithPreviousRow)
{
	constexpr float DefaultGap = 6.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("fold", 20, Row);
		const auto Reveal = Flow.BeginReveal(1.0f, "group");
		Flow.Control("detail", 20, Row);
		Flow.EndReveal(Reveal);
		Flow.Control("below", 20, Row);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFold = pLayout->Find("fold");
	const auto *pDetail = pLayout->Find("detail");
	const auto *pBelow = pLayout->Find("below");
	ASSERT_NE(pFold, nullptr);
	ASSERT_NE(pDetail, nullptr);
	ASSERT_NE(pBelow, nullptr);
	EXPECT_FLOAT_EQ(pDetail->m_Rect.y - (pFold->m_Rect.y + pFold->m_Rect.h), DefaultGap);
	EXPECT_FLOAT_EQ(pBelow->m_Rect.y - (pDetail->m_Rect.y + pDetail->m_Rect.h), DefaultGap);
}

TEST(SettingsContentLayout, RevealFirstRowPreservesExplicitSectionGap)
{
	constexpr float DefaultGap = 6.0f;
	constexpr float SectionGap = 12.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("fold", 20, Row);
		const auto Reveal = Flow.BeginReveal(1.0f, "group", 0.0f, DefaultGap);
		Flow.Control("detail", 20, Row, SectionGap);
		Flow.EndReveal(Reveal);
		Flow.Control("below", 20, Row);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFold = pLayout->Find("fold");
	const auto *pDetail = pLayout->Find("detail");
	const auto *pBelow = pLayout->Find("below");
	ASSERT_NE(pFold, nullptr);
	ASSERT_NE(pDetail, nullptr);
	ASSERT_NE(pBelow, nullptr);
	EXPECT_FLOAT_EQ(pDetail->m_Rect.y - (pFold->m_Rect.y + pFold->m_Rect.h), SectionGap);
	EXPECT_FLOAT_EQ(pBelow->m_Rect.y - (pDetail->m_Rect.y + pDetail->m_Rect.h), DefaultGap);
}

TEST(SettingsContentLayout, RevealAtDeclarationEndDoesNotContributeTrailingGap)
{
	constexpr float DefaultGap = 6.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("fold", 20, Row);
		// 模拟父行在从属组出现前已经预留的尾距，收起后不应留在卡片末尾。
		Flow.Space(DefaultGap);
		const auto Reveal = Flow.BeginReveal(1.0f, "group", 0.0f, DefaultGap);
		Flow.Control("detail", 20, Row);
		Flow.EndReveal(Reveal);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFold = pLayout->Find("fold");
	const auto *pDetail = pLayout->Find("detail");
	ASSERT_NE(pFold, nullptr);
	ASSERT_NE(pDetail, nullptr);
	EXPECT_FLOAT_EQ(pLayout->Height(), pFold->m_Rect.h + DefaultGap + pDetail->m_Rect.h);
}

TEST(SettingsContentLayout, DeclaredContentWithoutExplicitSpacingUsesBaseGap)
{
	const float Gap = qm_settings_content::ResolveSettingsCardRowSpacing(-1.0f);
	EXPECT_FLOAT_EQ(Gap, ui_token::settings::ROW_GAP);
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = Gap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("first", 20, Row);
		Flow.Control("second", 20, Row);
	}
	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pFirst = pLayout->Find("first");
	const auto *pSecond = pLayout->Find("second");
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	EXPECT_FLOAT_EQ(pSecond->m_Rect.y - (pFirst->m_Rect.y + pFirst->m_Rect.h), Gap);
}

TEST(SettingsContentLayout, NoteRowDeclaresLeadingGapAndLeavesTrailingToNextRow)
{
	constexpr float DefaultGap = 6.0f;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("row", 20, Row);
		qm_settings_row::NoteRow(Flow, "note", "status", 0, 10, [](const char *, float, float) { return 10.0f; }, [](const CUIRect &, const char *) {}, 10.0f);
		Flow.Control("below", 20, Row);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pRow = pLayout->Find("row");
	const auto *pNote = pLayout->Find("note");
	const auto *pBelow = pLayout->Find("below");
	ASSERT_NE(pRow, nullptr);
	ASSERT_NE(pNote, nullptr);
	ASSERT_NE(pBelow, nullptr);
	EXPECT_FLOAT_EQ(pNote->m_Rect.y - (pRow->m_Rect.y + pRow->m_Rect.h), DefaultGap);
	EXPECT_FLOAT_EQ(pBelow->m_Rect.y - (pNote->m_Rect.y + pNote->m_Rect.h), DefaultGap);
}

TEST(SettingsContentLayout, InputGrowthPublishesFinalLayoutInTheSameFrame)
{
	CSettingsContentLayoutCache Cache;
	auto vRows = ControlRows();
	const auto pBefore = Cache.Resolve(vRows, 320, 1, {});
	std::shared_ptr<const CSettingsContentLayout> pFinal;
	CUIRect InputRow{};
	const bool Changed = ExecuteSettingsContentInputThenResolve(pBefore, {10, 30, 320, pBefore->Height()}, [&](const CSettingsContentLayout &Layout, CUIRect Content) {
			CSettingsContentLayoutScope Scope(Layout, ESettingsContentPass::INPUT);
			CSettingsContentLayoutFlow Flow(Content);
			ASSERT_TRUE(Flow.Control("toggle", 20, InputRow));
			vRows.push_back({"advanced", {}, 40});
			CUIRect Added{};
			EXPECT_FALSE(Flow.Control("advanced", 40, Added)); }, [&](float Width) { pFinal = Cache.Resolve(vRows, Width, 1, {}); return pFinal; });
	ASSERT_TRUE(Changed);
	ASSERT_NE(pFinal, pBefore);
	EXPECT_FLOAT_EQ(InputRow.y, 30);
	EXPECT_GT(pFinal->Height(), pBefore->Height());
	EXPECT_EQ(pBefore->Find("advanced"), nullptr);
	CUIRect DrawContent{10, 30, 320, pFinal->Height()}, DrawRow{};
	CSettingsContentLayoutScope Scope(*pFinal, ESettingsContentPass::DRAW);
	CSettingsContentLayoutFlow Flow(DrawContent);
	ASSERT_TRUE(Flow.Control("advanced", 999, DrawRow));
	EXPECT_FLOAT_EQ(DrawRow.h, 40); // 绘制消费不可变结果，不重新计算传入高度。
	EXPECT_FLOAT_EQ(DrawContent.y - 30, pFinal->Height());
}

TEST(SettingsContentLayout, InputShrinkAndRestorePreserveEarlierImmutableSnapshots)
{
	CSettingsContentLayoutCache Cache;
	auto vRows = ControlRows();
	const auto pFull = Cache.Resolve(vRows, 320, 1, {});
	std::shared_ptr<const CSettingsContentLayout> pEmpty;
	EXPECT_TRUE(ExecuteSettingsContentInputThenResolve(pFull, {0, 0, 320, pFull->Height()}, [&](const auto &, auto) { vRows.clear(); }, [&](float Width) { pEmpty = Cache.Resolve(vRows, Width, 1, {}); return pEmpty; }));
	ASSERT_NE(pEmpty, nullptr);
	EXPECT_FLOAT_EQ(pEmpty->Height(), 0);
	EXPECT_NE(pFull->Find("value"), nullptr);
	vRows = ControlRows();
	const auto pRestored = Cache.Resolve(vRows, 320, 1, {});
	EXPECT_FLOAT_EQ(pRestored->Height(), pFull->Height());
	EXPECT_FLOAT_EQ(pEmpty->Height(), 0);
}

TEST(SettingsContentLayout, UnchangedDeclarationsReuseTheSameLayoutWithoutTextMeasurement)
{
	CSettingsContentLayoutCache Cache;
	const std::vector<SSettingsContentRowDeclaration> vRows{{"help", "Long description", 10, 10, 40, 4, true}};
	int Calls = 0;
	const auto Measure = [&](const char *, float, float) { ++Calls; return 24.0f; };
	const auto pLayout = Cache.Resolve(vRows, 320, 1, Measure);
	for(int Frame = 0; Frame < 20; ++Frame)
		EXPECT_EQ(Cache.Resolve(vRows, 320, 1, Measure), pLayout);
	EXPECT_EQ(Calls, 1);
}

TEST(SettingsContentLayout, RevealAnimationRepositionsTextWithoutMeasuringItAgain)
{
	CSettingsContentLayoutCache Cache;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 240, 0};
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		const auto Reveal = Flow.BeginReveal(0.25f, "group", 12);
		Flow.Text("help", "Description", 8, 10, {}, {});
		Flow.EndReveal(Reveal);
		Flow.TextColumns("details", "Name", "Value", 10, 0, 0.5f, 4, {}, {});
	}
	int Calls = 0;
	const auto Measure = [&](const char *, float, float) {
		++Calls;
		return 40.0f;
	};
	const STextContainerLayout Layout{};
	const auto pFirst = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	ASSERT_EQ(Calls, 3);
	ASSERT_NE(pFirst->Find("details"), nullptr);
	EXPECT_FLOAT_EQ(pFirst->Find("details")->m_Rect.y, 10);
	vRows.front().m_Progress = 0.75f;
	const auto pNext = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	ASSERT_NE(pNext, pFirst);
	ASSERT_NE(pNext->Find("details"), nullptr);
	EXPECT_FLOAT_EQ(pNext->Find("details")->m_Rect.y, 30);
	EXPECT_FLOAT_EQ(pFirst->Find("details")->m_Rect.y, 10);
	EXPECT_EQ(Calls, 3);

	vRows.back().m_SecondaryText = "Other";
	const auto pChanged = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	EXPECT_EQ(Calls, 5);
	ASSERT_NE(pChanged->Find("details"), nullptr);
	EXPECT_EQ(pChanged->Find("details")->m_Declaration.m_SecondaryText, "Other");
	vRows.front().m_Indent = 20;
	const auto pIndented = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	EXPECT_EQ(Calls, 6);
	ASSERT_NE(pIndented->Find("help"), nullptr);
	EXPECT_FLOAT_EQ(pIndented->Find("help")->m_Rect.w, 212);
}

TEST(SettingsContentLayout, ReusedControlHeightTracksTextWidthAndFontEnvironment)
{
	CSettingsContentLayoutCache Cache;
	std::vector<SSettingsContentRowDeclaration> vRows{{"group", {}}, {"input", "Text", 10, 12, 16, 0, true, true}, {"below", {}, 20}};
	vRows.front().m_RevealEnd = 2;
	vRows.front().m_Indent = 8;
	std::vector<float> vWidths;
	const auto MeasureControl = [&](const SSettingsContentRowDeclaration &, float Width) {
		vWidths.push_back(Width);
		return 32.0f;
	};
	STextContainerLayout Layout{};
	Layout.m_PixelScale = vec2(1, 1);
	const auto Resolve = [&](float Width = 200, uint64_t Revision = 1) {
		return Cache.Resolve(vRows, Width, Revision, {}, MeasureControl, Layout);
	};
	const auto pOriginal = Resolve();
	vRows.back().m_MinimumHeight = 30;
	const auto pTaller = Resolve();
	EXPECT_GT(pTaller->Height(), pOriginal->Height());
	ASSERT_EQ(vWidths.size(), 1u);
	EXPECT_FLOAT_EQ(vWidths.back(), 176);
	vRows.front().m_Indent = 24;
	const auto pIndented = Resolve();
	ASSERT_EQ(vWidths.size(), 2u);
	EXPECT_FLOAT_EQ(vWidths.back(), 160);
	ASSERT_NE(pIndented->Find("input"), nullptr);
	EXPECT_FLOAT_EQ(pIndented->Find("input")->m_Rect.w, 176);
	vRows[1].m_TextHorizontalInset = 7;
	Resolve();
	EXPECT_EQ(vWidths.size(), 3u);
	Layout.m_PixelScale = vec2(2, 2);
	Resolve();
	EXPECT_EQ(vWidths.size(), 4u);
	Resolve(200, 2);
	Resolve(240, 2);
	ASSERT_EQ(vWidths.size(), 6u);
	EXPECT_FLOAT_EQ(vWidths.back(), 200);
}

TEST(SettingsContentLayout, NonFiniteMeasurementDoesNotPersistAcrossReflow)
{
	CSettingsContentLayoutCache Cache;
	std::vector<SSettingsContentRowDeclaration> vRows{{"note", "Description", 10, 10, 0, 0, true}, {"below", {}, 20}};
	int Calls = 0;
	const auto Measure = [&](const char *, float, float) {
		return ++Calls == 1 ? std::numeric_limits<float>::quiet_NaN() : 40.0f;
	};
	const STextContainerLayout Layout{};
	const auto pFallback = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	EXPECT_FLOAT_EQ(pFallback->Height(), 30);
	vRows.back().m_MinimumHeight = 30;
	const auto pRetried = Cache.Resolve(vRows, 240, 1, Measure, {}, Layout);
	EXPECT_EQ(Calls, 2);
	EXPECT_FLOAT_EQ(pRetried->Height(), 70);
}

TEST(SettingsContentLayout, ControlMeasurementBecomingAvailableReplacesTheFallback)
{
	CSettingsContentLayoutCache Cache;
	const std::vector<SSettingsContentRowDeclaration> vRows{{"input", "Text", 10, 12, 16, 0, true, true}};
	const STextContainerLayout Layout{};
	const auto MeasureText = [](const char *, float, float) { return 16.0f; };
	const auto MeasureControl = [](const SSettingsContentRowDeclaration &, float) { return 40.0f; };
	EXPECT_FLOAT_EQ(Cache.Resolve(vRows, 240, 1, MeasureText, {}, Layout)->Height(), 16);
	EXPECT_FLOAT_EQ(Cache.Resolve(vRows, 240, 1, MeasureText, MeasureControl, Layout)->Height(), 40);
	EXPECT_FLOAT_EQ(Cache.Resolve(vRows, 240, 1, {}, {}, Layout)->Height(), 10);
}

TEST(SettingsContentLayout, ChangingOneCardKeepsStableNeighborMeasurementsCached)
{
	CSettingsContentLayoutCache Dynamic, Neighbor;
	const std::vector<SSettingsContentRowDeclaration> vNeighbor{{"help", "Stable text", 10, 10, 0, 0, true}};
	int NeighborMeasures = 0;
	const auto Measure = [&](const char *, float, float) { ++NeighborMeasures; return 12.0f; };
	const auto pNeighbor = Neighbor.Resolve(vNeighbor, 320, 1, Measure);
	auto vDynamic = ControlRows();
	const auto pOld = Dynamic.Resolve(vDynamic, 320, 1, {});
	vDynamic.push_back({"diagnostic", {}, 30});
	EXPECT_NE(Dynamic.Resolve(vDynamic, 320, 1, {}), pOld);
	EXPECT_EQ(Neighbor.Resolve(vNeighbor, 320, 1, Measure), pNeighbor);
	EXPECT_EQ(NeighborMeasures, 1);
}

TEST(SettingsContentLayout, EqualLengthDifferentTextInvalidatesWithoutManualRevision)
{
	CSettingsContentLayoutCache Cache;
	std::vector<SSettingsContentRowDeclaration> vRows{{"help", "WWW", 10, 10, 0, 0, true}};
	std::vector<std::string> vMeasured;
	const auto Measure = [&](const char *pText, float, float) { vMeasured.emplace_back(pText); return 12.0f; };
	const auto pWide = Cache.Resolve(vRows, 100, 1, Measure);
	vRows[0].m_Text = "iii";
	EXPECT_NE(Cache.Resolve(vRows, 100, 1, Measure), pWide);
	ASSERT_EQ(vMeasured.size(), 2u);
	EXPECT_EQ(vMeasured[1], "iii");
}

TEST(SettingsContentLayout, WidthFontAndVisibleRowsEachInvalidateTheLayout)
{
	CSettingsContentLayoutCache Cache;
	auto vRows = ControlRows();
	const auto pInitial = Cache.Resolve(vRows, 320, 1, {});
	const auto pNarrow = Cache.Resolve(vRows, 120, 1, {});
	EXPECT_NE(pInitial, pNarrow);
	const auto pFont = Cache.Resolve(vRows, 120, 2, {});
	EXPECT_NE(pFont, pNarrow);
	vRows.pop_back();
	const auto pRemoved = Cache.Resolve(vRows, 120, 2, {});
	EXPECT_NE(pRemoved, pFont);
	EXPECT_LT(pRemoved->Height(), pFont->Height());
	EXPECT_EQ(pFont->Rows().size(), 2u);
}

TEST(SettingsContentLayout, TextDrawingUsesThePublishedTextAndTranslatedRowOrigin)
{
	CSettingsContentLayoutCache Cache;
	const std::vector<SSettingsContentRowDeclaration> vRows{{"help", "Published text", 10, 10, 20, 4, true}};
	const auto pLayout = Cache.Resolve(vRows, 200, 1, [](const char *, float, float) { return 12.0f; });
	CUIRect Content{80, 100, 200, 1};
	CUIRect Submitted{};
	std::string Text;
	CSettingsContentLayoutScope Scope(*pLayout, ESettingsContentPass::DRAW);
	CSettingsContentLayoutFlow Flow(Content);
	Flow.Text("help", "Changed during draw", 999, 999, [](const char *, float, float) -> float { ADD_FAILURE() << "draw must not measure"; return 999; }, [&](const CUIRect &Row, const char *pText) { Submitted = Row; Text = pText; });
	EXPECT_EQ(Text, "Published text");
	EXPECT_FLOAT_EQ(Submitted.x, 100);
	EXPECT_FLOAT_EQ(Submitted.y, 100);
	EXPECT_FLOAT_EQ(Submitted.h, 12);
	EXPECT_FLOAT_EQ(Content.y - 100, pLayout->Height());
}

TEST(SettingsContentLayout, EmptyLayoutDoesNotRunInputWithoutASnapshot)
{
	int Calls = 0;
	EXPECT_FALSE(ExecuteSettingsContentInputThenResolve({}, {}, [&](const auto &, auto) { ++Calls; }, [&](float) { ++Calls; return std::shared_ptr<const CSettingsContentLayout>{}; }));
	EXPECT_EQ(Calls, 0);
}

TEST(SettingsContentLayout, ChainedContentHelpersReplayFromTheSameCardOrigin)
{
	const auto Helpers = [](CUIRect &Content, CUIRect &First, CUIRect &Second) {
		{
			CSettingsContentLayoutFlow Prefix(Content);
			Prefix.Control("prefix", 20, First);
			Prefix.Space(4);
		}
		CSettingsContentLayoutFlow Body(Content);
		Body.Control("body", 30, Second);
	};
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{80, 100, 200, 0}, First{}, Second{};
	{
		CSettingsContentLayoutScope Scope(vRows);
		Helpers(Content, First, Second);
	}
	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 200, 1, {});
	for(const auto Pass : {ESettingsContentPass::INPUT, ESettingsContentPass::DRAW})
	{
		Content = {80, 100, 200, pLayout->Height()};
		CSettingsContentLayoutScope Scope(*pLayout, Pass);
		Helpers(Content, First, Second);
		EXPECT_FLOAT_EQ(First.y, 100);
		EXPECT_FLOAT_EQ(Second.y, 124);
		EXPECT_FLOAT_EQ(Content.y, 154);
		EXPECT_FLOAT_EQ(Content.h, 0);
	}
}

TEST(SettingsContentLayout, BetweenRowSpacingHasNoLeadingOrTrailingGap)
{
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 100}, Row{};
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("first", 20, Row, 4);
		Flow.Control("second", 20, Row, 4);
	}
	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320, 1, {});
	EXPECT_FLOAT_EQ(pLayout->Find("first")->m_Rect.y, 0);
	EXPECT_FLOAT_EQ(pLayout->Find("second")->m_Rect.y, 24);
	EXPECT_FLOAT_EQ(pLayout->Height(), 44);
	CSettingsContentLayoutFlow Legacy(Content);
	Legacy.Control("first", 20, Row, 4);
	Legacy.Control("second", 20, Row, 4);
	EXPECT_FLOAT_EQ(Content.y, pLayout->Height());
}

TEST(SettingsContentLayout, TextMinimumHeightIsPreservedUntilWrappedTextExceedsIt)
{
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 100};
	int DrawCalls = 0;
	const auto Measure = [](const char *, float Width, float) { return Width < 100 ? 60.0f : 10.0f; };
	const auto Draw = [&](const CUIRect &Row, const char *) { ++DrawCalls; EXPECT_FLOAT_EQ(Row.h, 40); };
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Text("status", "Message", 0, 10, Measure, Draw, 40);
	}
	EXPECT_EQ(DrawCalls, 0);
	CSettingsContentLayoutCache Cache;
	EXPECT_FLOAT_EQ(Cache.Resolve(vRows, 320, 1, Measure)->Height(), 40);
	EXPECT_FLOAT_EQ(Cache.Resolve(vRows, 80, 1, Measure)->Height(), 60);
	CSettingsContentLayoutFlow Legacy(Content);
	Legacy.Text("status", "Message", 0, 10, Measure, Draw, 40);
	EXPECT_EQ(DrawCalls, 1);
	EXPECT_FLOAT_EQ(Content.y, 40);
}

TEST(SettingsContentLayout, MultilineControlCachesTextMetricsAndPublishesTheFullRow)
{
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 200, 0}, Row{};
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		EXPECT_FALSE(Flow.MeasuredControl("words", "Original words", 20, 10, 80, 2, 2, Row, {}));
	}
	CSettingsContentLayoutCache Cache;
	int Measures = 0;
	const auto Measure = [&](const SSettingsContentRowDeclaration &Declaration, float Width) {
		++Measures;
		EXPECT_FLOAT_EQ(Width, 120);
		EXPECT_FLOAT_EQ(Declaration.m_TextLineSpacing, 2);
		EXPECT_FLOAT_EQ(Declaration.m_TextPadding, 2);
		return 40.0f;
	};
	const auto pOriginal = Cache.Resolve(vRows, 200, 1, {}, Measure);
	EXPECT_EQ(Cache.Resolve(vRows, 200, 1, {}, Measure), pOriginal);
	EXPECT_EQ(Measures, 1);
	EXPECT_FLOAT_EQ(pOriginal->Find("words")->m_Rect.x, 0);
	EXPECT_FLOAT_EQ(pOriginal->Find("words")->m_Rect.w, 200);
	vRows[0].m_Text = "Changed words";
	const auto pChanged = Cache.Resolve(vRows, 200, 1, {}, Measure);
	EXPECT_NE(pChanged, pOriginal);
	EXPECT_EQ(Measures, 2);
	EXPECT_EQ(pOriginal->Find("words")->m_Declaration.m_Text, "Original words");
	Content = {50, 100, 200, 40};
	CSettingsContentLayoutScope Scope(*pChanged, ESettingsContentPass::DRAW);
	CSettingsContentLayoutFlow Flow(Content);
	ASSERT_TRUE(Flow.MeasuredControl("words", "Draw must not measure", 999, 999, 0, 0, 0, Row, [&](const auto &, float) { ADD_FAILURE(); return 999.0f; }));
	EXPECT_FLOAT_EQ(Row.x, 50);
	EXPECT_FLOAT_EQ(Row.y, 100);
	EXPECT_FLOAT_EQ(Row.w, 200);
	EXPECT_FLOAT_EQ(Row.h, 40);
	EXPECT_EQ(Measures, 2);
}

namespace
{
	// 折叠行的行高与行距：分割线在行上方额外占「行距 + 1px + 行距」。
	SSettingsContentMetrics PersonalizationMetrics()
	{
		SSettingsContentMetrics Metrics;
		Metrics.m_LineHeight = 20.0f;
		Metrics.m_LineSpacing = 4.0f;
		Metrics.m_SmallSize = 10.0f;
		return Metrics;
	}

	class CPersonalizationCard
	{
		CSettingsPersonalizationState &m_State;
		const char *m_pStableId;
		CSettingsContentLayoutCache m_Cache;

		void Content(CUIRect &Rect, bool Clicked, bool ReadOnly)
		{
			CSettingsContentLayoutFlow Flow(Rect);
			CUIRect Row;
			Flow.Control("basic", 20, Row);
			Flow.Space(4);
			if(SettingsPersonalizationSection(m_State, Rect, m_pStableId, PersonalizationMetrics(), ReadOnly,
				   [&](const void *pId, const CUIRect &, bool, bool) {
					   m_pButtonId = pId;
					   ++m_ButtonCalls;
					   return Clicked;
				   }))
			{
				if(Flow.Control("detail", 30, Row) && Flow.Input())
					++m_DetailInputs;
			}
		}

	public:
		int m_ButtonCalls = 0;
		int m_DetailInputs = 0;
		const void *m_pButtonId = nullptr;

		CPersonalizationCard(CSettingsPersonalizationState &State, const char *pStableId) : m_State(State), m_pStableId(pStableId) {}

		std::shared_ptr<const CSettingsContentLayout> Resolve()
		{
			std::vector<SSettingsContentRowDeclaration> vRows;
			{
				CSettingsContentLayoutScope Scope(vRows);
				CUIRect Rect{0, 0, 320, 0};
				Content(Rect, true, false);
			}
			return m_Cache.Resolve(vRows, 320, 0, {});
		}

		void Replay(const CSettingsContentLayout &Layout, ESettingsContentPass Pass, bool Clicked, bool ReadOnly = false)
		{
			CSettingsContentLayoutScope Scope(Layout, Pass);
			CUIRect Rect{0, 0, Layout.Width(), Layout.Height()};
			Content(Rect, Clicked, ReadOnly);
		}
	};
}

TEST(SettingsPersonalization, NewCardsAreCollapsedAndDeclarationDoesNotProcessInput)
{
	CSettingsPersonalizationState State;
	CPersonalizationCard Card(State, "card-a");
	const auto pLayout = Card.Resolve();
	EXPECT_FALSE(State.Expanded("card-a"));
	EXPECT_FALSE(State.Expanded("card-b"));
	EXPECT_NE(pLayout->Find("basic"), nullptr);
	EXPECT_NE(pLayout->Find("personalization"), nullptr);
	EXPECT_EQ(pLayout->Find("detail"), nullptr);
	// 20（基础行）+ 4（折叠行前的一档行距；折叠行不再画分割线，所以没有「行距 + 1px + 行距」占位）
	// + 20（折叠行）+ 4（行后间距）
	EXPECT_FLOAT_EQ(pLayout->Height(), 48);
	EXPECT_EQ(Card.m_ButtonCalls, 0);
	EXPECT_EQ(Card.m_DetailInputs, 0);
}

TEST(SettingsPersonalization, RowKeepsOneLineGapOnBothSides)
{
	// 个性调整前后各保留一个标准行距：上一行只声明了行高、展开内容又自带行前间距时都不能缺或多。
	CSettingsPersonalizationState State;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0};
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		CUIRect Row;
		Flow.Control("basic", 20, Row);
		SettingsPersonalizationSection(State, Content, "card-gap", PersonalizationMetrics(), false, [](const void *, const CUIRect &, bool, bool) { return false; });
		Flow.Control("detail", 20, Row, 4);
	}
	ASSERT_EQ(vRows.size(), 3u);
	EXPECT_FLOAT_EQ(vRows[0].m_Spacing, 4); // 折叠行前只留一档行距（不画分割线）
	EXPECT_FLOAT_EQ(vRows[1].m_Spacing, 4); // 行后间距不能叠成两倍
}

TEST(SettingsPersonalization, ExistingSectionGapIsNotReducedToTheLineGap)
{
	// 上一段自己留了更大的分段间距时，个性调整只补不足，不把它压回标准行距。
	CSettingsPersonalizationState State;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0};
	{
		CSettingsContentLayoutScope Scope(vRows);
		CSettingsContentLayoutFlow Flow(Content);
		CUIRect Row;
		Flow.Control("basic", 20, Row);
		Flow.Space(16);
		SettingsPersonalizationSection(State, Content, "card-section-gap", PersonalizationMetrics(), false, [](const void *, const CUIRect &, bool, bool) { return false; });
	}
	ASSERT_EQ(vRows.size(), 2u);
	EXPECT_FLOAT_EQ(vRows[0].m_Spacing, 16);
	EXPECT_FLOAT_EQ(vRows[1].m_Spacing, 4);
}

TEST(SettingsPersonalization, ToggleRebuildsHeightWithoutProcessingHiddenControls)
{
	CSettingsPersonalizationState State;
	CPersonalizationCard Card(State, "card-a");
	const auto pClosed = Card.Resolve();
	std::shared_ptr<const CSettingsContentLayout> pOpened;
	EXPECT_TRUE(ExecuteSettingsContentInputThenResolve(pClosed, {}, [&](const auto &Layout, auto) { Card.Replay(Layout, ESettingsContentPass::INPUT, true); }, [&](float) { pOpened = Card.Resolve(); return pOpened; }));
	ASSERT_NE(pOpened, nullptr);
	EXPECT_TRUE(State.Expanded("card-a"));
	EXPECT_NE(pOpened->Find("detail"), nullptr);
	EXPECT_FLOAT_EQ(pOpened->Height(), 78);
	EXPECT_EQ(Card.m_DetailInputs, 0);
	Card.Replay(*pOpened, ESettingsContentPass::INPUT, false);
	EXPECT_EQ(Card.m_DetailInputs, 1);
	Card.Replay(*pOpened, ESettingsContentPass::INPUT, true);
	const auto pClosedAgain = Card.Resolve();
	EXPECT_FALSE(State.Expanded("card-a"));
	EXPECT_EQ(pClosedAgain->Find("detail"), nullptr);
	EXPECT_FLOAT_EQ(pClosedAgain->Height(), pClosed->Height());
	EXPECT_EQ(Card.m_DetailInputs, 1);
	Card.Replay(*pClosedAgain, ESettingsContentPass::INPUT, true);
	EXPECT_TRUE(State.Expanded("card-a"));
	EXPECT_FLOAT_EQ(Card.Resolve()->Height(), pOpened->Height());
}

TEST(SettingsPersonalization, SameCardSharesStateAcrossPagesAndOtherCardsStayCollapsed)
{
	CSettingsPersonalizationState State;
	CPersonalizationCard Page(State, "card-a"), Search(State, "card-a"), Other(State, "card-b");
	Page.Replay(*Page.Resolve(), ESettingsContentPass::INPUT, true);
	const auto pSearch = Search.Resolve();
	EXPECT_NE(pSearch->Find("detail"), nullptr);
	EXPECT_EQ(Other.Resolve()->Find("detail"), nullptr);
	Search.Replay(*pSearch, ESettingsContentPass::INPUT, true);
	EXPECT_EQ(Page.m_pButtonId, Search.m_pButtonId);
	EXPECT_EQ(Page.Resolve()->Find("detail"), nullptr);
	EXPECT_FALSE(State.Expanded("card-b"));
}

TEST(SettingsPersonalization, DrawAndReadOnlyInputCannotChangeExpansion)
{
	CSettingsPersonalizationState State;
	CPersonalizationCard Card(State, "card-a");
	const auto pClosed = Card.Resolve();
	Card.Replay(*pClosed, ESettingsContentPass::DRAW, true);
	EXPECT_FALSE(State.Expanded("card-a"));
	Card.Replay(*pClosed, ESettingsContentPass::INPUT, true, true);
	EXPECT_FALSE(State.Expanded("card-a"));
	Card.Replay(*pClosed, ESettingsContentPass::INPUT, true);
	const auto pOpened = Card.Resolve();
	Card.Replay(*pOpened, ESettingsContentPass::DRAW, true);
	Card.Replay(*pOpened, ESettingsContentPass::INPUT, true, true);
	EXPECT_TRUE(State.Expanded("card-a"));
	EXPECT_NE(Card.Resolve()->Find("detail"), nullptr);
}

TEST(SettingsContentLayout, DisabledMotionSnapsBothDirections)
{
	CSettingsRowReveal Spring;
	EXPECT_TRUE(Spring.Update(true, 0, 0));
	EXPECT_FLOAT_EQ(Spring.Fade(0), 1);
	EXPECT_FALSE(Spring.Update(false, 0, 0));
	EXPECT_FLOAT_EQ(Spring.Fade(0), 0);
}

TEST(SettingsContentLayout, ReducedAndFullSpringsReverseWithTheirCurrentVelocity)
{
	for(int Level : {1, 2})
	{
		SCOPED_TRACE(Level);
		CSettingsRowReveal Spring;
		EXPECT_FALSE(Spring.Update(false, 0, Level));
		Spring.Update(true, 0.016f, Level);
		const float Opening = Spring.Fade(Level);
		ASSERT_GT(Opening, 0);
		ASSERT_LT(Opening, 1);
		Spring.Update(false, 0.001f, Level);
		EXPECT_GT(Spring.Fade(Level), Opening);
		Spring.Update(false, 0.032f, Level);
		const float Closing = Spring.Fade(Level);
		Spring.Update(true, 0.001f, Level);
		EXPECT_LT(Spring.Fade(Level), Closing);
		for(int i = 0; i < 100; ++i)
			Spring.Update(true, 0.016f, Level);
		EXPECT_FLOAT_EQ(Spring.Fade(Level), 1);
		for(int i = 0; i < 100; ++i)
			Spring.Update(false, 0.016f, Level);
		EXPECT_FALSE(Spring.Update(false, 0, Level));
	}
}

TEST(SettingsContentLayout, ReplayingInputInTheSameFrameAdvancesTheSpringOnlyOnce)
{
	CSettingsRowReveal Spring;
	Spring.Update(false, 0, 2, true, 1);
	Spring.Update(true, 0.016f, 2, true, 2);
	const float Progress = Spring.Fade(2);
	ASSERT_GT(Progress, 0);
	Spring.Update(true, 0.016f, 2, true, 2);
	EXPECT_FLOAT_EQ(Spring.Fade(2), Progress);
	Spring.Update(true, 0.016f, 2, true, 3);
	EXPECT_GT(Spring.Fade(2), Progress);
}

TEST(SettingsContentLayout, ReducedMotionOpensFasterThanFullMotion)
{
	CSettingsRowReveal Reduced, Full;
	Reduced.Update(false, 0, 1);
	Full.Update(false, 0, 2);
	Reduced.Update(true, 0.016f, 1);
	Full.Update(true, 0.016f, 2);
	EXPECT_GT(Reduced.Fade(1), Full.Fade(2));
	EXPECT_LT(Reduced.Fade(1), 1.0f);
}

TEST(SettingsContentLayout, SettingsInputRowDeclaresStandardRowAndSplitsControl)
{
	constexpr float DefaultGap = 6.0f;
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(1200.0f);
	constexpr float RowHeight = 28.0f;
	constexpr ESettingsControlWidth ControlWidth = ESettingsControlWidth::NUMBER;
	std::vector<SSettingsContentRowDeclaration> vRows;
	CUIRect Content{0, 0, 320, 0}, Row;
	{
		CSettingsContentLayoutScope Scope(vRows);
		Scope.m_DefaultRowSpacing = DefaultGap;
		CSettingsContentLayoutFlow Flow(Content);
		Flow.Control("before", 20, Row);
		const auto Declared = qm_settings_row::DeclareSettingsInputRow(Flow, "input-row", Metrics, RowHeight, qm_settings_row::AUTO_SPACING, ControlWidth);
		EXPECT_FALSE(static_cast<bool>(Declared));
		Flow.Control("after", 20, Row);
	}

	CSettingsContentLayoutCache Cache;
	const auto pLayout = Cache.Resolve(vRows, 320.0f, 1, {});
	const auto *pBefore = pLayout->Find("before");
	const auto *pInput = pLayout->Find("input-row");
	const auto *pAfter = pLayout->Find("after");
	ASSERT_NE(pBefore, nullptr);
	ASSERT_NE(pInput, nullptr);
	ASSERT_NE(pAfter, nullptr);
	EXPECT_FLOAT_EQ(pInput->m_Rect.h, RowHeight);
	EXPECT_FLOAT_EQ(pInput->m_Rect.y - (pBefore->m_Rect.y + pBefore->m_Rect.h), DefaultGap);
	EXPECT_FLOAT_EQ(pAfter->m_Rect.y - (pInput->m_Rect.y + pInput->m_Rect.h), DefaultGap);

	CUIRect DrawContent{0, pInput->m_Rect.y, 320, pInput->m_Rect.h};
	CSettingsContentLayoutScope DrawScope(*pLayout, ESettingsContentPass::DRAW);
	CSettingsContentLayoutFlow DrawFlow(DrawContent);
	const auto Drawn = qm_settings_row::DeclareSettingsInputRow(DrawFlow, "input-row", Metrics, RowHeight, qm_settings_row::AUTO_SPACING, ControlWidth);
	ASSERT_TRUE(static_cast<bool>(Drawn));
	EXPECT_FLOAT_EQ(Drawn.m_Row.w, pInput->m_Rect.w);
	const auto Expected = ResolveSettingsControlRowLayout(Drawn.m_Row, Metrics, ControlWidth, 0.0f);
	EXPECT_FLOAT_EQ(Drawn.m_LabelRect.x, Expected.m_LabelRect.x);
	EXPECT_FLOAT_EQ(Drawn.m_LabelRect.w, Expected.m_LabelRect.w);
	EXPECT_FLOAT_EQ(Drawn.m_ControlRect.x, Expected.m_ControlRect.x);
	EXPECT_FLOAT_EQ(Drawn.m_ControlRect.w, Expected.m_ControlRect.w);
	EXPECT_LT(Drawn.m_ControlRect.w, Drawn.m_Row.w);
}
