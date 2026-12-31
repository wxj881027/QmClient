// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/system.h>

#include <engine/client/friends.h>
#include <engine/client/serverbrowser.h>
#include <engine/client/serverbrowser_http.h>
#include <engine/client/serverbrowser_http_parse.h>
#include <engine/client/serverbrowser_ping_cache.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/masterserver.h>

#include <game/client/components/qmclient/browser_column_layout.h>
#include <game/client/components/qmclient/browser_friend_list.h>
#include <game/client/components/qmclient/browser_status_layout.h>

#include <gtest/gtest.h>
#include <test/support/serverbrowser_test_access.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
	template<size_t NumColumns>
	void ExpectBrowserColumnWidths(const std::array<SQmBrowserColumnSizing, NumColumns> &aColumns, const std::array<float, NumColumns> &aExpected)
	{
		for(size_t i = 0; i < NumColumns; ++i)
		{
			SCOPED_TRACE(i);
			EXPECT_FLOAT_EQ(aColumns[i].m_Width, aExpected[i]);
			EXPECT_GE(aColumns[i].m_Width, aColumns[i].m_MinWidth);
			EXPECT_LE(aColumns[i].m_Width, aColumns[i].m_MaxWidth);
		}
	}
}

TEST(ServerBrowserColumnLayout, GrowingTakesWidthFromLargestRightSpareFirst)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 40), std::array{140.0f, 140.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, GrowingSharesAfterRightColumnsReachSameSpare)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 80), std::array{180.0f, 110.0f, 110.0f});
}

TEST(ServerBrowserColumnLayout, EqualSpareSharesEvenWhenAbsoluteWidthsDiffer)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {160, 40, 300, 100}, {110, 40, 300, 50}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 20), std::array{120.0f, 150.0f, 100.0f});
}

TEST(ServerBrowserColumnLayout, GrowingSkipsRightColumnAfterItReachesMinimum)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {120, 110, 300, 40}, {100, 40, 300, 80}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 50), std::array{130.0f, 110.0f, 80.0f});
}

TEST(ServerBrowserColumnLayout, GrowingStopsAtSelectedColumnMaximum)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 120, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 100), std::array{120.0f, 160.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, GrowingStopsWhenRightColumnsHaveNoRemainingWidth)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {110, 100, 300, 100}, {90, 80, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 100), std::array{110.0f, 100.0f, 90.0f});
}

TEST(ServerBrowserColumnLayout, GrowingUsesOnlyBlankSpaceWithinFixedTotal)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{4, 2, 20, 4}, {8, 2, 20, 6}, {8, 2, 20, 8}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 4), std::array{6.0f, 6.0f, 8.0f});
}

TEST(ServerBrowserColumnLayout, GrowingStopsWhenRightColumnsOnlyFitOrAlreadyClipContent)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {80, 40, 300, 80}, {90, 40, 300, 120}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 50), std::array{100.0f, 80.0f, 90.0f});
}

TEST(ServerBrowserColumnLayout, AlreadyClippedSelectedColumnCanGrowButCannotShrink)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{80, 40, 300, 120}, {180, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{80.0f, 180.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 0), std::array{80.0f, 180.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 40), std::array{120.0f, 140.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingFillsMostCrowdedRightColumnFirst)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 10, 300, 60}, {80, 40, 300, 140}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{60.0f, 120.0f, 100.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingFillsNegativeSpareBeforeSharingPositiveSpare)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 10, 300, 20}, {80, 40, 300, 140}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -80), std::array{20.0f, 150.0f, 110.0f});
}

TEST(ServerBrowserColumnLayout, EquallyCrowdedColumnsShareReleasedWidth)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 10, 300, 80}, {80, 40, 300, 120}, {50, 40, 300, 90}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -20), std::array{80.0f, 90.0f, 60.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingContinuesAfterCrowdedColumnReachesMaximum)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 10, 300, 60}, {80, 40, 90, 140}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{60.0f, 90.0f, 130.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingStopsAtSelectedColumnMinimum)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 80, 300, 60}, {80, 40, 300, 140}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -100), std::array{80.0f, 100.0f, 100.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingStopsAtContentWidthAboveConfiguredMinimum)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{100, 40, 300, 80}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -50), std::array{80.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, NextPressCanUseSpaceReleasedByShorterContent)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{100, 40, 300, 80}, {100, 40, 300, 100}}};
	auto NextPress = QmBrowserResizeColumns(aColumns, 0, -50);
	ExpectBrowserColumnWidths(NextPress, std::array{80.0f, 120.0f});
	EXPECT_FLOAT_EQ(NextPress[0].m_MinWidth, 40.0f);
	EXPECT_FLOAT_EQ(NextPress[1].m_MinWidth, 40.0f);
	NextPress[0].m_PreferredWidth = 60;
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(NextPress, 0, -50), std::array{60.0f, 140.0f});
}

TEST(ServerBrowserColumnLayout, ShrinkingStopsWhenAllRightColumnsReachMaximum)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 10, 300, 40}, {80, 40, 90, 140}, {100, 40, 110, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -100), std::array{80.0f, 90.0f, 110.0f});
}

TEST(ServerBrowserColumnLayout, DraggingKeepsColumnsToLeftUnchanged)
{
	const std::array<SQmBrowserColumnSizing, 4> aColumns{{{77, 20, 300, 100}, {100, 40, 300, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 1, 40), std::array{77.0f, 140.0f, 140.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, FixedIconIsSkippedInBothDirections)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 40}, {20, 20, 20, 200}, {100, 50, 200, 50}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 40), std::array{140.0f, 20.0f, 60.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{60.0f, 20.0f, 140.0f});
}

TEST(ServerBrowserColumnLayout, FixedSelectedColumnCannotBeResized)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{20, 20, 20, 20}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 40), std::array{20.0f, 100.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{20.0f, 100.0f});
}

TEST(ServerBrowserColumnLayout, FixedRightColumnsCannotCompensateADrag)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{100, 40, 300, 40}, {20, 20, 20, 20}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, 40), std::array{100.0f, 20.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 0, -40), std::array{100.0f, 20.0f});
}

TEST(ServerBrowserColumnLayout, LastColumnHasNoResizableOuterBoundary)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{100, 40, 300, 100}, {80, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 1, 40), std::array{100.0f, 80.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 1, -40), std::array{100.0f, 80.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aColumns, 2, 40), std::array{100.0f, 80.0f});
}

TEST(ServerBrowserColumnLayout, FittingExactBudgetPreservesConfiguredWidths)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, 400), std::array{100.0f, 180.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, FittingNarrowerViewportTakesLargestSpareFirst)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{100, 40, 300, 100}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, 360), std::array{100.0f, 140.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, FittingWiderViewportFillsMostCrowdedColumnFirst)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{80, 40, 300, 140}, {100, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, 220), std::array{120.0f, 100.0f});
}

TEST(ServerBrowserColumnLayout, BelowMinimumBudgetUsesEffectiveMinimumsAndStopsDragging)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{20, 20, 20, 20}, {100, 60, 300, 100}, {80, 40, 200, 80}}};
	const auto Fitted = QmBrowserFitColumns(aColumns, 60);
	ExpectBrowserColumnWidths(Fitted, std::array{10.0f, 30.0f, 20.0f});
	EXPECT_FLOAT_EQ(Fitted[0].m_MaxWidth, 10.0f);
	EXPECT_FLOAT_EQ(Fitted[1].m_MinWidth, 30.0f);
	EXPECT_FLOAT_EQ(Fitted[2].m_MinWidth, 20.0f);
	EXPECT_FLOAT_EQ(Fitted[1].m_PreferredWidth, 100.0f);
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(Fitted, 1, 20), std::array{10.0f, 30.0f, 20.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(Fitted, 1, -20), std::array{10.0f, 30.0f, 20.0f});
}

TEST(ServerBrowserColumnLayout, BeyondMaximumBudgetExpandsOnlyFlexibleColumns)
{
	const std::array<SQmBrowserColumnSizing, 3> aColumns{{{20, 20, 20, 20}, {80, 40, 100, 140}, {80, 40, 100, 100}}};
	const auto Fitted = QmBrowserFitColumns(aColumns, 300);
	ExpectBrowserColumnWidths(Fitted, std::array{20.0f, 160.0f, 120.0f});
	EXPECT_FLOAT_EQ(Fitted[0].m_MaxWidth, 20.0f);
	EXPECT_FLOAT_EQ(Fitted[0].m_MinWidth, 20.0f);
	EXPECT_GT(Fitted[1].m_MaxWidth, 100.0f);
}

TEST(ServerBrowserColumnLayout, AllFixedColumnsLeaveUnusedWideViewportSpace)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{20, 20, 20, 20}, {30, 30, 30, 30}}};
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, 100), std::array{20.0f, 30.0f});
}

