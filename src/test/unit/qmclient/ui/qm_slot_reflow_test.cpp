// 卡片换位追随的语义契约：按槽位序号算差值、跳太远直接对齐、切列直接对齐。
// 这些行为不依赖渲染上下文，只用纯函数与状态断言，避免源码字符串合同。
#include <game/client/QmUi/QmSlotReflow.h>
#include <game/client/QmUi/cards/QmCardCatalogTeeSkinListState.h>
#include <game/client/components/qmclient/browser_row_reflow.h>

#include <gtest/gtest.h>

#include <cmath>

TEST(QmSlotReflow, SlotDeltaOffsetPointsBackToOldPosition)
{
	// 3 列、格子 100x80：从槽位 1（第 0 行第 1 列）换到槽位 0，
	// 卡片要往右挪一格才能看起来停在原处。
	const vec2 Right = CQmSlotReflow::SlotDeltaOffset(1, 0, 3, 100.0f, 80.0f);
	EXPECT_FLOAT_EQ(Right.x, 100.0f);
	EXPECT_FLOAT_EQ(Right.y, 0.0f);
	// 从槽位 4（第 1 行第 1 列）换到槽位 1：往下挪一行。
	const vec2 Down = CQmSlotReflow::SlotDeltaOffset(4, 1, 3, 100.0f, 80.0f);
	EXPECT_FLOAT_EQ(Down.x, 0.0f);
	EXPECT_FLOAT_EQ(Down.y, 80.0f);
}

TEST(QmSlotReflow, FirstSightHasNoOffset)
{
	CQmSlotReflow Reflow;
	Reflow.BeginFrame(1.0f / 60.0f, 3, false);
	const vec2 Offset = Reflow.Track("A", 5, 100.0f, 80.0f);
	EXPECT_FLOAT_EQ(Offset.x, 0.0f);
	EXPECT_FLOAT_EQ(Offset.y, 0.0f);
}

TEST(QmSlotReflow, DeletedNeighbourPullsCardUpThenSettles)
{
	CQmSlotReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 3, false);
	Reflow.Track("A", 3, 100.0f, 80.0f);
	// 前面删掉一个：槽位 3 -> 2，视觉上先停在原处，偏移 = +1 行。
	Reflow.BeginFrame(Dt, 3, false);
	const vec2 First = Reflow.Track("A", 2, 100.0f, 80.0f);
	EXPECT_NEAR(First.y, 80.0f, 0.01f);
	// 一秒之后应当收敛回布局位置。
	vec2 Offset = First;
	for(int Frame = 0; Frame < 60; ++Frame)
	{
		Reflow.BeginFrame(Dt, 3, false);
		Offset = Reflow.Track("A", 2, 100.0f, 80.0f);
	}
	EXPECT_LT(std::abs(Offset.y), 1.0f);
}

TEST(QmSlotReflow, SnapForcesLayoutPosition)
{
	CQmSlotReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 3, false);
	Reflow.Track("A", 0, 100.0f, 80.0f);
	Reflow.BeginFrame(Dt, 3, false);
	// 0 -> 1：往左一格，偏移是 +1 格（卡片先停在原处）。
	EXPECT_GT(std::abs(Reflow.Track("A", 1, 100.0f, 80.0f).x), 0.5f);
	// 滚动/切页时直接对齐：任何残留偏移都必须清零。
	Reflow.BeginFrame(Dt, 3, true);
	EXPECT_FLOAT_EQ(Reflow.Track("A", 1, 100.0f, 80.0f).x, 0.0f);
	EXPECT_FLOAT_EQ(Reflow.Track("A", 1, 100.0f, 80.0f).y, 0.0f);
}

TEST(QmSlotReflow, ColumnChangeSnaps)
{
	CQmSlotReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 3, false);
	Reflow.Track("A", 6, 100.0f, 80.0f);
	Reflow.BeginFrame(Dt, 4, false);
	// 换列后槽位含义整体变了，不做动画，直接落位。
	EXPECT_FLOAT_EQ(Reflow.Track("A", 6, 100.0f, 80.0f).y, 0.0f);
	EXPECT_FLOAT_EQ(Reflow.Track("A", 6, 100.0f, 80.0f).x, 0.0f);
}

