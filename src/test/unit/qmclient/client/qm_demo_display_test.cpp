#include <engine/shared/config.h>

#include <game/client/components/qmclient/demo_display.h>

#include <gtest/gtest.h>
#include <test/test.h>

// 回放显示与强弱钩绘制的只读判定，直接调用名牌绘制使用的配置与显示判断。

namespace
{
	CConfig MakeConfig()
	{
		// CConfig 是纯聚合体，没有默认成员初值，直接声明就是一堆栈上残值。
		// 之前这里没初始化 m_QmVideoRenderDemoOnly，而 Capture() 会读它：
		// 读未初始化内存在 -O2 下属于未定义行为，macOS arm64 上直接变成 SIGTRAP，
		// Windows 只是碰巧读到 0。统一清零，让每个字段都有确定值。
		CConfig Config{};
		// 实时游玩用的显示配置：故意与回放配置取不同值，才能分辨出到底读了哪一组。
		Config.m_ClShowDirection = 3;
		Config.m_ClVideoShowDirection = 0;
		Config.m_ClNamePlatesStrong = 2;
		Config.m_ClNamePlatesStrongSize = 30;
		Config.m_QmNameplateHookStrongWeakScope = 1;
		Config.m_ClShowhud = 1;
		Config.m_ClVideoShowhud = 0;
		Config.m_ClShowChat = 1;
		Config.m_ClVideoShowChat = 0;
		Config.m_Debug = 0;

		Config.m_QmDemoShowDirection = 2;
		Config.m_QmDemoShowStrongWeak = 1;
		Config.m_QmDemoStrongWeakScope = 4;
		Config.m_QmDemoShowHud = 1;
		Config.m_QmDemoShowChat = 0;
		// 这个用例断言的是「不是仅渲染 demo」这一路，显式写出来不依赖清零后的默认值。
		Config.m_QmVideoRenderDemoOnly = 0;
		return Config;
	}
}

TEST(QmDemoDisplay, DemoPlaybackReadsTheDemoSpecificOptions)
{
	const CConfig Config = MakeConfig();
	const auto Settings = qm_demo_display::Resolve(Config, true, false);
	EXPECT_EQ(Settings.m_Direction, 2);
	EXPECT_EQ(Settings.m_StrongWeak, 1);
	EXPECT_EQ(Settings.m_StrongWeakScope, 4);
	EXPECT_TRUE(Settings.m_Hud);
	EXPECT_FALSE(Settings.m_Chat);
}

TEST(QmDemoDisplay, CaptureFreezesTheSameOptionsUsedForRendering)
{
	CConfig Config = MakeConfig();
	const SVideoDisplaySnapshot Snapshot = qm_demo_display::Capture(Config);
	EXPECT_EQ(Snapshot.m_Direction, Config.m_QmDemoShowDirection);
	EXPECT_EQ(Snapshot.m_StrongWeak, Config.m_QmDemoShowStrongWeak);
	EXPECT_EQ(Snapshot.m_StrongWeakScope, Config.m_QmDemoStrongWeakScope);
	EXPECT_EQ(Snapshot.m_StrongWeakSize, Config.m_ClNamePlatesStrongSize);
	EXPECT_EQ(Snapshot.m_Hud, Config.m_QmDemoShowHud != 0);
	EXPECT_EQ(Snapshot.m_Chat, Config.m_QmDemoShowChat != 0);
	EXPECT_FALSE(Snapshot.m_RenderDemoOnly);

	// 快照捕获后即使实时配置变化，导出渲染仍使用捕获值。
	Config.m_QmDemoShowHud = 0;
	Config.m_QmDemoShowChat = 1;
	Config.m_QmDemoShowDirection = 0;
	const auto Settings = qm_demo_display::FromSnapshot(Snapshot);
	EXPECT_EQ(Settings.m_Direction, 2);
	EXPECT_TRUE(Settings.m_Hud);
	EXPECT_FALSE(Settings.m_Chat);
	EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, qm_demo_display::Resolve(Config, true, false).m_StrongWeakRowHeight);
}

namespace
{
	class CFakeVideo : public IVideo
	{
	public:
		explicit CFakeVideo(const SVideoDisplaySnapshot &Snapshot) :
			m_Snapshot(Snapshot)
		{
			ms_pCurrentVideo = this;
		}
		~CFakeVideo() override { ms_pCurrentVideo = nullptr; }

