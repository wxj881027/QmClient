/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "menus_start.h"

#include <base/str.h>

#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/QmUi/QmLayout.h>
#include <game/client/QmUi/QmLegacy.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/update_request.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>
#include <game/version.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#if defined(CONF_PLATFORM_ANDROID)
#include <android/android_main.h>
#endif

using namespace FontIcons;

namespace
{
	std::chrono::nanoseconds StartMenuPerfNow(bool TrackPerf)
	{
		return TrackPerf ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	}

	double StartMenuPerfElapsedMs(std::chrono::nanoseconds StartTime)
	{
		return std::chrono::duration<double, std::milli>(time_get_nanoseconds() - StartTime).count();
	}

	void LogStartMenuPerfStage(const IClient *pClient, const char *pStage, std::chrono::nanoseconds StartTime, bool TrackPerf, bool UseV2Layout, const char *pExtra = nullptr)
	{
		if(!TrackPerf)
			return;

		char aExtra[192];
		if(pExtra != nullptr && pExtra[0] != '\0')
			str_format(aExtra, sizeof(aExtra), "operation=start_menu page=start layout=%s %s", UseV2Layout ? "v2" : "legacy", pExtra);
		else
			str_format(aExtra, sizeof(aExtra), "operation=start_menu page=start layout=%s", UseV2Layout ? "v2" : "legacy");
		QmPerfLogStage("perf/menu", pStage, StartMenuPerfElapsedMs(StartTime), false, pClient, "start", nullptr, aExtra);
	}

	void ComputeExternalButtons(const CUIRect &MainView, bool UseV2Layout, CUIRect &DiscordButton, CUIRect &LearnButton, CUIRect &TutorialButton, CUIRect &WebsiteButton, CUIRect &StatisticsButton, CUIRect &NewsButton)
	{
		CUIRect ExtMenu;
		MainView.VSplitLeft(30.0f, nullptr, &ExtMenu);
		ExtMenu.VSplitLeft(100.0f, &ExtMenu, nullptr);

		if(!UseV2Layout)
		{
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &DiscordButton);
			ExtMenu.HSplitBottom(5.0f, &ExtMenu, nullptr);
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &LearnButton);
			ExtMenu.HSplitBottom(5.0f, &ExtMenu, nullptr);
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &TutorialButton);
			ExtMenu.HSplitBottom(5.0f, &ExtMenu, nullptr);
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &WebsiteButton);
			ExtMenu.HSplitBottom(5.0f, &ExtMenu, nullptr);
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &NewsButton);
			ExtMenu.HSplitBottom(5.0f, &ExtMenu, nullptr);
			ExtMenu.HSplitBottom(20.0f, &ExtMenu, &StatisticsButton);
			return;
		}

		CUiV2LayoutEngine LayoutEngine;
		SUiStyle ContainerStyle;
		ContainerStyle.m_Axis = EUiAxis::COLUMN;
		ContainerStyle.m_Gap = 5.0f;
		ContainerStyle.m_AlignItems = EUiAlign::STRETCH;
		ContainerStyle.m_JustifyContent = EUiAlign::END;

		static std::vector<SUiLayoutChild> s_vExternalButtonChildren(6);
		for(SUiLayoutChild &Child : s_vExternalButtonChildren)
		{
			Child.m_Style.m_Height = SUiLength::Px(20.0f);
		}

		LayoutEngine.ComputeChildren(ContainerStyle, CUiV2LegacyAdapter::FromCUIRect(ExtMenu), s_vExternalButtonChildren);
		StatisticsButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[0].m_Box);
		NewsButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[1].m_Box);
		WebsiteButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[2].m_Box);
		TutorialButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[3].m_Box);
		LearnButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[4].m_Box);
		DiscordButton = CUiV2LegacyAdapter::ToCUIRect(s_vExternalButtonChildren[5].m_Box);
	}

	// HideEditor：手机端不显示地图编辑器入口（触屏上没有编辑地图的场景），
	// 隐藏后其余按钮整体下移补位，不留空槽。
	void ComputeMainButtons(const CUIRect &MenuArea, bool UseV2Layout, bool HideEditor, CUIRect aMenuButtons[6], CUIRect &NewFeaturesButton)
	{
		if(!UseV2Layout)
		{
			CUIRect Cursor = MenuArea;
			Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[0]);
			Cursor.HSplitBottom(5.0f, &Cursor, nullptr);
			Cursor.HSplitBottom(40.0f, &Cursor, &NewFeaturesButton);
			Cursor.HSplitBottom(55.0f, &Cursor, nullptr);
			Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[1]);
			Cursor.HSplitBottom(5.0f, &Cursor, nullptr);
			Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[2]);
			Cursor.HSplitBottom(5.0f, &Cursor, nullptr);
			if(HideEditor)
				aMenuButtons[3] = {};
			else
				Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[3]);
			Cursor.HSplitBottom(5.0f, &Cursor, nullptr);
			Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[4]);
			Cursor.HSplitBottom(5.0f, &Cursor, nullptr);
			Cursor.HSplitBottom(40.0f, &Cursor, &aMenuButtons[5]);
			return;
		}

		CUIRect TopArea = MenuArea;
		TopArea.HSplitBottom(40.0f, &TopArea, &aMenuButtons[0]);
		TopArea.HSplitBottom(5.0f, &TopArea, nullptr);
		TopArea.HSplitBottom(40.0f, &TopArea, &NewFeaturesButton);
		TopArea.HSplitBottom(55.0f, &TopArea, nullptr);

		CUiV2LayoutEngine LayoutEngine;
		SUiStyle ContainerStyle;
		ContainerStyle.m_Axis = EUiAxis::COLUMN;
		ContainerStyle.m_Gap = 5.0f;
		ContainerStyle.m_AlignItems = EUiAlign::STRETCH;
		ContainerStyle.m_JustifyContent = EUiAlign::END;

		static std::vector<SUiLayoutChild> s_vMainButtonChildren(HideEditor ? 4 : 5);
		for(SUiLayoutChild &Child : s_vMainButtonChildren)
		{
			Child.m_Style.m_Height = SUiLength::Px(40.0f);
		}

		LayoutEngine.ComputeChildren(ContainerStyle, CUiV2LegacyAdapter::FromCUIRect(TopArea), s_vMainButtonChildren);
		aMenuButtons[5] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[0].m_Box);
		aMenuButtons[4] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[1].m_Box);
		if(HideEditor)
		{
			aMenuButtons[3] = {};
			aMenuButtons[2] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[2].m_Box);
			aMenuButtons[1] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[3].m_Box);
		}
		else
		{
			aMenuButtons[3] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[2].m_Box);
			aMenuButtons[2] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[3].m_Box);
			aMenuButtons[1] = CUiV2LegacyAdapter::ToCUIRect(s_vMainButtonChildren[4].m_Box);
		}
	}

}

