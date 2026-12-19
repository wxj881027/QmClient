#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/qmclient/chat_command_hud_render.h>
#include <game/client/components/qmclient/console_appearance.h>

#include <test/support/qm_real_ui_fixture.h>

#include <algorithm>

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

TEST_F(QmChatCommandHudRender, OpenCompletionPanelUsesCompletionTokens)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/", 1, true, 0));
	Hud.AddServerCommand("info", "", "Information");
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 200.0f, 250.0f, 140.0f, 14.0f, 0.0f, 400.0f);
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));

	const auto CheckColors = [&] {
		auto &vSurfaces = Graphics().m_vRoundedSubmissions;
		vSurfaces.clear();
		QmRenderChatCommandHud(Hud, &m_Ui, m_Ui.TextRender(), vec2(0, 0));
		const auto HasFill = [&](ColorRGBA Color) {
			return std::any_of(vSurfaces.begin(), vSurfaces.end(), [&](const auto &Surface) {
				return Surface.m_FillColor == vec4(Color.r, Color.g, Color.b, Color.a);
			});
		};
		// 面板底与聊天行菜单共用动态岛背景，不再读取控制台配色。
		EXPECT_TRUE(HasFill(ResolveConfiguredHudIslandBackground()));
		// 选中底跟随全局强调色，不再与控制台命令语法色相同。
		EXPECT_TRUE(HasFill(ResolveConfiguredAccentColor().WithAlpha(0.22f)));
	};

	g_Config.m_QmHudIslandBgColor = 0x000040;
	g_Config.m_QmHudIslandBgOpacity = 80;
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::k_BuiltinSchemeBase;
	g_Config.m_QmConsoleOpacity = 95;
	CheckColors();
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::CONFIG_CUSTOM_SCHEME;
	g_Config.m_QmConsoleBackgroundColor = 0x857A42;
	g_Config.m_QmConsoleCommandColor = 0x38C290;
	g_Config.m_QmConsoleOpacity = 40;
	CheckColors();
}

TEST_F(QmChatCommandHudRender, DefaultTopCandidateHighlightsSubtlyAndArgumentModeRendersPlayerPanel)
{
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::k_BuiltinSchemeBase;
	g_Config.m_QmConsoleOpacity = 95;

	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/w ", 3, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	Hud.AddPlayerCandidate("Alice", "Reply to whisper", 0, 5);
	Hud.AddPlayerCandidate("Bob", "Friend", 5, 0);
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 200.0f, 250.0f, 140.0f, 14.0f, 0.0f, 400.0f);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 2);
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_STREQ(Hud.HeaderLabelKey(), "Player completion");

	auto &vSurfaces = Graphics().m_vRoundedSubmissions;
	vSurfaces.clear();
	QmRenderChatCommandHud(Hud, &m_Ui, m_Ui.TextRender(), vec2(0.0f, 0.0f));
	const ColorRGBA ExpectedPrimaryTint = ResolveConfiguredAccentColor().WithAlpha(0.22f).WithMultipliedAlpha(0.65f);
	const bool HasPrimaryTint = std::any_of(vSurfaces.begin(), vSurfaces.end(), [&](const auto &Surface) {
		return Surface.m_FillColor == vec4(ExpectedPrimaryTint.r, ExpectedPrimaryTint.g, ExpectedPrimaryTint.b, ExpectedPrimaryTint.a);
	});
	EXPECT_TRUE(HasPrimaryTint);
}

TEST_F(QmChatCommandHudRender, UsageBadgeAddsLabelOnlyWhenCommandNameFits)
{
	const auto Labels = [&](float Width, unsigned Count) {
		CQmChatCommandHud Hud;
		Hud.BeginUpdate("/", 1, true, 1);
		Hud.AddServerCommand("spectate_long_player_name", "s[player]", "Spectate a player", {Count, Count});
		Hud.EndUpdate();
		Hud.SetLayout(0, 200, Width, 160, 14, 0, Width);
		Graphics().m_vTextSubmissions.clear();
		QmRenderChatCommandHud(Hud, &m_Ui, m_Ui.TextRender(), vec2(-1, -1));
		return Graphics().m_vTextSubmissions.size();
	};
	EXPECT_EQ(Labels(400, 4), Labels(400, 0) + 1);
	EXPECT_EQ(Labels(45, 4), Labels(45, 0));
}