		bool Start() override { return true; }
		void Stop() override {}
		void Pause(bool) override {}
		bool IsRecording() const override { return true; }
		bool HasError() const override { return false; }
		bool HasAudio() const override { return false; }
		void NextVideoFrame() override {}
		void NextVideoFrameThread() override {}
		void NextAudioFrame(ISoundMixFunc) override {}
		void NextAudioFrameTimeline(ISoundMixFunc) override {}
		int64_t Time() const override { return 0; }
		float LocalTime() const override { return 0.0f; }
		void SetLocalStartTime(int64_t) override {}
		const SVideoDisplaySnapshot *DisplaySnapshot() const override { return &m_Snapshot; }

	private:
		SVideoDisplaySnapshot m_Snapshot;
	};
}

TEST(QmDemoDisplay, ActiveVideoSnapshotOverridesLiveConfig)
{
	CConfig Config = MakeConfig();
	SVideoDisplaySnapshot Snapshot{};
	Snapshot.m_Direction = 3;
	Snapshot.m_StrongWeak = 2;
	Snapshot.m_StrongWeakScope = 1;
	Snapshot.m_StrongWeakSize = 50;
	Snapshot.m_Hud = false;
	Snapshot.m_Chat = true;
	CFakeVideo Video(Snapshot);

	const auto Settings = qm_demo_display::Resolve(Config, true, false);
	EXPECT_EQ(Settings.m_Direction, 3);
	EXPECT_EQ(Settings.m_StrongWeak, 2);
	EXPECT_EQ(Settings.m_StrongWeakScope, 1);
	EXPECT_FALSE(Settings.m_Hud);
	EXPECT_TRUE(Settings.m_Chat);
	EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, 33.0f);
}

TEST(QmDemoDisplay, RenderDemoOnlyCaptureClearsOverlaysAndSurvivesSnapshot)
{
	CConfig Config = MakeConfig();
	Config.m_QmVideoRenderDemoOnly = 1;
	const SVideoDisplaySnapshot Snapshot = qm_demo_display::Capture(Config);
	EXPECT_TRUE(Snapshot.m_RenderDemoOnly);
	EXPECT_FALSE(Snapshot.m_Hud);
	EXPECT_FALSE(Snapshot.m_Chat);
	EXPECT_EQ(Snapshot.m_Direction, 0);
	EXPECT_EQ(Snapshot.m_StrongWeak, 0);

	const auto Settings = qm_demo_display::FromSnapshot(Snapshot);
	EXPECT_TRUE(Settings.m_RenderDemoOnly);
	EXPECT_FALSE(Settings.m_Hud);
	EXPECT_FALSE(Settings.m_Chat);
	EXPECT_FALSE(Settings.StrongWeakEnabled());
}

TEST(QmDemoDisplay, DemoPlaybackIgnoresVideoRenderingAndKeepsDemoOptions)
{
	// 边回放边录视频时仍用回放选项：两处渲染的是同一段回放画面。
	const CConfig Config = MakeConfig();
	const auto Settings = qm_demo_display::Resolve(Config, true, true);
	EXPECT_EQ(Settings.m_Direction, Config.m_QmDemoShowDirection);
	EXPECT_EQ(Settings.m_StrongWeak, Config.m_QmDemoShowStrongWeak);
	EXPECT_EQ(Settings.m_StrongWeakScope, Config.m_QmDemoStrongWeakScope);
	EXPECT_EQ(Settings.m_Hud, Config.m_QmDemoShowHud != 0);
	EXPECT_EQ(Settings.m_Chat, Config.m_QmDemoShowChat != 0);
}

TEST(QmDemoDisplay, LivePlayUsesTheLiveOptions)
{
	const CConfig Config = MakeConfig();
	const auto Settings = qm_demo_display::Resolve(Config, false, false);
	EXPECT_EQ(Settings.m_Direction, Config.m_ClShowDirection);
	EXPECT_EQ(Settings.m_StrongWeak, Config.m_ClNamePlatesStrong);
	EXPECT_EQ(Settings.m_StrongWeakScope, Config.m_QmNameplateHookStrongWeakScope);
	EXPECT_TRUE(Settings.m_Hud);
	EXPECT_TRUE(Settings.m_Chat);
}

