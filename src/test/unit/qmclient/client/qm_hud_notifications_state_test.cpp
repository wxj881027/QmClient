#include <game/client/component_dispatch.h>
#include <game/client/components/qmclient/hud_notifications/hud_notifications.h>

#include <gtest/gtest.h>

void CComponentInterfaces::OnInterfacesInit(CGameClient *pClient)
{
}

void CQmHudNotifications::OnNewSnapshot()
{
}

void CQmHudNotifications::OnRender()
{
}

namespace
{
	class CScopedNotificationConfig
	{
		CConfig m_Saved = g_Config;

	public:
		CScopedNotificationConfig()
		{
			g_Config.m_QmFocusMode = 0;
			g_Config.m_QmStreamerFilterWords = 0;
			g_Config.m_QmHudNotificationsEnabled = 1;
			g_Config.m_QmHudNotificationsSystem = 1;
			g_Config.m_QmHudNotificationsShowPrompts = 1;
			g_Config.m_QmHudNotificationsShowUnknown = 1;
			g_Config.m_QmHudNotificationsShowBasicInfo = 0;
			g_Config.m_QmHudNotificationsShowHelpInfo = 0;
			g_Config.m_QmHudNotificationsMaxVisible = 4;
			g_Config.m_QmHudNotificationsHoldMs = 500;
		}

		~CScopedNotificationConfig() { g_Config = m_Saved; }
	};

	class CTestHudNotifications final : public CQmHudNotifications
	{
	public:
		using CQmHudNotifications::PrepareNotifications;
	};

	class QmHudNotificationActivity : public testing::Test
	{
	protected:
		CScopedNotificationConfig m_Config;
		CComponentDispatch m_Dispatch;
		CTestHudNotifications m_Notifications;

		void SetUp() override
		{
			m_Dispatch.Register(&m_Notifications, "hud_notifications");
		}

		bool Scheduled() const
		{
			bool Found = false;
			m_Dispatch.VisitRenderSteps([&](const auto &Step) {
				if(Step.m_pComponent == &m_Notifications)
					Found = true;
			});
			return Found;
		}
	};
} // namespace

TEST_F(QmHudNotificationActivity, SuccessfulDeliveryWakesRenderingUntilExpiry)
{
	EXPECT_FALSE(Scheduled());
	ASSERT_EQ(m_Dispatch.Snapshots().size(), 1u);
	EXPECT_FALSE(m_Notifications.HandleServerChat("Team save already in progress", false));
	EXPECT_FALSE(Scheduled());
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	EXPECT_TRUE(Scheduled());
	EXPECT_TRUE(m_Notifications.PrepareNotifications(0));
	EXPECT_TRUE(Scheduled());
	EXPECT_FALSE(m_Notifications.PrepareNotifications(time_get() + 2 * time_freq()));
	EXPECT_EQ(m_Notifications.NotificationCountForTests(), 0);
	EXPECT_FALSE(Scheduled());
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	EXPECT_TRUE(Scheduled());
	m_Notifications.OnReset();
	EXPECT_FALSE(Scheduled());
}

TEST_F(QmHudNotificationActivity, ReleaseKeepsTheEmptyEditorPreviewEvenWhenDisabled)
{
	g_Config.m_QmHudNotificationsEnabled = 0;
	m_Notifications.SetHudEditorPreview(true);
	EXPECT_TRUE(Scheduled());
	m_Notifications.OnRelease();
	EXPECT_TRUE(m_Notifications.PrepareNotifications(time_get()));
	EXPECT_TRUE(Scheduled());
	m_Notifications.SetHudEditorPreview(false);
	EXPECT_FALSE(Scheduled());
}

TEST_F(QmHudNotificationActivity, LastNotificationExpiresWithoutDroppingTheEditorPreview)
{
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	m_Notifications.SetHudEditorPreview(true);
	EXPECT_TRUE(m_Notifications.PrepareNotifications(time_get() + 2 * time_freq()));
	EXPECT_EQ(m_Notifications.NotificationCountForTests(), 0);
	EXPECT_TRUE(Scheduled());
	m_Notifications.SetHudEditorPreview(false);
	EXPECT_FALSE(Scheduled());
}