TEST(ServerBrowserColumnLayout, WideViewportKeepsDifficultyResizable)
{
	using namespace qm_browser_column;
	struct SDefaultColumn
	{
		EId m_Id;
		float m_Width;
	};
	const SDefaultColumn aDefaults[] = {
		{FLAG_LOCK, 14.0f},
		{FLAG_FAV, 20.0f},
		{COMMUNITY, 28.0f},
		{NAME, 120.0f},
		{MAP, 120.0f},
		{DIFFICULTY, 80.0f},
		{GAMETYPE, 68.0f},
		{FRIENDS, 14.0f},
		{PLAYERS, 40.0f},
		{QM_CLIENTS, 24.0f},
		{PING, 30.0f},
	};
	// 生产布局数组按默认视觉序传入，列 ID 只用于取配置上下限。
	constexpr size_t MapIndex = 4;
	constexpr size_t DifficultyIndex = 5;
	constexpr size_t GametypeIndex = 6;
	static_assert(std::size(aDefaults) == COUNT);
	std::array<SQmBrowserColumnSizing, COUNT> aColumns{};
	for(size_t i = 0; i < std::size(aDefaults); ++i)
	{
		const auto &Column = aDefaults[i];
		const bool Fixed = Column.m_Id == FLAG_LOCK || Column.m_Id == FLAG_FAV || Column.m_Id == COMMUNITY;
		aColumns[i] = {Column.m_Width, Fixed ? Column.m_Width : MinWidth(Column.m_Id), Fixed ? Column.m_Width : MaxWidth(Column.m_Id), Column.m_Width};
	}

	// 3840×2160 窗口在扣除面板、社区栏与滚动条预留后的典型列宽预算。
	const auto Fitted = QmBrowserFitColumns(aColumns, 2400.0f);
	EXPECT_LT(Fitted[DifficultyIndex].m_Width, MaxWidth(DIFFICULTY));
	EXPECT_GT(Fitted[DifficultyIndex].m_Width, 300.0f);

	// 按压帧会测量可见内容，把期望宽度从配置值换成内容宽度。
	auto Measured = Fitted;
	Measured[DifficultyIndex].m_PreferredWidth = 260.0f;
	Measured[GametypeIndex].m_PreferredWidth = 140.0f;
	Measured[GametypeIndex + 1].m_PreferredWidth = 40.0f;
	Measured[GametypeIndex + 2].m_PreferredWidth = 70.0f;
	Measured[GametypeIndex + 3].m_PreferredWidth = 60.0f;
	Measured[GametypeIndex + 4].m_PreferredWidth = 60.0f;

	const auto FromLeftBoundary = QmBrowserResizeColumns(Measured, MapIndex, -40.0f);
	EXPECT_GT(FromLeftBoundary[DifficultyIndex].m_Width, Measured[DifficultyIndex].m_Width);

	const auto FromRightBoundary = QmBrowserResizeColumns(Measured, DifficultyIndex, 40.0f);
	EXPECT_GT(FromRightBoundary[DifficultyIndex].m_Width, Measured[DifficultyIndex].m_Width);
}

TEST(ServerBrowserColumnLayout, EmptyAndZeroWidthViewportsRemainBounded)
{
	const std::array<SQmBrowserColumnSizing, 2> aColumns{{{20, 20, 20, 20}, {80, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, 0), std::array{0.0f, 0.0f});
	ExpectBrowserColumnWidths(QmBrowserFitColumns(aColumns, -20), std::array{0.0f, 0.0f});
	const std::array<SQmBrowserColumnSizing, 0> aEmpty{};
	EXPECT_TRUE(QmBrowserFitColumns(aEmpty, 100).empty());
	EXPECT_TRUE(QmBrowserResizeColumns(aEmpty, 0, 20).empty());
}

TEST(ServerBrowserColumnLayout, PressSnapshotAllowsReversingAndRepeatingDeltaWithoutDrift)
{
	const std::array<SQmBrowserColumnSizing, 3> aSnapshot{{{100, 40, 300, 40}, {180, 40, 300, 100}, {120, 40, 300, 100}}};
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aSnapshot, 0, 40), std::array{140.0f, 140.0f, 120.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aSnapshot, 0, -20), std::array{80.0f, 180.0f, 140.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aSnapshot, 0, 40), std::array{140.0f, 140.0f, 120.0f});
	ExpectBrowserColumnWidths(QmBrowserResizeColumns(aSnapshot, 0, 0), std::array{100.0f, 180.0f, 120.0f});
}

TEST(ServerBrowserColumnLayout, FractionalResizePreservesTotalBudgetAndLeftColumns)
{
	const std::array<SQmBrowserColumnSizing, 4> aSnapshot{{{17.3f, 10, 30, 20}, {100.1f, 40, 300, 80}, {80.2f, 40, 300, 140}, {140.3f, 40, 300, 100}}};
	double TotalBefore = 0.0;
	for(const auto &Column : aSnapshot)
		TotalBefore += Column.m_Width;
	for(float Delta : {0.1f, 5.25f, 99.0f, -20.0f, -100.0f})
	{
		SCOPED_TRACE(Delta);
		const auto Result = QmBrowserResizeColumns(aSnapshot, 1, Delta);
		double TotalAfter = 0.0;
		for(size_t i = 0; i < Result.size(); ++i)
		{
			const auto &Column = Result[i];
			TotalAfter += Column.m_Width;
			EXPECT_GE(Column.m_Width, Column.m_MinWidth);
			EXPECT_GE(Column.m_Width, std::min(aSnapshot[i].m_Width, aSnapshot[i].m_PreferredWidth));
			EXPECT_LE(Column.m_Width, Column.m_MaxWidth);
		}
		EXPECT_NEAR(TotalAfter, TotalBefore, 0.0001);
		EXPECT_FLOAT_EQ(Result[0].m_Width, aSnapshot[0].m_Width);
	}
}

TEST(ServerBrowserHeaderGesture, ResizeEdgeWinsOverOverlappingHeaderUntilRelease)
{
	CQmBrowserHeaderGesture Gesture;
	Gesture.Begin(4, 3);
	EXPECT_EQ(Gesture.ResizeColumn(), 3);
	EXPECT_EQ(Gesture.ReorderColumn(), -1);
	Gesture.Begin(5, -1);
	EXPECT_EQ(Gesture.ResizeColumn(), 3);
	EXPECT_EQ(Gesture.ReorderColumn(), -1);
	Gesture.End();
	Gesture.Begin(5, -1);
	EXPECT_EQ(Gesture.ReorderColumn(), 5);
	EXPECT_EQ(Gesture.ResizeColumn(), -1);
}

TEST(ServerBrowserHeaderGesture, HeaderDragCannotBecomeResizeWhenCrossingEdge)
{
	CQmBrowserHeaderGesture Gesture;
	Gesture.Begin(4, -1);
	Gesture.Begin(5, 4);
	EXPECT_EQ(Gesture.ReorderColumn(), 4);
	EXPECT_EQ(Gesture.ResizeColumn(), -1);
	Gesture.End();
	EXPECT_EQ(Gesture.ReorderColumn(), -1);
	EXPECT_EQ(Gesture.ResizeColumn(), -1);
	Gesture.Begin(5, 4);
	EXPECT_EQ(Gesture.ResizeColumn(), 4);
	EXPECT_EQ(Gesture.ReorderColumn(), -1);
}

TEST(ServerBrowserHeaderGesture, ReorderReleaseSuppressesOnlyThatPressThenPinnedFavoriteCanSort)
{
	CQmBrowserHeaderGesture Gesture;
	Gesture.Begin(4, -1);
	Gesture.MarkReorderDrag();
	// 松开帧的表头仍需吞掉这次拖动产生的点击，然后统一结束手势。
	EXPECT_FALSE(Gesture.AllowsSort());
	Gesture.End();
	// 固定收藏列不参与换列；即使没有内容列索引，新点击仍可排序。
	Gesture.Begin(-1, -1);
	EXPECT_TRUE(Gesture.AllowsSort());
	EXPECT_FALSE(Gesture.ReorderDragged());
}

TEST(ServerBrowserHeaderGesture, NewHeaderPressDoesNotInheritCompletedReorder)
{
	CQmBrowserHeaderGesture Gesture;
	Gesture.Begin(4, -1);
	Gesture.MarkReorderDrag();
	Gesture.End();
	Gesture.Begin(5, -1);
	EXPECT_TRUE(Gesture.AllowsSort());
	EXPECT_FALSE(Gesture.ReorderDragged());
}

TEST(ServerBrowserHeaderGesture, ResizeCannotMarkReorderOrPolluteNextSort)
{
	CQmBrowserHeaderGesture Gesture;
	Gesture.Begin(4, 3);
	Gesture.MarkReorderDrag();
	EXPECT_FALSE(Gesture.ReorderDragged());
	EXPECT_FALSE(Gesture.AllowsSort());
	Gesture.End();
	Gesture.Begin(5, -1);
	EXPECT_TRUE(Gesture.AllowsSort());
	EXPECT_FALSE(Gesture.ReorderDragged());
}

TEST(ServerBrowserHeaderGesture, ActiveResizeSurvivesLoopFramesBetweenRenders)
{
	// 异步渲染会让主循环在两个可见帧之间空转多圈；按压是否有效只取决于
	// 这次渲染仍持有输入，不能把循环帧号差当成渲染中断。
	SQmBrowserHeaderGestureState State;
	State.m_Interactive = true;
	State.m_ResizeActive = true;
	State.m_ActiveItemOwned = true;
	EXPECT_FALSE(QmBrowserHeaderGestureShouldEnd(State));
}

TEST(ServerBrowserHeaderGesture, OwnershipLossEndsActiveResize)
{
	SQmBrowserHeaderGestureState State;
	State.m_Interactive = true;
	State.m_ResizeActive = true;
	State.m_ActiveItemOwned = false;
	EXPECT_TRUE(QmBrowserHeaderGestureShouldEnd(State));

	State.m_ActiveItemOwned = true;
	State.m_ViewportChanged = true;
	EXPECT_TRUE(QmBrowserHeaderGestureShouldEnd(State));
}

TEST(ServerBrowserHeaderGesture, NonInteractiveOrRestartedOrStaleRenderEndsGesture)
{
	SQmBrowserHeaderGestureState State;
	State.m_Interactive = false;
	EXPECT_TRUE(QmBrowserHeaderGestureShouldEnd(State));

	State.m_Interactive = true;
	State.m_RestartChanged = true;
	EXPECT_TRUE(QmBrowserHeaderGestureShouldEnd(State));

	State.m_RestartChanged = false;
	State.m_Stale = true;
	EXPECT_TRUE(QmBrowserHeaderGestureShouldEnd(State));
}

