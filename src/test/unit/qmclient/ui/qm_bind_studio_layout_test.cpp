#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/bind_studio_layout.h>

#include <gtest/gtest.h>

namespace
{
	bool RectsOverlap(const CUIRect &A, const CUIRect &B)
	{
		if(A.w <= 0.0f || A.h <= 0.0f || B.w <= 0.0f || B.h <= 0.0f)
			return false;
		return A.x < B.x + B.w - 0.01f &&
		       A.x + A.w > B.x + 0.01f &&
		       A.y < B.y + B.h - 0.01f &&
		       A.y + A.h > B.y + 0.01f;
	}

	bool RectInsideScreen(const CUIRect &Inner, const CUIRect &Screen)
	{
		return Inner.w > 0.0f &&
		       Inner.h > 0.0f &&
		       Inner.x >= Screen.x - 0.01f &&
		       Inner.y >= Screen.y - 0.01f &&
		       Inner.x + Inner.w <= Screen.x + Screen.w + 0.01f &&
		       Inner.y + Inner.h <= Screen.y + Screen.h + 0.01f;
	}
} // namespace

TEST(QmBindStudioLayout, StudioTokensStayMoreCompactThanSettingsMetrics)
{
	const SSettingsContentMetrics SettingsMetrics = ResolveSettingsContentMetrics(1066.67f);
	const SSettingsContentMetrics StudioMetrics = qm_bind_studio::ResolveBindStudioMetrics(1066.67f);

	EXPECT_LT(StudioMetrics.m_BodySize, SettingsMetrics.m_BodySize);
	EXPECT_LT(StudioMetrics.m_SmallSize, SettingsMetrics.m_SmallSize);
	EXPECT_LT(StudioMetrics.m_HeadlineSize, SettingsMetrics.m_HeadlineSize);
	EXPECT_LT(StudioMetrics.m_LineHeight, SettingsMetrics.m_LineHeight);
	EXPECT_LT(ui_token::bind_studio::TOP_ISLAND_WIDTH_COMPACT, ui_token::bind_studio::TOP_ISLAND_WIDTH_EXPANDED);
	EXPECT_LT(ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_COMPACT, ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_EXPANDED);
	EXPECT_LT(ui_token::bind_studio::ISLAND_HEIGHT_COMPACT, ui_token::bind_studio::BOTTOM_ISLAND_HEIGHT_EXPANDED);
}

TEST(QmBindStudioLayout, FloatingIslandsStayWithinBoundsAndNeverOverlapAcrossExtremeResolutions)
{
	constexpr CUIRect aScreens[] = {
		{0.0f, 0.0f, 800.0f, 600.0f},
		{0.0f, 0.0f, 1066.67f, 600.0f},
		{0.0f, 0.0f, 1920.0f, 1080.0f},
		{0.0f, 0.0f, 2560.0f, 1440.0f},
		{0.0f, 0.0f, 3840.0f, 2160.0f},
	};
	constexpr float aProgress[] = {0.0f, 0.5f, 1.0f};

	for(const CUIRect &Screen : aScreens)
	{
		const float Scale = qm_bind_studio::ResolveBindStudioScale(Screen.w);
		for(const float TopP : aProgress)
		{
			for(const float BotP : aProgress)
			{
				for(const float DrawerP : aProgress)
				{
					const auto Layout = qm_bind_studio::ComputeBindStudioLayout(
						Screen, Scale, TopP, BotP, DrawerP, Screen.x + Screen.w * 0.5f, Screen.y + Screen.h * 0.5f, 1.0f);
					EXPECT_TRUE(RectInsideScreen(Layout.m_TopIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_TopSubIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_BottomIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_RightCollapsedTab, Screen));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_TopSubIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_BottomIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_BottomIsland));
					if(DrawerP >= 0.99f)
					{
						EXPECT_TRUE(RectInsideScreen(Layout.m_RightDrawer, Screen));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_RightDrawer));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_RightDrawer));
						EXPECT_FALSE(RectsOverlap(Layout.m_BottomIsland, Layout.m_RightDrawer));
					}
					else if(DrawerP <= 0.01f)
					{
						EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_RightCollapsedTab));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_RightCollapsedTab));
						EXPECT_FALSE(RectsOverlap(Layout.m_BottomIsland, Layout.m_RightCollapsedTab));
					}
				}
			}
		}
	}
}

TEST(QmBindStudioLayout, HoverRevealPinAndActiveInputControlDrawerAndIslandTargets)
{
	const CUIRect Screen{0.0f, 0.0f, 1066.67f, 600.0f};
	const float Scale = qm_bind_studio::ResolveBindStudioScale(Screen.w);
	const auto IdleLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 0.0f, 500.0f, 300.0f);
	EXPECT_FALSE(IdleLayout.m_PointerOccludes3D);

	qm_bind_studio::SChromeState Chrome;
	const auto IdleTargets = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 500.0f, 300.0f, false, false, false);
	EXPECT_FALSE(IdleTargets.m_TopExpanded);
	EXPECT_FALSE(IdleTargets.m_BottomExpanded);
	EXPECT_FALSE(IdleTargets.m_DrawerVisible);

	// 悬停顶部、底部与右侧唤醒带，分别展开对应模块
	const auto TopHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w * 0.5f, 12.0f, false, false, false);
	EXPECT_TRUE(TopHover.m_TopExpanded);
	EXPECT_FALSE(TopHover.m_BottomExpanded);
	EXPECT_FALSE(TopHover.m_DrawerVisible);

	const auto BottomHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w * 0.5f, Screen.h - 12.0f, false, false, false);
	EXPECT_FALSE(BottomHover.m_TopExpanded);
	EXPECT_TRUE(BottomHover.m_BottomExpanded);
	EXPECT_FALSE(BottomHover.m_DrawerVisible);

	const auto RightEdgeHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w - 8.0f, Screen.h * 0.5f, false, false, false);
	EXPECT_TRUE(RightEdgeHover.m_DrawerVisible);

	// 在键盘中央输入/弹窗/按键捕获期间离开抽屉，抽屉保持打开防止打断编辑
	const auto TypingGuard = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 200.0f, 300.0f, true, false, false);
	EXPECT_TRUE(TypingGuard.m_DrawerVisible);

	// 点击 3D 键帽后即使指针仍在画面正中，抽屉也保持打开
	Chrome.m_DrawerHeldByKeyClick = true;
	const auto KeyHeld = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 420.0f, 300.0f, false, false, false);
	EXPECT_TRUE(KeyHeld.m_DrawerVisible);

	// 抽屉完全展开时指针落在抽屉内会屏蔽底层 3D 视口交互
	const auto OpenLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 1.0f, Screen.w - 40.0f, Screen.h * 0.5f);
	EXPECT_TRUE(OpenLayout.m_PointerOccludes3D);

	// 副灵动岛弹出时指针悬停其上同样屏蔽 3D 视口交互
	const auto SubProbe = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 0.0f, 500.0f, 300.0f, 1.0f);
	const auto SubHover = qm_bind_studio::ComputeBindStudioLayout(
		Screen, Scale, 0.0f, 0.0f, 0.0f,
		SubProbe.m_TopSubIsland.x + SubProbe.m_TopSubIsland.w * 0.5f,
		SubProbe.m_TopSubIsland.y + SubProbe.m_TopSubIsland.h * 0.5f,
		1.0f);
	EXPECT_TRUE(SubHover.m_PointerOccludes3D);
}