TEST_F(QmHudNotificationActivity, DisablingInsideTheEditorClearsMessagesButKeepsThePlaceholder)
{
	m_Notifications.SetHudEditorPreview(true);
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	ASSERT_EQ(m_Notifications.NotificationCountForTests(), 1);
	g_Config.m_QmHudNotificationsEnabled = 0;
	EXPECT_TRUE(m_Notifications.PrepareNotifications(time_get()));
	EXPECT_EQ(m_Notifications.NotificationCountForTests(), 0);
	EXPECT_TRUE(Scheduled());
	m_Notifications.SetHudEditorPreview(false);
	EXPECT_FALSE(Scheduled());
}

TEST_F(QmHudNotificationActivity, LeavingEditorRetainsQueuedMessagesUntilDisabled)
{
	m_Notifications.SetHudEditorPreview(true);
	ASSERT_TRUE(m_Notifications.HandleServerChat("Team save already in progress", true));
	m_Notifications.SetHudEditorPreview(false);
	EXPECT_TRUE(Scheduled());
	g_Config.m_QmHudNotificationsEnabled = 0;
	EXPECT_FALSE(m_Notifications.PrepareNotifications(0));
	EXPECT_EQ(m_Notifications.NotificationCountForTests(), 0);
	EXPECT_FALSE(Scheduled());
}

TEST(QmHudNotifications, HandleServerChatUsesFallbackNotificationForUnknownMessage)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;
	EXPECT_TRUE(Notifications.HandleServerChat("regular server message", true, &Analysis));
	EXPECT_TRUE(Analysis.m_UseFallbackLocalization);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
	EXPECT_STREQ(Notifications.LastNotificationTextForTests(), "regular server message");
	EXPECT_TRUE(QmHudNotifications::ShouldSuppressServerMessageChat(Analysis));
}

TEST(QmHudNotifications, ConsecutiveIdenticalSystemNotificationsCollapseIntoRepeatCount)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;

	EXPECT_TRUE(Notifications.HandleServerChat("Team save already in progress", true, &Analysis));
	EXPECT_TRUE(Notifications.HandleServerChat("Team save already in progress", true, &Analysis));
	EXPECT_TRUE(Notifications.HandleServerChat("Team save already in progress", true, &Analysis));

	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
	EXPECT_STREQ(Notifications.LastNotificationTextForTests(), "Team save already in progress");
	EXPECT_EQ(Notifications.LastNotificationRepeatCountForTests(), 3);
	EXPECT_STREQ(Notifications.LastNotificationRepeatTextForTests(), "x3");
}

TEST(QmHudNotifications, HandleServerChatRespectsDisabledSystemRoute)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;
	EXPECT_FALSE(Notifications.HandleServerChat("Team save already in progress", false, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::Prompt);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);
}

TEST(QmHudNotifications, HandleServerChatLeavesBasicInfoInChat)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmHudNotificationsShowBasicInfo = 0;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;
	EXPECT_FALSE(Notifications.HandleServerChat("DDraceNetwork Version: 18.9", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::BasicInfo);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);
}

TEST(QmHudNotifications, BoolEntryReadsCategoryFilterSwitches)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmHudNotificationsEnabled = 1;
	g_Config.m_QmHudNotificationsSystem = 1;
	g_Config.m_QmHudNotificationsShowBasicInfo = 0;
	g_Config.m_QmHudNotificationsShowHelpInfo = 0;
	g_Config.m_QmHudNotificationsShowPrompts = 1;
	g_Config.m_QmHudNotificationsShowUnknown = 1;
	g_Config.m_QmHudNotificationsMaxVisible = 4;
	g_Config.m_QmStreamerFilterWords = 0;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;

	EXPECT_FALSE(Notifications.HandleServerChat("DDraceNetwork Version: 18.9", true, &Analysis));
	EXPECT_FALSE(Notifications.HandleServerChat("输入 /practicecmdlist 可以查看所有可用的练习命令。最常用的是 /telecursor、/lasttp 和 /rescue", true, &Analysis));
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);

	g_Config.m_QmHudNotificationsShowBasicInfo = 1;
	g_Config.m_QmHudNotificationsShowHelpInfo = 1;
	EXPECT_TRUE(Notifications.HandleServerChat("DDraceNetwork Version: 18.9", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::BasicInfo);
	EXPECT_TRUE(Notifications.HandleServerChat("输入 /practicecmdlist 可以查看所有可用的练习命令。最常用的是 /telecursor、/lasttp 和 /rescue", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::HelpInfo);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 2);

	g_Config.m_QmHudNotificationsShowPrompts = 0;
	EXPECT_FALSE(Notifications.HandleServerChat("Team save already in progress", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::Prompt);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 2);
}

