#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiTokens.h>

#include <gtest/gtest.h>

// 「添加功能」这类下拉触发器只允许一条胶囊：文案与 chevron 在同一块表面里，
// 圆角与下方输入框同族，chevron 盒宽跟字号走。早先它被拆成「按钮 + 旁边独立
// 圆箭头」，两套底色、两个高度，箭头还比文字大一圈——这些断言把几何钉死。
TEST(QmDropdownTriggerLayout, RadiusFollowsListRowCapsule)
{
	for(const float Height : {16.0f, 20.0f, 26.0f, 40.0f})
	{
		SCOPED_TRACE(::testing::Message() << "height=" << Height);
		const CUIRect Rect{0.0f, 0.0f, 220.0f, Height};
		const ui_widget::SDropdownTriggerLayout Layout = ui_widget::ResolveDropdownTriggerLayout(Rect, 12.0f);
		EXPECT_FLOAT_EQ(Layout.m_Radius, ui_token::list::RowRadius(Height));
	}
}

TEST(QmDropdownTriggerLayout, ChevronStaysInsideTheCapsuleAndNeverFillsTheRow)
{
	const CUIRect Rect{100.0f, 50.0f, 220.0f, 20.0f};
	const float FontSize = 12.0f;
	const ui_widget::SDropdownTriggerLayout Layout = ui_widget::ResolveDropdownTriggerLayout(Rect, FontSize);

	// chevron 必须在胶囊里面：右端不越界，上下居中不越界。
	EXPECT_LE(Layout.m_Chevron.x + Layout.m_Chevron.w, Rect.x + Rect.w + 0.01f);
	EXPECT_GE(Layout.m_Chevron.x, Rect.x);
	EXPECT_GE(Layout.m_Chevron.y, Rect.y);
	EXPECT_LE(Layout.m_Chevron.y + Layout.m_Chevron.h, Rect.y + Rect.h + 0.01f);
	// 盒宽 = 字号 + 一档行内边距（且不超过行高），不会被撑成「比文字大一圈」。
	const float ExpectedBox = std::min(Rect.h, FontSize + ui_token::spacing::XS * 2.0f);
	EXPECT_NEAR(Layout.m_Chevron.w, ExpectedBox, 0.01f);
	EXPECT_NEAR(Layout.m_Chevron.h, ExpectedBox, 0.01f);
}

TEST(QmDropdownTriggerLayout, LabelInsetMatchesDropdownEntryInset)
{
	const CUIRect Rect{0.0f, 0.0f, 220.0f, 20.0f};
	const float FontSize = 12.0f;
	const ui_widget::SDropdownTriggerLayout Layout = ui_widget::ResolveDropdownTriggerLayout(Rect, FontSize);

	// 文案左缘 = 胶囊左缘 + EntryInsetX(FontSize, 行高)：与弹层条目同一内退。
	EXPECT_NEAR(Layout.m_Label.x, Rect.x + ui_token::dropdown::EntryInsetX(FontSize, Rect.h), 0.01f);
	EXPECT_GT(Layout.m_Label.w, 0.0f);
	// 文案区与 chevron 不重叠：chevron 起于文案区右缘之后。
	EXPECT_GE(Layout.m_Chevron.x, Layout.m_Label.x + Layout.m_Label.w - 0.01f);
}

TEST(QmDropdownTriggerLayout, NarrowTriggersStillLeaveRoomForText)
{
	// 窄到只有两倍行高时也不能让 chevron 把文案区吃成负数。
	const CUIRect Rect{0.0f, 0.0f, 44.0f, 20.0f};
	const ui_widget::SDropdownTriggerLayout Layout = ui_widget::ResolveDropdownTriggerLayout(Rect, 12.0f);
	EXPECT_GT(Layout.m_Label.w, 0.0f);
	EXPECT_GT(Layout.m_Chevron.w, 0.0f);
}