void CMenusStart::RenderStartMenu(CUIRect MainView)
{
	RenderStartMenuImpl(MainView, false);
}

void CMenusStart::RenderStartMenuV2(CUIRect MainView)
{
	RenderStartMenuImpl(MainView, true);
}

void CMenusStart::RenderStartMenuImpl(CUIRect MainView, bool UseV2Layout)
{
	CUiScopedGaussianBlurSuppression GaussianBlurSuppression(Ui());
	const bool TrackPerf = QmPerfEnabled();
	const std::chrono::nanoseconds TotalStart = StartMenuPerfNow(TrackPerf);
	GameClient()->m_MenuBackground.ChangePosition(CMenuBackground::POS_START);

	// 开始菜单这几个按钮都是宽横条，端头给半圆。
	const float Rounding = ui_token::radius::PILL;
	const float VMargin = MainView.w / 2 - 190.0f;

	int NewPage = -1;
	const bool OnboardingActive = GameClient()->m_Menus.m_QmOnboardingActive;
	GameClient()->m_Menus.QmOnboardingResetAnchors();
	CUIRect DiscordButtonRect, LearnButtonRect, TutorialButtonRect, WebsiteButtonRect, StatisticsButtonRect, NewsButtonRect;
	{
		const std::chrono::nanoseconds StageStart = StartMenuPerfNow(TrackPerf);
		ComputeExternalButtons(MainView, UseV2Layout, DiscordButtonRect, LearnButtonRect, TutorialButtonRect, WebsiteButtonRect, StatisticsButtonRect, NewsButtonRect);
		GameClient()->m_Menus.QmOnboardingSetAnchor(qm_onboarding::TARGET_START_TUTORIAL, TutorialButtonRect);
		LogStartMenuPerfStage(Client(), "start_menu_external_layout", StageStart, TrackPerf, UseV2Layout);
	}
	{
		const std::chrono::nanoseconds StageStart = StartMenuPerfNow(TrackPerf);
		static CButtonContainer s_DiscordButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_DiscordButton, Localize("Discord"), 0, &DiscordButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Client()->ViewLink(Localize("https://ddnet.org/discord"));
		}

		static CButtonContainer s_LearnButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_LearnButton, Localize("Learn"), 0, &LearnButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Client()->ViewLink(Localize("https://wiki.ddnet.org/"));
		}

		static CButtonContainer s_TutorialButton;
		static float s_JoinTutorialTime = 0.0f;
		if(GameClient()->m_Menus.DoButton_Menu(&s_TutorialButton, Localize("Tutorial"), 0, &TutorialButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)) ||
			(!Ui()->RenderOnly() && s_JoinTutorialTime != 0.0f && Client()->LocalTime() >= s_JoinTutorialTime))
		{
			// Activate internet tab before joining tutorial to make sure the server info
			// for the tutorial servers is available.
			GameClient()->m_Menus.SetMenuPage(CMenus::PAGE_INTERNET);
			GameClient()->m_Menus.RefreshBrowserTab(true);
			const char *pAddr = ServerBrowser()->GetTutorialServer();
			if(pAddr)
			{
				Client()->Connect(pAddr);
				s_JoinTutorialTime = 0.0f;
			}
			else if(s_JoinTutorialTime == 0.0f)
			{
				dbg_msg("menus", "couldn't find tutorial server, retrying in 5 seconds");
				s_JoinTutorialTime = Client()->LocalTime() + 5.0f;
			}
			else
			{
				Client()->AddWarning(SWarning(Localize("Can't find a Tutorial server")));
				s_JoinTutorialTime = 0.0f;
			}
		}

		static CButtonContainer s_WebsiteButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_WebsiteButton, Localize("Website"), 0, &WebsiteButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
		{
			Client()->ViewLink("https://ddnet.org/");
		}

		static CButtonContainer s_StatisticsButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_StatisticsButton, Localize("Stats"), 0, &StatisticsButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)))
			NewPage = CMenus::PAGE_STATS;

		static CButtonContainer s_NewsButton;
		if(GameClient()->m_Menus.DoButton_Menu(&s_NewsButton, Localize("News"), 0, &NewsButtonRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::PILL, 0.0f, g_Config.m_UiUnreadNews ? ColorRGBA(0.0f, 1.0f, 0.0f, 0.25f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f)) || CheckHotKey(KEY_N))
			NewPage = CMenus::PAGE_NEWS;
		LogStartMenuPerfStage(Client(), "start_menu_external_buttons", StageStart, TrackPerf, UseV2Layout);
	}

	CUIRect Menu;
	MainView.VMargin(VMargin, &Menu);
	CUIRect QuitNote;
	Menu.HSplitBottom(22.0f, &Menu, &QuitNote);
	CUIRect Line1, Line2;
	QuitNote.HSplitTop(11.0f, &Line1, &QuitNote);
	QuitNote.HSplitTop(11.0f, &Line2, nullptr);
	Ui()->DoLabel(&Line1, Localize("Before I die"), 6.0f, TEXTALIGN_MC);
	Ui()->DoLabel(&Line2, Localize("In memory of me"), 3.0f, TEXTALIGN_MC);

	const bool LocalServerRunning = GameClient()->m_LocalServer.IsServerRunning();
	const bool EditorDirty = GameClient()->Editor()->HasUnsavedData();
	// 本地服务器格：0 = 单按钮「运行服务器」，1 = 已分成「进入 / 停止服务器」两段。
	// 欠阻尼弹簧（固有响应约 0.34s、阻尼比 0.62）让右段冲过头一点再回稳，切换不是生硬的瞬变。
	static float s_LocalServerSplit = 0.0f, s_LocalServerSplitVel = 0.0f;
	QmSpringAdvance(s_LocalServerSplit, s_LocalServerSplitVel, LocalServerRunning ? 1.0f : 0.0f, SUiSpringConfig::FromResponse(0.34f, 0.62f), GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt);
	// 两段的底色沿用语义色，浓度跟着进度长：整条还是单按钮时不着色。
	const ColorRGBA ControlSurface = ResolveConfiguredControlSurface();
	const float SplitTint = std::clamp(s_LocalServerSplit, 0.0f, 1.0f);
	const ColorRGBA JoinSurface = BlendUiButtonSurface(ControlSurface, ui_token::color::SUCCESS.WithAlpha(0.22f * SplitTint));
	const ColorRGBA StopSurface = BlendUiButtonSurface(ControlSurface, ui_token::color::DANGER.WithAlpha(0.22f * SplitTint));
	// 热键走边缘触发，只看目标态：CheckHotKey 是电平判定，按住 R 会每帧在「运行 → 停止」
	// 之间来回切（实测按一下就能把刚起的服务器立刻停掉）。RenderOnly 趟不推进锁存，
	// 否则背景趟吃掉边沿、绘制趟就不再响应。
	{
		static bool s_LocalServerRWasDown = false, s_LocalServerJWasDown = false;
		if(!Ui()->RenderOnly())
		{
			const bool RDown = Input()->KeyPress(KEY_R);
			const bool JDown = Input()->KeyPress(KEY_J);
			const bool REdge = RDown && !s_LocalServerRWasDown;
			const bool JEdge = JDown && !s_LocalServerJWasDown;
			s_LocalServerRWasDown = RDown;
			s_LocalServerJWasDown = JDown;
			if(LocalServerRunning)
			{
				if(JEdge && CheckHotKey(KEY_J))
					GameClient()->m_LocalServer.Connect();
				else if(REdge && CheckHotKey(KEY_R))
					GameClient()->m_LocalServer.KillServer();
			}
			else if(REdge && CheckHotKey(KEY_R))
			{
				GameClient()->m_LocalServer.RunServer({});
			}
		}
	}
	{
		const std::chrono::nanoseconds StageStart = StartMenuPerfNow(TrackPerf);
		constexpr int MenuButtonCount = 6;
		CUIRect aMenuButtons[MenuButtonCount];
		CUIRect NewFeaturesButton;
		// 有更新可下载 / 下载中 / 已就绪时，新功能右侧多出一颗绿色更新按钮；
		// 常态不占位，主按钮组位置保持不变。
		const EQmClientUpdateStatus QmUpdateStatus = GameClient()->m_QmUpdateClient.QmClientUpdateStatus();
		// 缺包的版本不给入口：点开只会看到「无兼容安装包」，不如不出现。
		const bool ShowUpdateButton = QmUpdateStatus == EQmClientUpdateStatus::READY ||
					      QmUpdateStatus == EQmClientUpdateStatus::DOWNLOADING ||
					      (QmUpdateStatus == EQmClientUpdateStatus::AVAILABLE && GameClient()->m_QmUpdateClient.CanDownloadQmClientUpdate());
		ComputeMainButtons(Menu, UseV2Layout, QmUiMobilePlatform(), aMenuButtons, NewFeaturesButton);
		GameClient()->m_Menus.QmOnboardingSetAnchor(qm_onboarding::TARGET_START_PLAY, aMenuButtons[5]);
		GameClient()->m_Menus.QmOnboardingSetAnchor(qm_onboarding::TARGET_START_SETTINGS, aMenuButtons[1]);
		// 有新版本时，新功能那一行改画「新功能 | 更新」的单一按钮双区域（同一颗胶囊、
		// 中间一条缝），右侧绿色区段承担下载/安装；常态仍是普通的新功能按钮。
		const CUIRect NewFeaturesRect = NewFeaturesButton;
		const char *pNewsLabel = GameClient()->m_QmClient.HasUnreadQmNews() ? Localize("New features (unread)") : Localize("New features");

		// render logo
		{
			const std::chrono::nanoseconds LogoStart = StartMenuPerfNow(TrackPerf);
			// 高 UI 缩放/矮屏时主按钮组会顶到 logo：保持水平居中，必要时等比缩小并
			// 贴到主按钮上方，避免按钮压住图标。正常高度下仍是原来的 360x103。
			float LogoW = 360.0f;
			float LogoH = 103.0f;
			const float LogoCenterX = MainView.w / 2.0f;
			float LogoX = LogoCenterX - LogoW / 2.0f;
			float LogoY = 60.0f;
			const float PlayTop = aMenuButtons[5].y;
			if(QmUiMobilePlatform() && aMenuButtons[5].h > 0.0f)
			{
				const float AvailableTop = MainView.y + 4.0f;
				const float AvailableBottom = PlayTop - 4.0f;
				const float AvailableHeight = AvailableBottom - AvailableTop;
				if(AvailableHeight > 0.0f && LogoY + LogoH > AvailableBottom)
				{
					const float Scale = std::clamp(AvailableHeight / LogoH, 0.72f, 1.0f);
					LogoW *= Scale;
					LogoH *= Scale;
					LogoX = LogoCenterX - LogoW / 2.0f;
					LogoY = std::max(AvailableTop, AvailableBottom - LogoH);
				}
			}
			Graphics()->TextureSet(g_pData->m_aImages[IMAGE_BANNER].m_Id);
			Graphics()->QuadsBegin();
			Graphics()->SetColor(1, 1, 1, 1);
			IGraphics::CQuadItem QuadItem(LogoX, LogoY, LogoW, LogoH);
			Graphics()->QuadsDrawTL(&QuadItem, 1);
			Graphics()->QuadsEnd();
			LogStartMenuPerfStage(Client(), "start_menu_logo", LogoStart, TrackPerf, UseV2Layout);
		}

		// 双操作行的文字字号跟同一排的带图菜单按钮对齐（两条版式分支共用）。
		// 分段按钮自己按控件正文档取字会小一号，同一列里看得出来。
		const float RowLabelSize = GameClient()->m_Menus.MenuButtonLabelSize(aMenuButtons[2]);

		if(UseV2Layout)
		{
			IUiContext Ctx;
			Ctx.m_pUi = Ui();
			Ctx.m_pMenus = &GameClient()->m_Menus;
			Ctx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
			Ctx.m_pTooltips = &GameClient()->m_Tooltips;
			Ctx.m_pTextRender = TextRender();
			Ctx.m_ScopeHash = MakeUiScopeHash("start_menu");
			Ctx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();

			static CButtonContainer s_QuitButton;
			bool UsedEscape = false;
			bool Activate = ui_widget::SecondaryButton(Ctx, &s_QuitButton, Localize("Quit"), aMenuButtons[0]);
			if(!Activate)
			{
				UsedEscape = !OnboardingActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
				Activate = UsedEscape || CheckHotKey(KEY_Q);
			}
			if(Activate)
			{
				// 更新就绪时退出会顺手安装，强制过一次确认，把这件事说清楚。
				const bool QmUpdatePending = GameClient()->m_QmUpdateClient.QmClientUpdateInstallsOnExit();
				if(UsedEscape || EditorDirty || QmUpdatePending || (GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmQuitTime && g_Config.m_ClConfirmQuitTime >= 0))
				{
					GameClient()->m_Menus.ShowQuitPopup();
				}
				else
				{
					Client()->Quit();
				}
			}

			static CButtonContainer s_SettingsButton;
			if(ui_widget::SecondaryButton(Ctx, &s_SettingsButton, Localize("Settings"), aMenuButtons[1]) || CheckHotKey(KEY_S))
				NewPage = CMenus::PAGE_SETTINGS;

			// 有更新时这一行整体交给「新功能 | 更新」双区域按钮绘制。
			static CButtonContainer s_QmNewFeaturesButton;
			if(!ShowUpdateButton && ui_widget::SecondaryButton(Ctx, &s_QmNewFeaturesButton, pNewsLabel, NewFeaturesRect))
				GameClient()->m_Menus.ShowQmNewFeaturesPopup();

			// 与 legacy 同一套分段按钮和同一条进度：V2 版式不带主菜单插画，只换两段文字与底色。
			static CButtonContainer s_LocalServerButton, s_LocalServerStopButton;
			ui_widget::SSplitActionOptions LocalServerOptions;
			LocalServerOptions.m_Progress = s_LocalServerSplit;
			LocalServerOptions.m_LeftSurface = JoinSurface;
			LocalServerOptions.m_RightSurface = StopSurface;
			LocalServerOptions.m_LabelSize = RowLabelSize;
			const int LocalServerAction = ui_widget::SplitActionButton(Ctx, &s_LocalServerButton, s_LocalServerSplit > 0.5f ? Localize("Join") : Localize("Run server"), &s_LocalServerStopButton, Localize("Stop server"), aMenuButtons[2], false, false, EUiButtonGeometry::CONTROL, nullptr, nullptr, LocalServerOptions);
			if(LocalServerAction == 0)
			{
				if(LocalServerRunning)
					GameClient()->m_LocalServer.Connect();
				else
					GameClient()->m_LocalServer.RunServer({});
			}
			else if(LocalServerAction == 1)
				GameClient()->m_LocalServer.KillServer();
			if(!QmUiMobilePlatform())
			{
				static CButtonContainer s_MapEditorButton;
				if(ui_widget::SecondaryButton(Ctx, &s_MapEditorButton, Localize("Editor"), aMenuButtons[3]) || CheckHotKey(KEY_E))
				{
					g_Config.m_ClEditor = 1;
					Input()->MouseModeRelative();
				}
			}

			static CButtonContainer s_DemoButton;
			if(ui_widget::SecondaryButton(Ctx, &s_DemoButton, Localize("Demos"), aMenuButtons[4]) || CheckHotKey(KEY_D))
			{
				NewPage = CMenus::PAGE_DEMOS;
			}

			static CButtonContainer s_PlayButton;
			if(ui_widget::PrimaryButton(Ctx, &s_PlayButton, Localize("Play", "Start menu"), aMenuButtons[5]) || (!OnboardingActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)) || CheckHotKey(KEY_P))
			{
				NewPage = ((g_Config.m_UiPage >= CMenus::PAGE_INTERNET && g_Config.m_UiPage <= CMenus::PAGE_FAVORITE_COMMUNITY_5) || g_Config.m_UiPage == CMenus::PAGE_FAVORITE_MAPS) ? g_Config.m_UiPage : CMenus::PAGE_INTERNET;
			}
		}
		else
		{
			// 缓存归开始菜单持有，窗口/字体重置时由 CUi 统一失效。
			// 注册缓存失败时用即时标签绘制，下次渲染再试。
			const auto ButtonLabelCache = [this](int Index) -> CUIElement * {
				CUIElement &Label = m_aButtonLabels[Index];
				return Label.IsRegistered() || Label.TryInit(Ui(), 1) ? &Label : nullptr;
			};
			static float s_aMenuButtonScale[MenuButtonCount] = {};
			static float s_aMenuButtonTargetScale[MenuButtonCount] = {};
			static bool s_MenuButtonScaleInit = false;
			if(!s_MenuButtonScaleInit)
			{
				for(int i = 0; i < MenuButtonCount; ++i)
				{
					s_aMenuButtonScale[i] = 1.0f;
					s_aMenuButtonTargetScale[i] = 1.0f;
				}
				s_MenuButtonScaleInit = true;
			}

			const auto ScaleButtonRect = [](const CUIRect &Base, float Scale) {
				CUIRect Out = Base;
				Out.w *= Scale;
				Out.h *= Scale;
				Out.x = Base.x + (Base.w - Out.w) * 0.5f;
				Out.y = Base.y + (Base.h - Out.h) * 0.5f;
				return Out;
			};

			constexpr int QuitIndex = 0;
			int HoveredIndex = -1;
			for(int i = 0; i < MenuButtonCount; ++i)
			{
				if(i == QuitIndex)
					continue;
				const CUIRect HoverRect = ScaleButtonRect(aMenuButtons[i], s_aMenuButtonScale[i]);
				if(Ui()->MouseHovered(&HoverRect))
				{
					HoveredIndex = i;
					break;
				}
			}
			const CUIRect QuitHoverRect = ScaleButtonRect(aMenuButtons[QuitIndex], s_aMenuButtonScale[QuitIndex]);
			const bool QuitHovered = Ui()->MouseHovered(&QuitHoverRect);

			const bool AnyHovered = HoveredIndex != -1;
			const float HoverScale = 1.08f;
			const float OtherScale = 0.94f;
			const float Speed = 12.0f;
			const float Blend = std::clamp(GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt * Speed, 0.0f, 1.0f);
			for(int i = 0; i < MenuButtonCount; ++i)
			{
				float Target = 1.0f;
				if(i == QuitIndex)
				{
					Target = QuitHovered ? HoverScale : 1.0f;
				}
				else if(QuitHovered)
				{
					Target = 1.0f;
				}
				else if(AnyHovered)
				{
					Target = (i == HoveredIndex) ? HoverScale : OtherScale;
				}

				// 描边模式不缩放：按钮几何保持不动，反馈只走边框。
				if(g_Config.m_QmUiHoverStyle != 0)
					Target = 1.0f;
				s_aMenuButtonScale[i] += (Target - s_aMenuButtonScale[i]) * Blend;
				s_aMenuButtonTargetScale[i] = s_aMenuButtonScale[i];
			}

			CUIRect ScaledButton = ScaleButtonRect(aMenuButtons[0], s_aMenuButtonScale[0]);
			static CButtonContainer s_QuitButton;
			bool UsedEscape = false;
			bool Activate = GameClient()->m_Menus.DoButton_Menu(&s_QuitButton, Localize("Quit"), 0, &ScaledButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), ButtonLabelCache(0), -1.0f, &aMenuButtons[0]);
			if(!Activate)
			{
				UsedEscape = !OnboardingActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
				Activate = UsedEscape || CheckHotKey(KEY_Q);
			}
			if(Activate)
			{
				// 更新就绪时退出会顺手安装，强制过一次确认，把这件事说清楚。
				const bool QmUpdatePending = GameClient()->m_QmUpdateClient.QmClientUpdateInstallsOnExit();
				if(UsedEscape || EditorDirty || QmUpdatePending || (GameClient()->CurrentRaceTime() / 60 >= g_Config.m_ClConfirmQuitTime && g_Config.m_ClConfirmQuitTime >= 0))
				{
					GameClient()->m_Menus.ShowQuitPopup();
				}
				else
				{
					Client()->Quit();
				}
			}

			ScaledButton = ScaleButtonRect(aMenuButtons[1], s_aMenuButtonScale[1]);
			static CButtonContainer s_SettingsButton;
			if(GameClient()->m_Menus.DoButton_Menu(&s_SettingsButton, Localize("Settings"), 0, &ScaledButton, BUTTONFLAG_LEFT, g_Config.m_ClShowStartMenuImages ? "settings" : nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), ButtonLabelCache(1), -1.0f, &aMenuButtons[1]) || CheckHotKey(KEY_S))
				NewPage = CMenus::PAGE_SETTINGS;

			// 有更新时这一行整体交给「新功能 | 更新」双区域按钮绘制。
			static CButtonContainer s_QmNewFeaturesButton;
			if(!ShowUpdateButton && GameClient()->m_Menus.DoButton_Menu(&s_QmNewFeaturesButton, pNewsLabel, 0, &NewFeaturesRect, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), nullptr, RowLabelSize))
				GameClient()->m_Menus.ShowQmNewFeaturesPopup();

			ScaledButton = ScaleButtonRect(aMenuButtons[2], s_aMenuButtonScale[2]);
			// 沿用主菜单按钮的字号、悬浮与按下反馈。
			// 未运行时进度为 0，整条仍是单按钮「运行服务器」；启动后右段从右端弹性长出，
			// 左段被压窄成「进入」，插画始终钉在整条右端不动。切点照抄上游：
			// 左段宽 =（总宽 − 贴图宽）/ 2，贴图占 4 倍按钮高。
			const char *pLocalServerImage = g_Config.m_ClShowStartMenuImages ? "local_server" : nullptr;
			IGraphics::CTextureHandle LocalServerImageIdle, LocalServerImageHover;
			if(pLocalServerImage != nullptr)
				GameClient()->m_Menus.MenuImageTextures(pLocalServerImage, &LocalServerImageIdle, &LocalServerImageHover);
			const float LocalServerImageWidth = LocalServerImageIdle.IsValid() ? ScaledButton.h * 4.0f : 0.0f;
			ui_widget::SSplitActionOptions LocalServerOptions;
			LocalServerOptions.m_Progress = s_LocalServerSplit;
			LocalServerOptions.m_LeftFraction = ScaledButton.w > 0.0f ? std::clamp((ScaledButton.w - LocalServerImageWidth) / 2.0f / ScaledButton.w, 0.0f, 1.0f) : 0.5f;
			LocalServerOptions.m_ImageIdle = LocalServerImageIdle;
			LocalServerOptions.m_ImageHover = LocalServerImageHover;
			LocalServerOptions.m_ImageWidth = LocalServerImageWidth;
			LocalServerOptions.m_LeftSurface = JoinSurface;
			LocalServerOptions.m_RightSurface = StopSurface;
			LocalServerOptions.m_LabelSize = RowLabelSize;
			static CButtonContainer s_LocalServerButton, s_LocalServerStopButton;
			const int LocalServerAction = ui_widget::SplitActionButton(ui_widget::ControlContext(Ui()), &s_LocalServerButton, s_LocalServerSplit > 0.5f ? Localize("Join") : Localize("Run server"), &s_LocalServerStopButton, Localize("Stop server"), ScaledButton, false, false, EUiButtonGeometry::START_MENU, nullptr, nullptr, LocalServerOptions);
			if(LocalServerAction == 0)
			{
				if(LocalServerRunning)
					GameClient()->m_LocalServer.Connect();
				else
					GameClient()->m_LocalServer.RunServer({});
			}
			else if(LocalServerAction == 1)
				GameClient()->m_LocalServer.KillServer();
			if(!QmUiMobilePlatform())
			{
				ScaledButton = ScaleButtonRect(aMenuButtons[3], s_aMenuButtonScale[3]);
				static CButtonContainer s_MapEditorButton;
				if(GameClient()->m_Menus.DoButton_Menu(&s_MapEditorButton, Localize("Editor"), 0, &ScaledButton, BUTTONFLAG_LEFT, g_Config.m_ClShowStartMenuImages ? "editor" : nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, EditorDirty ? ColorRGBA(0.0f, 1.0f, 0.0f, 0.25f) : ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), ButtonLabelCache(3), -1.0f, &aMenuButtons[3]) || CheckHotKey(KEY_E))
				{
					g_Config.m_ClEditor = 1;
					Input()->MouseModeRelative();
				}
			}

			ScaledButton = ScaleButtonRect(aMenuButtons[4], s_aMenuButtonScale[4]);
			static CButtonContainer s_DemoButton;
			if(GameClient()->m_Menus.DoButton_Menu(&s_DemoButton, Localize("Demos"), 0, &ScaledButton, BUTTONFLAG_LEFT, g_Config.m_ClShowStartMenuImages ? "demos" : nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), ButtonLabelCache(4), -1.0f, &aMenuButtons[4]) || CheckHotKey(KEY_D))
			{
				NewPage = CMenus::PAGE_DEMOS;
			}

			ScaledButton = ScaleButtonRect(aMenuButtons[5], s_aMenuButtonScale[5]);
			static CButtonContainer s_PlayButton;
			if(GameClient()->m_Menus.DoButton_Menu(&s_PlayButton, Localize("Play", "Start menu"), 0, &ScaledButton, BUTTONFLAG_LEFT, g_Config.m_ClShowStartMenuImages ? "play_game" : nullptr, IGraphics::CORNER_ALL, Rounding, 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.25f), ButtonLabelCache(5), -1.0f, &aMenuButtons[5]) || (!OnboardingActive && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER)) || CheckHotKey(KEY_P))
			{
				NewPage = ((g_Config.m_UiPage >= CMenus::PAGE_INTERNET && g_Config.m_UiPage <= CMenus::PAGE_FAVORITE_COMMUNITY_5) || g_Config.m_UiPage == CMenus::PAGE_FAVORITE_MAPS) ? g_Config.m_UiPage : CMenus::PAGE_INTERNET;
			}
		}
		// 「新功能 | 更新」：与「运行服务器 / 进入 / 停止服务器」同一套双区域按钮，
		// 一颗胶囊中缝分开，左段照常进新功能，右段绿色负责下载与安装。
		if(ShowUpdateButton && NewFeaturesButton.w > 0.0f)
		{
			auto &Update = GameClient()->m_QmUpdateClient;
			const bool Ready = QmUpdateStatus == EQmClientUpdateStatus::READY;
			const bool Downloading = QmUpdateStatus == EQmClientUpdateStatus::DOWNLOADING;
			int Percent = 0;
			if(Downloading)
			{
				const auto &pTask = Update.UpdateDownloadTasks().Get(qm_update::CDownloadTasks::PACKAGE);
				if(pTask && pTask->Size() > 0)
					Percent = std::clamp(pTask->Progress(), 0, 100);
			}
			char aUpdateLabel[32];
			if(Downloading && Percent > 0)
				str_format(aUpdateLabel, sizeof(aUpdateLabel), "%d%%", Percent);
			else
				str_copy(aUpdateLabel, Localize("Update"), sizeof(aUpdateLabel));
			ui_widget::SSplitActionOptions UpdateOptions;
			// 右段固定成一颗「更新」按钮的宽度，左段吃掉剩余部分。
			const float UpdateWidth = std::clamp(NewFeaturesButton.h * 2.9f, 0.0f, NewFeaturesButton.w * 0.5f);
			UpdateOptions.m_Progress = 1.0f;
			UpdateOptions.m_LeftFraction = (NewFeaturesButton.w - UpdateWidth) / NewFeaturesButton.w;
			UpdateOptions.m_RightSurface = BlendUiButtonSurface(ControlSurface, ui_token::color::SUCCESS.WithAlpha(0.35f));
			UpdateOptions.m_LabelSize = GameClient()->m_Menus.MenuButtonLabelSize(NewFeaturesButton);
			static CButtonContainer s_QmNewsLeft, s_QmUpdateRight;
			const int UpdateAction = ui_widget::SplitActionButton(ui_widget::ControlContext(Ui()), &s_QmNewsLeft, pNewsLabel, &s_QmUpdateRight, aUpdateLabel, NewFeaturesButton, false, false, EUiButtonGeometry::START_MENU, nullptr, nullptr, UpdateOptions);
			if(UpdateAction == 0)
				GameClient()->m_Menus.ShowQmNewFeaturesPopup();
			// 下载中点右段等同「查看进度」，重复触发下载只会打断当前任务。
			else if(UpdateAction == 1)
			{
				if(Downloading)
					GameClient()->m_Menus.ShowQmUpdatePopup();
				else if(Ready)
					// 就绪后这一段就是「退出并安装」：照常过确认框，未保存地图/触控编辑都得拦。
					GameClient()->m_Menus.ShowQuitPopup(true);
				else
					Update.RequestQmClientUpdateDownload();
			}
		}
		char aButtonExtra[64];
		str_format(aButtonExtra, sizeof(aButtonExtra), "images=%d", g_Config.m_ClShowStartMenuImages ? 1 : 0);
		LogStartMenuPerfStage(Client(), "start_menu_main_buttons", StageStart, TrackPerf, UseV2Layout, aButtonExtra);
	}

	// render version
	{
		const std::chrono::nanoseconds StageStart = StartMenuPerfNow(TrackPerf);
		CUIRect CurVersion, ConsoleButton;
		MainView.HSplitBottom(45.0f, nullptr, &CurVersion);
		CurVersion.VSplitRight(40.0f, &CurVersion, nullptr);
		CurVersion.HSplitTop(20.0f, &ConsoleButton, &CurVersion);
		CurVersion.HSplitTop(5.0f, nullptr, &CurVersion);
		ConsoleButton.VSplitRight(40.0f, nullptr, &ConsoleButton);
		Ui()->DoLabel(&CurVersion, GAME_RELEASE_VERSION, 14.0f, TEXTALIGN_MR);

		CUIRect TClientVersion;
		MainView.HSplitTop(15.0f, &TClientVersion, &MainView);
		TClientVersion.VSplitRight(40.0f, &TClientVersion, nullptr);
		char aTBuf[64];
		str_format(aTBuf, sizeof(aTBuf), CLIENT_NAME " %s", CLIENT_RELEASE_VERSION);
		Ui()->DoLabel(&TClientVersion, aTBuf, 14.0f, TEXTALIGN_MR);
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_ARCH_AMD64)
		auto &Update = GameClient()->m_QmUpdateClient;
		if(Update.CanDownloadQmClientUpdate())
		{
			char aLabel[256];
			str_format(aLabel, sizeof(aLabel), "%s...", Localize("Looks like an update is available"));
			const float LabelSize = ui_token::font::BODY;
			CUIRect UpdateLink;
			MainView.HSplitTop(TClientVersion.h, &UpdateLink, nullptr);
			UpdateLink.VSplitRight(40.0f, &UpdateLink, nullptr);
			UpdateLink.VSplitRight(std::min(UpdateLink.w, TextRender()->TextWidth(LabelSize, aLabel) + 2.0f * ui_token::spacing::SM), nullptr, &UpdateLink);
			static CButtonContainer s_UpdateLink;
			if(Ui()->DoButtonLogic(&s_UpdateLink, 0, &UpdateLink, BUTTONFLAG_LEFT))
			{
				Update.RequestQmClientUpdateDownload();
				GameClient()->m_Menus.ShowQmUpdatePopup();
			}
			Ui()->DoLabel(&UpdateLink, aLabel, LabelSize, TEXTALIGN_MR, {.m_MaxWidth = UpdateLink.w, .m_DisallowNewline = true, .m_EllipsisAtEnd = true});
		}