TEST(QmDemoDisplay, DisplayBindingsUpdateBothPlaybackAndRenderedVideo)
{
	CConfig Config = MakeConfig();
	const auto Bindings = qm_demo_display::ConfigBindings(Config);
	for(const int Enabled : {0, 1, 0, 1})
	{
		*Bindings.m_pHud = Enabled;
		*Bindings.m_pChat = Enabled;
		for(const bool VideoRendering : {false, true})
		{
			SCOPED_TRACE(::testing::Message() << "enabled=" << Enabled << " video=" << VideoRendering);
			const auto Settings = qm_demo_display::Resolve(Config, true, VideoRendering);
			EXPECT_EQ(Settings.m_Hud, Enabled != 0);
			EXPECT_EQ(Settings.m_Chat, Enabled != 0);
		}
	}
	EXPECT_EQ(Config.m_ClShowhud, 1);
	EXPECT_EQ(Config.m_ClShowChat, 1);
	EXPECT_EQ(Config.m_ClVideoShowhud, 0);
	EXPECT_EQ(Config.m_ClVideoShowChat, 0);
}

TEST(QmDemoDisplay, OnlineDisplayBindingKeepsServerChatSeparateFromDemoChat)
{
	CConfig Config = MakeConfig();
	Config.m_QmDemoShowChat = 1;
	const auto Bindings = qm_demo_display::ConfigBindings(Config, true);
	*Bindings.m_pChat = 0;
	EXPECT_FALSE(qm_demo_display::Resolve(Config, false, false).m_Chat);
	EXPECT_TRUE(qm_demo_display::Resolve(Config, true, false).m_Chat);
	*Bindings.m_pChat = 1;
	EXPECT_TRUE(qm_demo_display::Resolve(Config, false, false).m_Chat);
}

TEST(QmDemoDisplay, VideoRenderingUsesTheVideoOptionsOutsideDemoPlayback)
{
	const CConfig Config = MakeConfig();
	const auto Settings = qm_demo_display::Resolve(Config, false, true);
	EXPECT_EQ(Settings.m_Direction, Config.m_ClVideoShowDirection);
	EXPECT_FALSE(Settings.m_Hud);
	EXPECT_FALSE(Settings.m_Chat);
	// 强弱钩与作用范围没有 video 专用项，录像时仍读常规配置。
	EXPECT_EQ(Settings.m_StrongWeak, Config.m_ClNamePlatesStrong);
	EXPECT_EQ(Settings.m_StrongWeakScope, Config.m_QmNameplateHookStrongWeakScope);
}

TEST(QmDemoDisplay, DefaultsMatchTheDocumentedValues)
{
	EXPECT_EQ(DefaultConfig::QmDemoShowDirection, 1);
	EXPECT_EQ(DefaultConfig::QmDemoShowStrongWeak, 0);
	EXPECT_EQ(DefaultConfig::QmDemoStrongWeakScope, 4);
	EXPECT_EQ(DefaultConfig::QmDemoShowHud, 0);
	EXPECT_EQ(DefaultConfig::QmDemoShowChat, 1);
}

TEST(QmDemoDisplay, DisabledDemoStrongWeakHidesContentAndKeepsRowHeight)
{
	CConfig Config = MakeConfig();
	Config.m_QmDemoShowStrongWeak = 0;
	Config.m_QmNameplateHookStrongWeakScope = QM_HOOK_STRONG_WEAK_SCOPE_ALL;
	for(const bool VideoRendering : {false, true})
	{
		for(const int Debug : {0, 1})
		{
			SCOPED_TRACE(::testing::Message() << "video=" << VideoRendering << " debug=" << Debug);
			Config.m_Debug = Debug;
			const auto Settings = qm_demo_display::Resolve(Config, true, VideoRendering);
			EXPECT_FALSE(Settings.StrongWeakEnabled());
			EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, 29.0f);
			EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, qm_demo_display::Resolve(Config, false, VideoRendering).m_StrongWeakRowHeight);
			EXPECT_FALSE(Settings.ShowStrongWeakId());
			EXPECT_FALSE(Settings.ShowStrongWeak(true, false, false));
			EXPECT_FALSE(Settings.ShowStrongWeak(false, true, false));
			EXPECT_FALSE(Settings.ShowStrongWeak(false, false, true));
		}
	}
}

