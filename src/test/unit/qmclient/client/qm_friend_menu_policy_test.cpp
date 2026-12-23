#include <game/client/components/menus.h>
#include <game/client/components/qmclient/browser_status_layout.h>

#include <gtest/gtest.h>

TEST(QmNewUiMenuGameplaySocialContract, FriendCategoryHeaderActionExcludesManageButton)
{
	const CUIRect Header{10.0f, 20.0f, 180.0f, 24.0f};
	CUIRect HeaderAction;
	CUIRect ManageButton;

	CMenus::SplitFriendsCategoryHeaderRects(Header, &HeaderAction, &ManageButton);
	const float ButtonInset = ui_token::server_browser::FRIENDS_CATEGORY_BUTTON_INSET;

	EXPECT_FLOAT_EQ(HeaderAction.x, Header.x);
	EXPECT_FLOAT_EQ(HeaderAction.y, Header.y);
	EXPECT_FLOAT_EQ(HeaderAction.w, Header.w - Header.h);
	EXPECT_FLOAT_EQ(HeaderAction.h, Header.h);
	EXPECT_FLOAT_EQ(ManageButton.x, Header.x + Header.w - Header.h + ButtonInset);
	EXPECT_FLOAT_EQ(ManageButton.y, Header.y + ButtonInset);
	EXPECT_FLOAT_EQ(ManageButton.w, Header.h - ButtonInset * 2.0f);
	EXPECT_FLOAT_EQ(ManageButton.h, Header.h - ButtonInset * 2.0f);
	EXPECT_LE(HeaderAction.x + HeaderAction.w, ManageButton.x);
	// 表头高度由「卡片动作图标 + 上下内边距」派生，和好友卡置顶图标同档。
	EXPECT_FLOAT_EQ(ui_token::server_browser::FRIENDS_CATEGORY_HEIGHT,
		ui_token::server_browser::FRIENDS_ACTION_ICON_SIZE + 2.0f * ButtonInset);
}

TEST(QmNewUiMenuGameplaySocialContract, ServerBrowserEmptyStateActionUsesSharedButtonMetrics)
{
	using namespace ui_token::server_browser;
	const CUIRect View{100.0f, 80.0f, 600.0f, 400.0f};
	const auto EmptyState = QmServerBrowserEmptyStateLayout(View);
	const float ExpectedHeight = EMPTY_STATE_TITLE_HEIGHT + EMPTY_STATE_TITLE_BUTTON_GAP + EMPTY_STATE_BUTTON_HEIGHT;

	EXPECT_FLOAT_EQ(EmptyState.m_Title.h, EMPTY_STATE_TITLE_HEIGHT);
	EXPECT_FLOAT_EQ(EmptyState.m_Title.y, View.y + (View.h - ExpectedHeight) / 2.0f);
	EXPECT_FLOAT_EQ(EmptyState.m_Button.y, EmptyState.m_Title.y + EMPTY_STATE_TITLE_HEIGHT + EMPTY_STATE_TITLE_BUTTON_GAP);
	EXPECT_FLOAT_EQ(EmptyState.m_Button.w, EMPTY_STATE_BUTTON_WIDTH);
	EXPECT_FLOAT_EQ(EmptyState.m_Button.h, EMPTY_STATE_BUTTON_HEIGHT);
	EXPECT_FLOAT_EQ(EmptyState.m_Button.x, View.x + (View.w - EMPTY_STATE_BUTTON_WIDTH) / 2.0f);
}

TEST(QmNewUiMenuGameplaySocialContract, ServerBrowserEmptyStateButtonClampsToNarrowView)
{
	const CUIRect View{10.0f, 20.0f, 120.0f, 200.0f};
	const auto EmptyState = QmServerBrowserEmptyStateLayout(View);

	EXPECT_GE(EmptyState.m_Button.x, View.x);
	EXPECT_LE(EmptyState.m_Button.x + EmptyState.m_Button.w, View.x + View.w);
	EXPECT_FLOAT_EQ(EmptyState.m_Button.w, View.w);
}

