// 弹窗/轻提示的语义契约：队列上限、锚定几何（含父容器夹紧）。
// 这些行为不依赖渲染上下文，按纯函数与队列状态断言，避免源码字符串合同。
#include <base/system.h>

#include <game/client/QmUi/QmPopconfirmGeometry.h>
#include <game/client/QmUi/QmToast.h>
#include <game/client/QmUi/UiTokens.h>

#include <gtest/gtest.h>

namespace
{
	CUIRect MakeRect(float X, float Y, float W, float H)
	{
		CUIRect Rect;
		Rect.x = X;
		Rect.y = Y;
		Rect.w = W;
		Rect.h = H;
		return Rect;
	}
} // namespace

TEST(QmToastQueue, KeepsOnlyNewestEntries)
{
	qm_ui::CToastQueue Queue;
	for(int Index = 0; Index < 5; ++Index)
	{
		char aText[16];
		str_format(aText, sizeof(aText), "toast-%d", Index);
		Queue.Push(EQmToastKind::INFO, aText, {}, 0.0);
	}
	ASSERT_EQ(Queue.Size(), qm_ui::CToastQueue::MAX_VISIBLE);
	// 丢弃最旧的两条，保留最新的三条且顺序不变。
	EXPECT_STREQ("toast-2", Queue.At(0).m_Text.c_str());
	EXPECT_STREQ("toast-4", Queue.At(Queue.Size() - 1).m_Text.c_str());
}

TEST(QmToastQueue, DuplicateTextRefreshesInsteadOfStacking)
{
	qm_ui::CToastQueue Queue;
	Queue.Push(EQmToastKind::SUCCESS, "Saved", {}, 0.0);
	Queue.Push(EQmToastKind::SUCCESS, "Saved", {}, 2.0);
	ASSERT_EQ(Queue.Size(), 1u);
	EXPECT_DOUBLE_EQ(Queue.At(0).m_BornSec, 2.0);
}

TEST(QmToastQueue, ExpiresAfterHoldPlusFadeOut)
{
	qm_ui::CToastQueue Queue;
	qm_ui::SToastOptions Options;
	Options.m_HoldSec = 1.0f;
	Queue.Push(EQmToastKind::INFO, "Done", Options, 10.0);
	Queue.Expire(10.5);
	EXPECT_EQ(Queue.Size(), 1u);
	Queue.Expire(10.0 + 1.0 + qm_ui::CToastQueue::FADE_IN_SEC + qm_ui::CToastQueue::FADE_OUT_SEC + 0.05);
	EXPECT_EQ(Queue.Size(), 0u);
}

TEST(QmToastQueue, ToastExpiresUsingFrameTimeInSeconds)
{
	qm_ui::ClearToasts();
	const double BeforeSec = static_cast<double>(time_get()) / static_cast<double>(time_freq());
	qm_ui::Toast(EQmToastKind::INFO, "Saved");
	const double AfterSec = static_cast<double>(time_get()) / static_cast<double>(time_freq());

	qm_ui::CToastQueue &Queue = qm_ui::Toasts();
	Queue.Expire(BeforeSec + 3.5);
	EXPECT_EQ(Queue.Size(), 1u);
	Queue.Expire(AfterSec + 4.0);
	EXPECT_EQ(Queue.Size(), 0u);
	qm_ui::ClearToasts();
}

TEST(QmToastQueue, AlphaFadesInAndOutWhileReducedMotionKeepsFullAlpha)
{
	qm_ui::CToastQueue Queue;
	qm_ui::SToastOptions Options;
	Options.m_HoldSec = 1.0f;
	Queue.Push(EQmToastKind::INFO, "Working", Options, 0.0);
	const qm_ui::CToastQueue::SEntry &Entry = Queue.At(0);
	EXPECT_LT(Queue.EntryAlpha(Entry, 0.0, 2), 0.05f);
	EXPECT_NEAR(Queue.EntryAlpha(Entry, 0.5, 2), 1.0f, 0.01f);
	EXPECT_LT(Queue.EntryAlpha(Entry, 1.0 + qm_ui::CToastQueue::FADE_OUT_SEC, 2), 0.05f);
	// 动效关闭（等级 0）时不做淡入淡出，避免出现「闪一下」。
	EXPECT_FLOAT_EQ(Queue.EntryAlpha(Entry, 1.0 + qm_ui::CToastQueue::FADE_OUT_SEC, 0), 1.0f);
}

TEST(QmToastQueue, SpringMotionLiftsAndScalesInFullMotionOnly)
{
	qm_ui::CToastQueue Queue;
	Queue.Push(EQmToastKind::INFO, "Saved", {}, 10.0);
	const auto &Entry = Queue.At(0);
	const double End = Entry.m_BornSec + Entry.m_HoldSec + Queue.FADE_OUT_SEC;

	EXPECT_FLOAT_EQ(Queue.EntryOffset(Entry, 10.0, 2), 14.0f);
	EXPECT_FLOAT_EQ(Queue.EntryScale(Entry, 10.0, 2), 0.94f);
	EXPECT_LT(Queue.EntryOffset(Entry, 10.08, 2), 14.0f);
	EXPECT_GT(Queue.EntryOffset(Entry, 10.08, 2), 0.0f);
	EXPECT_GT(Queue.EntryScale(Entry, 10.08, 2), 0.94f);
	EXPECT_LT(Queue.EntryScale(Entry, 10.08, 2), 1.0f);
	EXPECT_LT(Queue.EntryOffset(Entry, 10.22, 2), 0.0f);
	EXPECT_GT(Queue.EntryScale(Entry, 10.22, 2), 1.0f);
	EXPECT_FLOAT_EQ(Queue.EntryOffset(Entry, 10.6, 2), 0.0f);
	EXPECT_FLOAT_EQ(Queue.EntryScale(Entry, 10.6, 2), 1.0f);
	EXPECT_FLOAT_EQ(Queue.EntryOffset(Entry, End, 2), 9.8f);
	EXPECT_FLOAT_EQ(Queue.EntryScale(Entry, End, 2), 0.96f);

	for(int MotionLevel : {1, 0})
	{
		for(double NowSec : {10.0, 10.08, End})
		{
			EXPECT_FLOAT_EQ(Queue.EntryOffset(Entry, NowSec, MotionLevel), 0.0f);
			EXPECT_FLOAT_EQ(Queue.EntryScale(Entry, NowSec, MotionLevel), 1.0f);
		}
	}
}