TEST(QmHudNotifications, HandleServerChatClearsPendingCompatAfterQueuedSoloPrompt)
{
	const CScopedNotificationConfig ConfigScope;
	// 此场景需要同时观察两条通知，容量不依赖其他 suite 的配置。
	g_Config.m_QmHudNotificationsMaxVisible = 4;
	CTestHudNotifications Notifications;
	Notifications.SetPendingCompatPromptForTests(QmHudNotifications::ESoloPrompt::Enter, time_get() + time_freq());

	QmHudNotifications::SServerMessageAnalysis EnterAnalysis;
	EXPECT_TRUE(Notifications.HandleServerChat("You are now in a solo part", true, &EnterAnalysis));
	EXPECT_EQ(EnterAnalysis.m_Route, QmHudNotifications::EServerMessageRoute::Solo);
	EXPECT_EQ(Notifications.PendingCompatPromptForTests(), QmHudNotifications::ESoloPrompt::None);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);

	QmHudNotifications::SServerMessageAnalysis FollowupAnalysis;
	EXPECT_TRUE(Notifications.HandleServerChat("You are now out of the solo part", true, &FollowupAnalysis));
	EXPECT_EQ(FollowupAnalysis.m_Route, QmHudNotifications::EServerMessageRoute::Solo);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 2);
	EXPECT_STREQ(Notifications.LastNotificationTextForTests(), "You are now out of the solo part");
}

TEST(QmHudNotifications, ServerMessagesRetainOnlyTheLatestEightNotifications)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmHudNotificationsMaxVisible = 8;
	g_Config.m_QmStreamerFilterWords = 0;
	CTestHudNotifications Notifications;
	for(int i = 0; i < 10; ++i)
	{
		char aText[32];
		str_format(aText, sizeof(aText), "regular server message %d", i);
		ASSERT_TRUE(Notifications.HandleServerChat(aText, true));
	}
	EXPECT_EQ(Notifications.NotificationCountForTests(), 8);
	EXPECT_STREQ(Notifications.LastNotificationTextForTests(), "regular server message 9");
}

TEST(QmHudNotifications, RepeatingTheNewestServerMessageAtCapacityStillCollapses)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmHudNotificationsMaxVisible = 1;
	g_Config.m_QmStreamerFilterWords = 0;
	CTestHudNotifications Notifications;
	ASSERT_TRUE(Notifications.HandleServerChat("first server message", true));
	ASSERT_TRUE(Notifications.HandleServerChat("second server message", true));
	ASSERT_TRUE(Notifications.HandleServerChat("second server message", true));
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
	EXPECT_EQ(Notifications.LastNotificationRepeatCountForTests(), 2);
}

TEST(QmHudNotifications, HiddenServerCategoryReturnsNotHandledWithoutAddingANotification)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageRouteConfig Route;
	Route.m_RouteSystemMessages = true;
	Route.m_ShowUnknown = false;
	QmHudNotifications::SServerMessageAnalysis Analysis;
	EXPECT_FALSE(Notifications.HandleServerChat("ordinary unknown server message", Route, &Analysis));
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);
	EXPECT_EQ(Analysis.m_Domain, QmHudNotifications::EServerMessageDomain::Unknown);
}

TEST(QmHudNotifications, NonQueuedAnalysisStillExpiresThePendingCompatibilityPrompt)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	Notifications.SetPendingCompatPromptForTests(QmHudNotifications::ESoloPrompt::Enter, 0);
	EXPECT_FALSE(Notifications.HandleServerChat("ordinary server message", false));
	EXPECT_EQ(Notifications.PendingCompatPromptForTests(), QmHudNotifications::ESoloPrompt::None);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);
}