TEST(QmNewUiMenuGameplaySocialContract, ServerBrowserEnterDoesNotStealTextInput)
{
	EXPECT_TRUE(CMenus::ServerBrowserShouldConnectOnEnter(false, false));
	EXPECT_FALSE(CMenus::ServerBrowserShouldConnectOnEnter(false, true));
	EXPECT_FALSE(CMenus::ServerBrowserShouldConnectOnEnter(true, false));
	EXPECT_FALSE(CMenus::ServerBrowserShouldConnectOnEnter(true, true));
}

TEST(QmFriendMenuPolicy, ClanPreviewAndQuickFollowKeepModeAndInputAnchored)
{
	using namespace ui_token::server_browser;
	const CUIRect Panel{8.0f, 16.0f, 180.0f, 300.0f};
	const auto Empty = QmFriendsSearchLayout(Panel, 0.0f);
	const auto Quick = QmFriendsSearchLayout(Panel, FRIENDS_SEARCH_QUICK_HEIGHT);
	const auto Preview = QmFriendsSearchLayout(Panel, FRIENDS_SEARCH_RESULT_CARD_HEIGHT);

	EXPECT_FLOAT_EQ(Preview.m_TotalHeight, Empty.m_TotalHeight + FRIENDS_SEARCH_RESULT_CARD_HEIGHT + FRIENDS_SEARCH_RESULT_GAP);
	EXPECT_FLOAT_EQ(Quick.m_TotalHeight, Empty.m_TotalHeight + FRIENDS_SEARCH_QUICK_HEIGHT + FRIENDS_SEARCH_RESULT_GAP);
	EXPECT_FLOAT_EQ(Preview.m_ModeTabs.h, FRIENDS_SEARCH_MODE_HEIGHT);
	EXPECT_FLOAT_EQ(Preview.m_ModeTabs.y + Preview.m_ModeTabs.h + FRIENDS_SEARCH_MODE_GAP, Preview.m_SearchBar.y);
	EXPECT_FLOAT_EQ(Preview.m_Results.y + Preview.m_Results.h + FRIENDS_SEARCH_RESULT_GAP, Preview.m_ModeTabs.y);
	EXPECT_FLOAT_EQ(Preview.m_ModeTabs.y, Empty.m_ModeTabs.y);
	EXPECT_FLOAT_EQ(Preview.m_SearchBar.y, Quick.m_SearchBar.y);
	EXPECT_FLOAT_EQ(Preview.m_SearchBar.y, Empty.m_SearchBar.y);
	EXPECT_FLOAT_EQ(Preview.m_SearchBar.y + Preview.m_SearchBar.h + FRIENDS_SEARCH_BOTTOM_INSET, Panel.y + Panel.h);
}

TEST(QmFriendMenuPolicy, ShortAndNarrowPanelPreservesInputBeforeThePreview)
{
	using namespace ui_token::server_browser;
	const CUIRect Panel{20.0f, 30.0f, 8.0f, FRIENDS_ADD_ROW_HEIGHT + FRIENDS_SEARCH_BOTTOM_INSET + 4.0f};
	const auto Layout = QmFriendsSearchLayout(Panel, FRIENDS_SEARCH_RESULT_CARD_HEIGHT);
	EXPECT_FLOAT_EQ(Layout.m_SearchBar.h, FRIENDS_ADD_ROW_HEIGHT);
	EXPECT_FLOAT_EQ(Layout.m_Results.h, 0.0f);
	EXPECT_GE(Layout.m_ModeTabs.y, Panel.y);
	EXPECT_GE(Layout.m_SearchBar.w, 0.0f);
	EXPECT_LE(Layout.m_SearchBar.x + Layout.m_SearchBar.w, Panel.x + Panel.w);
}

TEST(QmNewUiMenuGameplaySocialContract, CommunityFilterHeightFollowsExpandProgress)
{
	const float Collapsed = CMenus::ServerBrowserCommunitiesFilterHeight(0.0f);
	const float Half = CMenus::ServerBrowserCommunitiesFilterHeight(0.5f);
	const float Expanded = CMenus::ServerBrowserCommunitiesFilterHeight(1.0f);

	EXPECT_GT(Half, Collapsed);
	EXPECT_GT(Expanded, Half);
	EXPECT_FLOAT_EQ(Half, (Collapsed + Expanded) * 0.5f);
	EXPECT_FLOAT_EQ(CMenus::ServerBrowserCommunitiesFilterHeight(-1.0f), Collapsed);
	EXPECT_FLOAT_EQ(CMenus::ServerBrowserCommunitiesFilterHeight(2.0f), Expanded);
}

