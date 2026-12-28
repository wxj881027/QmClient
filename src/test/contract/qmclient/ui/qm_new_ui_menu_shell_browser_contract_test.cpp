// QmNewUi 菜单源码合同：服务器/录像浏览器与开始菜单域。
// 运行时行为保留在 qm_new_ui_menu_branch_test.cpp。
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

namespace
{

	[[maybe_unused]] size_t MatchingBrace(const std::string &Source, size_t BodyStart)
	{
		int Depth = 0;
		for(size_t Index = BodyStart; Index < Source.size(); ++Index)
		{
			if(Source[Index] == '{')
				++Depth;
			else if(Source[Index] == '}')
			{
				--Depth;
				if(Depth == 0)
					return Index;
			}
		}
		return std::string::npos;
	}

} // namespace

TEST(QmNewUiMenuShellBrowserContract, MapHistoryUsesFullHeightTabbedResponsiveCardGrid)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string RenderFavoriteMaps = FunctionBody(Source, "void CMenus::RenderServerbrowserFavoriteMaps(");

	EXPECT_EQ(RenderFavoriteMaps.find("SplitHistoryPanel"), std::string::npos);
	EXPECT_EQ(RenderFavoriteMaps.find("SplitHistoryColumns"), std::string::npos);
	// 页签条已抽成与统计页共用的 DoMapWorkspaceTabs，槽位按钮表挂在它下面。
	EXPECT_NE(RenderFavoriteMaps.find("DoMapWorkspaceTabs("), std::string::npos);
	EXPECT_NE(Source.find("s_aFavoriteMapsWorkspaceTabButtons"), std::string::npos);
	EXPECT_NE(RenderFavoriteMaps.find("QmMapHistoryUi::GridColumns(HistoryPanel.w - QmMapHistoryUi::LIST_SCROLLBAR_WIDTH, CardRowHeight)"), std::string::npos);
	EXPECT_NE(RenderFavoriteMaps.find("QmMapHistoryUi::StackControls(HistoryPanel.w, Layout.m_ControlHeight)"), std::string::npos);
	EXPECT_NE(RenderFavoriteMaps.find("s_MapHistoryListBox.SetScrollbarAlwaysReserved(true);"), std::string::npos);
	EXPECT_NE(RenderFavoriteMaps.find("s_MapHistoryListBox.DoStart(CardRowHeight"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, StartMenuKeepsExplicitUseV2AndLegacyButtonPaths)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_start.cpp");
	const std::string RenderStartMenuImpl = FunctionBody(Source, "void CMenusStart::RenderStartMenuImpl(");
	const std::string UseV2Block = BlockBodyAfter(RenderStartMenuImpl, "if(UseV2Layout)");

	EXPECT_NE(Source.find("void CMenusStart::RenderStartMenu(CUIRect MainView)"), std::string::npos);
	EXPECT_NE(Source.find("RenderStartMenuImpl(MainView, false);"), std::string::npos);
	EXPECT_NE(Source.find("void CMenusStart::RenderStartMenuV2(CUIRect MainView)"), std::string::npos);
	EXPECT_NE(Source.find("RenderStartMenuImpl(MainView, true);"), std::string::npos);
	EXPECT_NE(RenderStartMenuImpl.find("if(UseV2Layout)"), std::string::npos);
	EXPECT_NE(UseV2Block.find("ui_widget::PrimaryButton"), std::string::npos);
	EXPECT_NE(UseV2Block.find("ui_widget::SecondaryButton"), std::string::npos);
	EXPECT_EQ(UseV2Block.find("DoButton_Menu("), std::string::npos);
	EXPECT_NE(RenderStartMenuImpl.find("static float s_aMenuButtonScale[MenuButtonCount] = {};"), std::string::npos);
	EXPECT_NE(RenderStartMenuImpl.find("const auto ScaleButtonRect = [](const CUIRect &Base, float Scale) {"), std::string::npos);
	EXPECT_NE(RenderStartMenuImpl.find("GameClient()->m_Menus.DoButton_Menu(&s_QuitButton"), std::string::npos);
	EXPECT_NE(RenderStartMenuImpl.find("GameClient()->m_Menus.DoButton_Menu(&s_PlayButton"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, StartMenuEntryKeepsLegacyStartPageWithQmNewUi)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus.cpp");
	EXPECT_NE(Source.find("else if(m_ShowStart)"), std::string::npos);
	const std::string Render = FunctionBody(Source, "void CMenus::Render()");
	const size_t StartMenuPos = Render.find("else if(m_ShowStart)");
	ASSERT_NE(StartMenuPos, std::string::npos);
	const size_t StartMenuBodyStart = Render.find("{", StartMenuPos);
	ASSERT_NE(StartMenuBodyStart, std::string::npos);
	const size_t StartMenuBodyEnd = MatchingBrace(Render, StartMenuBodyStart);
	ASSERT_NE(StartMenuBodyEnd, std::string::npos);
	const std::string StartMenuBlock = Render.substr(StartMenuBodyStart, StartMenuBodyEnd - StartMenuBodyStart);
	EXPECT_NE(StartMenuBlock.find("m_MenusStart.RenderStartMenu(Screen);"), std::string::npos);
	EXPECT_EQ(StartMenuBlock.find("m_MenusStart.RenderStartMenuV2(Screen);"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, BrowserSkipsCommunityCacheWorkOnFirstOpenFrame)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string Render = FunctionBody(Source, "void CMenus::RenderServerbrowser(CUIRect MainView, bool DrawBackground)");

	EXPECT_NE(Render.find("if(m_MenuOpenFrame > 0)"), std::string::npos);
	EXPECT_NE(Render.find("UpdateCommunityCache(false);"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, ServerFilterChipLabelsAreLocalizedAtDrawTime)
{
	const std::string Source = ReadTextFile("src/game/client/QmUi/ServerBrowserFilterForm.cpp");
	const std::string Body = FunctionBody(Source, "void CMenus::RenderServerbrowserFilterForm(");

	// 标签在绘制时经 Localize 处理，不再把本地化字符串长期缓存在源表里。
	EXPECT_NE(Body.find("Localize(\"Has people playing\")"), std::string::npos);
	EXPECT_NE(Body.find("ui_widget::FilterChip(ChipContext,"), std::string::npos);
	EXPECT_NE(Body.find("ui_widget::TriStateFilterChip(ChipContext,"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, CommunityIconsKeepUpdatingAfterFirstMenuFrame)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus.cpp");
	const std::string Render = FunctionBody(Source, "void CMenus::Render()");

	EXPECT_NE(Render.find("m_CommunityIcons.Update();"), std::string::npos);
	EXPECT_NE(Render.find("图标下载/加载 job 需要在菜单保持激活期间每帧推进"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, DirectBrowserRefreshConsumesDeferredRequest)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus.cpp");
	const std::string Refresh = FunctionBody(Source, "void CMenus::RefreshBrowserTab(bool Force)");

	EXPECT_NE(Refresh.find("m_BrowserRefreshPending = false;"), std::string::npos);
	EXPECT_NE(Refresh.find("m_BrowserRefreshPendingForce = false;"), std::string::npos);
}

TEST(QmNewUiMenuShellBrowserContract, ReplayedSnapshotTickDoesNotReplayEvents)
{
	const std::string Header = ReadTextFile("src/game/client/gameclient.h");
	const std::string Source = ReadTextFile("src/game/client/gameclient.cpp");
	const std::string ProcessEvents = FunctionBody(Source, "void CGameClient::ProcessEvents()");

	EXPECT_NE(Header.find("m_aLastProcessedEventTick[NUM_DUMMIES] = {-1, -1};"), std::string::npos);
	EXPECT_NE(ProcessEvents.find("if(m_aLastProcessedEventTick[EventDummy] == EventTick)"), std::string::npos);
	EXPECT_NE(ProcessEvents.find("m_aLastProcessedEventTick[EventDummy] = EventTick;"), std::string::npos);
}
