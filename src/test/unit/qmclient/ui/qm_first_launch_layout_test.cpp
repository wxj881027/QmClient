#include <game/client/components/qmclient/first_launch_ui.h>

#include <gtest/gtest.h>

namespace
{
	bool Contains(const CUIRect &Outer, const CUIRect &Inner, float Tolerance = 0.05f)
	{
		return Outer.w >= -Tolerance && Outer.h >= -Tolerance && Inner.w >= -Tolerance && Inner.h >= -Tolerance &&
		       Inner.x >= Outer.x - Tolerance && Inner.y >= Outer.y - Tolerance &&
		       Inner.x + Inner.w <= Outer.x + Outer.w + Tolerance &&
		       Inner.y + Inner.h <= Outer.y + Outer.h + Tolerance;
	}

	qm_first_launch::SMeasurements ResolveMeasurements(const CUIRect &Viewport, int IntroLines = 3, int TipLines = 2)
	{
		const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
		const float BodyLine = qm_first_launch::LineHeight(Metrics.m_BodySize);
		const float SmallLine = qm_first_launch::LineHeight(Metrics.m_SmallSize);
		const float LabelLine = qm_first_launch::LineHeight(Metrics.m_LabelSize);
		qm_first_launch::SMeasurements Meas;
		Meas.m_IntroHeight = BodyLine * IntroLines;
		Meas.m_TipHeight = SmallLine * TipLines;
		Meas.m_RecommendHeight = SmallLine;
		Meas.m_NameLabelHeight = LabelLine;
		Meas.m_ToggleLabelHeight = LabelLine;
		Meas.m_ToggleHintHeight = SmallLine;
		Meas.m_PrimaryButtonWidth = 170.0f * Metrics.m_Scale;
		Meas.m_SecondaryButtonWidth = 150.0f * Metrics.m_Scale;
		return Meas;
	}
}

TEST(QmFirstLaunchLayout, StandardViewportCentersCardAndFitsWithoutScrolling)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
	const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Viewport, Metrics, ResolveMeasurements(Viewport));

	EXPECT_FALSE(Layout.m_Scrollable);
	EXPECT_FALSE(Layout.m_StackButtons);
	EXPECT_FALSE(Layout.m_NameStacked);
	EXPECT_NEAR(Layout.m_Card.x + Layout.m_Card.w * 0.5f, Viewport.w * 0.5f, 0.01f);
	EXPECT_NEAR(Layout.m_Card.y + Layout.m_Card.h * 0.5f, Viewport.h * 0.5f, 0.01f);
	EXPECT_FLOAT_EQ(Layout.m_Card.w, qm_first_launch::CARD_MAX_WIDTH);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));

	// 标题、正文、表单与页脚按顺序排布，互不重叠。
	EXPECT_LE(Layout.m_Title.y + Layout.m_Title.h, Layout.m_BodyViewport.y);
	EXPECT_LE(Layout.m_Intro.y + Layout.m_Intro.h, Layout.m_TipBand.y);
	EXPECT_LE(Layout.m_TipBand.y + Layout.m_TipBand.h, Layout.m_Recommend.y);
	EXPECT_LE(Layout.m_Recommend.y + Layout.m_Recommend.h, Layout.m_FormPanel.y);
	EXPECT_LE(Layout.m_FormPanel.y + Layout.m_FormPanel.h, Layout.m_SecondaryButton.y);
	EXPECT_LE(Layout.m_BodyViewport.y + Layout.m_BodyViewport.h, Layout.m_SecondaryButton.y);

	// 正文全部低过滚动区时卡片正好收在内容底部，不留空白。
	EXPECT_FLOAT_EQ(Layout.m_BodyContentHeight, Layout.m_BodyViewport.h);

	// 主次按钮右对齐：次要按钮在左，主按钮贴内容右缘。
	EXPECT_NEAR(Layout.m_SecondaryButton.y, Layout.m_PrimaryButton.y, 0.01f);
	EXPECT_LT(Layout.m_SecondaryButton.x, Layout.m_PrimaryButton.x);
	EXPECT_NEAR(Layout.m_PrimaryButton.x + Layout.m_PrimaryButton.w, Layout.m_Card.x + Layout.m_Card.w - Metrics.m_CardPadding, 0.01f);

	const CUIRect Rects[] = {
		Layout.m_Title, Layout.m_BodyViewport, Layout.m_Intro, Layout.m_TipBand,
		Layout.m_TipAccent, Layout.m_TipText, Layout.m_Recommend, Layout.m_FormPanel, Layout.m_NameLabel,
		Layout.m_NameField, Layout.m_ToggleRow, Layout.m_ToggleLabel, Layout.m_ToggleHint, Layout.m_ToggleControl,
		Layout.m_SecondaryButton, Layout.m_PrimaryButton};
	for(const CUIRect &Rect : Rects)
		EXPECT_TRUE(Contains(Layout.m_Card, Rect));
}

