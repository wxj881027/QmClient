// QmAnim 行为测试：dropdown。
// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/shared/config.h>

#include <game/client/QmUi/QmAnim.h>
#include <game/client/QmUi/QmAnimCurves.h>
#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/QmPopupPointer.h>
#include <game/client/QmUi/QmPopupSource.h>
#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/QmTree.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCardGeometry.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiFormLogic.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiMotion.h>
#include <game/client/QmUi/UiOverlays.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/translate/translate_ui_common.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_rect.h>
#include <game/client/ui_scrollregion.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
	class CQmDropdownVisualStyleTest : public ::testing::Test
	{
		unsigned m_TriggerColor = g_Config.m_QmUiControlColor;
		int m_TriggerOpacity = g_Config.m_QmUiControlOpacity;
		unsigned m_ListColor = g_Config.m_QmUiLayerColor;
		int m_ListOpacity = g_Config.m_QmUiLayerOpacity;
		unsigned m_BorderColor = g_Config.m_QmUiCardBorderColor;
		unsigned m_AccentColor = g_Config.m_QmUiAccentColor;
		int m_AccentOpacity = g_Config.m_QmUiAccentOpacity;
		int m_BorderMode = g_Config.m_QmUiBorderMode;

	protected:
		void SetUp() override
		{
			g_Config.m_QmUiBorderMode = 0;
			g_Config.m_QmUiControlColor = ColorHSLA(0.15f, 0.6f, 0.4f).Pack(false);
			g_Config.m_QmUiControlOpacity = 35;
			g_Config.m_QmUiLayerColor = ColorHSLA(0.7f, 0.4f, 0.3f).Pack(false);
			g_Config.m_QmUiLayerOpacity = 45;
			g_Config.m_QmUiCardBorderColor = ColorHSLA(0.2f, 0.3f, 0.7f, 0.8f).Pack(true);
			// 选中项已并入强调色：这里改强调色，验证下拉的激活条目跟随它。
			g_Config.m_QmUiAccentColor = ColorHSLA(0.5f, 0.7f, 0.4f).Pack(false);
			g_Config.m_QmUiAccentOpacity = 100;
		}

		void TearDown() override
		{
			g_Config.m_QmUiControlColor = m_TriggerColor;
			g_Config.m_QmUiControlOpacity = m_TriggerOpacity;
			g_Config.m_QmUiLayerColor = m_ListColor;
			g_Config.m_QmUiLayerOpacity = m_ListOpacity;
			g_Config.m_QmUiCardBorderColor = m_BorderColor;
			g_Config.m_QmUiAccentColor = m_AccentColor;
			g_Config.m_QmUiAccentOpacity = m_AccentOpacity;
			g_Config.m_QmUiBorderMode = m_BorderMode;
		}
	};
}

