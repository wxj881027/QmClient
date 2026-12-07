// QmNewUi 菜单源码合同：gameplay 好友、服务器名与重命名。运行时行为保留在 qm_new_ui_menu_branch_test.cpp。
#include <engine/client/backend/vulkan/backend_vulkan.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/plausible_sizes.h>
#include <engine/client/rounded_rect_geometry.h>
#include <engine/storage.h>

#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/camera.h>
#include <game/client/components/controls.h>
#include <game/client/components/menus.h>
#include <game/client/components/nameplate_text_effects.h>
#include <game/client/components/nameplates.h>
#include <game/client/components/qmclient/axiom_auto_login.h>
#include <game/client/components/tclient/statusbar.h>
#include <game/client/components/tooltips.h>
#include <game/client/prediction/gameworld.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <gtest/gtest.h>
#include <test/support/qmclient_source_contract_test.h>
#include <test/test.h>

#include <algorithm>
#include <cmath>
#include <regex>
#include <sstream>
#include <string>

TEST(QmNewUiMenuGameplaySocialContract, ProtectedFriendCategoriesCannotBeRenamedOrDeleted)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const size_t ProtectedFn = Source.find("static bool IsProtectedFriendsCategory");
	ASSERT_NE(ProtectedFn, std::string::npos);
	const size_t ProtectedFnEnd = Source.find("static const char *LocalizeFriendsCategory", ProtectedFn);
	ASSERT_NE(ProtectedFnEnd, std::string::npos);
	const std::string ProtectedBody = Source.substr(ProtectedFn, ProtectedFnEnd - ProtectedFn);

	EXPECT_NE(ProtectedBody.find("QmFriendsCategoryIsPreset(pCategory)"), std::string::npos);
	const std::string DragSource = ReadTextFile("src/game/client/components/qmclient/friends_category_drag.h");
	EXPECT_NE(DragSource.find("IFriends::DEFAULT_CATEGORY"), std::string::npos);
	EXPECT_NE(DragSource.find("IFriends::CLAN_MEMBERS_CATEGORY"), std::string::npos);
	EXPECT_NE(DragSource.find("IFriends::OFFLINE_CATEGORY"), std::string::npos);

	const size_t Popup = Source.find("CUi::EPopupMenuFunctionResult CMenus::PopupFriendsCategory");
	ASSERT_NE(Popup, std::string::npos);
	const std::string PopupBody = Source.substr(Popup);
	EXPECT_NE(PopupBody.find("const bool IsProtectedCategory = IsProtectedFriendsCategory(pCategory);"), std::string::npos);
	EXPECT_NE(PopupBody.find("Localize(\"Rename\"), &Button, FontSize, TEXTALIGN_MC, 0.0f, false, !IsProtectedCategory"), std::string::npos);
	EXPECT_NE(PopupBody.find("Localize(\"Delete category\"), &Button, FontSize, TEXTALIGN_MC, 0.0f, false, !IsProtectedCategory"), std::string::npos);
}

TEST(QmNewUiMenuGameplaySocialContract, CommunitiesFilterCollapsesFromTitleButton)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string RenderCommunities = FunctionBody(Source, "void CMenus::RenderServerbrowserCommunitiesFilter(");
	const std::string RenderBrowser = FunctionBody(Source, "void CMenus::RenderServerbrowser(CUIRect MainView, bool DrawBackground)");

	EXPECT_NE(RenderCommunities.find("RenderSettingsCardCollapseButton(CollapseCtx"), std::string::npos);
	EXPECT_NE(RenderCommunities.find("m_CommunitiesFilterCollapsed = !m_CommunitiesFilterCollapsed;"), std::string::npos);
	EXPECT_NE(RenderCommunities.find("if(!BodyVisible)\n\t\treturn;"), std::string::npos);
	EXPECT_NE(RenderCommunities.find("Ui()->ClipEnable(&VisibleBody);"), std::string::npos);
	EXPECT_NE(RenderBrowser.find("ServerBrowserCommunitiesFilterHeight(CommunitiesExpandT)"), std::string::npos);
	EXPECT_NE(RenderBrowser.find("LocalEasedProgressShouldRetarget(!Ui()->RenderOnly(), s_CommunitiesFilterExpand.m_To, CommunitiesExpandTarget)"), std::string::npos);
}