TEST(QmDemoDisplay, DemoStrongWeakModeChangesApplyWithoutChangingLiveOptions)
{
	CConfig Config = MakeConfig();
	Config.m_ClNamePlatesStrong = 0;
	struct SCase
	{
		int m_Mode;
		bool m_Enabled;
		bool m_ShowId;
	};
	const SCase aCases[] = {{1, true, false}, {2, true, true}, {0, false, false}, {2, true, true}, {1, true, false}, {0, false, false}};
	for(const bool VideoRendering : {false, true})
	{
		for(const auto &Case : aCases)
		{
			SCOPED_TRACE(::testing::Message() << "video=" << VideoRendering << " mode=" << Case.m_Mode);
			Config.m_QmDemoShowStrongWeak = Case.m_Mode;
			const auto Settings = qm_demo_display::Resolve(Config, true, VideoRendering);
			EXPECT_EQ(Settings.StrongWeakEnabled(), Case.m_Enabled);
			EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, 29.0f);
			EXPECT_EQ(Settings.ShowStrongWeakId(), Case.m_ShowId);
			EXPECT_EQ(Settings.ShowStrongWeak(true, false, false), Case.m_Enabled);
			EXPECT_EQ(Settings.ShowStrongWeak(false, true, false), Case.m_Enabled);
			EXPECT_EQ(Settings.ShowStrongWeak(false, false, true), Case.m_Enabled);
		}
	}
	EXPECT_EQ(Config.m_ClNamePlatesStrong, 0);
	EXPECT_EQ(Config.m_QmNameplateHookStrongWeakScope, QM_HOOK_STRONG_WEAK_SCOPE_OTHERS);
}

TEST(QmDemoDisplay, DemoStrongWeakScopeFiltersIconsUsingDemoScope)
{
	CConfig Config = MakeConfig();
	Config.m_Debug = 1;
	Config.m_QmNameplateHookStrongWeakScope = QM_HOOK_STRONG_WEAK_SCOPE_ALL;
	struct SCase
	{
		int m_Scope;
		bool m_Self;
		bool m_Strong;
		bool m_Weak;
	};
	const SCase aCases[] = {
		{QM_HOOK_STRONG_WEAK_SCOPE_SELF, true, false, false},
		{QM_HOOK_STRONG_WEAK_SCOPE_OTHERS, false, true, true},
		{QM_HOOK_STRONG_WEAK_SCOPE_STRONG, false, true, false},
		{QM_HOOK_STRONG_WEAK_SCOPE_WEAK, false, false, true},
		{QM_HOOK_STRONG_WEAK_SCOPE_ALL, true, true, true}};
	for(const bool VideoRendering : {false, true})
	{
		for(const auto &Case : aCases)
		{
			SCOPED_TRACE(::testing::Message() << "video=" << VideoRendering << " scope=" << Case.m_Scope);
			Config.m_QmDemoStrongWeakScope = Case.m_Scope;
			const auto Settings = qm_demo_display::Resolve(Config, true, VideoRendering);
			EXPECT_TRUE(Settings.StrongWeakEnabled());
			EXPECT_FALSE(Settings.ShowStrongWeakId());
			EXPECT_EQ(Settings.ShowStrongWeak(true, false, false), Case.m_Self);
			EXPECT_EQ(Settings.ShowStrongWeak(false, true, false), Case.m_Strong);
			EXPECT_EQ(Settings.ShowStrongWeak(false, false, true), Case.m_Weak);
		}
	}
}

TEST(QmDemoDisplay, LeavingDemoUsesLiveStrongWeakSettings)
{
	CConfig Config = MakeConfig();
	Config.m_QmDemoShowStrongWeak = 0;
	Config.m_QmNameplateHookStrongWeakScope = QM_HOOK_STRONG_WEAK_SCOPE_WEAK;
	for(const bool VideoRendering : {false, true})
	{
		SCOPED_TRACE(VideoRendering);
		EXPECT_FALSE(qm_demo_display::Resolve(Config, true, VideoRendering).StrongWeakEnabled());
		const auto Settings = qm_demo_display::Resolve(Config, false, VideoRendering);
		EXPECT_TRUE(Settings.StrongWeakEnabled());
		EXPECT_TRUE(Settings.ShowStrongWeakId());
		EXPECT_TRUE(Settings.ShowStrongWeak(true, false, false));
		EXPECT_FALSE(Settings.ShowStrongWeak(false, true, false));
		EXPECT_TRUE(Settings.ShowStrongWeak(false, false, true));
	}
}