TEST(ServerBrowserHeaderGesture, ReorderIsNotTiedToResizeActiveItem)
{
	SQmBrowserHeaderGestureState State;
	State.m_Interactive = true;
	State.m_ResizeActive = false;
	State.m_ActiveItemOwned = false;
	State.m_ViewportChanged = true;
	EXPECT_FALSE(QmBrowserHeaderGestureShouldEnd(State));
}

namespace
{
	void ExpectBrowserRectWithin(const CUIRect &Rect, const CUIRect &Area)
	{
		EXPECT_GE(Rect.w, 0.0f);
		EXPECT_GE(Rect.h, 0.0f);
		EXPECT_GE(Rect.x, Area.x - 0.001f);
		EXPECT_GE(Rect.y, Area.y - 0.001f);
		EXPECT_LE(Rect.x + Rect.w, Area.x + Area.w + 0.001f);
		EXPECT_LE(Rect.y + Rect.h, Area.y + Area.h + 0.001f);
	}
}

TEST(ServerBrowserStatusLayout, StaleNoticeReservesItsOwnHeightAndLeavesControlsUnchanged)
{
	const CUIRect Area{10.0f, 20.0f, 700.0f, 64.0f};
	const auto Normal = QmBrowserStatusLayout(Area, false);
	const auto Stale = QmBrowserStatusLayout(Area, true);
	EXPECT_FLOAT_EQ(Stale.m_SearchInput.h, 20.0f);
	EXPECT_FLOAT_EQ(Stale.m_ExcludeInput.h, 20.0f);
	EXPECT_FLOAT_EQ(Stale.m_AddressInput.h, 20.0f);
	EXPECT_FLOAT_EQ(Stale.m_RefreshButton.h, 24.0f);
	EXPECT_FLOAT_EQ(Stale.m_ConnectButton.h, 24.0f);
	EXPECT_FLOAT_EQ(Stale.m_ConnectButton.y, Normal.m_ConnectButton.y);
	EXPECT_GT(Stale.m_ContentHeight, Normal.m_ContentHeight);
	EXPECT_GE(Stale.m_Notice.y, Stale.m_ConnectButton.y + Stale.m_ConnectButton.h);
	EXPECT_GE(Stale.m_Notice.y, Stale.m_AddressInput.y + Stale.m_AddressInput.h);
}

TEST(ServerBrowserStatusLayout, FreshListDoesNotReserveAnEmptyNoticeRow)
{
	const CUIRect View{20.0f, 30.0f, 800.0f, 400.0f};
	const auto Fresh = QmBrowserPanelLayout(View, false);
	const auto Stale = QmBrowserPanelLayout(View, true);
	const auto FreshContent = QmBrowserStatusLayout(Fresh.m_StatusViewport, false);
	const auto StaleContent = QmBrowserStatusLayout(Stale.m_StatusViewport, true);
	EXPECT_FLOAT_EQ(FreshContent.m_Notice.h, 0.0f);
	EXPECT_FLOAT_EQ(StaleContent.m_Notice.h, 12.0f);
	const float NoticeSpace = StaleContent.m_ContentHeight - FreshContent.m_ContentHeight;
	EXPECT_GT(NoticeSpace, 0.0f);
	EXPECT_FLOAT_EQ(Stale.m_Status.h - Fresh.m_Status.h, NoticeSpace);
	EXPECT_FLOAT_EQ(Fresh.m_List.h - Stale.m_List.h, NoticeSpace);
	EXPECT_FLOAT_EQ(Stale.m_Status.y + Stale.m_Status.h, View.y + View.h);
}

TEST(ServerBrowserNavigationLayout, TabsAndPanelSeparatedByPanelGapToken)
{
	const CUIRect View{8.0f, 16.0f, 960.0f, 500.0f};
	const auto Layout = QmBrowserNavigationLayout(View, 26.0f);
	EXPECT_FLOAT_EQ(Layout.m_TabBar.h, 26.0f);
	EXPECT_FLOAT_EQ(Layout.m_Gap.h, ui_token::panel::GAP);
	EXPECT_FLOAT_EQ(Layout.m_Content.y, Layout.m_TabBar.y + Layout.m_TabBar.h + ui_token::panel::GAP);
	EXPECT_FLOAT_EQ(Layout.m_Content.h, View.h - 26.0f - ui_token::panel::GAP);
	EXPECT_FLOAT_EQ(Layout.m_Content.y + Layout.m_Content.h, View.y + View.h);
}

TEST(ServerBrowserNavigationLayout, ShortViewportBoundsGapAndContentWithoutOverflow)
{
	for(const float Height : {0.0f, 1.0f, 20.0f, 26.0f, 30.0f, 33.0f, 34.0f})
	{
		SCOPED_TRACE(Height);
		const CUIRect View{8.0f, 16.0f, 960.0f, Height};
		const auto Layout = QmBrowserNavigationLayout(View, 26.0f);
		ExpectBrowserRectWithin(Layout.m_TabBar, View);
		ExpectBrowserRectWithin(Layout.m_Gap, View);
		ExpectBrowserRectWithin(Layout.m_Content, View);
		const float ExpectedGap = std::min(ui_token::panel::GAP, std::max(0.0f, Height - 26.0f));
		EXPECT_FLOAT_EQ(Layout.m_Content.y - (Layout.m_TabBar.y + Layout.m_TabBar.h), ExpectedGap);
		EXPECT_FLOAT_EQ(Layout.m_Content.y + Layout.m_Content.h, View.y + View.h);
	}
}

TEST(ServerBrowserPanelLayout, DecreasingHeightShrinksListBeforeStatusContent)
{
	const auto Tall = QmBrowserPanelLayout({8.0f, 16.0f, 960.0f, 500.0f}, true);
	const auto Short = QmBrowserPanelLayout({8.0f, 16.0f, 960.0f, 280.0f}, true);
	EXPECT_FLOAT_EQ(Tall.m_Status.h, Short.m_Status.h);
	EXPECT_FLOAT_EQ(Tall.m_List.h - Short.m_List.h, 220.0f);
	const auto Layout = QmBrowserStatusLayout(Short.m_StatusViewport, true);
	EXPECT_GE(Short.m_StatusViewport.h, Layout.m_ContentHeight);
	EXPECT_GE(Short.m_Status.y, Short.m_List.y + Short.m_List.h);
}

TEST(ServerBrowserPanelLayout, FriendsSearchBarSharesAddressInputBottomInset)
{
	const CUIRect View{8.0f, 16.0f, 960.0f, 500.0f};
	const auto Panels = QmBrowserPanelLayout(View, false);
	const auto Status = QmBrowserStatusLayout(Panels.m_StatusViewport, false);
	const float AddressGap = (Panels.m_Status.y + Panels.m_Status.h) - (Status.m_AddressInput.y + Status.m_AddressInput.h);

	const auto Search = QmFriendsSearchLayout(Panels.m_ToolboxContent,
		ui_token::server_browser::FRIENDS_SEARCH_RESULT_CARD_HEIGHT);
	const float SearchGap = (Panels.m_Toolbox.y + Panels.m_Toolbox.h) - (Search.m_SearchBar.y + Search.m_SearchBar.h);

	EXPECT_NEAR(AddressGap, SearchGap, 0.5f);
	EXPECT_FLOAT_EQ(SearchGap, ui_token::panel::PADDING + ui_token::server_browser::FRIENDS_SEARCH_BOTTOM_INSET);
	EXPECT_FLOAT_EQ(Search.m_SearchBar.h, ui_token::server_browser::FRIENDS_ADD_ROW_HEIGHT);
	EXPECT_FLOAT_EQ(Search.m_Results.h, ui_token::server_browser::FRIENDS_SEARCH_RESULT_CARD_HEIGHT);
	EXPECT_FLOAT_EQ(Search.m_Results.y + Search.m_Results.h + ui_token::server_browser::FRIENDS_SEARCH_RESULT_GAP, Search.m_ModeTabs.y);
	EXPECT_FLOAT_EQ(Search.m_SearchBar.y + Search.m_SearchBar.h,
		Panels.m_ToolboxContent.y + Panels.m_ToolboxContent.h - ui_token::server_browser::FRIENDS_SEARCH_BOTTOM_INSET);
	ExpectBrowserRectWithin(Search.m_Results, Panels.m_ToolboxContent);
	ExpectBrowserRectWithin(Search.m_ModeTabs, Panels.m_ToolboxContent);
	ExpectBrowserRectWithin(Search.m_SearchBar, Panels.m_ToolboxContent);

	const auto Empty = QmFriendsSearchLayout(Panels.m_ToolboxContent, 0.0f);
	EXPECT_FLOAT_EQ(Empty.m_Results.h, 0.0f);
	EXPECT_FLOAT_EQ(Empty.m_SearchBar.y, Search.m_SearchBar.y);
	EXPECT_FLOAT_EQ(Empty.m_SearchBar.h, Search.m_SearchBar.h);
}

TEST(ServerBrowserPanelLayout, ExtremelyLowViewportClipsContentWithoutCompressingControls)
{
	for(float Height : {0.0f, 1.0f, 20.0f, 60.0f, 80.0f})
	{
		SCOPED_TRACE(Height);
		const CUIRect View{8.0f, 16.0f, 800.0f, Height};
		const auto Panels = QmBrowserPanelLayout(View, true);
		ExpectBrowserRectWithin(Panels.m_List, View);
		ExpectBrowserRectWithin(Panels.m_Status, View);
		ExpectBrowserRectWithin(Panels.m_StatusViewport, Panels.m_Status);
		EXPECT_FLOAT_EQ(Panels.m_List.h, 0.0f);
		const auto Content = QmBrowserStatusLayout(Panels.m_StatusViewport, true);
		EXPECT_GT(Content.m_ContentHeight, Panels.m_StatusViewport.h);
		EXPECT_FLOAT_EQ(Content.m_SearchInput.h, 20.0f);
		EXPECT_FLOAT_EQ(Content.m_RefreshButton.h, 24.0f);
		EXPECT_FLOAT_EQ(Content.m_ConnectButton.h, 24.0f);
	}
}