TEST(QmFirstLaunchLayout, NarrowViewportStacksNameRowAndButtonsInsideCard)
{
	const CUIRect Viewport{0.0f, 0.0f, 300.0f, 600.0f};
	const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
	const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Viewport, Metrics, ResolveMeasurements(Viewport, 6, 3));

	EXPECT_TRUE(Layout.m_NameStacked);
	EXPECT_TRUE(Layout.m_StackButtons);
	EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
	EXPECT_LE(Layout.m_NameLabel.y + Layout.m_NameLabel.h, Layout.m_NameField.y);
	EXPECT_LE(Layout.m_SecondaryButton.y + Layout.m_SecondaryButton.h, Layout.m_PrimaryButton.y);
	EXPECT_NEAR(Layout.m_SecondaryButton.w, Layout.m_ContentWidth, 0.01f);
	EXPECT_NEAR(Layout.m_PrimaryButton.w, Layout.m_ContentWidth, 0.01f);
	EXPECT_TRUE(Contains(Layout.m_Card, Layout.m_NameField));
	EXPECT_TRUE(Contains(Layout.m_Card, Layout.m_PrimaryButton));
}

TEST(QmFirstLaunchLayout, TallContentScrollsWhileFooterStaysPinned)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
	qm_first_launch::SMeasurements Meas = ResolveMeasurements(Viewport);
	Meas.m_IntroHeight = 320.0f;
	const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Viewport, Metrics, Meas);

	EXPECT_TRUE(Layout.m_Scrollable);
	EXPECT_FLOAT_EQ(Layout.m_Card.y, qm_first_launch::VIEWPORT_MARGIN);
	EXPECT_FLOAT_EQ(Layout.m_Card.h, Viewport.h - 2.0f * qm_first_launch::VIEWPORT_MARGIN);
	EXPECT_GT(Layout.m_BodyContentHeight, Layout.m_BodyViewport.h);
	EXPECT_LE(Layout.m_BodyViewport.y + Layout.m_BodyViewport.h, Layout.m_SecondaryButton.y);
	EXPECT_TRUE(Contains(Layout.m_Card, Layout.m_BodyViewport));
	EXPECT_TRUE(Contains(Layout.m_Card, Layout.m_PrimaryButton));
	EXPECT_TRUE(Contains(Layout.m_Card, Layout.m_SecondaryButton));
	EXPECT_NEAR(Layout.m_PrimaryButton.y + Layout.m_PrimaryButton.h, Layout.m_Card.y + Layout.m_Card.h - Metrics.m_CardPadding, 0.01f);
}

TEST(QmFirstLaunchLayout, ToggleControlSharesRowWithoutOverlappingText)
{
	const CUIRect Viewport{0.0f, 0.0f, 1200.0f, 600.0f};
	const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
	const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Viewport, Metrics, ResolveMeasurements(Viewport));

	EXPECT_TRUE(Contains(Layout.m_ToggleRow, Layout.m_ToggleControl));
	EXPECT_LE(Layout.m_ToggleLabel.x + Layout.m_ToggleLabel.w, Layout.m_ToggleControl.x);
	EXPECT_LE(Layout.m_ToggleHint.x + Layout.m_ToggleHint.w, Layout.m_ToggleControl.x);
	EXPECT_LE(Layout.m_ToggleLabel.y + Layout.m_ToggleLabel.h, Layout.m_ToggleHint.y);
	EXPECT_GT(Layout.m_ToggleControl.w, 0.0f);
	EXPECT_NEAR(Layout.m_ToggleControl.h, Metrics.m_ToggleHeight, 0.01f);
	EXPECT_NEAR(Layout.m_ToggleLabel.w, qm_first_launch::ToggleTextWidth(Viewport, Metrics), 0.01f);
}