TEST(UiV2DropdownGeometry, PositionsPopupRelativeToScrolledAnchor)
{
	CUIRect Viewport;
	Viewport.x = 0.0f;
	Viewport.y = 0.0f;
	Viewport.w = 320.0f;
	Viewport.h = 240.0f;
	CUIRect Anchor;
	Anchor.x = 48.0f;
	Anchor.y = 18.0f;
	Anchor.w = 120.0f;
	Anchor.h = 24.0f;
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 80.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_TRUE(Result.m_AnchorVisible);
	EXPECT_TRUE(Result.m_PlacedBelow);
	EXPECT_NEAR(Result.m_Rect.x, Anchor.x, 0.001f);
	EXPECT_NEAR(Result.m_Rect.y, Anchor.y + Anchor.h + Config.m_Gap, 0.001f);
	EXPECT_NEAR(Result.m_Rect.w, Anchor.w, 0.001f);
	EXPECT_NEAR(Result.m_Rect.h, Config.m_Height, 0.001f);
}
TEST(UiV2DropdownGeometry, RejectsPartiallyVisibleAnchorBeforeOpening)
{
	const CUIRect Viewport{0.0f, 0.0f, 320.0f, 240.0f};
	const CUIRect Anchor{48.0f, -18.0f, 120.0f, 24.0f};
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 80.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_FALSE(Result.m_AnchorVisible);
}
TEST_F(CQmDropdownVisualStyleTest, SettingsTriggerUsesButtonSurfaceAndKeepsIndependentPopupTheme)
{
	const SUiTheme Theme = ResolveUiTheme(ColorHSLA(0.20f, 0.50f, 0.40f, 1.0f), 0.75f);
	// 弹层边框由调用点显式传入（与设置卡片边框同源），不再取主题强调色。
	const ColorRGBA CardBorder = ColorRGBA(0.30f, 0.42f, 0.55f, 0.80f);
	const SUiTheme PopupTheme = ResolveSecondaryPanelTheme(0x97FFA6, 45, 0xFFFFFF);
	const SQmDropdownVisualStyle Style = QmSettingsDropdownVisualStyle(Theme, CardBorder, PopupTheme);
	EXPECT_EQ(Style.m_TriggerColor, ResolveConfiguredControlSurface());
	// 按钮与弹层拥有独立主题；弹层透明度不能被最低不透明度覆盖。
	EXPECT_FLOAT_EQ(Style.m_PopupBackgroundColor.r, PopupTheme.m_Surface.r);
	EXPECT_FLOAT_EQ(Style.m_PopupBackgroundColor.g, PopupTheme.m_Surface.g);
	EXPECT_FLOAT_EQ(Style.m_PopupBackgroundColor.b, PopupTheme.m_Surface.b);
	EXPECT_FLOAT_EQ(Style.m_PopupBackgroundColor.a, PopupTheme.m_Surface.a);
	EXPECT_TRUE(Style.m_TransparentEntries);
	// 默认无边框模式不画弹层静态描边；打开边框模式后恢复调用点传入的卡片边框色。
	EXPECT_FLOAT_EQ(Style.m_PopupBorderColor.a, 0.0f);
	g_Config.m_QmUiBorderMode = 1;
	const SQmDropdownVisualStyle BorderedStyle = QmSettingsDropdownVisualStyle(Theme, CardBorder, PopupTheme);
	EXPECT_FLOAT_EQ(BorderedStyle.m_PopupBorderColor.r, CardBorder.r);
	EXPECT_FLOAT_EQ(BorderedStyle.m_PopupBorderColor.g, CardBorder.g);
	EXPECT_FLOAT_EQ(BorderedStyle.m_PopupBorderColor.b, CardBorder.b);
	EXPECT_FLOAT_EQ(BorderedStyle.m_PopupBorderColor.a, CardBorder.a);
	EXPECT_FLOAT_EQ(Style.m_ActiveEntryColor.r, Theme.m_Selected.r);
	EXPECT_FLOAT_EQ(Style.m_ActiveEntryColor.g, Theme.m_Selected.g);
	EXPECT_FLOAT_EQ(Style.m_ActiveEntryColor.b, Theme.m_Selected.b);
	EXPECT_FLOAT_EQ(Style.m_ActiveEntryColor.a, Theme.m_Selected.a);
}
TEST(UiV2DropdownGeometry, FlipsAboveWhenBelowWouldOverflow)
{
	CUIRect Viewport;
	Viewport.x = 0.0f;
	Viewport.y = 0.0f;
	Viewport.w = 320.0f;
	Viewport.h = 240.0f;
	CUIRect Anchor;
	Anchor.x = 48.0f;
	Anchor.y = 210.0f;
	Anchor.w = 120.0f;
	Anchor.h = 24.0f;
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 96.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_TRUE(Result.m_AnchorVisible);
	EXPECT_FALSE(Result.m_PlacedBelow);
	EXPECT_NEAR(Result.m_Rect.y, Anchor.y - Config.m_Gap - Config.m_Height, 0.001f);
}
TEST(UiV2DropdownGeometry, ClipsToCompleteRowsInsteadOfShowingAHalfRow)
{
	const CUIRect Viewport{0.0f, 0.0f, 320.0f, 240.0f};
	const CUIRect Anchor{48.0f, 168.0f, 120.0f, 24.0f};
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 160.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;
	Config.m_RowHeight = 20.0f;
	Config.m_RowSpacing = 4.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_TRUE(Result.m_PopupVisible);
	EXPECT_FALSE(Result.m_PlacedBelow);
	EXPECT_NEAR(Result.m_Rect.h, 140.0f, 0.001f);
	EXPECT_NEAR(std::fmod(Result.m_Rect.h, Config.m_RowHeight + Config.m_RowSpacing), 20.0f, 0.001f);
}
TEST(UiV2DropdownGeometry, AlignToAnchorSkipsHorizontalClamping)
{
	const CUIRect Viewport{0.0f, 0.0f, 320.0f, 240.0f};
	// 锚点右缘贴住 viewport 右缘（水平方向超出可用区 Margin）。
	const CUIRect Anchor{200.0f, 40.0f, 120.0f, 24.0f};
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 80.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;
	Config.m_AlignToAnchor = true;

	// 对齐模式（外框包裹下拉）：宽度与左缘严格保持，不做水平钳制，
	// 渲染端的锚点对齐判定才能稳定成立。
	const SQmDropdownGeometryResult Aligned = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);
	EXPECT_NEAR(Aligned.m_Rect.x, Anchor.x, 0.001f);
	EXPECT_NEAR(Aligned.m_Rect.w, Anchor.w, 0.001f);
	EXPECT_TRUE(Aligned.m_PopupVisible);
	EXPECT_TRUE(Aligned.m_PlacedBelow);

	// 普通模式：同样的布局会被钳进 viewport（左缘左移）。
	Config.m_AlignToAnchor = false;
	const SQmDropdownGeometryResult Clamped = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);
	EXPECT_LT(Clamped.m_Rect.x, Anchor.x - 0.5f);
}
TEST(UiV2DropdownGeometry, EmptyMessageDoesNotReservePhantomTextHeight)
{
	EXPECT_FLOAT_EQ(QmDropdownFixedHeight(false, 18.0f, 16.0f), 16.0f);
	EXPECT_FLOAT_EQ(QmDropdownFixedHeight(true, 18.0f, 16.0f), 34.0f);

	const CUIRect Viewport{0.0f, 0.0f, 320.0f, 260.0f};
	const CUIRect Anchor{48.0f, 8.0f, 120.0f, 24.0f};
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_RowHeight = 20.0f;
	Config.m_RowSpacing = 4.0f;
	Config.m_FixedHeight = QmDropdownFixedHeight(false, 18.0f, 16.0f);
	Config.m_Height = Config.m_FixedHeight + 8.0f * Config.m_RowHeight + 7.0f * Config.m_RowSpacing;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_TRUE(Result.m_PlacedBelow);
	EXPECT_NEAR(Result.m_Rect.h, Config.m_Height, 0.001f);
}
TEST(UiV2DropdownGeometry, ChoosesTheSideWithMoreCompleteRowsWhenBothSidesAreShort)
{
	const CUIRect Viewport{0.0f, 0.0f, 320.0f, 180.0f};
	const CUIRect Anchor{48.0f, 90.0f, 120.0f, 24.0f};
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 160.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;
	Config.m_RowHeight = 20.0f;
	Config.m_RowSpacing = 4.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_TRUE(Result.m_PopupVisible);
	EXPECT_GT(Result.m_Rect.h, 0.0f);
	EXPECT_LE(Result.m_Rect.y + Result.m_Rect.h, Anchor.y - Config.m_Gap + 0.001f);
	EXPECT_NEAR(std::fmod(Result.m_Rect.h, Config.m_RowHeight + Config.m_RowSpacing), 20.0f, 0.001f);
}
TEST(UiV2DropdownGeometry, ClampsOversizedPopupInsideViewportMargins)
{
	CUIRect Viewport;
	Viewport.x = 10.0f;
	Viewport.y = 20.0f;
	Viewport.w = 120.0f;
	Viewport.h = 90.0f;
	CUIRect Anchor;
	Anchor.x = 100.0f;
	Anchor.y = 130.0f;
	Anchor.w = 80.0f;
	Anchor.h = 20.0f;
	SQmDropdownGeometryConfig Config;
	Config.m_Width = 200.0f;
	Config.m_Height = 120.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 6.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_FALSE(Result.m_AnchorVisible);
	EXPECT_TRUE(Result.m_Clamped);
	EXPECT_NEAR(Result.m_Rect.x, Viewport.x + Config.m_Margin, 0.001f);
	EXPECT_NEAR(Result.m_Rect.y, Viewport.y + Config.m_Margin, 0.001f);
	EXPECT_NEAR(Result.m_Rect.w, Viewport.w - Config.m_Margin * 2.0f, 0.001f);
	EXPECT_NEAR(Result.m_Rect.h, Viewport.h - Config.m_Margin * 2.0f, 0.001f);
}
TEST(UiV2DropdownGeometry, KeepsPopupVisibleWhenAnchorScrolledOut)
{
	CUIRect Viewport;
	Viewport.x = 0.0f;
	Viewport.y = 0.0f;
	Viewport.w = 320.0f;
	Viewport.h = 240.0f;
	CUIRect Anchor;
	Anchor.x = 48.0f;
	Anchor.y = -160.0f;
	Anchor.w = 120.0f;
	Anchor.h = 24.0f;
	SQmDropdownGeometryConfig Config;
	Config.m_Width = Anchor.w;
	Config.m_Height = 80.0f;
	Config.m_Gap = 4.0f;
	Config.m_Margin = 8.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_FALSE(Result.m_AnchorVisible);
	EXPECT_TRUE(Result.m_PopupVisible);
	EXPECT_TRUE(Result.m_Clamped);
	EXPECT_GE(Result.m_Rect.y, Viewport.y + Config.m_Margin);
	EXPECT_LE(Result.m_Rect.y + Result.m_Rect.h, Viewport.y + Viewport.h - Config.m_Margin);
}
TEST(UiV2DropdownGeometry, MarksPopupInvisibleWhenViewportHasNoUsableArea)
{
	CUIRect Viewport;
	Viewport.x = 0.0f;
	Viewport.y = 0.0f;
	Viewport.w = 12.0f;
	Viewport.h = 12.0f;
	CUIRect Anchor;
	Anchor.x = 4.0f;
	Anchor.y = 4.0f;
	Anchor.w = 16.0f;
	Anchor.h = 16.0f;
	SQmDropdownGeometryConfig Config;
	Config.m_Width = 120.0f;
	Config.m_Height = 80.0f;
	Config.m_Margin = 8.0f;

	const SQmDropdownGeometryResult Result = QmComputeDropdownPopupGeometry(Anchor, Viewport, Config);

	EXPECT_FALSE(Result.m_PopupVisible);
	EXPECT_NEAR(Result.m_Rect.w, 0.0f, 0.001f);
	EXPECT_NEAR(Result.m_Rect.h, 0.0f, 0.001f);
}
TEST(UiV2DropdownGeometry, AnchorMustRemainFullyInsideItsOwningContainer)
{
	const CUIRect Viewport{10.0f, 20.0f, 200.0f, 100.0f};
	EXPECT_TRUE(QmDropdownAnchorFullyVisible({20.0f, 30.0f, 80.0f, 20.0f}, Viewport));
	EXPECT_TRUE(QmDropdownAnchorFullyVisible(Viewport, Viewport));
	// 布局浮点误差不能让贴着卡片底边的下拉框在下一帧立即关闭。
	EXPECT_TRUE(QmDropdownAnchorFullyVisible({20.0f, 99.999f, 80.0f, 20.01f}, Viewport));
	EXPECT_FALSE(QmDropdownAnchorFullyVisible({9.0f, 30.0f, 80.0f, 20.0f}, Viewport));
	EXPECT_FALSE(QmDropdownAnchorFullyVisible({20.0f, 105.0f, 80.0f, 20.0f}, Viewport));
	EXPECT_FALSE(QmDropdownAnchorFullyVisible({20.0f, 30.0f, 0.0f, 20.0f}, Viewport));
}
TEST(UiV2DropdownScroll, ActiveItemOnlyRequestsAutoScrollOnOpenOrKeyboardNavigation)
{
	EXPECT_TRUE(QmDropdownActiveItemShouldScrollIntoView(true, true));
	EXPECT_FALSE(QmDropdownActiveItemShouldScrollIntoView(false, true));
	EXPECT_FALSE(QmDropdownActiveItemShouldScrollIntoView(true, false));
	EXPECT_FALSE(QmDropdownShouldRequestActiveScroll(true, 4, 4));
	EXPECT_FALSE(QmDropdownShouldRequestActiveScroll(false, 4, 5));
	EXPECT_TRUE(QmDropdownShouldRequestActiveScroll(true, 4, 5));
}
TEST(UiV2DropdownScroll, DraggedPopupOffsetSurvivesFollowingFrameWithoutNewTarget)
{
	const SQmScrollMetrics Metrics{160.0f, 320.0f};
	SQmScrollConfig Config;
	Config.m_WheelScale = 20.0f;
	Config.m_NativeWheelAnimationTime = 0.0f;
	CQmScrollState State;

	// 模拟打开后滚轮向下，再模拟用户把滚动条拖到末尾。
	State.AddWheelImpulse(-120.0f, Metrics, Config);
	State.SetOffset(Metrics.MaxOffset(), Metrics, Config);
	ASSERT_FLOAT_EQ(State.Offset(), Metrics.MaxOffset());

	// 下一个绘制帧没有 active-index 变化时不应自动定位回顶部。
	State.Advance(1.0f / 60.0f, Metrics, Config);
	EXPECT_FLOAT_EQ(State.Offset(), Metrics.MaxOffset());
}
TEST(UiV2DropdownPolicy, OwnsWheelWheneverViewportClipsContent)
{
	const SQmDropdownPopupPolicy ShortPolicy = QmResolveDropdownPopupPolicy(QM_POPUP_LIST_MAX_VISIBLE_ITEMS, 20.0f, 5.0f, false, 0.0f, 10.0f);
	EXPECT_EQ(ShortPolicy.m_MaxVisibleItems, QM_POPUP_LIST_MAX_VISIBLE_ITEMS);
	EXPECT_NEAR(ShortPolicy.m_ContentHeight, ShortPolicy.m_PreferredHeight, 0.001f);
	EXPECT_FALSE(QmDropdownPopupScrollable(ShortPolicy, ShortPolicy.m_PreferredHeight));

	const SQmDropdownPopupPolicy LongPolicy = QmResolveDropdownPopupPolicy(QM_POPUP_LIST_MAX_VISIBLE_ITEMS + 1, 20.0f, 5.0f, false, 0.0f, 10.0f);
	EXPECT_EQ(LongPolicy.m_MaxVisibleItems, QM_POPUP_LIST_MAX_VISIBLE_ITEMS);
	EXPECT_GT(LongPolicy.m_ContentHeight, LongPolicy.m_PreferredHeight);
	EXPECT_TRUE(QmDropdownPopupScrollable(LongPolicy, LongPolicy.m_PreferredHeight));

	EXPECT_TRUE(QmDropdownPopupScrollable(ShortPolicy, ShortPolicy.m_PreferredHeight - 1.0f));
}
TEST(UiV2DropdownPolicy, PopupAlwaysBlocksUnderlyingWheelButOnlyShowsRailOnOverflow)
{
	const SQmDropdownPopupPolicy EightRows = QmResolveDropdownPopupPolicy(QM_POPUP_LIST_MAX_VISIBLE_ITEMS, 20.0f, 5.0f, false, 0.0f, 10.0f);
	EXPECT_FALSE(QmDropdownPopupScrollable(EightRows, EightRows.m_PreferredHeight));
	EXPECT_TRUE(QmDropdownPopupBlocksUnderlying(true));

	const SQmDropdownPopupPolicy NineRows = QmResolveDropdownPopupPolicy(QM_POPUP_LIST_MAX_VISIBLE_ITEMS + 1, 20.0f, 5.0f, false, 0.0f, 10.0f);
	EXPECT_TRUE(QmDropdownPopupScrollable(NineRows, NineRows.m_PreferredHeight));
	EXPECT_TRUE(QmDropdownPopupBlocksUnderlying(true));
	EXPECT_FALSE(QmDropdownPopupBlocksUnderlying(false));
}
TEST(UiV2DropdownLifecycle, SourceMayRefreshOneFrameLaterButExpiresAfterTwoFrames)
{
	EXPECT_TRUE(QmDropdownSourceAlive(42, 42, true));
	EXPECT_TRUE(QmDropdownSourceAlive(42, 41, true));
	EXPECT_FALSE(QmDropdownSourceAlive(42, 40, true));
	EXPECT_FALSE(QmDropdownSourceAlive(41, 42, true));
	EXPECT_FALSE(QmDropdownSourceAlive(42, 42, false));
}
TEST(UiV2DropdownLifecycle, MainLoopGapsDoNotExpireVisibleSource)
{
	CQmPopupSourceClock Clock;
	Clock.Update(100);
	uint64_t SourceFrame = Clock.Frame();
	for(const uint64_t PerfFrame : {107u, 131u, 1000u})
	{
		Clock.Update(PerfFrame);
		EXPECT_TRUE(QmDropdownSourceAlive(Clock.Frame(), SourceFrame, true));
		SourceFrame = Clock.Frame();
	}
}
TEST(UiV2DropdownLifecycle, RepeatedUpdatesInSameMainLoopDoNotAgeSource)
{
	CQmPopupSourceClock Clock;
	Clock.Update(100);
	const uint64_t SourceFrame = Clock.Frame();
	Clock.Update(108);
	Clock.Update(108);
	Clock.Update(108);
	EXPECT_EQ(Clock.Frame(), SourceFrame + 1);
	EXPECT_TRUE(QmDropdownSourceAlive(Clock.Frame(), SourceFrame, true));
}
TEST(UiV2DropdownLifecycle, MissingSourceExpiresAfterTwoActualUiFrames)
{
	CQmPopupSourceClock Clock;
	Clock.Update(100);
	const uint64_t SourceFrame = Clock.Frame();
	Clock.Update(120);
	EXPECT_TRUE(QmDropdownSourceAlive(Clock.Frame(), SourceFrame, true));
	Clock.Update(140);
	EXPECT_FALSE(QmDropdownSourceAlive(Clock.Frame(), SourceFrame, true));
}
TEST(UiV2DropdownLifecycle, InactiveParentKeepsOpenChildSourceFresh)
{
	EXPECT_TRUE(QmDropdownShouldKeepPopupAliveWhenDisabled(true, false));
	EXPECT_FALSE(QmDropdownShouldKeepPopupAliveWhenDisabled(true, true));
	EXPECT_FALSE(QmDropdownShouldKeepPopupAliveWhenDisabled(false, false));
}
TEST(UiV2TranslateSettings, ChatAndSettingsShareCanonicalChoices)
{
	EXPECT_STREQ(NTranslateUi::LanguageCodes()[0], "zh");
	EXPECT_STREQ(NTranslateUi::LanguageCodes()[4], "zh-TW");
	EXPECT_STREQ(NTranslateUi::BackendCodes()[NTranslateUi::BACKEND_LLM], "llm");
	EXPECT_STREQ(NTranslateUi::BackendCodes()[NTranslateUi::BACKEND_TENCENT_CLOUD], "tencentcloud");
	EXPECT_EQ(NTranslateUi::FindBackendIndex("腾讯云"), NTranslateUi::BACKEND_TENCENT_CLOUD);
	EXPECT_EQ(NTranslateUi::BackendIndexForDisplay("invalid-backend"), NTranslateUi::BACKEND_AUTO);
	char Backend[32] = "腾讯云";
	EXPECT_TRUE(NTranslateUi::NormalizeBackend(Backend, sizeof(Backend)));
	EXPECT_STREQ(Backend, "tencentcloud");
}
TEST(UiV2TranslateSettings, LocalLanguageDetectionOnlyExistsForAutomaticNonTargetMode)
{
	EXPECT_TRUE(NTranslateUi::UsesLocalLanguageDetection(1, 0, 0, 0));
	EXPECT_FALSE(NTranslateUi::UsesLocalLanguageDetection(1, 1, 0, 0));
	EXPECT_TRUE(NTranslateUi::UsesLocalLanguageDetection(0, 0, 1, 0));
	EXPECT_FALSE(NTranslateUi::UsesLocalLanguageDetection(0, 0, 1, 1));
	EXPECT_FALSE(NTranslateUi::UsesLocalLanguageDetection(0, 0, 0, 0));
}
TEST(UiV2TranslateSettings, UnknownCustomCodeIsNotOverwrittenByRedraw)
{
	char aLanguage[16] = "x-custom";
	const int DisplayedIndex = NTranslateUi::LanguageIndexForDisplay(aLanguage);
	EXPECT_FALSE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), DisplayedIndex, DisplayedIndex));
	EXPECT_STREQ(aLanguage, "x-custom");
	EXPECT_TRUE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), DisplayedIndex, 1));
	EXPECT_STREQ(aLanguage, "en");
}
TEST(UiV2TranslateSettings, BackendNormalizationKeepsCanonicalValueAfterRepeatedDraws)
{
	char aBackend[32] = "TENCENTCLOUD";
	EXPECT_TRUE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_STREQ(aBackend, "tencentcloud");
	EXPECT_FALSE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_TRUE(NTranslateUi::CommitBackend(aBackend, sizeof(aBackend), NTranslateUi::BACKEND_TENCENT_CLOUD, NTranslateUi::BACKEND_LIBRETRANSLATE));
	EXPECT_STREQ(aBackend, "libretranslate");
}
TEST(UiV2DropdownPolicy, MapPickerIncludesPopupChromeBeforeTestingEightRowOverflow)
{
	const float OuterHeight = CUi::PopupMenuContentInset();
	const SQmDropdownPopupPolicy NoRows = QmResolveDropdownPopupPolicy(0, 20.0f, 0.0f, false, 0.0f, OuterHeight, 1);
	EXPECT_EQ(NoRows.m_ItemCount, 0);
	EXPECT_NEAR(NoRows.m_PreferredHeight - OuterHeight, 20.0f, 0.001f);
	EXPECT_FALSE(QmDropdownPopupScrollable(NoRows, NoRows.m_PreferredHeight));

	const SQmDropdownPopupPolicy OneRow = QmResolveDropdownPopupPolicy(1, 20.0f, 0.0f, false, 0.0f, OuterHeight, 1);
	EXPECT_EQ(OneRow.m_ItemCount, 1);
	EXPECT_NEAR(OneRow.m_PreferredHeight - OuterHeight, 20.0f, 0.001f);
	EXPECT_NEAR(OneRow.m_ContentHeight, OneRow.m_PreferredHeight, 0.001f);
	EXPECT_FALSE(QmDropdownPopupScrollable(OneRow, OneRow.m_PreferredHeight));

	const SQmDropdownPopupPolicy EightRows = QmResolveDropdownPopupPolicy(8, 20.0f, 0.0f, false, 0.0f, OuterHeight);
	EXPECT_NEAR(EightRows.m_PreferredHeight, 8.0f * 20.0f + OuterHeight, 0.001f);
	EXPECT_NEAR(EightRows.m_ContentHeight, EightRows.m_PreferredHeight, 0.001f);
	EXPECT_FALSE(QmDropdownPopupScrollable(EightRows, EightRows.m_PreferredHeight));

	const SQmDropdownPopupPolicy NineRows = QmResolveDropdownPopupPolicy(9, 20.0f, 0.0f, false, 0.0f, OuterHeight);
	EXPECT_NEAR(NineRows.m_PreferredHeight, EightRows.m_PreferredHeight, 0.001f);
	EXPECT_GT(NineRows.m_ContentHeight, NineRows.m_PreferredHeight);
	EXPECT_TRUE(QmDropdownPopupScrollable(NineRows, NineRows.m_PreferredHeight));
}
TEST(UiV2DropdownPolicy, FirstFrameContentHintMatchesScrollableInnerContent)
{
	const float OuterHeight = CUi::PopupMenuContentInset();
	const SQmDropdownPopupPolicy EightRows = QmResolveDropdownPopupPolicy(8, 20.0f, 5.0f, false, 0.0f, OuterHeight);
	const SQmDropdownPopupPolicy NineRows = QmResolveDropdownPopupPolicy(9, 20.0f, 5.0f, false, 0.0f, OuterHeight);
	EXPECT_FLOAT_EQ(EightRows.m_ContentHeight - OuterHeight, EightRows.m_PreferredHeight - OuterHeight);
	EXPECT_GT(NineRows.m_ContentHeight - OuterHeight, NineRows.m_PreferredHeight - OuterHeight);
}
TEST(UiV2DropdownIntegration, LongPopupConsumesWheelBeforeParent)
{
	CScrollWheelOwnership Ownership;
	int ParentRegion = 0;
	int SelectionPopupContext = 0;
	CQmScrollState ParentState;
	CQmScrollState PopupState;
	const SQmScrollMetrics ParentMetrics{300.0f, 900.0f};
	const SQmScrollMetrics PopupMetrics{160.0f, 320.0f};
	const SQmScrollConfig Config = QmNativeWheelScrollConfig(1.0f, 0.0f);
	const CUIRect ParentRect{0.0f, 0.0f, 300.0f, 300.0f};
	const CUIRect PopupRect{20.0f, 40.0f, 160.0f, 160.0f};
	const vec2 Pointer{50.0f, 80.0f};
	ASSERT_TRUE(Ownership.BeginFrame(41, -120.0f, false));
	QmRegisterWheelOwnerCandidate(Ownership, {&SelectionPopupContext, EUiWheelOwnerPriority::POPUP, PopupRect, true}, Pointer, true);
	QmRegisterWheelOwnerCandidate(Ownership, {&ParentRegion, EUiWheelOwnerPriority::PAGE, ParentRect, true}, Pointer, true);
	float Delta = 0.0f;
	EXPECT_FALSE(QmTryConsumeWheel(Ownership, &ParentRegion, &Delta));
	ASSERT_TRUE(QmTryConsumeWheel(Ownership, &SelectionPopupContext, &Delta));
	PopupState.AddWheelImpulse(Delta, PopupMetrics, Config);
	ParentState.Advance(1.0f / 60.0f, ParentMetrics, Config);
	PopupState.Advance(1.0f / 60.0f, PopupMetrics, Config);
	EXPECT_FLOAT_EQ(ParentState.Offset(), 0.0f);
	EXPECT_GT(PopupState.Offset(), 0.0f);
}
TEST(UiV2DropdownIntegration, ShortPopupHidesRailAndBlocksParentWheel)
{
	const SQmDropdownPopupPolicy Policy = QmResolveDropdownPopupPolicy(4, 20.0f, 5.0f, false, 0.0f, 10.0f);
	EXPECT_FALSE(QmDropdownPopupScrollable(Policy, Policy.m_PreferredHeight));
	CScrollWheelOwnership Ownership;
	int ParentRegion = 0;
	int SelectionPopupContext = 0;
	const CUIRect ParentRect{0.0f, 0.0f, 300.0f, 300.0f};
	const CUIRect PopupRect{20.0f, 40.0f, 160.0f, Policy.m_PreferredHeight};
	const vec2 Pointer{50.0f, 80.0f};
	ASSERT_TRUE(Ownership.BeginFrame(41, -120.0f, false));
	QmRegisterWheelOwnerCandidate(Ownership, {&SelectionPopupContext, EUiWheelOwnerPriority::POPUP, PopupRect, QmDropdownPopupBlocksUnderlying(true)}, Pointer, true);
	QmRegisterWheelOwnerCandidate(Ownership, {&ParentRegion, EUiWheelOwnerPriority::PAGE, ParentRect, true}, Pointer, true);
	float Delta = 0.0f;
	EXPECT_FALSE(QmTryConsumeWheel(Ownership, &ParentRegion, &Delta));
	EXPECT_TRUE(QmTryConsumeWheel(Ownership, &SelectionPopupContext, &Delta));
	EXPECT_FLOAT_EQ(Delta, -120.0f);
}
TEST(UiV2DropdownState, OpensWithCurrentItemAndClosesOnEscape)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 2;

	SQmDropdownUpdateResult Result = State.Update(Input, 3);
	EXPECT_TRUE(Result.m_Opened);
	EXPECT_TRUE(State.IsOpen());
	EXPECT_EQ(State.ActiveIndex(), 2);

	Input = {};
	Input.m_KeyEscape = true;
	Result = State.Update(Input, 3);
	EXPECT_TRUE(Result.m_Closed);
	EXPECT_FALSE(State.IsOpen());
	EXPECT_EQ(State.ActiveIndex(), -1);
}
TEST(UiV2DropdownSelection, UnchangedEntriesCommitAcrossDifferentStringStorage)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A", "13: Player B"};
	const char *apEntries[] = {"None", "7: Player A", "13: Player B"};
	EXPECT_EQ(QmResolveDropdownSelection(0, 2, vPopupEntries, apEntries, 3), 2);
}
TEST(UiV2DropdownSelection, RemovedEntryCancelsPendingSelectionEvenWhenIndexStillFits)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A", "13: Player B"};
	const char *apEntries[] = {"None", "13: Player B"};
	EXPECT_FALSE(QmDropdownEntriesMatch(vPopupEntries, apEntries, 2));
	EXPECT_EQ(QmResolveDropdownSelection(0, 1, vPopupEntries, apEntries, 2), 0);
}
TEST(UiV2DropdownSelection, ReorderedEntriesCancelPendingSelection)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A", "13: Player B"};
	const char *apEntries[] = {"None", "13: Player B", "7: Player A"};
	EXPECT_FALSE(QmDropdownEntriesMatch(vPopupEntries, apEntries, 3));
	EXPECT_EQ(QmResolveDropdownSelection(0, 1, vPopupEntries, apEntries, 3), 0);
}
TEST(UiV2DropdownSelection, ChangedEntryCancelsPendingSelection)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A"};
	const char *apEntries[] = {"None", "7: Player B"};
	EXPECT_FALSE(QmDropdownEntriesMatch(vPopupEntries, apEntries, 2));
	EXPECT_EQ(QmResolveDropdownSelection(0, 1, vPopupEntries, apEntries, 2), 0);
}
TEST(UiV2DropdownSelection, AddedEntryCancelsPendingSelection)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A"};
	const char *apEntries[] = {"None", "7: Player A", "13: Player B"};
	EXPECT_EQ(QmResolveDropdownSelection(0, 1, vPopupEntries, apEntries, 3), 0);
}
TEST(UiV2DropdownSelection, EmptySourceRejectsPendingSelection)
{
	const std::vector<std::string> vPopupEntries{"7: Player A"};
	EXPECT_FALSE(QmDropdownEntriesMatch(vPopupEntries, nullptr, 0));
	EXPECT_EQ(QmResolveDropdownSelection(-1, 0, vPopupEntries, nullptr, 0), -1);
}
TEST(UiV2DropdownSelection, OutOfRangePopupSelectionKeepsCurrentSelection)
{
	const std::vector<std::string> vPopupEntries{"None", "7: Player A"};
	const char *apEntries[] = {"None", "7: Player A"};
	EXPECT_EQ(QmResolveDropdownSelection(1, 2, vPopupEntries, apEntries, 2), 1);
	EXPECT_EQ(QmResolveDropdownSelection(1, -1, vPopupEntries, apEntries, 2), 1);
}
TEST(UiV2DropdownPointer, FirstPressUsesCurrentHitWithoutPriorHover)
{
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(0, 0, false), BUTTONFLAG_LEFT, false), -1);
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(BUTTONFLAG_LEFT, 0, false), BUTTONFLAG_LEFT, true), 0);
}
TEST(UiV2DropdownPointer, DraggingHeldButtonIntoTriggerDoesNotStartPress)
{
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(BUTTONFLAG_LEFT, 0, false), BUTTONFLAG_LEFT, false), -1);
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(BUTTONFLAG_LEFT, BUTTONFLAG_LEFT, false), BUTTONFLAG_LEFT, true), -1);
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(0, BUTTONFLAG_LEFT, false), BUTTONFLAG_LEFT, true), -1);
}
TEST(UiV2DropdownPointer, BlockingPopupPreventsUnderlyingTriggerPress)
{
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(BUTTONFLAG_LEFT, 0, true), BUTTONFLAG_LEFT, true), -1);
}
TEST(UiV2DropdownPointer, OtherMouseButtonsDoNotStartLeftButtonTrigger)
{
	EXPECT_EQ(QmButtonCurrentPress(QmResolvePointerButtons(BUTTONFLAG_RIGHT, 0, false), BUTTONFLAG_LEFT, true), -1);
}
TEST(UiV2DropdownState, InvalidCurrentItemFallsBackToFirstItem)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 9;

	const SQmDropdownUpdateResult Result = State.Update(Input, 3);
	EXPECT_TRUE(Result.m_Opened);
	EXPECT_EQ(State.ActiveIndex(), 0);
}
TEST(UiV2DropdownState, KeyboardNavigationWrapsAndEnterSelects)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	State.Update(Input, 3);

	Input = {};
	Input.m_KeyUp = true;
	SQmDropdownUpdateResult Result = State.Update(Input, 3);
	EXPECT_FALSE(Result.m_Selected);
	EXPECT_EQ(State.ActiveIndex(), 2);

	Input = {};
	Input.m_KeyDown = true;
	Result = State.Update(Input, 3);
	EXPECT_EQ(State.ActiveIndex(), 0);

	Input = {};
	Input.m_KeyEnter = true;
	Result = State.Update(Input, 3);
	EXPECT_TRUE(Result.m_Selected);
	EXPECT_EQ(Result.m_SelectedIndex, 0);
	EXPECT_TRUE(Result.m_Closed);
	EXPECT_FALSE(State.IsOpen());
}
TEST(UiV2DropdownState, MouseHoverAndClickSelectsHoveredItem)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	State.Update(Input, 4);

	Input = {};
	Input.m_HoveredIndex = 2;
	SQmDropdownUpdateResult Result = State.Update(Input, 4);
	EXPECT_FALSE(Result.m_Selected);
	EXPECT_EQ(State.ActiveIndex(), 2);

	Input.m_MouseSelectPressed = true;
	Result = State.Update(Input, 4);
	EXPECT_TRUE(Result.m_Selected);
	EXPECT_EQ(Result.m_SelectedIndex, 2);
	EXPECT_FALSE(State.IsOpen());
}