TEST(ServerBrowserStatusLayout, NarrowContentStacksFieldsAndActionsWithoutOverlap)
{
	const CUIRect Area{40.0f, 50.0f, 180.0f, 40.0f};
	const auto Layout = QmBrowserStatusLayout(Area, true);
	EXPECT_GE(Layout.m_SearchInput.y, Layout.m_SearchLabel.y + Layout.m_SearchLabel.h);
	EXPECT_GE(Layout.m_ExcludeLabel.y, Layout.m_SearchInput.y + Layout.m_SearchInput.h);
	EXPECT_GE(Layout.m_AddressLabel.y, Layout.m_ExcludeInput.y + Layout.m_ExcludeInput.h);
	EXPECT_GE(Layout.m_Players.y, Layout.m_AddressInput.y + Layout.m_AddressInput.h);
	EXPECT_GE(Layout.m_RefreshButton.y, Layout.m_Servers.y + Layout.m_Servers.h);
	EXPECT_GE(Layout.m_ConnectButton.x, Layout.m_RefreshButton.x + Layout.m_RefreshButton.w);
}

TEST(ServerBrowserStatusLayout, WidthTransitionsKeepEveryControlWithinMeasuredContent)
{
	for(float Width : {0.0f, 1.0f, 16.0f, 80.0f, 219.0f, 220.0f, 429.0f, 430.0f, 549.0f, 550.0f, 630.0f, 1000.0f})
	{
		SCOPED_TRACE(Width);
		const auto Layout = QmBrowserStatusLayout({11.0f, 23.0f, Width, 1.0f}, true);
		const CUIRect Content{11.0f, 23.0f, Width, Layout.m_ContentHeight};
		for(const CUIRect &Rect : {Layout.m_RefreshBar, Layout.m_SearchLabel, Layout.m_SearchInput,
			    Layout.m_ExcludeLabel, Layout.m_ExcludeInput, Layout.m_AddressLabel, Layout.m_AddressInput,
			    Layout.m_Players, Layout.m_Servers, Layout.m_RefreshButton, Layout.m_ConnectButton,
			    Layout.m_Notice})
			ExpectBrowserRectWithin(Rect, Content);
		EXPECT_FLOAT_EQ(Layout.m_SearchInput.h, 20.0f);
		EXPECT_FLOAT_EQ(Layout.m_ConnectButton.h, 24.0f);
	}
}

TEST(ServerBrowserStatusLayout, WideContentCapsTheInputColumn)
{
	const auto Layout = QmBrowserStatusLayout({0.0f, 0.0f, 1600.0f, 100.0f}, false);
	const float FieldWidth = Layout.m_AddressInput.x + Layout.m_AddressInput.w - Layout.m_AddressLabel.x;
	EXPECT_FLOAT_EQ(FieldWidth, ui_token::server_browser::STATUS_FIELD_MAX_WIDTH);
	// 输入列封顶后，右侧的在线人数与刷新/连接仍贴住面板右边。
	EXPECT_FLOAT_EQ(Layout.m_ConnectButton.x + Layout.m_ConnectButton.w, 1600.0f);
}

TEST(ServerBrowserPanelLayout, ResizeRecoveryRestoresOriginalContentAndListAllocation)
{
	const CUIRect View{8.0f, 16.0f, 960.0f, 500.0f};
	const auto Original = QmBrowserPanelLayout(View, false);
	const auto Tiny = QmBrowserPanelLayout({8.0f, 16.0f, 180.0f, 40.0f}, true);
	EXPECT_FLOAT_EQ(Tiny.m_List.h, 0.0f);
	EXPECT_GT(Tiny.m_StatusViewport.w, 0.0f);
	const auto Recovered = QmBrowserPanelLayout(View, false);
	EXPECT_FLOAT_EQ(Recovered.m_List.h, Original.m_List.h);
	EXPECT_FLOAT_EQ(Recovered.m_StatusViewport.w, Original.m_StatusViewport.w);
	EXPECT_FLOAT_EQ(Recovered.m_StatusViewport.h, Original.m_StatusViewport.h);
}

TEST(ServerBrowserPanelLayout, InvalidExtentsProduceBoundedEmptyPanels)
{
	for(float Value : {-1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		const auto Layout = QmBrowserPanelLayout({0.0f, 0.0f, Value, Value}, true);
		EXPECT_FLOAT_EQ(Layout.m_List.w, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_List.h, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_Status.w, 0.0f);
		EXPECT_FLOAT_EQ(Layout.m_Status.h, 0.0f);
	}
}

namespace
{
	class CTestPingCache : public IServerBrowserPingCache
	{
		int m_Ping = -1;

	public:
		void Load() override {}
		int NumEntries() const override { return m_Ping < 0 ? 0 : 1; }
		void CachePing(const NETADDR &, int Ping) override { m_Ping = Ping; }
		int GetPing(const NETADDR *, int) const override { return m_Ping; }
	};

	class CCountingFriends : public CFriends
	{
	public:
		mutable int m_Queries = 0;

		int GetFriendState(const char *pName, const char *pClan) const override
		{
			++m_Queries;
			return CFriends::GetFriendState(pName, pClan);
		}
	};

	class CServerBrowserStateTest : public ::testing::Test
	{
	protected:
		std::unique_ptr<CConfig> m_pSavedConfig;
		CCountingFriends m_Friends;
		std::unique_ptr<IFavorites> m_pFavorites = CreateFavorites();
		CServerBrowser m_Browser;

		void SetUp() override
		{
			m_pSavedConfig = std::make_unique<CConfig>(g_Config);
			g_Config.m_BrFilterEmpty = g_Config.m_BrFilterFull = g_Config.m_BrFilterPw = 0;
			g_Config.m_BrFilterCountry = g_Config.m_BrFilterFriends = g_Config.m_BrFilterSpectators = 0;
			g_Config.m_BrFilterUnfinishedMap = g_Config.m_BrFilterLogin = g_Config.m_BrFilterConnectingPlayers = 0;
			g_Config.m_BrFilterServerAddress[0] = g_Config.m_BrFilterGametype[0] = '\0';
			g_Config.m_BrFilterString[0] = g_Config.m_BrExcludeString[0] = '\0';
			g_Config.m_BrSort = IServerBrowser::SORT_NAME;
			g_Config.m_BrSortOrder = 0;
			g_Config.m_ClFriendsIgnoreClan = 0;
			CServerBrowserTestAccess::Initialize(m_Browser, &m_Friends, m_pFavorites.get());
		}

		void TearDown() override { g_Config = *m_pSavedConfig; }

		void AddServer(const NETADDR &Address)
		{
			CServerInfo Info{};
			str_copy(Info.m_aName, "Example");
			Info.m_NumClients = Info.m_NumPlayers = 1;
			Info.m_MaxClients = Info.m_MaxPlayers = 16;
			CServerInfo::CClient Client{};
			str_copy(Client.m_aName, "Alice");
			str_copy(Client.m_aClan, "Clan");
			Client.m_Player = true;
			Info.m_vClients.push_back(Client);
			CServerBrowserTestAccess::Add(m_Browser, Address, Info);
		}

		void AddServer(const char *pAddress, const char *pName, int NumPlayers, int NumClients, std::vector<CServerInfo::CClient> vClients)
		{
			NETADDR Address;
			ASSERT_FALSE(net_addr_from_str(&Address, pAddress));
			CServerInfo Info{};
			str_copy(Info.m_aName, pName);
			Info.m_NumPlayers = NumPlayers;
			Info.m_NumClients = NumClients;
			Info.m_MaxPlayers = Info.m_MaxClients = 16;
			Info.m_vClients = std::move(vClients);
			CServerBrowserTestAccess::Add(m_Browser, Address, Info);
		}

		void AddServer(const char *pAddress, const char *pName, const char *pMap)
		{
			NETADDR Address;
			ASSERT_FALSE(net_addr_from_str(&Address, pAddress));
			CServerInfo Info{};
			str_copy(Info.m_aName, pName);
			str_copy(Info.m_aMap, pMap);
			Info.m_NumPlayers = Info.m_NumClients = 1;
			Info.m_MaxPlayers = Info.m_MaxClients = 16;
			CServerBrowserTestAccess::Add(m_Browser, Address, Info);
		}

		static CServerInfo::CClient Client(const char *pName, const char *pClan)
		{
			CServerInfo::CClient Client{};
			str_copy(Client.m_aName, pName);
			str_copy(Client.m_aClan, pClan);
			Client.m_Player = true;
			return Client;
		}
	};
}

TEST_F(CServerBrowserStateTest, PlayerCountSortUsesFilteredPopulationAndReversesOrder)
{
	AddServer("127.0.0.1:8303", "Two", 2, 2, {});
	AddServer("127.0.0.1:8304", "Three clients", 1, 3, {});
	AddServer("127.0.0.1:8305", "One", 1, 1, {});
	g_Config.m_BrSort = IServerBrowser::SORT_NUMPLAYERS;
	g_Config.m_BrFilterSpectators = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Two");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Three clients");

	g_Config.m_BrFilterSpectators = 0;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Three clients");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Two");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "One");
	g_Config.m_BrSortOrder = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "One");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Three clients");
}

TEST_F(CServerBrowserStateTest, FriendCountSortBreaksTiesByPopulationAndRefreshesOnFriendChange)
{
	m_Friends.AddFriend("Alice", "Clan");
	m_Friends.AddFriend("Bob", "Clan");
	AddServer("127.0.0.1:8303", "Few friends", 2, 2, {Client("Alice", "Clan"), Client("Other", "")});
	AddServer("127.0.0.1:8304", "More friends", 2, 2, {Client("Alice", "Clan"), Client("Bob", "Clan")});
	AddServer("127.0.0.1:8305", "Tie with more players", 3, 3, {Client("Alice", "Clan"), Client("Other", ""), Client("Third", "")});
	g_Config.m_BrSort = IServerBrowser::SORT_NUMFRIENDS;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "More friends");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Tie with more players");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Few friends");

	m_Friends.RemoveFriend("Bob", "Clan");
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Tie with more players");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "More friends");
}

