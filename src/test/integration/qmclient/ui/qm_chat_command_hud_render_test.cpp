#include <game/client/components/qmclient/chat_command_hud_render.h>

#include <test/support/qm_real_ui_fixture.h>

#include <algorithm>

// 独立 UI 测试目标未创建聊天表情组件。命令候选误入表情绘制时直接报错。
void CQmChatEmoji::Render(EQmChatEmoji, float, float, float, float, float) const
{
	ADD_FAILURE() << "Unexpected emoji draw in server command completion";
}

using QmChatCommandHudRender = qm_ui_test::CRealUiFixture;

TEST_F(QmChatCommandHudRender, LabelAllocationFailurePreservesOtherLabelsAndAllowsRetry)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/", 1, true, 0));
	Hud.AddServerCommand("info", "", "Information");
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 200.0f, 250.0f, 140.0f, 14.0f, 0.0f, 400.0f);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 1);

	auto *pTextRender = m_Ui.TextRender();
	const ColorRGBA CallerColor(0.2f, 0.3f, 0.4f, 0.8f);
	pTextRender->TextColor(CallerColor);
	const auto Draw = [&] { QmRenderChatCommandHud(Hud, &m_Ui, pTextRender, vec2(0.0f, 0.0f)); };
	Draw();
	const size_t LabelCount = Graphics().m_vTextSubmissions.size();
	ASSERT_GT(LabelCount, 1u);

	Graphics().m_vTextSubmissions.clear();
	Graphics().m_FailBufferObjectCreate = true;
	EXPECT_NO_THROW(Draw());
	EXPECT_FALSE(Graphics().m_FailBufferObjectCreate);
	EXPECT_EQ(Graphics().m_vTextSubmissions.size() + 1, LabelCount);
	EXPECT_EQ(pTextRender->GetTextColor(), CallerColor);
	pTextRender->QmTextFrameEnd();

	Graphics().m_vTextSubmissions.clear();
	Draw();
	EXPECT_EQ(Graphics().m_vTextSubmissions.size(), LabelCount);
	EXPECT_EQ(pTextRender->GetTextColor(), CallerColor);
}

TEST_F(QmChatCommandHudRender, OpenCompletionPanelFollowsConsoleSchemeAndOpacity)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/", 1, true, 0));
	Hud.AddServerCommand("info", "", "Information");
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 200.0f, 250.0f, 140.0f, 14.0f, 0.0f, 400.0f);
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));

	const auto CheckColors = [&] {
		SCOPED_TRACE(g_Config.m_QmConsoleColorScheme);
		auto &vSurfaces = Graphics().m_vRoundedSubmissions;
		vSurfaces.clear();
		QmRenderChatCommandHud(Hud, &m_Ui, m_Ui.TextRender(), vec2(0, 0));
		const auto HasFill = [&](ColorRGBA Color) {
			return std::any_of(vSurfaces.begin(), vSurfaces.end(), [&](const auto &Surface) {
				return Surface.m_FillColor == vec4(Color.r, Color.g, Color.b, Color.a);
			});
		};
		const auto Palette = QmConsoleAppearance::Palette(g_Config);
		EXPECT_TRUE(HasFill(Palette.m_aColors[QmConsoleAppearance::BACKGROUND]));
		EXPECT_TRUE(HasFill(Palette.m_aColors[QmConsoleAppearance::COMMAND].WithAlpha(0.20f)));
	};

	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::k_BuiltinSchemeBase;
	g_Config.m_QmConsoleOpacity = 95;
	CheckColors();
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::CONFIG_CUSTOM_SCHEME;
	g_Config.m_QmConsoleBackgroundColor = 0x857A42;
	g_Config.m_QmConsoleCommandColor = 0x38C290;
	g_Config.m_QmConsoleOpacity = 40;
	CheckColors();
}