TEST(QmNewUiMenuGameplaySocialContract, SecondaryPanelRectClampsNearScreenEdges)
{
	const CUIRect Screen{0.0f, 0.0f, 800.0f, 600.0f};
	const CUIRect Panel = CMenus::SecondaryPanelRect(780.0f, 590.0f, 300.0f, 140.0f, Screen);

	EXPECT_FLOAT_EQ(Panel.w, 300.0f);
	EXPECT_FLOAT_EQ(Panel.h, 140.0f);
	EXPECT_LE(Panel.x + Panel.w, 792.0f);
	EXPECT_LE(Panel.y + Panel.h, 592.0f);
	EXPECT_GE(Panel.x, 8.0f);
	EXPECT_GE(Panel.y, 8.0f);
}

TEST(QmNewUiMenuGameplaySocialContract, ShortServerNamesCoverKnownFamilies)
{
	CServerInfo Info{};
	char aBuf[sizeof(Info.m_aName)];

	str_copy(Info.m_aName, "KoG | China #12 - HappyHook [kog.tw]");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "China - HappyHook");

	// DDNet Sandbox 的 KoG 难度是服务器名后缀，短名只保留品牌，难度交给难度列。
	str_copy(Info.m_aName, "DDNetSandbox KoG 困难");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "DDNetSandbox KoG");

	str_copy(Info.m_aName, "Axiom 北京 普通 - CHN1O 钩累死");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "普通 - CHN1O 北京");

	str_copy(Info.m_aName, "DDNet CHN7 西安 - Moderate 中阶");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "中阶图 - CHN7 西安");

	str_copy(Info.m_aName, "DDNet CHN2 上海 - Brutal 高阶");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "高阶图 - CHN2 上海");

	// Axiom 尾部用地区而不是玩法模式(钩累死/AXRace)；名字里没有地区时只留区段标记。
	str_copy(Info.m_aName, "Axiom Novice - CHN12 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "简单 - CHN12");

	str_copy(Info.m_aName, "Axiom Insane - CHN7 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "疯狂 - CHN7");

	str_copy(Info.m_aName, "Axiom ⌬ 上海 ✦ 单人 - CHN1 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "单人 - CHN1 上海");

	str_copy(Info.m_aName, "Axiom Axiom ◇ 广州 ✦ 困难 - CHN9 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "困难 - CHN9 广州");

	str_copy(Info.m_aName, "Axiom Axiom ◇ 北京 ✦ 困难 - CHN10 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "困难 - CHN10 北京");

	str_copy(Info.m_aName, "Axiom ◇ 广州 ✦ DDmaX - CHN7 AXRace");
	str_copy(Info.m_aGameType, "AXRace");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典 - CHN7 广州");

	str_copy(Info.m_aName, "Axiom ◇ 广州 ✦ DDmaX.Pro 古典 - CHN7 AXRace");
	str_copy(Info.m_aGameType, "AXRace");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典 Pro - CHN7 广州");

	str_copy(Info.m_aName, "Axiom ◇ 广州 ✦ 困难 - CHN7 AXRace");
	str_copy(Info.m_aGameType, "AXRace");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "困难 - CHN7 广州");

	str_copy(Info.m_aName, "Axiom ◇ 广州 ✦ 活动 - CHN9 AXRace");
	str_copy(Info.m_aGameType, "AXRace");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "活动 - CHN9 广州");

	// 官方简中 Event 译作「活动」，英文写法也要认出来。
	str_copy(Info.m_aName, "DDNet CHN2 上海 - Event 活动");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "活动图 - CHN2 上海");

	str_copy(Info.m_aName, "Axiom ◇ 广州 ✦ 极限 - CHN9 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "极限 - CHN9 广州");

	str_copy(Info.m_aName, "Axiom ◇ 上海 ✦ 训练 - CHN2 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "训练 - CHN2 上海");

	str_copy(Info.m_aName, "Axiom ◇ 成都 ✦ 娱乐 - CHN12 钩累死");
	str_copy(Info.m_aGameType, "Gores");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "娱乐 - CHN12 成都");

	str_copy(Info.m_aName, "DDNet Moderate - CHN7 西安");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "中阶图 - CHN7 西安");

	str_copy(Info.m_aName, "DDNet CHN2 上海 - DDmaX.Easy 古典");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典图 Easy - CHN2 上海");

	str_copy(Info.m_aName, "DDNet CHN7 西安 - DDmaX.Next");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典图 Next - CHN7 西安");

	str_copy(Info.m_aName, "DDNet CHN3 宁波 - DDmaX.Pro 古典");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典图 Pro - CHN3 宁波");

	str_copy(Info.m_aName, "DDNet CHN4 成都 - DDmaX.Nut 古典");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典图 Nut - CHN4 成都");

	// 只带中文写作的古典服同样不应落到「传统图」。
	str_copy(Info.m_aName, "DDNet CHN2 上海 - 古典 next");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "古典图 Next - CHN2 上海");

	str_copy(Info.m_aName, "DDNet CHN6 上海 - Oldschool 传统");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "传统图 - CHN6 上海");

	str_copy(Info.m_aName, "DDNet CHN6 上海 - Solo 单人");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "单人图 - CHN6 上海");

	str_copy(Info.m_aName, "DDNet CHN5 上海 - Dummy 分身");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "分身图 - CHN5 上海");

	str_copy(Info.m_aName, "DDNet Taiwan - Moderate");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "中阶图 - Taiwan");

	str_copy(Info.m_aName, "DDNet Taiwan - Brutal");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "高阶图 - Taiwan");

	str_copy(Info.m_aName, "Brutal - CHN5 上海");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "高阶图 - CHN5 上海");

	str_copy(Info.m_aName, "Plain Server Name");
	str_copy(Info.m_aGameType, "DDraceNetwork");
	EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), "Plain Server Name");
}

