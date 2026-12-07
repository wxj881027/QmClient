// QmNewUi 菜单源码合同：render 浏览器、地图选择与索引钳制。运行时行为保留在 qm_new_ui_menu_branch_test.cpp.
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

TEST(QmNewUiMenuRenderBrowserContract, EditorSaveFileDialogKeepsFilenameInputInControl)
{
	const std::string Source = ReadTextFile("src/game/editor/file_browser.cpp");
	const std::string OnRender = FunctionBody(Source, "void CFileBrowser::Render()");

	EXPECT_NE(OnRender.find("m_ListBox.SetActive(!Ui()->IsPopupOpen() && (!m_SaveAction || !m_FilenameInput.IsActive()))"), std::string::npos);
	EXPECT_NE(OnRender.find("const bool ListChoseItem = m_ListBox.WasItemSelected() || m_ListBox.WasItemActivated();"), std::string::npos);
	EXPECT_NE(OnRender.find("const bool SyncFilenameInput = !m_SaveAction || (ListChoseItem && m_SelectedFileIndex >= 0);"), std::string::npos);
}

TEST(QmNewUiMenuRenderBrowserContract, ServerFilterQuickTogglesReuseFilterChips)
{
	const std::string Source = ReadTextFile("src/game/client/QmUi/ServerBrowserFilterForm.cpp");
	// 常用筛选 / 人数统计 / 地图进度与难度、模式共用同一套筛选胶囊，不再画圆形和对勾。
	EXPECT_NE(Source.find("DrawChipToggleGroup"), std::string::npos);
	EXPECT_NE(Source.find("ui_widget::FilterChip"), std::string::npos);
	EXPECT_EQ(Source.find("DoSettingsToggleButtonGroup"), std::string::npos);
	EXPECT_EQ(Source.find("m_ShowCheckmark"), std::string::npos);
	// 地址输入框语义是过滤列表，不是底部要连接的服务器地址；悬浮提示给出用法与示例。
	EXPECT_NE(Source.find("Localize(\"Server address filter\")"), std::string::npos);
	EXPECT_NE(Source.find("Filter by address; partial match supported"), std::string::npos);
	// DDmaX 子系列标题显示为「古典 · DDmaX」，左侧走族名翻译，右侧保留规范英文。
	EXPECT_NE(Source.find("Localize(\"DDmaX\")"), std::string::npos);
	EXPECT_NE(Source.find("\"%s · DDmaX\""), std::string::npos);
	EXPECT_EQ(Source.find("Localize(\"Classic\")"), std::string::npos);
	// 地址过滤输入框与胶囊按钮共用 server_filter 的控件高度 Token。
	EXPECT_NE(Source.find("ui_token::server_filter::CONTROL_HEIGHT"), std::string::npos);
	EXPECT_EQ(Source.find("Metrics.m_InputHeight = Metrics.m_LineHeight"), std::string::npos);
	// 截断标签走公共入口，超宽时自动登记完整文本提示。
	const std::string Forms = ReadTextFile("src/game/client/QmUi/UiForms.cpp");
	EXPECT_NE(Forms.find("CLabelResult TruncatedLabel"), std::string::npos);
	EXPECT_NE(Forms.find("TruncatedLabel(Ctx, pId, LabelRect"), std::string::npos);
	EXPECT_NE(Forms.find("Props.m_pTooltipId = pId"), std::string::npos);
}

TEST(QmNewUiMenuRenderBrowserContract, ServerInfoPlayerCardUsesFriendHeart)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string Scoreboard = FunctionBody(Source, "void CMenus::RenderServerbrowserInfoScoreboard(CUIRect View, const CServerInfo *pSelectedServer)");

	// 整行点击不再加好友；爱心是唯一入口，并复用收藏星标的弹入曲线。
	EXPECT_EQ(Scoreboard.find("WasItemSelected"), std::string::npos);
	EXPECT_NE(Scoreboard.find("PLAYER_CARD_HEART_SLOT_WIDTH"), std::string::npos);
	EXPECT_NE(Scoreboard.find("DoButton_FriendHeart"), std::string::npos);
	// 爱心只在父行悬浮时出现、不画按钮底色，实心/空心由好友关系决定。
	EXPECT_NE(Scoreboard.find("Ui()->MouseHovered(&RowRect)"), std::string::npos);
	EXPECT_EQ(Scoreboard.find("CQmFriendHeartFillScope"), std::string::npos);
	EXPECT_EQ(Scoreboard.find("DoButton_QmIcon"), std::string::npos);
	EXPECT_NE(Scoreboard.find("Localize(\"Remove friend\")"), std::string::npos);
	EXPECT_NE(Scoreboard.find("Localize(\"Add friend\")"), std::string::npos);
}

TEST(QmNewUiMenuRenderBrowserContract, FriendHeartSharesFavoriteStarMotion)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus.cpp");
	const std::string Heart = FunctionBody(Source, "int CMenus::DoButton_FriendHeart(const void *pButtonId, const bool ParentHovered, const bool Checked, const CUIRect *pDrawRect, const CUIRect *pHitRect, const float IconBoxSize)");

	// 与社区收藏星同一套显隐/缩放曲线：默认隐藏，仅父行悬浮或按钮按住时淡入。
	EXPECT_NE(Heart.find("ParentHovered || Ui()->HotItem() == pButtonId || Ui()->CheckActiveItem(pButtonId)"), std::string::npos);
	EXPECT_NE(Heart.find("ResolvePresence"), std::string::npos);
	EXPECT_NE(Heart.find("ResolveUiAnimValue"), std::string::npos);
	// 好友实心、非好友空心，不受全局好友图标实心偏好影响。
	EXPECT_NE(Heart.find("CQmFriendHeartFillScope FavoriteFillScope(Checked)"), std::string::npos);
	EXPECT_NE(Heart.find("DoLabel_QmIcon(pDrawRect, EQmIcon::HEART, FONT_ICON_HEART"), std::string::npos);
}

TEST(QmNewUiMenuRenderBrowserContract, ServerInfoCopyButtonUsesTrailingIcon)
{
	const std::string Source = ReadTextFile("src/game/client/components/menus_browser.cpp");
	const std::string Info = FunctionBody(Source, "void CMenus::RenderServerbrowserInfo(CUIRect View)");

	// 复制服务器信息按钮：加高到独立 Token，并把复制图标与文字作为一组绘制。
	EXPECT_NE(Info.find("INFO_COPY_BUTTON_HEIGHT"), std::string::npos);
	EXPECT_NE(Info.find("SButtonTrailingIcon"), std::string::npos);
	EXPECT_NE(Info.find("EQmIcon::COPY"), std::string::npos);
	EXPECT_NE(Info.find("FONT_ICON_COPY"), std::string::npos);
}