TEST_F(CServerBrowserStateTest, QmClientCountSortFollowsPushedDistributionInBothDirections)
{
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	AddServer("127.0.0.1:8304", "Beta", 1, 1, {});
	AddServer("127.0.0.1:8305", "Gamma", 1, 1, {});
	g_Config.m_BrSort = IServerBrowser::SORT_QM_CLIENTS;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");

	m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 5}, {"127.0.0.1:8305", 2}});
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QmClientCount, 5);
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Gamma");
	EXPECT_EQ(m_Browser.SortedGet(1)->m_QmClientCount, 2);
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Alpha");
	EXPECT_EQ(m_Browser.SortedGet(2)->m_QmClientCount, 0);

	g_Config.m_BrSortOrder = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Gamma");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Beta");

	m_Browser.SetQmClientServerCounts({{"127.0.0.1:8303", 7}, {"127.0.0.1:8304", 1}});
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Gamma");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Beta");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Alpha");
	EXPECT_EQ(m_Browser.SortedGet(2)->m_QmClientCount, 7);
}

TEST_F(CServerBrowserStateTest, DifficultySortSamplesVisibleRowsOnceAndRefreshesTies)
{
	AddServer("127.0.0.1:8303", "Show First", "A");
	AddServer("127.0.0.1:8304", "Hidden", "B");
	AddServer("127.0.0.1:8305", "Show Second", "C");
	AddServer("127.0.0.1:8306", "Show Third", "D");
	str_copy(g_Config.m_BrFilterString, "Show");
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	int Reads = 0;
	int ThirdPoints = 20;
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [&](const CServerInfo *pInfo) {
		++Reads;
		EXPECT_STRNE(pInfo->m_aMap, "B");
		return SQmMapDifficultySortKey{2, pInfo->m_aMap[0] == 'D' ? ThirdPoints : 10};
	});
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_EQ(Reads, 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "A");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "C");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "D");

	ThirdPoints = 5;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(Reads, 6);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "D");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "A");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "C");
}

TEST_F(CServerBrowserStateTest, DifficultySortUsesPointsAndKeepsUnknownsLast)
{
	// 难度排序依赖客户端注入的排序键：全局按分数排序，娱乐图的 0 分也参与；
	// 未收录地图始终排后。
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [](const CServerInfo *pInfo) {
		SQmMapDifficultySortKey Key;
		if(str_comp(pInfo->m_aMap, "One Star") == 0)
			Key = {1, 20};
		else if(str_comp(pInfo->m_aMap, "Three Stars") == 0)
			Key = {3, 60};
		else if(str_comp(pInfo->m_aMap, "Five Stars") == 0)
			Key = {5, 120};
		else if(str_comp(pInfo->m_aMap, "Fun Map") == 0)
			Key = {0, 0};
		return Key;
	});
	AddServer("127.0.0.1:8303", "Unknown", "Unknown Map");
	AddServer("127.0.0.1:8304", "Hard", "Five Stars");
	AddServer("127.0.0.1:8305", "Easy", "One Star");
	AddServer("127.0.0.1:8306", "Mid", "Three Stars");
	AddServer("127.0.0.1:8307", "Fun", "Fun Map");
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 5);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Fun Map");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "One Star");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "Three Stars");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "Five Stars");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Unknown Map");

	g_Config.m_BrSortOrder = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Five Stars");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "Three Stars");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "One Star");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "Fun Map");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Unknown Map");

	// 未注入回调时全部视为未收录：排序退化为保持过滤顺序。
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, nullptr);
	g_Config.m_BrSortOrder = 0;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Unknown Map");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "Five Stars");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "One Star");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "Three Stars");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Fun Map");
}

TEST_F(CServerBrowserStateTest, DifficultySortUsesPointsBeforeStars)
{
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [](const CServerInfo *pInfo) {
		SQmMapDifficultySortKey Key;
		if(str_comp(pInfo->m_aMap, "High Stars Low Points") == 0)
			Key = {5, 50};
		else if(str_comp(pInfo->m_aMap, "Low Stars High Points") == 0)
			Key = {1, 500};
		else if(str_comp(pInfo->m_aMap, "No Points") == 0)
			Key = {3, -1};
		else if(str_comp(pInfo->m_aMap, "Fun Map") == 0)
			Key = {0, 0};
		return Key;
	});
	AddServer("127.0.0.1:8303", "Unknown", "Unknown Map");
	AddServer("127.0.0.1:8304", "Fun", "Fun Map");
	AddServer("127.0.0.1:8305", "NoPoints", "No Points");
	AddServer("127.0.0.1:8306", "HighStars", "High Stars Low Points");
	AddServer("127.0.0.1:8307", "LowStars", "Low Stars High Points");
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	g_Config.m_BrSortOrder = 0;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 5);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Fun Map");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "High Stars Low Points");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "Low Stars High Points");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "No Points");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Unknown Map");

	g_Config.m_BrSortOrder = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Low Stars High Points");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "High Stars Low Points");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "Fun Map");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "No Points");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Unknown Map");
}

TEST_F(CServerBrowserStateTest, DifficultySortUsesPointsAcrossCategories)
{
	// 官方分数表本身跨类别递增：简单 5 星 5 分、中阶 1 星 7 分、疯狂 1 星 18 分、
	// 疯狂（Insane）1 星 34 分，因此按分数排序时不会出现简单图沉底。
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [](const CServerInfo *pInfo) {
		SQmMapDifficultySortKey Key;
		if(str_comp(pInfo->m_aMap, "Novice") == 0)
			Key = {5, 5};
		else if(str_comp(pInfo->m_aMap, "Moderate") == 0)
			Key = {1, 7};
		else if(str_comp(pInfo->m_aMap, "Brutal") == 0)
			Key = {1, 18};
		else if(str_comp(pInfo->m_aMap, "Insane") == 0)
			Key = {1, 34};
		else if(str_comp(pInfo->m_aMap, "Fun") == 0)
			Key = {0, 0};
		return Key;
	});
	AddServer("127.0.0.1:8303", "Novice", "Novice");
	AddServer("127.0.0.1:8304", "Moderate", "Moderate");
	AddServer("127.0.0.1:8305", "Brutal", "Brutal");
	AddServer("127.0.0.1:8306", "Insane", "Insane");
	AddServer("127.0.0.1:8307", "Fun", "Fun");
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	g_Config.m_BrSortOrder = 0;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 5);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Fun");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "Novice");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "Moderate");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "Brutal");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Insane");

	g_Config.m_BrSortOrder = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aMap, "Insane");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aMap, "Brutal");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aMap, "Moderate");
	EXPECT_STREQ(m_Browser.SortedGet(3)->m_aMap, "Novice");
	EXPECT_STREQ(m_Browser.SortedGet(4)->m_aMap, "Fun");
}

TEST_F(CServerBrowserStateTest, QmClientCountsStayCurrentWhileSortingByName)
{
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	AddServer("127.0.0.1:8304", "Beta", 1, 1, {});
	CServerBrowserTestAccess::Sort(m_Browser);

	const uint64_t Order = m_Browser.SortedRowsRevision();
	const uint64_t Before = m_Browser.QmClientCountsRevision();
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 7}}));
	const uint64_t After = m_Browser.QmClientCountsRevision();
	EXPECT_NE(After, Before);
	EXPECT_EQ(m_Browser.SortedRowsRevision(), Order);
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 7}}));
	EXPECT_EQ(m_Browser.QmClientCountsRevision(), After);
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QmClientCount, 0);
	EXPECT_EQ(m_Browser.SortedGet(1)->m_QmClientCount, 7);

	// 服务器信息的计数不能覆盖游戏层推送的分布。
	CServerInfo Updated = *m_Browser.Get(0);
	Updated.m_QmClientCount = 99;
	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Updated);
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 0);
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({}));
	EXPECT_NE(m_Browser.QmClientCountsRevision(), After);
	EXPECT_EQ(m_Browser.SortedGet(1)->m_QmClientCount, 0);
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
}

TEST_F(CServerBrowserStateTest, QmClientCountsApplyBeforeFirstServerAndAfterListReload)
{
	m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 3}});
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	AddServer("127.0.0.1:8304", "Beta", 1, 1, {});
	g_Config.m_BrSort = IServerBrowser::SORT_QM_CLIENTS;
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QmClientCount, 3);

	CServerBrowserTestAccess::CleanUp(m_Browser);
	EXPECT_EQ(m_Browser.NumServers(), 0);
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	AddServer("127.0.0.1:8304", "Beta", 1, 1, {});
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QmClientCount, 3);
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Alpha");
	EXPECT_EQ(m_Browser.SortedGet(1)->m_QmClientCount, 0);
}

TEST_F(CServerBrowserStateTest, QmClientCountFollowsReplacedServerAddress)
{
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	m_Browser.SetQmClientServerCounts({{"127.0.0.1:8303", 4}, {"127.0.0.1:8304", 9}});
	ASSERT_EQ(m_Browser.Get(0)->m_QmClientCount, 4);

	NETADDR OriginalAddress;
	ASSERT_FALSE(net_addr_from_str(&OriginalAddress, "127.0.0.1:8303"));
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8304"));
	CServerBrowserTestAccess::ReplaceFirstAddress(m_Browser, Address);
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 9);
	EXPECT_EQ(m_Browser.Find(OriginalAddress), nullptr);
	EXPECT_NE(m_Browser.Find(Address), nullptr);

	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8305"));
	CServerBrowserTestAccess::ReplaceFirstAddress(m_Browser, Address);
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 0);
	EXPECT_NE(m_Browser.Find(Address), nullptr);
}