TEST(QmNewUiMenuGameplaySocialContract, DdnetSandboxKogDifficultyStaysOutOfShortName)
{
	CServerInfo Info{};
	char aBuf[sizeof(Info.m_aName)];
	struct SCase
	{
		const char *m_pName;
		const char *m_pDisplayName;
		const char *m_pDifficulty;
	};
	const SCase aCases[] = {
		{"DDNetSandbox KoG 简单", "DDNetSandbox KoG", "简单"},
		{"DDNetSandbox KoG 普通", "DDNetSandbox KoG", "普通"},
		{"DDNetSandbox KoG 困难", "DDNetSandbox KoG", "困难"},
		{"DDNetSandbox KoG 疯狂", "DDNetSandbox KoG", "疯狂"},
		{"DDNetSandbox KoG 极限", "DDNetSandbox KoG", "极限"},
		{"DDNet Sandbox KoG 简", "DDNet Sandbox KoG", "简单"},
		{"DDNet Sandbox KoG 普", "DDNet Sandbox KoG", "普通"},
		{"DDNet Sandbox KoG 困", "DDNet Sandbox KoG", "困难"},
		{"DDNet Sandbox KoG 疯", "DDNet Sandbox KoG", "疯狂"},
		{"DDNet Sandbox KoG 极", "DDNet Sandbox KoG", "极限"},
	};

	for(const SCase &Case : aCases)
	{
		str_copy(Info.m_aName, Case.m_pName);
		str_copy(Info.m_aGameType, "Gores");
		EXPECT_STREQ(CMenus::GetServerbrowserDisplayName(&Info, aBuf, sizeof(aBuf)), Case.m_pDisplayName);
		EXPECT_STREQ(CMenus::GetDdnetSandboxKogDifficultyLabel(&Info), Case.m_pDifficulty);
	}
	EXPECT_EQ(CMenus::GetDdnetSandboxKogDifficultyLabel(nullptr), nullptr);
}