TEST(UiV2DropdownLifecycle, SourceFrameGraceDoesNotOverflowAtMaximumFrame)
{
	const uint64_t LastFrame = std::numeric_limits<uint64_t>::max();
	EXPECT_TRUE(QmDropdownSourceAlive(LastFrame, LastFrame, true));
	EXPECT_TRUE(QmDropdownSourceAlive(LastFrame, LastFrame - 1, true));
	EXPECT_FALSE(QmDropdownSourceAlive(LastFrame, LastFrame - 2, true));
	EXPECT_FALSE(QmDropdownSourceAlive(0, LastFrame, true));
}

TEST(UiV2DropdownState, OutsideClickCancelsWithoutSelectingAndAllowsReopening)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 2;
	ASSERT_TRUE(State.Update(Input, 4).m_Opened);
	Input = {};
	Input.m_ClickOutside = true;
	const auto Cancel = State.Update(Input, 4);
	EXPECT_TRUE(Cancel.m_Closed);
	EXPECT_FALSE(Cancel.m_Selected);
	EXPECT_FALSE(State.IsOpen());
	EXPECT_EQ(State.ActiveIndex(), -1);
	EXPECT_FALSE(State.Update(Input, 4).m_Closed);
	Input = {};
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 1;
	EXPECT_TRUE(State.Update(Input, 4).m_Opened);
	EXPECT_EQ(State.ActiveIndex(), 1);
}