TEST_F(CServerBrowserStateTest, AcceptedQmCountsOwnSnapshotForServersAddedLater)
{
	std::unordered_map<std::string, int> Counts{{"127.0.0.1:8303", 4}, {"127.0.0.1:8304", 9}};
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts(Counts));
	Counts.clear();
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	AddServer("127.0.0.1:8304", "Beta", 1, 1, {});
	ASSERT_EQ(m_Browser.NumServers(), 2);
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 4);
	EXPECT_EQ(m_Browser.Get(1)->m_QmClientCount, 9);
}

TEST_F(CServerBrowserStateTest, EqualQmCountsAreAcceptedWithoutRequestingAnotherResort)
{
	AddServer("127.0.0.1:8303", "Alpha", 1, 1, {});
	g_Config.m_BrSort = IServerBrowser::SORT_QM_CLIENTS;
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8303", 4}}));
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	EXPECT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8303", 4}}));
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 4);
	EXPECT_TRUE(m_Browser.SetQmClientServerCounts({}));
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 0);
}

TEST_F(CServerBrowserStateTest, QmCountsReplaceIPv6AndUnmatchedRowsInSamePublication)
{
	const char *pAddress = "[2001:db8:abcd:1234::1]:8303";
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, pAddress));
	char aCanonical[NETADDR_MAXSTRSIZE];
	net_addr_str(&Address, aCanonical, sizeof(aCanonical), true);
	AddServer(pAddress, "IPv6", 1, 1, {});
	AddServer("127.0.0.1:8303", "IPv4", 1, 1, {});
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{aCanonical, 2}, {"127.0.0.1:8303", 8}}));
	ASSERT_EQ(m_Browser.NumServers(), 2);
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 2);
	EXPECT_EQ(m_Browser.Get(1)->m_QmClientCount, 8);
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{aCanonical, 5}}));
	EXPECT_EQ(m_Browser.Get(0)->m_QmClientCount, 5);
	EXPECT_EQ(m_Browser.Get(1)->m_QmClientCount, 0);
}

TEST_F(CServerBrowserStateTest, FriendListMovesOnlineEntriesAndKeepsServerSnapshots)
{
	ASSERT_TRUE(m_Friends.AddCategory("Team"));
	m_Friends.AddFriend("Alice", "Clan", "Team");
	m_Friends.AddFriend("Bob", "Clan");
	m_Friends.AddFriend("", "Guild");
	CQmBrowserFriendList List;
	List.Update(m_Friends, m_Browser, false);
	const int Offline = m_Friends.FindCategory(IFriends::OFFLINE_CATEGORY);
	ASSERT_EQ(List.Groups()[Offline].size(), 2u);
	EXPECT_EQ(List.Groups()[Offline][0].ServerInfo(), nullptr);

	AddServer("127.0.0.1:8303", "Old server", 2, 2, {Client("Alice", "Clan"), Client("Member", "Guild")});
	CServerBrowserTestAccess::Sort(m_Browser);
	List.Update(m_Friends, m_Browser, false);
	const int Team = m_Friends.FindCategory("Team");
	ASSERT_EQ(List.Groups()[Team].size(), 1u);
	EXPECT_STREQ(List.Groups()[Team][0].Name(), "Alice");
	ASSERT_NE(List.Groups()[Team][0].ServerInfo(), nullptr);
	EXPECT_STREQ(List.Groups()[Team][0].ServerInfo()->m_aName, "Old server");
	ASSERT_EQ(List.FollowedClans().size(), 1u);
	ASSERT_EQ(List.FollowedClans()[0].m_vMembers.size(), 1u);
	EXPECT_EQ(List.FollowedClans()[0].m_vMembers[0].FriendState(), IFriends::FRIEND_CLAN);
	ASSERT_EQ(List.Groups()[Offline].size(), 1u);
	EXPECT_STREQ(List.Groups()[Offline][0].Name(), "Bob");

	const CServerInfo *pPreviousSnapshot = List.Groups()[Team][0].ServerInfo();
	CServerInfo Updated = *m_Browser.Get(0);
	str_copy(Updated.m_aName, "New server");
	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Updated);
	EXPECT_STREQ(pPreviousSnapshot->m_aName, "Old server");
	CServerBrowserTestAccess::Sort(m_Browser);
	List.Update(m_Friends, m_Browser, false);
	EXPECT_STREQ(List.Groups()[Team][0].ServerInfo()->m_aName, "New server");

	ASSERT_TRUE(m_Friends.SetFriendCategory("Alice", "Clan", IFriends::DEFAULT_CATEGORY));
	List.Update(m_Friends, m_Browser, false);
	EXPECT_TRUE(List.Groups()[Team].empty());
	const int Default = m_Friends.FindCategory(IFriends::DEFAULT_CATEGORY);
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	EXPECT_STREQ(List.Groups()[Default][0].Name(), "Alice");
}

TEST_F(CServerBrowserStateTest, FollowedClansAreSortedByOnlineCountAndKeepEmptyClans)
{
	m_Friends.AddFriend("", "empty");
	m_Friends.AddFriend("", "Beta");
	m_Friends.AddFriend("", "alpha");
	m_Friends.AddFriend("", "Crowded");
	AddServer("127.0.0.1:8303", "First", 4, 4, {Client("FirstMember", "Crowded"), Client("Lowercase", "crowded"), Client("AlphaTee", "alpha"), Client("BetaTee", "Beta")});
	AddServer("127.0.0.1:8304", "Second", 1, 1, {Client("SecondMember", "Crowded")});
	CQmBrowserFriendList List;
	ASSERT_TRUE(List.Update(m_Friends, m_Browser, false));
	const auto &Clans = List.FollowedClans();
	ASSERT_EQ(Clans.size(), 4u);
	EXPECT_EQ(Clans[0].m_Tag, "Crowded");
	EXPECT_EQ(Clans[0].m_vMembers.size(), 2u);
	EXPECT_EQ(Clans[1].m_Tag, "alpha");
	EXPECT_EQ(Clans[1].m_vMembers.size(), 1u);
	EXPECT_EQ(Clans[2].m_Tag, "Beta");
	EXPECT_EQ(Clans[2].m_vMembers.size(), 1u);
	EXPECT_EQ(Clans[3].m_Tag, "empty");
	EXPECT_TRUE(Clans[3].m_vMembers.empty());
}

TEST_F(CServerBrowserStateTest, IndividuallyFollowedPlayerAlsoAppearsInTheirClan)
{
	m_Friends.AddFriend("", "Guild");
	m_Friends.AddFriend("Alice", "Guild");
	AddServer("127.0.0.1:8303", "Server", 2, 2, {Client("Alice", "Guild"), Client("Bob", "Guild")});
	CQmBrowserFriendList List;
	ASSERT_TRUE(List.Update(m_Friends, m_Browser, false));
	const int Default = m_Friends.FindCategory(IFriends::DEFAULT_CATEGORY);
	const int ClanCategory = m_Friends.FindCategory(IFriends::CLAN_MEMBERS_CATEGORY);
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	EXPECT_TRUE(List.Groups()[ClanCategory].empty());
	ASSERT_EQ(List.FollowedClans().size(), 1u);
	const auto &Members = List.FollowedClans()[0].m_vMembers;
	ASSERT_EQ(Members.size(), 2u);
	EXPECT_STREQ(Members[0].Name(), "Alice");
	EXPECT_TRUE(Members[0].IsIndividuallyFollowed());
	EXPECT_EQ(Members[0].FriendState(), IFriends::FRIEND_CLAN);
	EXPECT_EQ(Members[0].ServerInfo(), List.Groups()[Default][0].ServerInfo());
	EXPECT_STREQ(Members[1].Name(), "Bob");
	EXPECT_FALSE(Members[1].IsIndividuallyFollowed());

	m_Friends.RemoveFriend("", "Guild");
	ASSERT_TRUE(List.Update(m_Friends, m_Browser, false));
	EXPECT_TRUE(List.FollowedClans().empty());
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	EXPECT_STREQ(List.Groups()[Default][0].Name(), "Alice");
}

TEST_F(CServerBrowserStateTest, ClanPreviewLocallyCountsOnlyTheExactTag)
{
	AddServer("127.0.0.1:8303", "Server", 3, 3, {Client("Alice", "Guild"), Client("Bob", "Guild"), Client("Other", "guild")});
	CQmBrowserFollowSearch Search;
	Search.Update(m_Browser, "Guild", true);
	EXPECT_EQ(Search.ClanPreview().m_Online, 2);
	EXPECT_EQ(Search.ClanPreview().m_aNames[0], "Alice");
	EXPECT_EQ(Search.ClanPreview().m_aNames[1], "Bob");
	EXPECT_EQ(Search.OnlinePlayer().m_pClient, nullptr);

	Search.Update(m_Browser, "Unknown", true);
	EXPECT_EQ(Search.ClanPreview().m_Online, 0);
	EXPECT_TRUE(Search.ClanPreview().m_aNames[0].empty());
}

TEST_F(CServerBrowserStateTest, PlayerPreviewFindsAnUnfollowedPlayerInTheLocalBrowser)
{
	AddServer("127.0.0.1:8303", "Server", 1, 1, {Client("NewbieZero", "Guild")});
	CQmBrowserFollowSearch Search;
	Search.Update(m_Browser, "NewbieZero", false);
	const auto Match = Search.OnlinePlayer();
	ASSERT_NE(Match.m_pClient, nullptr);
	EXPECT_STREQ(Match.m_pClient->m_aClan, "Guild");
	EXPECT_STREQ(Match.m_pServer->m_aName, "Server");
	Search.Update(m_Browser, "newbiezero", false);
	EXPECT_EQ(Search.OnlinePlayer().m_pClient, nullptr);
}