#endif
		static CButtonContainer s_ConsoleButton, s_ConsoleGestureButton;
		// 控制台用独立 ID 处理折返手势，关闭后主页按钮不会继承这次按下。
		const CUIRect ConsoleHitRect = QmUiSquareIconButtonRect(ConsoleButton);
		GameClient()->m_GameConsole.RegisterStartMenuToggle(&s_ConsoleGestureButton, ConsoleHitRect);
		const bool ConsoleActive = GameClient()->m_GameConsole.IsActive();
		CButtonContainer *pConsoleButton = ConsoleActive ? &s_ConsoleGestureButton : &s_ConsoleButton;
		const std::optional<bool> ConsoleToggleHover = ConsoleActive ? std::optional<bool>(GameClient()->m_GameConsole.StartMenuToggleHovered()) : std::nullopt;
		TextRender()->SetFontPreset(EFontPreset::ICON_FONT);
		TextRender()->SetRenderFlags(ETextRenderFlags::TEXT_RENDER_FLAG_ONLY_ADVANCE_WIDTH | ETextRenderFlags::TEXT_RENDER_FLAG_NO_X_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_Y_BEARING | ETextRenderFlags::TEXT_RENDER_FLAG_NO_PIXEL_ALIGNMENT | ETextRenderFlags::TEXT_RENDER_FLAG_NO_OVERSIZE);
		if(GameClient()->m_Menus.DoButton_Menu_QmIcon(pConsoleButton, EQmIcon::TERMINAL, FONT_ICON_TERMINAL, 0, &ConsoleButton, BUTTONFLAG_LEFT, nullptr, IGraphics::CORNER_ALL, ui_token::radius::SMALL_MENU, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.1f), nullptr, -1.0f, ConsoleToggleHover))
		{
			GameClient()->m_GameConsole.Toggle(CGameConsole::CONSOLETYPE_LOCAL);
		}
		TextRender()->SetRenderFlags(0);
		TextRender()->SetFontPreset(EFontPreset::DEFAULT_FONT);
		LogStartMenuPerfStage(Client(), "start_menu_version_console", StageStart, TrackPerf, UseV2Layout);
	}

	if(NewPage != -1)
	{
		GameClient()->m_Menus.SetShowStart(false);
		GameClient()->m_Menus.SetMenuPage(NewPage);
	}
	LogStartMenuPerfStage(Client(), "start_menu_total", TotalStart, TrackPerf, UseV2Layout);
}

bool CMenusStart::CheckHotKey(int Key) const
{
	return !Ui()->RenderOnly() && !GameClient()->m_Menus.m_QmOnboardingActive &&
	       !Input()->ShiftIsPressed() && !Input()->ModifierIsPressed() && !Input()->AltIsPressed() && // no modifier
	       Input()->KeyPress(Key) &&
	       !GameClient()->m_GameConsole.IsActive();
}
