#include <game/client/components/qmclient/assets_footer_layout.h>
#include <game/client/components/qmclient/assets_preview_layout.h>

#include <gtest/gtest.h>

#include <cmath>

TEST(QmAssetsPreviewLayout, TargetImageFitsInsideReservedAreaForWideAndTallContent)
{
	const CUIRect Screen{0.0f, 0.0f, 1000.0f, 600.0f};
	const CUIRect Available = AssetsPreviewAvailableRect(Screen);
	const CUIRect Square = AssetsPreviewTargetImageRect(Screen, 1.0f, 1.0f);
	const CUIRect Wide = AssetsPreviewTargetImageRect(Screen, 160.0f, 90.0f);
	const CUIRect Tall = AssetsPreviewTargetImageRect(Screen, 90.0f, 160.0f);

	EXPECT_FLOAT_EQ(Square.w, Square.h);
	EXPECT_FLOAT_EQ(Wide.w, Wide.h * (160.0f / 90.0f));
	EXPECT_FLOAT_EQ(Tall.h, Tall.w * (160.0f / 90.0f));
	EXPECT_LE(Wide.w, Available.w + 0.001f);
	EXPECT_LE(Wide.h, Available.h + 0.001f);
	EXPECT_LE(Tall.w, Available.w + 0.001f);
	EXPECT_LE(Tall.h, Available.h + 0.001f);
	EXPECT_NEAR(Wide.x + Wide.w * 0.5f, Available.x + Available.w * 0.5f, 0.001f);
	EXPECT_NEAR(Wide.y + Wide.h * 0.5f, Available.y + Available.h * 0.5f, 0.001f);
}

TEST(QmAssetsPreviewLayout, SharedElementInterpolationMovesRectAndRadiusFromOriginToTarget)
{
	const CUIRect Origin{100.0f, 80.0f, 24.0f, 24.0f};
	const CUIRect Target{200.0f, 40.0f, 600.0f, 400.0f};

	const CUIRect Start = AssetsPreviewInterpolateRect(Origin, Target, 0.0f);
	const CUIRect Middle = AssetsPreviewInterpolateRect(Origin, Target, 0.5f);
	const CUIRect End = AssetsPreviewInterpolateRect(Origin, Target, 1.5f);

	EXPECT_FLOAT_EQ(Start.x, Origin.x);
	EXPECT_FLOAT_EQ(Start.w, Origin.w);
	EXPECT_FLOAT_EQ(End.x, Target.x);
	EXPECT_FLOAT_EQ(End.h, Target.h);
	EXPECT_FLOAT_EQ(Middle.x, 150.0f);
	EXPECT_FLOAT_EQ(Middle.y, 60.0f);
	EXPECT_FLOAT_EQ(Middle.w, 312.0f);
	EXPECT_FLOAT_EQ(Middle.h, 212.0f);

	EXPECT_FLOAT_EQ(AssetsPreviewInterpolateRadius(Origin, Target, 0.0f, 16.0f), 12.0f);
	EXPECT_FLOAT_EQ(AssetsPreviewInterpolateRadius(Origin, Target, 1.0f, 16.0f), 16.0f);
	EXPECT_FLOAT_EQ(AssetsPreviewInterpolateRadius(Origin, Target, 0.5f, 16.0f), 14.0f);
}

TEST(QmAssetsPreviewLayout, InfoBarRevealsAfterImageExpansionStarts)
{
	EXPECT_FLOAT_EQ(AssetsPreviewInfoReveal(-1.0f), 0.0f);
	EXPECT_FLOAT_EQ(AssetsPreviewInfoReveal(0.25f), 0.0f);
	EXPECT_GT(AssetsPreviewInfoReveal(0.5f), 0.0f);
	EXPECT_NEAR(AssetsPreviewInfoReveal(1.0f), 1.0f, 0.001f);
}

TEST(QmAssetsPreviewLayout, ImageUVScaleMapsFullDisplayRectToUnitRange)
{
	const vec2 UV = AssetsPreviewImageUVScale(CUIRect{0.0f, 0.0f, 400.0f, 200.0f});
	EXPECT_FLOAT_EQ(UV.x, 1.0f / 400.0f);
	EXPECT_FLOAT_EQ(UV.y, 1.0f / 200.0f);
	const vec2 EmptyUV = AssetsPreviewImageUVScale(CUIRect{0.0f, 0.0f, 0.0f, 0.0f});
	EXPECT_TRUE(std::isfinite(EmptyUV.x));
	EXPECT_TRUE(std::isfinite(EmptyUV.y));
}