TEST(QmSlotReflow, HugeJumpDoesNotAnimate)
{
	CQmSlotReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 3, false);
	Reflow.Track("A", 0, 100.0f, 80.0f);
	// 换筛选后同一个名字落到很远的槽位：应当是直接对齐，而不是飞过去。
	Reflow.BeginFrame(Dt, 3, false);
	const vec2 Offset = Reflow.Track("A", 20, 100.0f, 80.0f);
	EXPECT_FLOAT_EQ(Offset.x, 0.0f);
	EXPECT_FLOAT_EQ(Offset.y, 0.0f);
}

TEST(QmSlotReflow, ExternalItemsShareTheResourceListTrajectory)
{
	CQmSlotReflow Reflow;
	CQmSlotReflow::CItem Item;
	for(int Frame = 0; Frame < 60; ++Frame)
	{
		const int Slot = Frame == 0 ? 2 : (Frame < 10 ? 0 : 1);
		Reflow.BeginFrame(1.0f / 60.0f, 3, false);
		const vec2 Expected = Reflow.Track("skin", Slot, 100, 50);
		EXPECT_EQ(Reflow.Track(Item, Slot, 100, 50), Expected);
		EXPECT_EQ(Reflow.Track(Item, Slot, 100, 50), Expected);
		EXPECT_EQ(Item.DisplayedOffset(Slot), Expected);
	}
	Reflow.Reset();
	Reflow.BeginFrame(1.0f / 60.0f, 3, false);
	EXPECT_EQ(Reflow.Track(Item, 0, 100, 50), vec2(0, 0));
}

TEST(QmSlotReflow, SlowFramesKeepDisplacedCardBoundedAndSettle)
{
	CQmSlotReflow Reflow;
	Reflow.BeginFrame(0.1f, 3, false);
	Reflow.Track("A", 3, 100.0f, 80.0f);
	vec2 Offset;
	for(int Frame = 0; Frame < 120; ++Frame)
	{
		Reflow.BeginFrame(0.1f, 3, false);
		Offset = Reflow.Track("A", 2, 100.0f, 80.0f);
		ASSERT_TRUE(std::isfinite(Offset.x));
		ASSERT_TRUE(std::isfinite(Offset.y));
		ASSERT_LE(std::abs(Offset.x), 200.0f);
		ASSERT_LE(std::abs(Offset.y), 80.0f);
	}
	EXPECT_FLOAT_EQ(Offset.x, 0.0f);
	EXPECT_FLOAT_EQ(Offset.y, 0.0f);
}