TEST(QmToastLayout, WidthAdaptsToContentWithIconAndCapsAtLimits)
{
	const float Base = 2.0f * ui_token::toast::PADDING_X + 10.0f;
	// 短文案不再被旧的固定最小宽度撑开。
	EXPECT_FLOAT_EQ(qm_ui::ToastWidth(24.0f, 0.0f, false, 1920.0f), 24.0f + Base);
	// 成功勾选图标计入左侧宽度。
	const float IconWidth = ui_token::toast::ICON_SIZE + ui_token::toast::ICON_GAP;
	EXPECT_FLOAT_EQ(qm_ui::ToastWidth(24.0f, 0.0f, true, 1920.0f), 24.0f + IconWidth + Base);
	EXPECT_TRUE(qm_ui::ToastShowsCheck(EQmToastKind::SUCCESS));
	EXPECT_FALSE(qm_ui::ToastShowsCheck(EQmToastKind::INFO));
	EXPECT_FALSE(qm_ui::ToastShowsCheck(EQmToastKind::FAILED));
	// 长文案与动作按钮受最大宽度约束，窄屏不超过屏幕宽度。
	EXPECT_FLOAT_EQ(qm_ui::ToastWidth(1000.0f, 40.0f, true, 1920.0f), ui_token::toast::MAX_WIDTH);
	EXPECT_FLOAT_EQ(qm_ui::ToastWidth(1000.0f, 40.0f, true, 300.0f), 300.0f);
}

TEST(QmPopconfirmLayout, HangsBelowAnchorRightAligned)
{
	const CUIRect Anchor = MakeRect(500.0f, 300.0f, 40.0f, 20.0f);
	const CUIRect Screen = MakeRect(0.0f, 0.0f, 1000.0f, 800.0f);
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Anchor, 200.0f, 60.0f, Screen);
	EXPECT_FLOAT_EQ(Rect.x, 340.0f);
	EXPECT_FLOAT_EQ(Rect.y, 326.0f);
	EXPECT_FLOAT_EQ(Rect.w, 200.0f);
	EXPECT_FLOAT_EQ(Rect.h, 60.0f);
}

TEST(QmPopconfirmLayout, FlipsAboveAnchorWhenBottomIsTight)
{
	const CUIRect Anchor = MakeRect(500.0f, 740.0f, 40.0f, 20.0f);
	const CUIRect Screen = MakeRect(0.0f, 0.0f, 1000.0f, 800.0f);
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Anchor, 200.0f, 60.0f, Screen);
	EXPECT_FLOAT_EQ(Rect.y, 740.0f - 60.0f - ui_token::popconfirm::ANCHOR_GAP);
}

TEST(QmPopconfirmLayout, ClampsInsideViewport)
{
	const CUIRect Anchor = MakeRect(10.0f, 100.0f, 40.0f, 20.0f);
	const CUIRect Screen = MakeRect(0.0f, 0.0f, 1000.0f, 800.0f);
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Anchor, 200.0f, 60.0f, Screen);
	EXPECT_FLOAT_EQ(Rect.x, ui_token::popconfirm::VIEWPORT_MARGIN);
	EXPECT_GE(Rect.y, ui_token::popconfirm::VIEWPORT_MARGIN);
	EXPECT_LE(Rect.x + Rect.w, Screen.w);
}

TEST(QmPopconfirmLayout, StaysInsideParentBounds)
{
	// 列表裁剪区比窗口小得多：气泡只能在列表里摆放，不能飞进顶部导航。
	const CUIRect Anchor = MakeRect(500.0f, 450.0f, 40.0f, 20.0f);
	const CUIRect Bounds = MakeRect(100.0f, 120.0f, 600.0f, 360.0f);
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Anchor, 200.0f, 60.0f, Bounds);
	EXPECT_GE(Rect.y, Bounds.y);
	EXPECT_LE(Rect.y + Rect.h, Bounds.y + Bounds.h + 0.01f);
	EXPECT_GE(Rect.x, Bounds.x);
	EXPECT_LE(Rect.x + Rect.w, Bounds.x + Bounds.w + 0.01f);
	// 下方放不下就翻到锚点上方，而不是飞出容器。
	EXPECT_LT(Rect.y, Anchor.y);
}

TEST(QmPopconfirmLayout, OversizedPopupShrinksInsideNarrowAndShortParent)
{
	const CUIRect Bounds = MakeRect(30.0f, 70.0f, 6.0f, 9.0f);
	const CUIRect Rect = qm_popconfirm_layout::ResolveRect(Bounds, 240.0f, 80.0f, Bounds);
	EXPECT_GT(Rect.w, 0.0f);
	EXPECT_GT(Rect.h, 0.0f);
	EXPECT_GE(Rect.x, Bounds.x);
	EXPECT_GE(Rect.y, Bounds.y);
	EXPECT_LE(Rect.x + Rect.w, Bounds.x + Bounds.w);
	EXPECT_LE(Rect.y + Rect.h, Bounds.y + Bounds.h);
}