TEST(UiV2DropdownState, DisablingClosesAndReopeningUsesTheCurrentSelection)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 2;
	ASSERT_TRUE(State.Update(Input, 3).m_Opened);
	EXPECT_TRUE(State.Disable(true));
	EXPECT_FALSE(State.IsOpen());
	EXPECT_EQ(State.ActiveIndex(), -1);
	EXPECT_FALSE(State.Disable(false));
	Input.m_InitialIndex = 0;
	EXPECT_TRUE(State.Update(Input, 3).m_Opened);
	EXPECT_EQ(State.ActiveIndex(), 0);
}

TEST(UiV2DropdownState, ShrinkingEntriesClampsSelectionAndEmptyEntriesCancel)
{
	CQmDropdownState State;
	SQmDropdownInput Input;
	Input.m_TogglePressed = true;
	Input.m_InitialIndex = 3;
	ASSERT_TRUE(State.Update(Input, 4).m_Opened);
	Input = {};
	EXPECT_FALSE(State.Update(Input, 2).m_Closed);
	EXPECT_EQ(State.ActiveIndex(), 1);
	const auto Result = State.Update(Input, 0);
	EXPECT_TRUE(Result.m_Closed);
	EXPECT_FALSE(Result.m_Selected);
	EXPECT_FALSE(State.IsOpen());
}