TEST(QmAssetsFooterLayout, SearchCompressesWithinTokensInsteadOfTakingFullRow)
{
	const float MaxSearch = ui_token::assets_card::FOOTER_SEARCH_MAX_WIDTH;
	const float MinSearch = ui_token::assets_card::FOOTER_SEARCH_MIN_WIDTH;
	// 宽屏：搜索不超过上限，工具栏和紧凑排序区仍可与搜索同排。
	const float Wide = AssetsFooterSearchWidth(1280.0f, 700.0f, 10.0f, 180.0f, 8.0f);
	EXPECT_FLOAT_EQ(Wide, MaxSearch);
	EXPECT_LE(Wide + 180.0f + 10.0f + 8.0f + 700.0f, 1280.0f);
	// 中等窗口：搜索让出宽度，正好给工具按钮留出单行空间。
	const float Medium = AssetsFooterSearchWidth(1100.0f, 700.0f, 10.0f, 180.0f, 8.0f);
	EXPECT_GT(Medium, MinSearch);
	EXPECT_LT(Medium, MaxSearch);
	EXPECT_NEAR(Medium + 180.0f + 10.0f + 8.0f + 700.0f, 1100.0f, 0.001f);
	// 极窄窗口：搜索落到最小档也不拉满整行。
	const float Narrow = AssetsFooterSearchWidth(800.0f, 700.0f, 10.0f, 180.0f, 8.0f);
	EXPECT_FLOAT_EQ(Narrow, MinSearch);
	EXPECT_LT(Narrow, 800.0f * 0.5f);
}

TEST(QmAssetsFooterLayout, ToolbarStacksBelowSearchRowWhenInlineOverflows)
{
	// 平板/窄窗口下资源页工具栏：五个按钮与刷新按钮单行放不下时整体落到第二行，
	// 不越出内容面板；底部高度随行数增加给列表让位。
	const float ButtonWidths[] = {124.0f, 143.0f, 146.0f, 131.0f, 134.0f, 25.0f};
	const SAssetsFooterLayout Layout = ResolveAssetsFooterLayout(
		1020.0f, ButtonWidths, (int)(sizeof(ButtonWidths) / sizeof(ButtonWidths[0])),
		10.0f, 180.0f, 8.0f, 25.0f, 8.0f);
	EXPECT_FALSE(Layout.m_ToolbarInline);
	EXPECT_EQ(Layout.m_ToolbarRows, 1);
	EXPECT_FLOAT_EQ(Layout.m_SearchWidth, ui_token::assets_card::FOOTER_SEARCH_MAX_WIDTH);
	EXPECT_LE(Layout.m_LeftClusterWidth, 1020.0f);
	EXPECT_LE(Layout.m_ToolbarWidth, 1020.0f);
	EXPECT_FLOAT_EQ(Layout.m_FooterHeight, 58.0f);
}

TEST(QmAssetsFooterLayout, ToolbarWrapsIntoRowsAndClampsButtonsToAvailableWidth)
{
	const float ButtonWidths[] = {300.0f, 300.0f, 300.0f};
	// 可用宽度只容得下两按钮：分成 2 + 1 两行。
	EXPECT_EQ(AssetsFooterToolbarRowCount(ButtonWidths, 3, 620.0f, 10.0f), 2);
	// 单个按钮比可用宽度还宽时按可用宽度夹取，每个按钮独占一行但不会越界。
	EXPECT_EQ(AssetsFooterToolbarRowCount(ButtonWidths, 3, 250.0f, 10.0f), 3);
	const SAssetsFooterLayout Layout = ResolveAssetsFooterLayout(
		240.0f, ButtonWidths, 3, 10.0f, 80.0f, 8.0f, 25.0f, 8.0f);
	EXPECT_FALSE(Layout.m_ToolbarInline);
	EXPECT_EQ(Layout.m_ToolbarRows, 3);
	EXPECT_FLOAT_EQ(Layout.m_SearchWidth, 152.0f);
	EXPECT_LE(Layout.m_LeftClusterWidth, 240.0f);
	// 首行 + 3 行工具栏 + 3 个行间距。
	EXPECT_FLOAT_EQ(Layout.m_FooterHeight, 4.0f * 25.0f + 3.0f * 8.0f);
}

TEST(QmAssetsFooterLayout, WideWindowKeepsToolbarInlineWithResolvedSearchWidth)
{
	const float ButtonWidths[] = {124.0f, 143.0f, 146.0f, 131.0f, 134.0f, 25.0f};
	const float MainWidth = 1400.0f;
	const SAssetsFooterLayout Layout = ResolveAssetsFooterLayout(
		MainWidth, ButtonWidths, (int)(sizeof(ButtonWidths) / sizeof(ButtonWidths[0])),
		10.0f, 180.0f, 8.0f, 25.0f, 8.0f);
	EXPECT_TRUE(Layout.m_ToolbarInline);
	EXPECT_EQ(Layout.m_ToolbarRows, 1);
	EXPECT_FLOAT_EQ(Layout.m_FooterHeight, 25.0f);
	EXPECT_FLOAT_EQ(Layout.m_SearchWidth, ui_token::assets_card::FOOTER_SEARCH_MAX_WIDTH);
	EXPECT_LE(Layout.m_LeftClusterWidth + 10.0f + Layout.m_ToolbarWidth, MainWidth);
}
