// 验证真实 UI fixture 的进程级共享文字渲染：重复用例不重复加载字体，但文本功能可用。
#include <game/client/QmUi/UiSurface.h>
#include <game/client/ui.h>

#include <test/support/qm_real_ui_fixture.h>

namespace
{
	class QmRealUiFixtureReuse : public qm_ui_test::CRealUiFixture
	{
	};
}

TEST_F(QmRealUiFixtureReuse, SharedTextRenderLoadsFontsOncePerProcess)
{
	// Bundle 创建时只允许加载一次字体；后续每个用例复用同一 TextRender 实例。
	const qm_ui_test::CSharedRealUiText *pBundle = qm_ui_test::SharedRealUiTextForTest();
	ASSERT_NE(pBundle, nullptr);
	EXPECT_EQ(pBundle->m_LoadFontsCalls, 1);
	const auto *pAgain = qm_ui_test::SharedRealUiTextForTest();
	ASSERT_EQ(pAgain, pBundle);
	EXPECT_EQ(pAgain->m_LoadFontsCalls, 1);
}

TEST_F(QmRealUiFixtureReuse, SharedTextRenderStaysUsableAcrossTests)
{
	const qm_ui_test::CSharedRealUiText *pBundle = qm_ui_test::SharedRealUiTextForTest();
	ASSERT_NE(pBundle, nullptr);
	EXPECT_EQ(pBundle->m_LoadFontsCalls, 1);
	EXPECT_EQ(m_Ui.TextRender(), pBundle->m_pText.get());
	// 与既有 popup 测试相同的文字入口：确认共享 TextRender 仍能真实测宽。
	ITextRender *pTextRender = m_Ui.TextRender();
	ASSERT_NE(pTextRender, nullptr);
	EXPECT_GT(pTextRender->TextWidth(12.0f, "Hello"), 0.0f);
}