TEST(UiV2DropdownPopupSelection, InactiveParentDoesNotNavigateOrSubmitButActiveChildDoes)
{
	int ActiveIndex = 1;
	SQmDropdownInput Input;
	Input.m_KeyDown = true;
	Input.m_KeyEnter = true;
	const auto Parent = QmUpdateDropdownPopupSelection(Input, 3, false, ActiveIndex);
	EXPECT_EQ(ActiveIndex, 1);
	EXPECT_FALSE(Parent.m_Selected);
	EXPECT_FALSE(Parent.m_Closed);
	const auto Child = QmUpdateDropdownPopupSelection(Input, 3, true, ActiveIndex);
	EXPECT_EQ(ActiveIndex, 2);
	EXPECT_TRUE(Child.m_Selected);
	EXPECT_EQ(Child.m_SelectedIndex, 2);
	EXPECT_TRUE(Child.m_Closed);
}

TEST(UiV2DropdownPopupSelection, EscapeCancelsEvenWhenEnterIsPressed)
{
	int ActiveIndex = 1;
	SQmDropdownInput Input;
	Input.m_KeyEscape = true;
	Input.m_KeyEnter = true;
	const auto Result = QmUpdateDropdownPopupSelection(Input, 3, true, ActiveIndex);
	EXPECT_TRUE(Result.m_Closed);
	EXPECT_FALSE(Result.m_Selected);
}