TEST(SettingsTeeSkinListState, ReflowReadsDoNotAdvanceAndDisablingMotionSettlesImmediately)
{
	CSettingsTeeSkinListState State;
	auto &Row = State.Resolve("bluekitty", std::nullopt);
	State.BeginReflow(10, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	State.RowOffset(Row, 1, 100, 50, true);
	State.BeginReflow(11, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	const vec2 Moved = State.RowOffset(Row, 0, 100, 50, true);
	EXPECT_EQ(Moved, vec2(100, 0));
	EXPECT_EQ(State.RowOffset(Row, 0, 100, 50, false), Moved);
	State.BeginReflow(11, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	EXPECT_EQ(State.RowOffset(Row, 0, 100, 50, true), Moved);
	State.BeginReflow(12, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, false);
	EXPECT_EQ(State.RowOffset(Row, 0, 100, 50, true), vec2(0, 0));
	State.BeginReflow(13, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	EXPECT_EQ(State.RowOffset(Row, 0, 100, 50, true), vec2(0, 0));
}

TEST(SettingsTeeSkinListState, ReturningToTheListOrChangingCollectionDoesNotReplayOldMovement)
{
	CSettingsTeeSkinListState State;
	auto &Row = State.Resolve("bluekitty", std::nullopt);
	State.BeginReflow(1, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	State.RowOffset(Row, 1, 100, 50, true);
	State.BeginReflow(3, 1.0f / 60.0f, 3, EQmTeeSkinCollection::ALL, true);
	EXPECT_EQ(State.RowOffset(Row, 0, 100, 50, true), vec2(0, 0));
	State.BeginReflow(4, 1.0f / 60.0f, 3, EQmTeeSkinCollection::FAVORITES, true);
	EXPECT_EQ(State.RowOffset(Row, 2, 100, 50, true), vec2(0, 0));
}

TEST(QmSlotReflow, KeyedItemsKeepReflowAcrossFrames)
{
	CQmSlotReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 1, false);
	EXPECT_EQ(Reflow.Track(42u, 5, 0.0f, 40.0f), vec2(0.0f, 0.0f));
	// 同一整数身份从第 5 行换到第 3 行：首帧停在旧位置（+2 行）。
	Reflow.BeginFrame(Dt, 1, false);
	const vec2 Moved = Reflow.Track(42u, 3, 0.0f, 40.0f);
	EXPECT_FLOAT_EQ(Moved.y, 80.0f);
	// 身份不同则各自记账，不会串到别的行。
	EXPECT_EQ(Reflow.Track(43u, 3, 0.0f, 40.0f), vec2(0.0f, 0.0f));
}

TEST(QmSlotReflow, ClampModeKeepsFarJumpsInDirectionInsteadOfSnapping)
{
	CQmSlotReflow Reflow;
	Reflow.SetMaxOffsetPixels(160.0f);
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 1, false);
	Reflow.Track(7u, 0, 0.0f, 40.0f);
	// 0 -> 100 行：默认模式会直接对齐，夹取模式保留方向并夹到 -4 行。
	Reflow.BeginFrame(Dt, 1, false);
	const vec2 Moved = Reflow.Track(7u, 100, 0.0f, 40.0f);
	EXPECT_FLOAT_EQ(Moved.y, -160.0f);
	vec2 Offset = Moved;
	for(int Frame = 0; Frame < 90; ++Frame)
	{
		Reflow.BeginFrame(Dt, 1, false);
		Offset = Reflow.Track(7u, 100, 0.0f, 40.0f);
	}
	EXPECT_LT(std::abs(Offset.y), 1.0f);
}

TEST(QmSlotReflow, ClampModeCanBeDisabledAgain)
{
	CQmSlotReflow Reflow;
	Reflow.SetMaxOffsetPixels(160.0f);
	Reflow.SetMaxOffsetPixels(0.0f);
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(Dt, 1, false);
	Reflow.Track(9u, 0, 0.0f, 40.0f);
	Reflow.BeginFrame(Dt, 1, false);
	EXPECT_EQ(Reflow.Track(9u, 100, 0.0f, 40.0f), vec2(0.0f, 0.0f));
}

TEST(QmBrowserRowReflow, DisablingMotionSnapsToTheFinalLayout)
{
	CQmBrowserRowReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(1, Dt, 40.0f, true, false);
	EXPECT_EQ(Reflow.Offset(3, 0, true), vec2(0.0f, 0.0f));
	Reflow.BeginFrame(2, Dt, 40.0f, true, false);
	EXPECT_GT(std::abs(Reflow.Offset(3, 1, true).y), 0.5f);
	Reflow.BeginFrame(3, Dt, 40.0f, false, false);
	EXPECT_EQ(Reflow.Offset(3, 2, true), vec2(0.0f, 0.0f));
}

TEST(QmBrowserRowReflow, FarSortIsClampedToFourRows)
{
	CQmBrowserRowReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(1, Dt, 40.0f, true, false);
	Reflow.Offset(9, 0, true);
	Reflow.BeginFrame(2, Dt, 40.0f, true, false);
	EXPECT_NEAR(Reflow.Offset(9, 100, true).y, -4.0f * 40.0f, 0.01f);
}

TEST(QmBrowserRowReflow, NonInteractiveReadsDoNotAdvanceOrMove)
{
	CQmBrowserRowReflow Reflow;
	const float Dt = 1.0f / 60.0f;
	Reflow.BeginFrame(1, Dt, 40.0f, true, false);
	Reflow.Offset(5, 0, true);
	Reflow.BeginFrame(2, Dt, 40.0f, true, false);
	// 背景/测量趟按最终布局绘制，不消费本帧的换位位移。
	EXPECT_EQ(Reflow.Offset(5, 1, false), vec2(0.0f, 0.0f));
	// 同一帧的交互趟仍然从旧槽位开始，说明上一行没有推进状态。
	EXPECT_FLOAT_EQ(Reflow.Offset(5, 1, true).y, -40.0f);
}