TEST_F(CServerBrowserStateTest, FriendListRefreshesLatencyAfterPingUpdate)
{
	m_Friends.AddFriend("Alice", "Clan");
	AddServer("127.0.0.1:8303", "Server", 1, 1, {Client("Alice", "Clan")});
	CServerBrowserTestAccess::Sort(m_Browser);
	CQmBrowserFriendList List;
	List.Update(m_Friends, m_Browser, false);
	const int Default = m_Friends.FindCategory(IFriends::DEFAULT_CATEGORY);
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	const int OldLatency = List.Groups()[Default][0].ServerInfo()->m_Latency;

	CServerBrowserTestAccess::SetPingCache(m_Browser, new CTestPingCache());
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	CServerBrowserTestAccess::SetLatency(m_Browser, Address, 42);
	List.Update(m_Friends, m_Browser, false);
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	EXPECT_NE(OldLatency, 42);
	EXPECT_EQ(List.Groups()[Default][0].ServerInfo()->m_Latency, 42);
}

TEST_F(CServerBrowserStateTest, RequestServerPingQueuesOnceAndRespectsFailureCooldown)
{
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	AddServer("127.0.0.1:8303", "Server", "Kobra");
	auto &Entry = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Entry.m_Info.m_Location = CServerInfo::LOC_CHINA;
	Entry.m_Info.m_LatencyIsEstimated = true;
	Entry.m_GotInfo = 1;

	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), &Entry);
	EXPECT_TRUE(Entry.m_RequestIgnoreInfo);
	EXPECT_EQ(Entry.m_RequestTime, 0);

	// 重复调用（同一行每帧渲染）不重复入队。
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);

	// 请求已发出后超时被释放：条目标记为补测失败，不会立刻重新入队。
	Entry.m_RequestTime = time_get();
	CServerBrowserTestAccess::ReleaseQueuedRequest(m_Browser);
	ASSERT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), nullptr);
	EXPECT_FALSE(Entry.m_PingProbePending);
	EXPECT_TRUE(Entry.m_PingProbeFailed);
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);

	// 已有可用实测值后不再补测。
	Entry.m_Info.m_LatencyIsEstimated = false;
	Entry.m_Info.m_Latency = 42;
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);
}

TEST_F(CServerBrowserStateTest, RequestServerPingOnlyMeasuresChinaServers)
{
	AddServer("127.0.0.1:8303", "Foreign", "Kobra");
	auto &Entry = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Entry.m_Info.m_Location = CServerInfo::LOC_EUROPE;
	Entry.m_Info.m_LatencyIsEstimated = true;
	Entry.m_GotInfo = 1;

	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);
}

TEST_F(CServerBrowserStateTest, RequestServerPingDeduplicatesByIpAddress)
{
	// 同一 IP 上的两个端口实例：只排队一个探测请求。
	AddServer("127.0.0.1:8303", "First", "Kobra");
	AddServer("127.0.0.1:8304", "Second", "Kobra");
	for(int Index = 0; Index < 2; Index++)
	{
		auto &Entry = CServerBrowserTestAccess::Entry(m_Browser, Index);
		Entry.m_Info.m_Location = CServerInfo::LOC_CHINA;
		Entry.m_Info.m_LatencyIsEstimated = true;
		Entry.m_GotInfo = 1;
	}

	NETADDR FirstAddress;
	ASSERT_FALSE(net_addr_from_str(&FirstAddress, "127.0.0.1:8303"));
	NETADDR SecondAddress;
	ASSERT_FALSE(net_addr_from_str(&SecondAddress, "127.0.0.1:8304"));
	m_Browser.RequestServerPing(FirstAddress);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	m_Browser.RequestServerPing(SecondAddress);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
}

TEST_F(CServerBrowserStateTest, PingReplyUpdatesEveryInstanceOnSameIpAndStopsRemeasuring)
{
	AddServer("127.0.0.1:8303", "First", "Kobra");
	AddServer("127.0.0.1:8304", "Second", "Kobra");
	auto &First = CServerBrowserTestAccess::Entry(m_Browser, 0);
	auto &Second = CServerBrowserTestAccess::Entry(m_Browser, 1);
	for(IServerBrowser::CServerEntry *pEntry : {&First, &Second})
	{
		pEntry->m_Info.m_Location = CServerInfo::LOC_CHINA;
		pEntry->m_Info.m_LatencyIsEstimated = true;
		pEntry->m_Info.m_Latency = 199;
		pEntry->m_GotInfo = 1;
	}
	CServerBrowserTestAccess::SetPingCache(m_Browser, new CTestPingCache());

	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	m_Browser.RequestServerPing(Address);
	ASSERT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);

	// 模拟 GETINFO 回复：请求约 10ms 前发出，测得延迟应远小于估算值 199。
	First.m_RequestTime = time_get() - time_freq() / 100;
	CServerInfo Reply{};
	Reply.m_Type = SERVERINFO_EXTENDED;
	m_Browser.OnServerInfoUpdate(Address, CServerBrowserTestAccess::GenerateToken(m_Browser, Address), &Reply);

	// 同一 IP 的所有端口实例都获得实测值并退出估计状态。
	EXPECT_FALSE(First.m_Info.m_LatencyIsEstimated);
	EXPECT_FALSE(Second.m_Info.m_LatencyIsEstimated);
	EXPECT_EQ(First.m_Info.m_Latency, Second.m_Info.m_Latency);
	EXPECT_NE(First.m_Info.m_Latency, 199);
	EXPECT_TRUE(CServerInfo::IsUsableLatency(First.m_Info.m_Latency));
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), nullptr);
	EXPECT_FALSE(First.m_PingProbePending);
	EXPECT_FALSE(First.m_PingProbeFailed);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);

	// 已有实测值后，行再次可见也不会重复测速。
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);
}

TEST_F(CServerBrowserStateTest, FailedProbeLetsSiblingPortOnSameIpTryLater)
{
	// 同一 IP 的两个端口：先探测的实例无响应时，不能长期占住整个 IP 的探测机会。
	AddServer("127.0.0.1:8303", "First", "Kobra");
	AddServer("127.0.0.1:8304", "Second", "Kobra");
	for(int Index = 0; Index < 2; Index++)
	{
		auto &Entry = CServerBrowserTestAccess::Entry(m_Browser, Index);
		Entry.m_Info.m_Location = CServerInfo::LOC_CHINA;
		Entry.m_Info.m_LatencyIsEstimated = true;
		Entry.m_GotInfo = 1;
	}
	auto &First = CServerBrowserTestAccess::Entry(m_Browser, 0);
	auto &Second = CServerBrowserTestAccess::Entry(m_Browser, 1);
	NETADDR FirstAddress, SecondAddress;
	ASSERT_FALSE(net_addr_from_str(&FirstAddress, "127.0.0.1:8303"));
	ASSERT_FALSE(net_addr_from_str(&SecondAddress, "127.0.0.1:8304"));

	m_Browser.RequestServerPing(FirstAddress);
	ASSERT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	First.m_RequestTime = time_get();
	CServerBrowserTestAccess::ReleaseQueuedRequest(m_Browser);
	ASSERT_TRUE(First.m_PingProbeFailed);

	// 同 IP 的去重窗口内仍不重复探测。
	m_Browser.RequestServerPing(SecondAddress);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);

	// 窗口过后，失败实例保持静默，探测机会交给存活的另一个实例。
	CServerBrowserTestAccess::AgePingRequestWindow(m_Browser, FirstAddress);
	m_Browser.RequestServerPing(FirstAddress);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);
	m_Browser.RequestServerPing(SecondAddress);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	EXPECT_TRUE(Second.m_PingProbePending);
}

TEST_F(CServerBrowserStateTest, RefreshingServerListClearsProbeState)
{
	// 列表刷新会重建条目：失败标记和按 IP 的探测记录都不能残留，否则刷新后
	// 同一服务器永远不再补测。
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	AddServer("127.0.0.1:8303", "Server", "Kobra");
	auto &Entry = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Entry.m_Info.m_Location = CServerInfo::LOC_CHINA;
	Entry.m_Info.m_LatencyIsEstimated = true;
	Entry.m_GotInfo = 1;
	m_Browser.RequestServerPing(Address);
	ASSERT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	Entry.m_RequestTime = time_get();
	CServerBrowserTestAccess::ReleaseQueuedRequest(m_Browser);
	ASSERT_TRUE(Entry.m_PingProbeFailed);

	CServerBrowserTestAccess::CleanUp(m_Browser);
	AddServer("127.0.0.1:8303", "Server", "Kobra");
	auto &Refreshed = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Refreshed.m_Info.m_Location = CServerInfo::LOC_CHINA;
	Refreshed.m_Info.m_LatencyIsEstimated = true;
	Refreshed.m_GotInfo = 1;
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
}

TEST_F(CServerBrowserStateTest, RequestServerPingAlsoMeasuresChineseNamedServerWithoutChinaLocation)
{
	// 国服也挂在 DDraceNetwork 社区下，master 的 location 可能不是 as:cn；
	// 名称带 CHN 时同样要补测，与名称列短名使用同一判定口径。
	AddServer("127.0.0.1:8303", "CHN1 北京", "Kobra");
	auto &Entry = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Entry.m_Info.m_Location = CServerInfo::LOC_ASIA;
	Entry.m_Info.m_LatencyIsEstimated = true;
	Entry.m_GotInfo = 1;

	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	m_Browser.RequestServerPing(Address);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
}