TEST(UiV2DropdownPopupSelection, MouseAndEnterCommitOnlyOneHoveredSelection)
{
	int ActiveIndex = 0;
	SQmDropdownInput Input;
	Input.m_MouseSelectPressed = true;
	Input.m_HoveredIndex = 2;
	Input.m_KeyEnter = true;
	const auto Result = QmUpdateDropdownPopupSelection(Input, 3, true, ActiveIndex);
	EXPECT_TRUE(Result.m_Selected);
	EXPECT_EQ(Result.m_SelectedIndex, 2);
	EXPECT_TRUE(Result.m_Closed);
}

TEST(UiV2PopupPointer, BlockingPopupClosesOnOutsidePressWithoutCapture)
{
	SQmPopupPointerInput Input;
	Input.m_Active = true;
	// 单元层验证指针状态机的阻断输入；公共面板属性与关闭行为由真实 UI 集成测试验证。
	Input.m_BlockUnderlying = true;
	Input.m_Pressed = true;
	Input.m_Held = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CLOSE);
	Input.m_Inside = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::NONE);
}

TEST(UiV2PopupPointer, PressOutsideChildKeepsParentButOutsideGroupClosesBoth)
{
	SQmPopupPointerInput Input;
	Input.m_Active = true;
	Input.m_BlockUnderlying = true;
	Input.m_Pressed = true;
	Input.m_Held = true;
	Input.m_InsideGroup = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CLOSE);
	Input.m_InsideGroup = false;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CLOSE_GROUP);
	Input.m_Active = false;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::NONE);
}

TEST(UiV2PopupPointer, CapturedReleaseOutsideGroupClosesAllWithoutASecondPress)
{
	SQmPopupPointerInput Input;
	Input.m_Active = true;
	Input.m_Captured = true;
	Input.m_InsideGroup = false;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CLOSE_GROUP);
	Input.m_Inside = true;
	Input.m_InsideGroup = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::RELEASE);
}

TEST(UiV2PopupPointer, NonBlockingPopupCapturesPressThenClosesOnOutsideRelease)
{
	SQmPopupPointerInput Input;
	Input.m_Active = true;
	Input.m_Pressed = true;
	Input.m_Held = true;
	Input.m_Hot = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CAPTURE);
	Input.m_Pressed = false;
	Input.m_Captured = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::NONE);
	Input.m_Held = false;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::CLOSE);
	Input.m_Inside = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::RELEASE);
}