TEST(QmHudNotifications, EmptyMessageDoesNotReuseThePreviousAnalysis)
{
	const CScopedNotificationConfig ConfigScope;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;
	ASSERT_TRUE(Notifications.HandleServerChat("ordinary server message", true, &Analysis));
	EXPECT_FALSE(Notifications.HandleServerChat("", true, &Analysis));
	EXPECT_EQ(Analysis.m_Route, QmHudNotifications::EServerMessageRoute::None);
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::None);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
}

TEST(QmHudNotifications, ZenModeHidesServerPromptAndFinishNotifications)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmFocusMode = 1;
	g_Config.m_QmFocusModeHideSystemMessages = 1;
	g_Config.m_QmStreamerFilterWords = 0;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;

	EXPECT_FALSE(Notifications.HandleServerChat("Team save already in progress", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::Prompt);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);

	EXPECT_FALSE(Notifications.HandleServerChat("你跑出了自己的最佳成绩。", true, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::Prompt);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);
}

TEST(QmHudNotifications, ZenModeHidesBasicInfoOnlyWhenSystemInfoOptionEnabled)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmFocusMode = 1;
	g_Config.m_QmFocusModeHideSystemMessages = 1;
	g_Config.m_QmFocusModeHideSystemInfoMessages = 0;
	g_Config.m_QmStreamerFilterWords = 0;
	QmHudNotifications::SServerMessageRouteConfig Route;
	Route.m_RouteSystemMessages = true;
	Route.m_ShowBasicInfo = true;
	CTestHudNotifications Notifications;
	QmHudNotifications::SServerMessageAnalysis Analysis;

	EXPECT_TRUE(Notifications.HandleServerChat("DDraceNetwork Version: 18.9", Route, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::BasicInfo);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);

	g_Config.m_QmFocusModeHideSystemInfoMessages = 1;
	EXPECT_FALSE(Notifications.HandleServerChat("DDraceNetwork Version: 19.0", Route, &Analysis));
	EXPECT_EQ(Analysis.m_Class, QmHudNotifications::EServerMessageClass::BasicInfo);
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
}

TEST(QmHudNotifications, QueueEchoHonoursZenModeHideEchoUnlessForced)
{
	const CScopedNotificationConfig ConfigScope;
	g_Config.m_QmHudNotificationsEnabled = 1;
	g_Config.m_QmHudNotificationsEcho = 1;
	g_Config.m_QmFocusMode = 1;
	g_Config.m_QmFocusModeHideEcho = 1;
	g_Config.m_QmStreamerFilterWords = 0;
	CTestHudNotifications Notifications;

	EXPECT_FALSE(Notifications.QueueEcho("hidden echo", g_Config.m_ClMessageClientColor));
	EXPECT_EQ(Notifications.NotificationCountForTests(), 0);

	EXPECT_TRUE(Notifications.QueueEcho("forced echo", g_Config.m_ClMessageClientColor, true));
	EXPECT_EQ(Notifications.NotificationCountForTests(), 1);
	EXPECT_STREQ(Notifications.LastNotificationTextForTests(), "forced echo");
}

TEST(QmHudNotifications, ZenModeFiltersAlreadyQueuedNotificationsByClass)
{
	SQmFocusModeDecisions Focus;
	Focus.m_HideSystemPromptMessages = true;
	EXPECT_TRUE(QmHudNotifications::ShouldHideNotificationForFocus(QmHudNotifications::ENotificationKind::System, false, Focus));
	EXPECT_FALSE(QmHudNotifications::ShouldHideNotificationForFocus(QmHudNotifications::ENotificationKind::System, true, Focus));

	Focus.m_HideSystemInfoMessages = true;
	EXPECT_TRUE(QmHudNotifications::ShouldHideNotificationForFocus(QmHudNotifications::ENotificationKind::System, true, Focus));

	Focus.m_HideSystemPromptMessages = false;
	EXPECT_FALSE(QmHudNotifications::ShouldHideNotificationForFocus(QmHudNotifications::ENotificationKind::System, false, Focus));
	EXPECT_FALSE(QmHudNotifications::ShouldHideNotificationForFocus(QmHudNotifications::ENotificationKind::Echo, false, Focus));
}