TEST(QmFirstLaunchLayout, HighUiScaleShrinksVirtualMetricsToKeepPhysicalSize)
{
	const CUIRect Default{0.0f, 0.0f, 1200.0f, 600.0f};
	const CUIRect Scaled{0.0f, 0.0f, 600.0f, 300.0f};
	const qm_first_launch::SMetrics A = qm_first_launch::ResolveMetrics(Default);
	const qm_first_launch::SMetrics B = qm_first_launch::ResolveMetrics(Scaled);
	EXPECT_FLOAT_EQ(A.m_Scale, 1.0f);
	EXPECT_NEAR(B.m_Scale, 300.0f / qm_first_launch::BASE_VIEWPORT_HEIGHT, 0.0001f);
	EXPECT_NEAR(B.m_TitleSize / Scaled.h, A.m_TitleSize / qm_first_launch::BASE_VIEWPORT_HEIGHT, 0.0001f);
	EXPECT_LT(B.m_CardPadding, A.m_CardPadding);
}

TEST(QmFirstLaunchLayout, ExtremeViewportsKeepEveryRectInsideCardAndScreen)
{
	const CUIRect Viewports[] = {
		{0.0f, 0.0f, 1200.0f, 600.0f},
		{0.0f, 0.0f, 800.0f, 600.0f},
		{0.0f, 0.0f, 533.0f, 300.0f},
		{0.0f, 0.0f, 207.0f, 461.0f},
		{8.0f, 8.0f, 1200.0f, 600.0f},
		{0.0f, 0.0f, 320.0f, 240.0f},
		{0.0f, 0.0f, 200.0f, 200.0f},
	};
	for(const CUIRect &Viewport : Viewports)
	{
		SCOPED_TRACE(::testing::Message() << Viewport.w << "x" << Viewport.h << " at " << Viewport.x << "," << Viewport.y);
		const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Viewport);
		const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Viewport, Metrics, ResolveMeasurements(Viewport, 8, 4));

		EXPECT_TRUE(Contains(Viewport, Layout.m_Card));
		EXPECT_NEAR(Layout.m_Card.x + Layout.m_Card.w * 0.5f, Viewport.x + Viewport.w * 0.5f, 0.01f);
		EXPECT_NEAR(Layout.m_Card.y + Layout.m_Card.h * 0.5f, Viewport.y + Viewport.h * 0.5f, 0.01f);

		const CUIRect Rects[] = {
			Layout.m_Title, Layout.m_BodyViewport, Layout.m_Intro, Layout.m_TipBand,
			Layout.m_TipAccent, Layout.m_TipText, Layout.m_Recommend, Layout.m_FormPanel, Layout.m_NameLabel,
			Layout.m_NameField, Layout.m_ToggleRow, Layout.m_ToggleLabel, Layout.m_ToggleHint, Layout.m_ToggleControl,
			Layout.m_SecondaryButton, Layout.m_PrimaryButton};
		for(const CUIRect &Rect : Rects)
		{
			EXPECT_TRUE(Contains(Layout.m_Card, Rect));
			EXPECT_GE(Rect.w, 0.0f);
			EXPECT_GE(Rect.h, 0.0f);
		}
		EXPECT_LE(Layout.m_BodyViewport.y + Layout.m_BodyViewport.h, Layout.m_SecondaryButton.y + 0.05f);
		EXPECT_LE(Layout.m_SecondaryButton.y, Layout.m_PrimaryButton.y + 0.05f);
	}
}
