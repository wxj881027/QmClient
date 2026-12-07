// CFG 编辑器行号对齐契约。
//
// 行号、当前行高亮、可视行映射必须和 text.cpp 使用同一套物理像素度量：
//   DrawY += AlignedFontSize + AlignedLineSpacing
// 行步进包含行距，单行高亮只包含 AlignedFontSize。
//
// 这里不做「实现镜像」——断言的是外部可见契约：同一换算在任意像素缩放下
// 都与引擎推进量一致、行间距恒定、滚动只平移不缩放。
#include <game/client/components/qmclient/cfg_text_editor.h>

#include <gtest/gtest.h>

#include <cmath>

using namespace qm_cfg_editor;

namespace
{
	// text.cpp 的推进公式（独立重写一遍，避免直接抄被测实现）。
	float EngineAdvance(const float FontSize, const float LineSpacing, const float Scale)
	{
		const int Size = static_cast<int>(FontSize * Scale);
		const int Spacing = static_cast<int>(LineSpacing * Scale);
		return static_cast<float>(Size + Spacing) / Scale;
	}

	float EngineLineHeight(const float FontSize, const float Scale)
	{
		return static_cast<float>(static_cast<int>(FontSize * Scale)) / Scale;
	}
} // namespace

// 1:1 像素比下，行步进就是字号 + 行距，不应引入任何额外留白。
TEST(QmCfgRowMetrics, RowStepEqualsFontPlusSpacingAtUnitScale)
{
	const float Step = RowStepFor(10.0f, 4.5f, 1.0f);
	EXPECT_FLOAT_EQ(Step, 14.0f);
}

// 物理像素比不是 1 时必须按截断取整，且结果与引擎推进量逐档一致。
// 这条覆盖了「按包围盒高度差反解」那版每行漂移 1~2px 的回归。
TEST(QmCfgRowMetrics, RowStepMatchesEngineAdvanceAtEveryPixelScale)
{
	const float FontSize = 10.0f;
	const float LineSpacing = 4.5f;
	for(const float Scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f})
	{
		EXPECT_NEAR(RowStepFor(FontSize, LineSpacing, Scale), EngineAdvance(FontSize, LineSpacing, Scale), 1e-4f)
			<< "pixel scale " << Scale;
	}
}

// 光标与行号视觉中心跟随字框，不能把下一行的行距也算进本行。
TEST(QmCfgRowMetrics, CaretLineHeightExcludesRowSpacing)
{
	const float FontSize = 10.0f;
	const float LineSpacing = 4.5f;
	for(const float Scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f})
	{
		const float LineHeight = LineHeightFor(FontSize, Scale);
		EXPECT_FLOAT_EQ(LineHeight, EngineLineHeight(FontSize, Scale)) << "pixel scale " << Scale;
		EXPECT_LT(LineHeight, RowStepFor(FontSize, LineSpacing, Scale)) << "pixel scale " << Scale;
	}
}

// 正文不能只按字框中心猜：TextRender 的字形墨水在字框内并不对称。
// 以它返回的 VisualTop/VisualBottom 反求字框起点后，实际墨水中心必须落在行中心。
TEST(QmCfgRowMetrics, VisualInkCenterLandsOnRowCenter)
{
	constexpr float RowStep = 42.0f;
	constexpr float LineHeight = 30.0f;
	constexpr float VisualTop = 6.0f;
	constexpr float VisualBottom = 27.0f;
	const float Inset = RowContentInsetFor(RowStep, LineHeight, VisualTop, VisualBottom);
	EXPECT_FLOAT_EQ(Inset + (VisualTop + VisualBottom) * 0.5f, RowStep * 0.5f);
}