TEST(UiV2PopupPointer, InactiveParentCannotCloseOrCaptureItsActiveChildInput)
{
	SQmPopupPointerInput Input;
	Input.m_BlockUnderlying = true;
	Input.m_Pressed = true;
	Input.m_Held = true;
	Input.m_Hot = true;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::NONE);
	Input.m_Captured = true;
	Input.m_Held = false;
	EXPECT_EQ(QmResolvePopupPointerAction(Input), EQmPopupPointerAction::NONE);
}

TEST(UiV2PopupInputScope, NestedActiveScopesRestoreDepthAfterLeavingEachLayer)
{
	int Depth = 0;
	{
		CQmPopupInputScope Parent(Depth, true);
		EXPECT_EQ(Depth, 1);
		{
			CQmPopupInputScope Inactive(Depth, false);
			EXPECT_EQ(Depth, 1);
			CQmPopupInputScope Child(Depth, true);
			EXPECT_EQ(Depth, 2);
		}
		EXPECT_EQ(Depth, 1);
	}
	EXPECT_EQ(Depth, 0);
}

TEST(UiV2PopupInputScope, ExplicitReleaseAndDestructorReleaseDepthOnlyOnce)
{
	int Depth = 0;
	{
		CQmPopupInputScope Scope(Depth, true);
		EXPECT_EQ(Depth, 1);
		Scope.Release();
		EXPECT_EQ(Depth, 0);
		Scope.Release();
		EXPECT_EQ(Depth, 0);
	}
	EXPECT_EQ(Depth, 0);
}

TEST(UiV2TranslateSettings, MymemorySurvivesSharedUiNormalizationAndCanBeSelected)
{
	char aBackend[32] = "MYMEMORY";
	EXPECT_TRUE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_STREQ(aBackend, "mymemory");
	EXPECT_EQ(NTranslateUi::BackendIndexForDisplay(aBackend), NTranslateUi::BACKEND_MYMEMORY);
	EXPECT_FALSE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_TRUE(NTranslateUi::CommitBackend(aBackend, sizeof(aBackend), NTranslateUi::BACKEND_MYMEMORY, NTranslateUi::BACKEND_LLM));
	EXPECT_STREQ(aBackend, "llm");
	EXPECT_TRUE(NTranslateUi::CommitBackend(aBackend, sizeof(aBackend), NTranslateUi::BACKEND_LLM, NTranslateUi::BACKEND_MYMEMORY));
	EXPECT_STREQ(aBackend, "mymemory");
}

TEST(UiV2TranslateSettings, CustomLanguageCanSelectFirstPresetWithoutLosingItOnRedraw)
{
	char aLanguage[16] = "uk";
	const int Custom = NTranslateUi::LanguageIndexForDisplay(aLanguage);
	EXPECT_EQ(Custom, NTranslateUi::LANGUAGE_COUNT);
	EXPECT_FALSE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), Custom, Custom));
	EXPECT_FALSE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), Custom, -1));
	EXPECT_STREQ(aLanguage, "uk");
	EXPECT_TRUE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), Custom, 0));
	EXPECT_STREQ(aLanguage, "zh");
	EXPECT_EQ(NTranslateUi::LanguageIndexForDisplay(aLanguage), 0);
	EXPECT_FALSE(NTranslateUi::CommitLanguage(aLanguage, sizeof(aLanguage), 0, NTranslateUi::LANGUAGE_COUNT));
	EXPECT_STREQ(aLanguage, "zh");
}

TEST(UiV2TranslateSettings, UnknownBackendFallsBackToAutomaticOnRedraw)
{
	char aBackend[32] = "future-service";
	EXPECT_EQ(NTranslateUi::BackendIndexForDisplay(aBackend), NTranslateUi::BACKEND_AUTO);
	EXPECT_TRUE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_STREQ(aBackend, "auto");
	EXPECT_EQ(NTranslateUi::BackendIndexForDisplay(aBackend), NTranslateUi::BACKEND_AUTO);
}

TEST(UiV2TranslateSettings, CustomSourceCanReturnToAutoAndKeepsStandardChoices)
{
	char aSource[16] = "uk";
	const int Custom = NTranslateUi::SourceLanguageIndexForDisplay(aSource);
	EXPECT_EQ(Custom, NTranslateUi::SOURCE_LANGUAGE_COUNT);
	EXPECT_FALSE(NTranslateUi::CommitSourceLanguage(aSource, sizeof(aSource), Custom, Custom));
	EXPECT_TRUE(NTranslateUi::CommitSourceLanguage(aSource, sizeof(aSource), Custom, 0));
	EXPECT_STREQ(aSource, "auto");
	const auto Names = NTranslateUi::NamesWithCustom(NTranslateUi::LanguageNames());
	ASSERT_EQ(Names.size(), NTranslateUi::LANGUAGE_COUNT + 1);
	for(int i = 0; i < NTranslateUi::LANGUAGE_COUNT; ++i)
		EXPECT_STREQ(Names[i], NTranslateUi::LanguageNames()[i]);
	EXPECT_STREQ(Names.back(), Localize("Custom…"));
}

TEST(UiV2DropdownLifecycle, InactiveParentRefreshesLiveRegistryAcrossMultipleFrames)
{
	struct SEntry
	{
		const SPopupMenuId *m_pId;
		bool m_Closing;
		SPopupMenuProperties m_Props;
		int m_Selection;
	};
	SPopupMenuId Parent, Child;
	CQmPopupSourceClock Clock;
	Clock.Update(400);
	SPopupMenuProperties SourceProps;
	SourceProps.m_RequireSourceRefresh = true;
	SourceProps.m_SourceFrame = Clock.Frame();
	std::vector<SEntry> Popups{{&Parent, false, {}, -1}, {&Child, false, SourceProps, 3}};
	for(uint64_t PerfFrame = 410; PerfFrame < 480; PerfFrame += 10)
	{
		SCOPED_TRACE(PerfFrame);
		Clock.Update(PerfFrame);
		const uint64_t Frame = Clock.Frame();
		EXPECT_TRUE(QmDropdownSourceAlive(Frame, Popups[1].m_Props.m_SourceFrame, true));
		SourceProps.m_SourceFrame = Frame;
		ASSERT_TRUE(QmRefreshPopupSource(Popups, &Child, SourceProps.m_RequireSourceRefresh, Frame));
		EXPECT_TRUE(QmDropdownSourceAlive(Frame, Popups[1].m_Props.m_SourceFrame, true));
		EXPECT_TRUE(QmDropdownSourceAlive(Frame + 1, Popups[1].m_Props.m_SourceFrame, true));
		EXPECT_EQ(Popups[1].m_Selection, 3);
		EXPECT_EQ(Popups[0].m_Props.m_SourceFrame, 0u);
	}
	Clock.Update(480);
	Clock.Update(490);
	EXPECT_FALSE(QmDropdownSourceAlive(Clock.Frame(), Popups[1].m_Props.m_SourceFrame, true));
}

TEST(UiV2DropdownLifecycle, SourceRefreshDoesNotReopenClosingOrMissingPopup)
{
	struct SEntry
	{
		const SPopupMenuId *m_pId;
		bool m_Closing;
		SPopupMenuProperties m_Props;
	};
	SPopupMenuId Closing, Missing;
	std::vector<SEntry> Popups{{&Closing, true, {}}};
	EXPECT_FALSE(QmRefreshPopupSource(Popups, &Closing, true, 60));
	EXPECT_FALSE(QmRefreshPopupSource(Popups, &Missing, true, 60));
	EXPECT_EQ(Popups[0].m_Props.m_SourceFrame, 0u);
	EXPECT_TRUE(Popups[0].m_Closing);
}