TEST(QmDemoDisplay, StrongWeakRowHeightUsesConfiguredSizeWhenContentIsHidden)
{
	CConfig Config = MakeConfig();
	Config.m_ClNamePlatesStrong = 0;
	Config.m_QmDemoShowStrongWeak = 0;
	const struct
	{
		int m_Size;
		float m_Height;
	} aCases[] = {{-50, 13.0f}, {30, 29.0f}, {100, 43.0f}};
	for(const auto &Case : aCases)
	{
		Config.m_ClNamePlatesStrongSize = Case.m_Size;
		for(const bool DemoPlayback : {false, true})
		{
			for(const bool VideoRendering : {false, true})
			{
				SCOPED_TRACE(::testing::Message() << "size=" << Case.m_Size << " demo=" << DemoPlayback << " video=" << VideoRendering);
				const auto Settings = qm_demo_display::Resolve(Config, DemoPlayback, VideoRendering);
				EXPECT_FALSE(Settings.StrongWeakEnabled());
				EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, Case.m_Height);
			}
		}
	}
}

TEST(QmDemoDisplay, LiveStrongWeakModeChangesKeepTheSameRowHeight)
{
	CConfig Config = MakeConfig();
	Config.m_QmDemoShowStrongWeak = 0;
	for(const int Mode : {2, 0, 1, 0, 2})
	{
		Config.m_ClNamePlatesStrong = Mode;
		for(const bool VideoRendering : {false, true})
		{
			SCOPED_TRACE(::testing::Message() << "mode=" << Mode << " video=" << VideoRendering);
			const auto Settings = qm_demo_display::Resolve(Config, false, VideoRendering);
			EXPECT_EQ(Settings.StrongWeakEnabled(), Mode > 0);
			EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, 29.0f);
			EXPECT_FLOAT_EQ(Settings.m_StrongWeakRowHeight, qm_demo_display::Resolve(Config, true, VideoRendering).m_StrongWeakRowHeight);
		}
	}
}

TEST(QmDemoDisplay, LiveDebugStillShowsStrongWeakWhenConfiguredOff)
{
	CConfig Config = MakeConfig();
	Config.m_ClNamePlatesStrong = 0;
	Config.m_Debug = 1;
	for(const bool VideoRendering : {false, true})
	{
		SCOPED_TRACE(VideoRendering);
		const auto Settings = qm_demo_display::Resolve(Config, false, VideoRendering);
		EXPECT_TRUE(Settings.StrongWeakEnabled());
		EXPECT_TRUE(Settings.ShowStrongWeakId());
		EXPECT_TRUE(Settings.ShowStrongWeak(true, false, false));
		EXPECT_TRUE(Settings.ShowStrongWeak(false, true, false));
		EXPECT_TRUE(Settings.ShowStrongWeak(false, false, true));
	}
}

TEST(QmDemoDisplay, WorkbenchOverridesCanBeClearedWithoutChangingPlayerSettings)
{
	qm_demo_display::SWorkbenchDisplay Options;
	EXPECT_EQ(Options.Overlay(35), 35);
	EXPECT_EQ(Options.NameScope(QM_NAMEPLATE_SHOW_SCOPE_CURRENT), QM_NAMEPLATE_SHOW_SCOPE_CURRENT);
	Options.m_Entities = 2;
	Options.m_Names = 1;
	EXPECT_EQ(Options.Overlay(35), 100);
	EXPECT_EQ(Options.NameScope(QM_NAMEPLATE_SHOW_SCOPE_ALL), QM_NAMEPLATE_SHOW_SCOPE_OFF);
	Options.m_Entities = 1;
	Options.m_Names = 2;
	EXPECT_EQ(Options.Overlay(35), 0);
	EXPECT_EQ(Options.NameScope(QM_NAMEPLATE_SHOW_SCOPE_OFF), QM_NAMEPLATE_SHOW_SCOPE_ALL);
	Options = {};
	EXPECT_EQ(Options.Overlay(60), 60);
	EXPECT_EQ(Options.NameScope(QM_NAMEPLATE_SHOW_SCOPE_LOCAL), QM_NAMEPLATE_SHOW_SCOPE_LOCAL);
}
