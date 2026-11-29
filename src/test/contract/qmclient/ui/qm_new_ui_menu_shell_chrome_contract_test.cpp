// QmNewUi 菜单源码合同：菜单外壳框架域。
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

TEST(QmNewUiMenuShellChromeContract, CallvoteFiltersUseSharedBoundedSemantics)
{
	EXPECT_TRUE(QmTextMatchesIncludeExcludeFilter("Deep Freeze", "deep", ""));
	EXPECT_TRUE(QmTextMatchesIncludeExcludeFilter("Deep Freeze", "", "race"));
	EXPECT_FALSE(QmTextMatchesIncludeExcludeFilter("Deep Freeze", "race", ""));
	EXPECT_FALSE(QmTextMatchesIncludeExcludeFilter("Deep Freeze", "deep", "FREEZE"));
	EXPECT_FALSE(QmTextMatchesIncludeExcludeFilter(nullptr, "", ""));
}

TEST(QmNewUiMenuShellChromeContract, MenuDefersGaussianBlurPreparationOnFirstOpenFrame)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus.cpp");
	const std::string Render = FunctionBody(Source, "void CMenus::Render()");

	EXPECT_NE(Render.find("const int MenuOpenFrame = m_MenuOpenFrame++;"), std::string::npos);

	// 首帧必须把模糊缩放给 0（推迟到第二帧才准备），其余帧给 1。这里只钉住这条
	// 语义：具体条件后面还会加（例如 Bind 工作室用自己的背景，不再叠菜单模糊），
	// 逐字匹配整行会把每次合理扩展都判成回归。
	const std::size_t ScopePos = Render.find("CUiScopedGaussianBlur GaussianBlurScope(");
	ASSERT_NE(ScopePos, std::string::npos);
	const std::size_t LineEnd = Render.find(';', ScopePos);
	ASSERT_NE(LineEnd, std::string::npos);
	const std::string ScopeLine = Render.substr(ScopePos, LineEnd - ScopePos);
	EXPECT_NE(ScopeLine.find("MenuOpenFrame == 0"), std::string::npos) << ScopeLine;
	EXPECT_NE(ScopeLine.find("? 0.0f : 1.0f"), std::string::npos) << ScopeLine;

	EXPECT_NE(Render.find("if(CanPrewarmSettings && MenuOpenFrame > 0)"), std::string::npos);
}
