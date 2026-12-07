#include <game/client/components/qmclient/chat_emoji_hud_render.h>

#include <test/support/qm_real_ui_fixture.h>

#include <algorithm>
#include <utility>
#include <vector>

using QmChatEmojiHudRender = qm_ui_test::CRealUiFixture;

TEST_F(QmChatEmojiHudRender, DrawsLargeSquareEmojiTilesAndRecoversFromLabelAllocationFailure)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
		Hud.AddEmoji(Emoji);
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	ASSERT_EQ(Hud.Layout().m_Columns, 8);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 2);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));

	auto *pTextRender = m_Ui.TextRender();
	const ColorRGBA CallerColor(0.2f, 0.3f, 0.4f, 0.8f);
	pTextRender->TextColor(CallerColor);

	std::vector<std::pair<EQmChatEmoji, CUIRect>> vDrawnEmojis;
	const auto Draw = [&] {
		vDrawnEmojis.clear();
		QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, pTextRender, vec2(0.0f, 0.0f), [&](EQmChatEmoji Emoji, const CUIRect &Rect) {
			vDrawnEmojis.emplace_back(Emoji, Rect);
			return true;
		});
	};

	Draw();
	ASSERT_EQ(vDrawnEmojis.size(), QM_CHAT_EMOJI_COUNT);
	for(const auto &[Emoji, Rect] : vDrawnEmojis)
	{
		EXPECT_NE(Emoji, EQmChatEmoji::NONE);
		EXPECT_FLOAT_EQ(Rect.w, Rect.h);
		EXPECT_GE(Rect.w, Hud.Layout().m_EmojiSize);
	}
	// 选中项应略微放大（或至少不小于基准尺寸）。
	EXPECT_GT(vDrawnEmojis[0].second.w, vDrawnEmojis[1].second.w);
	const size_t LabelCount = Graphics().m_vTextSubmissions.size();
	// 至少包含标题、计数与 16 个短码标签。
	ASSERT_GE(LabelCount, QM_CHAT_EMOJI_COUNT + 2);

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

TEST_F(QmChatEmojiHudRender, UnloadedEmojiTextureFallsBackToPlaceholderAndOverflowDrawsScrollbar)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
		Hud.AddEmoji(Emoji);
	Hud.EndUpdate();
	Hud.SetLayout(10.0f, 260.0f, 220.0f, 8.0f, 4.0f, 134.0f);
	ASSERT_TRUE(Hud.Layout().m_HasScrollbar);

	auto *pTextRender = m_Ui.TextRender();

	int RequestedDraws = 0;
	EXPECT_NO_THROW(QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, pTextRender, vec2(0.0f, 0.0f), [&](EQmChatEmoji, const CUIRect &) {
		++RequestedDraws;
		return false;
	}));
	EXPECT_EQ(RequestedDraws, Hud.LastVisibleIndex() - Hud.FirstVisibleIndex());
	EXPECT_GE(Graphics().m_vTextSubmissions.size(), static_cast<size_t>(RequestedDraws + 2));
}

TEST_F(QmChatEmojiHudRender, OpenGridUsesCurrentConsoleBackgroundAndCommandColor)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	Hud.AddEmoji(QM_CHAT_EMOJI_DEFINITIONS.front());
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));

	const auto CheckColors = [&] {
		SCOPED_TRACE(g_Config.m_QmConsoleColorScheme);
		auto &vSurfaces = Graphics().m_vRoundedSubmissions;
		vSurfaces.clear();
		QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, m_Ui.TextRender(), vec2(0, 0), [](EQmChatEmoji, const CUIRect &) { return true; });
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
	g_Config.m_QmConsoleOpacity = 85;
	CheckColors();
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::CONFIG_CUSTOM_SCHEME;
	g_Config.m_QmConsoleBackgroundColor = 0x756532;
	g_Config.m_QmConsoleCommandColor = 0x10C090;
	g_Config.m_QmConsoleOpacity = 35;
	CheckColors();
}

TEST_F(QmChatEmojiHudRender, BrowserTileAcceptsClickWithoutColonAndPreservesSuffix)
{
	CQmChatEmojiHud Hud;
	Hud.ToggleBrowser("abcd", 2);
	Hud.SetLayout(20, 260, 220, 8, 4, 520);
	std::vector<CUIRect> vTiles;
	QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, m_Ui.TextRender(), vec2(-1, -1), [&](EQmChatEmoji, const CUIRect &Tile) {
		vTiles.push_back(Tile);
		return true;
	});
	ASSERT_EQ(vTiles.size(), QM_CHAT_EMOJI_COUNT);
	const vec2 Center = vTiles[1].Center();
	ASSERT_TRUE(Hud.Press(Center.x, Center.y, "abcd", 2));
	std::string Text;
	size_t Cursor;
	ASSERT_TRUE(Hud.Release(Center.x, Center.y, "abcd", 2, Text, Cursor));
	EXPECT_EQ(Text, "ab:bxcd");
	EXPECT_EQ(Cursor, 5u);
}