TEST(QmCfgRowMetrics, InvalidVisualBoundsFallBackToCellCenter)
{
	constexpr float RowStep = 42.0f;
	constexpr float LineHeight = 30.0f;
	const float Expected = (RowStep - LineHeight) * 0.5f;
	EXPECT_FLOAT_EQ(RowContentInsetFor(RowStep, LineHeight, 0.0f, 0.0f), Expected);
	EXPECT_FLOAT_EQ(RowContentInsetFor(RowStep, LineHeight, NAN, 20.0f), Expected);
}

// 行步进绝不能把行距压到字号以内：那会让行与行挤在一起、行号被上一行覆盖。
// 像素比 < 1（如 0.75）时裸截断会把 10 压成 7，所以实现里锁了下限。
TEST(QmCfgRowMetrics, RowStepNeverShrinksBelowFontSize)
{
	for(const float Scale : {0.65f, 0.75f, 1.0f, 1.5f, 2.0f})
	{
		for(const float Spacing : {0.0f, 1.0f, 4.5f})
		{
			const float Step = RowStepFor(10.0f, Spacing, Scale);
			EXPECT_GE(Step, 10.0f) << "scale " << Scale << " spacing " << Spacing;
			// 下限不得把行距整体吃掉：间距大的配置仍要明显大于字号。
			if(Spacing >= 4.0f)
				EXPECT_GT(Step, 12.0f) << "scale " << Scale;
		}
	}
}

// 非法像素比按 1 处理：UI 尚未拿到图形上下文时不能算出 NaN / 负数。
TEST(QmCfgRowMetrics, InvalidPixelScaleFallsBackToUnit)
{
	EXPECT_FLOAT_EQ(RowStepFor(10.0f, 4.5f, 0.0f), 14.0f);
	EXPECT_FLOAT_EQ(RowStepFor(10.0f, 4.5f, -2.0f), 14.0f);
	EXPECT_TRUE(std::isfinite(RowStepFor(10.0f, 4.5f, NAN)));
}

// 行号与当前行高亮必须落在同一条基线上：同一 (FirstRowTopY, Scroll, Index)
// 只能有一个 Y。这是「序号和编辑行高度不匹配」的最小回归点。
TEST(QmCfgRowMetrics, GutterRowAndCaretRowShareTheSameTopForTheSameIndex)
{
	constexpr float Top = 120.0f;
	constexpr float Scroll = 0.0f;
	constexpr float Step = 14.0f;
	for(int Row = 0; Row < 40; ++Row)
	{
		const float Gutter = RowTopFor(Top, Scroll, Row, Step);
		const float Caret = RowTopFor(Top, Scroll, Row, Step);
		EXPECT_FLOAT_EQ(Gutter, Caret) << "row " << Row;
		EXPECT_NEAR(Gutter, Top + static_cast<float>(Row) * Step, 1e-4f) << "row " << Row;
	}
}

// 20 行内不得累积漂移：第 i 行与首行的距离必须恰好是 i × Step。
TEST(QmCfgRowMetrics, NoCumulativeDriftAcrossManyRows)
{
	constexpr float Top = 96.0f;
	const float Step = RowStepFor(10.0f, 4.5f, 1.5f);
	for(int Row = 0; Row < 20; ++Row)
		EXPECT_NEAR(RowTopFor(Top, 0.0f, Row, Step) - Top, static_cast<float>(Row) * Step, 1e-4f) << "row " << Row;
}

// 滚动只整体平移，不改变行间距：否则滚动时行号会与正文逐渐分离。
TEST(QmCfgRowMetrics, ScrollingTranslatesRowsWithoutChangingSpacing)
{
	constexpr float Top = 96.0f;
	constexpr float Step = 14.0f;
	for(const float Scroll : {0.0f, 3.0f, 17.5f, 140.0f})
	{
		const float First = RowTopFor(Top, Scroll, 0, Step);
		const float Second = RowTopFor(Top, Scroll, 1, Step);
		EXPECT_NEAR(Second - First, Step, 1e-4f) << "scroll " << Scroll;
		EXPECT_FLOAT_EQ(First, Top - Scroll);
	}
}