TEST(UiV2PopupPointer, BlockingLayerHidesPressHoldAndPreviousReleaseFromUnderlyingPage)
{
	for(unsigned Current : {0u, 1u, 3u, 7u})
	{
		const auto Blocked = QmResolvePointerButtons(Current, 7, true);
		for(int Button = 0; Button < 3; ++Button)
		{
			EXPECT_EQ(Blocked.Held(Button), 0);
			EXPECT_EQ(Blocked.Previous(Button), 0);
			EXPECT_EQ(Blocked.Pressed(Button), 0);
		}
	}
}

TEST(UiV2PopupPointer, ActivePopupScopeReadsRealInputAndOutsidePageRemainsBlocked)
{
	int Depth = 0;
	{
		CQmPopupInputScope Popup(Depth, true);
		const auto Buttons = QmResolvePointerButtons(1, 0, Depth == 0);
		EXPECT_EQ(Buttons.Pressed(0), 1);
		EXPECT_EQ(Buttons.Held(0), 1);
	}
	EXPECT_EQ(QmResolvePointerButtons(1, 0, Depth == 0).Pressed(0), 0);
	// 关闭时仍按住，不产生新的按下沿；释放后下一次点击正常恢复。
	EXPECT_EQ(QmResolvePointerButtons(1, 1, false).Pressed(0), 0);
	EXPECT_EQ(QmResolvePointerButtons(0, 1, false).Previous(0), 1);
	EXPECT_EQ(QmResolvePointerButtons(1, 0, false).Pressed(0), 1);
}

TEST(UiV2TranslateSettings, BaiduCanBeSelectedAndRestoredAcrossSharedMenus)
{
	char aBackend[32] = "mymemory";
	const int Previous = NTranslateUi::BackendIndexForDisplay(aBackend);
	EXPECT_TRUE(NTranslateUi::CommitBackend(aBackend, sizeof(aBackend), Previous, NTranslateUi::BACKEND_BAIDU));
	EXPECT_STREQ(aBackend, "baidu");
	EXPECT_EQ(NTranslateUi::BackendIndexForDisplay(aBackend), NTranslateUi::BACKEND_BAIDU);
	EXPECT_FALSE(NTranslateUi::NormalizeBackend(aBackend, sizeof(aBackend)));
	EXPECT_TRUE(NTranslateUi::CommitBackend(aBackend, sizeof(aBackend), NTranslateUi::BACKEND_BAIDU, Previous));
	EXPECT_STREQ(aBackend, "mymemory");
}

TEST_F(CQmDropdownVisualStyleTest, DefaultAndSettingsDropdownsUseTheSameConfiguredRoles)
{
	// 选中项已并入强调色：默认样式取配置里的强调色，这里必须用同一个来源，
	// 否则「默认 vs 设置页」比较的是两个不同的强调色。
	const SUiTheme Theme = ResolveUiTheme(ColorHSLA(0.2f, 0.5f, 0.4f), 0.75f, ColorHSLA(g_Config.m_QmUiAccentColor));
	const SQmDropdownVisualStyle Default;
	const SQmDropdownVisualStyle Settings = QmSettingsDropdownVisualStyle(Theme, color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardBorderColor, true)));
	EXPECT_EQ(Default.m_TriggerColor, Settings.m_TriggerColor);
	EXPECT_EQ(Default.m_PopupBackgroundColor, Settings.m_PopupBackgroundColor);
	EXPECT_EQ(Default.m_PopupBorderColor, Settings.m_PopupBorderColor);
	EXPECT_EQ(Default.m_ActiveEntryColor, Settings.m_ActiveEntryColor);
}

TEST_F(CQmDropdownVisualStyleTest, ReconstructedDefaultStyleReflectsChangedOpacity)
{
	const SQmDropdownVisualStyle Before;
	g_Config.m_QmUiControlOpacity = 0;
	g_Config.m_QmUiLayerOpacity = 80;
	const SQmDropdownVisualStyle After;
	EXPECT_FLOAT_EQ(After.m_TriggerColor.a, 0.0f);
	EXPECT_FLOAT_EQ(After.m_PopupBackgroundColor.a, 0.8f);
	EXPECT_GT(Before.m_TriggerColor.a, After.m_TriggerColor.a);
	EXPECT_LT(Before.m_PopupBackgroundColor.a, After.m_PopupBackgroundColor.a);
}

TEST(QmDropdownSearch, FiltersUnicodeNamesAndReturnsOriginalIndex)
{
	CQmDropdownSearch Search;
	const std::vector<std::string> Names{"Default", "Arial", "思源黑体", "Source Han Sans", "Arial Narrow"};
	ASSERT_TRUE(Search.Update(Names, "aRiAl"));
	EXPECT_EQ(Search.Indices(), (std::vector<int>{1, 4}));
	EXPECT_EQ(Search.SourceIndex(1), 4);
	EXPECT_EQ(Search.SourceIndex(-1), -1);
	EXPECT_EQ(Search.SourceIndex(2), -1);
	ASSERT_TRUE(Search.Update(Names, "黑体"));
	EXPECT_EQ(Search.Indices(), (std::vector<int>{2}));
}

TEST(QmDropdownSearch, EmptyAndMissingQueryNeverSelectAnUnrelatedEntry)
{
	CQmDropdownSearch Search;
	const std::vector<std::string> Names{"Arial", "Verdana"};
	ASSERT_TRUE(Search.Update(Names, "unknown"));
	EXPECT_TRUE(Search.Indices().empty());
	EXPECT_EQ(Search.SourceIndex(0), -1);
	ASSERT_TRUE(Search.Update(Names, ""));
	EXPECT_EQ(Search.Indices(), (std::vector<int>{0, 1}));
	EXPECT_FALSE(Search.Update(Names, ""));
	ASSERT_TRUE(Search.Update({}, ""));
	EXPECT_EQ(Search.SourceIndex(0), -1);
}

TEST(QmDropdownSearch, SourceChangeAndReopeningDiscardStaleMatches)
{
	CQmDropdownSearch Search;
	ASSERT_TRUE(Search.Update({"Default", "Arial", "Verdana"}, "Arial"));
	EXPECT_EQ(Search.SourceIndex(0), 1);
	ASSERT_TRUE(Search.Update({"Arial", "Verdana"}, "Arial"));
	EXPECT_EQ(Search.SourceIndex(0), 0);
	Search.Reset();
	ASSERT_TRUE(Search.Update({"Arial", "Verdana"}, ""));
	EXPECT_EQ(Search.Indices().size(), 2u);
}

TEST(QmDropdownRadius, TriggerAndEntryShareTheCapsuleDerivation)
{
	// 常见行高：20 高的触发按钮得到 10、24 高的得到 12——完整胶囊端头，
	// 不再是固定 radius::BASE(8) 的圆角矩形；弹层条目取同一档，展开前后不跳形。
	EXPECT_FLOAT_EQ(QmDropdownEntryRadius(20.0f), 10.0f);
	EXPECT_FLOAT_EQ(QmDropdownEntryRadius(24.0f), 12.0f);
	for(const float RowHeight : {12.0f, 16.0f, 20.0f, 24.0f, 28.0f})
		EXPECT_FLOAT_EQ(QmDropdownEntryRadius(RowHeight), ui_token::list::RowRadius(RowHeight));
	// 高行停在上限档，不再继续长大；非正行高不产生负半径。
	EXPECT_FLOAT_EQ(QmDropdownEntryRadius(40.0f), ui_token::radius::CARD);
	EXPECT_FLOAT_EQ(QmDropdownEntryRadius(0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmDropdownEntryRadius(-8.0f), 0.0f);
}