TEST(QmNewUiMenuGameplaySocialContract, FriendAddPanelUsesOfficialDdnetPlayerSearch)
{
	const std::string Header = ReadTextFile("src/game/client/components/menus.h");
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");

	EXPECT_EQ(Header.find("m_FriendsAddCategoryCreateButton"), std::string::npos);
	EXPECT_EQ(Header.find("m_FriendsAddCategoryDropDownState"), std::string::npos);
	EXPECT_NE(Header.find("m_FriendAddCategoryIndex"), std::string::npos);
	EXPECT_EQ(Source.find("SearchPlayerIdentity"), std::string::npos);
	EXPECT_EQ(Source.find("PlayerIdentitySearch"), std::string::npos);
	EXPECT_EQ(Source.find("EnsureClanSummary"), std::string::npos);
	EXPECT_EQ(Source.find("ClanSummary()"), std::string::npos);
	EXPECT_NE(Source.find("m_QmDdnetPlayerSearch.Search"), std::string::npos);
	EXPECT_NE(Source.find("EQmIcon::SEARCH"), std::string::npos);
	EXPECT_NE(Source.find("ui_tag::DrawInRect"), std::string::npos);
	EXPECT_NE(Source.find("\"%lldpts\""), std::string::npos);
	EXPECT_NE(Source.find("CFriendsCategoryPopupContext::MODE_ADD"), std::string::npos);
	EXPECT_NE(Source.find("Ui()->DoPopupMenu(&m_FriendsCategoryPopupContext"), std::string::npos);
}

TEST(QmNewUiMenuGameplaySocialContract, OfflineCardsPrefixBothLastSeenRows)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string Friends = FunctionBody(Source, "void CMenus::RenderServerbrowserFriends(");

	EXPECT_NE(Source.find("static void FormatOfflineLastSeenLabel"), std::string::npos);
	EXPECT_EQ(CountSubstring(Source, "Localize(\"Last seen (DDStats): %s\")"), 1u);
	EXPECT_EQ(CountSubstring(Friends, "FormatOfflineLastSeenLabel("), 2u);
}

TEST(QmNewUiMenuGameplaySocialContract, FriendCategoryPopupHasRoomForInputAndActions)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");

	EXPECT_GT(CMenus::FriendsCategoryActionsPopupHeight(), 60.0f);
	EXPECT_NE(Source.find("CMenus::FriendsCategoryActionsPopupHeight()"), std::string::npos);
	EXPECT_EQ(Source.find("CMenus::FriendsCategoryEditPopupHeight()"), std::string::npos);
	EXPECT_NE(Source.find("CMenus::SecondaryPanelRect("), std::string::npos);
	EXPECT_EQ(Source.find("250.0f, 62.0f"), std::string::npos);
	EXPECT_EQ(Source.find("250.0f, 110.0f"), std::string::npos);
	EXPECT_EQ(Source.find("280.0f, CMenus::FriendsCategoryActionsPopupHeight()"), std::string::npos);
}

TEST(QmNewUiMenuGameplaySocialContract, ShortServerNamesKeepDisplayNameHighlightPath)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");

	EXPECT_NE(Source.find("g_Config.m_QmShortServerNames || (pItem->m_QuickSearchHit & IServerBrowser::QUICK_SERVERNAME)"), std::string::npos);
	EXPECT_NE(Source.find("PrintHighlighted(pDisplayServerName"), std::string::npos);
	EXPECT_EQ(Source.find("!g_Config.m_QmShortServerNames && g_Config.m_BrFilterString"), std::string::npos);
}

TEST(QmNewUiMenuGameplaySocialContract, AxiomMigrationRemovesTClientLoginApi)
{
	// 迁移终态约束：运行时行为无法证明旧模块的公开 API 已被删除。
	const std::string TClientHeader = ReadTextFile("src/game/client/components/tclient/tclient.h");
	const std::string TClientSource = ReadTextFile("src/game/client/components/tclient/tclient.cpp");
	EXPECT_EQ(TClientHeader.find("IsAxiomCommunity() const"), std::string::npos);
	EXPECT_EQ(TClientHeader.find("ResetAxiomAutoLoginState"), std::string::npos);
	EXPECT_EQ(TClientHeader.find("UpdateAxiomAutoLogin"), std::string::npos);
	EXPECT_EQ(TClientHeader.find("HandleAxiomAutoLoginMessage"), std::string::npos);
	EXPECT_EQ(TClientSource.find("TrySendAxiomLogin"), std::string::npos);
	EXPECT_EQ(TClientSource.find("HandleAxiomAutoLoginMessage"), std::string::npos);
}