TEST(ServerBrowserLatencyDisplay, FormatsUsableValuesAndPlaceholder)
{
	char aBuffer[8];
	CServerInfo::FormatLatency(aBuffer, 42);
	EXPECT_STREQ(aBuffer, "42");
	CServerInfo::FormatLatency(aBuffer, 199);
	EXPECT_STREQ(aBuffer, "199");
	CServerInfo::FormatLatency(aBuffer, CServerInfo::LATENCY_UNKNOWN);
	EXPECT_STREQ(aBuffer, "--");
	CServerInfo::FormatLatency(aBuffer, -1);
	EXPECT_STREQ(aBuffer, "--");

	EXPECT_TRUE(CServerInfo::IsUsableLatency(0));
	EXPECT_TRUE(CServerInfo::IsUsableLatency(CServerInfo::LATENCY_UNKNOWN - 1));
	EXPECT_FALSE(CServerInfo::IsUsableLatency(CServerInfo::LATENCY_UNKNOWN));
	EXPECT_FALSE(CServerInfo::IsUsableLatency(-1));
}

TEST_F(CServerBrowserStateTest, PingUpdateRequestsResortOnlyWhenOrderDependsOnPing)
{
	AddServer("127.0.0.1:8303", "Server", "Kobra");
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	CServerBrowserTestAccess::SetPingCache(m_Browser, new CTestPingCache());

	g_Config.m_BrSort = IServerBrowser::SORT_NAME;
	CServerBrowserTestAccess::SetLatency(m_Browser, Address, 42);
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));

	g_Config.m_BrSort = IServerBrowser::SORT_PING;
	CServerBrowserTestAccess::SetLatency(m_Browser, Address, 43);
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
}

TEST_F(CServerBrowserStateTest, FriendListIgnoreClanMovesMatchedNameOutOfOffline)
{
	m_Friends.AddFriend("Alice", "OldClan");
	AddServer("127.0.0.1:8303", "Server", 1, 1, {Client("Alice", "NewClan")});
	CQmBrowserFriendList List;
	CServerBrowserTestAccess::Sort(m_Browser);
	List.Update(m_Friends, m_Browser, false);
	const int Offline = m_Friends.FindCategory(IFriends::OFFLINE_CATEGORY);
	ASSERT_EQ(List.Groups()[Offline].size(), 1u);
	EXPECT_EQ(List.Groups()[Offline][0].ServerInfo(), nullptr);

	g_Config.m_ClFriendsIgnoreClan = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	List.Update(m_Friends, m_Browser, true);
	EXPECT_TRUE(List.Groups()[Offline].empty());
	const int Default = m_Friends.FindCategory(IFriends::DEFAULT_CATEGORY);
	ASSERT_EQ(List.Groups()[Default].size(), 1u);
	EXPECT_STREQ(List.Groups()[Default][0].Clan(), "NewClan");
	EXPECT_NE(List.Groups()[Default][0].ServerInfo(), nullptr);
}

TEST_F(CServerBrowserStateTest, FriendStateIsReusedUntilFriendRevisionOrClanModeChanges)
{
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	AddServer(Address);
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Friends.m_Queries, 1);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendState, IFriends::FRIEND_NO);

	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(m_Friends.m_Queries, 1);
	m_Friends.AddFriend("Alice", "Clan");
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(m_Friends.m_Queries, 2);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendState, IFriends::FRIEND_PLAYER);

	g_Config.m_ClFriendsIgnoreClan = 1;
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(m_Friends.m_Queries, 3);

	CServerInfo Updated = *m_Browser.Get(0);
	str_copy(Updated.m_vClients[0].m_aName, "Bob");
	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Updated);
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(m_Friends.m_Queries, 4);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendState, IFriends::FRIEND_NO);
}

TEST_F(CServerBrowserStateTest, AddressReplacementInvalidatesFriendStateAndFriendListRevision)
{
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	const uint64_t EmptyRevision = m_Browser.FriendListRevision();
	AddServer(Address);
	EXPECT_NE(m_Browser.FriendListRevision(), EmptyRevision);
	CServerBrowserTestAccess::Sort(m_Browser);
	ASSERT_EQ(m_Friends.m_Queries, 1);

	const uint64_t LoadedRevision = m_Browser.FriendListRevision();
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8304"));
	CServerBrowserTestAccess::ReplaceFirstAddress(m_Browser, Address);
	EXPECT_NE(m_Browser.FriendListRevision(), LoadedRevision);
	ASSERT_NE(m_Browser.Find(Address), nullptr);
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_EQ(m_Friends.m_Queries, 2);
	EXPECT_EQ(m_Browser.Get(0)->m_aAddresses[0], Address);
}

TEST_F(CServerBrowserStateTest, UpdatingExistingServerInfoInvalidatesFriendListSnapshot)
{
	NETADDR Address;
	ASSERT_FALSE(net_addr_from_str(&Address, "127.0.0.1:8303"));
	AddServer(Address);
	const uint64_t Revision = m_Browser.FriendListRevision();
	CServerInfo Updated = m_Browser.Find(Address)->m_Info;
	str_copy(Updated.m_aName, "Updated server");
	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Updated);
	EXPECT_NE(m_Browser.FriendListRevision(), Revision);
	EXPECT_STREQ(m_Browser.Find(Address)->m_Info.m_aName, "Updated server");
}

namespace
{
	std::string HttpListEntry(const char *pAddresses, const char *pName = "Example")
	{
		return std::string("{\"addresses\":") + pAddresses + R"(,"location":"eu","info":{"max_clients":16,"max_players":16,"passworded":false,"game_type":"DDRace","name":")" + pName + R"(","map":{"name":"Map"},"version":"0.6","clients":[]}})";
	}

	bool ParseHttpListForTest(const std::string &Text, std::vector<CServerInfo> &vServers)
	{
		json_value *pJson = JsonParse(Text.c_str(), Text.size());
		const bool Failed = ServerBrowserParseHttpList(pJson, &vServers);
		json_value_free(pJson);
		return Failed;
	}
}

TEST(ServerBrowserHttpParse, PreservesAddressPreferenceAndSkipsUnsupportedServers)
{
	std::vector<CServerInfo> vServers;
	const std::string Text = "{\"servers\":[" +
				 HttpListEntry(R"(["tw-0.7+udp://127.0.0.1:8303","tw-0.6+udp://127.0.0.1:8304"])", "Mixed") + "," +
				 HttpListEntry(R"(["invalid://127.0.0.1:8303"])") + "," +
				 HttpListEntry(R"(["tw-0.7+udp://127.0.0.1:8305"])", "Seven") + "]}";
	ASSERT_FALSE(ParseHttpListForTest(Text, vServers));
	ASSERT_EQ(vServers.size(), 2u);
	EXPECT_STREQ(vServers[0].m_aName, "Mixed");
	EXPECT_EQ(vServers[0].m_NumAddresses, 1);
	EXPECT_EQ(vServers[0].m_aAddresses[0].port, 8304);
	EXPECT_STREQ(vServers[1].m_aName, "Seven");
	EXPECT_EQ(vServers[1].m_aAddresses[0].port, 8305);
}

TEST(ServerBrowserHttpParse, InvalidResponsePreservesPublishedList)
{
	std::vector<CServerInfo> vServers(1);
	str_copy(vServers[0].m_aName, "Old list");
	for(const std::string &Text : {std::string("not json"), std::string("{}"),
		    "{\"servers\":[" + HttpListEntry(R"(["tw-0.6+udp://127.0.0.1:8303"])") + R"(,{"addresses":false,"info":{}}]})"})
	{
		EXPECT_TRUE(ParseHttpListForTest(Text, vServers));
		ASSERT_EQ(vServers.size(), 1u);
		EXPECT_STREQ(vServers[0].m_aName, "Old list");
	}
}

TEST(ServerBrowserHttpParse, EmptySuccessReplacesOldListAndSkipsInvalidInfo)
{
	std::vector<CServerInfo> vServers(1);
	EXPECT_FALSE(ParseHttpListForTest(R"({"servers":[]})", vServers));
	EXPECT_TRUE(vServers.empty());
	const std::string Text = R"({"servers":[{"addresses":["tw-0.6+udp://127.0.0.1:8303"],"info":{}},)" +
				 HttpListEntry(R"(["tw-0.6+udp://127.0.0.1:8304"])") + "]}";
	ASSERT_FALSE(ParseHttpListForTest(Text, vServers));
	ASSERT_EQ(vServers.size(), 1u);
	EXPECT_EQ(vServers[0].m_aAddresses[0].port, 8304);
}

namespace
{
	class CPublishedHttpList : public IServerBrowserHttp
	{
	public:
		uint64_t m_Revision = 0;
		CServerInfo m_Info{};
		void Shutdown() override {}
		void Update() override {}
		uint64_t Revision() const override { return m_Revision; }
		bool IsRefreshing() const override { return false; }
		bool IsError() const override { return false; }
		bool IsStale() const override { return false; }
		void Refresh() override {}
		bool GetBestUrl(const char **ppUrl) const override
		{
			*ppUrl = nullptr;
			return true;
		}
		int NumServers() const override { return m_Revision ? 1 : 0; }
		const CServerInfo &Server(int) const override { return m_Info; }
	};
}

TEST_F(CServerBrowserStateTest, AutomaticallyPublishedHttpRevisionUpdatesVisibleListWithoutManualRefresh)
{
	str_copy(g_Config.m_BrLocation, "auto");
	auto *pHttp = new CPublishedHttpList;
	auto *pPings = new CTestPingCache;
	CServerBrowserTestAccess::SetHttp(m_Browser, pHttp);
	CServerBrowserTestAccess::SetPingCache(m_Browser, pPings);
	pHttp->m_Info.m_NumAddresses = 1;
	ASSERT_EQ(net_addr_from_str(&pHttp->m_Info.m_aAddresses[0], "127.0.0.1:8303"), 0);
	pHttp->m_Info.m_MaxClients = pHttp->m_Info.m_MaxPlayers = 16;
	str_copy(pHttp->m_Info.m_aName, "Recovered");
	pHttp->m_Revision = 1;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Recovered");
	str_copy(pHttp->m_Info.m_aName, "Newer");
	pHttp->m_Revision = 2;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Newer");
}
